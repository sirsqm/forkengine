// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/ViewportPanel.h"

#include "fe/core/Log.h"
#include "fe/editor/EditorContext.h"
#include "fe/editor/OperationCommand.h"
#include "fe/editor/PlaySession.h"
#include "fe/renderer2d/Renderer2D.h"
#include "fe/renderer3d/Renderer3D.h"
#include "fe/rhi/Device.h"
#include "fe/scene/Camera2D.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/scene/Transform.h"
#include "fe/scene3d/Camera3D.h"
#include "fe/scene3d/MeshRenderer3D.h"
#include "fe/serialization/Operation.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace fe::editor {
namespace {

// The window background the viewport is composited over. A near-black so the
// scene reads against it; the scene's own camera clear is used inside the
// target.
constexpr rhi::ClearColor kWindowClear{0.06f, 0.06f, 0.07f, 1.0f};

// The selection outline colour (amber), deliberately distinct from any panel
// chrome so it is unambiguous which node is selected.
constexpr ImU32 kSelectionColor = IM_COL32(255, 176, 32, 255);

// How far the cursor must travel before a left press becomes a move rather than
// a click. A few pixels, so a pick with a slightly unsteady hand still picks.
constexpr f32 kDragThresholdPixels = 3.0f;

// The clear colour the scene's active 2D camera asks for, or the window clear
// when the scene has no 2D camera. Shared with the runtime's own policy.
[[nodiscard]] rhi::ClearColor scene_clear_2d(const Scene& scene) noexcept {
    if (const Camera2D* camera = renderer2d::Renderer2D::find_active_camera(scene); camera != nullptr) {
        return rhi::ClearColor{camera->clear_r, camera->clear_g, camera->clear_b, camera->clear_a};
    }
    return kWindowClear;
}

// The clear colour the scene's active 3D camera asks for, or the window clear.
[[nodiscard]] rhi::ClearColor scene_clear_3d(const Scene& scene) noexcept {
    if (const Camera3D* camera = renderer3d::Renderer3D::find_active_camera(scene); camera != nullptr) {
        return rhi::ClearColor{camera->clear_r, camera->clear_g, camera->clear_b, camera->clear_a};
    }
    return kWindowClear;
}

// Resolves the context's mode against the scene: `Auto` is 3D when the scene has
// a 3D camera, otherwise 2D.
[[nodiscard]] bool wants_3d(ViewportMode mode, const Scene& scene) noexcept {
    switch (mode) {
    case ViewportMode::ThreeD:
        return true;
    case ViewportMode::TwoD:
        return false;
    case ViewportMode::Auto:
        break;
    }
    if (renderer3d::Renderer3D::find_active_camera(scene) != nullptr) {
        return true;
    }
    if (renderer2d::Renderer2D::find_active_camera(scene) != nullptr) {
        return false;
    }
    bool has_mesh = false;
    scene.for_each_node([&](Node& node) { has_mesh = has_mesh || node.get_component<MeshRenderer3D>() != nullptr; });
    return has_mesh;
}

// The twelve edges of an AABB as pairs of corner indices, for drawing a
// world-space selection box as projected line segments.
constexpr int kBoxEdges[12][2] = {
    {0, 1}, {1, 2}, {2, 3}, {3, 0}, // bottom face
    {4, 5}, {5, 6}, {6, 7}, {7, 4}, // top face
    {0, 4}, {1, 5}, {2, 6}, {3, 7}, // verticals
};

} // namespace

ViewportPanel::ViewportPanel() {
    editor_camera_2d_ = camera_scene_.create_node("Editor 2D camera")->add_component<Camera2D>();
    editor_camera_3d_ = camera_scene_.create_node("Editor 3D camera")->add_component<Camera3D>();
}

ViewportPanel::~ViewportPanel() {
    // Release the target here as well as in shutdown(), because a panel can be
    // destroyed without an explicit shutdown when the UI tears down. The target
    // only exists when a device was bound, which implies shutdown() semantics.
    target_.reset();
}

void ViewportPanel::initialize(rhi::Device& device, renderer2d::Renderer2D& renderer,
                               renderer3d::Renderer3D* renderer_3d) {
    device_ = &device;
    renderer_ = &renderer;
    renderer_3d_ = renderer_3d;
}

void ViewportPanel::shutdown() {
    target_.reset();
    target_width_ = 0;
    target_height_ = 0;
    target_has_depth_ = false;
}

bool ViewportPanel::ensure_target(u32 width, u32 height, bool depth) {
    if (device_ == nullptr || width == 0 || height == 0) {
        return false;
    }
    if (target_ != nullptr && target_width_ == width && target_height_ == height && target_has_depth_ == depth) {
        return true;
    }

    rhi::RenderTargetDesc desc;
    desc.name = "editor.viewport";
    desc.width = width;
    desc.height = height;
    // The 3D pass depth-tests, so it needs a depth buffer; the 2D pass has no
    // depth to test and skips the allocation. The depth buffer is a plain
    // renderbuffer (not sampleable): the panel only presents the colour texture,
    // so nothing reads the depth back.
    desc.depth = depth;
    auto created = device_->create_render_target(desc);
    if (!created) {
        FE_LOG_ERROR("editor: viewport target creation failed: %s", created.error().message().c_str());
        target_.reset();
        target_width_ = 0;
        target_height_ = 0;
        target_has_depth_ = false;
        return false;
    }
    target_ = created.value();
    target_width_ = width;
    target_height_ = height;
    target_has_depth_ = depth;
    return true;
}

void ViewportPanel::draw_2d(EditorContext& context, const Scene& display_scene, bool playing, const Vec2& avail,
                            const Vec2& image_origin) {
    viewport_.set_size(target_width_, target_height_);

    // Render the scene into the off-screen target, then return to the window.
    // Binding the target sets the viewport to its size; binding nullptr restores
    // the window's, so the ImGui draw below is not offset.
    device_->bind_render_target(target_.get());
    target_->clear(scene_clear_2d(display_scene));
    if (!playing && !camera_2d_seeded_ && target_width_ >= 64 && target_height_ >= 64) {
        if (const Camera2D* authored = renderer2d::Renderer2D::find_active_camera(display_scene); authored != nullptr) {
            if (authored->node() != nullptr) {
                editor_camera_2d_->node()->transform().position =
                    transform_point(authored->node()->world_matrix(), Vec3{});
            }
            // The editor camera has no reference resolution. Match the authored
            // camera's fitted projection in the panel's pixel coordinates.
            float zoom = authored->clamped_zoom() > 0.0f ? authored->clamped_zoom() : 1.0f;
            if (authored->reference_width > 0.0f && authored->reference_height > 0.0f) {
                zoom *= std::min(static_cast<float>(target_width_) / authored->reference_width,
                                 static_cast<float>(target_height_) / authored->reference_height);
            }
            editor_camera_2d_->set_zoom(zoom);
        }
        camera_2d_seeded_ = true;
    }
    auto rendered = playing ? renderer_->render(*device_, display_scene, target_width_, target_height_)
                            : renderer_->render_with_camera(*device_, display_scene, target_width_, target_height_,
                                                            *editor_camera_2d_);
    // Screen-space UI uses the same layout and renderer as a shipped game.
    auto ui_rendered = renderer_->render_ui(*device_, display_scene, target_width_, target_height_);
    if (!ui_rendered)
        FE_LOG_ERROR("editor: UI preview failed: %s", ui_rendered.error().message().c_str());
    device_->bind_render_target(nullptr);
    if (!rendered) {
        FE_LOG_ERROR("editor: viewport render failed: %s", rendered.error().message().c_str());
    }

    // --- Present the target as an ImGui image --------------------------
    const auto texture_id = static_cast<ImTextureID>(target_->color_texture()->native_handle());
    // GL textures have their origin at the bottom row, ImGui's at the top, so
    // the V axis is flipped to right the image.
    ImGui::Image(ImTextureRef{texture_id}, ImVec2(avail.x, avail.y), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));

    const bool image_hovered = ImGui::IsItemHovered();

    // --- Editor camera pan and zoom -----------------------------------
    if (!playing && image_hovered) {
        const ImGuiIO& io = ImGui::GetIO();
        Camera2D* camera = editor_camera_2d_;
        if (ImGui::IsKeyPressed(ImGuiKey_F) && !io.WantTextInput) {
            if (const Node* selected = context.hierarchy().selected_node(); selected != nullptr) {
                Vec2 min;
                Vec2 max;
                if (Viewport::node_world_bounds(*selected, min, max)) {
                    const Vec2 centre = (min + max) * 0.5f;
                    camera->node()->transform().position = Vec3{centre.x, centre.y, 0.0f};
                    const f32 span_x = std::max(max.x - min.x, 1.0f);
                    const f32 span_y = std::max(max.y - min.y, 1.0f);
                    camera->set_zoom(std::clamp(
                        std::min(static_cast<f32>(target_width_) / span_x, static_cast<f32>(target_height_) / span_y) *
                            0.8f,
                        0.05f, 64.0f));
                }
            }
        }
        if (camera != nullptr) {
            // Middle-drag pans; the world follows the cursor.
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                const ImVec2 delta = io.MouseDelta;
                viewport_.pan_by_pixels(*camera, Vec2{delta.x, delta.y});
            }
            if (io.MouseWheel != 0.0f) {
                const Vec2 cursor{io.MousePos.x - image_origin.x, io.MousePos.y - image_origin.y};
                viewport_.zoom_at_cursor(*camera, cursor, io.MouseWheel);
            }
        }
    }

    if (!playing && !context.animation_preview())
        draw_gizmo(context, image_origin, false, nullptr);

    // --- Selection outline --------------------------------------------
    if (!playing && context.hierarchy().has_selection()) {
        const Node* selected = context.hierarchy().selected_node();
        Camera2D* camera = editor_camera_2d_;
        if (selected != nullptr && camera != nullptr) {
            Vec2 min;
            Vec2 max;
            if (Viewport::node_world_bounds(*selected, min, max)) {
                std::array<Vec2, 4> quad{};
                viewport_.world_bounds_to_screen(*camera, min, max, quad);
                ImVec2 points[4];
                for (usize i = 0; i < 4; ++i) {
                    points[i] = ImVec2(image_origin.x + quad[i].x, image_origin.y + quad[i].y);
                }
                ImGui::GetWindowDrawList()->AddPolyline(points, 4, kSelectionColor, ImDrawFlags_Closed, 2.0f);
            }
        }
    }
}

void ViewportPanel::draw_3d(EditorContext& context, const Scene& display_scene, bool playing, const Vec2& avail,
                            const Vec2& image_origin) {
    viewport_3d_.set_size(target_width_, target_height_);

    const Camera3D* authored_camera = renderer3d::Renderer3D::find_active_camera(display_scene);
    Camera3D* editable_camera = playing ? nullptr : editor_camera_3d_;
    const Camera3D* camera = playing ? authored_camera : editable_camera;

    if (camera == nullptr) {
        // No 3D camera: clear and say so rather than render a black frame with no
        // explanation.
        device_->bind_render_target(target_.get());
        target_->clear(kWindowClear);
        device_->bind_render_target(nullptr);
        const auto texture_id = static_cast<ImTextureID>(target_->color_texture()->native_handle());
        ImGui::Image(ImTextureRef{texture_id}, ImVec2(avail.x, avail.y), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
        ImGui::TextDisabled("No 3D camera in the scene");
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();

    // The image is drawn first, so the hover test below reflects the region the
    // cursor is over. The texture shown is the previous frame's; the frame this
    // gesture produces is rendered immediately after, so the lag is one frame.
    const auto texture_id = static_cast<ImTextureID>(target_->color_texture()->native_handle());
    ImGui::Image(ImTextureRef{texture_id}, ImVec2(avail.x, avail.y), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
    const bool image_hovered = ImGui::IsItemHovered();
    if (!playing) {
        // First frame on this camera: seed the rig from it, so an authored camera
        // is the starting view rather than being overwritten by the default rig.
        if (!viewport_3d_.is_seeded()) {
            if (authored_camera != nullptr) {
                viewport_3d_.sync_from_camera(*authored_camera);
                editable_camera->fov_degrees = authored_camera->fov_degrees;
                editable_camera->near_plane = authored_camera->near_plane;
                editable_camera->far_plane = authored_camera->far_plane;
                editable_camera->clear_r = authored_camera->clear_r;
                editable_camera->clear_g = authored_camera->clear_g;
                editable_camera->clear_b = authored_camera->clear_b;
                editable_camera->clear_a = authored_camera->clear_a;
                editable_camera->background_enabled = authored_camera->background_enabled;
                editable_camera->background_top = authored_camera->background_top;
                editable_camera->background_bottom = authored_camera->background_bottom;
            }
            viewport_3d_.apply_to(*editable_camera);
            viewport_3d_.mark_seeded();
        }

        if (image_hovered) {
            // Right-drag orbits, middle-drag pans, wheel dollies. This is the
            // near-universal 3D-editor convention, and it leaves the left button
            // free for select and move.
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                const ImVec2 delta = io.MouseDelta;
                viewport_3d_.orbit_by_pixels(Vec3{delta.x, delta.y, 0.0f});
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                const ImVec2 delta = io.MouseDelta;
                viewport_3d_.pan_by_pixels(*camera, Vec2{delta.x, delta.y});
            }
            if (io.MouseWheel != 0.0f) {
                viewport_3d_.dolly_by_scroll(io.MouseWheel);
            }
        }

        // "F" frames the selection, "A" frames everything - the shortcuts every
        // 3D tool uses.
        if (image_hovered && !io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_F)) {
                if (Node* selected = context.hierarchy().selected_node(); selected != nullptr) {
                    Vec3 box_min;
                    Vec3 box_max;
                    if (Viewport3D::node_world_bounds(*selected, box_min, box_max)) {
                        viewport_3d_.frame_bounds(box_min, box_max, camera->fov_degrees);
                    }
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_A)) {
                Vec3 box_min;
                Vec3 box_max;
                if (Viewport3D::scene_world_bounds(context.scene(), box_min, box_max)) {
                    viewport_3d_.frame_bounds(box_min, box_max, camera->fov_degrees);
                }
            }
        }

        // --- Selection and drag to move (left button) ---------------------
        if (!context.animation_preview())
            draw_gizmo(context, image_origin, true, camera);
    }

    // The rig writes the camera's transform; this must happen before the render
    // so the frame shows the view the gesture just produced.
    if (!playing && editable_camera != nullptr) {
        viewport_3d_.apply_to(*editable_camera);
    }

    // --- Render into the target ---------------------------------------
    device_->bind_render_target(target_.get());
    target_->clear(playing ? scene_clear_3d(display_scene)
                           : rhi::ClearColor{camera->clear_r, camera->clear_g, camera->clear_b, camera->clear_a});
    auto rendered = renderer_3d_->render_frame(*device_, display_scene, target_width_, target_height_, {}, nullptr,
                                               playing ? nullptr : editable_camera);
    // Screen-space UI uses the same layout and renderer as a shipped game.
    auto ui_rendered = renderer_->render_ui(*device_, display_scene, target_width_, target_height_);
    if (!ui_rendered)
        FE_LOG_ERROR("editor: UI preview failed: %s", ui_rendered.error().message().c_str());
    device_->bind_render_target(nullptr);
    if (!rendered) {
        FE_LOG_ERROR("editor: 3D viewport render failed: %s", rendered.error().message().c_str());
    }

    // --- Selection box -------------------------------------------------
    if (!playing && context.hierarchy().has_selection()) {
        const Node* selected = context.hierarchy().selected_node();
        if (selected != nullptr) {
            Vec3 box_min;
            Vec3 box_max;
            if (Viewport3D::node_world_bounds(*selected, box_min, box_max)) {
                std::array<Vec3, 8> corners{};
                Viewport3D::aabb_corners(box_min, box_max, corners);
                std::array<Vec2, 8> projected{};
                bool all_visible = true;
                for (usize i = 0; i < 8; ++i) {
                    if (!viewport_3d_.world_to_screen(*camera, corners[i], projected[i])) {
                        all_visible = false;
                        break;
                    }
                }
                if (all_visible) {
                    ImDrawList* draw_list = ImGui::GetWindowDrawList();
                    for (const auto& edge : kBoxEdges) {
                        const ImVec2 a{image_origin.x + projected[edge[0]].x, image_origin.y + projected[edge[0]].y};
                        const ImVec2 b{image_origin.x + projected[edge[1]].x, image_origin.y + projected[edge[1]].y};
                        draw_list->AddLine(a, b, kSelectionColor, 2.0f);
                    }
                }
            }
        }
    }
}

namespace {
float segment_distance(ImVec2 point, ImVec2 a, ImVec2 b, Vec2& direction) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float length2 = dx * dx + dy * dy;
    if (length2 < 0.01f)
        return 1e6f;
    const float length = std::sqrt(length2);
    direction = Vec2{dx / length, dy / length};
    const float t = std::clamp(((point.x - a.x) * dx + (point.y - a.y) * dy) / length2, 0.0f, 1.0f);
    const float x = point.x - (a.x + t * dx), y = point.y - (a.y + t * dy);
    return std::sqrt(x * x + y * y);
}

float snapped(float value, float step, bool enabled) {
    return enabled && step > 0.0f ? std::round(value / step) * step : value;
}

float& axis_value(Vec3& vector, int axis) {
    return axis == 0 ? vector.x : (axis == 1 ? vector.y : vector.z);
}
} // namespace

void ViewportPanel::draw_gizmo(EditorContext& context, const Vec2& origin, bool three_d, const Camera3D* camera) {
    move_handle_.reset();
    const ImGuiIO& io = ImGui::GetIO();
    const bool hovered = ImGui::IsItemHovered();
    const auto project = [&](const Vec3& world, ImVec2& screen) {
        Vec2 p;
        if (three_d) {
            if (!camera || !viewport_3d_.world_to_screen(*camera, world, p))
                return false;
        } else {
            std::array<Vec2, 4> quad{};
            viewport_.world_bounds_to_screen(*editor_camera_2d_, Vec2{world.x, world.y}, Vec2{world.x, world.y}, quad);
            p = quad[0];
        }
        screen = ImVec2(origin.x + p.x, origin.y + p.y);
        return true;
    };
    Node* primary = context.hierarchy().selected_node();
    if (!primary || !context.is_editable()) {
        gizmo_axis_ = -1;
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const Vec2 cursor{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
            Node* picked = three_d && camera ? viewport_3d_.pick(context.scene(), *camera, cursor)
                                             : viewport_.pick(context.scene(), *editor_camera_2d_, cursor);
            if (picked)
                context.hierarchy().select(picked);
        }
        return;
    }
    const Vec3 centre = transform_point(primary->world_matrix(), Vec3{});
    ImVec2 screen_centre;
    if (!project(centre, screen_centre))
        return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 colors[] = {IM_COL32(235, 75, 75, 255), IM_COL32(80, 210, 105, 255), IM_COL32(85, 145, 245, 255)};
    int best_axis = -1;
    float best_distance = 9.0f, pixels_per_unit = 1.0f;
    Vec2 best_direction{};
    for (int axis = 0; axis < 3; ++axis) {
        if (!three_d && ((tool_ == Tool::Rotate && axis != 2) || (tool_ != Tool::Rotate && axis == 2)))
            continue;
        const ImU32 color = gizmo_axis_ == axis ? kSelectionColor : colors[axis];
        if (tool_ == Tool::Rotate) {
            ImVec2 previous{};
            bool previous_valid = false;
            for (int i = 0; i <= 64; ++i) {
                const float angle = static_cast<float>(i) * 6.2831853f / 64.0f;
                ImVec2 point{};
                bool valid;
                if (!three_d) {
                    point =
                        ImVec2(screen_centre.x + 52.0f * std::cos(angle), screen_centre.y + 52.0f * std::sin(angle));
                    valid = true;
                } else {
                    ImVec2 unit;
                    Vec3 basis{};
                    axis_value(basis, axis) = 1.0f;
                    valid = project(centre + basis, unit);
                    const float unit_length =
                        valid ? std::hypot(unit.x - screen_centre.x, unit.y - screen_centre.y) : 0.0f;
                    const float radius = 52.0f / std::max(unit_length, 1.0f);
                    Vec3 offset{};
                    axis_value(offset, (axis + 1) % 3) = radius * std::cos(angle);
                    axis_value(offset, (axis + 2) % 3) = radius * std::sin(angle);
                    valid = valid && project(centre + offset, point);
                }
                if (valid && previous_valid) {
                    draw->AddLine(previous, point, color, 2.5f);
                    Vec2 dir;
                    const float distance = segment_distance(io.MousePos, previous, point, dir);
                    if (distance < best_distance) {
                        best_distance = distance;
                        best_axis = axis;
                        best_direction = dir;
                    }
                }
                previous = point;
                previous_valid = valid;
            }
        } else {
            Vec3 unit{};
            axis_value(unit, axis) = 1.0f;
            ImVec2 projected;
            if (!project(centre + unit, projected))
                continue;
            const float length = std::hypot(projected.x - screen_centre.x, projected.y - screen_centre.y);
            if (length < 0.01f)
                continue;
            const Vec2 dir{(projected.x - screen_centre.x) / length, (projected.y - screen_centre.y) / length};
            const ImVec2 end{screen_centre.x + dir.x * 64.0f, screen_centre.y + dir.y * 64.0f};
            if (tool_ == Tool::Move && axis == 0)
                move_handle_ = Vec2{screen_centre.x + dir.x * 46.0f, screen_centre.y + dir.y * 46.0f};
            draw->AddLine(screen_centre, end, color, 3.0f);
            if (tool_ == Tool::Scale)
                draw->AddRectFilled(ImVec2(end.x - 5, end.y - 5), ImVec2(end.x + 5, end.y + 5), color);
            else
                draw->AddTriangleFilled(end, ImVec2(end.x - dir.x * 12 - dir.y * 5, end.y - dir.y * 12 + dir.x * 5),
                                        ImVec2(end.x - dir.x * 12 + dir.y * 5, end.y - dir.y * 12 - dir.x * 5), color);
            Vec2 direction;
            const float distance = segment_distance(io.MousePos, screen_centre, end, direction);
            if (distance < best_distance) {
                best_distance = distance;
                best_axis = axis;
                best_direction = dir;
                pixels_per_unit = length;
            }
        }
    }
    if (gizmo_axis_ < 0 && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (best_axis >= 0) {
            gizmo_pivot_ = centre;
            gizmo_axis_ = best_axis;
            gizmo_changed_ = false;
            gizmo_press_ = Vec2{io.MousePos.x, io.MousePos.y};
            gizmo_direction_ = best_direction;
            gizmo_pixels_per_unit_ = pixels_per_unit;
            gizmo_nodes_.clear();
            for (const Uuid& id : context.hierarchy().selected_ids()) {
                Node* node = context.scene().find_node(id);
                if (!node)
                    continue;
                bool ancestor_selected = false;
                for (Node* parent = node->parent(); parent; parent = parent->parent())
                    ancestor_selected = ancestor_selected || context.hierarchy().is_selected(*parent);
                if (!ancestor_selected)
                    gizmo_nodes_.push_back({id, node->transform(), transform_point(node->world_matrix(), Vec3{})});
            }
            context.break_undo_coalescing();
        } else {
            const Vec2 cursor{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
            Node* picked = three_d && camera ? viewport_3d_.pick(context.scene(), *camera, cursor)
                                             : viewport_.pick(context.scene(), *editor_camera_2d_, cursor);
            if (io.KeyCtrl || io.KeySuper)
                context.hierarchy().toggle_selection(picked);
            else
                context.hierarchy().select(picked);
            context.refresh_hierarchy();
        }
    }
    if (gizmo_axis_ < 0)
        return;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        gizmo_axis_ = -1;
        gizmo_nodes_.clear();
        context.break_undo_coalescing();
        return;
    }
    const float pixels =
        (io.MousePos.x - gizmo_press_.x) * gizmo_direction_.x + (io.MousePos.y - gizmo_press_.y) * gizmo_direction_.y;
    if (std::abs(pixels) >= 0.01f)
        gizmo_changed_ = true;
    if (!gizmo_changed_)
        return;
    auto group = std::make_unique<CommandGroup>("Transform selection");
    for (const auto& item : gizmo_nodes_) {
        Node* node = context.scene().find_node(item.id);
        if (!node)
            continue;
        serialization::Operation op;
        op.kind = serialization::OperationKind::SetTransform;
        op.node_id = item.id;
        if (tool_ == Tool::Move) {
            Vec3 world = item.world;
            const float pivot = axis_value(gizmo_pivot_, gizmo_axis_);
            const float delta =
                snapped(pivot + pixels / gizmo_pixels_per_unit_, move_step_, snapping_ || io.KeyCtrl) - pivot;
            axis_value(world, gizmo_axis_) += delta;
            op.path = {"position"};
            op.transform_value = Viewport::local_position(*node, world);
        } else if (tool_ == Tool::Rotate) {
            Vec3 rotation = item.initial.rotation;
            float& value = axis_value(rotation, gizmo_axis_);
            constexpr float radians = 0.0174532925f;
            value = snapped(value + pixels * 0.01f, rotation_step_ * radians, snapping_ || io.KeyCtrl);
            op.path = {"rotation"};
            op.transform_value = rotation;
        } else {
            Vec3 scale = item.initial.scale;
            float& value = axis_value(scale, gizmo_axis_);
            value = std::max(0.001f, snapped(value * std::exp(pixels * 0.01f), scale_step_, snapping_ || io.KeyCtrl));
            op.path = {"scale"};
            op.transform_value = scale;
        }
        group->add(std::make_unique<OperationCommand>(std::move(op)));
    }
    if (!group->empty())
        context.execute(std::move(group));
}

void ViewportPanel::draw(EditorContext& context) {
    move_handle_.reset();
    if (document_revision_ != context.document_revision()) {
        document_revision_ = context.document_revision();
        camera_2d_seeded_ = false;
        viewport_3d_.clear_seeded();
        armed_ = false;
        editor_camera_2d_->node()->transform() = Transform{};
        editor_camera_2d_->zoom = 1.0f;
    }
    if (ImGui::Begin(name())) {
        if (!context.play().is_playing()) {
            if (ImGui::RadioButton("Move", tool_ == Tool::Move))
                tool_ = Tool::Move;
            ImGui::SameLine();
            if (ImGui::RadioButton("Rotate", tool_ == Tool::Rotate))
                tool_ = Tool::Rotate;
            ImGui::SameLine();
            if (ImGui::RadioButton("Scale", tool_ == Tool::Scale))
                tool_ = Tool::Scale;
            ImGui::SameLine();
            ImGui::Checkbox("Snap", &snapping_);
            ImGui::SameLine();
            float* step = tool_ == Tool::Move ? &move_step_ : (tool_ == Tool::Rotate ? &rotation_step_ : &scale_step_);
            ImGui::SetNextItemWidth(70);
            ImGui::DragFloat("Step", step, 0.05f, 0.001f, 360.0f);
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
                !ImGui::GetIO().KeyCtrl && gizmo_axis_ < 0) {
                if (ImGui::IsKeyPressed(ImGuiKey_W))
                    tool_ = Tool::Move;
                if (ImGui::IsKeyPressed(ImGuiKey_E))
                    tool_ = Tool::Rotate;
                if (ImGui::IsKeyPressed(ImGuiKey_R))
                    tool_ = Tool::Scale;
            }
        }
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const u32 width = avail.x >= 1.0f ? static_cast<u32>(avail.x) : 1U;
        const u32 height = avail.y >= 1.0f ? static_cast<u32>(avail.y) : 1U;

        if (device_ == nullptr || renderer_ == nullptr) {
            ImGui::TextDisabled("Viewport is not bound to a device.");
            ImGui::End();
            return;
        }

        // While playing, the viewport shows the play copy (read-only); otherwise
        // it shows the authored scene, which the user is editing.
        const PlaySession& play = context.play();
        const bool playing = play.is_playing();
        const Scene& display_scene = playing ? play.play_scene() : context.scene();

        // Resolve the mode. Auto follows the scene; an explicit 3D mode still
        // needs the 3D renderer to exist, so a host without one falls back to 2D
        // rather than drawing nothing.
        bool use_3d = wants_3d(context.viewport_mode(), display_scene);
        if (use_3d && renderer_3d_ == nullptr) {
            use_3d = false;
        }
        if (use_3d != drew_3d_) {
            // Entering a mode re-seeds the 3D rig from the scene's camera, so the
            // authored camera is the starting view rather than the last orbit.
            viewport_3d_.clear_seeded();
        }
        drew_3d_ = use_3d;

        if (!ensure_target(width, height, use_3d)) {
            ImGui::TextDisabled("Viewport target unavailable.");
            ImGui::End();
            return;
        }

        const ImVec2 cursor_pos = ImGui::GetCursorScreenPos();
        const Vec2 image_origin{cursor_pos.x, cursor_pos.y};
        const Vec2 image_size{avail.x, avail.y};
        context.play().set_viewport_rect(image_origin, Vec2{static_cast<f32>(width), static_cast<f32>(height)});

        // Apply the preview only during extraction. The authored document stays
        // unchanged for saving, undo, and every other editor panel.
        Node* preview_node = nullptr;
        Transform original;
        if (!playing && context.animation_preview()) {
            const auto& [id, pose] = *context.animation_preview();
            preview_node = context.scene().find_node(id);
            if (preview_node) {
                original = preview_node->transform();
                preview_node->transform() = pose;
            }
        }
        if (use_3d) {
            draw_3d(context, display_scene, playing, image_size, image_origin);
        } else {
            draw_2d(context, display_scene, playing, image_size, image_origin);
        }

        if (preview_node)
            preview_node->transform() = original;

        // A compact status line: the viewport's own size, the mode, and whether
        // the view is live or being edited.
        const char* mode_label = use_3d ? "3D" : "2D";
        if (use_3d) {
            const Camera3D* display_camera = renderer3d::Renderer3D::find_active_camera(display_scene);
            ImGui::TextDisabled("%ux%u  %s  fov %.0f  %s", width, height, mode_label,
                                static_cast<double>(display_camera != nullptr ? display_camera->fov_degrees : 60.0f),
                                playing ? "playing" : "editing");
        } else {
            const Camera2D* display_camera = renderer2d::Renderer2D::find_active_camera(display_scene);
            ImGui::TextDisabled("%ux%u  %s  zoom %.2f  %s", width, height, mode_label,
                                static_cast<double>(display_camera != nullptr ? display_camera->zoom : 1.0f),
                                playing ? "playing" : "editing");
        }
    }
    ImGui::End();
}

} // namespace fe::editor
