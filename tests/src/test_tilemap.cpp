// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
//
// Tests for tilemaps (ADR-0062).
//
// A tile is a textured quad, so the tilemap reuses the sprite draw path: these
// tests exercise the grid, the cell-to-instance extraction, the tileset UV math,
// the shared cull, and the JSON round-trip. Extraction and culling are pure CPU
// work, so they run with no display and no GL context, against the null RHI
// device, exactly as the sprite tests do.

#include <doctest/doctest.h>

#include "fe/reflect/Registry.h"
#include "fe/render/RenderExtract.h"
#include "fe/renderer2d/Renderer2D.h"
#include "fe/resources/Texture2D.h"
#include "fe/rhi/Device.h"
#include "fe/rhi/Resources.h"
#include "fe/rhi/Types.h"
#include "fe/scene/Camera2D.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/scene/Sprite2D.h"
#include "fe/scene/Tilemap.h"
#include "fe/scene/TilemapTypes.h"
#include "fe/serialization/SceneSerializer.h"
#include "fe/systems/TilemapAnimationSystem.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace fe;

namespace {

// A `Texture2D` built on the null device. The 2D renderer only extracts tiles
// that reference a `Texture2D`, so this is the smallest tileset: no decode, no
// file, no GPU object.
[[nodiscard]] std::shared_ptr<Texture2D> make_solid_texture(rhi::Device& device, u32 width, u32 height) {
    std::vector<u8> pixels(static_cast<usize>(width) * height * 4, 255);
    rhi::TextureDesc desc;
    desc.name = "tileset";
    desc.width = width;
    desc.height = height;
    desc.pixels = pixels.data();
    auto texture = device.create_texture(desc);
    REQUIRE(texture.ok());
    return std::make_shared<Texture2D>("tex:tileset.png", texture.value());
}

} // namespace

// ---------------------------------------------------------------------------
// The grid: bounds, writes, resize, and the empty sentinel.
// ---------------------------------------------------------------------------

TEST_CASE("a fresh tilemap is empty and reads as kEmpty everywhere") {
    Tilemap map;
    CHECK(map.width == 0);
    CHECK(map.height == 0);
    CHECK(map.cell_count() == 0);
    CHECK(map.empty());
    CHECK(map.at(0, 0) == Tilemap::kEmpty);
}

TEST_CASE("resizing fills the grid and clear refills it") {
    Tilemap map;
    map.resize(4, 3, 7);

    CHECK(map.width == 4);
    CHECK(map.height == 3);
    CHECK(map.cell_count() == 12);
    CHECK(map.cells.size() == 12);
    for (u32 y = 0; y < map.height; ++y) {
        for (u32 x = 0; x < map.width; ++x) {
            CHECK(map.at(x, y) == 7);
        }
    }

    map.clear();
    CHECK(map.at(2, 1) == Tilemap::kEmpty);
    CHECK(map.cell_count() == 12);
}

TEST_CASE("a write inside the grid is read back and a write outside is ignored") {
    Tilemap map;
    map.resize(2, 2);

    map.set(1, 1, 5);
    CHECK(map.at(1, 1) == 5);

    // Out-of-bounds writes are ignored, and out-of-bounds reads are kEmpty: an
    // authoring query is defined, not a crash.
    map.set(2, 0, 9);
    map.set(0, 2, 9);
    CHECK(map.at(2, 0) == Tilemap::kEmpty);
    CHECK(map.at(0, 2) == Tilemap::kEmpty);
    CHECK(map.cells.size() == 4);
}

TEST_CASE("tile index 0 is a real tile, distinct from the empty sentinel") {
    Tilemap map;
    map.resize(2, 1, 0);

    CHECK(map.at(0, 0) == 0);
    CHECK(map.at(0, 0) != Tilemap::kEmpty);

    map.set(1, 0, Tilemap::kEmpty);
    CHECK(map.at(1, 0) == Tilemap::kEmpty);
}

// ---------------------------------------------------------------------------
// Tileset UVs: the cell math a tile is drawn from.
// ---------------------------------------------------------------------------

TEST_CASE("a tile index maps to its cell in the tileset grid") {
    Tilemap map;
    map.columns = 4;
    map.rows = 2;

    // Top-left cell.
    Vec4 uv = map.tile_uv(0);
    CHECK(uv.x == doctest::Approx(0.0f));
    CHECK(uv.y == doctest::Approx(0.0f));
    CHECK(uv.z == doctest::Approx(0.25f));
    CHECK(uv.w == doctest::Approx(0.5f));

    // The cell to its right.
    uv = map.tile_uv(1);
    CHECK(uv.x == doctest::Approx(0.25f));
    CHECK(uv.y == doctest::Approx(0.0f));
    CHECK(uv.z == doctest::Approx(0.5f));
    CHECK(uv.w == doctest::Approx(0.5f));

    // The first cell of the second row: the row wraps after `columns` tiles.
    uv = map.tile_uv(4);
    CHECK(uv.x == doctest::Approx(0.0f));
    CHECK(uv.y == doctest::Approx(0.5f));
    CHECK(uv.z == doctest::Approx(0.25f));
    CHECK(uv.w == doctest::Approx(1.0f));
}

TEST_CASE("an out-of-range tile and a degenerate tileset both yield the full texture") {
    Tilemap map;
    map.columns = 2;
    map.rows = 2;

    // Past the end of the grid.
    const Vec4 out_of_range = map.tile_uv(4);
    CHECK(out_of_range.x == doctest::Approx(0.0f));
    CHECK(out_of_range.y == doctest::Approx(0.0f));
    CHECK(out_of_range.z == doctest::Approx(1.0f));
    CHECK(out_of_range.w == doctest::Approx(1.0f));

    // Negative is the empty sentinel, not a tile.
    CHECK(map.tile_uv(Tilemap::kEmpty).z == doctest::Approx(1.0f));

    // A zero-dimension tileset cannot address a cell.
    Tilemap degenerate;
    CHECK(degenerate.tile_uv(0).z == doctest::Approx(1.0f));
}

// ---------------------------------------------------------------------------
// Tileset margin and spacing: a sheet exported with a border between tiles.
// ---------------------------------------------------------------------------

TEST_CASE("a tileset margin and spacing offset and inset each tile's rectangle") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());

    // Two columns and two rows of 8x8 tiles, one texel of margin around the
    // block and two texels between tiles: 1 + 8 + 2 + 8 + 1 = 20 texels a side.
    auto sheet = make_solid_texture(*created.value(), 20, 20);

    Tilemap map;
    map.texture = sheet;
    map.columns = 2;
    map.rows = 2;
    map.tileset_margin = 1;
    map.tileset_spacing = 2;

    // The first tile starts after the margin and spans exactly one tile.
    const Vec4 first = map.tile_uv(0);
    CHECK(first.x == doctest::Approx(1.0f / 20.0f));
    CHECK(first.y == doctest::Approx(1.0f / 20.0f));
    CHECK(first.z == doctest::Approx(9.0f / 20.0f));
    CHECK(first.w == doctest::Approx(9.0f / 20.0f));

    // Barely narrower, in UV terms, than an edge-to-edge cell of the same grid
    // (8 of 20 texels rather than 10), which is the neighbouring tile the old
    // maths leaked in.
    CHECK(first.z - first.x == doctest::Approx(8.0f / 20.0f));

    // The tile to its right skips the tile plus the spacing.
    const Vec4 second = map.tile_uv(1);
    CHECK(second.x == doctest::Approx(11.0f / 20.0f));
    CHECK(second.z == doctest::Approx(19.0f / 20.0f));

    // And the row below skips a whole row plus a gap on the vertical axis too.
    const Vec4 below = map.tile_uv(2);
    CHECK(below.x == doctest::Approx(1.0f / 20.0f));
    CHECK(below.y == doctest::Approx(11.0f / 20.0f));
    CHECK(below.w == doctest::Approx(19.0f / 20.0f));

    const Vec4 last = map.tile_uv(3);
    CHECK(last.x == doctest::Approx(11.0f / 20.0f));
    CHECK(last.y == doctest::Approx(11.0f / 20.0f));
    CHECK(last.z == doctest::Approx(19.0f / 20.0f));
    CHECK(last.w == doctest::Approx(19.0f / 20.0f));
}

TEST_CASE("margin and spacing without a measurable sheet keep the edge-to-edge grid") {
    // The texels are the sheet texture's, so a map that holds no texture has
    // nothing to measure them against and keeps the plain grid rather than
    // sampling a rectangle it cannot compute.
    Tilemap map;
    map.columns = 2;
    map.rows = 1;
    map.tileset_margin = 1;
    map.tileset_spacing = 2;

    const Vec4 uv = map.tile_uv(1);
    CHECK(uv.x == doctest::Approx(0.5f));
    CHECK(uv.y == doctest::Approx(0.0f));
    CHECK(uv.z == doctest::Approx(1.0f));
    CHECK(uv.w == doctest::Approx(1.0f));
}

TEST_CASE("zero margin and spacing reproduce the whole-sheet UVs byte for byte") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());

    // 20 texels across three columns does not divide evenly, so any route
    // through the margin maths would move the last bit of the rectangle; this
    // compares exactly, not approximately.
    auto sheet = make_solid_texture(*created.value(), 20, 13);

    Tilemap map;
    map.texture = sheet;
    map.columns = 3;
    map.rows = 2;

    const f32 cell_w = 1.0f / 3.0f;
    const f32 cell_h = 1.0f / 2.0f;

    const Vec4 first = map.tile_uv(0);
    CHECK(first.x == 0.0f);
    CHECK(first.y == 0.0f);
    CHECK(first.z == cell_w);
    CHECK(first.w == cell_h);

    const Vec4 wrapped = map.tile_uv(3);
    CHECK(wrapped.x == 0.0f);
    CHECK(wrapped.y == cell_h);
    CHECK(wrapped.z == cell_w);
    CHECK(wrapped.w == cell_h + cell_h);

    const Vec4 middle = map.tile_uv(1);
    CHECK(middle.x == cell_w);
    CHECK(middle.z == cell_w + cell_w);
}

TEST_CASE("a tileset margin and spacing serialize as scalar properties") {
    reflect::register_tilemap_types();

    const reflect::Registry& registry = reflect::Registry::instance();
    const reflect::TypeDesc* type = registry.find(Tilemap::kTypeName);
    REQUIRE(type != nullptr);

    const reflect::Property* margin = nullptr;
    const reflect::Property* spacing = nullptr;
    for (const auto& property : type->properties) {
        if (property.name == "tileset_margin") {
            margin = &property;
        } else if (property.name == "tileset_spacing") {
            spacing = &property;
        }
    }
    REQUIRE(margin != nullptr);
    REQUIRE(spacing != nullptr);
    CHECK(margin->value_kind == reflect::ValueKind::Int);
    CHECK(spacing->value_kind == reflect::ValueKind::Int);

    auto component = type->factory();
    REQUIRE(component != nullptr);
    REQUIRE(margin->setter(component.get(), reflect::Value{static_cast<i64>(1)}));
    REQUIRE(spacing->setter(component.get(), reflect::Value{static_cast<i64>(2)}));
    const auto* map = static_cast<const Tilemap*>(component.get());
    REQUIRE(map != nullptr);
    CHECK(map->tileset_margin == 1);
    CHECK(map->tileset_spacing == 2);
}

// ---------------------------------------------------------------------------
// JSON: the grid as the reflection property's string.
// ---------------------------------------------------------------------------

TEST_CASE("a tilemap grid round-trips through JSON") {
    Tilemap original;
    original.resize(3, 2);
    original.set(0, 0, 1);
    original.set(2, 0, 4);
    original.set(1, 1, 7);

    const std::string text = original.to_json();

    Tilemap restored;
    REQUIRE(restored.from_json(text));
    CHECK(restored.width == 3);
    CHECK(restored.height == 2);
    CHECK(restored.at(0, 0) == 1);
    CHECK(restored.at(1, 0) == Tilemap::kEmpty);
    CHECK(restored.at(2, 0) == 4);
    CHECK(restored.at(1, 1) == 7);
}

TEST_CASE("a malformed grid document is rejected and leaves the map unchanged") {
    Tilemap map;
    map.resize(2, 2, 3);

    // Not JSON at all.
    CHECK_FALSE(map.from_json("{ not json"));
    // JSON, but not an object.
    CHECK_FALSE(map.from_json("[1, 2, 3]"));
    // Dimensions that disagree with the cell count: the invariant is enforced,
    // so a hand-edited scene keeps a valid grid rather than a partial one.
    CHECK_FALSE(map.from_json(R"({"width": 2, "height": 2, "cells": [1, 2]})"));

    // Every rejection left the original grid intact.
    CHECK(map.width == 2);
    CHECK(map.height == 2);
    CHECK(map.at(0, 0) == 3);
}

TEST_CASE("a grid document with a field of the wrong type is rejected, not thrown") {
    Tilemap map;
    map.resize(2, 2, 3);

    // These reach the JSON accessors, which throw on a type mismatch rather than
    // returning a default. The setter must not let that escape into the scene
    // deserializer, so each is caught and reported as a rejection.
    CHECK_FALSE(map.from_json(R"({"width": "two", "height": 2, "cells": []})"));
    CHECK_FALSE(map.from_json(R"({"width": 2, "height": 2, "cells": [1, "x", 3, 4]})"));
    CHECK_FALSE(map.from_json(R"({"width": 2, "height": 2, "cells": {"0": 1}})"));
    CHECK_FALSE(map.from_json(R"({"width": -1, "height": 2, "cells": []})"));

    CHECK(map.width == 2);
    CHECK(map.height == 2);
    CHECK(map.at(0, 0) == 3);
}

TEST_CASE("the tilemap type is registered with a grid property") {
    reflect::register_tilemap_types();

    const reflect::Registry& registry = reflect::Registry::instance();
    REQUIRE(registry.contains(Tilemap::kTypeName));

    const reflect::TypeDesc* type = registry.find(Tilemap::kTypeName);
    REQUIRE(type != nullptr);

    const reflect::Property* grid = nullptr;
    const reflect::Property* offset = nullptr;
    bool has_texture = false;
    bool has_tile_size = false;
    for (const auto& property : type->properties) {
        if (property.name == "grid") {
            grid = &property;
        } else if (property.name == "texture") {
            has_texture = true;
        } else if (property.name == "tile_size") {
            has_tile_size = true;
        } else if (property.name == "offset") {
            offset = &property;
        }
    }
    REQUIRE(grid != nullptr);
    CHECK(grid->value_kind == reflect::ValueKind::String);
    CHECK(has_texture);
    CHECK(has_tile_size);

    // The draw offset is a Vec2 group, so a scene file carries a parallax
    // layer's scroll like any other authored number.
    REQUIRE(offset != nullptr);
    CHECK(offset->is_group());
    REQUIRE(offset->members.size() == 2);
    auto offset_component = type->factory();
    REQUIRE(offset_component != nullptr);
    REQUIRE(offset->members[0].setter(offset_component.get(), reflect::Value{3.0}));
    REQUIRE(offset->members[1].setter(offset_component.get(), reflect::Value{-4.0}));
    const auto* offset_map = static_cast<const Tilemap*>(offset_component.get());
    REQUIRE(offset_map != nullptr);
    CHECK(offset_map->offset.x == doctest::Approx(3.0f));
    CHECK(offset_map->offset.y == doctest::Approx(-4.0f));

    // A fresh component produces a valid, parseable grid document.
    auto component = type->factory();
    REQUIRE(component != nullptr);
    const reflect::Value value = grid->getter(component.get());
    const auto* text = std::get_if<std::string>(&value);
    REQUIRE(text != nullptr);
    CHECK_FALSE(text->empty());
}

// ---------------------------------------------------------------------------
// Extraction: the grid becomes one quad per non-empty cell.
// ---------------------------------------------------------------------------

TEST_CASE("extracting a tilemap yields one instance per non-empty cell") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    scene.create_node("Camera")->add_component<Camera2D>();

    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->tile_size = Vec2{16.0f, 16.0f};
    map->resize(2, 2);
    map->set(0, 0, 0);
    map->set(1, 1, 5);
    // (1, 0) and (0, 1) stay empty and must not produce an instance.

    renderer2d::Renderer2D renderer;
    REQUIRE(renderer.initialize(device).ok());

    std::vector<render::SpriteInstance> instances;
    renderer.extract(scene, instances);

    REQUIRE(instances.size() == 2);
    for (const render::SpriteInstance& instance : instances) {
        CHECK((instance.texture == &texture->texture()));
        CHECK((instance.tilemap == map));
        CHECK((instance.sprite == nullptr));
        CHECK(instance.size.x == doctest::Approx(16.0f));
        CHECK(instance.size.y == doctest::Approx(16.0f));
        CHECK(instance.layer == 0);
    }
}

TEST_CASE("a tile's world position follows the top-left origin convention") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    scene.create_node("Camera")->add_component<Camera2D>();

    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->tile_size = Vec2{10.0f, 10.0f};
    map->resize(2, 2, 0);
    node->transform().position = Vec3{100.0f, 50.0f, 0.0f};

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 4);

    // Cell (0, 0) is the map's top-left, so its centre sits half a tile in from
    // the node origin. +Y goes down, so row 1 is *below* the origin.
    const Vec3 top_left = transform_point(instances[0].world, Vec3{});
    CHECK(top_left.x == doctest::Approx(105.0f));
    CHECK(top_left.y == doctest::Approx(45.0f));

    // Cell (1, 1): one tile right and one tile down from the first.
    const Vec3 bottom_right = transform_point(instances[3].world, Vec3{});
    CHECK(bottom_right.x == doctest::Approx(115.0f));
    CHECK(bottom_right.y == doctest::Approx(35.0f));
}

TEST_CASE("a tilemap's draw offset shifts every extracted cell and a zero offset changes nothing") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Background");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->tile_size = Vec2{10.0f, 10.0f};
    map->resize(2, 2, 0);
    node->transform().position = Vec3{100.0f, 50.0f, 0.0f};

    // The default offset is zero, so every cell sits exactly where the grid puts
    // it: the extracted matrix is the node's world matrix composed with the
    // cell's own local offset, bit for bit.
    std::vector<render::SpriteInstance> baseline;
    render::extract_tiles(scene, baseline);
    REQUIRE(baseline.size() == 4);
    const Mat4 node_world = node->world_matrix();
    for (u32 y = 0; y < 2; ++y) {
        for (u32 x = 0; x < 2; ++x) {
            const Mat4 expected = node_world * Mat4::translation(Vec3{(static_cast<f32>(x) + 0.5f) * 10.0f,
                                                                      -(static_cast<f32>(y) + 0.5f) * 10.0f, 0.0f});
            const Mat4& actual = baseline[y * 2 + x].world;
            for (usize i = 0; i < 16; ++i) {
                CHECK(actual.m[i] == expected.m[i]);
            }
        }
    }

    // A non-zero offset slides every cell by that much, and touches neither the
    // grid nor the node's own transform.
    map->offset = Vec2{7.0f, -3.0f};
    std::vector<render::SpriteInstance> shifted;
    render::extract_tiles(scene, shifted);
    REQUIRE(shifted.size() == baseline.size());
    for (usize i = 0; i < shifted.size(); ++i) {
        const Vec3 before = transform_point(baseline[i].world, Vec3{});
        const Vec3 after = transform_point(shifted[i].world, Vec3{});
        CHECK(after.x == doctest::Approx(before.x + 7.0f));
        CHECK(after.y == doctest::Approx(before.y - 3.0f));
        CHECK(after.z == doctest::Approx(before.z));
    }
    CHECK(map->at(0, 0) == 0);
    CHECK(node->transform().position.x == doctest::Approx(100.0f));
    CHECK(node->transform().position.y == doctest::Approx(50.0f));

    // The offset is applied inside the node's space, so the node's rotation
    // turns it: a quarter turn sends the +X offset to +Y in world space.
    node->transform().rotation = Vec3{0.0f, 0.0f, 1.5707963267948966f};
    map->resize(1, 1, 0);
    map->offset = Vec2{0.0f, 0.0f};
    std::vector<render::SpriteInstance> unrotated_offset;
    render::extract_tiles(scene, unrotated_offset);
    REQUIRE(unrotated_offset.size() == 1);
    map->offset = Vec2{1.0f, 0.0f};
    std::vector<render::SpriteInstance> turned;
    render::extract_tiles(scene, turned);
    REQUIRE(turned.size() == 1);
    const Vec3 before_turn = transform_point(unrotated_offset[0].world, Vec3{});
    const Vec3 after_turn = transform_point(turned[0].world, Vec3{});
    CHECK(after_turn.x - before_turn.x == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(after_turn.y - before_turn.y == doctest::Approx(1.0f));
}

TEST_CASE("a tile's UV comes from its cell in the tileset") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(2, 1);
    map->set(0, 0, 0);
    map->set(1, 0, 5);

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 2);

    CHECK(instances[0].uv.x == doctest::Approx(0.0f));
    CHECK(instances[0].uv.z == doctest::Approx(0.25f));

    // Tile 5 is column 1 of row 1.
    CHECK(instances[1].uv.x == doctest::Approx(0.25f));
    CHECK(instances[1].uv.y == doctest::Approx(0.5f));
    CHECK(instances[1].uv.w == doctest::Approx(1.0f));
}

TEST_CASE("a tilemap with no texture, an empty grid, or zero tiles contributes nothing") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;

    // No texture.
    Node* untextured = scene.create_node("Untextured");
    auto* map_a = untextured->add_component<Tilemap>();
    map_a->resize(2, 2, 0);

    // A texture but no grid.
    Node* empty = scene.create_node("Empty");
    auto* map_b = empty->add_component<Tilemap>();
    map_b->texture = texture;

    // A texture and a grid but a zero tile size: an authoring mistake draws
    // nothing rather than a degenerate quad.
    Node* zero = scene.create_node("Zero");
    auto* map_c = zero->add_component<Tilemap>();
    map_c->texture = texture;
    map_c->tile_size = Vec2{0.0f, 0.0f};
    map_c->resize(2, 2, 0);

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    CHECK(instances.empty());
}

TEST_CASE("extract_tiles appends to an array so tiles and sprites share a pass") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(1, 1, 0);

    std::vector<render::SpriteInstance> instances;
    // A pre-existing entry must survive: extract_tiles appends, it does not
    // clear, which is what lets a caller merge tiles with sprites.
    instances.push_back(render::SpriteInstance{});
    render::extract_tiles(scene, instances);
    CHECK(instances.size() == 2);
}

// ---------------------------------------------------------------------------
// Culling: a tile is culled by the same quad test a sprite uses.
// ---------------------------------------------------------------------------

TEST_CASE("tiles outside the view are culled by the shared sprite cull") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* camera = scene.create_node("Camera");
    auto* camera_component = camera->add_component<Camera2D>();
    // A 64x64 view at zoom 1 spans [-32, 32] in both axes.
    camera_component->zoom = 1.0f;

    // A map of 16x16 tiles starting at x = 0 spans [0, 128], so most of it is
    // off screen to the right.
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->tile_size = Vec2{16.0f, 16.0f};
    map->resize(8, 1, 0);

    renderer2d::Renderer2D renderer;
    REQUIRE(renderer.initialize(device).ok());

    std::vector<render::SpriteInstance> instances;
    renderer.extract(scene, instances);
    REQUIRE(instances.size() == 8);

    const Frustum frustum = Frustum::from_view_projection(camera_component->view_projection(64, 64));
    const usize culled = renderer2d::Renderer2D::cull(instances, &frustum);

    // Tiles at x = 0, 16, 32 are visible; the rest are not.
    CHECK(culled == 5);
    CHECK(instances.size() == 3);
}

// ---------------------------------------------------------------------------
// Serialization: the grid survives a whole-scene round trip, not just its own
// JSON. This is the integration the reflection property exists for.
// ---------------------------------------------------------------------------

TEST_CASE("a scene with a malformed grid loads without throwing and keeps a valid map") {
    reflect::register_tilemap_types();

    // Serialize a real scene, then corrupt only the grid string inside it — the
    // edit a person makes by hand. Reloading must succeed with a usable
    // component rather than throwing out of the public API or leaving a
    // half-built grid, because the serializer treats a rejected setter as
    // "keep the default".
    Scene authored;
    Node* node = authored.create_node("Ground");
    node->add_component<Tilemap>()->resize(2, 2, 1);

    auto text = serialization::scene::to_json(authored);
    REQUIRE(text);

    std::string corrupted = text.value();
    // The grid is itself a JSON string, so its inner quotes are escaped in the
    // document. Match the cell list and inject a non-numeric cell.
    const std::string valid = "[1,1,1,1]";
    const usize at = corrupted.find(valid);
    REQUIRE(at != std::string::npos);
    corrupted.replace(at, valid.size(), R"([1,\"x\"])");

    Scene scene;
    REQUIRE_FALSE(serialization::scene::from_json(corrupted, scene));

    const Node* reloaded = scene.find_node_by_name("Ground");
    REQUIRE(reloaded != nullptr);
    const auto* map = reloaded->get_component<Tilemap>();
    REQUIRE(map != nullptr);
    // The default component is a valid empty grid, not a partially applied one.
    CHECK(map->cells.size() == static_cast<usize>(map->width) * map->height);
}

TEST_CASE("a tilemap round-trips through the scene serializer") {
    reflect::register_tilemap_types();

    Scene original;
    Node* node = original.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->columns = 4;
    map->rows = 2;
    map->tile_size = Vec2{8.0f, 8.0f};
    map->layer = 2;
    map->resize(3, 2);
    map->set(0, 0, 1);
    map->set(2, 1, 6);
    node->transform().position = Vec3{32.0f, 64.0f, 0.0f};

    auto text = serialization::scene::to_json(original);
    REQUIRE(text);

    Scene restored;
    REQUIRE_FALSE(serialization::scene::from_json(text.value(), restored));

    const Node* restored_node = restored.find_node_by_name("Ground");
    REQUIRE(restored_node != nullptr);
    const auto* restored_map = restored_node->get_component<Tilemap>();
    REQUIRE(restored_map != nullptr);

    CHECK(restored_map->width == 3);
    CHECK(restored_map->height == 2);
    CHECK(restored_map->columns == 4);
    CHECK(restored_map->rows == 2);
    CHECK(restored_map->layer == 2);
    CHECK(restored_map->tile_size.x == doctest::Approx(8.0f));
    CHECK(restored_map->at(0, 0) == 1);
    CHECK(restored_map->at(1, 0) == Tilemap::kEmpty);
    CHECK(restored_map->at(2, 1) == 6);
    CHECK(restored_node->transform().position.x == doctest::Approx(32.0f));
}

// ---------------------------------------------------------------------------
// The full render path: extract, cull, and draw agree, and a map and a sprite
// over it sort by layer.
// ---------------------------------------------------------------------------

TEST_CASE("the 2D render draws tiles and sprites through one path") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* camera = scene.create_node("Camera");
    auto* camera_component = camera->add_component<Camera2D>();
    camera_component->zoom = 1.0f;

    Node* ground = scene.create_node("Ground");
    auto* map = ground->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->tile_size = Vec2{16.0f, 16.0f};
    map->resize(2, 2, 0); // Four tiles, all within a 64x64 view at the origin.

    renderer2d::Renderer2D renderer;
    REQUIRE(renderer.initialize(device).ok());

    device.begin_frame(64, 64, rhi::ClearColor{});
    auto drawn = renderer.render(device, scene, 64, 64);
    REQUIRE(drawn.ok());

    // Every tile is on screen, so all four are drawn and none are culled.
    CHECK(drawn.value() == 4);
    CHECK(renderer.last_culled() == 0);
    device.end_frame();
}

TEST_CASE("a tilemap and a sprite over it sort by layer into one pass") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* ground = scene.create_node("Ground");
    auto* map = ground->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(1, 1, 0);
    map->layer = 0;

    Node* hero = scene.create_node("Hero");
    auto* sprite = hero->add_component<Sprite2D>();
    sprite->texture = texture;
    sprite->size = Vec2{8.0f, 8.0f};
    sprite->layer = 5;

    renderer2d::Renderer2D renderer;
    REQUIRE(renderer.initialize(device).ok());

    std::vector<render::SpriteInstance> instances;
    renderer.extract(scene, instances);
    REQUIRE(instances.size() == 2);

    std::sort(instances.begin(), instances.end(), [](const render::SpriteInstance& a, const render::SpriteInstance& b) {
        if (a.layer != b.layer) {
            return a.layer < b.layer;
        }
        return a.texture < b.texture;
    });

    // The map is on layer 0 and the hero on layer 5, so the hero draws last:
    // layer is the primary key, which is what keeps artist intent over batching.
    CHECK(instances.front().layer == 0);
    CHECK((instances.front().tilemap == map));
    CHECK(instances.back().layer == 5);
    CHECK((instances.back().sprite == sprite));
}

// ---------------------------------------------------------------------------
// Animated tiles: a tile slot cycles through frames on a clock the update
// advances, and extraction reads the frame the clock has reached.
// ---------------------------------------------------------------------------

TEST_CASE("an animated tile cycles through its frames and wraps to the first") {
    Tilemap map;
    map.columns = 4;
    map.rows = 2;
    map.animations.push_back(Tilemap::TileAnimation{3, {3, 5, 6}, 10.0f});

    CHECK(map.animated_tile(3) == 3);
    map.update(0.16f); // 1.6 frames in
    CHECK(map.animated_tile(3) == 5);
    map.update(0.16f); // 3.2 frames in: past the end, so wrap
    CHECK(map.animated_tile(3) == 3);
    map.update(0.16f); // 4.8 frames in
    CHECK(map.animated_tile(3) == 5);
}

TEST_CASE("a tile with no animation, no frames, or no rate is drawn as itself") {
    Tilemap map;
    map.animations.push_back(Tilemap::TileAnimation{3, {3, 5}, 10.0f});
    map.animations.push_back(Tilemap::TileAnimation{4, {}, 10.0f});
    map.animations.push_back(Tilemap::TileAnimation{5, {5, 6}, 0.0f});

    CHECK(map.animated_tile(7) == 7);
    CHECK(map.animated_tile(4) == 4);
    CHECK(map.animated_tile(5) == 5);
    CHECK(map.animated_tile(Tilemap::kEmpty) == Tilemap::kEmpty);

    map.update(1.0f);
    CHECK(map.animated_tile(7) == 7);
    CHECK(map.animated_tile(4) == 4);
    CHECK(map.animated_tile(5) == 5);
}

TEST_CASE("a non-positive update does not move the clock") {
    Tilemap map;
    map.animations.push_back(Tilemap::TileAnimation{3, {3, 5}, 10.0f});
    map.update(0.16f);
    const f32 before = map.animation_time;
    map.update(0.0f);
    map.update(-1.0f);
    CHECK(map.animation_time == doctest::Approx(before));
}

TEST_CASE("a paused tilemap holds its drawn frame and resumes where it stopped") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Water");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(1, 1, 3);
    map->animations.push_back(Tilemap::TileAnimation{3, {3, 5, 6, 7}, 10.0f});

    CHECK(map->animation_playing);

    map->update(0.15f); // 1.5 frames in: holds the second frame.
    const f32 stopped = map->animation_time;
    const Vec4 frame1 = map->tile_uv(5);

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].uv.x == doctest::Approx(frame1.x));
    CHECK(instances[0].uv.y == doctest::Approx(frame1.y));

    map->animation_playing = false;
    map->update(0.3f); // Twice as long as the run that got here.
    CHECK(map->animation_time == doctest::Approx(stopped));
    instances.clear();
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].uv.x == doctest::Approx(frame1.x));
    CHECK(instances[0].uv.y == doctest::Approx(frame1.y));

    map->animation_playing = true;
    map->update(0.05f); // 0.2 s total: the third frame, not the fifth.
    CHECK(map->animation_time == doctest::Approx(stopped + 0.05f));
    CHECK(map->animated_tile(3) == 6);
    instances.clear();
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].uv.x == doctest::Approx(map->tile_uv(6).x));
    CHECK(instances[0].uv.y == doctest::Approx(map->tile_uv(6).y));
}

TEST_CASE("extracting an animated tile draws the frame the clock has reached") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(1, 1, 3);
    map->animations.push_back(Tilemap::TileAnimation{3, {3, 5, 6}, 10.0f});

    const Vec4 frame0 = map->tile_uv(3);
    const Vec4 frame1 = map->tile_uv(5);

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].uv.x == doctest::Approx(frame0.x));
    CHECK(instances[0].uv.y == doctest::Approx(frame0.y));

    map->update(0.16f);
    instances.clear();
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].uv.x == doctest::Approx(frame1.x));
    CHECK(instances[0].uv.y == doctest::Approx(frame1.y));

    map->update(0.16f);
    instances.clear();
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    // 3.2 frames in on a three-frame sequence wraps back to the first frame.
    CHECK(instances[0].uv.x == doctest::Approx(frame0.x));
    CHECK(instances[0].uv.y == doctest::Approx(frame0.y));
}

TEST_CASE("a map with no animation keeps its UVs across updates") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(1, 1, 5);

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    const Vec4 before = instances[0].uv;

    map->update(10.0f);
    instances.clear();
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances[0].uv.x == doctest::Approx(before.x));
    CHECK(instances[0].uv.y == doctest::Approx(before.y));
    CHECK(instances[0].uv.z == doctest::Approx(before.z));
    CHECK(instances[0].uv.w == doctest::Approx(before.w));
}

TEST_CASE("the tilemap animation system advances the clock of animated maps only") {
    Scene scene;

    Node* animated_node = scene.create_node("Water");
    auto* animated = animated_node->add_component<Tilemap>();
    animated->animations.push_back(Tilemap::TileAnimation{1, {1, 2}, 10.0f});

    Node* static_node = scene.create_node("Walls");
    auto* static_map = static_node->add_component<Tilemap>();
    static_map->resize(1, 1, 0);

    TilemapAnimationSystem system;
    FrameContext context;
    context.delta_time = 0.1f;
    system.update(context, scene);

    CHECK(system.last_animated_count() == 1);
    CHECK(animated->animation_time == doctest::Approx(0.1f));
    CHECK(static_map->animation_time == 0.0f);
    CHECK(animated->animated_tile(1) == 2);
}

TEST_CASE("tile animations round-trip through the grid document") {
    Tilemap original;
    original.resize(2, 2, 3);
    original.animations.push_back(Tilemap::TileAnimation{3, {3, 5, 6}, 6.0f});

    const std::string text = original.to_json();

    Tilemap restored;
    REQUIRE(restored.from_json(text));
    REQUIRE(restored.animations.size() == 1);
    CHECK(restored.animations[0].tile == 3);
    REQUIRE(restored.animations[0].frames.size() == 3);
    CHECK(restored.animations[0].frames[0] == 3);
    CHECK(restored.animations[0].frames[1] == 5);
    CHECK(restored.animations[0].frames[2] == 6);
    CHECK(restored.animations[0].frames_per_second == doctest::Approx(6.0f));
    CHECK(restored.animation_time == 0.0f);
}

TEST_CASE("an animation's playback rate scales how far its frame advances") {
    Tilemap map;
    const std::vector<i32> frames{10, 11, 12, 13, 14, 15, 16, 17, 18, 19};
    map.animations.push_back(Tilemap::TileAnimation{3, frames, 10.0f, 0.5f});
    map.animations.push_back(Tilemap::TileAnimation{4, frames, 10.0f, 1.0f});
    map.animations.push_back(Tilemap::TileAnimation{5, frames, 10.0f, 2.0f});

    map.update(0.4f); // Four frames at the authored rate.
    CHECK(map.animated_tile(3) == frames[2]);
    CHECK(map.animated_tile(4) == frames[4]);
    CHECK(map.animated_tile(5) == frames[8]);
}

TEST_CASE("a zero playback rate holds one animation while the others advance") {
    Tilemap map;
    map.animations.push_back(Tilemap::TileAnimation{3, {3, 5, 6, 7}, 10.0f});
    map.animations.push_back(Tilemap::TileAnimation{4, {4, 8, 9, 10}, 10.0f});

    map.update(0.25f); // 2.5 frames in.
    CHECK(map.animated_tile(3) == 6);
    CHECK(map.animated_tile(4) == 9);

    map.animations[0].playback_rate = 0.0f;
    map.update(0.5f);                  // Twice as long again.
    CHECK(map.animated_tile(3) == 6);  // Held where it was.
    CHECK(map.animated_tile(4) == 10); // 7.5 frames in on four frames wraps.
}

TEST_CASE("a playback rate round-trips and is omitted at the default") {
    Tilemap original;
    original.resize(1, 1, 3);
    original.animations.push_back(Tilemap::TileAnimation{3, {3, 5}, 6.0f, 0.25f});
    const std::string text = original.to_json();
    CHECK(text.find("\"rate\"") != std::string::npos);

    Tilemap restored;
    REQUIRE(restored.from_json(text));
    REQUIRE(restored.animations.size() == 1);
    CHECK(restored.animations[0].playback_rate == doctest::Approx(0.25f));

    Tilemap defaulted;
    defaulted.resize(1, 1, 3);
    defaulted.animations.push_back(Tilemap::TileAnimation{3, {3, 5}, 6.0f});
    CHECK(defaulted.to_json().find("\"rate\"") == std::string::npos);
}

TEST_CASE("a grid with no animations keeps the document shape it had") {
    Tilemap map;
    map.resize(1, 1, 0);
    CHECK(map.to_json().find("animations") == std::string::npos);
}

TEST_CASE("a malformed animation list is rejected and leaves the map unchanged") {
    Tilemap map;
    map.resize(1, 1, 4);
    map.animations.push_back(Tilemap::TileAnimation{4, {4, 5}, 8.0f});

    CHECK_FALSE(map.from_json(R"({"width":1,"height":1,"cells":[4],"animations":"nope"})"));
    CHECK_FALSE(map.from_json(R"({"width":1,"height":1,"cells":[4],"animations":[42]})"));
    CHECK_FALSE(map.from_json(R"({"width":1,"height":1,"cells":[4],"animations":[{"tile":"x"}]})"));
    CHECK_FALSE(map.from_json(R"({"width":1,"height":1,"cells":[4],"animations":[{"tile":4,"frames":"x"}]})"));

    CHECK(map.at(0, 0) == 4);
    REQUIRE(map.animations.size() == 1);
    CHECK(map.animations[0].tile == 4);
}

// ---------------------------------------------------------------------------
// Per-cell flip flags.
// ---------------------------------------------------------------------------

TEST_CASE("a tilemap cell's flip flags are stored, masked, and round-tripped") {
    Tilemap map;
    map.columns = 2;
    map.rows = 1;
    map.resize(2, 1, 0);

    CHECK(map.flip_at(0, 0) == 0);
    map.set_flip(0, 0, Tilemap::kFlipHorizontal | Tilemap::kFlipVertical);
    CHECK(map.flip_at(0, 0) == (Tilemap::kFlipHorizontal | Tilemap::kFlipVertical));

    // Only the two defined bits are stored.
    map.set_flip(1, 0, 0xFF);
    CHECK(map.flip_at(1, 0) == (Tilemap::kFlipHorizontal | Tilemap::kFlipVertical));

    auto text = map.to_json();
    CHECK(text.find("\"flips\"") != std::string::npos);

    Tilemap loaded;
    REQUIRE(loaded.from_json(text));
    CHECK(loaded.flip_at(0, 0) == (Tilemap::kFlipHorizontal | Tilemap::kFlipVertical));
    CHECK(loaded.flip_at(1, 0) == (Tilemap::kFlipHorizontal | Tilemap::kFlipVertical));

    // A map with no flags keeps the document shape it had, and a document
    // without the field loads as unflipped.
    Tilemap unflipped;
    unflipped.resize(1, 1, 0);
    CHECK(unflipped.to_json().find("\"flips\"") == std::string::npos);
    Tilemap legacy;
    REQUIRE(legacy.from_json(R"({"width":1,"height":1,"cells":[0]})"));
    CHECK(legacy.flip_at(0, 0) == 0);

    // A flags list that disagrees with the grid is rejected.
    Tilemap bad;
    CHECK_FALSE(bad.from_json(R"({"width":1,"height":1,"cells":[0],"flips":[1,2]})"));

    // Clearing the cells clears the flags with them, and resizing starts fresh.
    loaded.clear();
    CHECK(loaded.flip_at(0, 0) == 0);
    map.set_flip(0, 0, Tilemap::kFlipHorizontal);
    map.resize(1, 1, 0);
    CHECK(map.flip_at(0, 0) == 0);
}

TEST_CASE("a flipped tile mirrors its UV rectangle and an unflipped cell is unchanged") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 4;
    map->rows = 2;
    map->resize(3, 1, 0);
    map->set(0, 0, 0);
    map->set(1, 0, 0);
    map->set(2, 0, 0);
    map->set_flip(1, 0, Tilemap::kFlipHorizontal);
    map->set_flip(2, 0, Tilemap::kFlipHorizontal | Tilemap::kFlipVertical);

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 3);

    // Tile 0 is the top-left cell of a 4x2 tileset: (0, 0, 0.25, 0.5).
    CHECK(instances[0].uv == Vec4{0.0f, 0.0f, 0.25f, 0.5f});
    CHECK(instances[1].uv == Vec4{0.25f, 0.0f, 0.0f, 0.5f});
    CHECK(instances[2].uv == Vec4{0.25f, 0.5f, 0.0f, 0.0f});
}

TEST_CASE("tile flip flags survive the scene serializer") {
    reflect::register_tilemap_types();

    Scene original;
    Node* node = original.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->columns = 2;
    map->rows = 1;
    map->resize(2, 1, 0);
    map->set(0, 0, 0);
    map->set(1, 0, 0);
    map->set_flip(1, 0, Tilemap::kFlipVertical);

    auto text = serialization::scene::to_json(original);
    REQUIRE(text);

    Scene restored;
    REQUIRE_FALSE(serialization::scene::from_json(text.value(), restored));

    const Node* restored_node = restored.find_node_by_name("Ground");
    REQUIRE(restored_node != nullptr);
    const auto* restored_map = restored_node->get_component<Tilemap>();
    REQUIRE(restored_map != nullptr);
    CHECK(restored_map->flip_at(0, 0) == 0);
    CHECK(restored_map->flip_at(1, 0) == Tilemap::kFlipVertical);
}

TEST_CASE("a tilemap cell's tint is stored, defaults to none, and round-trips only when set") {
    Tilemap map;
    map.resize(2, 1, 0);

    // A cell that sets no tint multiplies the map colour by white, so a map
    // authored before tints existed draws exactly as it did.
    CHECK(map.tint_at(0, 0) == Tilemap::kNoTint);
    CHECK(map.tint_at(7, 7) == Tilemap::kNoTint);

    const Vec4 cave{0.5f, 0.6f, 0.7f, 0.8f};
    map.set_tint(1, 0, cave);
    CHECK(map.tint_at(1, 0) == cave);
    CHECK(map.tint_at(0, 0) == Tilemap::kNoTint);

    const std::string text = map.to_json();
    CHECK(text.find("\"tints\"") != std::string::npos);

    Tilemap loaded;
    REQUIRE(loaded.from_json(text));
    CHECK(loaded.tint_at(1, 0) == cave);
    CHECK(loaded.tint_at(0, 0) == Tilemap::kNoTint);

    // A map with no tinted cell keeps the document shape it had, and a document
    // written before tints existed loads as untinted.
    Tilemap untinted;
    untinted.resize(2, 1, 0);
    CHECK(untinted.to_json().find("\"tints\"") == std::string::npos);
    Tilemap legacy;
    REQUIRE(legacy.from_json(R"({"width":1,"height":1,"cells":[0]})"));
    CHECK(legacy.tint_at(0, 0) == Tilemap::kNoTint);

    // A tint list that disagrees with the grid is rejected rather than applied
    // to the wrong cells, and so is an entry that is not four numbers.
    Tilemap bad;
    CHECK_FALSE(bad.from_json(R"({"width":1,"height":1,"cells":[0],"tints":[[1,1,1,1],[1,1,1,1]]})"));
    CHECK_FALSE(bad.from_json(R"({"width":1,"height":1,"cells":[0],"tints":[[1,1,1]]})"));
    CHECK_FALSE(bad.from_json(R"({"width":1,"height":1,"cells":[0],"tints":[[1,1,1,"x"]]})"));

    // Clearing the cells clears the tints with them, and resizing starts fresh.
    loaded.clear();
    CHECK(loaded.tint_at(1, 0) == Tilemap::kNoTint);
    map.resize(1, 1, 0);
    CHECK(map.tint_at(0, 0) == Tilemap::kNoTint);
}

TEST_CASE("a tinted cell's instance colour is the product of the two colours") {
    auto created = rhi::create_null_device();
    REQUIRE(created.ok());
    rhi::Device& device = *created.value();
    auto texture = make_solid_texture(device, 64, 32);

    Scene scene;
    Node* node = scene.create_node("Ground");
    auto* map = node->add_component<Tilemap>();
    map->texture = texture;
    map->columns = 2;
    map->rows = 1;
    map->color = Vec4{0.5f, 0.8f, 1.0f, 0.5f};
    map->resize(2, 1, 0);
    map->set_tint(0, 0, Vec4{0.5f, 0.5f, 0.5f, 0.5f});

    std::vector<render::SpriteInstance> instances;
    render::extract_tiles(scene, instances);
    REQUIRE(instances.size() == 2);

    // The tinted cell is the map colour times its own tint, channel by channel.
    CHECK(instances[0].color == Vec4{0.25f, 0.4f, 0.5f, 0.25f});
    // The untinted cell draws exactly as the map colour, as it did before tints.
    CHECK(instances[1].color == Vec4{0.5f, 0.8f, 1.0f, 0.5f});
}
