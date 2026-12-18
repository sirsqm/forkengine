// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/core/Error.h"
#include "fe/scene/Transform.h"

#include <string>
#include <string_view>
#include <vector>

namespace fe::anim {

struct TransformKey {
    f32 time = 0.0f;
    Transform transform{};
};

// Local-space keys, sorted by time. Duplicate times replace the earlier key.
class TransformTimeline {
public:
    void add(TransformKey key);
    [[nodiscard]] Transform sample(f32 time) const noexcept;
    [[nodiscard]] f32 duration() const noexcept;
    [[nodiscard]] const std::vector<TransformKey>& keys() const noexcept { return keys_; }
    void erase(usize index);
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] static Result<TransformTimeline> parse(std::string_view text);

private:
    std::vector<TransformKey> keys_;
};

} // namespace fe::anim
