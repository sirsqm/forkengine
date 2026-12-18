// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/DuplicateCommand.h"
#include "fe/core/Log.h"
#include "fe/editor/OperationCommand.h"
#include "fe/editor/ScriptCatalog.h"
#include "fe/editor/ScriptCopy.h"
#include "fe/scene/Scene.h"
#include "fe/serialization/Prefab.h"

namespace fe::editor {
DeleteScriptedNodeCommand::DeleteScriptedNodeCommand(Uuid node, ScriptCatalog& scripts, ResourceManager* resources)
    : node_(node), scripts_(&scripts), resources_(resources) {
    serialization::Operation op;
    op.kind = serialization::OperationKind::DeleteNode;
    op.node_id = node;
    operation_ = std::make_unique<OperationCommand>(std::move(op));
}
DeleteScriptedNodeCommand::~DeleteScriptedNodeCommand() = default;

void DeleteScriptedNodeCommand::execute(Scene& scene) {
    bindings_.clear();
    Node* root = scene.find_node(node_);
    if (!root)
        return;
    std::vector<Node*> nodes{root};
    const std::unordered_map<Uuid, Uuid> identities;
    for (usize i = 0; i < nodes.size(); ++i) {
        Node* node = nodes[i];
        if (const Script* script = scripts_->script(node->id()); script) {
            auto copy = copy_script(*script, scripts_->registry(), identities, resources_);
            if (!copy) {
                FE_LOG_ERROR("Cannot delete node: script cannot be copied");
                bindings_.clear();
                return;
            }
            bindings_.emplace_back(node->id(), std::move(copy));
        }
        for (const auto& child : node->children())
            nodes.push_back(child.get());
    }
    for (const auto& binding : bindings_)
        scripts_->detach(binding.first);
    operation_->execute(scene);
}

void DeleteScriptedNodeCommand::undo(Scene& scene) {
    operation_->undo(scene);
    for (auto& [id, script] : bindings_) {
        if (Node* node = scene.find_node(id); node && script) {
            if (Error error = scripts_->host().attach_script(*node, std::move(script)); error)
                FE_LOG_ERROR("Restore script: %s", error.message().c_str());
        }
    }
    scripts_->adopt_bindings();
}

DuplicateCommand::DuplicateCommand(Uuid source, ScriptCatalog& scripts, ResourceManager* resources)
    : source_(source), scripts_(&scripts), resources_(resources) {}
DuplicateCommand::~DuplicateCommand() = default;

void DuplicateCommand::execute(Scene& scene) {
    Node* source = scene.find_node(source_);
    if (!source)
        return;
    Node* parent = parent_.is_nil() ? nullptr : scene.find_node(parent_);
    Node* duplicate = nullptr;
    if (detached_) {
        duplicate = detached_.get();
        if (parent)
            parent->add_child(std::move(detached_));
        else
            scene.add_root(std::move(detached_));
    } else {
        parent_ = source->parent() ? source->parent()->id() : Uuid{};
        parent = source->parent();
        auto prefab = serialization::Prefab::capture(source->name(), *source, resources_);
        if (!prefab) {
            FE_LOG_ERROR("Duplicate: %s", prefab.error().message().c_str());
            return;
        }
        auto instance = prefab.value().instantiate(scene, resources_);
        if (!instance) {
            FE_LOG_ERROR("Duplicate: %s", instance.error().message().c_str());
            return;
        }
        duplicate = instance.value();
        if (parent)
            duplicate->reparent(parent, false);
        result_ = duplicate->id();
    }
    if (!duplicate)
        return;
    std::unordered_map<Uuid, Uuid> ids;
    std::vector<std::pair<Node*, Node*>> pairs{{source, duplicate}};
    for (usize i = 0; i < pairs.size(); ++i) {
        auto [from, to] = pairs[i];
        ids.emplace(from->id(), to->id());
        for (usize j = 0; j < from->child_count() && j < to->child_count(); ++j)
            pairs.emplace_back(from->children()[j].get(), to->children()[j].get());
    }
    bindings_.clear();
    for (const auto& [from, to] : pairs) {
        if (const Script* original = scripts_->script(from->id()); original) {
            auto copy = copy_script(*original, scripts_->registry(), ids, resources_);
            if (copy) {
                if (Error error = scripts_->host().attach_script(*to, std::move(copy)); error)
                    FE_LOG_ERROR("Duplicate script: %s", error.message().c_str());
                else
                    bindings_.push_back(to->id());
            }
        }
    }
    scripts_->adopt_bindings();
}

void DuplicateCommand::undo(Scene& scene) {
    Node* node = scene.find_node(result_);
    if (!node)
        return;
    for (const Uuid& id : bindings_)
        scripts_->detach(id);
    bindings_.clear();
    detached_ = node->parent() ? node->parent()->remove_child(node) : scene.remove_root(node);
}
} // namespace fe::editor
