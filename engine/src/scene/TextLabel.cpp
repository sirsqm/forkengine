// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/scene/TextLabel.h"

#include "fe/resources/Font.h"

#include <algorithm>

namespace fe {

std::string_view TextLabel::visible_text() const noexcept {
    const std::string_view whole{text};
    if (visible_characters <= 0 || static_cast<usize>(visible_characters) >= whole.size()) {
        return whole;
    }
    return whole.substr(0, static_cast<usize>(visible_characters));
}

f32 TextLabel::line_width(std::string_view line) const noexcept {
    const auto* as_font = dynamic_cast<const Font*>(font.get());
    if (as_font == nullptr) {
        return 0.0f;
    }
    // The atlas is laid out at a nominal pixel size and `size` scales it, so the
    // measured advance is scaled the same way the quads are. Without a nominal
    // size in the metrics the scale is the identity, which is what a font
    // generated at one pixel size wants.
    // The tracking sits between glyphs, so a line of N glyphs has N - 1 gaps.
    const f32 gaps = line.size() > 1 ? static_cast<f32>(line.size() - 1) : 0.0f;
    return as_font->measure(line) * size + tracking * gaps;
}

TextLabel::LineFit TextLabel::fit_line(std::string_view line) const noexcept {
    LineFit fit{line.size(), false, line_width(line)};
    if (max_width <= 0.0f || fit.width <= max_width) {
        return fit;
    }
    const auto* as_font = dynamic_cast<const Font*>(font.get());
    if (as_font == nullptr) {
        return fit;
    }

    // The marker is reserved up front, so the glyphs kept are the ones that leave
    // room for it inside the limit. Its advance is scaled like every other
    // metric; a font without the glyph contributes zero, so the cut still
    // happens, it just draws no marker.
    const f32 ellipsis = as_font->advance(static_cast<u8>(kEllipsisGlyph)) * size;
    if (ellipsis > max_width) {
        // Not even the marker fits, so there is nothing to draw that would stay
        // within the limit.
        return LineFit{0, false, 0.0f};
    }

    f32 width = 0.0f;
    for (usize i = 0; i < line.size(); ++i) {
        const f32 step = as_font->advance(static_cast<u8>(line[i])) * size;
        // The tracking after a glyph is part of the gap the ellipsis sits in, so
        // it is charged to the kept glyph that precedes it.
        const f32 gap = i + 1 < line.size() ? tracking : 0.0f;
        if (width + step + gap + ellipsis > max_width) {
            return LineFit{i, true, width + ellipsis};
        }
        width += step + gap;
    }

    // `line_width` said the line is too wide, but the per-glyph sum did not
    // exceed the limit; trust the glyphs and leave the line whole.
    return LineFit{line.size(), false, width};
}

f32 TextLabel::measured_width() const noexcept {
    // Each `\n` ends a line, and the label is as wide as its widest one. A label
    // with no newline runs the loop once, so its answer is the single line's.
    // Measuring the fitted line is what makes a truncated label report the width
    // it actually draws rather than the width of text it dropped.
    f32 widest = 0.0f;
    std::string_view rest = visible_text();
    for (;;) {
        const usize break_at = rest.find('\n');
        widest = std::max(widest, fit_line(rest.substr(0, break_at)).width);
        if (break_at == std::string_view::npos) {
            return widest;
        }
        rest.remove_prefix(break_at + 1);
    }
}

} // namespace fe
