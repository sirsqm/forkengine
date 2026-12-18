// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once
#include "fe/reflect/Property.h"
#include "fe/resources/ResourceManager.h"
#include "fe/script/ScriptRegistry.h"
#include <unordered_map>

namespace fe::editor {
inline std::unique_ptr<Script> copy_script(const Script& source, const ScriptRegistry& registry,
                                           const std::unordered_map<Uuid, Uuid>& ids, ResourceManager* resources) {
    auto result = registry.create(source.name());
    const auto* desc = registry.find(source.name());
    if (!result || !desc)
        return nullptr;
    const auto copy_fields = [&](auto&& self, const std::vector<reflect::Property>& fields) -> void {
        for (const auto& property : fields) {
            if (property.is_group())
                self(self, property.members);
            else if (property.kind() == reflect::ValueKind::ResourceRef) {
                if (resources && property.resource_ref && property.resolve_resource)
                    (void)property.resolve_resource(result.get(), property.resource_ref(&source), *resources);
            } else if (const auto value = reflect::read_property(property, &source); value) {
                if (const auto* id = std::get_if<Uuid>(&*value); id && ids.contains(*id))
                    (void)reflect::write_property(property, result.get(), ids.at(*id));
                else
                    (void)reflect::write_property(property, result.get(), *value);
            }
        }
    };
    copy_fields(copy_fields, desc->properties);
    result->set_enabled(source.enabled());
    return result;
}
} // namespace fe::editor
