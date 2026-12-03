// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/systems/System.h"

#include <string_view>

namespace fe {

// Advances the playback clock of every animated Tilemap in the scene.
//
// The clock lives on the component, so extraction stays a pure read: it asks
// `Tilemap::animated_tile()` what to draw and never advances time. This system
// is the only writer, which keeps a frame's animation deterministic and lets a
// paused game freeze it. A map with no animations is skipped, so a static level
// costs one empty-list check per node.
//
// Ordering: add it before anything that reads the extracted UVs. The renderer
// runs after the schedule, so any position in the schedule works; it is placed
// beside SpriteAnimationSystem so both kinds of authored animation advance on
// the same frame.
class TilemapAnimationSystem final : public System {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "TilemapAnimationSystem"; }

    void update(const FrameContext& context, Scene& scene) override;

    // Maps whose clock advanced during the most recent update. Exposed for
    // tests and for the editor's debug view; it is not a gameplay-facing value.
    [[nodiscard]] usize last_animated_count() const noexcept { return animated_; }

private:
    usize animated_ = 0;
};

} // namespace fe
