// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/render/RenderExtract.h"

#include "fe/anim/Animator.h"
#include "fe/anim/SkinnedMesh.h"
#include "fe/anim/SkinnedMeshRenderer3D.h"
#include "fe/core/FrameArena.h"
#include "fe/jobs/JobSystem.h"
#include "fe/mesh/Mesh.h"
#include "fe/resources/Font.h"
#include "fe/resources/Texture2D.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/scene/Sprite2D.h"
#include "fe/scene/TextLabel.h"
#include "fe/scene/Tilemap.h"
#include "fe/scene3d/MeshRenderer3D.h"
#include "fe/ui/UiElement.h"
#include "fe/ui/UiLayout.h"
#include "fe/vfx/ParticleEmitter3D.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace fe::render {
namespace {

// The world-space AABB of a local AABB under `model`. Transforming the eight
// corners and taking the min/max is exact for an AABB: the extremes of a linear
// map over a box occur at vertices. This is the same computation the 3D
// renderer used inline before the seam; it lives here now so extraction can
// bake the world AABB into each instance once, and culling becomes a pure
// function of the array.
void expand_to_world_aabb(const Vec3& local_min, const Vec3& local_max, const Mat4& model, Vec3& out_min,
                          Vec3& out_max) noexcept {
    const std::array<Vec3, 8> corners = {
        Vec3{local_min.x, local_min.y, local_min.z}, Vec3{local_max.x, local_min.y, local_min.z},
        Vec3{local_min.x, local_max.y, local_min.z}, Vec3{local_max.x, local_max.y, local_min.z},
        Vec3{local_min.x, local_min.y, local_max.z}, Vec3{local_max.x, local_min.y, local_max.z},
        Vec3{local_min.x, local_max.y, local_max.z}, Vec3{local_max.x, local_max.y, local_max.z},
    };
    out_min = transform_point(model, corners[0]);
    out_max = out_min;
    for (usize i = 1; i < corners.size(); ++i) {
        const Vec3 p = transform_point(model, corners[i]);
        out_min.x = std::min(out_min.x, p.x);
        out_min.y = std::min(out_min.y, p.y);
        out_min.z = std::min(out_min.z, p.z);
        out_max.x = std::max(out_max.x, p.x);
        out_max.y = std::max(out_max.y, p.y);
        out_max.z = std::max(out_max.z, p.z);
    }
}

// Fills up to `capacity` entries of `out` with the instances one sprite node
// resolves to, returning how many were written. A plain sprite is one quad; a
// sprite with a nine-slice border is nine (four corners, four edges, a centre),
// so callers must allow for both. Returns zero when the node has no drawable
// sprite. Both the serial and the parallel walk use this, so the two cannot
// diverge on which nodes count or on what a node resolves to.
[[nodiscard]] usize resolve_sprite(const Node& node, SpriteInstance* out, usize capacity) noexcept {
    const auto* sprite = node.get_component<Sprite2D>();
    if (sprite == nullptr || !sprite->has_texture() || capacity == 0) {
        // An untextured sprite is an authoring state, not content; skip it,
        // matching the pre-seam renderer.
        return 0;
    }
    const auto* texture = dynamic_cast<const Texture2D*>(sprite->texture.get());
    if (texture == nullptr) {
        return 0;
    }

    // Resolve the draw size: explicit size, else the texture size.
    Vec2 size = sprite->size;
    if (size.x == 0.0f || size.y == 0.0f) {
        size = Vec2{static_cast<f32>(texture->width()), static_cast<f32>(texture->height())};
    }

    SpriteInstance base{};
    base.texture = &texture->texture();
    base.sprite = sprite;
    // The quad is centred on the instance's world origin, so the pivot lands on
    // the node's origin when the quad's centre is moved by (0.5 - pivot) * size.
    // The default pivot (0.5, 0.5) leaves the world matrix untouched.
    base.world = node.world_matrix() *
                 Mat4::translation(Vec3{(0.5f - sprite->pivot.x) * size.x, (0.5f - sprite->pivot.y) * size.y, 0.0f});
    base.size = size;
    // The authored sub-rectangle, turned by the sprite's quarter-turn count.
    // Flips then mirror that rectangle: swapping the U endpoints mirrors
    // horizontally, the V endpoints vertically, and both mirrors both. The quad
    // is untouched, so only the sampling changes.
    base.uv = rotate_uv_rectangle(sprite->uv, sprite->uv_rotation);
    if (sprite->flip_x) {
        std::swap(base.uv.x, base.uv.z);
    }
    if (sprite->flip_y) {
        std::swap(base.uv.y, base.uv.w);
    }
    base.color = sprite->color;
    base.layer = sprite->layer;

    const f32 left = std::max(sprite->nine_slice_border.x, 0.0f);
    const f32 bottom = std::max(sprite->nine_slice_border.y, 0.0f);
    const f32 right = std::max(sprite->nine_slice_border.z, 0.0f);
    const f32 top = std::max(sprite->nine_slice_border.w, 0.0f);
    const bool bordered = (left > 0.0f || bottom > 0.0f || right > 0.0f || top > 0.0f) && size.x > 0.0f &&
                          size.y > 0.0f && texture->width() > 0 && texture->height() > 0;
    if (!bordered) {
        out[0] = base;
        return 1;
    }

    const f32 tex_w = static_cast<f32>(texture->width());
    const f32 tex_h = static_cast<f32>(texture->height());

    // World-space edges, ascending. Clamping keeps a middle piece from
    // inverting when the quad is smaller than its border; the corner then takes
    // what fits. At a normal size the corners keep their authored texel size.
    std::array<f32, 4> xs{-size.x * 0.5f, -size.x * 0.5f + left, size.x * 0.5f - right, size.x * 0.5f};
    xs[1] = std::min(xs[1], xs[3]);
    xs[2] = std::max(xs[2], xs[1]);
    std::array<f32, 4> ys{-size.y * 0.5f, -size.y * 0.5f + bottom, size.y * 0.5f - top, size.y * 0.5f};
    ys[1] = std::min(ys[1], ys[3]);
    ys[2] = std::max(ys[2], ys[1]);

    // UV edges follow the (possibly flipped) authored rect, interpolated from
    // its first endpoint, so a flipped sprite mirrors its borders too. The
    // border is in texture texels, so the fraction is taken over the rect's own
    // texel span rather than the whole texture: a sprite sampling an atlas cell
    // must slice that cell, not the sheet.
    const auto u_at = [&](f32 fraction) { return base.uv.x + (base.uv.z - base.uv.x) * fraction; };
    const auto v_at = [&](f32 fraction) { return base.uv.y + (base.uv.w - base.uv.y) * fraction; };
    const f32 u_span = std::abs(base.uv.z - base.uv.x) * tex_w;
    const f32 v_span = std::abs(base.uv.w - base.uv.y) * tex_h;
    const auto u_fraction = [u_span](f32 texels) {
        return u_span > 0.0f ? std::clamp(texels / u_span, 0.0f, 1.0f) : 0.0f;
    };
    const auto v_fraction = [v_span](f32 texels) {
        return v_span > 0.0f ? std::clamp(texels / v_span, 0.0f, 1.0f) : 0.0f;
    };
    const std::array<f32, 4> us{u_at(0.0f), u_at(u_fraction(left)), u_at(1.0f - u_fraction(right)), u_at(1.0f)};
    // v runs top to bottom in the texture while world y runs bottom to top, so
    // this array is indexed from the bottom edge and its values descend.
    const std::array<f32, 4> vs{v_at(1.0f), v_at(1.0f - v_fraction(bottom)), v_at(v_fraction(top)), v_at(0.0f)};

    usize written = 0;
    for (usize row = 0; row < 3; ++row) {
        for (usize column = 0; column < 3; ++column) {
            if (written == capacity) {
                return written;
            }
            SpriteInstance& piece = out[written++];
            piece = base;
            piece.size = Vec2{xs[column + 1] - xs[column], ys[row + 1] - ys[row]};
            const Vec2 centre{(xs[column] + xs[column + 1]) * 0.5f, (ys[row] + ys[row + 1]) * 0.5f};
            piece.world = base.world * Mat4::translation(Vec3{centre.x, centre.y, 0.0f});
            piece.uv = Vec4{us[column], vs[row + 1], us[column + 1], vs[row]};
        }
    }
    return written;
}

// Flattens the scene into node pointers in pre-order. The parallel walks index
// this list by chunk; the order is the same depth-first order for_each_node
// visits, which is what makes a chunked walk reproduce the serial one.
void flatten_nodes(const Scene& scene, std::vector<const Node*>& out) {
    out.clear();
    scene.for_each_node([&](Node& node) { out.push_back(&node); });
}

// Resolves the instance for cell (x, y) of `map` into `out`, or returns false
// when the cell is empty. Shared by the serial and parallel tile walks, and by
// the vector and arena destinations, so none of them can disagree on a cell's
// world matrix or UV.
[[nodiscard]] bool resolve_tile(const Tilemap& map, const Mat4& node_world, const Texture2D* texture, u32 x, u32 y,
                                SpriteInstance& out) {
    const i32 tile = map.at(x, y);
    if (tile == Tilemap::kEmpty) {
        return false;
    }

    // Cell (0, 0) is the map's top-left, +X right and +Y down, so the map spans
    // x in [0, width * tile.x] and y in [-height * tile.y, 0] in the node's local
    // space. Centring each tile within its cell puts the cell's centre at
    // (x + 0.5) tiles across.
    const f32 local_x = (static_cast<f32>(x) + 0.5f) * map.tile_size.x;
    const f32 local_y = -(static_cast<f32>(y) + 0.5f) * map.tile_size.y;

    out = SpriteInstance{};
    out.texture = &texture->texture();
    out.tilemap = &map;
    // The draw offset slides the whole map within the node's space, so a layer
    // scrolls without the grid changing; a zero offset adds nothing, which keeps
    // the default map's instances identical.
    out.world = node_world * Mat4::translation(Vec3{local_x + map.offset.x, local_y + map.offset.y, 0.0f});
    out.size = map.tile_size;
    // The authored cell is a tile *slot*: an animated slot draws whichever
    // frame the playback clock has reached. A map with no animation resolves to
    // the authored index unchanged.
    out.uv = map.tile_uv(map.animated_tile(tile));
    // A flipped cell mirrors its sub-rectangle on the requested axis, exactly
    // as Sprite2D's flip flags do. An unflipped cell keeps the UVs it had.
    const u8 flags = map.flip_at(x, y);
    if ((flags & Tilemap::kFlipHorizontal) != 0) {
        std::swap(out.uv.x, out.uv.z);
    }
    if ((flags & Tilemap::kFlipVertical) != 0) {
        std::swap(out.uv.y, out.uv.w);
    }
    // A cell's optional tint multiplies the map colour, so a darkened cave
    // corner is one cell's data rather than a second node holding its own copy of
    // the grid. An untinted cell is white and leaves `color` exactly as it was.
    const Vec4 tint = map.tint_at(x, y);
    out.color = Vec4{map.color.x * tint.x, map.color.y * tint.y, map.color.z * tint.z, map.color.w * tint.w};
    out.layer = map.layer;
    return true;
}

// The vector-destination wrapper around resolve_tile.
void append_tile(const Tilemap& map, const Mat4& node_world, const Texture2D* texture, u32 x, u32 y,
                 std::vector<SpriteInstance>& out) {
    SpriteInstance instance;
    if (resolve_tile(map, node_world, texture, x, y, instance)) {
        out.push_back(instance);
    }
}

// One mesh instance's resolved state, or a reason to skip it. Shared by the
// serial and parallel walks.
[[nodiscard]] bool resolve_mesh(const Node& node, MeshInstance& out) {
    const auto* renderer = node.get_component<MeshRenderer3D>();
    if (renderer == nullptr || !renderer->has_mesh()) {
        return false;
    }
    const auto* mesh = dynamic_cast<const Mesh*>(renderer->mesh.get());
    if (mesh == nullptr || mesh->index_count() == 0) {
        return false;
    }

    const Mat4 model = node.world_matrix();
    out = MeshInstance{};
    out.renderer = renderer;
    out.mesh = mesh;
    out.model = model;
    expand_to_world_aabb(mesh->bounds_min(), mesh->bounds_max(), model, out.world_min, out.world_max);
    out.transparent = renderer->resolve_surface().material.base_color.w < 1.0f;
    return true;
}

// One skinned mesh instance's resolved state, or a reason to skip it. Shared by
// the serial and parallel walks, so the two cannot diverge.
[[nodiscard]] bool resolve_skinned(const Node& node, SkinnedInstance& out) {
    const auto* renderer = node.get_component<anim::SkinnedMeshRenderer3D>();
    if (renderer == nullptr || !renderer->has_mesh()) {
        return false;
    }
    const auto* mesh = renderer->skinned_mesh();
    if (mesh == nullptr || mesh->index_count() == 0) {
        return false;
    }

    const Mat4 model = node.world_matrix();
    out = SkinnedInstance{};
    out.renderer = renderer;
    out.mesh = mesh;
    out.model = model;

    // The palette is taken from the animator beside the renderer, when there is
    // one and it has run. A mesh with no animator, or one whose first frame has
    // not happened, has no palette and draws in its bind pose -- which is exactly
    // its static shape.
    const auto* animator = node.get_component<anim::Animator>();
    if (animator != nullptr && animator->has_palette() && !animator->palette().empty()) {
        out.animator = animator;
        out.palette = &animator->palette();

        // The posed bounds: skin every vertex and take the box. This is the cost
        // of culling a skinned character correctly, and it is why the bind-pose
        // box is used when there is no palette.
        Vec3 posed_min{};
        Vec3 posed_max{};
        if (anim::skinned_bounds(mesh->vertices(), *out.palette, posed_min, posed_max)) {
            expand_to_world_aabb(posed_min, posed_max, model, out.world_min, out.world_max);
            return true;
        }
    }

    // No palette, or an empty mesh: the bind-pose bounds are the honest answer.
    expand_to_world_aabb(mesh->bounds_min(), mesh->bounds_max(), model, out.world_min, out.world_max);
    return true;
}

// The pen's starting x for one line, in the node's local space: where alignment
// places the line's left edge relative to the node origin. Measuring first is
// what lets a score be pinned to a corner without the author knowing its width,
// and measuring *this* line is what centres each row of a multi-line label about
// the origin instead of the widest row's box. `width` is the fitted width, so a
// truncated line is placed by the text it actually draws. Shared by the vector
// and arena walks.
[[nodiscard]] f32 pen_origin(const TextLabel& label, f32 width) noexcept {
    if (label.align == TextLabel::Align::Left) {
        return 0.0f;
    }
    return label.align == TextLabel::Align::Center ? -width * 0.5f : -width;
}

// One glyph quad's resolved instance, or a reason to skip it. `pen` is the
// label's pen origin in the node's local space, already advanced past the glyphs
// before this one. Shared by the vector and arena text walks so the two cannot
// disagree on a glyph's placement or cell.
[[nodiscard]] bool resolve_glyph(const TextLabel& label, const Font& font, const Mat4& node_world, u8 code,
                                 const Vec2& pen, const Texture2D* texture, const Vec4& color, SpriteInstance& out) {
    const Font::Glyph* glyph = font.glyph(code);
    // A byte the atlas does not hold draws nothing. It is not an error: an
    // unsupported character in a string should be a gap, and the caller's
    // advance() already skipped its width.
    if (glyph == nullptr || glyph->size.x <= 0.0f || glyph->size.y <= 0.0f) {
        return false;
    }
    // A zero-area cell is the atlas's way of saying "no ink" -- a space, or a
    // glyph the generator deliberately left blank. It advances but draws
    // nothing, so a blank never costs a transparent quad.
    if (glyph->uv.z <= glyph->uv.x || glyph->uv.w <= glyph->uv.y) {
        return false;
    }

    // The metrics are em units, so `size` is the single scale factor. The glyph
    // quad's centre is the pen plus the bearing plus half the glyph, and the
    // bearing's +Y is up while the world's +Y is up too, so no flip is needed
    // here: the atlas's V axis is handled by the generator writing v0 top-down.
    const f32 scale = label.size;
    const Vec2 half{glyph->size.x * 0.5f * scale, glyph->size.y * 0.5f * scale};
    const f32 local_x = pen.x + glyph->bearing.x * scale + half.x;
    const f32 local_y = pen.y + glyph->bearing.y * scale + half.y;

    out = SpriteInstance{};
    out.texture = &texture->texture();
    out.label = &label;
    out.world = node_world * Mat4::translation(Vec3{local_x, local_y, 0.0f});
    out.size = Vec2{glyph->size.x * scale, glyph->size.y * scale};
    out.uv = glyph->uv;
    out.color = color;
    out.layer = label.layer;
    return true;
}

// Lays out every line of `label`, handing each drawable glyph's resolved
// instance to `emit` in reading order. A `\n` ends a line: the next one starts
// at the same pen X (the alignment is applied per line) with its baseline one
// `size * line_height` further down, because the world's +Y is up. Shared by the
// vector and arena walks, so the two cannot disagree about where a line breaks
// or where the next baseline sits.
//
// `shadow` selects the pass: the shadow pass tints every glyph with
// `shadow_color` and shifts the pen by `shadow_offset`, and the main pass draws
// the authored colour in place. Running the shadow pass first is what puts the
// shadow behind the glyphs it belongs to.
template <typename Emit>
void layout_lines(const TextLabel& label, const Mat4& node_world, const Font& font, const Texture2D* texture,
                  bool shadow, Emit&& emit) {
    const Vec2 offset = shadow ? label.shadow_offset : Vec2{0.0f, 0.0f};
    const Vec4 color = shadow ? label.shadow_color : label.color;
    const f32 line_step = label.size * label.line_height;
    f32 baseline = 0.0f;
    // A label revealing a prefix lays out that prefix as if it were the whole
    // string, so alignment and the width limit both see what is drawn.
    std::string_view rest = label.visible_text();
    for (;;) {
        const usize break_at = rest.find('\n');
        const std::string_view line = rest.substr(0, break_at);
        // A line over `max_width` is cut to what fits beside the ellipsis, so the
        // pen and the emitted glyphs both come from the fitted prefix.
        const TextLabel::LineFit fit = label.fit_line(line);

        f32 pen_x = pen_origin(label, fit.width);
        for (usize i = 0; i < fit.glyphs; ++i) {
            const u8 code = static_cast<u8>(line[i]);
            SpriteInstance instance;
            if (resolve_glyph(label, font, node_world, code, Vec2{pen_x + offset.x, baseline + offset.y}, texture,
                              color, instance)) {
                emit(instance);
            }
            // The pen advances whether or not the glyph drew, so a missing glyph
            // is a gap in a line of the right length rather than a shifted one.
            // The tracking goes in between glyphs, never after the last, so the
            // line ends where `measured_width()` says it does.
            pen_x += font.advance(code) * label.size;
            if (i + 1 < line.size()) {
                pen_x += label.tracking;
            }
        }
        if (fit.truncated) {
            SpriteInstance instance;
            if (resolve_glyph(label, font, node_world, static_cast<u8>(TextLabel::kEllipsisGlyph),
                              Vec2{pen_x + offset.x, baseline + offset.y}, texture, color, instance)) {
                emit(instance);
            }
        }

        if (break_at == std::string_view::npos) {
            return;
        }
        rest.remove_prefix(break_at + 1);
        baseline -= line_step;
    }
}

// Lays out one label's text, shadow first and glyphs second, so a shadowed label
// emits its shadow quads behind the glyphs they belong to. A label with no
// shadow offset takes only the main pass, so its output is unchanged.
template <typename Emit>
void layout_label(const TextLabel& label, const Mat4& node_world, const Font& font, const Texture2D* texture,
                  Emit&& emit) {
    if (label.has_shadow()) {
        layout_lines(label, node_world, font, texture, true, emit);
    }
    layout_lines(label, node_world, font, texture, false, emit);
}

// Lays out one label's text and appends a quad per drawable glyph to `out`.
// Returns how many were appended.
usize append_label(const TextLabel& label, const Mat4& node_world, const Font& font, const Texture2D* texture,
                   std::vector<SpriteInstance>& out) {
    const usize before = out.size();
    layout_label(label, node_world, font, texture, [&out](const SpriteInstance& instance) { out.push_back(instance); });
    return out.size() - before;
}

// Appends the resolved instances of `chunks` chunk-local lists to `out`, in
// chunk order. Every parallel walk ends this way, and it is the whole reason the
// parallel result equals the serial one: the fan-out order is unspecified, but
// the concatenation order is fixed, and no two chunks write the same slot.
template <typename Instance>
void concatenate(std::vector<Instance>& out, const std::vector<std::vector<Instance>>& parts, u32 chunks) {
    usize total = 0;
    for (u32 c = 0; c < chunks; ++c) {
        total += parts[c].size();
    }
    out.reserve(out.size() + total);
    for (u32 c = 0; c < chunks; ++c) {
        out.insert(out.end(), parts[c].begin(), parts[c].end());
    }
}

// The visibility predicate shared by the vector and arena culls, so the two
// cannot disagree on what is on screen. A quad-sized AABB centred on the
// sprite's world position; deriving it from the resolved size means a sprite
// larger than the view is kept.
[[nodiscard]] bool sprite_visible(const SpriteInstance& instance, const Frustum& frustum) noexcept {
    const Vec3 centre = transform_point(instance.world, Vec3{});
    const Vec3 half{instance.size.x * 0.5f, instance.size.y * 0.5f, 0.0f};
    return frustum.intersects_aabb(centre - half, centre + half);
}

} // namespace

Vec4 rotate_uv_rectangle(const Vec4& uv, u32 quarter_turns) noexcept {
    const u32 turns = quarter_turns % 4u;
    if (turns == 0) {
        return uv;
    }

    const f32 centre_u = (uv.x + uv.z) * 0.5f;
    const f32 centre_v = (uv.y + uv.w) * 0.5f;
    // Corners in (left, top, right, bottom) order: top-left, top-right,
    // bottom-right, bottom-left. Rotating each about the centre and taking the
    // bounds gives the axis-aligned rectangle the turn produces.
    const std::array<Vec2, 4> corners{Vec2{uv.x, uv.y}, Vec2{uv.z, uv.y}, Vec2{uv.z, uv.w}, Vec2{uv.x, uv.w}};
    f32 min_u = std::numeric_limits<f32>::max();
    f32 max_u = std::numeric_limits<f32>::lowest();
    f32 min_v = std::numeric_limits<f32>::max();
    f32 max_v = std::numeric_limits<f32>::lowest();
    for (const Vec2& corner : corners) {
        f32 du = corner.x - centre_u;
        f32 dv = corner.y - centre_v;
        for (u32 turn = 0; turn < turns; ++turn) {
            const f32 next_du = -dv;
            dv = du;
            du = next_du;
        }
        min_u = std::min(min_u, centre_u + du);
        max_u = std::max(max_u, centre_u + du);
        min_v = std::min(min_v, centre_v + dv);
        max_v = std::max(max_v, centre_v + dv);
    }
    return Vec4{min_u, min_v, max_u, max_v};
}

void extract_sprites(const Scene& scene, std::vector<SpriteInstance>& out, JobSystem* jobs) {
    out.clear();

    if (jobs == nullptr || !jobs->is_threaded() || scene.node_count() < kParallelExtractThreshold) {
        scene.for_each_node([&](Node& node) {
            SpriteInstance pieces[9];
            const usize count = resolve_sprite(node, pieces, 9);
            out.insert(out.end(), pieces, pieces + count);
        });
        return;
    }

    // Parallel walk. The scene is flattened first because the hierarchy is a
    // pointer tree, which a chunk index cannot address directly; the flat list
    // is read-only during the fan-out, so every worker reads it safely. Each
    // chunk appends to its own list, and the lists are joined in node order.
    std::vector<const Node*> flat;
    flatten_nodes(scene, flat);

    const usize n = flat.size();
    const u32 chunks = static_cast<u32>(std::min<usize>(n, static_cast<usize>(jobs->worker_count()) * 4));
    std::vector<std::vector<SpriteInstance>> parts(chunks);
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = n * c / chunks;
        const usize hi = n * (c + 1) / chunks;
        auto& local = parts[c];
        for (usize i = lo; i < hi; ++i) {
            SpriteInstance pieces[9];
            const usize count = resolve_sprite(*flat[i], pieces, 9);
            local.insert(local.end(), pieces, pieces + count);
        }
    });
    concatenate(out, parts, chunks);
}

void extract_text(const Scene& scene, std::vector<SpriteInstance>& out, JobSystem* jobs) {
    // `jobs` is accepted for symmetry with the other walks and so a caller can
    // pass its pool through without branching. A line is at most a few dozen
    // quads, so the fan-out would cost more than it saves; the layout is always
    // serial, which is also what keeps a line from splitting across chunks.
    (void)jobs;
    scene.for_each_node([&](Node& node) {
        const auto* label = node.get_component<TextLabel>();
        if (label == nullptr || label->empty()) {
            return;
        }
        const auto* font = dynamic_cast<const Font*>(label->font.get());
        if (font == nullptr || !font->has_atlas()) {
            return;
        }
        // A glyph is drawn from the same texture type a sprite is, so an
        // unrecognised atlas is skipped for the same reason.
        const auto* texture = dynamic_cast<const Texture2D*>(font->atlas().get());
        if (texture == nullptr) {
            return;
        }
        append_label(*label, node.world_matrix(), *font, texture, out);
    });
}

void extract_tiles(const Scene& scene, std::vector<SpriteInstance>& out, JobSystem* jobs) {
    scene.for_each_node([&](Node& node) {
        const auto* map = node.get_component<Tilemap>();
        if (map == nullptr || map->empty()) {
            return;
        }
        // A tile is drawn from the same texture type a sprite is, so an
        // unrecognised texture is skipped for the same reason.
        const auto* texture = dynamic_cast<const Texture2D*>(map->texture.get());
        if (texture == nullptr) {
            return;
        }
        // A zero-size tile would produce a degenerate quad; an authoring mistake
        // should draw nothing rather than a line of zero-area triangles.
        if (map->tile_size.x == 0.0f || map->tile_size.y == 0.0f) {
            return;
        }

        const Mat4 node_world = node.world_matrix();
        const usize tile_count = static_cast<usize>(map->width) * map->height;

        // The tiles of one map are a flat grid, so they can be split by cell
        // rather than by node. Below the threshold the fan-out is not worth it;
        // a map with a handful of tiles stays serial even with a pool.
        if (jobs == nullptr || !jobs->is_threaded() || tile_count < kParallelTileThreshold) {
            for (u32 y = 0; y < map->height; ++y) {
                for (u32 x = 0; x < map->width; ++x) {
                    append_tile(*map, node_world, texture, x, y, out);
                }
            }
            return;
        }

        const u32 chunks = static_cast<u32>(std::min<usize>(tile_count, static_cast<usize>(jobs->worker_count()) * 4));
        std::vector<std::vector<SpriteInstance>> parts(chunks);
        jobs->parallel_for(0, chunks, [&](usize c) {
            const usize lo = tile_count * c / chunks;
            const usize hi = tile_count * (c + 1) / chunks;
            auto& local = parts[c];
            for (usize t = lo; t < hi; ++t) {
                const u32 x = static_cast<u32>(t % map->width);
                const u32 y = static_cast<u32>(t / map->width);
                append_tile(*map, node_world, texture, x, y, local);
            }
        });
        concatenate(out, parts, chunks);
    });
}

void extract_meshes(const Scene& scene, std::vector<MeshInstance>& out, std::vector<const Mesh*>* meshes_seen,
                    JobSystem* jobs) {
    out.clear();

    if (jobs == nullptr || !jobs->is_threaded() || scene.node_count() < kParallelExtractThreshold) {
        scene.for_each_node([&](Node& node) {
            MeshInstance instance;
            if (resolve_mesh(node, instance)) {
                out.push_back(instance);
                if (meshes_seen != nullptr) {
                    meshes_seen->push_back(instance.mesh);
                }
            }
        });
        return;
    }

    std::vector<const Node*> flat;
    flatten_nodes(scene, flat);

    const usize n = flat.size();
    const u32 chunks = static_cast<u32>(std::min<usize>(n, static_cast<usize>(jobs->worker_count()) * 4));
    std::vector<std::vector<MeshInstance>> parts(chunks);
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = n * c / chunks;
        const usize hi = n * (c + 1) / chunks;
        auto& local = parts[c];
        for (usize i = lo; i < hi; ++i) {
            MeshInstance instance;
            if (resolve_mesh(*flat[i], instance)) {
                local.push_back(instance);
            }
        }
    });
    concatenate(out, parts, chunks);

    // `meshes_seen` is filled after the fan-out, from the joined array, so it is
    // in node order regardless of how the chunks ran.
    if (meshes_seen != nullptr) {
        meshes_seen->reserve(meshes_seen->size() + out.size());
        for (const MeshInstance& instance : out) {
            meshes_seen->push_back(instance.mesh);
        }
    }
}

// --- Arena-backed extraction (ADR-0054 follow-on) --------------------------

usize sprite_instance_bound(const Scene& scene) {
    // One sprite per node is the worst case for the sprite walk (a node with no
    // sprite contributes none), plus every cell of every tilemap. A tilemap node
    // may also carry a sprite, so the two add rather than max. Counting the whole
    // grid over-counts the empty cells, which is the point of a bound: it must
    // never be short, and the caller sizes the arena from it.
    usize bound = scene.node_count();
    scene.for_each_node([&](Node& node) {
        // A nine-slice sprite emits eight more quads than the one the node
        // already accounted for, so add the extra rather than counting nine per
        // node (most nodes carry no sprite).
        const auto* sprite = node.get_component<Sprite2D>();
        if (sprite != nullptr && (sprite->nine_slice_border.x > 0.0f || sprite->nine_slice_border.y > 0.0f ||
                                  sprite->nine_slice_border.z > 0.0f || sprite->nine_slice_border.w > 0.0f)) {
            bound += 8;
        }
        const auto* map = node.get_component<Tilemap>();
        if (map != nullptr) {
            bound += static_cast<usize>(map->width) * map->height;
        }
        // A label can draw at most one quad per byte of its text (an unlisted
        // byte draws none), so counting the bytes can never be short. Counting
        // glyphs would under-count a string whose font is missing, which is
        // exactly the case the arena path must not overflow on.
        const auto* label = node.get_component<TextLabel>();
        if (label != nullptr) {
            // A shadowed label draws a second copy of every glyph quad, so the
            // bound doubles rather than adds a constant.
            bound += label->text.size() * (label->has_shadow() ? 2 : 1);
        }
    });
    return bound;
}

usize extract_sprites_into(FrameArena& arena, const Scene& scene, std::span<SpriteInstance> out, JobSystem* jobs) {
    if (out.empty()) {
        return 0;
    }

    if (jobs == nullptr || !jobs->is_threaded() || scene.node_count() < kParallelExtractThreshold) {
        usize written = 0;
        scene.for_each_node([&](Node& node) {
            if (written == out.size()) {
                return;
            }
            written += resolve_sprite(node, out.data() + written, out.size() - written);
        });
        return written;
    }

    // Parallel: count each chunk, turn the counts into offsets, then let each
    // chunk write straight into its own slice. The two passes read the same
    // read-only scene and use the same predicate (`resolve_sprite`), so the write
    // lands exactly where the count said and the result matches the serial array.
    //
    // The flat node list and the per-chunk counts come from the arena, so this
    // path performs no heap allocation either -- which is the whole reason it
    // exists rather than reusing the vector path's chunk lists.
    const usize capacity = scene.node_count();
    auto* flat = static_cast<const Node**>(arena.allocate(sizeof(const Node*) * capacity, alignof(const Node*)));
    const u32 chunk_capacity =
        static_cast<u32>(std::min<usize>(capacity, static_cast<usize>(jobs->worker_count()) * 4));
    auto* counts = static_cast<usize*>(arena.allocate(sizeof(usize) * chunk_capacity, alignof(usize)));
    auto* offsets = static_cast<usize*>(arena.allocate(sizeof(usize) * chunk_capacity, alignof(usize)));
    if (flat == nullptr || counts == nullptr || offsets == nullptr) {
        // Arena exhausted before the fan-out. Fall back to the serial walk, which
        // needs no scratch and still respects the output bound.
        usize written = 0;
        scene.for_each_node([&](Node& node) {
            if (written < out.size()) {
                written += resolve_sprite(node, out.data() + written, out.size() - written);
            }
        });
        return written;
    }

    // Fill the flat list, but never past the capacity: the walk is the source of
    // truth for how many nodes there are, and the chunking uses that count.
    usize n = 0;
    scene.for_each_node([&](Node& node) {
        if (n < capacity) {
            flat[n++] = &node;
        }
    });
    const u32 chunks = static_cast<u32>(std::min<usize>(n, chunk_capacity));

    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = n * c / chunks;
        const usize hi = n * (c + 1) / chunks;
        usize count = 0;
        SpriteInstance scratch[9];
        for (usize i = lo; i < hi; ++i) {
            count += resolve_sprite(*flat[i], scratch, 9);
        }
        counts[c] = count;
    });

    // Clamp to the output bound and take the running offsets serially, so the
    // destination is never overrun even if the caller sized it too small.
    usize total = 0;
    for (u32 c = 0; c < chunks; ++c) {
        offsets[c] = total;
        total += std::min(counts[c], out.size() - total);
    }

    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = n * c / chunks;
        const usize hi = n * (c + 1) / chunks;
        usize write = offsets[c];
        for (usize i = lo; i < hi; ++i) {
            if (write == out.size()) {
                break;
            }
            write += resolve_sprite(*flat[i], out.data() + write, out.size() - write);
        }
    });

    return total;
}

usize extract_tiles_into(FrameArena& arena, const Scene& scene, std::span<SpriteInstance> out, usize offset,
                         JobSystem* jobs) {
    usize written = offset;
    scene.for_each_node([&](Node& node) {
        const auto* map = node.get_component<Tilemap>();
        if (map == nullptr || map->empty()) {
            return;
        }
        const auto* texture = dynamic_cast<const Texture2D*>(map->texture.get());
        if (texture == nullptr || map->tile_size.x == 0.0f || map->tile_size.y == 0.0f) {
            return;
        }

        const Mat4 node_world = node.world_matrix();
        const usize tile_count = static_cast<usize>(map->width) * map->height;

        if (jobs == nullptr || !jobs->is_threaded() || tile_count < kParallelTileThreshold) {
            for (u32 y = 0; y < map->height && written < out.size(); ++y) {
                for (u32 x = 0; x < map->width && written < out.size(); ++x) {
                    if (resolve_tile(*map, node_world, texture, x, y, out[written])) {
                        ++written;
                    }
                }
            }
            return;
        }

        // Parallel: the same count-then-write shape as the sprite walk, over the
        // map's cells. Offsets are global (they start at `written`), so the tiles
        // land in row-major order after whatever the caller already wrote.
        const u32 chunks = static_cast<u32>(std::min<usize>(tile_count, static_cast<usize>(jobs->worker_count()) * 4));
        auto* counts = static_cast<usize*>(arena.allocate(sizeof(usize) * chunks, alignof(usize)));
        auto* offsets = static_cast<usize*>(arena.allocate(sizeof(usize) * chunks, alignof(usize)));
        if (counts == nullptr || offsets == nullptr) {
            for (usize t = 0; t < tile_count && written < out.size(); ++t) {
                const u32 x = static_cast<u32>(t % map->width);
                const u32 y = static_cast<u32>(t / map->width);
                if (resolve_tile(*map, node_world, texture, x, y, out[written])) {
                    ++written;
                }
            }
            return;
        }

        jobs->parallel_for(0, chunks, [&](usize c) {
            const usize lo = tile_count * c / chunks;
            const usize hi = tile_count * (c + 1) / chunks;
            usize count = 0;
            SpriteInstance scratch;
            for (usize t = lo; t < hi; ++t) {
                const u32 x = static_cast<u32>(t % map->width);
                const u32 y = static_cast<u32>(t / map->width);
                if (resolve_tile(*map, node_world, texture, x, y, scratch)) {
                    ++count;
                }
            }
            counts[c] = count;
        });

        usize total = written;
        for (u32 c = 0; c < chunks; ++c) {
            offsets[c] = total;
            total += std::min(counts[c], out.size() - total);
        }

        jobs->parallel_for(0, chunks, [&](usize c) {
            const usize lo = tile_count * c / chunks;
            const usize hi = tile_count * (c + 1) / chunks;
            usize write = offsets[c];
            for (usize t = lo; t < hi; ++t) {
                if (write == out.size()) {
                    break;
                }
                const u32 x = static_cast<u32>(t % map->width);
                const u32 y = static_cast<u32>(t / map->width);
                if (resolve_tile(*map, node_world, texture, x, y, out[write])) {
                    ++write;
                }
            }
        });

        written = total;
    });
    return written;
}

usize extract_text_into(FrameArena& arena, const Scene& scene, std::span<SpriteInstance> out, usize offset,
                        JobSystem* jobs) {
    // The arena variant needs no scratch of its own: the layout is serial and
    // each glyph is written straight into its final slot, so this walk allocates
    // nothing from the heap and asks the arena for nothing. `arena` and `jobs`
    // are accepted for signature parity with the other walks.
    (void)arena;
    (void)jobs;
    usize written = offset;
    scene.for_each_node([&](Node& node) {
        if (written == out.size()) {
            return;
        }
        const auto* label = node.get_component<TextLabel>();
        if (label == nullptr || label->empty()) {
            return;
        }
        const auto* font = dynamic_cast<const Font*>(label->font.get());
        if (font == nullptr || !font->has_atlas()) {
            return;
        }
        const auto* texture = dynamic_cast<const Texture2D*>(font->atlas().get());
        if (texture == nullptr) {
            return;
        }

        layout_label(*label, node.world_matrix(), *font, texture, [&](const SpriteInstance& instance) {
            if (written < out.size()) {
                out[written] = instance;
                ++written;
            }
        });
    });
    return written;
}

namespace {

// One UI element's resolved quads, appended through `sink`. The sink is a
// template parameter so the vector and arena destinations share this one
// implementation: they differ only in where the instance goes, never in what it
// is, which is what keeps the two walks from drifting.
//
// Draw order is fill, then texture, then text: the fill is the background, the
// texture sits on it, and the glyphs are on top, which is the order an author
// expects without any explicit layering.
template <typename Sink>
void append_ui_element(const ui::UiResolved& resolved, Sink&& sink) noexcept {
    const ui::UiElement& element = *resolved.element;
    const ui::UiCanvas& canvas = *resolved.canvas;
    const ui::Rect& box = resolved.rect;

    // The clip every instance of this element carries. The layout culled the
    // wholly-outside ones, so a partially-visible element keeps its whole box here
    // and the draw step scissors it to `resolved.clip`.
    const ui::Rect clip = resolved.clip;
    const bool has_clip = resolved.has_clip;
    const f32 opacity = element.opacity < 0.0f ? 0.0f : (element.opacity > 1.0f ? 1.0f : element.opacity);
    const auto with_opacity = [opacity](Vec4 color) noexcept {
        color.w *= opacity;
        return color;
    };

    // The box's centre and size, in viewport pixels, as the world walks express
    // them. The UI pass draws with a top-left-origin, +Y-down projection, so a
    // world matrix here is a pixel translation and the instance's `size` is the
    // box extent. A non-zero `rotation` turns the box (and its text) about that
    // centre; the zero default returns the plain translation so an unrotated
    // element's matrix is exactly what it was before rotation existed.
    const Vec2 center = box.center();
    const f32 rotation = element.rotation;
    const auto ui_world = [&](const Vec2& at) -> Mat4 {
        const Mat4 translation = Mat4::translation(Vec3{at.x, at.y, 0.0f});
        if (rotation == 0.0f) {
            return translation;
        }
        return Mat4::translation(Vec3{center.x, center.y, 0.0f}) * Mat4::rotation_z(rotation) *
               Mat4::translation(Vec3{at.x - center.x, at.y - center.y, 0.0f});
    };

    if (element.fill.w > 0.0f && !box.empty()) {
        SpriteInstance instance;
        instance.texture = nullptr; // Resolved by the renderer to the 1x1 white texture.
        instance.ui = &element;
        instance.world = ui_world(center);
        instance.size = box.size;
        instance.uv = Vec4{0.0f, 0.0f, 1.0f, 1.0f};
        instance.color = with_opacity(element.fill);
        instance.layer = resolved.layer;
        instance.clip = clip;
        instance.has_clip = has_clip;
        sink(instance);
    }

    if (element.texture != nullptr && !box.empty()) {
        const auto* texture = dynamic_cast<const Texture2D*>(element.texture.get());
        if (texture != nullptr) {
            const f32 left = std::max(element.nine_slice_border.x, 0.0f);
            const f32 bottom = std::max(element.nine_slice_border.y, 0.0f);
            const f32 right = std::max(element.nine_slice_border.z, 0.0f);
            const f32 top = std::max(element.nine_slice_border.w, 0.0f);
            const bool bordered = (left > 0.0f || bottom > 0.0f || right > 0.0f || top > 0.0f) && box.size.x > 0.0f &&
                                  box.size.y > 0.0f && texture->width() > 0 && texture->height() > 0;
            if (!bordered) {
                SpriteInstance instance;
                instance.texture = &texture->texture();
                instance.ui = &element;
                instance.world = ui_world(center);
                instance.size = box.size;
                instance.uv = element.texture_uv;
                instance.color = with_opacity(element.texture_color);
                instance.layer = resolved.layer;
                instance.clip = clip;
                instance.has_clip = has_clip;
                sink(instance);
            } else {
                // Nine quads: the four corners keep their authored texel size and
                // the edges and centre stretch between them. The box is in
                // top-left-origin, +Y-down UI space, so the top inset is measured
                // from the top edge and the bottom inset from the bottom edge.
                // Clamping keeps a middle piece from inverting when the box is
                // smaller than its border; the corners then take what fits.
                const f32 tex_w = static_cast<f32>(texture->width());
                const f32 tex_h = static_cast<f32>(texture->height());
                const Vec4 uv = element.texture_uv;

                std::array<f32, 4> xs{box.position.x, box.position.x + left, box.position.x + box.size.x - right,
                                      box.position.x + box.size.x};
                xs[1] = std::min(xs[1], xs[3]);
                xs[2] = std::max(xs[2], xs[1]);
                std::array<f32, 4> ys{box.position.y, box.position.y + top, box.position.y + box.size.y - bottom,
                                      box.position.y + box.size.y};
                ys[1] = std::min(ys[1], ys[3]);
                ys[2] = std::max(ys[2], ys[1]);

                // The border is in texture texels, so the fraction is taken over
                // the authored rect's own texel span rather than the whole
                // texture: an element sampling an atlas cell slices that cell.
                const auto u_at = [&](f32 fraction) { return uv.x + (uv.z - uv.x) * fraction; };
                const auto v_at = [&](f32 fraction) { return uv.y + (uv.w - uv.y) * fraction; };
                const f32 u_span = std::abs(uv.z - uv.x) * tex_w;
                const f32 v_span = std::abs(uv.w - uv.y) * tex_h;
                const auto u_fraction = [u_span](f32 texels) {
                    return u_span > 0.0f ? std::clamp(texels / u_span, 0.0f, 1.0f) : 0.0f;
                };
                const auto v_fraction = [v_span](f32 texels) {
                    return v_span > 0.0f ? std::clamp(texels / v_span, 0.0f, 1.0f) : 0.0f;
                };
                const std::array<f32, 4> us{u_at(0.0f), u_at(u_fraction(left)), u_at(1.0f - u_fraction(right)),
                                            u_at(1.0f)};
                const std::array<f32, 4> vs{v_at(0.0f), v_at(v_fraction(top)), v_at(1.0f - v_fraction(bottom)),
                                            v_at(1.0f)};

                for (usize row = 0; row < 3; ++row) {
                    for (usize column = 0; column < 3; ++column) {
                        SpriteInstance instance;
                        instance.texture = &texture->texture();
                        instance.ui = &element;
                        const Vec2 piece_centre{(xs[column] + xs[column + 1]) * 0.5f, (ys[row] + ys[row + 1]) * 0.5f};
                        instance.world = ui_world(piece_centre);
                        instance.size = Vec2{xs[column + 1] - xs[column], ys[row + 1] - ys[row]};
                        instance.uv = Vec4{us[column], vs[row], us[column + 1], vs[row + 1]};
                        instance.color = with_opacity(element.texture_color);
                        instance.layer = resolved.layer;
                        instance.clip = clip;
                        instance.has_clip = has_clip;
                        sink(instance);
                    }
                }
            }
        }
    }

    if (element.text.empty() || box.empty()) {
        return;
    }

    const Resource* font_resource = element.font != nullptr ? element.font.get() : canvas.font.get();
    const auto* font = dynamic_cast<const Font*>(font_resource);
    if (font == nullptr || !font->has_atlas()) {
        return;
    }
    const auto* atlas = dynamic_cast<const Texture2D*>(font->atlas().get());
    if (atlas == nullptr) {
        return;
    }

    const f32 size = element.text_size > 0.0f ? element.text_size : canvas.text_size;
    const f32 line_width = font->measure(element.text) * size;
    const f32 line_height = font->line_height() * size;

    // Horizontal placement of the line inside the box. `Stretch` is meaningless
    // for a line and reads as `Start`, which is what keeps the enum total without
    // a separate text-alignment enum.
    f32 pen_x = box.position.x;
    if (element.text_align == ui::UiAlign::Center) {
        pen_x = box.position.x + (box.size.x - line_width) * 0.5f;
    } else if (element.text_align == ui::UiAlign::End) {
        pen_x = box.position.x + (box.size.x - line_width);
    }

    // Vertical placement. The pen's Y is the line's top, and a glyph's bearing is
    // measured up from the baseline, so the baseline sits one line-height below
    // the top: placing it there puts the line's top at `top` and its baseline at
    // `top + line_height`. The UI space is +Y down, so the bearing is subtracted
    // rather than added -- the one place the two spaces differ, and the reason the
    // UI text path cannot simply reuse the world one.
    f32 pen_y = box.position.y;
    if (element.text_vertical == ui::UiAlign::Center) {
        pen_y = box.position.y + (box.size.y - line_height) * 0.5f;
    } else if (element.text_vertical == ui::UiAlign::End) {
        pen_y = box.position.y + (box.size.y - line_height);
    }
    const f32 baseline = pen_y + line_height;

    const Vec4 color = with_opacity(element.text_color);
    const i32 layer = resolved.layer;
    for (const char raw : element.text) {
        const u8 code = static_cast<u8>(raw);
        const Font::Glyph* glyph = font->glyph(code);
        if (glyph != nullptr && glyph->size.x > 0.0f && glyph->size.y > 0.0f && glyph->uv.z > glyph->uv.x &&
            glyph->uv.w > glyph->uv.y) {
            // The glyph quad's centre: the pen, plus the bearing (up is -Y here),
            // plus half the glyph. Same arithmetic as the world text walk, with the
            // bearing's Y negated for the flipped axis.
            const Vec2 half{glyph->size.x * 0.5f * size, glyph->size.y * 0.5f * size};
            const f32 local_x = pen_x + glyph->bearing.x * size + half.x;
            const f32 local_y = baseline - glyph->bearing.y * size - half.y;

            SpriteInstance instance;
            instance.texture = &atlas->texture();
            instance.ui = &element;
            instance.world = ui_world(Vec2{local_x, local_y});
            instance.size = Vec2{glyph->size.x * size, glyph->size.y * size};
            instance.uv = glyph->uv;
            instance.color = color;
            instance.layer = layer;
            instance.clip = clip;
            instance.has_clip = has_clip;
            sink(instance);
        }
        // The pen advances whether or not the glyph drew, so a missing glyph is a
        // gap in a line of the right length rather than a shifted one.
        pen_x += font->advance(code) * size;
    }
}

// Lays out the scene's UI for a viewport and appends every element's quads.
// Shared by the vector and arena walks, which pass a sink that puts the instance
// in the right place. `ui::layout` is the same call the input system makes, so
// what draws and what responds cannot diverge.
template <typename Sink>
void walk_ui(const Scene& scene, u32 viewport_width, u32 viewport_height, ui::UiLayoutResult& scratch, Sink&& sink) {
    ui::layout(scene, viewport_width, viewport_height, scratch);
    for (const ui::UiResolved& resolved : scratch) {
        if (resolved.element != nullptr && resolved.canvas != nullptr) {
            append_ui_element(resolved, sink);
        }
    }
}

} // namespace

void extract_ui(const Scene& scene, u32 viewport_width, u32 viewport_height, std::vector<SpriteInstance>& out,
                JobSystem* jobs) {
    // Serial for the same reason the text walk is: a UI is a few dozen elements
    // and the fan-out would cost more than it saves.
    (void)jobs;
    ui::UiLayoutResult scratch;
    walk_ui(scene, viewport_width, viewport_height, scratch,
            [&out](const SpriteInstance& instance) { out.push_back(instance); });
}

usize extract_ui_into(FrameArena& arena, const Scene& scene, u32 viewport_width, u32 viewport_height,
                      std::span<SpriteInstance> out, usize offset, JobSystem* jobs) {
    // The instances go straight into their final slots in `out`, so this walk
    // asks the arena for nothing and the destination is the caller's. Layout still
    // builds its result array, and that array is a heap vector: it is a few dozen
    // resolved elements once per frame, which is not worth threading an arena
    // allocator through layout for. The trade is stated rather than hidden -- the
    // arena saves the per-instance traffic, not the layout scratch.
    (void)arena;
    (void)jobs;
    usize written = offset;
    auto sink = [&out, &written](const SpriteInstance& instance) {
        if (written < out.size()) {
            out[written] = instance;
            ++written;
        }
    };

    ui::UiLayoutResult scratch;
    walk_ui(scene, viewport_width, viewport_height, scratch, sink);
    return written;
}

usize ui_instance_bound(const Scene& scene) {
    // A fill, a texture, and one glyph per byte of text, per element. Counting
    // bytes rather than glyphs is what keeps the bound from being short when a
    // font is missing; a byte with no glyph draws nothing, so over-counting is
    // safe.
    usize bound = 0;
    scene.for_each_node([&](Node& node) {
        const auto* element = node.get_component<ui::UiElement>();
        if (element != nullptr) {
            // The fill, then the texture layer: one quad, or nine for a
            // nine-slice border. Over-counting an absent layer is safe.
            const Vec4& border = element->nine_slice_border;
            const bool bordered = border.x > 0.0f || border.y > 0.0f || border.z > 0.0f || border.w > 0.0f;
            bound += bordered ? 10 : 2;
            bound += element->text.size();
        }
    });
    return bound;
}

usize cull_sprites(std::vector<SpriteInstance>& instances, const Frustum* frustum, JobSystem* jobs) {
    if (frustum == nullptr) {
        return 0;
    }
    const usize before = instances.size();
    if (jobs == nullptr || !jobs->is_threaded() || before < kParallelCullThreshold) {
        std::erase_if(instances, [&](const SpriteInstance& instance) { return !sprite_visible(instance, *frustum); });
        return before - instances.size();
    }

    // Parallel: test visibility into a byte mask, then compact once, serially.
    // The mask is indexed by position, so the survivors keep their original
    // relative order; the compaction is a single sequential pass over the array,
    // which is cheaper than having each worker build and re-join its own list.
    std::vector<u8> keep(before, 0);
    const u32 chunks = static_cast<u32>(std::min<usize>(before, static_cast<usize>(jobs->worker_count()) * 4));
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = before * c / chunks;
        const usize hi = before * (c + 1) / chunks;
        for (usize i = lo; i < hi; ++i) {
            keep[i] = sprite_visible(instances[i], *frustum) ? 1 : 0;
        }
    });

    usize write = 0;
    for (usize read = 0; read < before; ++read) {
        if (keep[read] != 0) {
            instances[write++] = instances[read];
        }
    }
    instances.resize(write);
    return before - write;
}

usize cull_sprites_in_place(FrameArena& arena, std::span<SpriteInstance> instances, usize used, const Frustum* frustum,
                            JobSystem* jobs) {
    used = std::min(used, instances.size());
    if (frustum == nullptr) {
        return used;
    }

    if (jobs == nullptr || !jobs->is_threaded() || used < kParallelCullThreshold) {
        usize write = 0;
        for (usize read = 0; read < used; ++read) {
            if (sprite_visible(instances[read], *frustum)) {
                if (write != read) {
                    instances[write] = instances[read];
                }
                ++write;
            }
        }
        return write;
    }

    // Parallel: same shape as the vector path, but the mask comes from the arena
    // so the step allocates nothing on the heap.
    auto* keep = static_cast<u8*>(arena.allocate(sizeof(u8) * used, alignof(u8)));
    if (keep == nullptr) {
        // No scratch: fall back to the serial compaction, which needs none.
        usize write = 0;
        for (usize read = 0; read < used; ++read) {
            if (sprite_visible(instances[read], *frustum)) {
                if (write != read) {
                    instances[write] = instances[read];
                }
                ++write;
            }
        }
        return write;
    }

    const u32 chunks = static_cast<u32>(std::min<usize>(used, static_cast<usize>(jobs->worker_count()) * 4));
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = used * c / chunks;
        const usize hi = used * (c + 1) / chunks;
        for (usize i = lo; i < hi; ++i) {
            keep[i] = sprite_visible(instances[i], *frustum) ? 1 : 0;
        }
    });

    usize write = 0;
    for (usize read = 0; read < used; ++read) {
        if (keep[read] != 0) {
            if (write != read) {
                instances[write] = instances[read];
            }
            ++write;
        }
    }
    return write;
}

usize cull_meshes(std::vector<MeshInstance>& instances, const Frustum* frustum, JobSystem* jobs) {
    if (frustum == nullptr) {
        return 0;
    }
    const usize before = instances.size();
    if (jobs == nullptr || !jobs->is_threaded() || before < kParallelCullThreshold) {
        std::erase_if(instances, [&](const MeshInstance& instance) {
            return !frustum->intersects_aabb(instance.world_min, instance.world_max);
        });
        return before - instances.size();
    }

    std::vector<u8> keep(before, 0);
    const u32 chunks = static_cast<u32>(std::min<usize>(before, static_cast<usize>(jobs->worker_count()) * 4));
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = before * c / chunks;
        const usize hi = before * (c + 1) / chunks;
        for (usize i = lo; i < hi; ++i) {
            keep[i] = frustum->intersects_aabb(instances[i].world_min, instances[i].world_max) ? 1 : 0;
        }
    });

    usize write = 0;
    for (usize read = 0; read < before; ++read) {
        if (keep[read] != 0) {
            instances[write++] = instances[read];
        }
    }
    instances.resize(write);
    return before - write;
}

// --- Skinned extraction ----------------------------------------------------

void extract_skinned_meshes(const Scene& scene, std::vector<SkinnedInstance>& out, JobSystem* jobs) {
    out.clear();

    if (jobs == nullptr || !jobs->is_threaded() || scene.node_count() < kParallelExtractThreshold) {
        scene.for_each_node([&](Node& node) {
            SkinnedInstance instance;
            if (resolve_skinned(node, instance)) {
                out.push_back(instance);
            }
        });
        return;
    }

    std::vector<const Node*> flat;
    flatten_nodes(scene, flat);

    const usize n = flat.size();
    const u32 chunks = static_cast<u32>(std::min<usize>(n, static_cast<usize>(jobs->worker_count()) * 4));
    std::vector<std::vector<SkinnedInstance>> parts(chunks);
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = n * c / chunks;
        const usize hi = n * (c + 1) / chunks;
        auto& local = parts[c];
        for (usize i = lo; i < hi; ++i) {
            SkinnedInstance instance;
            if (resolve_skinned(*flat[i], instance)) {
                local.push_back(instance);
            }
        }
    });
    concatenate(out, parts, chunks);
}

usize cull_skinned_meshes(std::vector<SkinnedInstance>& instances, const Frustum* frustum, JobSystem* jobs) {
    if (frustum == nullptr) {
        return 0;
    }
    const usize before = instances.size();
    if (jobs == nullptr || !jobs->is_threaded() || before < kParallelCullThreshold) {
        std::erase_if(instances, [&](const SkinnedInstance& instance) {
            return !frustum->intersects_aabb(instance.world_min, instance.world_max);
        });
        return before - instances.size();
    }

    std::vector<u8> keep(before, 0);
    const u32 chunks = static_cast<u32>(std::min<usize>(before, static_cast<usize>(jobs->worker_count()) * 4));
    jobs->parallel_for(0, chunks, [&](usize c) {
        const usize lo = before * c / chunks;
        const usize hi = before * (c + 1) / chunks;
        for (usize i = lo; i < hi; ++i) {
            keep[i] = frustum->intersects_aabb(instances[i].world_min, instances[i].world_max) ? 1 : 0;
        }
    });

    usize write = 0;
    for (usize read = 0; read < before; ++read) {
        if (keep[read] != 0) {
            instances[write++] = instances[read];
        }
    }
    instances.resize(write);
    return before - write;
}

void extract_particles(const Scene& scene, std::vector<ParticleInstance>& out) {
    out.clear();
    scene.for_each_node([&out](const Node& node) {
        const auto* emitter = node.get_component<ParticleEmitter3D>();
        if (emitter == nullptr) {
            return;
        }
        for (const Particle& particle : emitter->particles) {
            const f32 t = particle.lifetime > 0.0f ? std::clamp(particle.age / particle.lifetime, 0.0f, 1.0f) : 1.0f;
            ParticleInstance instance;
            instance.position = particle.position;
            instance.size = particle.start_size + (particle.end_size - particle.start_size) * t;
            instance.color = Vec4{
                particle.start_color.x + (particle.end_color.x - particle.start_color.x) * t,
                particle.start_color.y + (particle.end_color.y - particle.start_color.y) * t,
                particle.start_color.z + (particle.end_color.z - particle.start_color.z) * t,
                particle.start_color.w + (particle.end_color.w - particle.start_color.w) * t,
            };
            // A particle that is already invisible would rasterise nothing; skip it
            // so the draw count means "billboards that could be seen".
            if (instance.size <= 0.0f || instance.color.w <= 0.0f) {
                continue;
            }
            out.push_back(instance);
        }
    });
}

usize cull_particles(std::vector<ParticleInstance>& out, const Frustum* frustum) {
    if (frustum == nullptr) {
        return 0;
    }
    const auto first_removed = std::remove_if(out.begin(), out.end(), [frustum](const ParticleInstance& instance) {
        return !frustum->contains_point(instance.position);
    });
    const usize removed = static_cast<usize>(std::distance(first_removed, out.end()));
    out.erase(first_removed, out.end());
    return removed;
}

} // namespace fe::render
