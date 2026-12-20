// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/rhi/ShaderDialect.h"

#include <array>
#include <cstddef>

namespace fe::rhi {

ShaderDialect default_shader_dialect() noexcept {
#if defined(FE_PLATFORM_WEB) || defined(FE_PLATFORM_ANDROID) || defined(FE_PLATFORM_IOS)
    // WebGL2, Android's GLES3, and iOS's EAGL GLES3 context all speak GLSL ES
    // 3.00. The translation seam is the same one the web target uses.
    return ShaderDialect::Es;
#else
    return ShaderDialect::DesktopCore;
#endif
}

namespace {

constexpr std::string_view kEsVersion = "#version 300 es";

// A version directive is only recognised on its own line, ignoring leading
// whitespace. The engine's own shaders all start with one at the top of the
// string, but a source may carry a comment or a blank line above it, so the
// search walks lines rather than assuming the first bytes.
[[nodiscard]] bool is_version_directive(std::string_view line) noexcept {
    const std::size_t first = line.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return false;
    }
    line.remove_prefix(first);
    return line.starts_with("#version");
}

// Removes line and block comments so a `precision` written in prose is not
// mistaken for a declaration. Newlines are kept so line boundaries survive.
[[nodiscard]] std::string without_comments(std::string_view source) {
    std::string out;
    out.reserve(source.size());
    bool block = false;
    bool line = false;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const char c = source[i];
        if (block) {
            if (c == '*' && i + 1 < source.size() && source[i + 1] == '/') {
                block = false;
                ++i;
            } else if (c == '\n') {
                out.push_back(c);
            }
            continue;
        }
        if (line) {
            if (c == '\n') {
                line = false;
                out.push_back(c);
            }
            continue;
        }
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '/') {
            line = true;
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '*') {
            block = true;
            ++i;
            continue;
        }
        out.push_back(c);
    }
    return out;
}

// True when the fragment source already sets a default precision.
// GLSL ES accepts `precision highp float;`, `precision mediump float;`, and
// `precision lowp float;`; any of them satisfies the requirement, so the check
// looks for the declaration form rather than one specific qualifier. It matches
// a statement that *starts* with the `precision` token: a substring search
// would be satisfied by a comment or by an identifier such as `precision_scale`
// and then inject nothing, which is a hard compile error under GLSL ES.
[[nodiscard]] bool declares_precision(std::string_view source) {
    const std::string code = without_comments(source);
    std::size_t pos = 0;
    while (pos < code.size()) {
        std::size_t end = code.find('\n', pos);
        if (end == std::string::npos) {
            end = code.size();
        }
        std::string_view line(code.data() + pos, end - pos);
        const std::size_t first = line.find_first_not_of(" \t\r");
        if (first != std::string_view::npos) {
            line.remove_prefix(first);
            constexpr std::string_view kKeyword = "precision";
            if (line.starts_with(kKeyword) && line.size() > kKeyword.size() &&
                (line[kKeyword.size()] == ' ' || line[kKeyword.size()] == '\t') &&
                line.find(';') != std::string_view::npos) {
                return true;
            }
        }
        pos = end + 1;
    }
    return false;
}

// Appends `source` with every line that is a version directive rewritten to
// `#version 300 es`; a source with no directive is copied through and the
// directive is prepended instead. Returns true when a directive was found.
[[nodiscard]] bool rewrite_version(std::string& out, std::string_view source) {
    bool found = false;
    std::size_t line_start = 0;
    while (line_start <= source.size()) {
        std::size_t line_end = source.find('\n', line_start);
        const bool last = line_end == std::string_view::npos;
        if (last) {
            line_end = source.size();
        }
        const std::string_view line = source.substr(line_start, line_end - line_start);
        if (!found && is_version_directive(line)) {
            found = true;
            out.append(kEsVersion);
        } else {
            out.append(line);
        }
        if (!last) {
            out.push_back('\n');
            line_start = line_end + 1;
        } else {
            break;
        }
    }
    return found;
}

// The index of the newline that ends the first version directive line, or npos
// when the text carries no directive (or it is the last line, unterminated).
[[nodiscard]] std::size_t version_line_end(std::string_view text) noexcept {
    std::size_t line_start = 0;
    while (line_start <= text.size()) {
        std::size_t line_end = text.find('\n', line_start);
        const bool last = line_end == std::string_view::npos;
        if (last) {
            line_end = text.size();
        }
        if (is_version_directive(text.substr(line_start, line_end - line_start))) {
            return last ? std::string_view::npos : line_end;
        }
        if (last) {
            break;
        }
        line_start = line_end + 1;
    }
    return std::string_view::npos;
}

[[nodiscard]] std::string translate_to_es(ShaderStage stage, std::string_view source) {
    // GLSL ES (as ANGLE enforces it for WebGL2) requires the `#version`
    // directive on the *first* line: unlike desktop GLSL it does not accept a
    // blank line or leading indentation before it. The engine's own shaders are
    // raw string literals that begin with a newline, so a source that is left as
    // written translates to a version directive on line two and fails to compile
    // with a bare "must occur on the first line". Trim the leading whitespace
    // here, once, so the rewritten directive lands on line one.
    std::size_t first = source.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        first = source.size();
    }
    source = source.substr(first);

    std::string out;
    out.reserve(source.size() + 64);

    const bool had_version = rewrite_version(out, source);
    if (!had_version) {
        // No directive to replace: emit one so the result is a valid ES source,
        // then keep the body as it was.
        out = std::string(kEsVersion);
        out.push_back('\n');
        out.append(source);
    }

    if (stage == ShaderStage::Fragment && !declares_precision(source)) {
        // The default precision must follow the version directive and precede
        // any other declaration. A source may carry a comment above its version
        // line, so find that line rather than assuming it is the first one; a
        // single-line source (no newline) gets one appended first so the
        // directives stay on their own lines.
        std::size_t newline = version_line_end(out);
        if (newline == std::string_view::npos) {
            out.push_back('\n');
            newline = out.size() - 1;
        }
        out.insert(newline + 1, "precision highp float;\nprecision highp int;\n");
    }

    return out;
}

} // namespace

std::string translate_shader_source(ShaderDialect dialect, ShaderStage stage, std::string_view source) {
    switch (dialect) {
    case ShaderDialect::DesktopCore:
        // The identity, deliberately: the desktop path must hand the driver the
        // exact bytes it was given, so nothing above the seam can observe it.
        return std::string(source);
    case ShaderDialect::Es:
        return translate_to_es(stage, source);
    }
    return std::string(source);
}

} // namespace fe::rhi
