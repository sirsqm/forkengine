// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/core/Math.h"
#include "fe/core/Types.h"
#include "fe/core/Uuid.h"
#include "fe/scene/Component.h"

namespace fe {

// Makes the node's Camera2D follow another node.
//
// The component is only data; Camera2DFollowSystem moves the node. The target is
// named by its stable node id and resolved through the scene each frame, so a
// moving player is followed without the component holding a pointer that a
// reload or a reparent would invalidate.
//
// A deadzone is a rectangle centred on the camera. While the target stays inside
// it the camera does not move at all, so small body movement does not jitter the
// view; once the target leaves it the camera follows the target's edge. The
// smoothing time is the exponential time constant: the camera covers the
// remaining distance at a rate independent of the frame rate, and zero snaps
// immediately.
class Camera2DFollow final : public Component {
public:
    static constexpr const char* kTypeName = "Camera2DFollow";

    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }

    // The node to follow, by stable id. Nil disables following.
    Uuid target{};

    // Exponential smoothing time constant in seconds. The camera moves
    // `1 - exp(-delta_time / smoothing_time)` of the remaining distance each
    // frame. Zero snaps to the deadzone edge immediately.
    f32 smoothing_time = 0.15f;

    // Half the width and height of the rectangle around the camera in which the
    // target can move without the camera following. Zero tracks the target
    // exactly.
    Vec2 deadzone{};

    // A constant world-space offset added to the followed target's position.
    // The camera settles at `target + offset`, which lets a game frame a player
    // slightly above the centre or lead a side-scroller in the direction of
    // travel without moving the target or adding a second rig. The deadzone is
    // measured against the offset point, so it composes with the offset rather
    // than fighting it. Zero (the default) leaves the followed point exactly the
    // target's position, so an existing camera's path is unchanged.
    Vec2 offset{};
};

} // namespace fe
