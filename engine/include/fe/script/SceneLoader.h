// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/scene/Scene.h"
#include "fe/script/ScriptBinding.h"
#include "fe/serialization/SceneSerializer.h"

namespace fe::script {

// Load into a temporary world first. A failed transition leaves the running
// scene and its scripts intact. Scripts are detached before their nodes die.
inline Error replace_scene(std::string_view path, Scene& scene, ScriptHost& host, const ScriptRegistry& registry,
                           ResourceManager* resources) {
    Scene next;
    ScriptHost next_host;
    ScriptBinding binding(next_host, registry, resources);
    if (Error error = serialization::scene::load(path, next, resources, &binding); error) {
        next_host.clear();
        return error;
    }
    host.clear();
    scene.clear();
    scene.set_name(next.name());
    while (!next.roots().empty()) {
        auto root = next.remove_root(next.roots().back().get());
        scene.add_root(std::move(root), 0);
    }
    host.swap(next_host);
    return Error::none();
}

} // namespace fe::script
