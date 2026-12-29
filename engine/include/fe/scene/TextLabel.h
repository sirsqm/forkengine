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

namespace fe {

// One line of text, drawn as a glyph quad per character.
//
// A string is many small quads, exactly as a level is many tiles, so text reuses
// the path a sprite takes rather than adding a second one: extraction turns the
// string into `render::SpriteInstance`s, the renderer batches them with the
// sprites and tiles around them, and nothing below the seam knows a character
// exists ([ADR-0083](../../docs/adr/0083-in-engine-text-rendering.md)). That is
// what makes text cost no new shader, no new pipeline state, and no renderer
// special-casing.
//
// The font is a `Font` resource: a glyph atlas plus per-byte metrics. Holding
// the shared_ptr is what keeps it loaded, the same rule Sprite2D follows.
//
// Coordinates. The label's origin is its pen start; the text runs along +X and
// the baseline is the origin's Y, so a glyph sits above it by its bearing. The
// node's world matrix composes with each glyph's local offset, so moving,
// rotating, or scaling the node transforms the whole line.
//
// Deliberately not here: wrapping, kerning, shaping, and bidirectional text. A
// `\n` starts a new line, but the layout never breaks one on its own. Naming
// that is what keeps the seam honest.
class TextLabel final : public Component {
public:
    static constexpr const char* kTypeName = "TextLabel";

    // Where the origin sits relative to the laid-out line, so a score can be
    // pinned to a corner without the author computing its width.
    enum class Align : i32 {
        Left = 0,
        Center = 1,
        Right = 2,
    };

    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }

    // The glyph atlas and metrics. Null is allowed and draws nothing, so a label
    // can be authored before its font exists.
    std::shared_ptr<Resource> font;

    // The string to draw. A byte with no glyph in the font draws nothing but
    // still advances by zero, so an unsupported character is a gap rather than a
    // wrong glyph or a broken layout.
    std::string text;

    // The size one em is drawn at, in world units. The atlas is laid out at a
    // nominal pixel size, so this scales the glyph quads; text scaled far up
    // shows the atlas's pixels, which is honest for a bitmap font.
    f32 size = 32.0f;

    // Tint multiplied with the sampled glyph texel.
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};

    // Horizontal placement of the line about the node origin.
    Align align = Align::Left;

    // Extra space between glyphs, in world units, added after each glyph's
    // advance. Zero (the default) keeps the font's own spacing, so an existing
    // label's output is unchanged; a positive value opens a title up and a
    // negative one tightens it. It is added between glyphs, not after the last,
    // so a centred or right-aligned line does not carry a trailing gap.
    f32 tracking = 0.0f;

    // Baseline-to-baseline distance between the lines a `\n` starts, as a
    // multiple of `size`. One (the default) reproduces the font's own single-line
    // layout exactly, so a label without a newline is unchanged; a dialogue box
    // opens its rows up with a larger value and tightens them with a smaller one.
    f32 line_height = 1.0f;

    // Optional maximum width of a line, in world units. Zero (the default) means
    // no limit, so an existing label lays out exactly as before; a line wider
    // than the limit is cut short and ends with a single ellipsis glyph, so a
    // long name fits its panel instead of overflowing it. The limit is applied
    // per line, so a multi-line label truncates each row independently.
    f32 max_width = 0.0f;

    // The glyph a truncated line ends with. The atlas is indexed by byte, so the
    // ellipsis is the ASCII full stop rather than U+2026, which no bitmap font
    // here carries; a font without that glyph still cuts the line, it just draws
    // no marker.
    static constexpr char kEllipsisGlyph = '.';

    // How many leading source bytes of `text` to draw. Zero (the default) draws
    // the whole string, so an existing label is unchanged; a positive value
    // reveals a prefix, which is what lets a dialogue box type its line out one
    // character at a time without rebuilding the string and losing the authored
    // text. The count covers `text` including a `\n`, and the prefix is laid out
    // exactly as if it were the whole string: alignment and `max_width` apply to
    // it, so a revealed line is placed by the width it actually draws.
    i32 visible_characters = 0;

    // Where the drop shadow sits relative to the glyphs, in world units along
    // the node's local axes. Zero (the default) draws no shadow, so an existing
    // label's output is unchanged; a positive Y lifts the shadow, matching the
    // world's +Y up.
    Vec2 shadow_offset{0.0f, 0.0f};

    // Tint of the shadow quads, multiplied with the sampled glyph texel. Only
    // read when `shadow_offset` is non-zero.
    Vec4 shadow_color{0.0f, 0.0f, 0.0f, 1.0f};

    // Render order within the 2D pass, on the same scale as Sprite2D::layer, so
    // a HUD draws over the game and under a menu.
    i32 layer = 0;

    [[nodiscard]] bool has_font() const noexcept { return font != nullptr; }

    // True when the label has nothing to draw: no font, or no text.
    [[nodiscard]] bool empty() const noexcept { return !has_font() || text.empty(); }

    // True when a drop shadow is drawn: a zero offset is no shadow, which keeps
    // an existing label at one quad per glyph.
    [[nodiscard]] bool has_shadow() const noexcept { return shadow_offset.x != 0.0f || shadow_offset.y != 0.0f; }

    // How much of one line fits inside `max_width`: the number of leading bytes
    // to draw, whether the line was cut and an ellipsis drawn, and the laid-out
    // width of what is drawn (ellipsis included). With no limit, or a line that
    // fits, `glyphs` is the whole line, `truncated` is false, and `width` is the
    // line's own width.
    struct LineFit {
        usize glyphs = 0;
        bool truncated = false;
        f32 width = 0.0f;
    };

    // The part of `text` that is drawn: the whole string, or the leading
    // `visible_characters` bytes of it when that is positive. Layout and
    // `measured_width()` both start here, so what a label reports is what it
    // draws.
    [[nodiscard]] std::string_view visible_text() const noexcept;

    // The width of one line in world units at `size`, including the tracking
    // between its glyphs, or 0 with no font. Alignment and measurement both go
    // through it, so a centred line and the width a layout is given cannot
    // disagree.
    [[nodiscard]] f32 line_width(std::string_view line) const noexcept;

    // How much of `line` fits under `max_width`, reserving room for the ellipsis
    // when it has to cut. The layout and `measured_width()` both go through it,
    // so the width a label reports is the width it draws.
    [[nodiscard]] LineFit fit_line(std::string_view line) const noexcept;

    // The width of the widest line in world units at `size`, or 0 with no font.
    // A label of one line measures that line, so the answer for existing text is
    // unchanged; a multi-line label is as wide as its longest row, which is what
    // a dialogue box or a centred caption needs.
    [[nodiscard]] f32 measured_width() const noexcept;
};

} // namespace fe
