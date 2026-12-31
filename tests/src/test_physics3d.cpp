// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include <doctest/doctest.h>

#include "fe/physics3d/BroadPhase3D.h"
#include "fe/physics3d/Collider3D.h"
#include "fe/physics3d/DistanceJoint3D.h"
#include "fe/physics3d/Geometry3D.h"
#include "fe/physics3d/JointSolver3D.h"
#include "fe/physics3d/Physics3DQueries.h"
#include "fe/physics3d/Physics3DSystem.h"
#include "fe/physics3d/Physics3DTypes.h"
#include "fe/physics3d/RevoluteJoint3D.h"
#include "fe/physics3d/RigidBody3D.h"
#include "fe/reflect/ComponentTypes.h"
#include "fe/reflect/Registry.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/serialization/SceneSerializer.h"
#include "fe/systems/FrameContext.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace fe;

namespace {

physics3d::Aabb3D box(f32 cx, f32 cy, f32 cz, f32 hx, f32 hy, f32 hz) {
    return physics3d::Aabb3D{Vec3{cx, cy, cz}, Vec3{hx, hy, hz}};
}

physics3d::Sphere3D sphere(f32 cx, f32 cy, f32 cz, f32 radius) {
    return physics3d::Sphere3D{Vec3{cx, cy, cz}, radius};
}

FrameContext step(f32 delta) {
    FrameContext context;
    context.delta_time = delta;
    context.elapsed_time = static_cast<f64>(delta);
    return context;
}

// A static floor: a box collider, no rigid body. Its top face is at y = 0 (the
// box is centred at y = -0.5, half a unit thick), so a body resting on it has a
// centre at y = half_extent.
Node* add_floor(Scene& scene, f32 half) {
    Node* node = scene.create_node("Floor");
    auto* collider = node->add_component<physics3d::Collider3D>();
    collider->shape = physics3d::ShapeType3D::Box;
    collider->half_extent = Vec3{half, 0.5f, half};
    node->transform().position = Vec3{0.0f, -0.5f, 0.0f};
    return node;
}

// A dynamic box body.
Node* add_dynamic_box(Scene& scene, const Vec3& position, f32 half, f32 mass) {
    Node* node = scene.create_node("Body");
    auto* collider = node->add_component<physics3d::Collider3D>();
    collider->shape = physics3d::ShapeType3D::Box;
    collider->half_extent = Vec3{half, half, half};
    auto* body = node->add_component<physics3d::RigidBody3D>();
    body->mass = mass;
    node->transform().position = position;
    return node;
}

// A dynamic sphere body.
Node* add_dynamic_sphere(Scene& scene, const Vec3& position, f32 radius, f32 mass) {
    Node* node = scene.create_node("Ball");
    auto* collider = node->add_component<physics3d::Collider3D>();
    collider->shape = physics3d::ShapeType3D::Sphere;
    collider->radius = radius;
    auto* body = node->add_component<physics3d::RigidBody3D>();
    body->mass = mass;
    node->transform().position = position;
    return node;
}

// Runs `steps` fixed steps of `delta` through a schedule-less system.
void run(physics3d::Physics3DSystem& system, Scene& scene, f32 delta, int steps) {
    for (int i = 0; i < steps; ++i) {
        system.update(step(delta), scene);
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Pure geometry: box/box, sphere/sphere, sphere/box.
// ---------------------------------------------------------------------------

TEST_CASE("separated boxes do not overlap") {
    const auto contact = physics3d::intersect(box(0, 0, 0, 0.5f, 0.5f, 0.5f), box(2, 0, 0, 0.5f, 0.5f, 0.5f));
    CHECK_FALSE(contact.overlapping);
}

TEST_CASE("boxes touching exactly are not overlapping") {
    const auto contact = physics3d::intersect(box(0, 0, 0, 0.5f, 0.5f, 0.5f), box(1, 0, 0, 0.5f, 0.5f, 0.5f));
    CHECK_FALSE(contact.overlapping);
}

TEST_CASE("overlapping boxes report the smallest axis as the contact normal") {
    // Overlap 0.2 on x, 1.0 on y and z: the normal is +x.
    const auto contact = physics3d::intersect(box(0, 0, 0, 0.5f, 0.5f, 0.5f), box(0.8f, 0, 0, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.normal.x == doctest::Approx(1.0f));
    CHECK(contact.normal.y == doctest::Approx(0.0f));
    CHECK(contact.normal.z == doctest::Approx(0.0f));
    CHECK(contact.penetration == doctest::Approx(0.2f));
}

TEST_CASE("a box normal points from the first box towards the second") {
    const auto contact = physics3d::intersect(box(0.8f, 0, 0, 0.5f, 0.5f, 0.5f), box(0, 0, 0, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.normal.x == doctest::Approx(-1.0f));
}

TEST_CASE("boxes stacked in z report a z normal") {
    const auto contact = physics3d::intersect(box(0, 0, 0, 0.5f, 0.5f, 0.5f), box(0, 0, 0.8f, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.normal.z == doctest::Approx(1.0f));
    CHECK(contact.penetration == doctest::Approx(0.2f));
}

TEST_CASE("separated spheres do not overlap") {
    CHECK_FALSE(physics3d::intersect(sphere(0, 0, 0, 1.0f), sphere(3, 0, 0, 1.0f)).overlapping);
}

TEST_CASE("overlapping spheres report the distance along the centre line") {
    const auto contact = physics3d::intersect(sphere(0, 0, 0, 1.0f), sphere(1.5f, 0, 0, 1.0f));
    REQUIRE(contact.overlapping);
    CHECK(contact.penetration == doctest::Approx(0.5f));
    CHECK(contact.normal.x == doctest::Approx(1.0f));
}

TEST_CASE("concentric spheres still produce a usable normal") {
    const auto contact = physics3d::intersect(sphere(0, 0, 0, 1.0f), sphere(0, 0, 0, 1.0f));
    REQUIRE(contact.overlapping);
    CHECK(contact.normal.length() == doctest::Approx(1.0f));
}

TEST_CASE("a sphere against a box face reports a face normal") {
    // Sphere to the right of the box, overlapping the +x face. The box face is
    // at x = 0.5, so a sphere of radius 0.5 centred at 0.8 penetrates by 0.2.
    const auto contact = physics3d::intersect(sphere(0.8f, 0, 0, 0.5f), box(0, 0, 0, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.normal.x == doctest::Approx(-1.0f));
    CHECK(contact.penetration == doctest::Approx(0.2f));
}

TEST_CASE("a sphere near a box corner reports a diagonal normal") {
    // Sphere past the +x+y+z corner. The normal points from the sphere towards
    // the box, so every component is negative.
    const auto contact = physics3d::intersect(sphere(0.7f, 0.7f, 0.7f, 0.5f), box(0, 0, 0, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.normal.x < 0.0f);
    CHECK(contact.normal.y < 0.0f);
    CHECK(contact.normal.z < 0.0f);
    CHECK(contact.normal.length() == doctest::Approx(1.0f));
}

TEST_CASE("intersect_shapes flips the normal so it always points from the first shape") {
    const auto sphere_first = physics3d::intersect_shapes(
        physics3d::ShapeType3D::Sphere, box(0, 0, 0, 0.5f, 0.5f, 0.5f), sphere(0.8f, 0, 0, 0.5f),
        physics3d::ShapeType3D::Box, box(0, 0, 0, 0.5f, 0.5f, 0.5f), sphere(0.8f, 0, 0, 0.5f));
    REQUIRE(sphere_first.overlapping);
    // From the sphere (at +x) towards the box (at origin): -x.
    CHECK(sphere_first.normal.x == doctest::Approx(-1.0f));

    const auto box_first = physics3d::intersect_shapes(physics3d::ShapeType3D::Box, box(0, 0, 0, 0.5f, 0.5f, 0.5f),
                                                       sphere(0.8f, 0, 0, 0.5f), physics3d::ShapeType3D::Sphere,
                                                       box(0, 0, 0, 0.5f, 0.5f, 0.5f), sphere(0.8f, 0, 0, 0.5f));
    REQUIRE(box_first.overlapping);
    // From the box towards the sphere: +x.
    CHECK(box_first.normal.x == doctest::Approx(1.0f));
}

TEST_CASE("an overlapping box pair reports a point in the shared region") {
    // Two unit boxes overlapping 0.2 on x. The shared region spans x in
    // [0.3, 0.5], centred at 0.4; the point sits at its centre.
    const auto contact = physics3d::intersect(box(0, 0, 0, 0.5f, 0.5f, 0.5f), box(0.8f, 0, 0, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.point.x == doctest::Approx(0.4f));
    CHECK(contact.point.y == doctest::Approx(0.0f));
    CHECK(contact.point.z == doctest::Approx(0.0f));
}

TEST_CASE("an overlapping sphere pair reports the touching point between the surfaces") {
    // Centres 1.5 apart, radius 1 each: the overlap is 0.5, and the point sits
    // 0.25 inside each surface, at x = 0.75.
    const auto contact = physics3d::intersect(sphere(0, 0, 0, 1.0f), sphere(1.5f, 0, 0, 1.0f));
    REQUIRE(contact.overlapping);
    CHECK(contact.point.x == doctest::Approx(0.75f));
    CHECK(contact.point.y == doctest::Approx(0.0f));
    CHECK(contact.point.z == doctest::Approx(0.0f));
}

TEST_CASE("a sphere against a box face reports a point on the shared segment") {
    // Sphere centre at x = 0.8, radius 0.5, against the +x face at x = 0.5: the
    // overlap is 0.2, so the point sits 0.1 inside the face, at x = 0.4.
    const auto contact = physics3d::intersect(sphere(0.8f, 0, 0, 0.5f), box(0, 0, 0, 0.5f, 0.5f, 0.5f));
    REQUIRE(contact.overlapping);
    CHECK(contact.point.x == doctest::Approx(0.4f));
    CHECK(contact.point.y == doctest::Approx(0.0f));
    CHECK(contact.point.z == doctest::Approx(0.0f));
}

TEST_CASE("bounds_overlap is a conservative prefilter") {
    const physics3d::Aabb3D a = box(0, 0, 0, 1, 1, 1);
    CHECK(physics3d::bounds_overlap(a, box(1.5f, 0, 0, 1, 1, 1)));
    CHECK_FALSE(physics3d::bounds_overlap(a, box(2.5f, 0, 0, 1, 1, 1)));
    CHECK(physics3d::bounds_overlap(a, sphere(1.5f, 0, 0, 1.0f)));
}

TEST_CASE("raycast_aabb reports the distance to the near face") {
    const physics3d::Aabb3D b = box(0, 0, 0, 1, 1, 1);
    const f32 distance = physics3d::raycast_aabb(Vec3{-5, 0, 0}, Vec3{1, 0, 0}, b);
    CHECK(distance == doctest::Approx(4.0f));
}

TEST_CASE("raycast_aabb misses when the ray points away") {
    const physics3d::Aabb3D b = box(0, 0, 0, 1, 1, 1);
    CHECK(physics3d::raycast_aabb(Vec3{5, 0, 0}, Vec3{1, 0, 0}, b) < 0.0f);
}

TEST_CASE("a ray that starts inside a shape hits at distance zero") {
    CHECK(physics3d::raycast_aabb(Vec3{0, 0, 0}, Vec3{1, 0, 0}, box(0, 0, 0, 1, 1, 1)) == doctest::Approx(0.0f));
    CHECK(physics3d::raycast_sphere(Vec3{0, 0, 0}, Vec3{1, 0, 0}, sphere(0, 0, 0, 1)) == doctest::Approx(0.0f));
}

TEST_CASE("raycast_sphere reports the near intersection") {
    CHECK(physics3d::raycast_sphere(Vec3{-5, 0, 0}, Vec3{1, 0, 0}, sphere(0, 0, 0, 1)) == doctest::Approx(4.0f));
}

TEST_CASE("the raycast normal points back towards the origin") {
    const physics3d::Aabb3D b = box(0, 0, 0, 1, 1, 1);
    const f32 distance = physics3d::raycast_aabb(Vec3{-5, 0, 0}, Vec3{1, 0, 0}, b);
    const Vec3 normal = physics3d::raycast_aabb_normal(Vec3{-5, 0, 0}, Vec3{1, 0, 0}, b, distance);
    CHECK(normal.x == doctest::Approx(-1.0f));
}

// ---------------------------------------------------------------------------
// Broad phase.
// ---------------------------------------------------------------------------

TEST_CASE("the 3D broad phase finds overlapping pairs and never drops one") {
    // Three boxes: 0 and 1 overlap, 2 is far away.
    std::vector<physics3d::Aabb3D> bounds = {
        box(0, 0, 0, 0.5f, 0.5f, 0.5f),
        box(0.5f, 0, 0, 0.5f, 0.5f, 0.5f),
        box(50, 0, 0, 0.5f, 0.5f, 0.5f),
    };
    physics3d::BroadPhase3D broad_phase;
    broad_phase.build(bounds);

    // The pair (0, 1) must be present; nothing may pair with 2.
    bool has_01 = false;
    for (const auto& pair : broad_phase.pairs()) {
        if (pair.first == 0 && pair.second == 1) {
            has_01 = true;
        }
        CHECK(pair.second != 2);
    }
    CHECK(has_01);

    // Every candidate must at least pass the bounds prefilter (the grid is a
    // superset, so we assert it contains the true pairs, not that it equals
    // them).
    for (const auto& pair : broad_phase.pairs()) {
        CHECK(physics3d::bounds_overlap(bounds[pair.first], bounds[pair.second]));
    }
}

TEST_CASE("the 3D broad phase matches a brute-force reference on a grid") {
    std::vector<physics3d::Aabb3D> bounds;
    for (int x = 0; x < 5; ++x) {
        for (int y = 0; y < 5; ++y) {
            for (int z = 0; z < 5; ++z) {
                bounds.push_back(box(static_cast<f32>(x) * 1.5f, static_cast<f32>(y) * 1.5f, static_cast<f32>(z) * 1.5f,
                                     0.6f, 0.6f, 0.6f));
            }
        }
    }
    physics3d::BroadPhase3D broad_phase;
    broad_phase.build(bounds);

    // Build the true overlap set by brute force.
    std::vector<std::pair<usize, usize>> truth;
    for (usize i = 0; i < bounds.size(); ++i) {
        for (usize j = i + 1; j < bounds.size(); ++j) {
            if (physics3d::bounds_overlap(bounds[i], bounds[j])) {
                truth.emplace_back(i, j);
            }
        }
    }
    std::sort(truth.begin(), truth.end());

    std::vector<std::pair<usize, usize>> candidates;
    for (const auto& pair : broad_phase.pairs()) {
        candidates.emplace_back(pair.first, pair.second);
    }
    // The grid is a superset: every true pair is a candidate.
    for (const auto& pair : truth) {
        CHECK(std::find(candidates.begin(), candidates.end(), pair) != candidates.end());
    }
}

TEST_CASE("an empty 3D broad phase yields no candidates") {
    physics3d::BroadPhase3D broad_phase;
    broad_phase.build({});
    CHECK(broad_phase.candidate_count() == 0);
}

// ---------------------------------------------------------------------------
// The solver: gravity, landing, restitution, stacking, static geometry.
// ---------------------------------------------------------------------------

TEST_CASE("gravity moves a dynamic body downwards") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0, 10, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    run(system, scene, 0.1f, 1);

    CHECK(node->transform().position.y < 10.0f);
    const auto* body = node->get_component<physics3d::RigidBody3D>();
    CHECK(body->velocity.y < 0.0f);
}

TEST_CASE("a body lands on a static floor and does not fall through") {
    Scene scene;
    add_floor(scene, 10.0f);
    Node* node = add_dynamic_box(scene, Vec3{0, 5, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 300);

    // The box half-extent is 0.5 and the floor top is at y = 0, so a resting
    // body settles at about y = 0.5 (within the penetration slop).
    CHECK(node->transform().position.y > 0.4f);
    CHECK(node->transform().position.y < 0.6f);
}

TEST_CASE("a box lands off-centre on a wide floor and comes to rest") {
    // The 2D solver took the contact point from the floor's centre line, which gave
    // an off-centre box a lever arm as long as its distance to the middle of the
    // floor; the impact impulse could not cancel the fall and the body sank while
    // spinning. The 3D solver had the same defect, so it is pinned here too.
    Scene scene;
    add_floor(scene, 10.0f); // top face at y = 0
    Node* node = add_dynamic_box(scene, Vec3{-2.0f, 5.0f, -2.0f}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 300);

    const auto* body = node->get_component<physics3d::RigidBody3D>();
    CHECK(node->transform().position.y > 0.4f);
    CHECK(node->transform().position.y < 0.6f);
    CHECK(std::abs(body->velocity.y) < 0.5f);
    // A flat landing must not spin it, and it must not slide off.
    CHECK(std::abs(body->angular_velocity.x) < 0.5f);
    CHECK(std::abs(body->angular_velocity.z) < 0.5f);
    CHECK(std::abs(node->transform().position.x + 2.0f) < 0.1f);
    CHECK(std::abs(node->transform().position.z + 2.0f) < 0.1f);
}

TEST_CASE("a static collider with no rigid body never moves") {
    Scene scene;
    Node* floor = add_floor(scene, 10.0f);
    add_dynamic_box(scene, Vec3{0, 5, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 300);

    CHECK(floor->transform().position.y == doctest::Approx(-0.5f));
    CHECK(floor->transform().position.x == doctest::Approx(0.0f));
}

TEST_CASE("a bouncy body reverses its vertical velocity on impact") {
    Scene scene;
    add_floor(scene, 10.0f);
    Node* node = add_dynamic_box(scene, Vec3{0, 2, 0}, 0.5f, 1.0f);
    node->get_component<physics3d::Collider3D>()->restitution = 1.0f;
    physics3d::Physics3DSystem system;

    // Fall until it is about to hit, then step once and check it bounces up.
    bool bounced = false;
    for (int i = 0; i < 400; ++i) {
        const f32 before = node->get_component<physics3d::RigidBody3D>()->velocity.y;
        system.update(step(1.0f / 60.0f), scene);
        const f32 after = node->get_component<physics3d::RigidBody3D>()->velocity.y;
        if (before < 0.0f && after > 0.0f) {
            bounced = true;
            break;
        }
    }
    CHECK(bounced);
}

TEST_CASE("a dead body does not bounce") {
    Scene scene;
    add_floor(scene, 10.0f);
    Node* node = add_dynamic_box(scene, Vec3{0, 2, 0}, 0.5f, 1.0f);
    node->get_component<physics3d::Collider3D>()->restitution = 0.0f;
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 400);

    // It has come to rest on the floor and is not moving.
    CHECK(node->transform().position.y > 0.4f);
    CHECK(node->transform().position.y < 0.6f);
    CHECK(std::abs(node->get_component<physics3d::RigidBody3D>()->velocity.y) < 0.5f);
}

TEST_CASE("two dynamic bodies pushed together separate") {
    Scene scene;
    Node* a = add_dynamic_box(scene, Vec3{-0.4f, 0, 0}, 0.5f, 1.0f);
    Node* b = add_dynamic_box(scene, Vec3{0.4f, 0, 0}, 0.5f, 1.0f);
    a->get_component<physics3d::RigidBody3D>()->affected_by_gravity = false;
    b->get_component<physics3d::RigidBody3D>()->affected_by_gravity = false;
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 30);

    // They were overlapping by 0.2; after resolving they are at least touching.
    CHECK(b->transform().position.x - a->transform().position.x >= 1.0f - 0.01f);
}

TEST_CASE("a sphere rests on a box floor") {
    Scene scene;
    add_floor(scene, 10.0f);
    Node* ball = add_dynamic_sphere(scene, Vec3{0, 3, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 300);

    CHECK(ball->transform().position.y > 0.4f);
    CHECK(ball->transform().position.y < 0.6f);
}

TEST_CASE("the system reports the contacts it resolved") {
    Scene scene;
    add_floor(scene, 10.0f);
    add_dynamic_box(scene, Vec3{0, 0.4f, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 5);

    CHECK(system.contact_count() >= 1);
}

TEST_CASE("a contact event is emitted when a body lands") {
    Scene scene;
    add_floor(scene, 10.0f);
    add_dynamic_box(scene, Vec3{0, 1.0f, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    bool began = false;
    for (int i = 0; i < 200 && !began; ++i) {
        system.update(step(1.0f / 60.0f), scene);
        for (const auto& event : system.contact_events()) {
            if (event.phase == physics3d::ContactPhase::Begin) {
                began = true;
            }
        }
    }
    CHECK(began);
}

TEST_CASE("a contact event carries the point and normal of the touch") {
    // A box falls onto a floor well away from the origin, so a point that was
    // never propagated (left at zero) is distinguishable from the real one. The
    // Begin event must report where the touch happened and the normal from the
    // first-ordered node towards the second, so a game can spawn an impact effect
    // at the point and orient it by the normal.
    Scene scene;
    add_floor(scene, 10.0f);
    add_dynamic_box(scene, Vec3{2.0f, 1.0f, -3.0f}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    physics3d::ContactEvent begin;
    bool saw_begin = false;
    for (int i = 0; i < 200 && !saw_begin; ++i) {
        system.update(step(1.0f / 60.0f), scene);
        for (const physics3d::ContactEvent& event : system.contact_events()) {
            if (event.phase == physics3d::ContactPhase::Begin) {
                begin = event;
                saw_begin = true;
            }
        }
    }
    REQUIRE(saw_begin);
    // The touch is on the floor's top face (y = 0) under the box's column.
    CHECK(begin.point.y == doctest::Approx(0.0f).epsilon(0.05));
    CHECK(begin.point.x == doctest::Approx(2.0f).epsilon(0.1));
    CHECK(begin.point.z == doctest::Approx(-3.0f).epsilon(0.1));
    // The normal is vertical, along the touching faces, and unit length.
    CHECK(std::abs(begin.normal.y) == doctest::Approx(1.0f));
    CHECK(begin.normal.length() == doctest::Approx(1.0f));
}

TEST_CASE("a non-positive delta time is a no-op") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0, 10, 0}, 0.5f, 1.0f);
    physics3d::Physics3DSystem system;

    system.update(step(0.0f), scene);
    CHECK(node->transform().position.y == doctest::Approx(10.0f));
    CHECK(system.contact_count() == 0);
}

TEST_CASE("an empty scene updates cleanly") {
    Scene scene;
    physics3d::Physics3DSystem system;
    system.update(step(1.0f / 60.0f), scene);
    CHECK(system.contact_count() == 0);
    CHECK(system.contact_event_count() == 0);
}

TEST_CASE("a kinematic body ignores gravity and stays put") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0, 5, 0}, 0.5f, 1.0f);
    node->get_component<physics3d::RigidBody3D>()->kinematic = true;
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 60);
    CHECK(node->transform().position.y == doctest::Approx(5.0f));
}

TEST_CASE("linear damping decays a body's speed") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0, 0, 0}, 0.5f, 1.0f);
    auto* body = node->get_component<physics3d::RigidBody3D>();
    body->affected_by_gravity = false;
    body->velocity = Vec3{10, 0, 0};
    body->linear_damping = 0.5f;
    physics3d::Physics3DSystem system;

    run(system, scene, 1.0f / 60.0f, 60);
    CHECK(body->velocity.x < 10.0f);
    CHECK(body->velocity.x > 0.0f);
}

// ---------------------------------------------------------------------------
// Collision filtering and triggers.
// ---------------------------------------------------------------------------

TEST_CASE("the 3D layer/mask rule is symmetric and default-open") {
    physics3d::Collider3D a;
    physics3d::Collider3D b;
    CHECK(a.can_collide_with(b));

    a.layer = 0x1u;
    a.mask = 0x1u;
    b.layer = 0x2u;
    b.mask = 0x2u;
    CHECK_FALSE(a.can_collide_with(b));

    b.mask = 0xFFFFFFFFu;
    a.mask = 0xFFFFFFFFu;
    CHECK(a.can_collide_with(b));
}

TEST_CASE("a filtered 3D pair passes through and reports no contact") {
    Scene scene;
    Node* floor = add_floor(scene, 20.0f);
    Node* body = add_dynamic_box(scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);

    floor->get_component<physics3d::Collider3D>()->layer = 0x1u;
    floor->get_component<physics3d::Collider3D>()->mask = 0x1u;
    body->get_component<physics3d::Collider3D>()->layer = 0x2u;
    body->get_component<physics3d::Collider3D>()->mask = 0x2u;

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 120);

    CHECK(body->transform().position.y < -1.0f);
    CHECK(system.contact_count() == 0);
    CHECK(system.contact_event_count() == 0);
}

TEST_CASE("a 3D trigger reports a contact but applies no impulse") {
    Scene scene;
    Node* floor = add_floor(scene, 20.0f);
    Node* body = add_dynamic_box(scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);
    floor->get_component<physics3d::Collider3D>()->is_trigger = true;

    physics3d::Physics3DSystem system;
    bool saw_begin = false;
    for (int i = 0; i < 120; ++i) {
        system.update(step(1.0f / 60.0f), scene);
        for (const physics3d::ContactEvent& event : system.contact_events()) {
            if (event.phase == physics3d::ContactPhase::Begin) {
                saw_begin = true;
            }
        }
    }

    CHECK(body->transform().position.y < -1.0f);
    CHECK(saw_begin);
}

TEST_CASE("a disabled 3D collider passes through a body that an enabled one stops") {
    // Baseline: an enabled floor stops the falling box.
    Scene enabled_scene;
    add_floor(enabled_scene, 20.0f);
    Node* stopped = add_dynamic_box(enabled_scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);

    physics3d::Physics3DSystem enabled_system;
    run(enabled_system, enabled_scene, 1.0f / 60.0f, 300);
    CHECK(stopped->transform().position.y > 0.4f);
    CHECK(enabled_system.contact_count() >= 1);

    // The same floor disabled: no contact, no trigger event, no response.
    Scene disabled_scene;
    Node* floor = add_floor(disabled_scene, 20.0f);
    floor->get_component<physics3d::Collider3D>()->enabled = false;
    Node* falling = add_dynamic_box(disabled_scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);

    physics3d::Physics3DSystem disabled_system;
    bool saw_event = false;
    for (int i = 0; i < 300; ++i) {
        disabled_system.update(step(1.0f / 60.0f), disabled_scene);
        saw_event = saw_event || disabled_system.contact_event_count() > 0;
    }
    CHECK(falling->transform().position.y < -1.0f);
    CHECK(disabled_system.contact_count() == 0);
    CHECK_FALSE(saw_event);
}

TEST_CASE("re-enabling a 3D collider restores collisions on the next step") {
    Scene scene;
    add_floor(scene, 20.0f);
    Node* body = add_dynamic_box(scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);
    auto* collider = body->get_component<physics3d::Collider3D>();
    collider->enabled = false;

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 30);
    REQUIRE(body->transform().position.y > 1.0f); // still above the floor

    collider->enabled = true;
    run(system, scene, 1.0f / 60.0f, 300);
    CHECK(body->transform().position.y > 0.4f);
    CHECK(system.contact_count() >= 1);
}

// ---------------------------------------------------------------------------
// Queries.
// ---------------------------------------------------------------------------

TEST_CASE("scene raycast returns the nearest collider and its hit point") {
    Scene scene;
    add_dynamic_box(scene, Vec3{5, 0, 0}, 1.0f, 1.0f);
    add_dynamic_box(scene, Vec3{10, 0, 0}, 1.0f, 1.0f);

    const physics3d::RaycastHit hit = physics3d::raycast(scene, Vec3{0, 0, 0}, Vec3{1, 0, 0});
    REQUIRE(hit.hit);
    CHECK(hit.distance == doctest::Approx(4.0f));
    CHECK(hit.point.x == doctest::Approx(4.0f));
}

TEST_CASE("scene raycast respects a max distance") {
    Scene scene;
    add_dynamic_box(scene, Vec3{5, 0, 0}, 1.0f, 1.0f);
    const physics3d::RaycastHit hit = physics3d::raycast(scene, Vec3{0, 0, 0}, Vec3{1, 0, 0}, 2.0f);
    CHECK_FALSE(hit.hit);
}

TEST_CASE("overlap_sphere finds colliders inside the query") {
    Scene scene;
    add_dynamic_box(scene, Vec3{0, 0, 0}, 0.5f, 1.0f);
    add_dynamic_box(scene, Vec3{10, 0, 0}, 0.5f, 1.0f);

    std::vector<physics3d::OverlapHit> hits;
    const usize count = physics3d::overlap_sphere(scene, Vec3{0.5f, 0, 0}, 0.5f, hits);
    CHECK(count == 1);
    CHECK(hits.size() == 1);
}

TEST_CASE("overlap_point reports a collider containing the point") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0, 0, 0}, 1.0f, 1.0f);
    physics3d::OverlapHit hit;
    CHECK(physics3d::overlap_point(scene, Vec3{0.2f, 0.2f, 0.2f}, &hit));
    CHECK(hit.node == node);
    CHECK_FALSE(physics3d::overlap_point(scene, Vec3{5, 5, 5}, nullptr));
}

// ---------------------------------------------------------------------------
// Reflection and serialization.
// ---------------------------------------------------------------------------

TEST_CASE("the 3D physics components are registered with reflection") {
    reflect::register_physics3d_types();
    const reflect::Registry& registry = reflect::Registry::instance();
    CHECK(registry.contains("Collider3D"));
    CHECK(registry.contains("RigidBody3D"));
}

TEST_CASE("a 3D collider and rigid body round-trip through the serializer") {
    reflect::register_builtin_types();
    reflect::register_physics3d_types();

    Scene scene;
    Node* node = scene.create_node("Crate");
    auto* collider = node->add_component<physics3d::Collider3D>();
    collider->shape = physics3d::ShapeType3D::Sphere;
    collider->radius = 1.25f;
    collider->half_extent = Vec3{1.0f, 2.0f, 3.0f};
    collider->restitution = 0.4f;
    collider->restitution_threshold = 0.75f;
    collider->friction = 0.2f;
    collider->enabled = false;
    auto* body = node->add_component<physics3d::RigidBody3D>();
    body->velocity = Vec3{3.0f, -2.0f, 1.5f};
    body->mass = 2.5f;
    body->kinematic = true;
    body->affected_by_gravity = false;

    auto json = serialization::scene::to_json(scene);
    REQUIRE(json);

    Scene loaded;
    REQUIRE_FALSE(serialization::scene::from_json(json.value(), loaded));

    Node* loaded_node = loaded.find_node_by_name("Crate");
    REQUIRE(loaded_node != nullptr);

    const auto* loaded_collider = loaded_node->get_component<physics3d::Collider3D>();
    REQUIRE(loaded_collider != nullptr);
    CHECK(loaded_collider->shape == physics3d::ShapeType3D::Sphere);
    CHECK(loaded_collider->radius == doctest::Approx(1.25f));
    CHECK(loaded_collider->half_extent.y == doctest::Approx(2.0f));
    CHECK(loaded_collider->restitution == doctest::Approx(0.4f));
    CHECK(loaded_collider->restitution_threshold == doctest::Approx(0.75f));
    CHECK(loaded_collider->friction == doctest::Approx(0.2f));
    CHECK(loaded_collider->enabled == false);

    const auto* loaded_body = loaded_node->get_component<physics3d::RigidBody3D>();
    REQUIRE(loaded_body != nullptr);
    CHECK(loaded_body->velocity.x == doctest::Approx(3.0f));
    CHECK(loaded_body->velocity.y == doctest::Approx(-2.0f));
    CHECK(loaded_body->velocity.z == doctest::Approx(1.5f));
    CHECK(loaded_body->mass == doctest::Approx(2.5f));
    CHECK(loaded_body->kinematic == true);
    CHECK(loaded_body->affected_by_gravity == false);
}

// ---------------------------------------------------------------------------
// Distance joints: the pure row, then the system wiring.
// ---------------------------------------------------------------------------

namespace {

physics3d::JointBody3D joint_body(f32 x, f32 y, f32 z, f32 inv_mass) {
    physics3d::JointBody3D body;
    body.position = Vec3{x, y, z};
    body.inv_mass = inv_mass;
    return body;
}

} // namespace

TEST_CASE("a distance row points its Jacobian from A to B") {
    const physics3d::JointBody3D a = joint_body(0, 0, 0, 1.0f);
    const physics3d::JointBody3D b = joint_body(2, 0, 0, 1.0f);
    physics3d::DistanceJoint3DParams params;
    params.rest_length = 2.0f;

    auto row = physics3d::build_distance_row(a, b, params, 1.0f / 60.0f);
    REQUIRE(row);
    CHECK(row.value().jacobian_a.x == doctest::Approx(-1.0f));
    CHECK(row.value().jacobian_b.x == doctest::Approx(1.0f));
    // Two equal masses: the effective mass is 1 / (1 + 1) = 0.5.
    CHECK(row.value().effective_mass == doctest::Approx(0.5f));
    // A rigid rod with no error needs no positional correction.
    CHECK(row.value().position_error == doctest::Approx(0.0f));
}

TEST_CASE("a coincident distance joint is unsolvable") {
    const physics3d::JointBody3D a = joint_body(1, 1, 1, 1.0f);
    const physics3d::JointBody3D b = joint_body(1, 1, 1, 1.0f);
    physics3d::DistanceJoint3DParams params;
    CHECK_FALSE(physics3d::build_distance_row(a, b, params, 1.0f / 60.0f));
}

TEST_CASE("a distance joint between two static bodies is unsolvable") {
    const physics3d::JointBody3D a = joint_body(0, 0, 0, 0.0f);
    const physics3d::JointBody3D b = joint_body(1, 0, 0, 0.0f);
    physics3d::DistanceJoint3DParams params;
    CHECK_FALSE(physics3d::build_distance_row(a, b, params, 1.0f / 60.0f));
}

TEST_CASE("applying a distance row pulls a stretched joint back together") {
    physics3d::JointBody3D a = joint_body(0, 0, 0, 1.0f);
    physics3d::JointBody3D b = joint_body(3, 0, 0, 1.0f);
    physics3d::DistanceJoint3DParams params;
    params.rest_length = 1.0f;

    auto row = physics3d::build_distance_row(a, b, params, 1.0f / 60.0f);
    REQUIRE(row);
    physics3d::ConstraintRow3D distance_row = row.value();
    physics3d::apply_row(distance_row, a, b);
    physics3d::apply_row_position(distance_row, a, b);

    // Stretched to 3 with a rest length of 1: the rod pulls them together, so A
    // moves towards +x and B towards -x.
    CHECK(a.position.x > 0.0f);
    CHECK(b.position.x < 3.0f);
    CHECK((b.position - a.position).length() < 3.0f);
}

TEST_CASE("a distance joint holds a dynamic body at the pivot's distance") {
    Scene scene;
    Node* pivot = scene.create_node("Pivot");
    pivot->transform().position = Vec3{0, 0, 0};
    Node* bob = add_dynamic_sphere(scene, Vec3{2, 0, 0}, 0.25f, 1.0f);

    Node* joint_node = scene.create_node("Rope");
    auto* joint = joint_node->add_component<physics3d::DistanceJoint3D>();
    joint->body_a = pivot->id();
    joint->body_b = bob->id();
    joint->rest_length = 2.0f;

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 120);

    // The rod keeps the distance near the rest length while gravity swings the
    // bob down; the bob cannot simply fall away from the pivot.
    const f32 distance = (bob->transform().position - pivot->transform().position).length();
    CHECK(distance == doctest::Approx(2.0f).epsilon(0.1));
    CHECK(system.joint_count() == 1);
}

TEST_CASE("a revolute joint swings a bob about a fixed pivot and it settles below") {
    Scene scene;
    Node* pivot = scene.create_node("Pivot");
    pivot->transform().position = Vec3{0.0f, 0.0f, 0.0f};

    // A point mass with an explicit moment of inertia. The joint pins a point 1
    // unit from the centre, so I = m r^2 = 1 lets the bob rotate about the pin;
    // with no collider the joint is the only thing acting on the body.
    Node* bob = scene.create_node("Bob");
    auto* body = bob->add_component<physics3d::RigidBody3D>();
    body->mass = 1.0f;
    body->inertia = 1.0f;
    body->affected_by_gravity = true;
    // Damping so the swing loses energy and settles instead of ringing forever.
    body->linear_damping = 1.0f;
    body->angular_damping = 1.0f;
    // Starts level with the pivot, so gravity has a lever to turn it.
    bob->transform().position = Vec3{1.0f, 0.0f, 0.0f};

    Node* host = scene.create_node("Hinge");
    auto* joint = host->add_component<physics3d::RevoluteJoint3D>();
    joint->body_a = pivot->id();
    joint->body_b = bob->id();
    // Pin the bob's left end (1 unit from its centre) to the pivot, so the bob
    // hangs and swings rather than spinning about a point at its own centre.
    joint->anchor_b = Vec3{-1.0f, 0.0f, 0.0f};

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 60); // 1 second

    CHECK(system.joint_count() == 1);
    // The bob swung down from level: it is now below the pivot.
    CHECK(bob->transform().position.y < 0.0f);

    run(system, scene, 1.0f / 60.0f, 600); // 10 more seconds, to rest

    // It hangs below the pivot at the pinned radius, and has come to rest.
    const Vec3 offset = bob->transform().position - pivot->transform().position;
    CHECK(offset.length() == doctest::Approx(1.0f).epsilon(0.1));
    CHECK(offset.y == doctest::Approx(-1.0f).epsilon(0.15));
    CHECK(std::abs(offset.x) < 0.15f);
    CHECK(body->velocity.length() < 0.1f);
    CHECK(body->angular_velocity.length() < 0.1f);

    // The anchor stayed pinned: the bob's left end is still at the pivot.
    const Vec3 anchor = bob->transform().position +
                        physics3d::rotate_by_quat(joint->anchor_b, Quat::from_euler(bob->transform().rotation));
    CHECK(anchor.length() < 0.1f);
}

TEST_CASE("a joint with a nil body reference is skipped") {
    Scene scene;
    Node* joint_node = scene.create_node("Broken");
    joint_node->add_component<physics3d::DistanceJoint3D>();

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 10);
    CHECK(system.joint_count() == 0);
}

TEST_CASE("a joint connects a body to itself is skipped") {
    Scene scene;
    Node* body = add_dynamic_sphere(scene, Vec3{0, 0, 0}, 0.5f, 1.0f);
    Node* joint_node = scene.create_node("Self");
    auto* joint = joint_node->add_component<physics3d::DistanceJoint3D>();
    joint->body_a = body->id();
    joint->body_b = body->id();

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 10);
    CHECK(system.joint_count() == 0);
}

TEST_CASE("a joint pulls on a body that has no collider") {
    // A bare pivot (no collider, no rigid body) and a colliderless dynamic mass
    // connected by a joint: the mass is simulated because it has a rigid body,
    // and the joint holds it.
    Scene scene;
    Node* pivot = scene.create_node("Pivot");
    pivot->transform().position = Vec3{0, 0, 0};
    Node* mass = scene.create_node("Mass");
    mass->transform().position = Vec3{4, 0, 0};
    auto* body = mass->add_component<physics3d::RigidBody3D>();
    body->mass = 1.0f;
    body->affected_by_gravity = false;

    Node* joint_node = scene.create_node("Rod");
    auto* joint = joint_node->add_component<physics3d::DistanceJoint3D>();
    joint->body_a = pivot->id();
    joint->body_b = mass->id();
    joint->rest_length = 1.0f;

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 120);

    CHECK(system.joint_count() == 1);
    CHECK((mass->transform().position - pivot->transform().position).length() == doctest::Approx(1.0f).epsilon(0.1));
}

TEST_CASE("a spring joint with stiffness is soft") {
    physics3d::JointBody3D a = joint_body(0, 0, 0, 0.0f);
    physics3d::JointBody3D b = joint_body(3, 0, 0, 1.0f);
    physics3d::DistanceJoint3DParams params;
    params.rest_length = 1.0f;
    params.stiffness = 2.0f;
    params.damping = 0.0f;

    auto row = physics3d::build_distance_row(a, b, params, 1.0f / 60.0f);
    REQUIRE(row);
    // A spring acts through the velocity bias and leaves position to it, so it
    // carries no direct positional correction.
    CHECK(row.value().position_factor == doctest::Approx(0.0f));
    CHECK(row.value().bias != doctest::Approx(0.0f));
}

TEST_CASE("a distance joint round-trips through the serializer") {
    reflect::register_builtin_types();
    reflect::register_physics3d_types();

    Scene scene;
    Node* a = scene.create_node("A");
    Node* b = scene.create_node("B");
    Node* joint_node = scene.create_node("Joint");
    auto* joint = joint_node->add_component<physics3d::DistanceJoint3D>();
    joint->body_a = a->id();
    joint->body_b = b->id();
    joint->rest_length = 3.5f;
    joint->stiffness = 4.0f;
    joint->damping = 0.25f;

    auto json = serialization::scene::to_json(scene);
    REQUIRE(json);

    Scene loaded;
    REQUIRE_FALSE(serialization::scene::from_json(json.value(), loaded));

    Node* loaded_joint = loaded.find_node_by_name("Joint");
    REQUIRE(loaded_joint != nullptr);
    const auto* loaded_component = loaded_joint->get_component<physics3d::DistanceJoint3D>();
    REQUIRE(loaded_component != nullptr);
    CHECK(loaded_component->body_a == a->id());
    CHECK(loaded_component->body_b == b->id());
    CHECK(loaded_component->rest_length == doctest::Approx(3.5f));
    CHECK(loaded_component->stiffness == doctest::Approx(4.0f));
    CHECK(loaded_component->damping == doctest::Approx(0.25f));
}

TEST_CASE("the 3D distance joint is registered with reflection") {
    reflect::register_physics3d_types();
    CHECK(reflect::Registry::instance().contains("DistanceJoint3D"));
}

TEST_CASE("a revolute joint round-trips through the serializer") {
    reflect::register_builtin_types();
    reflect::register_physics3d_types();

    Scene scene;
    Node* a = scene.create_node("A");
    Node* b = scene.create_node("B");
    Node* joint_node = scene.create_node("Hinge");
    auto* joint = joint_node->add_component<physics3d::RevoluteJoint3D>();
    joint->body_a = a->id();
    joint->body_b = b->id();
    joint->anchor_a = Vec3{0.25f, -0.5f, 0.75f};
    joint->anchor_b = Vec3{-1.0f, 0.0f, 0.5f};

    auto json = serialization::scene::to_json(scene);
    REQUIRE(json);

    Scene loaded;
    REQUIRE_FALSE(serialization::scene::from_json(json.value(), loaded));

    Node* loaded_joint = loaded.find_node_by_name("Hinge");
    REQUIRE(loaded_joint != nullptr);
    const auto* loaded_component = loaded_joint->get_component<physics3d::RevoluteJoint3D>();
    REQUIRE(loaded_component != nullptr);
    CHECK(loaded_component->body_a == a->id());
    CHECK(loaded_component->body_b == b->id());
    CHECK(loaded_component->anchor_a.x == doctest::Approx(0.25f));
    CHECK(loaded_component->anchor_a.y == doctest::Approx(-0.5f));
    CHECK(loaded_component->anchor_a.z == doctest::Approx(0.75f));
    CHECK(loaded_component->anchor_b.x == doctest::Approx(-1.0f));
    CHECK(loaded_component->anchor_b.z == doctest::Approx(0.5f));
}

TEST_CASE("the 3D revolute joint is registered with reflection") {
    reflect::register_physics3d_types();
    CHECK(reflect::Registry::instance().contains("RevoluteJoint3D"));
}

// ---------------------------------------------------------------------------
// Oriented box collision (ADR-0043's remaining refinement): a rotated box must
// collide as its true shape, not as its unrotated bounding box.
// ---------------------------------------------------------------------------

physics3d::Obb3D oriented_box(const Vec3& center, const Vec3& half, const Quat& orientation) {
    return physics3d::Obb3D{center, half, orientation};
}

TEST_CASE("two axis-aligned oriented boxes match the axis-aligned test") {
    const physics3d::Obb3D a = oriented_box(Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.5f, 0.5f, 0.5f}, Quat::identity());
    const physics3d::Obb3D b = oriented_box(Vec3{0.75f, 0.0f, 0.0f}, Vec3{0.5f, 0.5f, 0.5f}, Quat::identity());
    const physics3d::Contact3D contact = physics3d::intersect(a, b);
    REQUIRE(contact.overlapping);
    // The boxes overlap by 0.25 on x; the normal points from A towards B, +x.
    CHECK(contact.penetration == doctest::Approx(0.25f));
    CHECK(contact.normal.x == doctest::Approx(1.0f));
}

TEST_CASE("a rotated box collides as its true shape, not its bounding box") {
    // A is a 1x1x1 box rotated 45 degrees about z, so its bounding box is
    // sqrt(2) wide. B is a small box placed in the corner the rotated box no
    // longer reaches: the axis-aligned bounds would overlap, but the true
    // rotated shape does not. This is exactly the false positive the oriented
    // test removes.
    const Quat rotated = Quat::from_axis_angle(Vec3{0.0f, 0.0f, 1.0f}, 0.785398f); // 45 degrees
    const physics3d::Obb3D a = oriented_box(Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.5f, 0.5f, 0.5f}, rotated);
    // The corner of the bounding box is at (0.707, 0.707); the true corner is at
    // (0.707, 0). Place B near the bounding-box corner, outside the diamond.
    const physics3d::Obb3D b = oriented_box(Vec3{0.65f, 0.65f, 0.0f}, Vec3{0.05f, 0.05f, 0.05f}, Quat::identity());

    // The axis-aligned bounds do overlap (a false positive)...
    CHECK(physics3d::bounds_overlap(physics3d::Aabb3D{Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.707f, 0.707f, 0.5f}},
                                    physics3d::Aabb3D{Vec3{0.65f, 0.65f, 0.0f}, Vec3{0.05f, 0.05f, 0.05f}}));
    // ...but the oriented test correctly reports no contact.
    const physics3d::Contact3D contact = physics3d::intersect(a, b);
    CHECK_FALSE(contact.overlapping);
}

TEST_CASE("a rotated box and a sphere use the true rotated surface") {
    // A unit cube rotated 45 degrees about z is a diamond with half-diagonal
    // sqrt(2)/2 ~ 0.707, so the point (0.5, 0.5) is inside its bounding box but
    // outside the true shape (0.5 + 0.5 = 1.0 > 0.707).
    const Quat rotated = Quat::from_axis_angle(Vec3{0.0f, 0.0f, 1.0f}, 0.785398f);
    const physics3d::Obb3D diamond = oriented_box(Vec3{0.0f, 0.0f, 0.0f}, Vec3{0.5f, 0.5f, 0.5f}, rotated);

    // A sphere just inside the diamond edge touches.
    const physics3d::Sphere3D touching = sphere(0.4f, 0.4f, 0.0f, 0.1f);
    CHECK(physics3d::intersect(touching, diamond).overlapping);

    // A sphere at the bounding-box corner misses the true rotated shape.
    const physics3d::Sphere3D missing = sphere(0.5f, 0.5f, 0.0f, 0.05f);
    CHECK_FALSE(physics3d::intersect(missing, diamond).overlapping);
}

TEST_CASE("a rotated box resting on a floor does not sink through it") {
    Scene scene;
    add_floor(scene, 20.0f); // top face at y = 0
    Node* crate = add_dynamic_box(scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);
    // Rotate the crate 45 degrees about z, so it rests on an edge. Its lowest
    // point is at centre.y - sqrt(2)/2, so a settled crate's centre sits at
    // sqrt(2)/2 ~ 0.707 above the floor.
    crate->transform().rotation = Vec3{0.0f, 0.0f, 0.785398f};

    physics3d::Physics3DSystem physics;
    for (int i = 0; i < 600; ++i) {
        physics.update(step(1.0f / 60.0f), scene);
    }

    // The crate rests above the floor, not through it: its centre is at least a
    // half-diagonal up (0.707) and not implausibly high.
    CHECK(crate->transform().position.y > 0.6f);
    CHECK(crate->transform().position.y < 1.2f);
}

// ---------------------------------------------------------------------------
// Continuous collision detection (ADR-0043's remaining refinement): a fast body
// must not tunnel through a thin static wall between two steps.
// ---------------------------------------------------------------------------

namespace {

// A thin static wall: a tall, thin box collider with no rigid body. A body
// moving fast along x would cross it entirely within one step.
Node* add_thin_wall(Scene& scene, f32 x, f32 half_thickness, f32 half_span) {
    Node* node = scene.create_node("Wall");
    auto* collider = node->add_component<physics3d::Collider3D>();
    collider->shape = physics3d::ShapeType3D::Box;
    collider->half_extent = Vec3{half_thickness, half_span, half_span};
    node->transform().position = Vec3{x, 0.0f, 0.0f};
    return node;
}

} // namespace

TEST_CASE("sweep_shape reports the first touch time along the motion") {
    // A one-unit box moving right by ten units towards a target centred at
    // x = 5. The moving half-extent is 0.5, the target's is 0.5, so the surfaces
    // touch when the centres are one unit apart: the mover's centre reaches
    // x = 4, which is 4 units of the 10-unit motion, i.e. t = 0.4.
    const physics3d::Aabb3D mover = box(0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Aabb3D target = box(5.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Sweep3D sweep = physics3d::sweep_shape(mover, Vec3{10.0f, 0.0f, 0.0f}, target);

    REQUIRE(sweep.hit);
    CHECK(sweep.time == doctest::Approx(0.4f));
    // The normal points back towards the mover: -x.
    CHECK(sweep.normal.x == doctest::Approx(-1.0f));
    CHECK(sweep.normal.y == doctest::Approx(0.0f));
    CHECK(sweep.normal.z == doctest::Approx(0.0f));
}

TEST_CASE("sweep_shape reports the entry axis for a motion along z") {
    const physics3d::Aabb3D mover = box(0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Aabb3D target = box(0.0f, 0.0f, 5.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Sweep3D sweep = physics3d::sweep_shape(mover, Vec3{0.0f, 0.0f, 10.0f}, target);

    REQUIRE(sweep.hit);
    CHECK(sweep.time == doctest::Approx(0.4f));
    // The normal is on the z axis and points back towards the mover.
    CHECK(sweep.normal.z == doctest::Approx(-1.0f));
    CHECK(sweep.normal.x == doctest::Approx(0.0f));
    CHECK(sweep.normal.y == doctest::Approx(0.0f));
}

TEST_CASE("sweep_shape misses a target the motion never reaches") {
    const physics3d::Aabb3D mover = box(0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Aabb3D target = box(5.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    // A short motion that stops well short of the target.
    const physics3d::Sweep3D sweep = physics3d::sweep_shape(mover, Vec3{1.0f, 0.0f, 0.0f}, target);
    CHECK_FALSE(sweep.hit);
}

TEST_CASE("sweep_shape reports an overlap at the start as time zero") {
    const physics3d::Aabb3D mover = box(0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Aabb3D target = box(0.25f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f);
    const physics3d::Sweep3D sweep = physics3d::sweep_shape(mover, Vec3{10.0f, 0.0f, 0.0f}, target);
    REQUIRE(sweep.hit);
    CHECK(sweep.time == doctest::Approx(0.0f));
}

TEST_CASE("a fast body is stopped by a thin wall it would tunnel through") {
    Scene scene;
    // A wall a hair thick at x = 5. A bullet moving at 600 units/s crosses 10
    // units in one 1/60 s step, far past the wall, so the discrete pass alone
    // would let it through.
    add_thin_wall(scene, 5.0f, 0.05f, 5.0f);
    Node* bullet = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.1f, 1.0f);
    auto* body = bullet->get_component<physics3d::RigidBody3D>();
    body->velocity = Vec3{600.0f, 0.0f, 0.0f};
    body->affected_by_gravity = false;
    body->wake();

    physics3d::Physics3DSystem physics;
    physics.gravity = Vec3{0.0f, 0.0f, 0.0f};

    bool clamped = false;
    for (int i = 0; i < 3; ++i) {
        physics.update(step(1.0f / 60.0f), scene);
        clamped = clamped || physics.continuous_hit_count() > 0;
    }

    // The bullet was clamped at the wall and did not appear on the far side.
    CHECK(clamped);
    CHECK(bullet->transform().position.x < 5.0f);
    // It is at the wall's near surface, not short of it or through it: the wall
    // face is at x = 4.95 and the bullet's half-width is 0.1, so its centre
    // rests at 4.85.
    CHECK(bullet->transform().position.x > 4.7f);
    CHECK(bullet->transform().position.x <= 4.86f);
}

TEST_CASE("a slow body against a wall is resolved by the discrete pass, not the sweep") {
    Scene scene;
    add_thin_wall(scene, 5.0f, 0.5f, 5.0f);
    Node* box_node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
    auto* body = box_node->get_component<physics3d::RigidBody3D>();
    body->velocity = Vec3{24.0f, 0.0f, 0.0f}; // 0.4 units per step: below the body's own size
    body->affected_by_gravity = false;
    body->wake();

    physics3d::Physics3DSystem physics;
    physics.gravity = Vec3{0.0f, 0.0f, 0.0f};

    bool any_sweep = false;
    for (int i = 0; i < 60; ++i) {
        physics.update(step(1.0f / 60.0f), scene);
        any_sweep = any_sweep || physics.continuous_hit_count() > 0;
    }

    // The body stopped at the wall (its half-width plus the wall's is 1.0, so
    // its centre rests near x = 4.0) and the continuous pass never fired, because
    // the motion per step was smaller than the body.
    CHECK(box_node->transform().position.x < 4.2f);
    CHECK(box_node->transform().position.x > 3.5f);
    CHECK_FALSE(any_sweep);
}

TEST_CASE("a spinning 3D body is stopped from sweeping a corner through a thin wall") {
    Scene scene;
    // A long thin bar lying along +x, and a thin ledge just inside the circle
    // its tips trace (radius 2, at y = 1.99). Lying flat the bar is clear of the
    // ledge, and a half-turn later it is clear again, so the discrete pass sees
    // no overlap at either endpoint: the tips' arc is the only place the two
    // meet, which the linear sweep (following the centre) cannot see either.
    Node* bar_node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 1.0f, 1.0f);
    auto* bar_collider = bar_node->get_component<physics3d::Collider3D>();
    bar_collider->half_extent = Vec3{2.0f, 0.05f, 0.05f};
    auto* bar = bar_node->get_component<physics3d::RigidBody3D>();
    bar->affected_by_gravity = false;
    // A full half-turn in one step about z: the tips sweep right over the ledge
    // between the two endpoint orientations.
    bar->angular_velocity = Vec3{0.0f, 0.0f, 60.0f * 3.14159265f};
    bar->wake();

    Node* ledge = scene.create_node("Ledge");
    auto* ledge_collider = ledge->add_component<physics3d::Collider3D>();
    ledge_collider->shape = physics3d::ShapeType3D::Box;
    ledge_collider->half_extent = Vec3{0.5f, 0.005f, 0.5f};
    ledge->transform().position = Vec3{0.0f, 1.99f, 0.0f};

    physics3d::Physics3DSystem physics;
    physics.gravity = Vec3{0.0f, 0.0f, 0.0f};

    physics.update(step(1.0f / 60.0f), scene);

    // The turn was caught partway round, so the bar never completed the
    // half-turn past the ledge. Without the rotational sweep the bar would spin
    // on to about 2.0 rad (its flat endpoints miss the ledge, so the discrete
    // pass would leave it there); the sweep clamps it near a quarter turn.
    CHECK(physics.continuous_hit_count() > 0);
    CHECK(bar_node->transform().rotation.z < 1.8f);
}

TEST_CASE("a spinning 3D sphere is not swept for rotation, which cannot tunnel one") {
    Scene scene;
    // A sphere's shape does not change as it turns, so rotation alone can never
    // tunnel it and the rotational sweep must not fire. A fast spin with no
    // linear motion leaves the pass with nothing to do.
    Node* ball = add_dynamic_sphere(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
    auto* body = ball->get_component<physics3d::RigidBody3D>();
    body->affected_by_gravity = false;
    body->angular_velocity = Vec3{0.0f, 0.0f, 60.0f * 3.14159265f};
    body->wake();

    Node* ledge = scene.create_node("Ledge");
    auto* ledge_collider = ledge->add_component<physics3d::Collider3D>();
    ledge_collider->shape = physics3d::ShapeType3D::Box;
    ledge_collider->half_extent = Vec3{0.5f, 0.005f, 0.5f};
    ledge->transform().position = Vec3{0.0f, 1.99f, 0.0f};

    physics3d::Physics3DSystem physics;
    physics.gravity = Vec3{0.0f, 0.0f, 0.0f};

    physics.update(step(1.0f / 60.0f), scene);

    CHECK(physics.continuous_hit_count() == 0);
}

// ---------------------------------------------------------------------------
// Restitution threshold in 3D: a barely-approaching pair does not bounce, so a
// bouncy body comes to rest instead of buzzing; a real impact still bounces.
// ---------------------------------------------------------------------------

TEST_CASE("a perfectly bouncy 3D body resting on the floor settles instead of buzzing") {
    Scene scene;
    add_floor(scene, 20.0f); // top face at y = 0
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.5f, 0.0f}, 0.5f, 1.0f);
    node->get_component<physics3d::Collider3D>()->restitution = 1.0f;
    node->get_component<physics3d::RigidBody3D>()->can_sleep = false;

    physics3d::Physics3DSystem system;
    auto* body = node->get_component<physics3d::RigidBody3D>();
    for (int i = 0; i < 300; ++i) {
        system.update(step(1.0f / 60.0f), scene);
    }
    f32 peak_speed = 0.0f;
    for (int i = 0; i < 120; ++i) {
        system.update(step(1.0f / 60.0f), scene);
        peak_speed = std::max(peak_speed, std::abs(body->velocity.y));
    }

    CHECK(peak_speed < 0.05f);
}

TEST_CASE("a per-collider restitution threshold suppresses a bounce the default allows") {
    // One body per scene: each run differs only in the cutoff its collider
    // authors, so the comparison is not entangled with how a second body
    // perturbs the pair solve.
    auto peak_upward = [](f32 threshold) {
        Scene scene;
        add_floor(scene, 20.0f);
        Node* node = add_dynamic_box(scene, Vec3{0.0f, 4.0f, 0.0f}, 0.5f, 1.0f);
        auto* collider = node->get_component<physics3d::Collider3D>();
        collider->restitution = 1.0f;
        collider->restitution_threshold = threshold;

        physics3d::Physics3DSystem system;
        f32 peak = 0.0f;
        for (int i = 0; i < 300; ++i) {
            system.update(step(1.0f / 60.0f), scene);
            peak = std::max(peak, node->get_component<physics3d::RigidBody3D>()->velocity.y);
        }
        return peak;
    };

    // The default cutoff lets the impact bounce; a cutoff no impact here can
    // reach lands the body dead.
    CHECK(peak_upward(-1.0f) > 2.0f);
    CHECK(peak_upward(100.0f) < 0.5f);
}

TEST_CASE("a collider that sets no restitution threshold falls back to the world's") {
    Scene scene;
    add_floor(scene, 20.0f);
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 4.0f, 0.0f}, 0.5f, 1.0f);
    node->get_component<physics3d::Collider3D>()->restitution = 1.0f; // cutoff left unset

    physics3d::Physics3DSystem system;
    system.restitution_threshold = 100.0f; // the world's, which no impact here reaches
    f32 peak_upward = 0.0f;
    for (int i = 0; i < 300; ++i) {
        system.update(step(1.0f / 60.0f), scene);
        peak_upward = std::max(peak_upward, node->get_component<physics3d::RigidBody3D>()->velocity.y);
    }
    CHECK(peak_upward < 0.5f);
}

TEST_CASE("a real 3D impact still bounces with restitution") {
    Scene scene;
    add_floor(scene, 20.0f);
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 4.0f, 0.0f}, 0.5f, 1.0f);
    node->get_component<physics3d::Collider3D>()->restitution = 1.0f;

    physics3d::Physics3DSystem system;
    bool bounced = false;
    for (int i = 0; i < 300 && !bounced; ++i) {
        system.update(step(1.0f / 60.0f), scene);
        if (node->get_component<physics3d::RigidBody3D>()->velocity.y > 2.0f) {
            bounced = true;
        }
    }
    CHECK(bounced);
}

// ---------------------------------------------------------------------------
// Gravity scale: a per-body multiplier on world gravity.
// ---------------------------------------------------------------------------

TEST_CASE("a 3D body with a gravity scale of two falls twice as fast") {
    Scene scene;
    Node* normal = add_dynamic_box(scene, Vec3{0.0f, 10.0f, 0.0f}, 0.5f, 1.0f);
    Node* heavy = add_dynamic_box(scene, Vec3{4.0f, 10.0f, 0.0f}, 0.5f, 1.0f);
    heavy->get_component<physics3d::RigidBody3D>()->gravity_scale = 2.0f;

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 30);

    const f32 normal_fall = 10.0f - normal->transform().position.y;
    const f32 heavy_fall = 10.0f - heavy->transform().position.y;
    CHECK(heavy_fall == doctest::Approx(2.0f * normal_fall).epsilon(0.01));
}

TEST_CASE("a 3D body with a gravity scale of zero does not fall") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 10.0f, 0.0f}, 0.5f, 1.0f);
    node->get_component<physics3d::RigidBody3D>()->gravity_scale = 0.0f;

    physics3d::Physics3DSystem system;
    run(system, scene, 1.0f / 60.0f, 120);
    CHECK(node->transform().position.y == doctest::Approx(10.0f));
}

TEST_CASE("a 3D gravity scale round-trips through the serializer") {
    reflect::register_builtin_types();
    reflect::register_physics3d_types();

    Scene scene;
    Node* node = scene.create_node("Floaty");
    auto* body = node->add_component<physics3d::RigidBody3D>();
    body->gravity_scale = 0.25f;

    auto json = serialization::scene::to_json(scene);
    REQUIRE(json);

    Scene loaded;
    REQUIRE_FALSE(serialization::scene::from_json(json.value(), loaded));

    Node* loaded_node = loaded.find_node_by_name("Floaty");
    REQUIRE(loaded_node != nullptr);
    const auto* loaded_body = loaded_node->get_component<physics3d::RigidBody3D>();
    REQUIRE(loaded_body != nullptr);
    CHECK(loaded_body->gravity_scale == doctest::Approx(0.25f));
}

// ---------------------------------------------------------------------------
// Forces at a world point: the body converts the point to its own frame.
// ---------------------------------------------------------------------------

TEST_CASE("a 3D world-point force converts to the body-frame offset itself") {
    // The body sits away from the origin and is turned a quarter turn about Z,
    // so a world point and a body-frame offset are genuinely different things.
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{10.0f, 0.0f, 0.0f}, 0.5f, 2.0f);
    node->transform().rotation = Vec3{0.0f, 0.0f, 1.5707963f}; // +90 degrees about Z
    auto* body = node->get_component<physics3d::RigidBody3D>();

    // One unit along world +Y from the centre. A +90-degree Z turn maps body +X
    // onto world +Y, so that point is +1 along the body's own X axis.
    const Vec3 offset = body->local_offset_of(Vec3{10.0f, 1.0f, 0.0f});
    CHECK(offset.x == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(offset.y == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(offset.z == doctest::Approx(0.0f).epsilon(0.001));

    // The world-point form and the hand-computed offset accumulate the same
    // force and the same torque: cross((1,0,0), (0,10,0)) is +10 N*m about Z.
    body->add_force_at_world_point(Vec3{0.0f, 10.0f, 0.0f}, Vec3{10.0f, 1.0f, 0.0f});
    CHECK(body->force.y == doctest::Approx(10.0f));
    CHECK(body->applied_torque.z == doctest::Approx(10.0f).epsilon(0.001));
    CHECK(body->applied_torque.x == doctest::Approx(0.0f).epsilon(0.001));

    body->clear_forces();
    body->add_force_at_offset(Vec3{0.0f, 10.0f, 0.0f}, offset);
    CHECK(body->applied_torque.z == doctest::Approx(10.0f).epsilon(0.001));
}

TEST_CASE("a 3D force at the body's own centre is the centre force") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{10.0f, 0.0f, 0.0f}, 0.5f, 2.0f);
    node->transform().rotation = Vec3{0.0f, 0.0f, 1.5707963f};
    auto* body = node->get_component<physics3d::RigidBody3D>();

    body->add_force_at_world_point(Vec3{10.0f, 0.0f, 0.0f}, Vec3{10.0f, 0.0f, 0.0f});
    CHECK(body->force.x == doctest::Approx(10.0f));
    CHECK(body->applied_torque.length_squared() == doctest::Approx(0.0f));
}

TEST_CASE("a 3D world-point impulse spins the body like the equivalent offset") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 5.0f, 0.0f}, 0.5f, 1.0f);
    node->transform().rotation = Vec3{0.0f, 0.0f, 1.5707963f};
    auto* body = node->get_component<physics3d::RigidBody3D>();
    body->inertia = 1.0f;

    // World +Y from the centre is body +X, so a +Y impulse there spins it +4
    // rad/s about Z (4 N*s at a lever of 1 m, unit inertia).
    body->apply_impulse_at_world_point(Vec3{0.0f, 4.0f, 0.0f}, Vec3{0.0f, 6.0f, 0.0f});
    CHECK(body->velocity.y == doctest::Approx(4.0f).epsilon(0.01));
    CHECK(body->angular_velocity.z == doctest::Approx(4.0f).epsilon(0.01));
}

// ---------------------------------------------------------------------------
// The linear speed limit: the 3D counterpart of RigidBody2D::max_speed.
// ---------------------------------------------------------------------------

TEST_CASE("a 3D body launched past its speed limit ends the step at the limit") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
    auto* body = node->get_component<physics3d::RigidBody3D>();
    body->affected_by_gravity = false;
    body->velocity = Vec3{100.0f, 0.0f, 0.0f};
    body->max_speed = 10.0f;

    physics3d::Physics3DSystem system;
    system.update(step(1.0f / 60.0f), scene);

    CHECK(body->velocity.x == doctest::Approx(10.0f));
    CHECK(body->velocity.y == doctest::Approx(0.0f));
    CHECK(body->velocity.z == doctest::Approx(0.0f));
    CHECK(body->velocity.length() == doctest::Approx(10.0f));
    // The position step used the clamped speed, so the body moved 10/60 units,
    // not 100/60.
    CHECK(node->transform().position.x == doctest::Approx(10.0f / 60.0f));
}

TEST_CASE("a 3D body below its speed limit is untouched and keeps its direction") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
    auto* body = node->get_component<physics3d::RigidBody3D>();
    body->affected_by_gravity = false;
    body->velocity = Vec3{3.0f, 4.0f, 0.0f}; // speed 5
    body->max_speed = 10.0f;

    physics3d::Physics3DSystem system;
    system.update(step(1.0f / 60.0f), scene);

    CHECK(body->velocity.x == doctest::Approx(3.0f));
    CHECK(body->velocity.y == doctest::Approx(4.0f));
    CHECK(body->velocity.z == doctest::Approx(0.0f));
}

TEST_CASE("a 3D speed limit preserves direction and a zero limit disables the clamp") {
    {
        Scene scene;
        Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
        auto* body = node->get_component<physics3d::RigidBody3D>();
        body->affected_by_gravity = false;
        body->velocity = Vec3{30.0f, 40.0f, 0.0f}; // speed 50, direction (0.6, 0.8)
        body->max_speed = 5.0f;

        physics3d::Physics3DSystem system;
        system.update(step(1.0f / 60.0f), scene);

        CHECK(body->velocity.x == doctest::Approx(3.0f));
        CHECK(body->velocity.y == doctest::Approx(4.0f));
    }
    {
        Scene scene;
        Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
        auto* body = node->get_component<physics3d::RigidBody3D>();
        body->affected_by_gravity = false;
        body->velocity = Vec3{30.0f, 40.0f, 0.0f};
        // max_speed keeps its default of zero, which means "no limit".
        CHECK(body->max_speed == doctest::Approx(0.0f));

        physics3d::Physics3DSystem system;
        system.update(step(1.0f / 60.0f), scene);

        CHECK(body->velocity.x == doctest::Approx(30.0f));
        CHECK(body->velocity.y == doctest::Approx(40.0f));
    }
}

TEST_CASE("a 3D speed limit round-trips through the serializer") {
    reflect::register_builtin_types();
    reflect::register_physics3d_types();

    Scene scene;
    Node* node = scene.create_node("Capped");
    auto* body = node->add_component<physics3d::RigidBody3D>();
    body->max_speed = 12.5f;

    auto json = serialization::scene::to_json(scene);
    REQUIRE(json);

    Scene loaded;
    REQUIRE_FALSE(serialization::scene::from_json(json.value(), loaded));

    Node* loaded_node = loaded.find_node_by_name("Capped");
    REQUIRE(loaded_node != nullptr);
    const auto* loaded_body = loaded_node->get_component<physics3d::RigidBody3D>();
    REQUIRE(loaded_body != nullptr);
    CHECK(loaded_body->max_speed == doctest::Approx(12.5f));
}

// ---------------------------------------------------------------------------
// The angular speed limit: the 3D counterpart of RigidBody2D::max_angular_speed.
// ---------------------------------------------------------------------------

TEST_CASE("a 3D body spinning past its angular speed limit ends the step at the limit") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
    auto* body = node->get_component<physics3d::RigidBody3D>();
    body->affected_by_gravity = false;
    body->angular_velocity = Vec3{0.0f, 0.0f, 100.0f};
    body->max_angular_speed = 10.0f;

    physics3d::Physics3DSystem system;
    system.update(step(1.0f / 60.0f), scene);

    CHECK(body->angular_velocity.z == doctest::Approx(10.0f));
    CHECK(body->angular_velocity.x == doctest::Approx(0.0f));
    CHECK(body->angular_velocity.y == doctest::Approx(0.0f));
    CHECK(body->angular_velocity.length() == doctest::Approx(10.0f));
    // The orientation step used the clamped spin, so the body turned 10/60 rad,
    // not 100/60.
    CHECK(node->transform().rotation.z == doctest::Approx(10.0f / 60.0f).epsilon(0.001));
}

TEST_CASE("a 3D body below its angular speed limit is untouched") {
    Scene scene;
    Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
    auto* body = node->get_component<physics3d::RigidBody3D>();
    body->affected_by_gravity = false;
    body->angular_velocity = Vec3{0.0f, 0.0f, -4.0f};
    body->max_angular_speed = 10.0f;

    physics3d::Physics3DSystem system;
    system.update(step(1.0f / 60.0f), scene);

    CHECK(body->angular_velocity.z == doctest::Approx(-4.0f));
}

TEST_CASE("a 3D angular speed limit keeps the spin's axis and a zero limit disables the clamp") {
    {
        Scene scene;
        Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
        auto* body = node->get_component<physics3d::RigidBody3D>();
        body->affected_by_gravity = false;
        body->angular_velocity = Vec3{30.0f, 40.0f, 0.0f}; // speed 50, axis (0.6, 0.8)
        body->max_angular_speed = 5.0f;

        physics3d::Physics3DSystem system;
        system.update(step(1.0f / 60.0f), scene);

        CHECK(body->angular_velocity.x == doctest::Approx(3.0f));
        CHECK(body->angular_velocity.y == doctest::Approx(4.0f));
        CHECK(body->angular_velocity.z == doctest::Approx(0.0f));
        CHECK(body->angular_velocity.length() == doctest::Approx(5.0f));
    }
    {
        Scene scene;
        Node* node = add_dynamic_box(scene, Vec3{0.0f, 0.0f, 0.0f}, 0.5f, 1.0f);
        auto* body = node->get_component<physics3d::RigidBody3D>();
        body->affected_by_gravity = false;
        body->angular_velocity = Vec3{30.0f, 40.0f, 0.0f};
        // max_angular_speed keeps its default of zero, which means "no limit".
        CHECK(body->max_angular_speed == doctest::Approx(0.0f));

        physics3d::Physics3DSystem system;
        system.update(step(1.0f / 60.0f), scene);

        CHECK(body->angular_velocity.x == doctest::Approx(30.0f));
        CHECK(body->angular_velocity.y == doctest::Approx(40.0f));
    }
}

TEST_CASE("a 3D angular speed limit round-trips through the serializer") {
    reflect::register_builtin_types();
    reflect::register_physics3d_types();

    Scene scene;
    Node* node = scene.create_node("Spinner");
    auto* body = node->add_component<physics3d::RigidBody3D>();
    body->max_angular_speed = 7.5f;

    auto json = serialization::scene::to_json(scene);
    REQUIRE(json);

    Scene loaded;
    REQUIRE_FALSE(serialization::scene::from_json(json.value(), loaded));

    Node* loaded_node = loaded.find_node_by_name("Spinner");
    REQUIRE(loaded_node != nullptr);
    const auto* loaded_body = loaded_node->get_component<physics3d::RigidBody3D>();
    REQUIRE(loaded_body != nullptr);
    CHECK(loaded_body->max_angular_speed == doctest::Approx(7.5f));
}
