// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once
#include "fe/core/Uuid.h"
#include "fe/editor/Command.h"
#include <memory>
#include <vector>

namespace fe {
class Node;
class Script;
class ResourceManager;
namespace editor {
class ScriptCatalog;
class OperationCommand;
class DeleteScriptedNodeCommand final : public Command {
public:
    DeleteScriptedNodeCommand(Uuid node, ScriptCatalog& scripts, ResourceManager* resources);
    ~DeleteScriptedNodeCommand() override;
    void execute(Scene& scene) override;
    void undo(Scene& scene) override;
    [[nodiscard]] std::string_view label() const noexcept override { return "Delete node"; }

private:
    Uuid node_;
    ScriptCatalog* scripts_;
    ResourceManager* resources_;
    std::unique_ptr<OperationCommand> operation_;
    std::vector<std::pair<Uuid, std::unique_ptr<Script>>> bindings_;
};
class DuplicateCommand final : public Command {
public:
    DuplicateCommand(Uuid source, ScriptCatalog& scripts, ResourceManager* resources);
    ~DuplicateCommand() override;
    void execute(Scene& scene) override;
    void undo(Scene& scene) override;
    [[nodiscard]] std::string_view label() const noexcept override { return "Duplicate node"; }
    [[nodiscard]] Uuid result_id() const noexcept { return result_; }

private:
    Uuid source_;
    Uuid result_;
    Uuid parent_;
    ScriptCatalog* scripts_;
    ResourceManager* resources_;
    std::unique_ptr<Node> detached_;
    std::vector<Uuid> bindings_;
};
} // namespace editor
} // namespace fe
