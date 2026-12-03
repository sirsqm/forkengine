// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/systems/TilemapAnimationSystem.h"

#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/scene/Tilemap.h"

namespace fe {

void TilemapAnimationSystem::update(const FrameContext& context, Scene& scene) {
    animated_ = 0;
    scene.for_each_node([&](Node& node) {
        auto* map = node.get_component<Tilemap>();
        if (map == nullptr || map->animations.empty()) {
            return;
        }
        map->update(context.delta_time);
        ++animated_;
    });
}

} // namespace fe
