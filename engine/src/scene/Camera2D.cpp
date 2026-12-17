// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/scene/Camera2D.h"

#include "fe/core/Assert.h"
#include "fe/scene/Node.h"

#include <algorithm>
#include <cmath>

namespace fe {

namespace {

f32 clamp_zoom(f32 value, f32 min_zoom, f32 max_zoom) noexcept {
    if (min_zoom > 0.0f) {
        value = std::max(value, min_zoom);
    }
    if (max_zoom > 0.0f) {
        value = std::min(value, max_zoom);
    }
    return value;
}

// Keeps a half-extent-wide visible span inside [min, min + size]. A span wider
// than the bounds cannot fit at all, so it is centred on them rather than
// pinned to one edge, which would show everything on one side.
f32 clamp_to_bounds(f32 centre, f32 half_extent, f32 min, f32 size) noexcept {
    const f32 lower = min + half_extent;
    const f32 upper = min + size - half_extent;
    if (lower > upper) {
        return min + size * 0.5f;
    }
    return std::clamp(centre, lower, upper);
}

} // namespace

f32 Camera2D::clamped_zoom() const noexcept {
    return clamp_zoom(zoom, min_zoom, max_zoom);
}

void Camera2D::set_zoom(f32 value) noexcept {
    zoom = clamp_zoom(value, min_zoom, max_zoom);
}

void Camera2D::add_trauma(f32 amount) noexcept {
    shake_trauma = std::clamp(shake_trauma + amount, 0.0f, 1.0f);
}

void Camera2D::decay_shake(f32 delta_seconds) noexcept {
    if (delta_seconds <= 0.0f) {
        return;
    }
    shake_trauma = std::max(0.0f, shake_trauma - shake_decay * delta_seconds);
}

Vec2 Camera2D::shake_offset() const noexcept {
    if (shake_trauma <= 0.0f) {
        return Vec2{};
    }
    // The square of the trauma is the envelope: full trauma shakes hardest and
    // the offset falls away faster than the trauma itself, so a kick starts
    // sharp and tails off. The trauma doubles as the phase, which makes the
    // offset deterministic - the same trauma twice gives the same offset - and
    // the two axes run out of phase, so the view travels a curve rather than a
    // diagonal line.
    const f32 envelope = shake_trauma * shake_trauma;
    return Vec2{shake_magnitude * envelope * std::sin(shake_trauma * 47.0f),
                shake_magnitude * envelope * std::cos(shake_trauma * 59.0f)};
}

Mat4 Camera2D::view_projection(u32 viewport_width, u32 viewport_height) const noexcept {
    FE_CHECK(viewport_width > 0 && viewport_height > 0);

    // Clamp the authored zoom before the fit, so the limits describe the zoom a
    // game asked for rather than a viewport-dependent scale. A camera with no
    // limits returns `zoom` unchanged, and a non-positive zoom is still a
    // programming error rather than a silently collapsed view.
    const f32 requested_zoom = clamped_zoom();
    FE_CHECK(requested_zoom > 0.0f);

    // Centre the visible box on the owning node's world position. The camera
    // node's own scale does not change the visible extent; only `zoom` does,
    // which keeps camera behaviour predictable when a parent scales.
    const Vec3 centre = node() != nullptr ? transform_point(node()->world_matrix(), Vec3{}) : Vec3{};

    // With a reference box set, the box is scaled uniformly to fit the viewport
    // and the scale is folded into the zoom, so the projection below is
    // unchanged and one formula covers both modes. `zoom` multiplies the fit,
    // which keeps it meaningful as a zoom-in on top of the fit rather than a
    // second, conflicting scale.
    f32 effective_zoom = requested_zoom;
    if (reference_width > 0.0f && reference_height > 0.0f) {
        const f32 fit = std::min(static_cast<f32>(viewport_width) / reference_width,
                                 static_cast<f32>(viewport_height) / reference_height);
        effective_zoom = requested_zoom * fit;
    }

    const f32 half_width = static_cast<f32>(viewport_width) * 0.5f / effective_zoom;
    const f32 half_height = static_cast<f32>(viewport_height) * 0.5f / effective_zoom;

    // Snap the centre to the pixel grid when asked. One pixel is
    // 1 / effective_zoom world units, so rounding the centre to a multiple of
    // that makes the view translation a whole number of pixels and every texel
    // sample stable from frame to frame. The zoom and the projection are
    // untouched, so only the translation moves.
    Vec3 snapped = centre;
    if (snap_to_pixel) {
        const f32 pixel = 1.0f / effective_zoom;
        snapped.x = std::round(centre.x / pixel) * pixel;
        snapped.y = std::round(centre.y / pixel) * pixel;
    }

    // The shake moves the view, never the node: the offset is added to the
    // centre the view is built around, so nothing parented to the camera moves
    // with it. It is applied after the pixel snap, because a shake is meant to
    // be seen as motion rather than rounded away.
    const Vec2 shake = shake_offset();

    // Keep the whole visible box inside the authored bounds. This is applied
    // last so the clamp wins over both the snap and the shake at an edge: a
    // view that is half a pixel outside the level would still show the void.
    Vec2 view_centre{snapped.x + shake.x, snapped.y + shake.y};
    if (bounds_size.x > 0.0f && bounds_size.y > 0.0f) {
        view_centre.x = clamp_to_bounds(view_centre.x, half_width, bounds_min.x, bounds_size.x);
        view_centre.y = clamp_to_bounds(view_centre.y, half_height, bounds_min.y, bounds_size.y);
    }

    const Mat4 view = Mat4::translation(Vec3{-view_centre.x, -view_centre.y, 0.0f});
    const Mat4 projection = Mat4::orthographic(-half_width, half_width, -half_height, half_height, -1.0f, 1.0f);
    return projection * view;
}

} // namespace fe
