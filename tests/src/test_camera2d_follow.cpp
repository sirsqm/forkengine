// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include <doctest/doctest.h>

#include "fe/reflect/ComponentTypes.h"
#include "fe/reflect/Registry.h"
#include "fe/scene/Camera2D.h"
#include "fe/scene/Camera2DFollow.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/systems/Camera2DFollowSystem.h"

#include <cmath>
#include <string>

using namespace fe;

namespace {

FrameContext frame(f32 delta) {
    FrameContext context;
    context.delta_time = delta;
    return context;
}

Vec2 world_position(const Node& node) {
    const Vec3 point = transform_point(node.world_matrix(), Vec3{});
    return Vec2{point.x, point.y};
}

struct Rig {
    Scene scene;
    Node* camera = nullptr;
    Node* target = nullptr;
    Camera2DFollow* follow = nullptr;

    Rig(Vec2 camera_position, Vec2 target_position, Vec2 deadzone, f32 smoothing_time) {
        camera = scene.create_node("Camera");
        camera->add_component<Camera2D>();
        follow = camera->add_component<Camera2DFollow>();
        follow->smoothing_time = smoothing_time;
        follow->deadzone = deadzone;
        camera->transform().position = Vec3{camera_position.x, camera_position.y, 0.0f};

        target = scene.create_node("Target");
        target->transform().position = Vec3{target_position.x, target_position.y, 0.0f};
        follow->target = target->id();
    }
};

} // namespace

TEST_CASE("a camera converges toward a target outside its deadzone") {
    Rig rig(Vec2{0.0f, 0.0f}, Vec2{10.0f, 0.0f}, Vec2{1.0f, 1.0f}, 0.25f);
    const Transform target_before = rig.target->transform();

    Camera2DFollowSystem system;
    for (int i = 0; i < 600; ++i) {
        system.update(frame(1.0f / 60.0f), rig.scene);
    }

    CHECK(world_position(*rig.camera).x == doctest::Approx(9.0f).epsilon(0.001));
    CHECK(world_position(*rig.camera).y == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(rig.target->transform().position == target_before.position);
    CHECK(rig.target->transform().rotation == target_before.rotation);
    CHECK(rig.target->transform().scale == target_before.scale);
}

TEST_CASE("a target inside the deadzone leaves the camera still") {
    Rig rig(Vec2{0.0f, 0.0f}, Vec2{0.5f, -0.5f}, Vec2{1.0f, 1.0f}, 0.1f);

    Camera2DFollowSystem system;
    for (int i = 0; i < 120; ++i) {
        system.update(frame(1.0f / 60.0f), rig.scene);
    }

    CHECK(world_position(*rig.camera).x == doctest::Approx(0.0f));
    CHECK(world_position(*rig.camera).y == doctest::Approx(0.0f));
}

TEST_CASE("camera follow smoothing is frame-rate independent") {
    Rig whole(Vec2{0.0f, 0.0f}, Vec2{10.0f, 4.0f}, Vec2{}, 0.5f);
    Rig split(Vec2{0.0f, 0.0f}, Vec2{10.0f, 4.0f}, Vec2{}, 0.5f);

    Camera2DFollowSystem system;
    system.update(frame(0.2f), whole.scene);
    system.update(frame(0.1f), split.scene);
    system.update(frame(0.1f), split.scene);

    CHECK(world_position(*whole.camera).x == doctest::Approx(world_position(*split.camera).x).epsilon(0.0001));
    CHECK(world_position(*whole.camera).y == doctest::Approx(world_position(*split.camera).y).epsilon(0.0001));
}

TEST_CASE("a nil or self target leaves the camera still") {
    Rig rig(Vec2{1.0f, 2.0f}, Vec2{10.0f, 0.0f}, Vec2{}, 0.1f);

    Camera2DFollowSystem system;
    rig.follow->target = Uuid{};
    system.update(frame(0.1f), rig.scene);
    CHECK(world_position(*rig.camera) == Vec2{1.0f, 2.0f});

    rig.follow->target = rig.camera->id();
    system.update(frame(0.1f), rig.scene);
    CHECK(world_position(*rig.camera) == Vec2{1.0f, 2.0f});
}

TEST_CASE("a camera follows the target plus the authored offset") {
    Rig offset(Vec2{0.0f, 0.0f}, Vec2{10.0f, 4.0f}, Vec2{}, 0.1f);
    Rig plain(Vec2{0.0f, 0.0f}, Vec2{10.0f, 4.0f}, Vec2{}, 0.1f);
    offset.follow->offset = Vec2{2.0f, -3.0f};

    Camera2DFollowSystem system;
    for (int i = 0; i < 600; ++i) {
        system.update(frame(1.0f / 60.0f), offset.scene);
        system.update(frame(1.0f / 60.0f), plain.scene);
    }

    CHECK(world_position(*offset.camera).x == doctest::Approx(12.0f).epsilon(0.001));
    CHECK(world_position(*offset.camera).y == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(world_position(*plain.camera).x == doctest::Approx(10.0f).epsilon(0.001));
    CHECK(world_position(*plain.camera).y == doctest::Approx(4.0f).epsilon(0.001));
}

TEST_CASE("the follow deadzone is measured against the offset target") {
    Rig rig(Vec2{0.0f, 0.0f}, Vec2{10.0f, 0.0f}, Vec2{1.0f, 1.0f}, 0.1f);
    rig.follow->offset = Vec2{0.0f, 5.0f};

    Camera2DFollowSystem system;
    for (int i = 0; i < 600; ++i) {
        system.update(frame(1.0f / 60.0f), rig.scene);
    }

    // The followed point is (10, 5); the deadzone stops the camera one unit
    // below and left of it rather than one unit below the un-offset target.
    CHECK(world_position(*rig.camera).x == doctest::Approx(9.0f).epsilon(0.001));
    CHECK(world_position(*rig.camera).y == doctest::Approx(4.0f).epsilon(0.001));
}

TEST_CASE("Camera2DFollow is a reflected component") {
    reflect::register_builtin_types();
    const reflect::TypeDesc* desc = reflect::Registry::instance().find(Camera2DFollow::kTypeName);
    REQUIRE(desc != nullptr);
    CHECK(desc->name == std::string{Camera2DFollow::kTypeName});
}
