// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/AnimationPanel.h"

#include "fe/editor/EditorContext.h"
#include "fe/editor/OperationCommand.h"
#include "fe/editor/ScriptCatalog.h"
#include "fe/player/BuiltinBehaviours.h"
#include "fe/serialization/Operation.h"
#include "imgui.h"

#include <algorithm>
#include <memory>

namespace fe::editor {

void AnimationPanel::draw(EditorContext& context) {
    context.clear_animation_preview();
    if (!ImGui::Begin(name())) {
        ImGui::End();
        return;
    }
    Node* node = context.hierarchy().selected_node();
    auto* animation =
        node ? dynamic_cast<player::TransformAnimation*>(context.scripts().host().script(node->id())) : nullptr;
    if (!node || !animation || !context.is_editable()) {
        playing_ = false;
        ImGui::TextWrapped("Select a node with a TransformAnimation script to edit its local transform keys.");
        ImGui::End();
        return;
    }
    if (node_ != node->id() || loaded_ != animation->keys) {
        node_ = node->id();
        auto parsed = anim::TransformTimeline::parse(animation->keys);
        if (!parsed) {
            ImGui::TextWrapped("%s", parsed.error().message().c_str());
            ImGui::End();
            return;
        }
        loaded_ = animation->keys;
        timeline_ = std::move(parsed.value());
        time_ = 0;
        playing_ = false;
    }
    const auto save = [&] {
        context.edit_script_property(node->id(), "TransformAnimation", {"keys"}, timeline_.serialize());
    };
    if (ImGui::Button("Add current pose at time")) {
        timeline_.add({time_, node->transform()});
        save();
    }
    ImGui::SameLine();
    if (ImGui::Button(playing_ ? "Pause preview" : "Play preview")) {
        if (!playing_ && time_ >= timeline_.duration())
            time_ = 0;
        playing_ = !playing_;
        preview_ = true;
    }
    ImGui::Checkbox("Preview in viewport", &preview_);
    if (playing_) {
        time_ += ImGui::GetIO().DeltaTime;
        if (time_ >= timeline_.duration()) {
            time_ = timeline_.duration();
            playing_ = false;
        }
    }
    ImGui::SliderFloat("Time", &time_, 0.0f, std::max(timeline_.duration(), 0.01f), "%.3f s");
    ImGui::DragFloat("Key time", &time_, 0.01f, 0.0f, 3600.0f);
    time_ = std::max(0.0f, time_);
    const Transform sampled = timeline_.sample(time_);
    if (preview_ && !timeline_.keys().empty())
        context.set_animation_preview(node->id(), sampled);
    ImGui::Text("Sample position %.2f, %.2f, %.2f", static_cast<double>(sampled.position.x),
                static_cast<double>(sampled.position.y), static_cast<double>(sampled.position.z));
    if (!timeline_.keys().empty() && ImGui::Button("Apply sampled pose to scene")) {
        auto group = std::make_unique<CommandGroup>("Apply animation pose");
        const auto append = [&](const char* field, Vec3 value) {
            serialization::Operation op;
            op.kind = serialization::OperationKind::SetTransform;
            op.node_id = node->id();
            op.path = {field};
            op.transform_value = value;
            group->add(std::make_unique<OperationCommand>(std::move(op)));
        };
        append("position", sampled.position);
        append("rotation", sampled.rotation);
        append("scale", sampled.scale);
        context.execute(std::move(group));
    }
    ImGui::Separator();
    // Edits are committed together, keeping the script property undoable.
    for (usize i = 0; i < timeline_.keys().size(); ++i) {
        const auto key = timeline_.keys()[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("Key %zu at %.3f s", i + 1, static_cast<double>(key.time));
        ImGui::SameLine();
        if (ImGui::SmallButton("Seek"))
            time_ = key.time;
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove")) {
            timeline_.erase(i);
            save();
            ImGui::PopID();
            break;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Replace with scene pose")) {
            timeline_.add({key.time, node->transform()});
            save();
        }
        ImGui::PopID();
    }
    ImGui::End();
}

} // namespace fe::editor
