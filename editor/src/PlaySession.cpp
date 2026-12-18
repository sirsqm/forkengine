// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/PlaySession.h"

#include "fe/audio/AudioBackend.h"
#include "fe/audio/AudioSource.h"
#include "fe/audio/AudioSystem.h"
#include "fe/core/Log.h"
#include "fe/nav/NavigationSystem2D.h"
#include "fe/nav/NavigationSystem3D.h"
#include "fe/physics2d/Physics2DSystem.h"
#include "fe/physics3d/Physics3DSystem.h"
#include "fe/reflect/Registry.h"
#include "fe/renderer2d/Renderer2D.h"
#include "fe/runtime/AudioListenerSystem.h"
#include "fe/scene/Camera2D.h"
#include "fe/scene/Sprite2D.h"
#include "fe/scene/Tilemap.h"
#include "fe/scene3d/MeshRenderer3D.h"
#include "fe/systems/SpriteAnimationSystem.h"
#include "fe/systems/TilemapAnimationSystem.h"
#include "fe/vfx/ParticleSystem.h"

#include <algorithm>
#include <unordered_map>

namespace fe::editor {

PlaySession::PlaySession() = default;
PlaySession::~PlaySession() = default;

void PlaySession::enable_audio(Engine& engine) {
    if (audio_enabled_) {
        return;
    }
    audio_enabled_ = true;

    auto system = engine.take_audio_system();
    if (system == nullptr) {
        // No audio system to adopt. Leave the flag set so a later call is a
        // no-op rather than silently retrying a transfer that cannot succeed.
        FE_LOG_WARN("play-in-editor: the engine had no audio system; play is silent");
        return;
    }
    audio_system_ = system.get();

    auto device = audio::create_audio_device();
    if (!device) {
        FE_LOG_WARN("play-in-editor: no audio backend (%s); play is silent", device.error().message().c_str());
    } else if (auto opened = device.value()->open(48000, 2); !opened) {
        FE_LOG_WARN("play-in-editor: could not open the audio device (%s); play is silent",
                    opened.error().message().c_str());
    } else if (Error error = device.value()->start(); error) {
        FE_LOG_WARN("play-in-editor: could not start playback (%s); play is silent", error.message().c_str());
    } else {
        audio_device_ = std::move(device.value());
        audio_system_->set_device(audio_device_.get());
        FE_LOG_INFO("play-in-editor: opened %s audio backend at %u Hz", std::string(audio_device_->backend()).c_str(),
                    audio_device_->format().sample_rate);
    }

    // The system is added to the schedule by register_default_systems(), which
    // runs on start() and places it after the motion systems: the listener must
    // read a camera that this frame's gameplay has already moved, so a
    // camera-follow sound does not trail the player by a frame.
    audio_system_owned_ = std::move(system);
}

void PlaySession::register_default_systems() {
    // Idempotent: leave any systems a caller already registered (including ones
    // the editor added) in place, and only add the defaults that are missing.
    if (schedule_.find("SpriteAnimationSystem") == nullptr) {
        schedule_.add_system<SpriteAnimationSystem>();
    }
    // Tilemap animation advances on the same frame as sprite animation. The
    // system is a no-op on a scene with no animated map, so play mode does not
    // have to know whether the level it is about to play uses one.
    if (schedule_.find("TilemapAnimationSystem") == nullptr) {
        schedule_.add_system<TilemapAnimationSystem>();
    }
    // Physics runs after animation, so a body's transform is integrated against
    // the state the other systems produced this frame. The order is the
    // schedule's, and it is explicit here because it is semantically
    // significant (ADR-0008).
    if (schedule_.find("Physics2DSystem") == nullptr) {
        schedule_.add_system<physics2d::Physics2DSystem>();
    }
    // The 3D counterpart runs after the 2D one. The two are disjoint over the
    // components they read (a node carries a Collider2D or a Collider3D, not
    // both), so the order between them is not semantically significant; it is
    // fixed so a frame's system list is deterministic and greppable.
    if (schedule_.find("Physics3DSystem") == nullptr) {
        schedule_.add_system<physics3d::Physics3DSystem>();
    }

    // Navigation runs after physics and after the scripts (ScriptSystem is added
    // by the editor's play start, ahead of these defaults), so an AI behaviour
    // that set a goal this frame is routed this frame against the world the step
    // just produced. Both nav systems are registered; each is a no-op on a scene
    // with no agent of its dimension, so the editor does not have to know which
    // kind of level it is about to play.
    if (schedule_.find("NavigationSystem2D") == nullptr) {
        schedule_.add_system<nav::NavigationSystem2D>();
    }
    if (schedule_.find("NavigationSystem3D") == nullptr) {
        schedule_.add_system<nav::NavigationSystem3D>();
    }

    // Particles run after the motion systems, so an emitter on a moving node
    // emits from where the node is this frame. The system is a no-op on a scene
    // with no emitter, so play mode does not have to know whether the scene it is
    // about to play uses one.
    if (schedule_.find("ParticleSystem") == nullptr) {
        schedule_.add_system<ParticleSystem>();
    }

    // Audio, last: the listener reads the camera *after* gameplay has moved it,
    // and the mixer runs after the listener so the frame's sounds are mixed
    // against the camera's position this frame rather than last frame's. Only
    // when the host enabled audio -- a headless copy or physics test never opens
    // a device.
    if (audio_system_owned_ != nullptr) {
        if (schedule_.find("AudioListenerSystem") == nullptr) {
            schedule_.add_system<AudioListenerSystem>(audio_system_owned_.get());
        }
        schedule_.add_system(std::move(audio_system_owned_));
    }
}

void PlaySession::register_component_factory(std::string type_name, ComponentFactory factory) {
    for (auto& entry : factories_) {
        if (entry.type_name == type_name) {
            entry.factory = std::move(factory);
            return;
        }
    }
    factories_.push_back(FactoryEntry{std::move(type_name), std::move(factory)});
}

namespace {

// Reflected properties cover newly added components without requiring a second
// field list in the editor. Resource references are handled by the component's
// copy factory or the explicit mesh copy below.
void copy_properties(const std::vector<reflect::Property>& properties, const Component& source,
                     Component& destination) {
    for (const auto& property : properties) {
        if (property.is_group()) {
            copy_properties(property.members, source, destination);
        } else if (property.kind() != reflect::ValueKind::ResourceRef) {
            if (const auto value = reflect::read_property(property, &source); value) {
                static_cast<void>(reflect::write_property(property, &destination, *value));
            }
        }
    }
}

// Resolve references to authored nodes against their new play-world identities.
void remap_references(const std::vector<reflect::Property>& properties, Component& component,
                      const std::unordered_map<Uuid, Uuid>& ids) {
    for (const auto& property : properties) {
        if (property.is_group()) {
            remap_references(property.members, component, ids);
        } else if (property.kind() == reflect::ValueKind::Uuid) {
            const auto value = reflect::read_property(property, &component);
            if (value) {
                if (const auto* id = std::get_if<Uuid>(&*value); id != nullptr) {
                    const auto found = ids.find(*id);
                    if (found != ids.end()) {
                        static_cast<void>(reflect::write_property(property, &component, found->second));
                    }
                }
            }
        }
    }
}

} // namespace

void PlaySession::copy_components_of(const Node& source_node, Node& destination_node) const {
    std::vector<std::string> copied_types;
    for (const auto& component : source_node.components()) {
        const std::string type = component->type_name();
        const auto* description = reflect::Registry::instance().find(type);
        const bool duplicate = std::find(copied_types.begin(), copied_types.end(), type) != copied_types.end();
        Component* copy = nullptr;
        if (!duplicate) {
            for (const auto& entry : factories_) {
                if (entry.type_name == type) {
                    const usize before = destination_node.components().size();
                    entry.factory(source_node, destination_node);
                    if (destination_node.components().size() > before) {
                        copy = destination_node.components().back().get();
                    }
                    break;
                }
            }
        }
        if (copy == nullptr && description != nullptr) {
            auto instance = description->factory();
            if (instance != nullptr) {
                // Mesh resources and material values are shared/copied explicitly.
                if (const auto* mesh = dynamic_cast<const MeshRenderer3D*>(component.get()); mesh != nullptr) {
                    if (auto* mesh_copy = dynamic_cast<MeshRenderer3D*>(instance.get()); mesh_copy != nullptr) {
                        mesh_copy->mesh = mesh->mesh;
                        mesh_copy->texture = mesh->texture;
                        mesh_copy->material = mesh->material;
                    }
                }
                if (const auto* sprite = dynamic_cast<const Sprite2D*>(component.get()); sprite != nullptr) {
                    if (auto* sprite_copy = dynamic_cast<Sprite2D*>(instance.get()); sprite_copy != nullptr) {
                        sprite_copy->texture = sprite->texture;
                    }
                }
                if (const auto* tilemap = dynamic_cast<const Tilemap*>(component.get()); tilemap != nullptr) {
                    if (auto* tilemap_copy = dynamic_cast<Tilemap*>(instance.get()); tilemap_copy != nullptr) {
                        tilemap_copy->texture = tilemap->texture;
                        tilemap_copy->cells = tilemap->cells;
                        tilemap_copy->solid_tiles = tilemap->solid_tiles;
                    }
                }
                if (const auto* audio = dynamic_cast<const audio::AudioSource*>(component.get()); audio != nullptr) {
                    if (auto* audio_copy = dynamic_cast<audio::AudioSource*>(instance.get()); audio_copy != nullptr) {
                        audio_copy->clip = audio->clip;
                        audio_copy->stream = audio->stream;
                    }
                }
                copy = destination_node.add_component(std::move(instance));
            }
        }
        if (copy == nullptr) {
            if (last_copy_warning_.empty()) {
                last_copy_warning_ = type;
            }
            continue;
        }
        if (description != nullptr) {
            copy_properties(description->properties, *component, *copy);
        }
        copied_types.push_back(type);
    }
}

void PlaySession::copy_scene(const Scene& authored_scene, Scene& out) const {
    last_copy_warning_.clear();
    out.clear();
    out.set_name(authored_scene.name());

    // Depth-first copy of the hierarchy. Node identity is not preserved: the
    // play scene is a throwaway world, and reusing ids would make the two trees
    // share `Uuid`s while being distinct objects, which is a trap for anything
    // that keys off identity (the hierarchy index, future node references).
    struct Pending {
        const Node* source;
        Node* destination;
    };

    std::vector<Pending> stack;
    std::unordered_map<Uuid, Uuid> ids;
    for (const auto& root : authored_scene.roots()) {
        Node* copy = out.create_node(root->name());
        copy->transform() = root->transform();
        copy->set_active(root->is_active());
        ids.emplace(root->id(), copy->id());
        copy_components_of(*root, *copy);
        stack.push_back(Pending{root.get(), copy});
    }

    while (!stack.empty()) {
        const Pending pending = stack.back();
        stack.pop_back();
        for (const auto& child : pending.source->children()) {
            Node* child_copy = pending.destination->create_child<Node>(child->name());
            child_copy->transform() = child->transform();
            child_copy->set_active(child->is_active());
            ids.emplace(child->id(), child_copy->id());
            copy_components_of(*child, *child_copy);
            stack.push_back(Pending{child.get(), child_copy});
        }
    }

    // Traverse inactive nodes as well. Scene::for_each_node intentionally skips
    // them, but their references must remain valid if activated during play.
    std::vector<Node*> nodes;
    for (const auto& root : out.roots()) {
        nodes.push_back(root.get());
    }
    while (!nodes.empty()) {
        Node* node = nodes.back();
        nodes.pop_back();
        for (const auto& component : node->components()) {
            if (const auto* type = reflect::Registry::instance().find(component->type_name()); type != nullptr) {
                remap_references(type->properties, *component, ids);
            }
        }
        for (const auto& child : node->children()) {
            nodes.push_back(child.get());
        }
    }
}

Error PlaySession::start(const Scene& authored_scene) {
    if (state_ == State::Playing) {
        return Error("PlaySession::start called while already playing");
    }

    copy_scene(authored_scene, play_scene_);
    if (!last_copy_warning_.empty()) {
        FE_LOG_WARN("play-in-editor: component type '%s' has no factory and was not copied into the play scene",
                    last_copy_warning_.c_str());
    }

    // Make play exercise real gameplay: register the default systems so the
    // schedule runs over the play scene each tick.
    register_default_systems();

    frames_played_ = 0;
    last_sprite_count_ = 0;
    play_time_ = 0.0;
    state_ = State::Playing;
    FE_LOG_INFO("play-in-editor: started (%zu nodes, %zu roots)", play_scene_.node_count(), play_scene_.root_count());
    return Error::none();
}

Error PlaySession::advance(const FrameContext& context) {
    if (state_ != State::Playing) {
        return Error("PlaySession::advance called while not playing");
    }
    schedule_.update(context, play_scene_);
    return Error::none();
}

Result<usize> PlaySession::tick(Engine& engine) {
    if (state_ != State::Playing) {
        return Error("PlaySession::tick called while not playing");
    }

    engine.tick();
    play_time_ = engine.elapsed_time();

    // Run gameplay before rendering: the systems advance component state (an
    // animator's current cell, a body's transform), and the renderer then draws
    // the world the systems produced. This is the same Scene + SceneSchedule
    // pairing `Application` uses, so play-in-editor is not a second execution
    // path.
    FrameContext frame;
    frame.delta_time = engine.delta_time();
    frame.elapsed_time = engine.elapsed_time();
    frame.resources = &engine.resources();
    if (Error error = advance(frame); error) {
        return error;
    }

    const u32 width = engine.window().framebuffer_width();
    const u32 height = engine.window().framebuffer_height();

    // Mirror the runtime's clear policy: the active camera decides the clear
    // colour, via the renderer's own camera selection so the two never diverge.
    rhi::ClearColor clear{};
    if (const Camera2D* camera = renderer2d::Renderer2D::find_active_camera(play_scene_); camera != nullptr) {
        clear = rhi::ClearColor{camera->clear_r, camera->clear_g, camera->clear_b, camera->clear_a};
    }

    engine.device().begin_frame(width, height, clear);
    auto result = engine.renderer_2d().render(engine.device(), play_scene_, width, height);

    if (!result) {
        last_sprite_count_ = 0;
        return result.error();
    }

    last_sprite_count_ = result.value();
    ++frames_played_;
    return last_sprite_count_;
}

void PlaySession::stop() {
    if (state_ == State::Stopped) {
        return;
    }

    play_scene_.clear();
    state_ = State::Stopped;
    frames_played_ = 0;
    last_sprite_count_ = 0;
    play_time_ = 0.0;
    FE_LOG_INFO("play-in-editor: stopped");
}

} // namespace fe::editor
