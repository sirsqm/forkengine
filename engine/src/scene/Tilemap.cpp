// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/scene/Tilemap.h"

#include "fe/resources/Texture2D.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace fe {

i32 Tilemap::at(u32 x, u32 y) const noexcept {
    if (!in_bounds(x, y)) {
        return kEmpty;
    }
    const usize index = static_cast<usize>(y) * width + x;
    if (index >= cells.size()) {
        return kEmpty;
    }
    return cells[index];
}

void Tilemap::set(u32 x, u32 y, i32 tile) noexcept {
    if (!in_bounds(x, y)) {
        return;
    }
    const usize index = static_cast<usize>(y) * width + x;
    if (index >= cells.size()) {
        return;
    }
    cells[index] = tile;
}

void Tilemap::resize(u32 new_width, u32 new_height, i32 fill) {
    width = new_width;
    height = new_height;
    cells.assign(cell_count(), fill);
    flips.assign(cell_count(), 0);
    tints.assign(cell_count(), kNoTint);
}

void Tilemap::clear(i32 fill) noexcept {
    for (i32& cell : cells) {
        cell = fill;
    }
    for (u8& flags : flips) {
        flags = 0;
    }
    for (Vec4& tint : tints) {
        tint = kNoTint;
    }
}

u8 Tilemap::flip_at(u32 x, u32 y) const noexcept {
    if (!in_bounds(x, y)) {
        return 0;
    }
    const usize index = static_cast<usize>(y) * width + x;
    if (index >= flips.size()) {
        return 0;
    }
    return flips[index] & (kFlipHorizontal | kFlipVertical);
}

void Tilemap::set_flip(u32 x, u32 y, u8 flags) noexcept {
    if (!in_bounds(x, y)) {
        return;
    }
    const usize index = static_cast<usize>(y) * width + x;
    if (index >= flips.size()) {
        return;
    }
    flips[index] = flags & (kFlipHorizontal | kFlipVertical);
}

Vec4 Tilemap::tint_at(u32 x, u32 y) const noexcept {
    if (!in_bounds(x, y)) {
        return kNoTint;
    }
    const usize index = static_cast<usize>(y) * width + x;
    if (index >= tints.size()) {
        return kNoTint;
    }
    return tints[index];
}

void Tilemap::set_tint(u32 x, u32 y, Vec4 tint) noexcept {
    if (!in_bounds(x, y)) {
        return;
    }
    const usize index = static_cast<usize>(y) * width + x;
    if (index >= tints.size()) {
        return;
    }
    tints[index] = tint;
}

bool Tilemap::is_solid(u32 x, u32 y) const noexcept {
    const i32 tile = at(x, y);
    if (tile == kEmpty) {
        return false;
    }
    if (solid_tiles.empty()) {
        // No explicit list: every drawn tile is ground.
        return true;
    }
    for (const i32 solid : solid_tiles) {
        if (solid == tile) {
            return true;
        }
    }
    return false;
}

Vec4 Tilemap::tile_uv(i32 tile) const noexcept {
    // A zero-dimension tileset cannot address a cell; the whole texture is the
    // defined fallback, matching SpriteAnimator::uv().
    if (tile < 0 || columns == 0 || rows == 0) {
        return Vec4{0.0f, 0.0f, 1.0f, 1.0f};
    }
    const u32 index = static_cast<u32>(tile);
    if (index >= columns * rows) {
        return Vec4{0.0f, 0.0f, 1.0f, 1.0f};
    }
    const u32 col = index % columns;
    const u32 row = index / columns;

    // A margin or spacing is measured in texels of the sheet, which is the
    // tileset texture itself; without one there is nothing to divide them by,
    // so the map falls back to the edge-to-edge grid. A sheet too small to hold
    // its own margins keeps that grid too, rather than sampling a mirrored or
    // negative rectangle.
    if ((tileset_margin != 0 || tileset_spacing != 0) && texture != nullptr) {
        const auto* sheet = dynamic_cast<const Texture2D*>(texture.get());
        if (sheet != nullptr && sheet->width() != 0 && sheet->height() != 0) {
            const f32 sheet_w = static_cast<f32>(sheet->width());
            const f32 sheet_h = static_cast<f32>(sheet->height());
            const f32 margins = 2.0f * static_cast<f32>(tileset_margin);
            const f32 gaps_x = static_cast<f32>(columns - 1) * static_cast<f32>(tileset_spacing);
            const f32 gaps_y = static_cast<f32>(rows - 1) * static_cast<f32>(tileset_spacing);
            const f32 cell_w = (sheet_w - margins - gaps_x) / static_cast<f32>(columns);
            const f32 cell_h = (sheet_h - margins - gaps_y) / static_cast<f32>(rows);
            if (cell_w > 0.0f && cell_h > 0.0f) {
                const f32 x = static_cast<f32>(tileset_margin) + static_cast<f32>(col) * (cell_w + tileset_spacing);
                const f32 y = static_cast<f32>(tileset_margin) + static_cast<f32>(row) * (cell_h + tileset_spacing);
                return Vec4{x / sheet_w, y / sheet_h, (x + cell_w) / sheet_w, (y + cell_h) / sheet_h};
            }
        }
    }

    // No margin: the sheet is the whole texture, divided evenly. Kept as its own
    // arithmetic so a zero-margin map's UVs are unchanged to the last bit.
    const f32 grid_w = 1.0f / static_cast<f32>(columns);
    const f32 grid_h = 1.0f / static_cast<f32>(rows);
    const f32 u0 = static_cast<f32>(col) * grid_w;
    const f32 v0 = static_cast<f32>(row) * grid_h;
    return Vec4{u0, v0, u0 + grid_w, v0 + grid_h};
}

void Tilemap::update(f32 delta_time) noexcept {
    if (!animation_playing || delta_time <= 0.0f) {
        return;
    }
    animation_time += delta_time;
    for (TileAnimation& animation : animations) {
        // A disabled or frozen animation keeps the frame it had reached, while
        // the rest of the map advances.
        if (animation.frames.empty() || animation.frames_per_second <= 0.0f || animation.playback_rate <= 0.0f) {
            continue;
        }
        animation.time += delta_time * animation.playback_rate;
    }
}

i32 Tilemap::animated_tile(i32 tile) const noexcept {
    if (tile == kEmpty) {
        return tile;
    }
    for (const TileAnimation& animation : animations) {
        if (animation.tile != tile) {
            continue;
        }
        if (animation.frames.empty() || animation.frames_per_second <= 0.0f) {
            return tile;
        }
        // Floor the elapsed frame count so a frame is held for its whole
        // period; the modulo is what makes the sequence wrap. A clock that
        // somehow became non-finite holds the first frame rather than
        // converting an out-of-range float to an index.
        const f32 elapsed_frames = std::floor(animation.time * animation.frames_per_second);
        if (!std::isfinite(elapsed_frames) || elapsed_frames < 0.0f) {
            return animation.frames.front();
        }
        const usize index = static_cast<usize>(elapsed_frames) % animation.frames.size();
        return animation.frames[index];
    }
    return tile;
}

std::string Tilemap::to_json() const {
    nlohmann::json document;
    document["width"] = width;
    document["height"] = height;
    document["cells"] = cells;
    // Omitted when no cell is flipped, so a map written before flips existed
    // keeps the document shape it had.
    if (std::any_of(flips.begin(), flips.end(), [](u8 flags) { return flags != 0; })) {
        nlohmann::json list = nlohmann::json::array();
        for (const u8 flags : flips) {
            list.push_back(static_cast<int>(flags));
        }
        document["flips"] = std::move(list);
    }
    // The solid tile list rides in the same document rather than a second
    // property, so the grid and its solidity serialize together and cannot
    // disagree after a load.
    document["solid_tiles"] = solid_tiles;
    // Omitted when no cell sets one, so a map written before cell tints existed
    // keeps the document shape it had. Written per cell rather than sparse,
    // because a cell's tint is read by index in step with `cells`.
    bool any_tint = false;
    for (u32 y = 0; y < height && !any_tint; ++y) {
        for (u32 x = 0; x < width; ++x) {
            if (tint_at(x, y) != kNoTint) {
                any_tint = true;
                break;
            }
        }
    }
    if (any_tint) {
        nlohmann::json list = nlohmann::json::array();
        for (u32 y = 0; y < height; ++y) {
            for (u32 x = 0; x < width; ++x) {
                const Vec4 tint = tint_at(x, y);
                list.push_back(nlohmann::json::array({tint.x, tint.y, tint.z, tint.w}));
            }
        }
        document["tints"] = std::move(list);
    }
    // Omitted when empty, so a map written before animation existed keeps the
    // document shape it had.
    if (!animations.empty()) {
        nlohmann::json list = nlohmann::json::array();
        for (const TileAnimation& animation : animations) {
            nlohmann::json entry = {
                {"tile", animation.tile}, {"frames", animation.frames}, {"fps", animation.frames_per_second}};
            // Omitted at the default, so an animation written before rates
            // existed keeps the document shape it had.
            if (animation.playback_rate != 1.0f) {
                entry["rate"] = animation.playback_rate;
            }
            list.push_back(std::move(entry));
        }
        document["animations"] = std::move(list);
    }
    return document.dump();
}

bool Tilemap::from_json(std::string_view text) {
    // Parse into temporaries so a malformed document leaves the map unchanged
    // rather than half-applied. The whole body is guarded, not just the parse:
    // a field of the wrong JSON type (a string where a number belongs, an object
    // where an array belongs) throws from the accessors too, and this runs in a
    // reflection setter, where throwing would escape the scene deserializer.
    u32 new_width = 0;
    u32 new_height = 0;
    std::vector<i32> new_cells;
    std::vector<u8> new_flips;
    std::vector<Vec4> new_tints;
    std::vector<i32> new_solid;
    std::vector<TileAnimation> new_animations;
    try {
        const nlohmann::json document = nlohmann::json::parse(text);
        if (!document.is_object()) {
            return false;
        }
        new_width = document.value("width", 0u);
        new_height = document.value("height", 0u);
        if (document.contains("cells") && document.at("cells").is_array()) {
            new_cells = document.at("cells").get<std::vector<i32>>();
        }
        // Absent in a document written before flips existed, which the empty
        // default reads as "no cell is flipped". A present but malformed list is
        // rejected rather than guessed at, like the animation list below.
        if (document.contains("flips")) {
            if (!document.at("flips").is_array()) {
                return false;
            }
            for (const nlohmann::json& entry : document.at("flips")) {
                if (!entry.is_number_integer()) {
                    return false;
                }
                const int flags = entry.get<int>();
                if (flags < 0 || flags > (Tilemap::kFlipHorizontal | Tilemap::kFlipVertical)) {
                    return false;
                }
                new_flips.push_back(static_cast<u8>(flags));
            }
        }
        // Absent in a document written before cell tints existed, which the
        // empty default reads as "no cell is tinted". A present but malformed
        // entry is rejected rather than guessed at, like the flip list above.
        if (document.contains("tints")) {
            if (!document.at("tints").is_array()) {
                return false;
            }
            for (const nlohmann::json& entry : document.at("tints")) {
                if (!entry.is_array() || entry.size() != 4) {
                    return false;
                }
                f32 channels[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                for (usize channel = 0; channel < 4; ++channel) {
                    if (!entry.at(channel).is_number()) {
                        return false;
                    }
                    channels[channel] = entry.at(channel).get<f32>();
                }
                new_tints.push_back(Vec4{channels[0], channels[1], channels[2], channels[3]});
            }
        }
        // Absent in a document written before solidity existed, which the empty
        // default reads as "every non-empty tile is solid".
        if (document.contains("solid_tiles") && document.at("solid_tiles").is_array()) {
            new_solid = document.at("solid_tiles").get<std::vector<i32>>();
        }
        // Absent in a document written before animation existed. A present but
        // malformed list is rejected rather than silently ignored, so a typo in
        // a hand-edited scene is reported instead of shipping a static map.
        if (document.contains("animations")) {
            if (!document.at("animations").is_array()) {
                return false;
            }
            for (const nlohmann::json& entry : document.at("animations")) {
                if (!entry.is_object()) {
                    return false;
                }
                TileAnimation animation;
                animation.tile = entry.value("tile", kEmpty);
                animation.frames_per_second = entry.value("fps", 0.0f);
                animation.playback_rate = entry.value("rate", 1.0f);
                if (entry.contains("frames")) {
                    if (!entry.at("frames").is_array()) {
                        return false;
                    }
                    animation.frames = entry.at("frames").get<std::vector<i32>>();
                }
                new_animations.push_back(std::move(animation));
            }
        }
    } catch (const nlohmann::json::exception&) {
        return false;
    }

    // The dimensions and the cell count are one invariant; a document that
    // disagrees with itself is rejected rather than loaded as a partial grid.
    if (new_cells.size() != static_cast<usize>(new_width) * new_height) {
        return false;
    }
    // A flags list is one byte per cell; a document that disagrees with its own
    // grid is rejected rather than read past the end of either vector.
    if (!new_flips.empty() && new_flips.size() != new_cells.size()) {
        return false;
    }
    if (new_flips.empty()) {
        new_flips.assign(new_cells.size(), 0);
    }
    // A tint list is one entry per cell; a document that disagrees with its own
    // grid is rejected rather than loaded with tints that belong to other cells.
    if (!new_tints.empty() && new_tints.size() != new_cells.size()) {
        return false;
    }
    if (new_tints.empty()) {
        new_tints.assign(new_cells.size(), kNoTint);
    }

    width = new_width;
    height = new_height;
    cells = std::move(new_cells);
    flips = std::move(new_flips);
    tints = std::move(new_tints);
    solid_tiles = std::move(new_solid);
    animations = std::move(new_animations);
    // A loaded map starts its animation from the first frame; the clock is
    // playback state, not authored data.
    animation_time = 0.0f;
    return true;
}

} // namespace fe
