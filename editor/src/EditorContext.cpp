// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/editor/EditorContext.h"
#include "fe/core/FileSystem.h"
#include "fe/editor/DuplicateCommand.h"
#include "fe/editor/ScriptCopy.h"
#include "fe/player/ActionBindings.h"
#include "fe/script/ScriptBinding.h"
#include "fe/serialization/Prefab.h"
#include <algorithm>
#include <cctype>
#include <filesystem>

#include "fe/audio/AudioSource.h"
#include "fe/core/Log.h"
#include "fe/editor/OperationCommand.h"
#include "fe/physics2d/Collider2D.h"
#include "fe/physics2d/RigidBody2D.h"
#include "fe/physics3d/Collider3D.h"
#include "fe/physics3d/RigidBody3D.h"
#include "fe/reflect/Registry.h"
#include "fe/resources/ResourceManager.h"
#include "fe/scene/Camera2D.h"
#include "fe/scene/Node.h"
#include "fe/scene/PrefabLink.h"
#include "fe/scene/Sprite2D.h"
#include "fe/scene/SpriteAnimator.h"
#include "fe/scene/Tilemap.h"
#include "fe/script/ScriptBinding.h"
#include "fe/serialization/SceneSerializer.h"
#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <utility>

namespace fe::editor {
namespace {

// Forwards log records into an existing `LogBuffer`.
//
// The buffer is owned by `EditorContext` as a plain member (it holds a mutex and
// is neither copyable nor movable), while the logger takes sinks as
// `shared_ptr<LogSink>`. This adapter is the shared_ptr the logger holds; it
// keeps only a reference to the buffer, so the context must outlive the sink,
// which the destructor guarantees by removing the sink first.
class LogBufferSink final : public LogSink {
public:
    explicit LogBufferSink(LogBuffer& buffer) : buffer_(&buffer) {}

    void write(LogLevel level, std::string_view message) override { buffer_->write(level, message); }

private:
    LogBuffer* buffer_;
};

// Component copy factories for the built-in types. These are the scene-specific
// knowledge that lets play-in-editor clone a scene without the editor depending
// on reflection: the serializer's per-type switch (ADR-0005) has the same shape
// and is deliberately not shared, because serialization and cloning have
// different targets and will diverge.
void copy_camera(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<Camera2D>();
    if (source == nullptr) {
        return;
    }
    // Components are move-only (ADR-0002), so the fields are copied explicitly.
    auto* destination = destination_node.add_component<Camera2D>();
    destination->zoom = source->zoom;
    destination->clear_r = source->clear_r;
    destination->clear_g = source->clear_g;
    destination->clear_b = source->clear_b;
    destination->clear_a = source->clear_a;
    destination->primary = source->primary;
}

void copy_sprite(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<Sprite2D>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<Sprite2D>();
    destination->size = source->size;
    destination->color = source->color;
    destination->uv = source->uv;
    destination->layer = source->layer;
    // The texture is a shared_ptr<Resource>; copying it shares the resource,
    // which is correct under ADR-0004. Reloading per-session is deferred until
    // the asset pipeline lands.
    destination->texture = source->texture;
}

void copy_animator(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<SpriteAnimator>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<SpriteAnimator>();
    destination->frames_x = source->frames_x;
    destination->frames_y = source->frames_y;
    destination->fps = source->fps;
    destination->playing = source->playing;
    destination->loop = source->loop;
    destination->ping_pong = source->ping_pong;
    destination->reverse = source->reverse;
    destination->current_frame = source->current_frame;
}

void copy_tilemap(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<Tilemap>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<Tilemap>();
    destination->texture = source->texture;
    destination->columns = source->columns;
    destination->rows = source->rows;
    destination->tile_size = source->tile_size;
    destination->color = source->color;
    destination->layer = source->layer;
    destination->width = source->width;
    destination->height = source->height;
    // The grid is a variable-length list, so it is copied rather than assigned
    // field by field. Nothing in the play session mutates the authored map, so a
    // copy is correct and keeps the two independent.
    destination->cells = source->cells;
    destination->solid_tiles = source->solid_tiles;
}

void copy_collider(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<physics2d::Collider2D>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<physics2d::Collider2D>();
    destination->shape = source->shape;
    destination->half_extent = source->half_extent;
    destination->radius = source->radius;
    destination->offset = source->offset;
    destination->restitution = source->restitution;
    destination->friction = source->friction;
}

void copy_rigid_body(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<physics2d::RigidBody2D>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<physics2d::RigidBody2D>();
    destination->velocity = source->velocity;
    destination->mass = source->mass;
    destination->linear_damping = source->linear_damping;
    destination->kinematic = source->kinematic;
    destination->affected_by_gravity = source->affected_by_gravity;
}

void copy_collider3d(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<physics3d::Collider3D>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<physics3d::Collider3D>();
    destination->shape = source->shape;
    destination->half_extent = source->half_extent;
    destination->radius = source->radius;
    destination->restitution = source->restitution;
    destination->friction = source->friction;
}

void copy_rigid_body3d(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<physics3d::RigidBody3D>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<physics3d::RigidBody3D>();
    destination->velocity = source->velocity;
    destination->angular_velocity = source->angular_velocity;
    destination->torque = source->torque;
    destination->mass = source->mass;
    destination->inertia = source->inertia;
    destination->linear_damping = source->linear_damping;
    destination->angular_damping = source->angular_damping;
    destination->kinematic = source->kinematic;
    destination->affected_by_gravity = source->affected_by_gravity;
    destination->fixed_rotation = source->fixed_rotation;
}

// Copies an audio source. The clip is a shared resource, shared by pointer
// exactly as a Sprite2D's texture is (see the class comment on PlaySession): the
// play scene must not own a second decode of the same clip, and the authored
// scene keeps its own reference alive. Every field that controls *how* the clip
// plays is copied, because those are authored data, not resources.
void copy_audio_source(const Node& source_node, Node& destination_node) {
    const auto* source = source_node.get_component<audio::AudioSource>();
    if (source == nullptr) {
        return;
    }
    auto* destination = destination_node.add_component<audio::AudioSource>();
    destination->clip = source->clip;
    destination->stream = source->stream;
    destination->gain = source->gain;
    destination->pitch = source->pitch;
    destination->loop = source->loop;
    destination->play_on_start = source->play_on_start;
    destination->spatial = source->spatial;
    destination->min_distance = source->min_distance;
    destination->max_distance = source->max_distance;
    destination->bus_name = source->bus_name;
}

} // namespace

EditorContext::EditorContext() {
    // Install the in-memory log sink so the console panel can show the engine's
    // own log. Done here rather than by the panel so a panel that is never
    // opened still leaves the log available to a test, and so exactly one sink
    // is installed per document rather than one per panel draw.
    //
    // The buffer is a member held by value (it carries a mutex and is neither
    // copyable nor movable), so the sink is a thin forwarder that references it;
    // the destructor removes the sink before the member is destroyed.
    log_sink_ = std::make_shared<LogBufferSink>(log_buffer_);
    log::add_sink(log_sink_);
}

EditorContext::~EditorContext() {
    play_.stop();
    scripts_.clear();
    // Remove exactly the sink this context installed, so a test that installs
    // its own capture sink and then destroys a context does not lose it.
    if (log_sink_ != nullptr) {
        log::remove_sink(log_sink_);
        log_sink_.reset();
    }
}

void EditorContext::register_default_component_factories() {
    play_.register_component_factory(Camera2D::kTypeName, copy_camera);
    play_.register_component_factory(Sprite2D::kTypeName, copy_sprite);
    play_.register_component_factory(SpriteAnimator::kTypeName, copy_animator);
    // A tilemap copies too, so a level authored in the editor is present when
    // the play session runs rather than silently vanishing.
    play_.register_component_factory(Tilemap::kTypeName, copy_tilemap);
    // Physics components copy too, so a play session simulates the authored
    // colliders and bodies (Physics2DSystem runs in the play schedule).
    play_.register_component_factory(physics2d::Collider2D::kTypeName, copy_collider);
    play_.register_component_factory(physics2d::RigidBody2D::kTypeName, copy_rigid_body);
    // The 3D counterparts, so a 3D scene plays too (Physics3DSystem runs in the
    // play schedule alongside the 2D one).
    play_.register_component_factory(physics3d::Collider3D::kTypeName, copy_collider3d);
    play_.register_component_factory(physics3d::RigidBody3D::kTypeName, copy_rigid_body3d);
    // Audio sources copy too, so a play session plays the sounds the scene
    // authored. Without this an audio node was silently dropped from the play
    // scene by the unregistered-type path, so play mode had no sound at all even
    // though the engine had a mixer.
    play_.register_component_factory(audio::AudioSource::kTypeName, copy_audio_source);
}

Error EditorContext::new_scene(ResourceManager* resources) {
    play_.stop();
    ++document_revision_;
    scripts_.clear();
    scene_.clear();
    scene_.set_name("Untitled");
    scene_path_.clear();
    // A new document has no history: undo must not reach back across documents.
    commands_.clear();
    // A freshly created document matches nothing on disk yet, so it is clean.
    dirty_ = false;

    // A camera plus a small sprite cluster. When a resource manager is present,
    // load the sample checker texture so the scene renders something; otherwise
    // the sprites are texture-less and the renderer skips them, which is a valid
    // authoring state.
    scene_.create_node("Camera")->add_component<Camera2D>();

    std::shared_ptr<Resource> texture;
    if (resources != nullptr) {
        auto loaded = resources->load("tex:assets/textures/checker.png");
        if (loaded) {
            texture = loaded.value();
        } else {
            FE_LOG_WARN("editor: sample texture unavailable: %s", loaded.error().message().c_str());
        }
    }

    for (i32 i = 0; i < 3; ++i) {
        Node* node = scene_.create_node("Sprite" + std::to_string(i));
        auto* sprite = node->add_component<Sprite2D>();
        sprite->texture = texture;
        sprite->size = Vec2{96.0f, 96.0f};
        node->transform().position = Vec3{static_cast<f32>(i) * 120.0f - 120.0f, 0.0f, 0.0f};
    }

    // A parent/child pair so the hierarchy has depth to show.
    Node* parent = scene_.create_node("Group");
    parent->transform().position = Vec3{0.0f, 120.0f, 0.0f};
    Node* child = parent->create_child<Node>("GroupChild");
    auto* child_sprite = child->add_component<Sprite2D>();
    child_sprite->texture = texture;
    child_sprite->size = Vec2{48.0f, 48.0f};

    refresh_hierarchy();
    FE_LOG_INFO("editor: new scene with %llu nodes", static_cast<unsigned long long>(scene_.node_count()));
    return Error::none();
}

Error EditorContext::load_scene(std::string_view path, ResourceManager* resources) {
    if (!resources)
        resources = resources_;
    // Load both the scene and its bindings into scratch storage. A failed
    // parse leaves the current document and its scripts intact.
    Scene loaded;
    ScriptHost loaded_scripts;
    script::ScriptBinding binding(loaded_scripts, scripts_.registry(), resources);
    if (Error error = serialization::scene::load(path, loaded, resources, &binding); error) {
        loaded_scripts.clear();
        return error;
    }
    play_.stop();
    scripts_.clear();
    scripts_.host().swap(loaded_scripts);
    scene_.clear();
    // Move the fully formed scene into the document. There is no Scene move
    // constructor, so rebuild it by detaching and reattaching the roots, which
    // preserves node identity and every loaded component.
    scene_.set_name(loaded.name());
    while (!loaded.roots().empty()) {
        Node* root = loaded.roots().front().get();
        std::unique_ptr<Node> owned = loaded.remove_root(root);
        scene_.add_root(std::move(owned));
    }

    ++document_revision_;
    scene_path_ = std::string(path);
    // Loading replaces the document, so the previous document's history no
    // longer applies to what is on screen.
    commands_.clear();
    // A freshly loaded document matches its file, so it is clean.
    dirty_ = false;
    // The reader attached the scene's scripts through the ordinary host, not
    // through the module library, so hand the library the bindings it now needs
    // to rebind them on a hot reload (ADR-0066).
    scripts_.adopt_bindings();
    refresh_hierarchy();
    FE_LOG_INFO("editor: loaded '%s' (%llu nodes)", scene_path_.c_str(),
                static_cast<unsigned long long>(scene_.node_count()));
    return Error::none();
}

std::vector<std::string> EditorContext::poll_script_modules(u32 settle_polls) {
    std::vector<std::string> reloaded;
    for (const std::string& id : scripts_.poll_changed_modules(settle_polls)) {
        if (Error error = scripts_.reload_module(id); error) {
            FE_LOG_ERROR("editor: module '%s' failed to reload: %s", id.c_str(), error.message().c_str());
            continue;
        }
        FE_LOG_INFO("editor: hot-reloaded module '%s'", id.c_str());
        reloaded.push_back(id);
    }
    return reloaded;
}

namespace {
namespace disk = std::filesystem;

// Restrict browser operations to descendants of the asset root, including
// paths passing through existing symbolic links.
bool asset_location(const std::string& root, std::string_view relative, disk::path& out) {
    if (root.empty())
        return false;
    const disk::path part{relative};
    if (part.is_absolute() || part.has_root_name())
        return false;
    std::error_code ec;
    const auto base = disk::weakly_canonical(root, ec);
    if (ec)
        return false;
    out = disk::weakly_canonical(base / part, ec);
    if (ec)
        return false;
    const auto rel = out.lexically_relative(base);
    return !rel.empty() && *rel.begin() != ".." && !rel.is_absolute();
}

std::string asset_scheme(const disk::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga" || ext == ".gif")
        return "tex";
    if (ext == ".obj")
        return "obj";
    if (ext == ".gltf" || ext == ".glb")
        return "gltf";
    if (ext == ".wav")
        return "wav";
    if (ext == ".ttf" || ext == ".otf")
        return "font";
    return {};
}
} // namespace

Error EditorContext::create_asset_folder(std::string_view folder) {
    if (resources_ == nullptr)
        return Error("No resource manager");
    disk::path target;
    if (folder.empty() || !asset_location(resources_->assets().root(), folder, target))
        return Error("Invalid asset folder");
    std::error_code ec;
    disk::create_directories(target, ec);
    return ec ? Error("Cannot create asset folder: " + ec.message()) : Error::none();
}

Error EditorContext::import_asset(std::string_view source, std::string_view folder) {
    if (resources_ == nullptr)
        return Error("No resource manager");
    const disk::path input{source};
    const std::string scheme = asset_scheme(input);
    if (scheme.empty())
        return Error("Unsupported asset type: " + input.extension().string());
    const auto relative = disk::path(folder) / input.filename();
    disk::path target;
    if (!asset_location(resources_->assets().root(), relative.generic_string(), target))
        return Error("Invalid asset destination");
    std::error_code ec;
    if (!disk::is_regular_file(input, ec))
        return Error("Source is not a file");
    ec.clear();
    const bool same = disk::equivalent(input, target, ec);
    ec.clear();
    if (!same) {
        if (disk::exists(target, ec))
            return Error("Asset already exists: " + target.string());
        ec.clear();
        disk::create_directories(target.parent_path(), ec);
        if (ec)
            return Error("Cannot create asset folder: " + ec.message());
        disk::copy_file(input, target, disk::copy_options::none, ec);
        if (ec)
            return Error("Cannot import asset: " + ec.message());
    }
    auto imported = resources_->assets().import(relative.generic_string(), scheme);
    return imported ? Error::none() : imported.error();
}

Error EditorContext::relink_asset(std::string_view id, std::string_view relative_path) {
    if (resources_ == nullptr)
        return Error("No resource manager");
    AssetId parsed;
    if (!AssetId::try_parse(std::string(id), parsed) || parsed.is_nil())
        return Error("Invalid asset GUID");
    if (resources_->assets().find(parsed) != nullptr)
        return Error("Asset GUID is already present");
    disk::path target;
    if (!asset_location(resources_->assets().root(), relative_path, target))
        return Error("Invalid asset path");
    std::error_code ec;
    if (!disk::is_regular_file(target, ec))
        return Error("Asset file does not exist");
    const std::string scheme = asset_scheme(target);
    if (scheme.empty())
        return Error("Unsupported asset type");
    const std::string sidecar = target.string() + ".meta";
    if (disk::exists(sidecar, ec))
        return Error("Destination already has asset metadata");
    AssetMeta meta;
    meta.id = parsed;
    meta.source = std::string(relative_path);
    meta.scheme = scheme;
    if (scheme == "tex")
        meta.settings = ImportSettings::texture_defaults();
    if (Error error = write_asset_meta(sidecar, meta); error)
        return error;
    resources_->assets().rescan();
    return Error::none();
}

std::string EditorContext::recovery_path() const {
    if (!scene_path_.empty())
        return scene_path_ + ".recovery";
    if (!project_root_.empty())
        return fs::join(project_root_, ".fork-untitled.recovery");
    std::error_code ec;
    const auto temp = std::filesystem::temp_directory_path(ec);
    return ec ? std::string{} : (temp / "forkengine-untitled.recovery").string();
}

Error EditorContext::autosave() {
    const std::string path = recovery_path();
    if (!dirty_ || !is_editable() || path.empty())
        return Error::none();
    const std::string temporary = path + ".tmp";
    script::ScriptBinding binding(scripts_.host(), scripts_.registry());
    if (Error error = serialization::scene::save(scene_, temporary, resources_, &binding); error)
        return error;
    std::error_code ec;
    // Keep the previous recovery until the replacement has been written.
    const std::string backup = path + ".bak";
    std::filesystem::remove(backup, ec);
    ec.clear();
    const bool existed = std::filesystem::exists(path, ec);
    ec.clear();
    if (existed) {
        std::filesystem::rename(path, backup, ec);
        if (ec)
            return Error("Cannot preserve recovery file: " + ec.message());
    }
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        const std::string message = ec.message();
        if (existed) {
            ec.clear();
            std::filesystem::rename(backup, path, ec);
        }
        return Error("Cannot install recovery file: " + message);
    }
    std::filesystem::remove(backup, ec);
    return Error::none();
}

Error EditorContext::recover_scene(ResourceManager* resources) {
    const std::string path = recovery_path();
    if (path.empty())
        return Error("No recovery location for this document");
    const std::string original = scene_path_;
    if (Error error = load_scene(path, resources); error)
        return error;
    scene_path_ = original;
    dirty_ = true;
    return Error::none();
}

Error EditorContext::save_scene(std::string_view path) {
    const std::string target = path.empty() ? scene_path_ : std::string(path);
    if (target.empty()) {
        return Error("EditorContext::save_scene: no path given and the scene has never been saved");
    }
    // Persist the document's script bindings alongside its nodes and components
    // (ADR-0063), so a scene saved from the editor comes back scripted.
    script::ScriptBinding binding(scripts_.host(), scripts_.registry());
    if (Error error = serialization::scene::save(scene_, target, nullptr, &binding); error) {
        return error;
    }
    const std::string previous_recovery = recovery_path();
    scene_path_ = target;
    std::error_code ec;
    if (!previous_recovery.empty())
        std::filesystem::remove(previous_recovery, ec);
    if (recovery_path() != previous_recovery) {
        ec.clear();
        std::filesystem::remove(recovery_path(), ec);
    }
    // The file now matches the document, so there is nothing unsaved.
    dirty_ = false;
    FE_LOG_INFO("editor: saved '%s'", scene_path_.c_str());
    return Error::none();
}

Error EditorContext::reload_scene(ResourceManager* resources) {
    if (scene_path_.empty()) {
        return Error("EditorContext::reload_scene: the scene has never been saved");
    }
    // load_scene re-reads the file, clears the undo history, and clears the dirty
    // flag (a fresh load is clean), which is exactly a revert.
    return load_scene(scene_path_, resources);
}

void EditorContext::refresh_hierarchy() {
    hierarchy_.rebuild(scene_);
}

bool EditorContext::execute(std::unique_ptr<Command> command) {
    if (!is_editable() || command == nullptr) {
        return false;
    }
    const bool hierarchy_changed = command->affects_hierarchy();
    if (!commands_.execute(scene_, std::move(command))) {
        return false;
    }
    // Transform and property edits leave hierarchy rows valid.
    if (hierarchy_changed)
        refresh_hierarchy();
    // Any edit through the stack leaves the file stale, so the document is
    // unsaved from here until the next save or load.
    dirty_ = true;
    return true;
}

bool EditorContext::edit_script_property(const Uuid& node_id, const std::string& behaviour,
                                         const std::vector<std::string>& path, const reflect::Value& value) {
    serialization::Operation op;
    op.kind = serialization::OperationKind::SetScriptProperty;
    op.node_id = node_id;
    op.name = behaviour;
    op.path = path;
    op.value = value;
    return execute(std::make_unique<OperationCommand>(std::move(op), resources(), &scripts_));
}

bool EditorContext::edit_script_resource(const Uuid& node_id, const std::string& behaviour,
                                         const std::vector<std::string>& path, const std::string& reference) {
    serialization::Operation op;
    op.kind = serialization::OperationKind::SetScriptResource;
    op.node_id = node_id;
    op.name = behaviour;
    op.path = path;
    op.reference = reference;
    return execute(std::make_unique<OperationCommand>(std::move(op), resources(), &scripts_));
}

bool EditorContext::create_ui_preset(UiPreset preset, Uuid parent) {
    if (!is_editable() || (!parent.is_nil() && !scene_.find_node(parent)))
        return false;
    auto group = std::make_unique<CommandGroup>("Create UI");
    const auto append = [&](serialization::Operation op) {
        group->add(std::make_unique<OperationCommand>(std::move(op), resources(), &scripts_));
    };
    const auto node = [&](Uuid id, Uuid owner, const char* name, usize index) {
        serialization::Operation op;
        op.kind = serialization::OperationKind::CreateNode;
        op.node_id = id;
        op.parent_id = owner;
        op.name = name;
        op.index = index;
        append(std::move(op));
    };
    const auto component = [&](Uuid owner, const char* type) {
        const Uuid id = Uuid::generate();
        serialization::Operation op;
        op.kind = serialization::OperationKind::AddComponent;
        op.node_id = owner;
        op.component_id = id;
        op.name = type;
        append(std::move(op));
        return id;
    };
    const auto property = [&](Uuid owner, Uuid component_id, std::vector<std::string> path, reflect::Value value) {
        serialization::Operation op;
        op.kind = serialization::OperationKind::SetProperty;
        op.node_id = owner;
        op.component_id = component_id;
        op.path = std::move(path);
        op.value = std::move(value);
        append(std::move(op));
    };
    const Uuid root = Uuid::generate();
    const Node* owner = scene_.find_node(parent);
    const usize index = owner ? owner->child_count() : scene_.root_count();
    if (preset == UiPreset::Button) {
        node(root, parent, "Button", index);
    } else {
        node(root, parent, preset == UiPreset::Hud ? "HUD" : "Menu", index);
        component(root, "UiCanvas");
    }
    const auto element = [&](Uuid id, const char* text, bool button, i64 anchor) {
        const Uuid id_component = component(id, "UiElement");
        property(id, id_component, {"width_mode"}, i64{0});
        property(id, id_component, {"width_value"}, f64{button ? 240.0 : 200.0});
        property(id, id_component, {"height_mode"}, i64{0});
        property(id, id_component, {"height_value"}, f64{48.0});
        property(id, id_component, {"anchor"}, anchor);
        property(id, id_component, {"text"}, std::string(text));
        property(id, id_component, {"focusable"}, button);
        property(id, id_component, {"fill", "r"}, f64{0.12});
        property(id, id_component, {"fill", "g"}, f64{0.19});
        property(id, id_component, {"fill", "b"}, f64{0.27});
        property(id, id_component, {"fill", "a"}, f64{0.95});
        return id_component;
    };
    if (preset == UiPreset::Button) {
        element(root, "Button", true, 0);
    } else if (preset == UiPreset::Hud) {
        const Uuid label = Uuid::generate();
        node(label, root, "Status", 0);
        element(label, "Score", false, 0);
    } else {
        for (usize i = 0; i < 2; ++i) {
            const Uuid item = Uuid::generate();
            const char* title = i == 0 ? "Start" : "Settings";
            node(item, root, title, i);
            const Uuid item_component = element(item, title, true, 4);
            property(item, item_component, {"offset", "y"}, f64{i == 0 ? -30.0 : 30.0});
        }
    }
    if (!execute(std::move(group)))
        return false;
    hierarchy_.select(scene_.find_node(root));
    return true;
}

Error EditorContext::save_selected_prefab(std::string_view path) {
    const Node* node = hierarchy_.selected_node();
    if (!node)
        return Error("Select a node to save as a prefab");
    script::ScriptBinding binding(scripts_.host(), scripts_.registry(), resources_);
    auto prefab = serialization::Prefab::capture(node->name(), *node, resources_, &binding);
    if (!prefab)
        return prefab.error();
    return fs::write_text_file(path, prefab.value().document());
}

namespace {
class InstantiatePrefabCommand final : public Command {
public:
    InstantiatePrefabCommand(std::string document, std::string source, ScriptCatalog& scripts,
                             ResourceManager* resources)
        : document_(std::move(document)), source_(std::move(source)), scripts_(scripts), resources_(resources) {}
    void execute(Scene& scene) override {
        if (detached_) {
            Node* root = scene.add_root(std::move(detached_));
            for (auto& [id, script] : bindings_) {
                if (Node* node = scene.find_node(id); node && script)
                    if (Error error = scripts_.host().attach_script(*node, std::move(script)); error)
                        FE_LOG_ERROR("Restore prefab script: %s", error.message().c_str());
            }
            id_ = root->id();
            scripts_.adopt_bindings();
            return;
        }
        ScriptHost temporary;
        script::ScriptBinding binding(temporary, scripts_.registry(), resources_);
        auto prefab = serialization::Prefab::from_document("Prefab", document_);
        auto instance = prefab.instantiate(scene, resources_, &binding);
        if (!instance) {
            temporary.clear();
            FE_LOG_ERROR("Instantiate prefab: %s", instance.error().message().c_str());
            return;
        }
        id_ = instance.value()->id();
        Scene definition;
        if (Error error = serialization::scene::subtree_from_json(document_, definition, resources_);
            !error && definition.root_count() == 1) {
            nlohmann::json ids = nlohmann::json::object();
            const auto pair = [&](const auto& self, const Node& from, const Node& to) -> void {
                ids[from.id().to_string()] = to.id().to_string();
                for (usize i = 0; i < std::min(from.components().size(), to.components().size()); ++i)
                    ids[from.components()[i]->id().to_string()] = to.components()[i]->id().to_string();
                for (usize i = 0; i < std::min(from.children().size(), to.children().size()); ++i)
                    self(self, *from.children()[i], *to.children()[i]);
            };
            pair(pair, *definition.roots().front(), *instance.value());
            auto* link = instance.value()->add_component<PrefabLink>();
            link->source = source_;
            link->baseline = document_;
            link->identities = ids.dump();
        }
        const std::unordered_map<Uuid, Uuid> identities;
        for (const auto& entry : temporary.bindings()) {
            Node* node = scene.find_node(entry.node_id);
            if (!node || !entry.script)
                continue;
            auto copy = copy_script(*entry.script, scripts_.registry(), identities, resources_);
            if (copy)
                if (Error error = scripts_.host().attach_script(*node, std::move(copy)); error)
                    FE_LOG_ERROR("Attach prefab script: %s", error.message().c_str());
        }
        temporary.clear();
        scripts_.adopt_bindings();
    }
    void undo(Scene& scene) override {
        Node* root = scene.find_node(id_);
        if (!root)
            return;
        bindings_.clear();
        std::vector<Node*> nodes{root};
        for (usize i = 0; i < nodes.size(); ++i)
            for (const auto& child : nodes[i]->children())
                nodes.push_back(child.get());
        const std::unordered_map<Uuid, Uuid> identities;
        for (Node* node : nodes) {
            if (const Script* original = scripts_.script(node->id())) {
                auto copy = copy_script(*original, scripts_.registry(), identities, resources_);
                if (copy)
                    bindings_.emplace_back(node->id(), std::move(copy));
            }
        }
        for (Node* node : nodes)
            scripts_.detach(node->id());
        detached_ = scene.remove_root(root);
    }
    std::string_view label() const noexcept override { return "Instantiate prefab"; }

private:
    std::string document_;
    std::string source_;
    ScriptCatalog& scripts_;
    ResourceManager* resources_;
    Uuid id_;
    std::unique_ptr<Node> detached_;
    std::vector<std::pair<Uuid, std::unique_ptr<Script>>> bindings_;
};
} // namespace

Error EditorContext::instantiate_prefab(std::string_view path) {
    auto text = fs::read_text_file(path);
    if (!text)
        return text.error();
    if (!is_editable())
        return Error("Stop play mode before instantiating a prefab");
    return execute(std::make_unique<InstantiatePrefabCommand>(std::move(text.value()), std::string(path), scripts_,
                                                              resources_))
               ? Error::none()
               : Error("Could not instantiate prefab");
}

Error EditorContext::refresh_linked_prefab() {
    Node* root = hierarchy_.selected_node();
    auto* link = root ? root->get_component<PrefabLink>() : nullptr;
    if (!is_editable() || !link)
        return Error("Select a linked prefab root outside play mode");
    auto text = fs::read_text_file(link->source);
    if (!text)
        return text.error();
    if (text.value() == link->baseline)
        return Error::none();
    auto before_json = nlohmann::json::parse(link->baseline, nullptr, false);
    auto after_json = nlohmann::json::parse(text.value(), nullptr, false);
    auto ids = nlohmann::json::parse(link->identities, nullptr, false);
    if (before_json.is_discarded() || after_json.is_discarded() || !ids.is_object())
        return Error("Invalid prefab link metadata");
    // Script changes and hierarchy changes need explicit reconciliation.
    const auto scripts_match = [&](const auto& self, const nlohmann::json& a, const nlohmann::json& b) -> bool {
        if (!a.is_object() || !b.is_object() || a.value("id", "") != b.value("id", "") ||
            a.value("scripts", nlohmann::json::array()) != b.value("scripts", nlohmann::json::array()))
            return false;
        const auto ac = a.value("children", nlohmann::json::array());
        const auto bc = b.value("children", nlohmann::json::array());
        if (!ac.is_array() || !bc.is_array() || ac.size() != bc.size())
            return false;
        for (usize i = 0; i < ac.size(); ++i)
            if (!self(self, ac[i], bc[i]))
                return false;
        return true;
    };
    if (!before_json.is_object() || !after_json.is_object() || !before_json.contains("roots") ||
        !after_json.contains("roots") || !before_json["roots"].is_array() || !after_json["roots"].is_array() ||
        before_json["roots"].size() != 1 || after_json["roots"].size() != 1 ||
        !scripts_match(scripts_match, before_json["roots"][0], after_json["roots"][0]))
        return Error("Prefab hierarchy or scripts changed; instantiate a new copy to reconcile them");
    Scene before, after;
    if (Error error = serialization::scene::subtree_from_json(link->baseline, before, resources_); error)
        return error;
    if (Error error = serialization::scene::subtree_from_json(text.value(), after, resources_); error)
        return error;
    if (before.root_count() != 1 || after.root_count() != 1)
        return Error("Prefab must contain one root");
    auto group = std::make_unique<CommandGroup>("Refresh linked prefab");
    const auto mapped = [&](Uuid id) {
        Uuid result{};
        const auto it = ids.find(id.to_string());
        if (it != ids.end() && it->is_string())
            static_cast<void>(Uuid::try_parse(it->get<std::string>(), result));
        return result;
    };
    const auto same_vec = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    bool compatible = true;
    const auto visit = [&](const auto& self, const Node& old_node) -> void {
        const Node* new_node = after.find_node(old_node.id());
        if (!new_node || old_node.components().size() != new_node->components().size()) {
            compatible = false;
            return;
        }
        Node* local = scene_.find_node(mapped(old_node.id()));
        if (!local)
            return; // A locally removed node remains removed.
        if (old_node.name() != new_node->name() && local->name() == old_node.name()) {
            serialization::Operation op;
            op.kind = serialization::OperationKind::RenameNode;
            op.node_id = local->id();
            op.name = new_node->name();
            group->add(std::make_unique<OperationCommand>(std::move(op)));
        }
        const auto transform = [&](const char* field, Vec3 old_value, Vec3 new_value, Vec3 local_value) {
            if (same_vec(old_value, new_value) || !same_vec(old_value, local_value))
                return;
            serialization::Operation op;
            op.kind = serialization::OperationKind::SetTransform;
            op.node_id = local->id();
            op.path = {field};
            op.transform_value = new_value;
            group->add(std::make_unique<OperationCommand>(std::move(op)));
        };
        transform("position", old_node.transform().position, new_node->transform().position,
                  local->transform().position);
        transform("rotation", old_node.transform().rotation, new_node->transform().rotation,
                  local->transform().rotation);
        transform("scale", old_node.transform().scale, new_node->transform().scale, local->transform().scale);
        for (const auto& old_component : old_node.components()) {
            const Component* updated = nullptr;
            Component* target = nullptr;
            for (const auto& item : new_node->components())
                if (item->id() == old_component->id())
                    updated = item.get();
            for (const auto& item : local->components())
                if (item->id() == mapped(old_component->id()))
                    target = item.get();
            if (!updated || std::string_view(updated->type_name()) != old_component->type_name()) {
                compatible = false;
                return;
            }
            if (!target)
                continue;
            const auto* type = reflect::Registry::instance().find(old_component->type_name());
            if (!type)
                continue;
            const auto properties = [&](const auto& recurse, const std::vector<reflect::Property>& props,
                                        std::vector<std::string> path) -> void {
                for (const auto& prop : props) {
                    auto leaf = path;
                    leaf.push_back(prop.name);
                    if (prop.is_group()) {
                        recurse(recurse, prop.members, std::move(leaf));
                    } else if (prop.kind() == reflect::ValueKind::ResourceRef) {
                        if (prop.resource_ref && prop.resource_ref(old_component.get()) != prop.resource_ref(updated))
                            compatible = false;
                    } else if (prop.kind() == reflect::ValueKind::Uuid) {
                        if (reflect::read_property(prop, old_component.get()) != reflect::read_property(prop, updated))
                            compatible = false;
                    } else {
                        auto old_value = reflect::read_property(prop, old_component.get());
                        auto new_value = reflect::read_property(prop, updated);
                        auto local_value = reflect::read_property(prop, target);
                        if (old_value && new_value && local_value && *old_value != *new_value &&
                            *old_value == *local_value) {
                            serialization::Operation op;
                            op.kind = serialization::OperationKind::SetProperty;
                            op.node_id = local->id();
                            op.component_id = target->id();
                            op.path = std::move(leaf);
                            op.value = *new_value;
                            group->add(std::make_unique<OperationCommand>(std::move(op)));
                        }
                    }
                }
            };
            properties(properties, type->properties, {});
        }
        for (const auto& child : old_node.children())
            self(self, *child);
    };
    visit(visit, *before.roots().front());
    if (!compatible)
        return Error("Prefab component structure or references changed; instantiate a new copy to reconcile it");
    serialization::Operation baseline;
    baseline.kind = serialization::OperationKind::SetProperty;
    baseline.node_id = root->id();
    baseline.component_id = link->id();
    baseline.path = {"baseline"};
    baseline.value = text.value();
    group->add(std::make_unique<OperationCommand>(std::move(baseline)));
    return execute(std::move(group)) ? Error::none() : Error("Could not refresh prefab");
}

bool EditorContext::duplicate_selection() {
    if (!is_editable())
        return false;
    auto group = std::make_unique<CommandGroup>("Duplicate selection");
    std::vector<DuplicateCommand*> copies;
    for (const Uuid& id : hierarchy_.selected_ids()) {
        Node* node = scene_.find_node(id);
        if (!node)
            continue;
        bool nested = false;
        for (Node* parent = node->parent(); parent; parent = parent->parent())
            nested = nested || hierarchy_.is_selected(*parent);
        if (nested)
            continue;
        auto command = std::make_unique<DuplicateCommand>(id, scripts_, resources_);
        copies.push_back(command.get());
        group->add(std::move(command));
    }
    if (group->empty() || !execute(std::move(group)))
        return false;
    hierarchy_.clear_selection();
    for (auto* copy : copies) {
        if (Node* node = scene_.find_node(copy->result_id()); node)
            hierarchy_.toggle_selection(node);
    }
    refresh_hierarchy();
    return true;
}

bool EditorContext::delete_selection() {
    if (!is_editable())
        return false;
    auto group = std::make_unique<CommandGroup>("Delete selection");
    for (const Uuid& id : hierarchy_.selected_ids()) {
        Node* node = scene_.find_node(id);
        if (!node)
            continue;
        bool nested = false;
        for (Node* parent = node->parent(); parent; parent = parent->parent())
            nested = nested || hierarchy_.is_selected(*parent);
        if (nested)
            continue;
        group->add(std::make_unique<DeleteScriptedNodeCommand>(id, scripts_, resources_));
    }
    return !group->empty() && execute(std::move(group));
}

bool EditorContext::undo() {
    if (!can_undo()) {
        return false;
    }
    const bool hierarchy_changed = commands_.undo_affects_hierarchy();
    const bool undone = commands_.undo(scene_);
    if (undone) {
        if (hierarchy_changed)
            refresh_hierarchy();
        // Undoing an edit also diverges from the file (unless the undo returns
        // to the saved state, which the editor does not track: conservative is
        // the safe direction here).
        dirty_ = true;
    }
    return undone;
}

bool EditorContext::redo() {
    if (!can_redo()) {
        return false;
    }
    const bool hierarchy_changed = commands_.redo_affects_hierarchy();
    const bool redone = commands_.redo(scene_);
    if (redone) {
        if (hierarchy_changed)
            refresh_hierarchy();
        dirty_ = true;
    }
    return redone;
}

void EditorContext::set_project_root(std::string root, ResourceManager* resources) {
    project_root_ = std::move(root);
    if (resources == nullptr) {
        return;
    }
    // Setting the root rescans the database, so the asset browser and GUID
    // reference resolution see the new project immediately. An empty root clears
    // the index (set_root on the database handles that).
    resources->assets().set_root(project_root_);
}

Error EditorContext::load_project(std::string_view path, ResourceManager* resources) {
    auto settings = ProjectSettings::load(path);
    if (!settings) {
        return settings.error();
    }

    std::optional<player::ActionBindings> bindings;
    if (!settings.value().bindings().empty()) {
        const auto& bindings_path = settings.value().bindings();
        const std::string resolved =
            fs::is_absolute(bindings_path) ? bindings_path : fs::join(settings.value().directory(), bindings_path);
        auto loaded = player::ActionBindings::load(resolved);
        if (!loaded)
            return loaded.error();
        bindings = std::move(loaded.value());
    }

    // Adopt the settings only once they have parsed, so a bad file leaves the
    // current project untouched. Then point the asset root at the database: this
    // rescans it, which is what makes the browser and GUID references see the
    // project immediately. A project with no asset root leaves the database
    // empty, which is the "assets live elsewhere / not yet imported" state.
    project_ = std::move(settings.value());
    play_.reset_actions();
    if (bindings)
        bindings->apply(play_.actions());
    project_path_ = std::string(path);
    set_project_root(project_.resolved_asset_root(), resources);
    // Path-keyed references in a scene ("tex:assets/hero.png") are written
    // relative to the *project directory*, not to the asset root and not to the
    // process working directory. Point the resource manager at it so opening a
    // project from anywhere resolves them: without this, running the editor from
    // outside the project directory silently fails to load every path-keyed
    // asset, which reads as "the project is empty" rather than as an error.
    if (resources != nullptr) {
        resources->set_reference_base(project_.directory());
    }
    FE_LOG_INFO("editor: opened project '%s' (asset root '%s')", project_path_.c_str(), project_root_.c_str());
    return Error::none();
}

Error EditorContext::save_project(std::string_view path) {
    const std::string target = path.empty() ? project_path_ : std::string(path);
    if (target.empty()) {
        return Error("EditorContext::save_project: no path given and no project has been saved");
    }
    if (Error error = project_.save(target); error) {
        return error;
    }
    project_path_ = target;
    // Saving may have moved the project's directory (a save-as), so re-resolve
    // the asset root against the new location.
    set_project_root(project_.resolved_asset_root(), resources_);
    FE_LOG_INFO("editor: saved project '%s'", project_path_.c_str());
    return Error::none();
}

} // namespace fe::editor
