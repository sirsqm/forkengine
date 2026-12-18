// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/scene/Component.h"

#include <string>

namespace fe {

// Editor metadata for an explicitly linked prefab instance. Runtime uses the
// materialized subtree and has no dependency on the source file.
class PrefabLink final : public Component {
public:
    static constexpr const char* kTypeName = "PrefabLink";
    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }
    std::string source;
    std::string baseline;
    std::string identities;
};

} // namespace fe
