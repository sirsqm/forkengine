// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/audio/AudioClip.h"
#include "fe/audio/AudioSource.h"
#include "fe/audio/AudioSystem.h"
#include "fe/core/FileSystem.h"
#include "fe/editor/EditorContext.h"
#include "fe/pack/ExportManifest.h"
#include "fe/pack/PackSource.h"
#include "fe/pack/PackWriter.h"
#include "fe/physics2d/Collider2D.h"
#include "fe/physics2d/RigidBody2D.h"
#include "fe/player/BuiltinBehaviours.h"
#include "fe/reflect/PropertyBuilders.h"
#include "fe/runtime/ComponentRegistration.h"
#include "fe/scene/PrefabLink.h"
#include "fe/script/SceneLoader.h"
#include "fe/script/ScriptBinding.h"
#include "fe/serialization/SceneSerializer.h"
#include "fe/systems/SceneTransition.h"
#include "fe/ui/UiElement.h"
#include <doctest/doctest.h>
#include <filesystem>
#include <limits>
#include <memory>

using namespace fe;
using namespace fe::editor;

namespace {
class WorkflowScript final : public Script {
public:
    float speed = 2.0f;
    std::string_view name() const noexcept override { return "WorkflowScript"; }
    Error update(const FrameContext& frame) override {
        if (frame.actions && !frame.actions->is_down(frame.actions->find("Move")))
            return Error::none();
        node()->transform().position.x += speed * frame.delta_time;
        return Error::none();
    }
};

void register_workflow(ScriptRegistry& registry) {
    ScriptDesc desc;
    desc.name = "WorkflowScript";
    desc.factory = [] { return std::make_unique<WorkflowScript>(); };
    desc.properties.push_back(
        reflect::make_scalar<WorkflowScript, float>("speed", &WorkflowScript::speed, reflect::ValueKind::Float));
    registry.register_desc(std::move(desc));
}

class WorkflowDirectory {
public:
    WorkflowDirectory() {
        path = std::filesystem::temp_directory_path() / ("fork-workflow-" + Uuid::generate().to_string());
        std::filesystem::create_directories(path);
    }
    ~WorkflowDirectory() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::string file(const char* name) const { return (path / name).string(); }
    std::filesystem::path path;
};
} // namespace

TEST_CASE("editor workflow creates saves reopens plays and exports a scripted scene") {
    WorkflowDirectory dir;
    ResourceManager resources;
    resources.assets().set_root(dir.file("assets"));
    EditorContext context;
    context.set_resources(&resources);
    register_workflow(context.scripts().registry());
    REQUIRE_FALSE(context.new_scene());
    Node* actor = context.scene().create_node("Actor");
    REQUIRE_FALSE(context.scripts().attach(*actor, "WorkflowScript"));
    const Uuid id = actor->id();
    REQUIRE(context.edit_script_property(id, "WorkflowScript", {"speed"}, reflect::Value{4.0}));
    const auto scene_path = dir.file("game.fescene");
    REQUIRE_FALSE(context.save_scene(scene_path));
    REQUIRE_FALSE(context.load_scene(scene_path, &resources));
    REQUIRE(context.scripts().has_script(id));
    REQUIRE_FALSE(context.play().start(context.scene(), &context.scripts(), &resources));
    FrameContext frame;
    frame.delta_time = 0.5f;
    REQUIRE_FALSE(context.play().advance(frame));
    const Node* played = context.play().play_scene().find_node_by_name("Actor");
    REQUIRE(played);
    CHECK(played->transform().position.x == doctest::Approx(2.0f));
    CHECK(context.scene().find_node(id)->transform().position.x == doctest::Approx(0.0f));
    context.play().stop();

    const auto pack_path = dir.file("game.fepack");
    REQUIRE_FALSE(pack::PackWriter::write(pack_path, resources.assets(), scene_path, "game.fescene"));
    pack::ExportManifest manifest;
    manifest.name = "Workflow";
    manifest.pack = "game.fepack";
    manifest.scene = "game.fescene";
    const auto manifest_path = dir.file(pack::ExportManifest::kDefaultFileName);
    REQUIRE_FALSE(manifest.save(manifest_path));
    auto exported_manifest = pack::ExportManifest::load(manifest_path);
    REQUIRE(exported_manifest);
    auto pack = pack::PackSource::open(dir.file(exported_manifest.value().pack.c_str()));
    REQUIRE(pack);
    ResourceManager shipped;
    shipped.mount(pack.value());
    Scene exported;
    ScriptRegistry registry;
    register_workflow(registry);
    ScriptHost host;
    script::ScriptBinding binding(host, registry);
    REQUIRE_FALSE(serialization::scene::load(exported_manifest.value().scene, exported, &shipped, &binding));
    host.update(frame);
    REQUIRE(exported.find_node(id));
    CHECK(exported.find_node(id)->transform().position.x == doctest::Approx(2.0f));
    host.clear();
}

TEST_CASE("selection duplication deletion and recovery preserve scripts and undo") {
    WorkflowDirectory dir;
    EditorContext context;
    context.set_project_root(dir.file("project"));
    register_workflow(context.scripts().registry());
    REQUIRE_FALSE(context.new_scene());
    Node* root = context.scene().create_node("Root");
    Node* child = root->create_child<Node>("Child");
    const Uuid child_id = child->id();
    REQUIRE_FALSE(context.scripts().attach(*child, "WorkflowScript"));
    context.hierarchy().select(root);
    context.hierarchy().toggle_selection(child);
    REQUIRE(context.duplicate_selection());
    REQUIRE(context.hierarchy().selected_node());
    Node* copy = context.hierarchy().selected_node();
    REQUIRE(copy->child_count() == 1);
    CHECK(context.scripts().has_script(copy->children()[0]->id()));
    REQUIRE(context.undo());
    REQUIRE(context.redo());
    context.hierarchy().select(context.scene().find_node(root->id()));
    REQUIRE(context.delete_selection());
    REQUIRE(context.undo());
    CHECK(context.scripts().has_script(child_id));
    context.mark_dirty();
    REQUIRE_FALSE(context.autosave());
    CHECK(context.is_dirty());
    REQUIRE_FALSE(context.recover_scene());
    CHECK(context.is_dirty());
    CHECK(context.scripts().has_script(child_id));
}

TEST_CASE("asset import rejects escaping paths and recovers missing identities") {
    WorkflowDirectory dir;
    ResourceManager resources;
    resources.assets().set_root(dir.file("assets"));
    EditorContext context;
    context.set_resources(&resources);
    REQUIRE_FALSE(fs::write_text_file(dir.file("source.png"), "image"));
    CHECK(context.import_asset(dir.file("source.png"), "../escape"));
    REQUIRE_FALSE(context.create_asset_folder("textures"));
    REQUIRE_FALSE(context.import_asset(dir.file("source.png"), "textures"));
    const auto* asset = resources.assets().find_by_path("textures/source.png");
    REQUIRE(asset);
    CHECK(asset->scheme == "tex");
    CHECK(context.import_asset(dir.file("source.png"), "textures"));
    const Uuid missing = Uuid::generate();
    REQUIRE_FALSE(fs::write_text_file(dir.file("assets/other.png"), "image"));
    REQUIRE_FALSE(context.relink_asset(missing.to_string(), "other.png"));
    CHECK(resources.assets().find(missing) != nullptr);
}

TEST_CASE("play shares input physics and audio within the same frame") {
    audio::NullAudioDevice device;
    REQUIRE(device.open(44100, 2));
    REQUIRE_FALSE(device.start());
    EditorContext context;
    context.register_default_component_factories();
    register_workflow(context.scripts().registry());
    Node* actor = context.scene().create_node("Actor");
    actor->transform().position.y = 5.0f;
    actor->add_component<physics2d::Collider2D>();
    actor->add_component<physics2d::RigidBody2D>();
    auto* audio = actor->add_component<audio::AudioSource>();
    audio->clip =
        std::make_shared<audio::AudioClip>("tone.wav", audio::AudioFormat{44100, 2}, std::vector<float>(44100, 0.25f));
    REQUIRE_FALSE(context.scripts().attach(*actor, "WorkflowScript"));
    context.play().schedule().add_system<audio::AudioSystem>(&device);
    REQUIRE_FALSE(context.play().start(context.scene(), &context.scripts()));
    InputState input;
    input.on_key(Key::Space, true);
    ActionMap actions;
    const auto move = actions.add("Move");
    actions.bind_key(move, Key::Space);
    actions.update(input, Vec2{800, 600});
    FrameContext frame;
    frame.delta_time = 1.0f / 60.0f;
    frame.input = &input;
    frame.actions = &actions;
    REQUIRE_FALSE(context.play().advance(frame));
    const Node* played = context.play().play_scene().find_node_by_name("Actor");
    REQUIRE(played);
    CHECK(played->transform().position.x > 0.0f);
    CHECK(played->transform().position.y < 5.0f);
    CHECK(device.frames_submitted() > 0);
    CHECK(device.peak_sample() > 0.0f);
    CHECK(actor->transform().position.y == doctest::Approx(5.0f));
    context.play().stop();
}

TEST_CASE("failed scene loads preserve authored scripts and invalid values are rejected") {
    WorkflowDirectory dir;
    EditorContext context;
    register_workflow(context.scripts().registry());
    REQUIRE_FALSE(context.new_scene());
    Node* node = context.scene().create_node("Actor");
    const Uuid id = node->id();
    REQUIRE_FALSE(context.scripts().attach(*node, "WorkflowScript"));
    CHECK(context.load_scene(dir.file("absent.fescene")));
    REQUIRE(context.scene().find_node(id));
    CHECK(context.scripts().has_script(id));
    const auto* desc = context.scripts().desc_of(id);
    REQUIRE(desc);
    const auto* speed = reflect::resolve_property(desc->properties, {"speed"});
    REQUIRE(speed);
    CHECK_FALSE(reflect::write_property(*speed, context.scripts().script(id),
                                        reflect::Value{std::numeric_limits<double>::infinity()}));
    CHECK_FALSE(reflect::write_property(*speed, context.scripts().script(id),
                                        reflect::Value{std::numeric_limits<double>::max()}));
    CHECK(static_cast<WorkflowScript*>(context.scripts().script(id))->speed == doctest::Approx(2.0f));
}

TEST_CASE("prefab instances preserve scripts and unrelated bindings through undo") {
    WorkflowDirectory dir;
    EditorContext context;
    register_workflow(context.scripts().registry());
    REQUIRE_FALSE(context.new_scene());
    Node* source = context.scene().create_node("Prefab source");
    Node* child = source->create_child<Node>("Script child");
    REQUIRE_FALSE(context.scripts().attach(*child, "WorkflowScript"));
    Node* other = context.scene().create_node("Unrelated");
    REQUIRE_FALSE(context.scripts().attach(*other, "WorkflowScript"));
    const Uuid other_id = other->id();
    context.hierarchy().select(source);
    REQUIRE_FALSE(context.save_selected_prefab(dir.file("test.feprefab")));
    REQUIRE_FALSE(context.instantiate_prefab(dir.file("test.feprefab")));
    REQUIRE(context.scripts().has_script(other_id));
    Node* instance = context.scene().roots().back().get();
    REQUIRE(instance != source);
    REQUIRE(instance->child_count() == 1);
    const Uuid child_id = instance->children()[0]->id();
    CHECK(context.scripts().has_script(child_id));
    REQUIRE(context.undo());
    CHECK_FALSE(context.scripts().has_script(child_id));
    REQUIRE(context.redo());
    CHECK(context.scripts().has_script(child_id));
    CHECK(context.scripts().has_script(other_id));
}

TEST_CASE("scene replacement preserves the running world on failure") {
    WorkflowDirectory dir;
    EditorContext context;
    register_workflow(context.scripts().registry());
    REQUIRE_FALSE(context.new_scene());
    Node* original = context.scene().create_node("Original");
    REQUIRE_FALSE(context.scripts().attach(*original, "WorkflowScript"));
    const Uuid original_id = original->id();
    CHECK(static_cast<bool>(script::replace_scene(dir.file("missing.fescene"), context.scene(),
                                                  context.scripts().host(), context.scripts().registry(), nullptr)));
    CHECK(context.scene().find_node(original_id) == original);
    CHECK(context.scripts().has_script(original_id));
    const auto path = dir.file("next.fescene");
    REQUIRE_FALSE(context.save_scene(path));
    REQUIRE_FALSE(
        script::replace_scene(path, context.scene(), context.scripts().host(), context.scripts().registry(), nullptr));
    CHECK(context.scripts().has_script(original_id));
}

TEST_CASE("multi-scene project settings retain input bindings and scene list") {
    ProjectSettings settings;
    settings.set_startup_scene("scenes/one.fescene");
    settings.set_bindings("input/keys.json");
    settings.add_scene("scenes/one.fescene");
    settings.add_scene("scenes/two.fescene");
    settings.add_scene("scenes/one.fescene");
    auto text = settings.to_json();
    REQUIRE(text);
    ProjectSettings loaded;
    REQUIRE_FALSE(ProjectSettings::from_json(text.value(), "", loaded));
    CHECK(loaded.bindings() == "input/keys.json");
    CHECK(loaded.scenes().size() == 2);
}

TEST_CASE("pack includes additional scenes and rejects conflicting keys") {
    WorkflowDirectory dir;
    ResourceManager resources;
    resources.assets().set_root(dir.path.string());
    REQUIRE_FALSE(fs::write_text_file(dir.file("one.fescene"), "one"));
    REQUIRE_FALSE(fs::write_text_file(dir.file("two.fescene"), "two"));
    pack::PackOptions options;
    options.prune = true;
    options.scenes.emplace_back("two.fescene", dir.file("two.fescene"));
    auto packed = pack::PackWriter::build(resources.assets(), dir.file("one.fescene"), "one.fescene", options);
    REQUIRE(packed);
    CHECK(packed.value().find_path("two.fescene") != nullptr);
    options.scenes.emplace_back("one.fescene", dir.file("two.fescene"));
    CHECK_FALSE(pack::PackWriter::build(resources.assets(), dir.file("one.fescene"), "one.fescene", options));
}

TEST_CASE("play transitions to a registered scene without modifying the authored scene") {
    WorkflowDirectory dir;
    EditorContext context;
    player::register_builtin_behaviours(context.scripts().registry());
    REQUIRE_FALSE(context.new_scene());
    Node* player_node = context.scene().create_node("Player");
    Node* portal = context.scene().create_node("Portal");
    REQUIRE_FALSE(context.scripts().attach(*portal, "ScenePortal"));
    auto* behaviour = dynamic_cast<player::ScenePortal*>(context.scripts().script(portal->id()));
    REQUIRE(behaviour);
    behaviour->target_scene = "next.fescene";
    CHECK(player_node->transform().position.length() == 0.0f);
    Scene next;
    next.set_name("Next level");
    static_cast<void>(next.create_node("Next player"));
    REQUIRE_FALSE(serialization::scene::save(next, dir.file("next.fescene")));
    REQUIRE_FALSE(context.play().start(context.scene(), &context.scripts(), nullptr, dir.path.string()));
    FrameContext frame;
    frame.delta_time = 0.016f;
    REQUIRE_FALSE(context.play().advance(frame));
    CHECK(context.play().play_scene().name() == "Next level");
    CHECK(context.play().play_scene().find_node_by_name("Next player") != nullptr);
    CHECK(context.scene().find_node_by_name("Portal") == portal);
    context.play().stop();
}

TEST_CASE("UI presets create editable canvas trees and undo as one step") {
    runtime::register_all_component_types();
    EditorContext context;
    REQUIRE_FALSE(context.new_scene());
    REQUIRE(context.create_ui_preset(EditorContext::UiPreset::Menu));
    Node* menu = context.hierarchy().selected_node();
    REQUIRE(menu != nullptr);
    CHECK((menu->get_component<ui::UiCanvas>() != nullptr));
    REQUIRE(menu->child_count() == 2);
    const auto* button = menu->children()[0]->get_component<ui::UiElement>();
    REQUIRE((button != nullptr));
    CHECK(button->focusable);
    CHECK(context.undo());
    CHECK(context.scene().find_node_by_name("Menu") == nullptr);
    CHECK(context.redo());
    CHECK(context.scene().find_node_by_name("Menu") != nullptr);
}

TEST_CASE("Linked prefab refresh preserves local overrides and can be undone") {
    runtime::register_all_component_types();
    WorkflowDirectory dir;
    EditorContext context;
    REQUIRE_FALSE(context.new_scene());
    Node* source = context.scene().create_node("Source");
    source->transform().position.x = 1.0f;
    context.hierarchy().select(source);
    const auto path = dir.file("linked.feprefab");
    REQUIRE_FALSE(context.save_selected_prefab(path));
    REQUIRE_FALSE(context.instantiate_prefab(path));
    Node* instance = context.scene().roots().back().get();
    REQUIRE((instance->get_component<PrefabLink>() != nullptr));
    instance->transform().scale.x = 3.0f;
    source->transform().position.x = 9.0f;
    source->transform().scale.x = 2.0f;
    context.hierarchy().select(source);
    REQUIRE_FALSE(context.save_selected_prefab(path));
    context.hierarchy().select(instance);
    REQUIRE_FALSE(context.refresh_linked_prefab());
    CHECK(instance->transform().position.x == doctest::Approx(9.0f));
    CHECK(instance->transform().scale.x == doctest::Approx(3.0f));
    REQUIRE(context.undo());
    CHECK(instance->transform().position.x == doctest::Approx(1.0f));
    CHECK(instance->transform().scale.x == doctest::Approx(3.0f));
}
