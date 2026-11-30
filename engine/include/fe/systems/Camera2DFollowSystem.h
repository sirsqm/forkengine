// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/systems/System.h"

#include <string_view>

namespace fe {

// Moves every Camera2D node that carries a Camera2DFollow towards its target.
//
// The system reads the target's world position and the camera's own, and writes
// only the camera node's local transform. The target is never modified, so a
// followed body's motion is not disturbed by the camera. Add this system before
// the renderer extracts the frame, so the camera's view is current.
class Camera2DFollowSystem final : public System {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "Camera2DFollowSystem"; }

    void update(const FrameContext& context, Scene& scene) override;
};

} // namespace fe
