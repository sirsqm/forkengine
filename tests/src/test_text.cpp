// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
//
// Tests for in-engine text rendering (ADR-0083).
//
// Text is glyph quads on the sprite path, so these tests exercise the font's
// metrics, the layout (advance, alignment, a missing glyph), the component's
// measurement, and the cell-to-instance extraction -- including that the
// arena-backed walk reproduces the vector one. Extraction is pure CPU work, so
// they run with no display and no GL context, against the null RHI device,
// exactly as the sprite and tilemap tests do.

#include <doctest/doctest.h>

#include "fe/core/FrameArena.h"
#include "fe/jobs/JobSystem.h"
#include "fe/reflect/Registry.h"
#include "fe/render/RenderExtract.h"
#include "fe/renderer2d/Renderer2D.h"
#include "fe/resources/Font.h"
#include "fe/resources/Texture2D.h"
#include "fe/rhi/Device.h"
#include "fe/rhi/Resources.h"
#include "fe/rhi/Types.h"
#include "fe/scene/Node.h"
#include "fe/scene/Scene.h"
#include "fe/scene/Sprite2D.h"
#include "fe/scene/TextLabel.h"
#include "fe/scene/TextLabelTypes.h"

#include <memory>
#include <string>
#include <vector>

using namespace fe;

namespace {

// The null RHI device: no display, no GL context. Extraction is pure CPU work,
// so this is the whole graphics environment these tests need.
[[nodiscard]] rhi::Device& null_device() {
    static std::unique_ptr<rhi::Device> device = [] {
        auto created = rhi::create_null_device();
        REQUIRE(created.ok());
        return std::move(created.value());
    }();
    return *device;
}

// A matrix's translation. Mat4 is column-major, so the translation lives in the
// last column: element (row 3, column 0..2) is m[12..14].
[[nodiscard]] f32 translation_x(const Mat4& m) noexcept {
    return m.m[12];
}

// The same for Y, which a multi-line label's baseline step lands in.
[[nodiscard]] f32 translation_y(const Mat4& m) noexcept {
    return m.m[13];
}

// A `Texture2D` built on the null device. The text walk only extracts glyphs
// whose font has a `Texture2D` atlas, so this is the smallest atlas: no decode,
// no file, no GPU object.
[[nodiscard]] std::shared_ptr<Texture2D> make_atlas(rhi::Device& device) {
    std::vector<u8> pixels(16 * 16 * 4, 255);
    rhi::TextureDesc desc;
    desc.name = "font-atlas";
    desc.width = 16;
    desc.height = 16;
    desc.pixels = pixels.data();
    auto texture = device.create_texture(desc);
    REQUIRE(texture.ok());
    return std::make_shared<Texture2D>("tex:test-atlas.png", texture.value());
}

// One glyph entry for the metrics document. The metrics are em units, matching
// what the generator writes.
[[nodiscard]] std::string glyph_entry(f32 advance, f32 width, f32 height) {
    return R"({"u0":0.0,"v0":0.0,"u1":0.5,"v1":0.5,"advance":)" + std::to_string(advance) + R"(,"bearing_x":0.0,
            "bearing_y":0.0,"width":)" +
           std::to_string(width) + R"(,"height":)" + std::to_string(height) + "}";
}

// A glyph at an explicit atlas cell. The ellipsis uses its own cell so a test can
// tell the marker apart from the glyphs it replaced.
[[nodiscard]] std::string glyph_entry_at(f32 u0, f32 v0, f32 u1, f32 v1, f32 advance, f32 width, f32 height) {
    return R"({"u0":)" + std::to_string(u0) + R"(,"v0":)" + std::to_string(v0) + R"(,"u1":)" + std::to_string(u1) +
           R"(,"v1":)" + std::to_string(v1) + R"(,"advance":)" + std::to_string(advance) +
           R"(,"bearing_x":0.0,"bearing_y":0.0,"width":)" + std::to_string(width) + R"(,"height":)" +
           std::to_string(height) + "}";
}

// A glyph the atlas holds no ink for: a zero-area cell. It advances and draws
// nothing, which is how the generator records a space.
[[nodiscard]] std::string blank_entry(f32 advance) {
    return R"({"u0":0.0,"v0":0.0,"u1":0.0,"v1":0.0,"advance":)" + std::to_string(advance) + R"(,"bearing_x":0.0,
            "bearing_y":0.0,"width":0.0,"height":0.0})";
}

// A metrics document whose table is indexed by byte, so a lookup is a bounds
// check. 'A', 'B' and '.' are inked and one em tall; ' ' is blank and advances.
// The full stop is the ellipsis a truncated line ends with, so a test can tell
// the marker apart from the glyphs it replaced.
[[nodiscard]] std::string make_metrics() {
    std::string glyphs;
    for (int code = 0; code <= 'B'; ++code) {
        if (code > 0) {
            glyphs += ",";
        }
        if (code == ' ') {
            glyphs += blank_entry(0.5f);
        } else if (code == 'A' || code == 'B') {
            glyphs += glyph_entry(0.5f, 0.5f, 1.0f);
        } else if (code == '.') {
            glyphs += glyph_entry_at(0.5f, 0.5f, 1.0f, 1.0f, 0.5f, 0.5f, 1.0f);
        } else {
            glyphs += "null";
        }
    }
    return R"({"atlas":"test-atlas.png","line_height":1.25,"glyphs":[)" + glyphs + "]}";
}

// A font over `atlas`, parsed from `make_metrics()` by default so the real
// document path is exercised rather than a hand-built object.
[[nodiscard]] std::shared_ptr<Font> make_font(const std::shared_ptr<Texture2D>& atlas,
                                              std::string metrics = make_metrics()) {
    std::string error;
    auto font = Font::from_json("test.fefont", metrics, atlas, error);
    // The extra parens stop MSVC's doctest from stringifying the shared_ptr and
    // reaching for Font's operator<<, which does not exist (see AGENTS.md).
    REQUIRE((font != nullptr));
    return font;
}

// A label node with `text` in `font`, appended to `scene`. Returns the node so a
// test can move or re-align it; a test that only needs the label to exist
// ignores it.
Node* add_label(Scene& scene, const std::shared_ptr<Font>& font, std::string text, f32 size = 1.0f) {
    Node* node = scene.create_node("label");
    auto* label = node->add_component<TextLabel>();
    label->font = font;
    label->text = std::move(text);
    label->size = size;
    return node;
}

} // namespace

TEST_CASE("font metrics are indexed by byte and measure a string") {
    rhi::Device& device = null_device();
    auto font = make_font(make_atlas(device));

    // The table is dense up to the highest byte it addresses, so a byte with no
    // glyph is a null slot rather than a hole.
    CHECK(font->glyph_count() == 0x43);
    CHECK(font->glyph('A') != nullptr);
    CHECK(font->glyph('B') != nullptr);
    // A byte past the table has no glyph rather than reading out of bounds.
    CHECK(font->glyph('Z') == nullptr);
    CHECK(font->glyph(static_cast<u8>(0xFF)) == nullptr);

    // The blank glyph advances, which is what makes a space occupy width.
    CHECK(font->advance(' ') == doctest::Approx(0.5f));
    // A byte with no glyph advances by zero: an unsupported character is a gap.
    CHECK(font->advance('Z') == doctest::Approx(0.0f));

    // "A B" is 0.5 + 0.5 + 0.5 em.
    CHECK(font->measure("A B") == doctest::Approx(1.5f));
    CHECK(font->measure("") == doctest::Approx(0.0f));
}

TEST_CASE("a malformed font document is rejected rather than half-loaded") {
    rhi::Device& device = null_device();
    auto atlas = make_atlas(device);
    std::string error;

    // Not JSON at all.
    CHECK((Font::from_json("bad.fefont", "{ not json", atlas, error) == nullptr));
    CHECK_FALSE(error.empty());

    // JSON, but with no line height.
    error.clear();
    CHECK((Font::from_json("bad.fefont", R"({"glyphs":[]})", atlas, error) == nullptr));
    CHECK_FALSE(error.empty());

    // JSON with no glyph table.
    error.clear();
    CHECK((Font::from_json("bad.fefont", R"({"line_height":1.0})", atlas, error) == nullptr));
    CHECK_FALSE(error.empty());

    // A glyph entry missing a metric is rejected, so a corrupt atlas cannot
    // silently place every glyph at the origin.
    error.clear();
    CHECK((Font::from_json("bad.fefont", R"({"line_height":1.0,"glyphs":[{"u0":0.0}]})", atlas, error) == nullptr));
    CHECK_FALSE(error.empty());
}

TEST_CASE("a label lays out one instance per inked glyph") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    add_label(scene, font, "AB");

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);

    // Two inked glyphs, two quads. The blank case is covered separately.
    REQUIRE(instances.size() == 2);
    for (const auto& instance : instances) {
        CHECK(instance.label != nullptr);
        CHECK(instance.sprite == nullptr);
        CHECK(instance.tilemap == nullptr);
        CHECK(instance.texture != nullptr);
        CHECK(instance.color == Vec4{1.0f, 1.0f, 1.0f, 1.0f});
    }

    // 'A' starts at the pen (x=0) and 'B' one advance later. Both are one em
    // wide, so their centres are 0.25 and 0.75 em from the origin.
    const f32 first_x = translation_x(instances[0].world);
    const f32 second_x = translation_x(instances[1].world);
    CHECK(first_x == doctest::Approx(0.25f));
    CHECK(second_x == doctest::Approx(0.75f));
    // The advance is the metrics' 0.5 em, so the two centres are 0.5 apart.
    CHECK((second_x - first_x) == doctest::Approx(0.5f));

    // The quad is one em tall at the glyph's size.
    CHECK(instances[0].size.y == doctest::Approx(1.0f));
    CHECK(instances[0].size.x == doctest::Approx(0.5f));
}

TEST_CASE("a shadowed label draws an offset, tinted copy behind each glyph") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    Node* node = add_label(scene, font, "AB");
    auto* label = node->get_component<TextLabel>();
    REQUIRE(label != nullptr);

    // A tint alone draws no shadow: the offset is what asks for one, so an
    // author who changes only the colour keeps one quad per glyph.
    label->shadow_color = Vec4{0.0f, 0.0f, 0.0f, 0.5f};
    std::vector<render::SpriteInstance> plain;
    render::extract_text(scene, plain);
    REQUIRE(plain.size() == 2);

    label->shadow_offset = Vec2{0.1f, -0.2f};
    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);

    REQUIRE(instances.size() == plain.size() * 2);
    const usize glyphs = instances.size() / 2;
    for (usize i = 0; i < glyphs; ++i) {
        // The shadow half comes first, so it is drawn behind the glyphs.
        CHECK(instances[i].color == label->shadow_color);
        CHECK(translation_x(instances[i].world) == doctest::Approx(translation_x(plain[i].world) + 0.1f));
        CHECK(translation_y(instances[i].world) == doctest::Approx(translation_y(plain[i].world) - 0.2f));
        CHECK(instances[i].uv == plain[i].uv);
        // The glyphs themselves are untouched by the shadow.
        CHECK(instances[glyphs + i].color == label->color);
        CHECK(translation_x(instances[glyphs + i].world) == doctest::Approx(translation_x(plain[i].world)));
        CHECK(translation_y(instances[glyphs + i].world) == doctest::Approx(translation_y(plain[i].world)));
    }

    // The arena walk emits the same doubled list, and the bound it is sized from
    // is not short of it.
    const usize bound = render::sprite_instance_bound(scene);
    REQUIRE(bound >= instances.size());
    FrameArena arena(4096);
    std::vector<render::SpriteInstance> storage(bound);
    REQUIRE(render::extract_text_into(arena, scene, storage, 0) == instances.size());
    for (usize i = 0; i < instances.size(); ++i) {
        CHECK(storage[i] == instances[i]);
    }
}

TEST_CASE("a blank advances without drawing and a missing glyph is a gap") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    add_label(scene, font, "A B");

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);

    // The space is blank, so it advances but contributes no quad: two inked
    // glyphs out of three bytes.
    REQUIRE(instances.size() == 2);

    // 'B' sits after the blank's advance, so its centre is 1.25 em along, not
    // 0.75: the gap kept its width.
    const f32 second_x = translation_x(instances[1].world);
    CHECK(second_x == doctest::Approx(1.25f));

    // A byte with no glyph at all also draws nothing and advances nothing, so
    // the line keeps its length without inventing a character.
    Scene other;
    add_label(other, font, "AZA");
    std::vector<render::SpriteInstance> with_missing;
    render::extract_text(other, with_missing);
    REQUIRE(with_missing.size() == 2);
    // 'Z' advances by zero, so the second 'A' is one advance after the first.
    CHECK((translation_x(with_missing[1].world) - translation_x(with_missing[0].world)) == doctest::Approx(0.5f));
}

TEST_CASE("alignment shifts the line about the node origin") {
    rhi::Device& device = null_device();
    auto font = make_font(make_atlas(device));
    // "AB" is 1.0 em wide.

    // Left: the pen starts at the origin, so the first glyph's left edge is at 0.
    {
        Scene scene;
        add_label(scene, font, "AB");
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 2);
        CHECK((translation_x(instances[0].world) - instances[0].size.x * 0.5f) == doctest::Approx(0.0f));
    }

    // Centre: the line's centre is at the origin, so it starts at -0.5 em.
    {
        Scene scene;
        Node* node = add_label(scene, font, "AB");
        node->get_component<TextLabel>()->align = TextLabel::Align::Center;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 2);
        CHECK((translation_x(instances[0].world) - instances[0].size.x * 0.5f) == doctest::Approx(-0.5f));
    }

    // Right: the line ends at the origin, so it starts at -1.0 em.
    {
        Scene scene;
        Node* node = add_label(scene, font, "AB");
        node->get_component<TextLabel>()->align = TextLabel::Align::Right;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 2);
        CHECK((translation_x(instances[0].world) - instances[0].size.x * 0.5f) == doctest::Approx(-1.0f));
    }
}

TEST_CASE("size scales the layout and the measured width") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    Node* node = add_label(scene, font, "AB", 2.0f);

    // The component measures in world units, so the scale applies.
    CHECK(node->get_component<TextLabel>()->measured_width() == doctest::Approx(2.0f));

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);
    REQUIRE(instances.size() == 2);

    // At twice the size the advance and the quad both double.
    CHECK(instances[0].size.y == doctest::Approx(2.0f));
    CHECK((translation_x(instances[1].world) - translation_x(instances[0].world)) == doctest::Approx(1.0f));
}

TEST_CASE("tracking opens the gap between glyphs and is measured") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    Node* node = add_label(scene, font, "AB");
    auto* label = node->get_component<TextLabel>();

    // Zero is the default and leaves the font's own spacing alone.
    CHECK(label->tracking == doctest::Approx(0.0f));
    CHECK(label->measured_width() == doctest::Approx(1.0f));

    label->tracking = 0.25f;

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);
    REQUIRE(instances.size() == 2);

    // 'A' still starts at the pen; 'B' is one advance plus the tracking later.
    CHECK(translation_x(instances[0].world) == doctest::Approx(0.25f));
    CHECK(translation_x(instances[1].world) == doctest::Approx(1.0f));
    // One gap between two glyphs, so the width grows by exactly one tracking.
    CHECK(label->measured_width() == doctest::Approx(1.25f));
}

TEST_CASE("a max width truncates the line and ends it with an ellipsis") {
    rhi::Device& device = null_device();
    auto font = make_font(make_atlas(device));
    const Font::Glyph* ellipsis = font->glyph(static_cast<u8>(TextLabel::kEllipsisGlyph));
    REQUIRE(ellipsis != nullptr);

    // The four glyphs are 2.0 wide at size 1, so 1.5 holds two of them plus the
    // 0.5-wide marker and the rest is dropped.
    constexpr f32 kLimit = 1.5f;

    // No limit is the default: the label lays out exactly as it did before the
    // limit existed.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        CHECK(label->max_width == doctest::Approx(0.0f));
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        CHECK(instances.size() == 4);
        CHECK(label->measured_width() == doctest::Approx(2.0f));
    }

    // A line that fits is untouched: all four glyphs, and the last one is a 'B',
    // not the marker.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        node->get_component<TextLabel>()->max_width = 2.0f;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 4);
        CHECK(instances.back().uv != ellipsis->uv);
        CHECK(node->get_component<TextLabel>()->measured_width() == doctest::Approx(2.0f));
    }

    // Over the limit: two glyphs, then one ellipsis, and the measured width is
    // the fitted width rather than the dropped text's.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        label->max_width = kLimit;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 3);
        CHECK(instances.back().uv == ellipsis->uv);
        CHECK(label->measured_width() == doctest::Approx(kLimit));
        CHECK(label->measured_width() <= kLimit);
        // The cut starts at the node origin, so the visible line still starts
        // where an untruncated one would.
        CHECK((translation_x(instances[0].world) - instances[0].size.x * 0.5f) == doctest::Approx(0.0f));
    }

    // Right alignment places the fitted line by its drawn width, so it ends at
    // the origin exactly as an untruncated right-aligned line does.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        label->align = TextLabel::Align::Right;
        label->max_width = kLimit;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 3);
        const render::SpriteInstance& last = instances.back();
        CHECK((translation_x(last.world) + last.size.x * 0.5f) == doctest::Approx(0.0f));
    }

    // The arena walk lays out the same fitted line, so truncation needs no
    // separate handling there.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        node->get_component<TextLabel>()->max_width = kLimit;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        FrameArena arena(4096);
        std::vector<render::SpriteInstance> storage(instances.size());
        REQUIRE(render::extract_text_into(arena, scene, storage, 0) == instances.size());
        for (usize i = 0; i < instances.size(); ++i) {
            CHECK(storage[i] == instances[i]);
        }
    }
}

TEST_CASE("a visible-character count reveals only a prefix of the line") {
    rhi::Device& device = null_device();
    auto font = make_font(make_atlas(device));

    // No limit is the default: the whole string is drawn as before.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        CHECK(label->visible_characters == 0);
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        CHECK(instances.size() == 4);
        CHECK(label->measured_width() == doctest::Approx(2.0f));
    }

    // A prefix of two draws the first two glyphs, placed exactly where they sat
    // in the whole line: the pen advances through the kept glyphs only.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        label->visible_characters = 2;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 2);
        // Each glyph is half an em wide, so the second glyph's centre is at the
        // first advance (0.5) plus half the glyph (0.25).
        CHECK(translation_x(instances[1].world) == doctest::Approx(0.75f));
        // The prefix's width is the width it draws, not the whole string's.
        CHECK(label->measured_width() == doctest::Approx(1.0f));
    }

    // The width limit is applied to the prefix: two glyphs fit under a limit the
    // whole four-glyph line would have been cut by, so no ellipsis is drawn.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        label->visible_characters = 2;
        label->max_width = 1.5f;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 2);
    }

    // Alignment is measured against the prefix, so a centred reveal is centred
    // by what it draws rather than by the whole line's width.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        auto* label = node->get_component<TextLabel>();
        label->visible_characters = 2;
        label->align = TextLabel::Align::Center;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        REQUIRE(instances.size() == 2);
        // The one-unit prefix starts at -0.5, placing the first glyph's centre at
        // -0.25; the whole four-glyph line would start at -1.0 and place it at
        // -0.75.
        CHECK(translation_x(instances[0].world) == doctest::Approx(-0.25f));
    }

    // A count at or past the length draws the whole string, so "reveal all" and
    // the default agree.
    {
        Scene scene;
        Node* node = add_label(scene, font, "AB");
        node->get_component<TextLabel>()->visible_characters = 5;
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        CHECK(instances.size() == 2);
    }

    // The arena walk draws the same prefix, so revealing needs no separate
    // handling there.
    {
        Scene scene;
        Node* node = add_label(scene, font, "ABAB");
        node->get_component<TextLabel>()->visible_characters = 2;
        std::vector<render::SpriteInstance> expected;
        render::extract_text(scene, expected);
        FrameArena arena(4096);
        std::vector<render::SpriteInstance> storage(expected.size());
        REQUIRE(render::extract_text_into(arena, scene, storage, 0) == expected.size());
        for (usize i = 0; i < expected.size(); ++i) {
            CHECK(storage[i] == expected[i]);
        }
    }
}

TEST_CASE("a newline starts a new line below the first at the same pen X") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    Node* node = add_label(scene, font, "AB\nAB");
    auto* label = node->get_component<TextLabel>();

    // One is the default, so a label that never sees a newline lays out exactly
    // as it did before the line became a list of them.
    CHECK(label->line_height == doctest::Approx(1.0f));

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);
    REQUIRE(instances.size() == 4);

    // The newline itself draws nothing. The second line's first glyph sits
    // directly below the first line's first glyph: same pen X, one baseline step
    // lower at size 1 and the default line height.
    CHECK(translation_x(instances[2].world) == doctest::Approx(translation_x(instances[0].world)));
    CHECK(translation_y(instances[2].world) == doctest::Approx(translation_y(instances[0].world) - 1.0f));
    CHECK(translation_x(instances[3].world) == doctest::Approx(translation_x(instances[1].world)));

    // The arena walk lays out the same lines, so a multi-line label needs no
    // separate handling there.
    FrameArena arena(4096);
    std::vector<render::SpriteInstance> storage(instances.size());
    REQUIRE(render::extract_text_into(arena, scene, storage, 0) == instances.size());
    for (usize i = 0; i < instances.size(); ++i) {
        CHECK(storage[i] == instances[i]);
    }
}

TEST_CASE("line height spaces the baselines and the widest line is measured") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    Node* node = add_label(scene, font, "A\nAB");
    auto* label = node->get_component<TextLabel>();

    // The widest line wins: "A" is 0.5 em, "AB" is 1.0 em.
    CHECK(label->measured_width() == doctest::Approx(1.0f));

    label->line_height = 2.0f;

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);
    REQUIRE(instances.size() == 3);

    // Two baseline steps of 2.0 at size 1, so the second line is two em down.
    CHECK(translation_y(instances[1].world) == doctest::Approx(translation_y(instances[0].world) - 2.0f));

    // A shorter second line does not shrink the measured width, and a longer one
    // does not either: only the widest row counts.
    label->text = "A B\nA";
    CHECK(label->measured_width() == doctest::Approx(1.5f));
}

TEST_CASE("alignment applies to each line of a multi-line label") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    Node* node = add_label(scene, font, "AB\nA");
    auto* label = node->get_component<TextLabel>();
    label->align = TextLabel::Align::Center;

    std::vector<render::SpriteInstance> instances;
    render::extract_text(scene, instances);
    REQUIRE(instances.size() == 3);

    // Each line is centred on its own width, not on the widest line's box: the
    // 1.0-wide first line starts at -0.5 and the 0.5-wide second at -0.25.
    CHECK((translation_x(instances[0].world) - instances[0].size.x * 0.5f) == doctest::Approx(-0.5f));
    CHECK((translation_x(instances[2].world) - instances[2].size.x * 0.5f) == doctest::Approx(-0.25f));
}

TEST_CASE("a label with no font or no text draws nothing") {
    rhi::Device& device = null_device();
    auto font = make_font(make_atlas(device));

    // No font.
    {
        Scene scene;
        Node* node = scene.create_node("label");
        auto* label = node->add_component<TextLabel>();
        label->text = "AB";
        CHECK(label->empty());
        CHECK(label->measured_width() == doctest::Approx(0.0f));
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        CHECK(instances.empty());
    }

    // No text.
    {
        Scene scene;
        add_label(scene, font, "");
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        CHECK(instances.empty());
    }

    // A font that is not a `Font` is skipped, the way an unrecognised texture
    // skips a sprite.
    {
        Scene scene;
        Node* node = scene.create_node("label");
        auto* label = node->add_component<TextLabel>();
        label->font = make_atlas(device);
        label->text = "AB";
        std::vector<render::SpriteInstance> instances;
        render::extract_text(scene, instances);
        CHECK(instances.empty());
    }
}

TEST_CASE("the bound covers text and the arena walk matches the vector walk") {
    rhi::Device& device = null_device();
    Scene scene;
    auto font = make_font(make_atlas(device));
    add_label(scene, font, "AB");
    add_label(scene, font, "A B");

    // The bound counts every byte of every label, so it can never be short even
    // for a byte that draws nothing.
    const usize bound = render::sprite_instance_bound(scene);
    CHECK(bound >= 6);

    std::vector<render::SpriteInstance> expected;
    render::extract_text(scene, expected);
    REQUIRE(expected.size() == 4);

    // The arena walk writes the same values in the same order, so a caller that
    // sizes from the bound gets a byte-identical array.
    FrameArena arena(4096);
    std::vector<render::SpriteInstance> storage(bound);
    const usize used = render::extract_text_into(arena, scene, storage, 0);
    CHECK(used == expected.size());
    REQUIRE(used == expected.size());
    for (usize i = 0; i < used; ++i) {
        CHECK(storage[i] == expected[i]);
    }

    // The arena walk respects a short destination rather than overflowing it.
    std::vector<render::SpriteInstance> small(2);
    const usize clipped = render::extract_text_into(arena, scene, small, 0);
    CHECK(clipped == 2);
}

TEST_CASE("the arena render path includes text and the layer sort orders it") {
    rhi::Device& device = null_device();
    Scene scene;
    auto atlas = make_atlas(device);
    auto font = make_font(atlas);

    // A sprite under the text, so the layer sort has something to order against.
    Node* background = scene.create_node("background");
    auto* sprite = background->add_component<Sprite2D>();
    sprite->texture = atlas;
    sprite->size = Vec2{1.0f, 1.0f};
    sprite->layer = -1;

    Node* node = add_label(scene, font, "AB");
    node->get_component<TextLabel>()->layer = 5;

    renderer2d::Renderer2D renderer;
    REQUIRE(renderer.initialize(device).ok());

    std::vector<render::SpriteInstance> instances;
    renderer.extract(scene, instances);
    // One sprite plus one quad per inked glyph.
    REQUIRE(instances.size() == 3);
    CHECK(instances[0].sprite != nullptr);
    CHECK(instances[1].label != nullptr);
    CHECK(instances[2].label != nullptr);

    // The arena-backed render path produces the same instances, so text needs no
    // separate handling there.
    FrameArena arena(1 << 16);
    const usize drawn = renderer.render(device, scene, 1280, 720, arena, nullptr).value();
    CHECK(drawn == 3);
}

TEST_CASE("the text component is registered for reflection") {
    // Registration is what makes a label survive a scene save and appear in the
    // inspector. The type must be known to the registry once text types land.
    reflect::register_text_types();
    const auto* desc = reflect::Registry::instance().find(TextLabel::kTypeName);
    REQUIRE(desc != nullptr);

    // The font is a resource reference, so a saved label resolves it back
    // through the manager rather than storing a bare path.
    bool has_font = false;
    for (const auto& property : desc->properties) {
        if (property.name == "font") {
            has_font = true;
            CHECK(property.value_kind == reflect::ValueKind::ResourceRef);
        }
    }
    CHECK(has_font);

    // The line spacing is authored, so it is a property too: a dialogue box's
    // rows survive a scene file the way its text and size do.
    const reflect::Property* line_height = nullptr;
    for (const auto& property : desc->properties) {
        if (property.name == "line_height") {
            line_height = &property;
            CHECK(property.value_kind == reflect::ValueKind::Float);
        }
    }
    REQUIRE(line_height != nullptr);
    TextLabel label;
    REQUIRE(line_height->setter(&label, reflect::Value{2.5}));
    CHECK(label.line_height == doctest::Approx(2.5f));

    // The width limit is authored too, so a saved label keeps its truncation.
    const reflect::Property* max_width = nullptr;
    for (const auto& property : desc->properties) {
        if (property.name == "max_width") {
            max_width = &property;
            CHECK(property.value_kind == reflect::ValueKind::Float);
        }
    }
    REQUIRE(max_width != nullptr);
    REQUIRE(max_width->setter(&label, reflect::Value{4.0}));
    CHECK(label.max_width == doctest::Approx(4.0f));

    // The reveal count is authored too, so a saved dialogue keeps the prefix it
    // was showing.
    const reflect::Property* visible = nullptr;
    for (const auto& property : desc->properties) {
        if (property.name == "visible_characters") {
            visible = &property;
            CHECK(property.value_kind == reflect::ValueKind::Int);
        }
    }
    REQUIRE(visible != nullptr);
    REQUIRE(visible->setter(&label, reflect::Value{static_cast<i64>(3)}));
    CHECK(label.visible_characters == 3);
}
