// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/physics3d/Physics3DTypes.h"

#include "fe/physics3d/Collider3D.h"
#include "fe/physics3d/DistanceJoint3D.h"
#include "fe/physics3d/FixedJoint3D.h"
#include "fe/physics3d/PrismaticJoint3D.h"
#include "fe/physics3d/RevoluteJoint3D.h"
#include "fe/physics3d/RigidBody3D.h"
#include "fe/reflect/PropertyBuilders.h"
#include "fe/reflect/Registry.h"

#include <memory>

// The physics3d component registrations, in the same style as PhysicsTypes.cpp:
// each block describes a component's properties once, and the serializer and the
// inspector read those descriptions rather than naming the types. This is what
// makes a collider and a rigid body serialize and appear in the inspector with no
// per-type code in either.

namespace fe::reflect {
namespace {

// A property over the Collider3D shape enum. ValueKind has no enum kind, so the
// shape is exposed as an int (0 = box, 1 = sphere). The setter clamps to the valid
// range rather than trusting a hand-edited document, matching the total
// conversions the other builders use.
Property make_shape_property() {
    Property property;
    property.name = "shape";
    property.value_kind = ValueKind::Int;
    property.getter = [](const void* object) -> Value {
        return static_cast<i64>(static_cast<const physics3d::Collider3D*>(object)->shape);
    };
    property.setter = [](void* object, const Value& value) -> bool {
        const auto* as_int = std::get_if<i64>(&value);
        if (as_int == nullptr) {
            return false;
        }
        auto* collider = static_cast<physics3d::Collider3D*>(object);
        collider->shape = *as_int == 1 ? physics3d::ShapeType3D::Sphere : physics3d::ShapeType3D::Box;
        return true;
    };
    property.default_value = static_cast<i64>(physics3d::ShapeType3D::Box);
    return property;
}

void register_collider3d(Registry& registry) {
    physics3d::Collider3D defaults;

    TypeDesc desc;
    desc.name = physics3d::Collider3D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<physics3d::Collider3D>()); };

    desc.properties.push_back(make_shape_property());
    desc.properties.push_back(make_vector_group<physics3d::Collider3D, Vec3>(
        "half_extent", &physics3d::Collider3D::half_extent, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(
        make_scalar<physics3d::Collider3D, f32>("radius", &physics3d::Collider3D::radius, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::Collider3D, f32>(
        "restitution", &physics3d::Collider3D::restitution, ValueKind::Float, &defaults));
    // The per-collider bounce cutoff. The default is negative, which means "use
    // the world's", so a document written before this refinement reads back
    // unchanged.
    desc.properties.push_back(make_scalar<physics3d::Collider3D, f32>(
        "restitution_threshold", &physics3d::Collider3D::restitution_threshold, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::Collider3D, f32>("friction", &physics3d::Collider3D::friction,
                                                                      ValueKind::Float, &defaults));

    // Collision filtering. `layer` and `mask` are bit sets, exposed as integers
    // (the inspector shows them as an int field); `is_trigger` is a bool. All
    // three serialize, so a saved scene keeps its filtering.
    desc.properties.push_back(
        make_scalar<physics3d::Collider3D, u32>("layer", &physics3d::Collider3D::layer, ValueKind::Int, &defaults));
    desc.properties.push_back(
        make_scalar<physics3d::Collider3D, u32>("mask", &physics3d::Collider3D::mask, ValueKind::Int, &defaults));
    desc.properties.push_back(make_scalar<physics3d::Collider3D, bool>("is_trigger", &physics3d::Collider3D::is_trigger,
                                                                       ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::Collider3D, bool>("enabled", &physics3d::Collider3D::enabled,
                                                                       ValueKind::Bool, &defaults));

    registry.register_type(std::move(desc));
}

void register_rigid_body3d(Registry& registry) {
    physics3d::RigidBody3D defaults;

    TypeDesc desc;
    desc.name = physics3d::RigidBody3D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<physics3d::RigidBody3D>()); };

    desc.properties.push_back(make_vector_group<physics3d::RigidBody3D, Vec3>(
        "velocity", &physics3d::RigidBody3D::velocity, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::RigidBody3D, Vec3>(
        "angular_velocity", &physics3d::RigidBody3D::angular_velocity, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::RigidBody3D, Vec3>("torque", &physics3d::RigidBody3D::torque,
                                                                              "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(
        make_scalar<physics3d::RigidBody3D, f32>("mass", &physics3d::RigidBody3D::mass, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>("inertia", &physics3d::RigidBody3D::inertia,
                                                                       ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "linear_damping", &physics3d::RigidBody3D::linear_damping, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "angular_damping", &physics3d::RigidBody3D::angular_damping, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>("max_speed", &physics3d::RigidBody3D::max_speed,
                                                                       ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "max_angular_speed", &physics3d::RigidBody3D::max_angular_speed, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, bool>("kinematic", &physics3d::RigidBody3D::kinematic,
                                                                        ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, bool>(
        "affected_by_gravity", &physics3d::RigidBody3D::affected_by_gravity, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "gravity_scale", &physics3d::RigidBody3D::gravity_scale, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, bool>(
        "fixed_rotation", &physics3d::RigidBody3D::fixed_rotation, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, bool>("can_sleep", &physics3d::RigidBody3D::can_sleep,
                                                                        ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "sleep_time", &physics3d::RigidBody3D::sleep_time, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "sleep_linear_threshold", &physics3d::RigidBody3D::sleep_linear_threshold, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RigidBody3D, f32>(
        "sleep_angular_threshold", &physics3d::RigidBody3D::sleep_angular_threshold, ValueKind::Float, &defaults));

    registry.register_type(std::move(desc));
}

// A body reference: a node id, stored as a Uuid. The default is a nil id, which
// the solver treats as "unset" and skips, so a freshly created joint is inert
// until it is pointed at two bodies.
template <typename Joint>
Property make_body_ref_property(std::string name, Uuid Joint::* field) {
    Property property;
    property.name = std::move(name);
    property.value_kind = ValueKind::Uuid;
    property.getter = [field](const void* object) -> Value { return static_cast<const Joint*>(object)->*field; };
    property.setter = [field](void* object, const Value& value) -> bool {
        const auto* as_id = std::get_if<Uuid>(&value);
        if (as_id == nullptr) {
            return false;
        }
        static_cast<Joint*>(object)->*field = *as_id;
        return true;
    };
    property.default_value = Uuid{};
    return property;
}

void register_distance_joint3d(Registry& registry) {
    physics3d::DistanceJoint3D defaults;

    TypeDesc desc;
    desc.name = physics3d::DistanceJoint3D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<physics3d::DistanceJoint3D>()); };

    desc.properties.push_back(make_body_ref_property("body_a", &physics3d::DistanceJoint3D::body_a));
    desc.properties.push_back(make_body_ref_property("body_b", &physics3d::DistanceJoint3D::body_b));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "rest_length", &physics3d::DistanceJoint3D::rest_length, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "stiffness", &physics3d::DistanceJoint3D::stiffness, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "damping", &physics3d::DistanceJoint3D::damping, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "min_length", &physics3d::DistanceJoint3D::min_length, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "max_length", &physics3d::DistanceJoint3D::max_length, ValueKind::Float, &defaults));

    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "break_force", &physics3d::DistanceJoint3D::break_force, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, f32>(
        "break_torque", &physics3d::DistanceJoint3D::break_torque, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::DistanceJoint3D, bool>(
        "broken", &physics3d::DistanceJoint3D::broken, ValueKind::Bool, &defaults));
    registry.register_type(std::move(desc));
}

void register_revolute_joint3d(Registry& registry) {
    physics3d::RevoluteJoint3D defaults;

    TypeDesc desc;
    desc.name = physics3d::RevoluteJoint3D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<physics3d::RevoluteJoint3D>()); };

    desc.properties.push_back(make_body_ref_property("body_a", &physics3d::RevoluteJoint3D::body_a));
    desc.properties.push_back(make_body_ref_property("body_b", &physics3d::RevoluteJoint3D::body_b));
    desc.properties.push_back(make_vector_group<physics3d::RevoluteJoint3D, Vec3>(
        "anchor_a", &physics3d::RevoluteJoint3D::anchor_a, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::RevoluteJoint3D, Vec3>(
        "anchor_b", &physics3d::RevoluteJoint3D::anchor_b, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::RevoluteJoint3D, Vec3>(
        "motor_axis", &physics3d::RevoluteJoint3D::motor_axis, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "motor_speed", &physics3d::RevoluteJoint3D::motor_speed, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "motor_max_torque", &physics3d::RevoluteJoint3D::motor_max_torque, ValueKind::Float, &defaults));

    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, bool>(
        "motor_use_target", &physics3d::RevoluteJoint3D::motor_use_target, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "motor_target_angle", &physics3d::RevoluteJoint3D::motor_target_angle, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "motor_stiffness", &physics3d::RevoluteJoint3D::motor_stiffness, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "motor_damping", &physics3d::RevoluteJoint3D::motor_damping, ValueKind::Float, &defaults));

    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, bool>(
        "enable_limits", &physics3d::RevoluteJoint3D::enable_limits, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_vector_group<physics3d::RevoluteJoint3D, Vec3>(
        "limit_axis", &physics3d::RevoluteJoint3D::limit_axis, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "lower_angle", &physics3d::RevoluteJoint3D::lower_angle, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "upper_angle", &physics3d::RevoluteJoint3D::upper_angle, ValueKind::Float, &defaults));

    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "break_force", &physics3d::RevoluteJoint3D::break_force, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, f32>(
        "break_torque", &physics3d::RevoluteJoint3D::break_torque, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::RevoluteJoint3D, bool>(
        "broken", &physics3d::RevoluteJoint3D::broken, ValueKind::Bool, &defaults));
    registry.register_type(std::move(desc));
}

// A quaternion property: a four-float group, the same shape make_vector_group
// gives a Vec4, but named "Quat" and with the (x, y, z, w) member order a
// rotation reads in. Quat is standard-layout with four floats, so the shared
// vector-group builder already handles the storage.
template <typename Class>
Property make_quat_group(std::string name, Quat Class::* field) {
    return make_vector_group<Class, Quat>(std::move(name), field, "Quat", {"x", "y", "z", "w"});
}

void register_fixed_joint3d(Registry& registry) {
    physics3d::FixedJoint3D defaults;

    TypeDesc desc;
    desc.name = physics3d::FixedJoint3D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<physics3d::FixedJoint3D>()); };

    desc.properties.push_back(make_body_ref_property("body_a", &physics3d::FixedJoint3D::body_a));
    desc.properties.push_back(make_body_ref_property("body_b", &physics3d::FixedJoint3D::body_b));
    desc.properties.push_back(make_vector_group<physics3d::FixedJoint3D, Vec3>(
        "anchor_a", &physics3d::FixedJoint3D::anchor_a, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::FixedJoint3D, Vec3>(
        "anchor_b", &physics3d::FixedJoint3D::anchor_b, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_quat_group("reference_relative", &physics3d::FixedJoint3D::reference_relative));

    desc.properties.push_back(make_scalar<physics3d::FixedJoint3D, f32>(
        "break_force", &physics3d::FixedJoint3D::break_force, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::FixedJoint3D, f32>(
        "break_torque", &physics3d::FixedJoint3D::break_torque, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::FixedJoint3D, bool>("broken", &physics3d::FixedJoint3D::broken,
                                                                         ValueKind::Bool, &defaults));
    registry.register_type(std::move(desc));
}

void register_prismatic_joint3d(Registry& registry) {
    physics3d::PrismaticJoint3D defaults;

    TypeDesc desc;
    desc.name = physics3d::PrismaticJoint3D::kTypeName;
    desc.factory = [] { return std::unique_ptr<Component>(std::make_unique<physics3d::PrismaticJoint3D>()); };

    desc.properties.push_back(make_body_ref_property("body_a", &physics3d::PrismaticJoint3D::body_a));
    desc.properties.push_back(make_body_ref_property("body_b", &physics3d::PrismaticJoint3D::body_b));
    desc.properties.push_back(make_vector_group<physics3d::PrismaticJoint3D, Vec3>(
        "anchor_a", &physics3d::PrismaticJoint3D::anchor_a, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::PrismaticJoint3D, Vec3>(
        "anchor_b", &physics3d::PrismaticJoint3D::anchor_b, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_vector_group<physics3d::PrismaticJoint3D, Vec3>(
        "axis", &physics3d::PrismaticJoint3D::axis, "Vec3", {"x", "y", "z"}));
    desc.properties.push_back(make_quat_group("reference_relative", &physics3d::PrismaticJoint3D::reference_relative));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, bool>(
        "enable_limits", &physics3d::PrismaticJoint3D::enable_limits, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "lower_translation", &physics3d::PrismaticJoint3D::lower_translation, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "upper_translation", &physics3d::PrismaticJoint3D::upper_translation, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "motor_speed", &physics3d::PrismaticJoint3D::motor_speed, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "motor_max_force", &physics3d::PrismaticJoint3D::motor_max_force, ValueKind::Float, &defaults));

    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, bool>(
        "motor_use_target", &physics3d::PrismaticJoint3D::motor_use_target, ValueKind::Bool, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "motor_target_translation", &physics3d::PrismaticJoint3D::motor_target_translation, ValueKind::Float,
        &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "motor_stiffness", &physics3d::PrismaticJoint3D::motor_stiffness, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "motor_damping", &physics3d::PrismaticJoint3D::motor_damping, ValueKind::Float, &defaults));

    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "break_force", &physics3d::PrismaticJoint3D::break_force, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, f32>(
        "break_torque", &physics3d::PrismaticJoint3D::break_torque, ValueKind::Float, &defaults));
    desc.properties.push_back(make_scalar<physics3d::PrismaticJoint3D, bool>(
        "broken", &physics3d::PrismaticJoint3D::broken, ValueKind::Bool, &defaults));
    registry.register_type(std::move(desc));
}

} // namespace

void register_physics3d_types() {
    Registry& registry = Registry::instance();
    register_collider3d(registry);
    register_rigid_body3d(registry);
    register_distance_joint3d(registry);
    register_revolute_joint3d(registry);
    register_fixed_joint3d(registry);
    register_prismatic_joint3d(registry);
}

} // namespace fe::reflect
