// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/reflect/ComponentTypes.h"
#include "fe/scene/PrefabLink.h"

#include "fe/reflect/PropertyBuilders.h"
#include "fe/reflect/Registry.h"
#include "fe/resources/Resource.h"
#include "fe/resources/Texture2DLoader.h"
#include "fe/scene/Camera2D.h"
#include "fe/scene/Camera2DFollow.h"
#include "fe/scene/Sprite2D.h"
#include "fe/scene/SpriteAnimator.h"

#include <memory>
#include <string>

// The component registrations.
//
// Each block describes one component's properties once. The serializer, and
// later the inspector, read these descriptions instead of naming the component
// types. Adding a property here is the single edit that makes it both persist
// and (next milestone) appear in the inspector.
//
// Group members read and write the owning component, so `default_object`
// captures the value a freshly constructed component reports: that is what the
// serializer writes when a document omits a field.

namespace fe::reflect {
namespace {

void register_sprite2d(Registry& registry) {
    Sprite2D defaults;

    TypeDesc desc;
    desc.name = Sprite2D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<Sprite2D>()); };

    desc.properties.push_back(make_vector_group<Sprite2D, Vec2>("size", &Sprite2D::size, "Vec2", {"x", "y"}));
    desc.properties.push_back(
        with_color(make_vector_group<Sprite2D, Vec4>("color", &Sprite2D::color, "Vec4", {"r", "g", "b", "a"})));
    desc.properties.push_back(make_vector_group<Sprite2D, Vec2>("pivot", &Sprite2D::pivot, "Vec2", {"x", "y"}));
    desc.properties.push_back(make_vector_group<Sprite2D, Vec4>("uv", &Sprite2D::uv, "Vec4", {"u0", "v0", "u1", "v1"}));
    desc.properties.push_back(make_scalar<Sprite2D, bool>("flip_x", &Sprite2D::flip_x, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<Sprite2D, bool>("flip_y", &Sprite2D::flip_y, ValueKind::Bool, &defaults));
    desc.properties.push_back(with_range(
        make_scalar<Sprite2D, u32>("uv_rotation", &Sprite2D::uv_rotation, ValueKind::Int, &defaults), 0.0, 3.0, 1.0));
    desc.properties.push_back(make_vector_group<Sprite2D, Vec4>("nine_slice_border", &Sprite2D::nine_slice_border,
                                                                "Vec4", {"left", "bottom", "right", "top"}));
    desc.properties.push_back(make_scalar<Sprite2D, i32>("layer", &Sprite2D::layer, ValueKind::Int, &defaults));
    desc.properties.push_back(make_resource_ref<Sprite2D, std::shared_ptr<Resource>>(
        "texture", &Sprite2D::texture, "Texture2D",
        [](const std::shared_ptr<Resource>& texture) -> std::string {
            // Store the manager cache key (including the "tex:" scheme) rather
            // than the resource's own path, so that reloading resolves the same
            // GPU texture rather than the CPU image sharing the file.
            return texture != nullptr ? Texture2DLoader::reference_key(texture->path()) : std::string{};
        },
        [](std::shared_ptr<Resource>& slot, std::shared_ptr<Resource> loaded) { slot = std::move(loaded); }));

    registry.register_type(std::move(desc));
}

void register_camera2d(Registry& registry) {
    Camera2D defaults;

    TypeDesc desc;
    desc.name = Camera2D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<Camera2D>()); };

    desc.properties.push_back(
        with_range(make_scalar<Camera2D, f32>("zoom", &Camera2D::zoom, ValueKind::Float, &defaults), 0.01, 16.0, 0.01));
    desc.properties.push_back(
        make_scalar<Camera2D, f32>("reference_width", &Camera2D::reference_width, ValueKind::Float, &defaults));
    desc.properties.push_back(
        make_scalar<Camera2D, f32>("reference_height", &Camera2D::reference_height, ValueKind::Float, &defaults));
    desc.properties.push_back(
        make_vector_group<Camera2D, Vec2>("bounds_min", &Camera2D::bounds_min, "Vec2", {"x", "y"}));
    desc.properties.push_back(
        make_vector_group<Camera2D, Vec2>("bounds_size", &Camera2D::bounds_size, "Vec2", {"x", "y"}));
    desc.properties.push_back(with_color(
        make_float_group("clear_color", "Vec4", {"r", "g", "b", "a"},
                         {float_getter<Camera2D>(&Camera2D::clear_r), float_getter<Camera2D>(&Camera2D::clear_g),
                          float_getter<Camera2D>(&Camera2D::clear_b), float_getter<Camera2D>(&Camera2D::clear_a)},
                         {float_setter<Camera2D>(&Camera2D::clear_r), float_setter<Camera2D>(&Camera2D::clear_g),
                          float_setter<Camera2D>(&Camera2D::clear_b), float_setter<Camera2D>(&Camera2D::clear_a)})));
    desc.properties.push_back(make_scalar<Camera2D, bool>("primary", &Camera2D::primary, ValueKind::Bool, &defaults));
    desc.properties.push_back(
        make_scalar<Camera2D, bool>("snap_to_pixel", &Camera2D::snap_to_pixel, ValueKind::Bool, &defaults));

    registry.register_type(std::move(desc));
}

void register_camera2d_follow(Registry& registry) {
    Camera2DFollow defaults;

    TypeDesc desc;
    desc.name = Camera2DFollow::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<Camera2DFollow>()); };

    desc.properties.push_back(
        make_scalar<Camera2DFollow, Uuid>("target", &Camera2DFollow::target, ValueKind::Uuid, &defaults));
    desc.properties.push_back(make_scalar<Camera2DFollow, f32>("smoothing_time", &Camera2DFollow::smoothing_time,
                                                               ValueKind::Float, &defaults));
    desc.properties.push_back(
        make_vector_group<Camera2DFollow, Vec2>("deadzone", &Camera2DFollow::deadzone, "Vec2", {"x", "y"}));
    desc.properties.push_back(
        make_vector_group<Camera2DFollow, Vec2>("offset", &Camera2DFollow::offset, "Vec2", {"x", "y"}));

    registry.register_type(std::move(desc));
}

void register_sprite_animator(Registry& registry) {
    SpriteAnimator defaults;

    TypeDesc desc;
    desc.name = SpriteAnimator::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<SpriteAnimator>()); };

    // frames_x and frames_y together define the sheet grid; a zero disables
    // animation, which is why they are exposed rather than assumed.
    desc.properties.push_back(
        make_scalar<SpriteAnimator, u32>("frames_x", &SpriteAnimator::frames_x, ValueKind::Int, &defaults));
    desc.properties.push_back(
        make_scalar<SpriteAnimator, u32>("frames_y", &SpriteAnimator::frames_y, ValueKind::Int, &defaults));
    desc.properties.push_back(with_range(
        make_scalar<SpriteAnimator, f32>("fps", &SpriteAnimator::fps, ValueKind::Float, &defaults), 0.0, 60.0, 0.5));
    desc.properties.push_back(
        with_range(make_scalar<SpriteAnimator, f32>("speed", &SpriteAnimator::speed, ValueKind::Float, &defaults), 0.0,
                   8.0, 0.25));
    desc.properties.push_back(
        make_scalar<SpriteAnimator, bool>("playing", &SpriteAnimator::playing, ValueKind::Bool, &defaults));
    desc.properties.push_back(
        make_scalar<SpriteAnimator, bool>("loop", &SpriteAnimator::loop, ValueKind::Bool, &defaults));
    desc.properties.push_back(
        make_scalar<SpriteAnimator, bool>("ping_pong", &SpriteAnimator::ping_pong, ValueKind::Bool, &defaults));
    desc.properties.push_back(
        make_scalar<SpriteAnimator, bool>("reverse", &SpriteAnimator::reverse, ValueKind::Bool, &defaults));
    desc.properties.push_back(
        make_scalar<SpriteAnimator, u32>("current_frame", &SpriteAnimator::current_frame, ValueKind::Int, &defaults));

    registry.register_type(std::move(desc));
}

} // namespace

void register_builtin_types() {
    Registry& registry = Registry::instance();
    {
        PrefabLink defaults;
        TypeDesc desc;
        desc.name = PrefabLink::kTypeName;
        desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<PrefabLink>()); };
        desc.properties.push_back(
            make_scalar<PrefabLink, std::string>("source", &PrefabLink::source, ValueKind::String, &defaults));
        desc.properties.push_back(
            make_scalar<PrefabLink, std::string>("baseline", &PrefabLink::baseline, ValueKind::String, &defaults));
        desc.properties.push_back(
            make_scalar<PrefabLink, std::string>("identities", &PrefabLink::identities, ValueKind::String, &defaults));
        registry.register_type(std::move(desc));
    }
    register_sprite2d(registry);
    register_camera2d(registry);
    register_camera2d_follow(registry);
    register_sprite_animator(registry);
}

} // namespace fe::reflect
