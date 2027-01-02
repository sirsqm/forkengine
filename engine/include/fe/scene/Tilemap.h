// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/core/Math.h"
#include "fe/core/Types.h"
#include "fe/resources/Resource.h"
#include "fe/scene/Component.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace fe {

// A grid of tiles drawn from one tileset texture.
//
// A sprite is one quad; a level is thousands of them. Building a level out of
// individual Sprite2D nodes works but is the wrong shape: the level is a *grid*,
// not a tree of nodes, and an artist edits it as a grid. This component is that
// grid. It holds the cell values and the tileset they index; the renderer turns
// the non-empty cells into the same quads a Sprite2D produces, so a tilemap
// costs no new draw path.
//
// Layout. The tileset texture is a `columns` x `rows` grid of equal tiles, read
// left-to-right and top-to-bottom, the same convention SpriteAnimator uses for
// a sprite sheet. A cell's value is a tile index into that grid; kEmpty draws
// nothing, which is what makes a sparse map cheap to author.
//
// Coordinates. Cell (0, 0) is the *top-left* of the map, +X goes right and +Y
// goes down: the convention every tile editor uses. In the node's local space
// that means the map occupies x in [0, width * tile_size.x] and y in
// [-height * tile_size.y, 0], so the node's origin is the map's top-left corner.
// The renderer composes the node's world matrix with each cell's local offset,
// so moving, rotating, or scaling the node moves the whole map.
//
// Serialization. The grid is a variable-length list of ints, which the
// reflection model (ADR-0005, ADR-0006) deliberately does not express as a
// property: its Value set is closed and scalar or fixed-group. Rather than widen
// that model for one component, the grid is exposed as a single String property
// holding the component's own compact JSON, which the scene serializer
// round-trips like any other string and the component parses in its setter. This
// is the same trade AnimationStateMachine made for its graph (ADR-0059); a
// dedicated tile editor is a follow-up. See ADR-0062.
class Tilemap final : public Component {
public:
    static constexpr const char* kTypeName = "Tilemap";

    // A cell with no tile. Signed, so "empty" is distinct from tile index 0.
    static constexpr i32 kEmpty = -1;

    // One animated tile: every cell holding `tile` is drawn as the sequence
    // `frames`, cycling at `frames_per_second`. The authored cell value never
    // changes, so playback leaves the map editable.
    struct TileAnimation {
        // The authored cell value this animation replaces.
        i32 tile = kEmpty;

        // Tile indices to draw, in order. An empty list disables the animation.
        std::vector<i32> frames;

        // Playback rate. A non-positive rate disables the animation, so the
        // tile draws as itself.
        f32 frames_per_second = 0.0f;

        // Multiplier applied to `frames_per_second`, so one tileset can hold a
        // slow torch and a fast portal. Zero freezes the animation on the frame
        // it had reached and leaves the other animations running; the default
        // one plays at the authored rate.
        f32 playback_rate = 1.0f;

        // Playback seconds this animation has accumulated, advanced by update()
        // by the frame delta scaled by `playback_rate`. Like animation_time it
        // is runtime state rather than authored data, so it is not serialized
        // and a loaded map starts each animation at its first frame.
        f32 time = 0.0f;
    };

    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }

    // The tileset texture. Holding the shared_ptr is what keeps it loaded (see
    // ResourceManager). Null is allowed and draws nothing, so a map can be
    // authored before its tileset exists.
    std::shared_ptr<Resource> texture;

    // The tileset grid, in tiles. A zero in either axis makes every tile index
    // out of range, which tile_uv resolves to the full texture rather than a
    // degenerate one.
    u32 columns = 1;
    u32 rows = 1;

    // The tileset sheet's border, in texels, around the tile block. A sheet
    // exported by a tileset tool often leaves a margin at its edges and spacing
    // between tiles; without these, tile_uv would sample a neighbouring tile's
    // border. Both default to zero, which is the edge-to-edge pack the earlier
    // maths assumed. The texel size of the sheet itself is the tileset
    // texture's own size, so the margin is measured against the texture rather
    // than a second copy of its dimensions that could drift.
    u32 tileset_margin = 0;

    // The gap between two tiles of the sheet, in texels. Zero means the tiles
    // are packed edge to edge.
    u32 tileset_spacing = 0;

    // The size of one tile in world units. Every tile is the same size; a
    // tileset with mixed tile sizes is not this cut.
    Vec2 tile_size{16.0f, 16.0f};

    // Shifts every drawn cell by this many units within the node's local space,
    // so a parallax background scrolls without a second node or a script that
    // rewrites the grid. The node's own transform still applies to the shifted
    // tiles, and the default zero leaves the extracted cells exactly where the
    // grid puts them.
    Vec2 offset{0.0f, 0.0f};

    // Tint multiplied with every tile.
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};

    // Render order within the 2D pass, on the same scale as Sprite2D::layer, so
    // a map and the sprites over it are ordered together.
    i32 layer = 0;

    // Per-cell flip flags. A tile drawn with `kFlipHorizontal` or
    // `kFlipVertical` samples its tileset sub-rectangle mirrored on that axis,
    // so a wall, a ground tile, or a corner can be reused instead of duplicated
    // in the tileset. The flags are stored beside the grid rather than packed
    // into the cell value, so `cells` still means a tile index and the solidity
    // and animation lookups are unchanged.
    static constexpr u8 kFlipHorizontal = 1u << 0;
    static constexpr u8 kFlipVertical = 1u << 1;

    // The map grid: `height` rows of `width` cells, row-major from the top-left.
    // Kept consistent with `cells.size() == width * height` by resize(); a
    // hand-built component that breaks that invariant reads as empty rather than
    // reading out of bounds.
    u32 width = 0;
    u32 height = 0;
    std::vector<i32> cells;

    // One flags byte per cell, row-major and in step with `cells`. A grid built
    // by hand without this vector reads every cell as unflipped.
    std::vector<u8> flips;

    // The tint a cell that sets none multiplies by: white leaves `color` alone.
    static constexpr Vec4 kNoTint{1.0f, 1.0f, 1.0f, 1.0f};

    // One optional colour tint per cell, row-major and in step with `cells`.
    // The renderer multiplies a cell's tint with the map's `color`, so a darkened
    // cave corner or a lit window is one cell's data rather than a second node
    // holding a copy of the grid. A grid built by hand without this vector, or a
    // cell left at kNoTint, draws exactly as an untinted map did.
    std::vector<Vec4> tints;

    // The tile indices that act as solid ground. Empty (the default) means every
    // non-empty cell is solid, so a map authored before this field behaves as
    // ground and a purely decorative map is the only one that has to say so. A
    // non-empty list narrows solidity to exactly those tiles, so a decorative
    // tile in the same tileset contributes no collision. `kEmpty` is never
    // solid, whatever the list says.
    //
    // This is the level's collision, derived from the same grid the renderer
    // draws: one component and one rule, rather than a second collider grid that
    // could drift from the visual one (ADR-0062).
    std::vector<i32> solid_tiles;

    // Animated tiles, keyed by the authored cell value. A tile with no entry is
    // drawn as itself; when two entries name the same tile, the first wins.
    std::vector<TileAnimation> animations;

    // Seconds of playback elapsed, advanced by update(). Kept on the component
    // rather than in the extraction path so extraction stays a pure read and a
    // paused game freezes the animation. Not serialized: a loaded map starts at
    // the first frame.
    f32 animation_time = 0.0f;

    // Whether update() advances animation_time. False freezes every animated
    // tile where playback currently is, for a menu or a hit-stop; setting it
    // true again resumes from that frame because the clock was never reset.
    // Like animation_time it is runtime state, not serialized.
    bool animation_playing = true;

    [[nodiscard]] bool has_texture() const noexcept { return texture != nullptr; }

    // Total cells the grid describes.
    [[nodiscard]] usize cell_count() const noexcept { return static_cast<usize>(width) * height; }

    // True when the component has nothing to draw: no texture, or an empty grid.
    [[nodiscard]] bool empty() const noexcept { return !has_texture() || cell_count() == 0; }

    [[nodiscard]] bool in_bounds(u32 x, u32 y) const noexcept { return x < width && y < height; }

    // The tile index at (x, y), or kEmpty when the coordinate is out of bounds.
    // Reading outside the grid is an authoring query, not a bug, so it is
    // defined rather than asserted.
    [[nodiscard]] i32 at(u32 x, u32 y) const noexcept;

    // Writes the tile index at (x, y). Out-of-bounds writes are ignored, so a
    // tool that walks a rectangle past the edge cannot corrupt the grid.
    void set(u32 x, u32 y, i32 tile) noexcept;

    // The flip flags at (x, y), or zero out of bounds or on a grid whose flags
    // vector is shorter than its cell count.
    [[nodiscard]] u8 flip_at(u32 x, u32 y) const noexcept;

    // Writes the flip flags at (x, y). Only the two defined bits are stored, so
    // a stray value cannot smuggle another meaning into a saved document.
    // Out-of-bounds writes are ignored, like set().
    void set_flip(u32 x, u32 y, u8 flags) noexcept;

    // The tint at (x, y), or kNoTint out of bounds or on a grid whose tint
    // vector is shorter than its cell count.
    [[nodiscard]] Vec4 tint_at(u32 x, u32 y) const noexcept;

    // Writes the tint at (x, y). kNoTint clears it. Out-of-bounds writes are
    // ignored, like set().
    void set_tint(u32 x, u32 y, Vec4 tint) noexcept;

    // True when the tile at (x, y) is solid ground: a non-empty cell whose tile
    // is in `solid_tiles` (or, when that list is empty, any non-empty tile).
    // Out of bounds is not solid. This is the one rule a collision build reads.
    [[nodiscard]] bool is_solid(u32 x, u32 y) const noexcept;

    // Resizes the grid, filling every cell with `fill`. This discards existing
    // cells: resizing a map is a structural edit, not a crop.
    void resize(u32 new_width, u32 new_height, i32 fill = kEmpty);

    // Fills every existing cell with `fill`, keeping the dimensions.
    void clear(i32 fill = kEmpty) noexcept;

    // The UV sub-rectangle (u0, v0, u1, v1) of `tile` within the tileset, in the
    // layout Sprite2D::uv expects. An out-of-range index yields the full texture,
    // so a misconfigured map draws the whole tileset rather than a degenerate
    // cell.
    //
    // `tileset_margin` and `tileset_spacing` are texels of the tileset texture,
    // so they are applied only when the map holds a Texture2D to measure them
    // against. With both at zero, or with no measurable sheet, the grid is the
    // whole texture divided into `columns` x `rows` equal cells, exactly as
    // before.
    [[nodiscard]] Vec4 tile_uv(i32 tile) const noexcept;

    // Advances the playback clock by `delta_time` seconds. A non-positive step
    // is ignored, so a paused or rewound frame cannot move the animation
    // backwards.
    void update(f32 delta_time) noexcept;

    // The tile index to draw for an authored cell value at the current clock.
    // A tile with no animation, an empty frame list, or a non-positive rate is
    // returned unchanged.
    [[nodiscard]] i32 animated_tile(i32 tile) const noexcept;

    // The grid as compact JSON: {"width":W,"height":H,"cells":[...]}. Read by the
    // "grid" reflection property.
    [[nodiscard]] std::string to_json() const;

    // Replaces the grid from the JSON to_json() produces. Returns false and
    // leaves the component unchanged when the document is malformed or its cell
    // count disagrees with its dimensions, so a hand-edited scene keeps a valid
    // map rather than loading a half-built one.
    bool from_json(std::string_view text);
};

} // namespace fe
