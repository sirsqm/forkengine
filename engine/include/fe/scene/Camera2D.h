// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/core/Math.h"
#include "fe/core/Types.h"
#include "fe/scene/Component.h"

namespace fe {

// A 2D camera. Attach to a node; the node's world position becomes the camera
// centre, and its Z rotation rotates the view.
//
// The camera does not own a viewport or a framebuffer. It computes a
// view-projection matrix for a given viewport size, which is what lets the same
// camera drive the game window and an editor viewport of a different size.
class Camera2D final : public Component {
public:
    static constexpr const char* kTypeName = "Camera2D";

    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }

    // World units per pixel. 1.0 shows one world unit per pixel at the
    // viewport's reference resolution.
    f32 zoom = 1.0f;

    // Optional limits on `zoom`. Zero (the default) leaves that bound unset, so
    // an existing camera stays unbounded and keeps its authored zoom. When a
    // limit is set, a request outside it is clamped to the nearest bound, which
    // stops a pinch or a script from collapsing or inverting the view.
    f32 min_zoom = 0.0f;
    f32 max_zoom = 0.0f;

    // Sets `zoom`, clamped to the configured limits. Prefer this over assigning
    // `zoom` when the limits are in use.
    void set_zoom(f32 value) noexcept;

    // `zoom` after applying the configured limits. view_projection() uses this,
    // so even a direct write to `zoom` cannot collapse or invert the view.
    [[nodiscard]] f32 clamped_zoom() const noexcept;

    // The world-space box the camera fits into the viewport. When both are
    // greater than zero the box is scaled uniformly -- so nothing stretches --
    // until it fits, and whatever the viewport's aspect shows around it is
    // revealed. The whole box is therefore visible at any window size.
    //
    // A game sets these to its designed play area. Without them a camera shows
    // exactly viewport_size / zoom world units, so a window smaller than the
    // design crops the design's edges: a 1536x960 field in a 1280x577 browser
    // canvas loses everything outside y in [-288, 288]. Zero, the default,
    // disables the fit and leaves `zoom` alone. `zoom` still applies as a
    // multiplier on the fitted scale.
    f32 reference_width = 0.0f;
    f32 reference_height = 0.0f;

    // World-space rectangle the camera's visible box is kept inside. When both
    // `bounds_size` components are greater than zero, the view translation is
    // clamped so the visible box does not leave the rectangle, which stops a
    // follower at a level's edge from showing the empty space beyond it. A
    // visible box larger than the bounds is centred on them instead, because it
    // cannot fit. Zero, the default, disables the clamp and leaves the view
    // untouched.
    Vec2 bounds_min;
    Vec2 bounds_size;

    // Background colour the renderer clears to when this is the active camera.
    f32 clear_r = 0.10f;
    f32 clear_g = 0.10f;
    f32 clear_b = 0.12f;
    f32 clear_a = 1.0f;

    // When several cameras exist, the renderer uses the first primary one.
    bool primary = true;

    // Round the view translation to whole pixels at the target viewport. A camera
    // that follows a body moving by fractional world units samples every texel
    // from a slightly different offset each frame, so pixel art shimmers and
    // thin lines crawl. With this set the visible box's origin lands on the pixel
    // grid, and a still scene is drawn from the same samples every frame. Off by
    // default, because snapping changes the matrix and a smooth-scrolling game
    // wants the sub-pixel position.
    bool snap_to_pixel = false;

    // --- Screen shake ------------------------------------------------------
    // A kick the camera can take without moving its node: an impact adds
    // trauma, the trauma bleeds off over time, and view_projection() offsets the
    // view by an amount that shrinks with what is left. Because only the view is
    // offset, the node's transform - and anything parented to it - is untouched,
    // so a shake does not leak into other systems or fight Camera2DFollow.

    // The view offset in world units at full trauma. Zero (the default) disables
    // the shake and leaves every existing camera's matrix exactly as it was.
    f32 shake_magnitude = 0.0f;

    // Trauma lost per second. The offset scales with the square of the trauma,
    // so a shake starts hard and tails off. Zero (the default) never bleeds off.
    f32 shake_decay = 0.0f;

    // The remaining trauma, in [0, 1]. Set it directly, or kick the camera with
    // add_trauma().
    f32 shake_trauma = 0.0f;

    // Adds `amount` to the remaining trauma, clamped to [0, 1].
    void add_trauma(f32 amount) noexcept;

    // Bleeds the trauma off by `shake_decay * delta_seconds`, never below zero.
    void decay_shake(f32 delta_seconds) noexcept;

    // The world-space offset the current trauma adds to the view. A pure
    // function of the trauma, so the same trauma always yields the same offset,
    // and exactly zero when the trauma is exhausted.
    [[nodiscard]] Vec2 shake_offset() const noexcept;

    // Builds the view-projection matrix for a viewport of the given pixel size.
    // The visible world box is centred on the owning node's world position and
    // spans viewport_size / zoom world units, or, when reference_width and
    // reference_height are set, the reference box scaled to fit the viewport.
    [[nodiscard]] Mat4 view_projection(u32 viewport_width, u32 viewport_height) const noexcept;
};

} // namespace fe
