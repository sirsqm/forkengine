// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/script/ScriptLibrary.h"

#include "fe/core/FileSystem.h"
#include "fe/scene/Node.h"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <utility>

namespace fe {
namespace {

// Resolves a module's logical path to a real file: an explicit path is used as
// given; a bare name gets the platform's shared-library suffix (ADR-0061).
[[nodiscard]] std::string resolve_module_path(std::string_view path) {
    if (fs::exists(path)) {
        return std::string(path);
    }
    std::string decorated = DynamicLibrary::decorate(path);
    if (decorated != path && fs::exists(decorated)) {
        return decorated;
    }
    // Neither exists: return the decorated name so the load error names the file
    // the caller most likely meant.
    return decorated;
}

// Load a distinct file so a compiler can replace the original image on Windows.
[[nodiscard]] Error make_shadow_copy(std::string_view source, std::string& path, std::shared_ptr<std::string>& owner) {
    path = std::string(source) + "." + Uuid::generate().to_string() + fs::extension(source);
    if (Error error = fs::copy_file(source, path); error) {
        return error;
    }
    owner = std::shared_ptr<std::string>(new std::string(path), [](std::string* file) {
        std::error_code ignored;
        const auto* bytes = reinterpret_cast<const char8_t*>(file->data());
        std::filesystem::remove(std::filesystem::path(std::u8string(bytes, file->size())), ignored);
        delete file;
    });
    return Error::none();
}

} // namespace

ScriptLibrary::~ScriptLibrary() {
    // Order matters. Each registered behaviour is a std::function whose target
    // (and whose factory lambda) lives inside a module image. Destroying the
    // registry after the images are unloaded would run that code from unmapped
    // memory, so the registry is cleared here while the images are still mapped;
    // the members then unload in reverse declaration order.
    registry_ = ScriptRegistry{};
    modules_.clear();
}

Error ScriptLibrary::load_module(std::string_view path, bool shadow_copy) {
    if (path.empty()) {
        return Error("ScriptLibrary::load_module: empty path");
    }

    const std::string resolved = resolve_module_path(path);
    if (modules_.find(resolved) != modules_.end()) {
        return Error::none();
    }

    Module module;
    std::string load_path = resolved;
    if (shadow_copy) {
        if (Error error = make_shadow_copy(resolved, load_path, module.shadow); error) {
            return error;
        }
    }
    Error error = open_module(load_path, module, registry_);
    if (error) {
        return error;
    }

    FE_LOG_INFO("script module '%s' loaded with %zu behaviour(s)", resolved.c_str(), module.behaviours.size());
    // Record the image's write time now, so poll_changed() can report a later
    // rebuild of this module (the same scheme ResourceManager uses per resource).
    module.reload_stamp = fs::last_write_time_ns(resolved);
    modules_.emplace(resolved, std::move(module));
    return Error::none();
}

Error ScriptLibrary::reload_module(ScriptHost& host, std::string_view module_id, std::string_view new_image_path) {
    if (module_id.empty()) {
        return Error("ScriptLibrary::reload_module: empty module id");
    }

    const std::string resolved_id = resolve_module_path(module_id);
    auto it = modules_.find(resolved_id);
    if (it == modules_.end()) {
        return Error("ScriptLibrary::reload_module: module is not loaded: " + resolved_id);
    }

    const std::vector<std::string> old_behaviours = it->second.behaviours;
    // An empty replacement path means "reload from the same file" (the ordinary
    // rebuild-in-place case); otherwise the new code is at the given path.
    const std::string image_path = new_image_path.empty() ? resolved_id : resolve_module_path(new_image_path);

    // Stage registrations independently while the old image and scripts remain live.
    // The registry must be destroyed before the image that owns its factories.
    Module module;
    ScriptRegistry staged;
    std::string load_path = image_path;
    if (new_image_path.empty()) {
        // A distinct filename makes the OS loader map the rebuilt image even
        // while the previous image is still live.
        if (Error copy_error = make_shadow_copy(image_path, load_path, module.shadow); copy_error) {
            return copy_error;
        }
    }
    Error error = open_module(load_path, module, staged);
    if (error) {
        return error;
    }
    for (const std::string& name : module.behaviours) {
        if (registry_.contains(name) &&
            std::find(old_behaviours.begin(), old_behaviours.end(), name) == old_behaviours.end()) {
            return Error("script module reload conflicts with behaviour: " + name);
        }
    }
    for (const Binding& binding : bindings_) {
        if (std::find(old_behaviours.begin(), old_behaviours.end(), binding.behaviour) != old_behaviours.end() &&
            host.has_script(binding.node_id) && !staged.contains(binding.behaviour)) {
            return Error("script module reload is missing behaviour: " + binding.behaviour);
        }
    }

    std::vector<Binding> to_rebind;
    for (const Binding& binding : bindings_) {
        if (std::find(old_behaviours.begin(), old_behaviours.end(), binding.behaviour) == old_behaviours.end() ||
            !host.has_script(binding.node_id)) {
            continue;
        }
        Node* node = host.node(binding.node_id);
        host.detach_script(binding.node_id);
        if (node != nullptr) {
            to_rebind.push_back(Binding{binding.node_id, binding.behaviour, node});
        }
    }
    for (const std::string& behaviour : old_behaviours) {
        registry_.remove_script(behaviour);
    }
    it->second.image.unload();
    modules_.erase(it);
    for (const std::string& name : module.behaviours) {
        registry_.register_desc(*staged.find(name));
    }
    staged = ScriptRegistry{};
    module.reload_stamp = fs::last_write_time_ns(image_path);
    modules_.emplace(resolved_id, std::move(module));

    // Step 4: give every node that had a script from this module a fresh one,
    // built from the new code. The binding list is updated in place so a later
    // reload still finds these nodes.
    for (Binding& binding : bindings_) {
        for (const Binding& rebind : to_rebind) {
            if (binding.node_id == rebind.node_id) {
                binding.node = rebind.node;
            }
        }
    }
    rebind_after_reload(host, to_rebind);
    return Error::none();
}

bool ScriptLibrary::is_module_loaded(std::string_view module_id) const noexcept {
    return modules_.find(std::string(module_id)) != modules_.end();
}

std::vector<std::string> ScriptLibrary::module_ids() const {
    std::vector<std::string> ids;
    ids.reserve(modules_.size());
    for (const auto& entry : modules_) {
        ids.push_back(entry.first);
    }
    return ids;
}

std::vector<std::string> ScriptLibrary::poll_changed(u32 settle_polls) {
    const u32 required = settle_polls == 0 ? 1 : settle_polls;
    std::vector<std::string> changed;
    for (auto& [id, module] : modules_) {
        const u64 stamp = fs::last_write_time_ns(id);
        // Zero means the file could not be read; treat that as "leave it alone"
        // rather than "it was deleted", so a transient error does not tear down a
        // running module. A stamp that moved means the image was rebuilt.
        if (stamp == 0 || stamp == module.reload_stamp) {
            continue;
        }
        // The image differs from what is loaded. A build may still be writing it
        // (GNU ld writes the output in place), so wait for the write time to hold
        // across `required` consecutive polls before reporting it (ADR-0067). The
        // first poll to see a given stamp starts the count; each later poll with
        // the same stamp advances it, and a stamp that moves again restarts it.
        if (stamp != module.pending_stamp) {
            module.pending_stamp = stamp;
            module.settled_polls = 1;
        } else {
            ++module.settled_polls;
        }
        if (module.settled_polls < required) {
            continue;
        }
        // Settled: report the module once and record the new time as loaded, so a
        // further rebuild is what makes it report again.
        module.reload_stamp = stamp;
        module.pending_stamp = 0;
        module.settled_polls = 0;
        changed.push_back(id);
    }
    return changed;
}

void ScriptLibrary::track_binding(const Uuid& node_id, std::string_view behaviour) {
    if (behaviour.empty()) {
        return;
    }
    for (Binding& binding : bindings_) {
        if (binding.node_id == node_id) {
            binding.behaviour = std::string(behaviour);
            return;
        }
    }
    bindings_.push_back(Binding{node_id, std::string(behaviour), nullptr});
}

void ScriptLibrary::adopt_bindings(const ScriptHost& host) {
    bindings_.clear();
    for (const ScriptHost::BindingView& view : host.bindings()) {
        if (view.script == nullptr) {
            continue;
        }
        // The node pointer is resolved on the next reload through the host, so a
        // binding adopted from a load needs no node here.
        bindings_.push_back(Binding{view.node_id, std::string(view.script->name()), nullptr});
    }
}

Error ScriptLibrary::attach(ScriptHost& host, Node& node, std::string_view behaviour) {
    std::unique_ptr<Script> script = registry_.create(behaviour);
    if (!script) {
        return Error("ScriptLibrary::attach: behaviour '" + std::string(behaviour) + "' is not registered");
    }

    const Uuid node_id = node.id();
    Error error = host.attach_script(node, std::move(script));
    if (error) {
        return error;
    }

    // Record the binding, replacing any earlier one for this node so "one script
    // per node" holds for the reload list too.
    for (Binding& binding : bindings_) {
        if (binding.node_id == node_id) {
            binding.behaviour = std::string(behaviour);
            binding.node = &node;
            return Error::none();
        }
    }
    bindings_.push_back(Binding{node_id, std::string(behaviour), &node});
    return Error::none();
}

bool ScriptLibrary::detach(ScriptHost& host, const Uuid& node_id) {
    for (auto it = bindings_.begin(); it != bindings_.end(); ++it) {
        if (it->node_id == node_id) {
            bindings_.erase(it);
            break;
        }
    }
    return host.detach_script(node_id);
}

Error ScriptLibrary::open_module(std::string_view path, Module& out, ScriptRegistry& registry) {
    Result<DynamicLibrary> loaded = DynamicLibrary::load(path);
    if (!loaded) {
        return loaded.error();
    }
    out.image = std::move(loaded.value());

    // Check the ABI before calling anything: a mismatched module must be refused,
    // not entered.
    using AbiVersionFn = u32 (*)();
    auto abi_version = out.image.symbol_as<AbiVersionFn>("fe_script_module_abi_version");
    if (abi_version == nullptr) {
        out.image.unload();
        return Error("script module '" + std::string(path) + "' does not export fe_script_module_abi_version");
    }
    const u32 version = abi_version();
    if (version != kScriptModuleAbiVersion) {
        out.image.unload();
        return Error("script module '" + std::string(path) + "' has ABI version " + std::to_string(version) +
                     ", expected " + std::to_string(kScriptModuleAbiVersion));
    }

    auto entry = out.image.symbol_as<ScriptModuleEntry>("fe_script_module_register");
    if (entry == nullptr) {
        out.image.unload();
        return Error("script module '" + std::string(path) + "' does not export fe_script_module_register");
    }

    // The entry point registers directly into registry_. Diff the names around
    // the call so the module records exactly the behaviours it added.
    const std::vector<std::string> before = registry.names();
    const u32 registered = entry(registry);
    const std::vector<std::string> after = registry.names();
    for (const std::string& name : after) {
        if (std::find(before.begin(), before.end(), name) == before.end()) {
            out.behaviours.push_back(name);
        }
    }

    if (registered != out.behaviours.size()) {
        FE_LOG_WARN("script module '%s' reported %u behaviour(s) but registered %zu", std::string(path).c_str(),
                    registered, out.behaviours.size());
    }
    return Error::none();
}

void ScriptLibrary::rebind_after_reload(ScriptHost& host, const std::vector<Binding>& to_rebind) {
    for (const Binding& rebind : to_rebind) {
        if (rebind.node == nullptr || host.has_script(rebind.node_id)) {
            continue;
        }
        std::unique_ptr<Script> script = registry_.create(rebind.behaviour);
        if (!script) {
            FE_LOG_WARN("script module reload did not re-provide behaviour '%s'; node %s stays unscripted",
                        rebind.behaviour.c_str(), rebind.node_id.to_string().c_str());
            continue;
        }
        const Error error = host.attach_script(*rebind.node, std::move(script));
        if (error) {
            FE_LOG_ERROR("script module reload could not rebind node %s: %s", rebind.node_id.to_string().c_str(),
                         error.message().c_str());
        }
    }
}

} // namespace fe
