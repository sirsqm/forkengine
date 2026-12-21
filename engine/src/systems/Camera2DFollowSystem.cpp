// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/systems/Camera2DFollowSystem.h"

#include "fe/scene/Camera2D.h"
#include "fe/scene/Camera2DFollow.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"

#include <algorithm>
#include <cmath>

namespace fe {
namespace {

f32 clamp_axis(f32 value, f32 limit) noexcept {
    const f32 clamped_limit = std::max(limit, 0.0f);
    return std::clamp(value, -clamped_limit, clamped_limit);
}

} // namespace

void Camera2DFollowSystem::update(const FrameContext& context, Scene& scene) {
    scene.for_each_node([&](Node& node) {
        auto* follow = node.get_component<Camera2DFollow>();
        if (follow == nullptr || node.get_component<Camera2D>() == nullptr) {
            return;
        }

        Node* target = scene.find_node(follow->target);
        if (target == nullptr || target == &node) {
            return;
        }

        const Vec3 camera_world = transform_point(node.world_matrix(), Vec3{});
        const Vec3 target_world = transform_point(target->world_matrix(), Vec3{});
        // The followed point is the target shifted by the authored offset; the
        // deadzone is measured against it, so an offset frames the view without
        // changing where the deadzone sits relative to the followed point.
        const f32 followed_x = target_world.x + follow->offset.x;
        const f32 followed_y = target_world.y + follow->offset.y;

        // The camera wants the target's offset from it clamped into the
        // deadzone: inside the rectangle that offset is unchanged, so the
        // desired position is the camera's own and it stays still.
        const f32 offset_x = clamp_axis(followed_x - camera_world.x, follow->deadzone.x);
        const f32 offset_y = clamp_axis(followed_y - camera_world.y, follow->deadzone.y);
        const f32 desired_x = followed_x - offset_x;
        const f32 desired_y = followed_y - offset_y;

        f32 next_x = camera_world.x;
        f32 next_y = camera_world.y;
        if (follow->smoothing_time > 0.0f && context.delta_time > 0.0f) {
            // Frame-rate independent: splitting a step into two halves produces
            // the same position as one whole step.
            const f32 alpha = 1.0f - std::exp(-context.delta_time / follow->smoothing_time);
            next_x += (desired_x - next_x) * alpha;
            next_y += (desired_y - next_y) * alpha;
        } else {
            next_x = desired_x;
            next_y = desired_y;
        }

        // Only x and y move; the camera keeps its world height. Convert the new
        // world position back through the parent so a camera nested under a
        // moving rig still lands where intended.
        const Mat4 parent_world = node.parent() != nullptr ? node.parent()->world_matrix() : Mat4::identity();
        const Vec3 local = transform_point(inverse(parent_world), Vec3{next_x, next_y, camera_world.z});
        node.transform().position = local;
    });
}

} // namespace fe
