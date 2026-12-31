// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/physics3d/Physics3DSystem.h"

#include "fe/physics3d/Collider3D.h"
#include "fe/physics3d/DistanceJoint3D.h"
#include "fe/physics3d/FixedJoint3D.h"
#include "fe/physics3d/Geometry3D.h"
#include "fe/physics3d/PrismaticJoint3D.h"
#include "fe/physics3d/RevoluteJoint3D.h"
#include "fe/physics3d/RigidBody3D.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace fe::physics3d {
namespace {

// Fraction of the penetration corrected per iteration. Correcting the whole
// depth at once overshoots and makes stacks jitter; a fraction converges
// smoothly. This is the standard Baumgarte factor.
constexpr f32 kPositionCorrection = 0.8f;

// Penetration below which the positional correction is skipped, in world units.
// Without a slop, resting bodies are pushed apart a hair every frame and visibly
// vibrate.
constexpr f32 kPenetrationSlop = 0.005f;

[[nodiscard]] f32 clamp_unit(f32 value) noexcept {
    return std::clamp(value, 0.0f, 1.0f);
}

// Caps a velocity's magnitude at `max_speed`, preserving its direction. A
// non-positive limit disables the clamp, so the default leaves the value
// untouched. A zero velocity has no direction to scale and stays zero.
void clamp_speed(Vec3& velocity, f32 max_speed) noexcept {
    if (max_speed <= 0.0f) {
        return;
    }
    const f32 speed = velocity.length();
    if (speed > max_speed) {
        velocity = velocity * (max_speed / speed);
    }
}

// Caps an angular velocity's magnitude at `max_angular_speed`, preserving its
// axis. A non-positive limit disables the clamp, so the default leaves the value
// untouched. A zero spin has no axis to scale and stays zero.
void clamp_angular_speed(Vec3& angular_velocity, f32 max_angular_speed) noexcept {
    if (max_angular_speed <= 0.0f) {
        return;
    }
    const f32 speed = angular_velocity.length();
    if (speed > max_angular_speed) {
        angular_velocity = angular_velocity * (max_angular_speed / speed);
    }
}

// Solves `count` translation rows: a velocity impulse plus a positional
// correction along each row. Shared by the distance, revolute, fixed and
// prismatic joints, whose first rows all remove translational error the same
// way. A rotation-locked joint then solves its remaining rows with
// `apply_row_orientation` instead.
void apply_translation_rows(ConstraintRow3D rows[], usize count, JointBody3D& a, JointBody3D& b) noexcept {
    for (usize i = 0; i < count; ++i) {
        apply_row(rows[i], a, b);
        apply_row_position(rows[i], a, b);
    }
}

// The velocity a body at offset `r` from its centre contributes from an angular
// velocity `w`: `w x r`, the standard rigid-body point-velocity term. This is
// what couples a body's rotation into the relative velocity at a contact or a
// joint anchor.
[[nodiscard]] Vec3 angular_velocity_at(const Vec3& angular_velocity, const Vec3& r) noexcept {
    return angular_velocity.cross(r);
}

// Reads a node's current joint state: its transform for position and rotation,
// and its rigid body for velocity and the inverse mass and inertia the joint
// shares its correction by. A node with no rigid body is immovable, which is how
// a joint to static geometry (or a bare pivot) moves only its other end.
[[nodiscard]] JointBody3D make_joint_body(const Node& node) noexcept {
    JointBody3D joint;
    joint.position = node.transform().position;
    joint.orientation = Quat::from_euler(node.transform().rotation);
    const auto* body = node.get_component<RigidBody3D>();
    if (body == nullptr) {
        return joint;
    }
    joint.velocity = body->velocity;
    joint.angular_velocity = body->angular_velocity;
    joint.inv_mass = body->inverse_mass();
    if (joint.inv_mass > 0.0f && !body->fixed_rotation) {
        // Author-set inertia wins; otherwise derive it from the collider's
        // shape. A body with no collider falls back to the author's inertia, or
        // to zero (a point mass, which cannot spin on its own).
        f32 inertia = body->inertia;
        if (inertia <= 0.0f) {
            if (const auto* collider = node.get_component<Collider3D>(); collider != nullptr && collider->enabled) {
                inertia = collider->inertia_about_center(body->mass);
            }
        }
        joint.inv_inertia = inertia > 0.0f ? 1.0f / inertia : 0.0f;
    }
    return joint;
}

// Writes a solved joint state back to the node's transform and rigid body. The
// orientation is written back as Euler angles, since that is what `Transform`
// stores; the boundary conversion keeps `Transform`'s API unchanged.
void store_joint_body(Node& node, const JointBody3D& joint) noexcept {
    node.transform().position = joint.position;
    node.transform().rotation = joint.orientation.to_euler();
    if (auto* body = node.get_component<RigidBody3D>(); body != nullptr) {
        body->velocity = joint.velocity;
        body->angular_velocity = joint.angular_velocity;
    }
}

// The smallest axis-aligned box enclosing both `a` and `b`.
[[nodiscard]] Aabb3D union_bounds(const Aabb3D& a, const Aabb3D& b) noexcept {
    const Vec3 lo{std::min(a.center.x - a.half_extent.x, b.center.x - b.half_extent.x),
                  std::min(a.center.y - a.half_extent.y, b.center.y - b.half_extent.y),
                  std::min(a.center.z - a.half_extent.z, b.center.z - b.half_extent.z)};
    const Vec3 hi{std::max(a.center.x + a.half_extent.x, b.center.x + b.half_extent.x),
                  std::max(a.center.y + a.half_extent.y, b.center.y + b.half_extent.y),
                  std::max(a.center.z + a.half_extent.z, b.center.z + b.half_extent.z)};
    return Aabb3D{(lo + hi) * 0.5f, (hi - lo) * 0.5f};
}

// The angle between two orientations, in radians, always in [0, pi].
[[nodiscard]] f32 quat_angle_between(const Quat& a, const Quat& b) noexcept {
    // The relative rotation's scalar part is cos(half the angle); taking the
    // magnitude folds q and -q (the same rotation) onto the same angle.
    const f32 dot = std::clamp(std::abs(a.normalized().dot(b.normalized())), 0.0f, 1.0f);
    return 2.0f * std::acos(dot);
}

// The axis-aligned box that contains a box collider at every orientation in the
// turn from `start_orientation` to `end_orientation`.
//
// A rotating body's corners sweep an arc the two endpoint boxes alone do not
// bound -- an intermediate orientation can reach past both -- so the arc is
// sampled. The bound only has to be conservative (a superset of the true swept
// region), which this is: it contains the shape at every sampled angle, and the
// samples are dense enough that the unsampled sliver between them is far smaller
// than any wall the pass is meant to catch.
[[nodiscard]] Aabb3D arc_bounds(const Collider3D& collider, const Vec3& center, const Quat& start_orientation,
                                const Quat& end_orientation) noexcept {
    constexpr int kSamples = 4;
    Aabb3D bound = collider.oriented_bounds(center, start_orientation);
    for (int s = 1; s <= kSamples; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(kSamples);
        const Aabb3D cur = collider.oriented_bounds(center, Quat::slerp(start_orientation, end_orientation, t));
        bound = union_bounds(bound, cur);
    }
    return bound;
}

// The earliest fraction of a body's turn at which its shape first reaches
// `target`.
//
// A rotating body sweeps an arc the linear test cannot see: it can turn a corner
// through a thin wall while its centre barely moves, so the discrete pass -- and
// the linear sweep, which follows only the centre -- both miss it. The turn is
// cut into a fixed number of substeps; within each, the arc the shape sweeps is
// bounded and tested against the target. The first substep whose arc reaches the
// target is the contact. A contact already present at the start of the turn is
// left to the discrete solver, exactly as the linear sweep leaves a resting body.
struct RotationSweep3D {
    bool hit = false;
    f32 time = 0.0f;
};

[[nodiscard]] RotationSweep3D sweep_rotation(const Collider3D& collider, const Vec3& center,
                                             const Quat& start_orientation, const Quat& end_orientation,
                                             const Collider3D& target, const Vec3& target_center,
                                             const Quat& target_orientation) noexcept {
    const Aabb3D target_bounds = target.oriented_bounds(target_center, target_orientation);
    // A shape already touching the target at the start of the turn is a resting
    // contact: the discrete solver owns it, and clamping the turn here would
    // freeze a body spinning against the surface it rests on.
    if (bounds_overlap(collider.oriented_bounds(center, start_orientation), target_bounds)) {
        return {};
    }
    // Enough substeps that a corner's arc is covered without a full continuous
    // solve; the caller's threshold guarantees the arc exceeds the body's own
    // size, so a coarse cut still catches a wall the body could tunnel.
    constexpr int kSubsteps = 16;
    for (int s = 1; s <= kSubsteps; ++s) {
        const f32 t = static_cast<f32>(s) / static_cast<f32>(kSubsteps);
        const f32 prev_t = static_cast<f32>(s - 1) / static_cast<f32>(kSubsteps);
        const Quat from = Quat::slerp(start_orientation, end_orientation, prev_t);
        const Quat to = Quat::slerp(start_orientation, end_orientation, t);
        if (bounds_overlap(arc_bounds(collider, center, from, to), target_bounds)) {
            return RotationSweep3D{true, t};
        }
    }
    return {};
}

} // namespace

const Uuid& Physics3DSystem::Joint::body_a() const noexcept {
    if (distance != nullptr) {
        return distance->body_a;
    }
    if (revolute != nullptr) {
        return revolute->body_a;
    }
    if (fixed != nullptr) {
        return fixed->body_a;
    }
    return prismatic->body_a;
}

const Uuid& Physics3DSystem::Joint::body_b() const noexcept {
    if (distance != nullptr) {
        return distance->body_b;
    }
    if (revolute != nullptr) {
        return revolute->body_b;
    }
    if (fixed != nullptr) {
        return fixed->body_b;
    }
    return prismatic->body_b;
}

f32 Physics3DSystem::Joint::break_force() const noexcept {
    if (distance != nullptr) {
        return distance->break_force;
    }
    if (revolute != nullptr) {
        return revolute->break_force;
    }
    if (fixed != nullptr) {
        return fixed->break_force;
    }
    return prismatic->break_force;
}

f32 Physics3DSystem::Joint::break_torque() const noexcept {
    if (distance != nullptr) {
        return distance->break_torque;
    }
    if (revolute != nullptr) {
        return revolute->break_torque;
    }
    if (fixed != nullptr) {
        return fixed->break_torque;
    }
    return prismatic->break_torque;
}

bool Physics3DSystem::Joint::is_broken() const noexcept {
    if (distance != nullptr) {
        return distance->broken;
    }
    if (revolute != nullptr) {
        return revolute->broken;
    }
    if (fixed != nullptr) {
        return fixed->broken;
    }
    return prismatic->broken;
}

void Physics3DSystem::Joint::set_broken(bool value) noexcept {
    if (distance != nullptr) {
        distance->broken = value;
    } else if (revolute != nullptr) {
        revolute->broken = value;
    } else if (fixed != nullptr) {
        fixed->broken = value;
    } else {
        prismatic->broken = value;
    }
}

void Physics3DSystem::update(const FrameContext& context, Scene& scene) {
    contacts_ = 0;
    events_.clear();
    break_events_.clear();
    active_pairs_.clear();
    joints_solved_ = 0;
    joints_.clear();
    node_index_.clear();
    body_index_.clear();
    sleeping_bodies_ = 0;
    continuous_hits_ = 0;
    asleep_.clear();

    // Gather. Walk the scene once and keep every node that can participate in a
    // collision, with its world position and material data flattened out. The
    // solver below never touches the scene graph.
    bodies_.clear();
    scene.for_each_node([&](Node& node) {
        // Index every node, not just colliders: a joint end may be a bare pivot
        // with no collider at all.
        node_index_.emplace(node.id(), &node);

        // Collect joints here too, in the same single walk. The bodies they
        // reference are resolved in solve_joints, after the whole scene is
        // indexed, so a joint may point forward to a node that appears later.
        if (auto* distance = node.get_component<DistanceJoint3D>(); distance != nullptr) {
            joints_.push_back(Joint{distance, nullptr, nullptr, nullptr, nullptr, nullptr});
        }
        if (auto* revolute = node.get_component<RevoluteJoint3D>(); revolute != nullptr) {
            joints_.push_back(Joint{nullptr, revolute, nullptr, nullptr, nullptr, nullptr});
        }
        if (auto* fixed = node.get_component<FixedJoint3D>(); fixed != nullptr) {
            joints_.push_back(Joint{nullptr, nullptr, fixed, nullptr, nullptr, nullptr});
        }
        if (auto* prismatic = node.get_component<PrismaticJoint3D>(); prismatic != nullptr) {
            joints_.push_back(Joint{nullptr, nullptr, nullptr, prismatic, nullptr, nullptr});
        }

        auto* collider = node.get_component<Collider3D>();
        auto* body = node.get_component<RigidBody3D>();
        // A disabled collider is absent to the broad phase and the solver, but a
        // rigid body on the same node still simulates.
        if (collider != nullptr && !collider->enabled) {
            collider = nullptr;
        }
        // Simulate a node that has either a collider (so it can collide) or a
        // rigid body (so a joint can pull on it even with no collider). A node
        // with neither is a bare pivot, which a joint may still hang from: it is
        // indexed above and its end is read on demand, but it is not simulated.
        if (collider == nullptr && body == nullptr) {
            return;
        }

        Body entry{};
        entry.collider = collider;
        entry.body = body;
        entry.node = &node;
        entry.position = node.transform().position;
        entry.velocity = body != nullptr ? body->velocity : Vec3{};
        entry.orientation = Quat::from_euler(node.transform().rotation);
        entry.angular_velocity = body != nullptr ? body->angular_velocity : Vec3{};
        entry.inv_mass = body != nullptr ? body->inverse_mass() : 0.0f;
        entry.restitution = collider != nullptr ? clamp_unit(collider->restitution) : 0.0f;
        entry.restitution_threshold = collider != nullptr && collider->restitution_threshold >= 0.0f
                                          ? collider->restitution_threshold
                                          : restitution_threshold;
        entry.friction = collider != nullptr ? std::max(collider->friction, 0.0f) : 0.0f;
        entry.fixed_rotation = body != nullptr && body->fixed_rotation;

        // Rotational inertia. An author-set inertia on the body wins; otherwise
        // derive it from the collider's shape. A dynamic body with no collider
        // and no author inertia is a point mass, which has zero rotational
        // inertia and cannot spin on its own.
        entry.inv_inertia = 0.0f;
        if (body != nullptr && entry.inv_mass > 0.0f && !entry.fixed_rotation) {
            f32 inertia = body->inertia;
            if (inertia <= 0.0f && collider != nullptr) {
                inertia = collider->inertia_about_center(body->mass);
            }
            entry.inv_inertia = inertia > 0.0f ? 1.0f / inertia : 0.0f;
        }

        // A sleeping body resumes from rest: its authored velocity is ignored so
        // a body that was asleep when the scene loaded does not spring into
        // motion on the first step. Its island is re-derived below and the wake
        // pass decides whether it stays asleep.
        const bool sleeping = body != nullptr && body->is_sleeping && entry.inv_mass > 0.0f;
        if (sleeping) {
            entry.velocity = Vec3{};
            entry.angular_velocity = Vec3{};
        }

        bodies_.push_back(entry);
        body_index_.emplace(node.id(), bodies_.size() - 1);
        asleep_.push_back(sleeping);
        if (sleeping) {
            ++sleeping_bodies_;
        }
    });

    if (bodies_.empty()) {
        // No colliders at all: there can be no contacts. Reconcile against an
        // empty active set so every pair that touched last frame ends cleanly.
        // Joints still run: a joint end may be a bare body with no collider.
        reconcile_contacts(scene);
        solve_joints(scene, context.delta_time);
        return;
    }

    const f32 delta_time = context.delta_time;
    if (delta_time <= 0.0f) {
        // A paused or non-positive step advances nothing and produces no
        // contacts. It also emits no events: a paused world has not changed, so a
        // contact neither begins nor ends. `previous_pairs_` is deliberately left
        // untouched so a contact that was touching before the pause is not
        // re-reported as a Begin when the world resumes.
        return;
    }

    // Islands, then wake checks, then integration -- all before the solver. The
    // island graph is built from the contacts that exist at the start of the
    // step and from the joints, so a moving body wakes a sleeper it has just
    // reached before the solver runs and can never pass through it.
    build_islands();
    apply_wake_checks();

    // Integrate velocity: gravity, torque, then linear and angular damping. A
    // body with no dynamic motion (infinite mass) skips all of it, and so does a
    // sleeping body: it is at rest and stays exactly where it is.
    for (usize i = 0; i < bodies_.size(); ++i) {
        Body& entry = bodies_[i];
        if (entry.inv_mass <= 0.0f || asleep_[i]) {
            continue;
        }
        if (entry.body->affected_by_gravity) {
            entry.velocity += gravity * (entry.body->gravity_scale * delta_time);
        }
        // A per-step force acts through the body's inverse mass, and the
        // accumulated torque is summed with the constant one. Both are cleared
        // after the step, so a force must be re-added each step to persist.
        if (entry.body->force.x != 0.0f || entry.body->force.y != 0.0f || entry.body->force.z != 0.0f) {
            entry.velocity += entry.body->force * (entry.inv_mass * delta_time);
        }
        // Torque is the rotational counterpart of gravity: a constant angular
        // acceleration of `torque * inverse_inertia`. A body with infinite
        // inertia (fixed_rotation, or no shape-derived inertia) ignores it. The
        // per-step applied torque is summed with the constant one.
        if (entry.inv_inertia > 0.0f) {
            const Vec3 total_torque = entry.body->torque + entry.body->applied_torque;
            entry.angular_velocity += total_torque * (entry.inv_inertia * delta_time);
        }
        const f32 damping = clamp_unit(entry.body->linear_damping);
        if (damping > 0.0f) {
            // Frame-rate-independent decay: the velocity is multiplied by
            // (1 - damping) once per second, distributed across this frame.
            entry.velocity = entry.velocity * std::max(0.0f, 1.0f - damping * delta_time);
        }
        const f32 angular_damping = clamp_unit(entry.body->angular_damping);
        if (angular_damping > 0.0f) {
            entry.angular_velocity = entry.angular_velocity * std::max(0.0f, 1.0f - angular_damping * delta_time);
        }
        // The speed limit is applied to the integrated velocity, before the
        // position step, so a body that was launched too fast cannot tunnel in
        // this frame. The direction is preserved; only the magnitude shrinks.
        // The angular limit is the same idea for the spin, applied before the
        // orientation is integrated so a runaway torque cannot twist the body
        // through a full turn in one step.
        clamp_speed(entry.velocity, entry.body->max_speed);
        clamp_angular_speed(entry.angular_velocity, entry.body->max_angular_speed);
    }

    // Integrate position from the updated velocities, and orientation from the
    // angular velocity. The orientation is a quaternion integrated in place; a
    // fixed-rotation body keeps its authored rotation regardless of its angular
    // velocity (the angular state is still carried so a later contact can read
    // it, but it never changes the transform).
    //
    // The previous position and orientation are kept for the continuous pass
    // below, which needs the start of the motion, not only its end.
    previous_positions_.assign(bodies_.size(), Vec3{});
    previous_orientations_.assign(bodies_.size(), Quat::identity());
    for (usize i = 0; i < bodies_.size(); ++i) {
        Body& entry = bodies_[i];
        if (entry.inv_mass <= 0.0f || asleep_[i]) {
            continue;
        }
        previous_positions_[i] = entry.position;
        previous_orientations_[i] = entry.orientation;
        entry.position += entry.velocity * delta_time;
        if (!entry.fixed_rotation) {
            entry.orientation = entry.orientation.integrated(entry.angular_velocity, delta_time);
        }
    }

    // Continuous collision detection, before the discrete pass. A fast body can
    // move past a thin static wall in one step; the discrete narrow phase only
    // sees the endpoints and would let the body tunnel through. Sweeping each
    // awake body's motion and clamping it to the first touch stops a thrown
    // object at the wall's surface instead (ADR-0043's remaining refinement).
    apply_continuous_collisions();

    // Broad phase: find the candidate overlapping pairs once, before the
    // iteration loop, so the solver does not re-enumerate the whole pair set on
    // every iteration. A body with no collider has no bounds and is not inserted,
    // so it never appears in a candidate.
    //
    // `bodies_` holds colliderless bodies too, so the grid's indices are into
    // `broad_phase_bounds_`, not into `bodies_`. `bounds_owner_` maps one to the
    // other; without it a scene with a colliderless body ahead of its colliders
    // would resolve the wrong bodies.
    broad_phase_bounds_.clear();
    bounds_owner_.clear();
    broad_phase_bounds_.reserve(bodies_.size());
    bounds_owner_.reserve(bodies_.size());
    for (usize i = 0; i < bodies_.size(); ++i) {
        const Body& entry = bodies_[i];
        if (entry.collider != nullptr) {
            broad_phase_bounds_.push_back(entry.collider->oriented_bounds(entry.position, entry.orientation));
            bounds_owner_.push_back(i);
        }
    }
    broad_phase_.build(broad_phase_bounds_);
    const std::span<const BroadPhasePair3D> candidates = broad_phase_.pairs();

    // Resolve. Sequential impulses over the candidate pairs, repeated for a few
    // iterations. The candidate set is computed once above; each iteration walks
    // only it, so a step costs O(candidates * iterations) rather than
    // O(bodies^2 * iterations).
    for (u32 iteration = 0; iteration < iterations; ++iteration) {
        const bool first_iteration = iteration == 0;
        for (const BroadPhasePair3D& candidate : candidates) {
            Body& a = bodies_[bounds_owner_[candidate.first]];
            Body& b = bodies_[bounds_owner_[candidate.second]];

            // A body with no collider cannot collide. The grid never inserts one,
            // but the guard keeps the solver honest if a caller ever passes a
            // colliderless body through.
            if (a.collider == nullptr || b.collider == nullptr) {
                continue;
            }

            // Sharing a grid cell is necessary but not sufficient: keep the
            // existing bounds prefilter so a pair in the same cell but not
            // actually close is rejected before the narrow phase. The bounds are
            // the oriented bounds, so a rotated box's prefilter is the box that
            // contains its true shape.
            if (!bounds_overlap(a.collider->oriented_bounds(a.position, a.orientation),
                                b.collider->oriented_bounds(b.position, b.orientation))) {
                continue;
            }

            // Collision filtering. A pair whose layers and masks disagree is
            // ignored entirely: it never reaches the narrow phase, is never
            // recorded as touching, and so produces no contact event. "Ignored"
            // has to mean ignored for events too, or a game would get a begin
            // event for a pair it told the engine never to touch.
            if (!a.collider->can_collide_with(*b.collider)) {
                continue;
            }

            // Place each shape by its node's world position and orientation, so a
            // rotated box collides as its true oriented shape rather than its
            // unrotated bounds.
            const Contact3D contact = intersect_shapes(
                a.collider->shape, a.collider->oriented_box(a.position, a.orientation), a.collider->sphere(a.position),
                b.collider->shape, b.collider->oriented_box(b.position, b.orientation), b.collider->sphere(b.position));
            if (!contact.overlapping) {
                continue;
            }

            // Record the touching pair once, on the first iteration, so the
            // contact-event pass can diff it against the previous frame. The key
            // is by node identity (ordered), so it is stable no matter how the
            // scene is walked. A sleeping body's contacts are still recorded --
            // its position does not change, so they neither begin nor end, and
            // the event stream stays quiet -- but no impulse is applied to it
            // below.
            if (first_iteration) {
                ++contacts_;
                BodyPair pair;
                const bool a_first =
                    std::lexicographical_compare(a.node->id().bytes().begin(), a.node->id().bytes().end(),
                                                 b.node->id().bytes().begin(), b.node->id().bytes().end());
                pair.first = a_first ? a.node->id() : b.node->id();
                pair.second = a_first ? b.node->id() : a.node->id();
                // The narrow phase reports the normal from the first gathered
                // body towards the second; the pair may order them the other way,
                // so flip it to keep the event's normal from pair.first towards
                // pair.second. The point is direction-free.
                pair.point = contact.point;
                pair.normal = a_first ? contact.normal : contact.normal * -1.0f;
                active_pairs_.push_back(pair);
            }

            // A trigger is a sensor: the touching pair was recorded above (so
            // the contact-event pass reports Begin and End exactly as for a
            // solid pair), but no impulse and no positional correction is
            // applied, so bodies pass through it.
            if (a.collider->is_trigger || b.collider->is_trigger) {
                continue;
            }

            // A sleeping body is not impulsed: it is at rest until something
            // wakes it, which the wake pass did before this loop if an awake body
            // was touching it. Its contacts were still recorded above, so the
            // event stream does not change when it sleeps. Skipping here is what
            // makes a settled pile cost nothing in the solver.
            if (asleep_[bounds_owner_[candidate.first]] || asleep_[bounds_owner_[candidate.second]]) {
                continue;
            }

            const f32 inv_mass_sum = a.inv_mass + b.inv_mass;
            if (inv_mass_sum <= 0.0f) {
                continue; // two immovable colliders: nothing to resolve
            }

            // Positional correction: push the pair apart along the normal. Split
            // by inverse mass, so a heavy body moves less than a light one, and a
            // static body not at all.
            const f32 depth = contact.penetration - kPenetrationSlop;
            if (depth > 0.0f) {
                const Vec3 correction = contact.normal * (kPositionCorrection * depth / inv_mass_sum);
                a.position -= correction * a.inv_mass;
                b.position += correction * b.inv_mass;
            }

            // Where the support acts, as one point standing in for the face contact.
            // The narrow phase's point is the centroid of the overlap, which is right
            // for a sphere but off-centre for a box: rebuilding it from A's centre
            // along the normal (as this solver once did) slides it onto A's centre
            // line, giving an off-centre box a lever arm as long as its distance to
            // the middle of the floor, and the impact impulse then cannot stop the
            // fall. The point is instead taken under the reference body's centre of
            // mass, projected into the region the two shapes share: under the centre
            // when the body is supported there, so a flat resting contact applies no
            // torque, and at the edge of the overlap when it overhangs, so a box on a
            // ledge tips instead of floating.
            Vec3 contact_point = contact.point;
            if (a.collider->shape == ShapeType3D::Box && b.collider->shape == ShapeType3D::Box) {
                const Obb3D box_a = a.collider->oriented_box(a.position, a.orientation);
                const Obb3D box_b = b.collider->oriented_box(b.position, b.orientation);
                // Any two axes perpendicular to the normal span the contact plane.
                const Vec3 helper = std::abs(contact.normal.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                const Vec3 tangent_u = contact.normal.cross(helper).normalized();
                const Vec3 tangent_v = contact.normal.cross(tangent_u);
                const Vec3 reference = a.inv_mass > 0.0f && b.inv_mass > 0.0f
                                           ? (a.position + b.position) * 0.5f
                                           : (a.inv_mass > 0.0f ? a.position : b.position);
                const auto reach = [](const Obb3D& box, const Vec3& axis) {
                    return box.half(0) * std::abs(box.axis(0).dot(axis)) +
                           box.half(1) * std::abs(box.axis(1).dot(axis)) +
                           box.half(2) * std::abs(box.axis(2).dot(axis));
                };
                for (const Vec3& axis : {tangent_u, tangent_v}) {
                    const f32 lo = std::max(box_a.center.dot(axis) - reach(box_a, axis),
                                            box_b.center.dot(axis) - reach(box_b, axis));
                    const f32 hi = std::min(box_a.center.dot(axis) + reach(box_a, axis),
                                            box_b.center.dot(axis) + reach(box_b, axis));
                    const f32 along = std::clamp(reference.dot(axis), lo, hi);
                    contact_point += axis * (along - contact.point.dot(axis));
                }
            }

            // Lever arms from each body centre to the contact point. The body's
            // centre of mass is the node origin.
            const Vec3 ra = contact_point - a.position;
            const Vec3 rb = contact_point - b.position;

            // Relative velocity at the contact, including the contribution of
            // each body's rotation. `normal` points from A to B, so a separating
            // pair has a positive projection and needs no impulse.
            const Vec3 relative = (b.velocity + angular_velocity_at(b.angular_velocity, rb)) -
                                  (a.velocity + angular_velocity_at(a.angular_velocity, ra));
            const f32 normal_speed = relative.dot(contact.normal);
            if (normal_speed >= 0.0f) {
                continue;
            }

            // Effective mass along the normal, including the angular terms
            // (r x n)^2 * inv_inertia. This is what couples rotation into the
            // linear response.
            const Vec3 ra_cross_n = ra.cross(contact.normal);
            const Vec3 rb_cross_n = rb.cross(contact.normal);
            const f32 effective_mass = inv_mass_sum + a.inv_inertia * ra_cross_n.length_squared() +
                                       b.inv_inertia * rb_cross_n.length_squared();
            if (effective_mass <= 0.0f) {
                continue;
            }

            // Restitution of the pair is the larger of the two, which is the
            // conventional choice and keeps a bouncy ball bouncy against a dead
            // floor. It is suppressed below the threshold speed: a body that is
            // barely approaching (a resting pile, re-approaching by the gravity
            // re-applied each step) must not bounce a hair forever.
            const f32 threshold = std::max(a.restitution_threshold, b.restitution_threshold);
            const f32 restitution = -normal_speed > threshold ? std::max(a.restitution, b.restitution) : 0.0f;
            const f32 impulse_magnitude = -(1.0f + restitution) * normal_speed / effective_mass;
            const Vec3 impulse = contact.normal * impulse_magnitude;

            a.velocity -= impulse * a.inv_mass;
            b.velocity += impulse * b.inv_mass;
            // Angular response: the impulse at a lever arm produces torque.
            a.angular_velocity -= ra.cross(impulse) * a.inv_inertia;
            b.angular_velocity += rb.cross(impulse) * b.inv_inertia;

            // Friction: an impulse opposing the tangential relative motion,
            // capped by the Coulomb cone. With angular dynamics it also spins the
            // bodies, which is what makes a box tumble and a ball roll rather
            // than slide.
            const Vec3 tangent_raw = relative - contact.normal * normal_speed;
            const f32 tangent_length = tangent_raw.length();
            if (tangent_length > 0.0f) {
                const Vec3 tangent = tangent_raw / tangent_length;
                const Vec3 ra_cross_t = ra.cross(tangent);
                const Vec3 rb_cross_t = rb.cross(tangent);
                const f32 tangent_mass = inv_mass_sum + a.inv_inertia * ra_cross_t.length_squared() +
                                         b.inv_inertia * rb_cross_t.length_squared();
                if (tangent_mass > 0.0f) {
                    f32 friction_impulse = -relative.dot(tangent) / tangent_mass;
                    // Geometric mean, matching the 2D solver and Box2D. The
                    // previous maximum-of-the-two rule made friction 0
                    // inexpressible, so a frictionless body inherited the other
                    // surface's friction and bled tangential speed on every
                    // glancing contact.
                    const f32 max_friction = std::sqrt(a.friction * b.friction) * impulse_magnitude;
                    friction_impulse = std::clamp(friction_impulse, -max_friction, max_friction);
                    const Vec3 friction = tangent * friction_impulse;
                    a.velocity -= friction * a.inv_mass;
                    b.velocity += friction * b.inv_mass;
                    a.angular_velocity -= ra.cross(friction) * a.inv_inertia;
                    b.angular_velocity += rb.cross(friction) * b.inv_inertia;
                }
            }
        }
    }

    // Write back. The transform owns the node's position and rotation; the rigid
    // body owns its velocities. Writing all of them here is what keeps the two in
    // sync, exactly as the animation system writes UVs back onto the sprite. The
    // orientation is written as Euler angles, the boundary conversion that keeps
    // Transform's API unchanged.
    for (usize i = 0; i < bodies_.size(); ++i) {
        Body& entry = bodies_[i];
        if (entry.inv_mass <= 0.0f) {
            continue;
        }
        if (asleep_[i]) {
            // A sleeping body is at rest. Keep its stored velocity zero, so the
            // component never carries a stale speed into a wake, and leave its
            // transform exactly where it is -- nothing moves while it sleeps.
            entry.body->velocity = Vec3{};
            entry.body->angular_velocity = Vec3{};
            continue;
        }
        // Contacts can add speed after the integration-time clamp, so apply it
        // once more before publishing the velocity the step ends with.
        clamp_speed(entry.velocity, entry.body->max_speed);
        clamp_angular_speed(entry.angular_velocity, entry.body->max_angular_speed);
        entry.body->velocity = entry.velocity;
        entry.body->angular_velocity = entry.angular_velocity;
        Node* node = entry.node;
        if (node != nullptr) {
            node->transform().position = entry.position;
            if (!entry.fixed_rotation) {
                node->transform().rotation = entry.orientation.to_euler();
            }
        }
    }

    // Joints. Solved after the contact pass and the write-back, so a joint
    // correction is the last word on position: a body pinned to a pivot stays
    // pinned even while it also rests on a collider. A joint writes its own node
    // transforms and velocities.
    solve_joints(scene, delta_time);

    // Sleep checks last, on the final velocities: an island that has been still
    // for long enough sleeps, so the next step skips it. A body that is already
    // asleep is left asleep; the wake pass is what brings it back.
    apply_sleep_checks(delta_time);

    reconcile_contacts(scene);

    // The per-step force and applied torque have been integrated; clear them so
    // a force that is not re-added next step does not keep acting.
    scene.for_each_node([](Node& node) {
        if (auto* body = node.get_component<RigidBody3D>(); body != nullptr) {
            body->clear_forces();
        }
    });
}

void Physics3DSystem::solve_joints(Scene& scene, f32 delta_time) {
    if (joints_.empty() || delta_time <= 0.0f) {
        return;
    }

    for (Joint& joint : joints_) {
        // A joint that has broken is skipped entirely: it applied its final
        // correction the step it snapped, and from now on constrains nothing.
        if (joint.is_broken()) {
            continue;
        }

        // Resolve the two ends. A nil, missing, or self-referential reference is
        // a broken joint: skip it rather than constraining nothing or a body
        // against itself.
        const Uuid& id_a = joint.body_a();
        const Uuid& id_b = joint.body_b();
        if (id_a.is_nil() || id_b.is_nil() || id_a == id_b) {
            continue;
        }
        joint.a = scene.find_node(id_a);
        joint.b = scene.find_node(id_b);
        if (joint.a == nullptr || joint.b == nullptr) {
            continue;
        }

        JointBody3D body_a = make_joint_body(*joint.a);
        JointBody3D body_b = make_joint_body(*joint.b);
        // A sleeping end behaves as an immovable one: the joint is still enforced
        // -- so joint_count() reports it -- but it cannot move the sleeper. The
        // wake pass already woke the island if the other end was moving, so a
        // joint is only one-sided here when the whole island is asleep, in which
        // case there is nothing to correct. This keeps a pendulum that has come
        // to rest reporting its constraint rather than vanishing from the count.
        if (const auto* body = joint.a->get_component<RigidBody3D>(); body != nullptr && body->is_sleeping) {
            body_a.inv_mass = 0.0f;
            body_a.inv_inertia = 0.0f;
        }
        if (const auto* body = joint.b->get_component<RigidBody3D>(); body != nullptr && body->is_sleeping) {
            body_b.inv_mass = 0.0f;
            body_b.inv_inertia = 0.0f;
        }
        if (body_a.inv_mass <= 0.0f && body_b.inv_mass <= 0.0f) {
            // Two immovable ends: the constraint can never be satisfied by moving
            // anything, so leave the world alone. It is still counted -- it was
            // gathered and is not broken -- exactly as in 2D.
            ++joints_solved_;
            continue;
        }

        const f32 inv_dt = 1.0f / delta_time;
        Vec3 reaction_force{};
        Vec3 reaction_torque{};
        f32 peak_force = 0.0f;

        if (joint.distance != nullptr) {
            DistanceJoint3DParams params;
            // A positive rest length pins that length. Zero or negative means
            // "hold the separation the two bodies have right now", which is the
            // usual intent when a joint is dropped onto an already-placed pair; it
            // is recomputed each step, so it stays a constant-length rod.
            params.rest_length = joint.distance->rest_length > 0.0f ? joint.distance->rest_length
                                                                    : (body_b.position - body_a.position).length();
            params.stiffness = joint.distance->stiffness;
            params.damping = std::clamp(joint.distance->damping, 0.0f, 1.0f);
            params.min_length = joint.distance->min_length;
            params.max_length = joint.distance->max_length;

            auto row = build_distance_row(body_a, body_b, params, delta_time);
            if (!row) {
                continue; // unsolvable this step (coincident, or both immovable)
            }
            ConstraintRow3D distance_row = row.value();
            apply_row(distance_row, body_a, body_b);
            apply_row_position(distance_row, body_a, body_b);
            row_reactions(&distance_row, 1, inv_dt, reaction_force, reaction_torque, peak_force);
        } else if (joint.revolute != nullptr) {
            RevoluteJoint3DParams params;
            params.anchor_a = joint.revolute->anchor_a;
            params.anchor_b = joint.revolute->anchor_b;
            params.enable_limits = joint.revolute->enable_limits;
            params.limit_axis = joint.revolute->limit_axis;
            params.lower_angle = joint.revolute->lower_angle;
            params.upper_angle = joint.revolute->upper_angle;

            // The pin rows first; the two angular-limit rows (slack when limits
            // are off) follow them in the same buffer, so one apply/reaction pass
            // covers the whole joint.
            ConstraintRow3D rows[kRevoluteJoint3DRows + kRevoluteJoint3DLimitRows];
            if (auto built = build_revolute_rows(body_a, body_b, params, delta_time, rows); !built) {
                continue; // unsolvable this step (both immovable)
            }
            build_revolute_limit_rows(body_a, body_b, params, rows[kRevoluteJoint3DRows],
                                      rows[kRevoluteJoint3DRows + 1]);
            apply_translation_rows(rows, kRevoluteJoint3DRows + kRevoluteJoint3DLimitRows, body_a, body_b);

            // The motor drives the one spin the ball-socket pin leaves free about
            // its authored axis. A torque is a per-step impulse bound:
            // `torque * delta_time`, which makes the authored value a torque and
            // not a step-dependent impulse.
            JointMotor3D motor;
            motor.axis = rotate_by_quat(joint.revolute->motor_axis, body_a.orientation);
            motor.target_speed = joint.revolute->motor_speed;
            motor.max_impulse = joint.revolute->motor_max_torque * delta_time;
            motor.use_target = joint.revolute->motor_use_target;
            motor.target_position = joint.revolute->motor_target_angle;
            motor.stiffness = joint.revolute->motor_stiffness;
            motor.damping = joint.revolute->motor_damping;
            ConstraintRow3D motor_row{};
            if (motor.is_enabled()) {
                // A position target makes the motor a servo: it drives the swing
                // about `motor.axis` to `motor_target_angle` instead of a speed.
                // The current angle is the relative rotation projected onto the
                // axis, the same quantity the angular limits measure.
                const auto built = [&] {
                    if (!motor.use_target) {
                        return build_revolute_motor_row(body_a, body_b, motor);
                    }
                    const Vec3 axis = motor.axis.length_squared() > 0.0f ? motor.axis.normalized() : motor.axis;
                    const Quat relative = body_a.orientation.conjugate() * body_b.orientation;
                    const f32 angle = rotation_vector(relative).dot(axis);
                    return build_revolute_position_motor_row(body_a, body_b, motor, angle);
                }();
                if (built) {
                    motor_row = built.value();
                    apply_row(motor_row, body_a, body_b);
                }
            }
            row_reactions(rows, kRevoluteJoint3DRows + kRevoluteJoint3DLimitRows, inv_dt, reaction_force,
                          reaction_torque, peak_force);
            Vec3 motor_force{};
            Vec3 motor_torque{};
            f32 motor_peak = 0.0f;
            row_reactions(&motor_row, 1, inv_dt, motor_force, motor_torque, motor_peak);
            reaction_force += motor_force;
            reaction_torque += motor_torque;
            peak_force = std::max(peak_force, motor_peak);
        } else if (joint.fixed != nullptr) {
            FixedJoint3DParams params;
            params.anchor_a = joint.fixed->anchor_a;
            params.anchor_b = joint.fixed->anchor_b;
            params.reference_relative = joint.fixed->reference_relative;

            ConstraintRow3D rows[kFixedJoint3DRows];
            if (auto built = build_fixed_rows(body_a, body_b, params, delta_time, rows); !built) {
                continue;
            }
            // Rows 0-2 pin the anchors, rows 3-5 lock the rotation.
            apply_translation_rows(rows, kRevoluteJoint3DRows, body_a, body_b);
            for (usize i = kRevoluteJoint3DRows; i < kFixedJoint3DRows; ++i) {
                apply_row(rows[i], body_a, body_b);
                apply_row_orientation(rows[i], body_a, body_b);
            }
            row_reactions(rows, kFixedJoint3DRows, inv_dt, reaction_force, reaction_torque, peak_force);
        } else {
            PrismaticJoint3DParams params;
            params.anchor_a = joint.prismatic->anchor_a;
            params.anchor_b = joint.prismatic->anchor_b;
            params.axis_a = joint.prismatic->axis;
            params.reference_relative = joint.prismatic->reference_relative;
            params.enable_limits = joint.prismatic->enable_limits;
            params.lower_translation = joint.prismatic->lower_translation;
            params.upper_translation = joint.prismatic->upper_translation;

            ConstraintRow3D rows[kPrismaticJoint3DRows];
            if (auto built = build_prismatic_rows(body_a, body_b, params, delta_time, rows); !built) {
                continue;
            }
            // Rows 0-1 remove perpendicular translation; rows 2-4 lock the
            // rotation; rows 5-6 are the translation limits (zero when off).
            apply_translation_rows(rows, kPrismatic3DRotationRow, body_a, body_b);
            for (usize i = kPrismatic3DRotationRow; i < kPrismatic3DLowerLimitRow; ++i) {
                apply_row(rows[i], body_a, body_b);
                apply_row_orientation(rows[i], body_a, body_b);
            }
            for (usize i = kPrismatic3DLowerLimitRow; i < kPrismaticJoint3DRows; ++i) {
                apply_row(rows[i], body_a, body_b);
                apply_row_position(rows[i], body_a, body_b);
            }

            // The linear motor drives the slide the joint leaves free. A force is
            // a per-step impulse bound: `force * delta_time`.
            JointMotor3D motor;
            motor.target_speed = joint.prismatic->motor_speed;
            motor.max_impulse = joint.prismatic->motor_max_force * delta_time;
            motor.use_target = joint.prismatic->motor_use_target;
            motor.target_position = joint.prismatic->motor_target_translation;
            motor.stiffness = joint.prismatic->motor_stiffness;
            motor.damping = joint.prismatic->motor_damping;
            ConstraintRow3D motor_row{};
            if (motor.is_enabled()) {
                // A position target makes the motor a servo: it drives the slide
                // to `motor_target_translation` instead of a speed.
                const auto built =
                    motor.use_target
                        ? build_prismatic_position_motor_row(body_a, body_b, params, motor,
                                                             prismatic_slide_coordinate(body_a, body_b, params))
                        : build_prismatic_motor_row(body_a, body_b, params, motor);
                if (built) {
                    motor_row = built.value();
                    apply_row(motor_row, body_a, body_b);
                }
            }
            row_reactions(rows, kPrismaticJoint3DRows, inv_dt, reaction_force, reaction_torque, peak_force);
            Vec3 motor_force{};
            Vec3 motor_torque{};
            f32 motor_peak = 0.0f;
            row_reactions(&motor_row, 1, inv_dt, motor_force, motor_torque, motor_peak);
            reaction_force += motor_force;
            reaction_torque += motor_torque;
            peak_force = std::max(peak_force, motor_peak);
        }

        joint.reaction_force = reaction_force;
        joint.reaction_torque = reaction_torque;
        joint.peak_reaction_force = peak_force;

        // A break threshold snaps the joint: it stops being enforced from the
        // next step on, so the bodies part under a load they could not carry. A
        // joint with both thresholds at zero never breaks.
        const f32 break_force = joint.break_force();
        const f32 break_torque = joint.break_torque();
        if ((break_force > 0.0f && peak_force > break_force) ||
            (break_torque > 0.0f && reaction_torque.length() > break_torque)) {
            joint.set_broken(true);
            // Report the snap on the step it happened. A broken joint is skipped
            // from the next step on, so this is recorded exactly once.
            break_events_.push_back(JointBreak{joint.body_a(), joint.body_b(), peak_force, reaction_torque.length()});
        }

        store_joint_body(*joint.a, body_a);
        store_joint_body(*joint.b, body_b);
        ++joints_solved_;
    }
}

Physics3DSystem::JointReaction Physics3DSystem::joint_reaction(const Uuid& body_a, const Uuid& body_b) const noexcept {
    for (const Joint& joint : joints_) {
        if (joint.body_a() == body_a && joint.body_b() == body_b) {
            return JointReaction{joint.reaction_force, joint.reaction_torque, joint.peak_reaction_force};
        }
    }
    return JointReaction{};
}

void Physics3DSystem::build_islands() {
    // Only dynamic bodies are island vertices: static geometry is collided with
    // but never conducts motion between the bodies resting on it, so a link to a
    // static body is dropped. That is what makes a crate on the left of a floor
    // and a crate on the right separate islands even though both touch it.
    island_vertex_body_.clear();
    body_vertex_.assign(bodies_.size(), kNoVertex);
    for (usize i = 0; i < bodies_.size(); ++i) {
        if (bodies_[i].inv_mass > 0.0f) {
            body_vertex_[i] = island_vertex_body_.size();
            island_vertex_body_.push_back(i);
        }
    }

    // Edges. A link is a pair of dynamic bodies whose bounds overlap (the broad
    // phase's notion of "may be touching") or a joint between two dynamic
    // bodies. The bounds test is deliberately conservative: it may join two
    // bodies that are near but not quite touching, which only makes sleeping
    // more conservative (the group wakes and sleeps together), never less safe.
    // Using bounds rather than the exact contact is what lets the graph be built
    // before the solver runs, so a moving body wakes a sleeper in the same step
    // it reaches it.
    //
    // This enumeration is separate from the solver's uniform-grid broad phase:
    // the island graph is built before integration, over the pre-step bounds,
    // while the broad phase is built after it, over the post-step bounds. It is
    // O(n^2) and is the next thing to fold into the broad phase if the two
    // passes are ever brought to the same point in the step. The order is bodies
    // in array order, so the link order -- and therefore the islands -- is
    // deterministic.
    island_links_.clear();
    for (usize i = 0; i < bodies_.size(); ++i) {
        if (body_vertex_[i] == kNoVertex || bodies_[i].collider == nullptr) {
            continue;
        }
        const Aabb3D bounds_a = bodies_[i].collider->bounds(bodies_[i].position);
        for (usize j = i + 1; j < bodies_.size(); ++j) {
            if (body_vertex_[j] == kNoVertex || bodies_[j].collider == nullptr) {
                continue;
            }
            const Aabb3D bounds_b = bodies_[j].collider->bounds(bodies_[j].position);
            if (bounds_overlap(bounds_a, bounds_b)) {
                island_links_.push_back(physics::IslandLink{body_vertex_[i], body_vertex_[j]});
            }
        }
    }

    // Joints link two dynamic bodies. An end that is nil, missing, or not a
    // simulated body contributes no link, so a joint to an immovable pivot does
    // not join two islands.
    for (const Joint& joint : joints_) {
        const Uuid& id_a = joint.body_a();
        const Uuid& id_b = joint.body_b();
        const auto index_a = body_index_.find(id_a);
        const auto index_b = body_index_.find(id_b);
        if (index_a == body_index_.end() || index_b == body_index_.end()) {
            continue;
        }
        const usize vertex_a = body_vertex_[index_a->second];
        const usize vertex_b = body_vertex_[index_b->second];
        if (vertex_a == kNoVertex || vertex_b == kNoVertex) {
            continue;
        }
        island_links_.push_back(physics::IslandLink{vertex_a, vertex_b});
    }

    islands_.build(island_vertex_body_.size(), island_links_);

    // Seed the awake flags from the bodies' current state. A body that is awake
    // (including one that can never sleep) makes its island awake.
    island_awake_.assign(islands_.island_count(), false);
    for (usize vertex = 0; vertex < island_vertex_body_.size(); ++vertex) {
        if (!asleep_[island_vertex_body_[vertex]]) {
            island_awake_[islands_.island_of_body()[vertex]] = true;
        }
    }
}

void Physics3DSystem::wake_island(usize index) {
    if (index >= islands_.island_count()) {
        return;
    }
    island_awake_[index] = true;
    for (const usize vertex : islands_.islands()[index]) {
        const usize body = island_vertex_body_[vertex];
        if (asleep_[body]) {
            asleep_[body] = false;
            --sleeping_bodies_;
            // Clear the body's own sleeping flag and restart its rest timer. An
            // already-awake body in the island keeps its timer, so a body that
            // has been settling is not sent back to the start by a neighbour
            // being woken.
            if (bodies_[body].body != nullptr) {
                bodies_[body].body->wake();
            }
        }
    }
}

void Physics3DSystem::apply_wake_checks() {
    // A contact or a joint to an *awake* dynamic body wakes the island. The
    // island awake flags were seeded from the bodies in `build_islands`, so a
    // flag is true exactly when some body in it was already awake; here that
    // wake is propagated across the whole island, which is what wakes a sleeping
    // body joined to a moving one or resting against a moving one.
    //
    // Because the graph already links the pair that is touching this step, a
    // moving body wakes a sleeper before the solver runs: the solver can never
    // move an awake body into a still-sleeping one.
    for (usize island = 0; island < islands_.island_count(); ++island) {
        if (island_awake_[island]) {
            wake_island(island);
        }
    }
}

void Physics3DSystem::apply_sleep_checks(f32 delta_time) {
    for (usize island = 0; island < islands_.island_count(); ++island) {
        if (!island_awake_[island]) {
            continue;
        }
        // An awake island advances each body's rest timer. A body that is still
        // moving resets its own timer; a body below the thresholds accumulates.
        // The island may only sleep when every body in it has accumulated long
        // enough and can_sleep.
        bool ready = true;
        for (const usize vertex : islands_.islands()[island]) {
            const usize body_index = island_vertex_body_[vertex];
            RigidBody3D* component = bodies_[body_index].body;
            if (component == nullptr) {
                continue;
            }
            if (!component->can_sleep) {
                ready = false;
                component->sleep_timer = 0.0f;
                continue;
            }
            // The write-back above has already synced the component's velocity,
            // so the component's own rest test is current.
            if (component->is_resting()) {
                component->sleep_timer += delta_time;
            } else {
                component->sleep_timer = 0.0f;
            }
            if (component->sleep_timer < component->sleep_time) {
                ready = false;
            }
        }
        if (ready) {
            // Every body in the island has been still long enough: sleep the
            // whole island at once, so the group stops as a unit rather than one
            // body at a time.
            for (const usize vertex : islands_.islands()[island]) {
                const usize body_index = island_vertex_body_[vertex];
                RigidBody3D* component = bodies_[body_index].body;
                if (component == nullptr) {
                    continue;
                }
                if (!asleep_[body_index]) {
                    asleep_[body_index] = true;
                    ++sleeping_bodies_;
                }
                component->sleep();
            }
            island_awake_[island] = false;
        }
    }
}

void Physics3DSystem::apply_continuous_collisions() {
    continuous_hits_ = 0;
    for (usize i = 0; i < bodies_.size(); ++i) {
        Body& mover = bodies_[i];
        if (mover.inv_mass <= 0.0f || asleep_[i] || mover.collider == nullptr) {
            continue;
        }
        const Vec3 start = previous_positions_[i];
        const Vec3 displacement = mover.position - start;
        const Quat start_orientation = previous_orientations_[i];
        const Quat end_orientation = mover.orientation;

        // Only a body moving a meaningful fraction of its own size in one step
        // can tunnel: the discrete pass sees both endpoints, so a slow body is
        // caught by it. Sweeping every resting body as well would double the
        // cost and, worse, clamp a body that is merely settling against the
        // ground. The threshold scales with the body, so it holds in any world
        // unit.
        const f32 size = mover.collider->shape == ShapeType3D::Sphere
                             ? mover.collider->radius
                             : std::min({mover.collider->half_extent.x, mover.collider->half_extent.y,
                                         mover.collider->half_extent.z});
        const bool linear_motion = displacement.length_squared() > size * size;

        // A spinning box can sweep a corner through a wall while its centre
        // barely moves, which the linear sweep cannot see. The corner's arc
        // length is the turn times the shape's bounding radius, so only a turn
        // whose arc exceeds the body's own size can tunnel. A sphere's shape does
        // not change as it turns, so rotation alone can never tunnel one.
        const f32 spin_radius = mover.collider->half_extent.length();
        const f32 turn_angle = quat_angle_between(start_orientation, end_orientation);
        const bool rotational_motion = mover.collider->shape == ShapeType3D::Box && turn_angle * spin_radius > size;
        if (!linear_motion && !rotational_motion) {
            continue;
        }

        f32 linear_earliest = 1.0f;
        Vec3 linear_normal{};
        f32 linear_restitution = 0.0f;
        bool linear_hit = false;
        f32 rotational_earliest = 1.0f;
        bool rotational_hit = false;
        for (usize j = 0; j < bodies_.size(); ++j) {
            if (j == i) {
                continue;
            }
            const Body& target = bodies_[j];
            if (target.collider == nullptr) {
                continue;
            }
            // Only static geometry is swept against for now. A moving pair is
            // still resolved by the discrete pass; sweeping both would need
            // their relative motion, which is a later refinement.
            if (target.inv_mass > 0.0f) {
                continue;
            }
            if (!mover.collider->can_collide_with(*target.collider)) {
                continue;
            }
            if (mover.collider->is_trigger || target.collider->is_trigger) {
                continue; // a sensor does not stop motion
            }

            if (linear_motion) {
                // The shapes are taken as their bounds: exact for two axis-aligned
                // boxes, conservative for a sphere or a rotated box, so the sweep
                // never misses a contact. A rotated body is swept as the box that
                // contains it, the same limit the discrete collider has.
                const Aabb3D mover_bounds = mover.collider->bounds(start);
                const Aabb3D target_bounds = target.collider->bounds(target.position);
                const Sweep3D sweep = sweep_shape(mover_bounds, displacement, target_bounds);
                // A sweep that starts already touching (time zero) is a resting
                // contact, not a crossing: the discrete solver owns it, and
                // clamping here would freeze a body sliding along the ground it
                // rests on. Only a contact first reached partway through the
                // motion is a tunnelling case the continuous pass must stop.
                if (sweep.hit && sweep.time > 0.0f && sweep.time < linear_earliest) {
                    linear_earliest = sweep.time;
                    linear_normal = sweep.normal;
                    linear_restitution = std::max(mover.restitution, target.restitution);
                    linear_hit = true;
                }
            }

            if (rotational_motion) {
                const RotationSweep3D spin = sweep_rotation(*mover.collider, start, start_orientation, end_orientation,
                                                            *target.collider, target.position, target.orientation);
                if (spin.hit && spin.time < rotational_earliest) {
                    rotational_earliest = spin.time;
                    rotational_hit = true;
                }
            }
        }

        if (!linear_hit && !rotational_hit) {
            continue;
        }

        // Clamp the motion to the first touch, leaving the body at the surface,
        // and apply the same restitution rule the discrete solver uses to the
        // velocity component into the surface. Without this the body would
        // accumulate speed through the wall and be even deeper next step.
        if (linear_hit) {
            mover.position = start + displacement * linear_earliest;
            const f32 into = mover.velocity.dot(linear_normal);
            if (into < 0.0f) {
                mover.velocity -= linear_normal * ((1.0f + linear_restitution) * into);
            }
        }
        if (rotational_hit) {
            // Clamp the turn to the first touch: the corner cannot sweep past
            // the wall. The spin is shed -- a wall stops the rotation into it --
            // while any linear motion is left to the discrete solver.
            mover.orientation = Quat::slerp(start_orientation, end_orientation, rotational_earliest);
            mover.angular_velocity = Vec3{};
        }
        ++continuous_hits_;
    }
}

bool Physics3DSystem::same_island(const Uuid& a, const Uuid& b) const {
    const auto index_a = body_index_.find(a);
    const auto index_b = body_index_.find(b);
    if (index_a == body_index_.end() || index_b == body_index_.end()) {
        return false;
    }
    const usize vertex_a = body_vertex_[index_a->second];
    const usize vertex_b = body_vertex_[index_b->second];
    if (vertex_a == kNoVertex || vertex_b == kNoVertex) {
        return false;
    }
    return islands_.same_island(vertex_a, vertex_b);
}

void Physics3DSystem::reconcile_contacts(Scene& scene) {
    // Diff the pairs that touch now against those that touched last frame.
    // Sorting both makes the diff a linear merge rather than an O(n^2) scan, and
    // makes the emitted order deterministic.
    std::sort(active_pairs_.begin(), active_pairs_.end());
    std::sort(previous_pairs_.begin(), previous_pairs_.end());

    usize i = 0;
    usize j = 0;
    while (i < active_pairs_.size() && j < previous_pairs_.size()) {
        if (active_pairs_[i] == previous_pairs_[j]) {
            ++i;
            ++j;
        } else if (active_pairs_[i] < previous_pairs_[j]) {
            append_event(ContactPhase::Begin, active_pairs_[i], scene);
            ++i;
        } else {
            append_event(ContactPhase::End, previous_pairs_[j], scene);
            ++j;
        }
    }
    for (; i < active_pairs_.size(); ++i) {
        append_event(ContactPhase::Begin, active_pairs_[i], scene);
    }
    for (; j < previous_pairs_.size(); ++j) {
        append_event(ContactPhase::End, previous_pairs_[j], scene);
    }

    previous_pairs_.swap(active_pairs_);
}

void Physics3DSystem::append_event(ContactPhase phase, const BodyPair& pair, Scene& scene) {
    ContactEvent event;
    event.phase = phase;
    event.a = scene.find_node(pair.first);
    event.b = scene.find_node(pair.second);
    // A node that left the scene between the previous frame and this one cannot
    // be resolved; skip the event rather than reporting a dangling pointer.
    if (event.a == nullptr || event.b == nullptr) {
        return;
    }
    // For a Begin this is where the pair first touched this step; for an End it
    // is the last recorded touch of the pair, which is the closest the previous
    // frame got to the point of separation.
    event.point = pair.point;
    event.normal = pair.normal;
    events_.push_back(event);
}

} // namespace fe::physics3d
