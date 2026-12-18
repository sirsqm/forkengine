// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/anim/TransformTimeline.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace fe::anim {
namespace {
Vec3 interpolate(Vec3 a, Vec3 b, f32 t) {
    return a + (b - a) * t;
}

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

nlohmann::json vector_json(Vec3 v) {
    return {v.x, v.y, v.z};
}

bool read_vector(const nlohmann::json& j, Vec3& out) {
    if (!j.is_array() || j.size() != 3 || !j[0].is_number() || !j[1].is_number() || !j[2].is_number())
        return false;
    out = Vec3{j[0].get<f32>(), j[1].get<f32>(), j[2].get<f32>()};
    return finite(out);
}
} // namespace

void TransformTimeline::add(TransformKey key) {
    if (!std::isfinite(key.time) || key.time < 0 || !finite(key.transform.position) ||
        !finite(key.transform.rotation) || !finite(key.transform.scale))
        return;
    auto it = std::lower_bound(keys_.begin(), keys_.end(), key.time,
                               [](const TransformKey& item, f32 time) { return item.time < time; });
    if (it != keys_.end() && it->time == key.time)
        *it = key;
    else
        keys_.insert(it, key);
}

void TransformTimeline::erase(usize index) {
    if (index < keys_.size())
        keys_.erase(keys_.begin() + static_cast<std::ptrdiff_t>(index));
}

f32 TransformTimeline::duration() const noexcept {
    return keys_.empty() ? 0.0f : keys_.back().time;
}

Transform TransformTimeline::sample(f32 time) const noexcept {
    if (keys_.empty())
        return {};
    if (!std::isfinite(time) || time <= keys_.front().time)
        return keys_.front().transform;
    if (time >= keys_.back().time)
        return keys_.back().transform;
    auto right =
        std::upper_bound(keys_.begin(), keys_.end(), time, [](f32 t, const TransformKey& key) { return t < key.time; });
    const auto& left = *(right - 1);
    const f32 t = (time - left.time) / (right->time - left.time);
    return {interpolate(left.transform.position, right->transform.position, t),
            interpolate(left.transform.rotation, right->transform.rotation, t),
            interpolate(left.transform.scale, right->transform.scale, t)};
}

std::string TransformTimeline::serialize() const {
    auto result = nlohmann::json::array();
    for (const auto& key : keys_)
        result.push_back({{"time", key.time},
                          {"position", vector_json(key.transform.position)},
                          {"rotation", vector_json(key.transform.rotation)},
                          {"scale", vector_json(key.transform.scale)}});
    return result.dump();
}

Result<TransformTimeline> TransformTimeline::parse(std::string_view text) {
    auto json = nlohmann::json::parse(text, nullptr, false);
    if (!json.is_array())
        return Error("Transform keys must be a JSON array");
    TransformTimeline timeline;
    for (const auto& item : json) {
        TransformKey key;
        if (!item.is_object() || !item.contains("time") || !item["time"].is_number() || !item.contains("position") ||
            !read_vector(item["position"], key.transform.position) || !item.contains("rotation") ||
            !read_vector(item["rotation"], key.transform.rotation) || !item.contains("scale") ||
            !read_vector(item["scale"], key.transform.scale))
            return Error("Invalid transform key");
        key.time = item["time"].get<f32>();
        if (!std::isfinite(key.time) || key.time < 0)
            return Error("Invalid transform key time");
        timeline.add(key);
    }
    return timeline;
}

} // namespace fe::anim
