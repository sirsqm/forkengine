// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <utility>

namespace fe {

// Requests are consumed at frame boundaries, after scripts finish updating.
// Paths are project-relative scene keys in exported games.
class SceneTransition {
public:
    void request(std::string path) { pending_ = std::move(path); }
    [[nodiscard]] std::string take() { return std::exchange(pending_, {}); }

private:
    std::string pending_;
};

} // namespace fe
