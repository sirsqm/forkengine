// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/AssetBrowserPanel.h"

#include "fe/core/FileSystem.h"
#include "fe/core/Log.h"
#include "fe/editor/EditorContext.h"
#include "fe/editor/EditorWidgets.h"
#include "fe/resources/Texture2D.h"
#include <filesystem>

#include "imgui.h"

#include <string>

namespace fe::editor {
namespace {

// The payload type for dragging an asset out of the browser: the asset's stable
// reference ("guid:<uuid>"), which is what a drop target (a sprite's texture
// field, say) stores. A reference, not a pointer, so it stays valid across the
// frames between drag start and drop and across a scene reload.
constexpr const char* kAssetDragPayload = "FE_ASSET_REF";

} // namespace

void AssetBrowserPanel::draw(EditorContext& context) {
    if (ImGui::Begin(name())) {
        model_.rebuild(context.resources());
        ResourceManager* resources = context.resources();
        const std::string root = resources ? resources->assets().root() : std::string{};
        if (root != root_) {
            root_ = root;
            previews_.clear();
            context.set_asset_folder({});
        }
        const std::string folder = context.asset_folder();
        ImGui::TextDisabled("/%s", folder.c_str());
        if (!folder.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Up")) {
                context.set_asset_folder(std::filesystem::path(folder).parent_path().generic_string());
            }
        }
        if (resources && !root.empty()) {
            const std::string directory = fs::join(root, folder);
            for (const auto& entry : fs::list_directory(directory)) {
                if (!entry.is_directory)
                    continue;
                if (ImGui::SmallButton(("[Folder] " + entry.name).c_str())) {
                    context.set_asset_folder((std::filesystem::path(folder) / entry.name).generic_string());
                }
            }
            if (ImGui::Button("New folder"))
                ImGui::OpenPopup("Create asset folder");
            if (ImGui::BeginPopup("Create asset folder")) {
                ImGui::InputText("Name", folder_buffer_.data(), folder_buffer_.size());
                if (ImGui::Button("Create")) {
                    const std::filesystem::path name(folder_buffer_.data());
                    if (name.empty() || name.has_parent_path() || name == "." || name == "..") {
                        FE_LOG_ERROR("Invalid folder name");
                    } else if (Error error =
                                   context.create_asset_folder((std::filesystem::path(folder) / name).generic_string());
                               error) {
                        FE_LOG_ERROR("Create folder: %s", error.message().c_str());
                    } else {
                        folder_buffer_.fill(0);
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Rescan")) {
                resources->assets().rescan();
                previews_.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Recover link"))
                ImGui::OpenPopup("Recover asset link");
            if (ImGui::BeginPopup("Recover asset link")) {
                ImGui::InputText("Missing GUID", missing_id_.data(), missing_id_.size());
                ImGui::InputText("Asset path from root", missing_path_.data(), missing_path_.size());
                if (ImGui::Button("Relink")) {
                    if (Error error = context.relink_asset(missing_id_.data(), missing_path_.data()); error) {
                        FE_LOG_ERROR("Relink asset: %s", error.message().c_str());
                    } else {
                        missing_id_.fill(0);
                        missing_path_.fill(0);
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::TextDisabled("Drop files into the editor window to import here");
        }

        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##asset_filter", "Search assets", filter_buffer_.data(), filter_buffer_.size())) {
            model_.set_filter(std::string(filter_buffer_.data()));
        }

        // The count is the panel's header: how many assets, and how many of them
        // are shown once a filter is on.
        ImGui::TextDisabled("%zu asset%s", model_.visible_entries().size(),
                            model_.visible_entries().size() == 1 ? "" : "s");
        if (!model_.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("of %zu", model_.entry_count());
        }
        ImGui::Separator();

        // Clip the list before loading GPU thumbnails.
        if (previews_.size() > 256)
            previews_.clear();
        std::vector<const AssetBrowserViewModel::Entry*> entries;
        for (const auto& entry : model_.visible_entries())
            if (!model_.filter().empty() || entry.directory == folder)
                entries.push_back(&entry);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(entries.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const AssetBrowserViewModel::Entry& entry = *entries[static_cast<usize>(index)];
                ImGui::PushID(entry.id.to_string().c_str());
                if (resources && entry.scheme == "tex") {
                    const std::string ref = to_reference(entry.id);
                    auto found = previews_.find(ref);
                    if (found == previews_.end()) {
                        auto loaded = resources->load(ref);
                        found = previews_.emplace(ref, loaded ? loaded.value() : nullptr).first;
                    }
                    if (auto texture = std::dynamic_pointer_cast<Texture2D>(found->second); texture) {
                        ImGui::Image(ImTextureRef{static_cast<ImTextureID>(texture->texture().native_handle())},
                                     ImVec2(32, 32));
                        ImGui::SameLine();
                    }
                }

                const bool selected = model_.has_selection() && model_.selected_id() == entry.id;
                // The name and its extension are drawn as two colours, so the type
                // reads at a glance without a second column.
                if (ImGui::Selectable(("  " + entry.name).c_str(), selected, ImGuiSelectableFlags_None,
                                      ImVec2(0, 32))) {
                    model_.select(entry.id);
                }

                // The directory is the disambiguator between two assets with the
                // same file name, so it is the tooltip rather than a second column.
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::TextUnformatted(entry.name.c_str());
                    ImGui::Separator();
                    ImGui::TextDisabled("%s", entry.path.c_str());
                    if (!entry.scheme.empty()) {
                        ImGui::TextDisabled("scheme: %s", entry.scheme.c_str());
                    }
                    if (!entry.settings_kind.empty()) {
                        ImGui::TextDisabled("import: %s", entry.settings_kind.c_str());
                    }
                    ImGui::TextDisabled("drag onto a field to assign");
                    ImGui::EndTooltip();
                }

                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
                    const std::string reference = to_reference(entry.id);
                    ImGui::SetDragDropPayload(kAssetDragPayload, reference.data(), reference.size());
                    ImGui::TextUnformatted(entry.name.c_str());
                    ImGui::EndDragDropSource();
                }

                ImGui::PopID();
            }
        }
        if (entries.empty()) {
            ui::empty_hint(model_.empty() ? "No assets in this project" : "No matching assets");
        }

        // The selected asset's stable reference, shown so it can be copied into
        // a scene file or a script. This is the browser's one piece of output
        // that outlives the session.
        if (const AssetBrowserViewModel::Entry* selected = model_.selected_entry(); selected != nullptr) {
            ui::section_heading("Selected");
            ui::labelled("Name", selected->name);
            ui::labelled("Path", selected->path);
            ui::labelled("Ref", model_.selected_reference());
        }
    }
    ImGui::End();
}

} // namespace fe::editor
