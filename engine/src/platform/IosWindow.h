// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/platform/Window.h"

#include <memory>

namespace fe {

// The iOS window backend: a UIView with a CAEAGLLayer, an EAGL OpenGL ES 3
// context, and UIKit touch and lifecycle callbacks.
//
// iOS has no OS window and no GLFW. A game renders into a layer-backed view the
// backend creates inside the root view the host passes in
// `WindowDesc::platform_handle`. The backend owns the EAGL context and the
// framebuffer the layer draws into; `default_framebuffer()` returns that
// framebuffer, which is why the device asks the window for it instead of
// assuming zero.
//
// The host reports lifecycle transitions through `set_suspended()`: a suspended
// app has no drawable, so the application skips simulation and drawing until it
// resumes. The player's UIApplicationDelegate calls it from
// applicationWillResignActive / applicationDidBecomeActive. See
// docs/adr/0114-ios-window-backend.md.
class IosWindow final : public Window {
public:
    // Creates the GL view inside `desc.platform_handle` (a `UIView*`), an
    // EAGLContext with the GLES3 API, and the layer's color and depth buffers.
    // Returns an Error when the handle is not a view or the context or
    // framebuffer cannot be created.
    [[nodiscard]] static Result<std::unique_ptr<Window>> create(const WindowDesc& desc);

    ~IosWindow() override;

    IosWindow(const IosWindow&) = delete;
    IosWindow& operator=(const IosWindow&) = delete;

    void poll_events() override;
    void swap_buffers() override;

    [[nodiscard]] bool should_close() const override;
    void request_close() override;

    [[nodiscard]] bool suspended() const noexcept override { return suspended_; }
    void set_suspended(bool suspended) noexcept override;

    [[nodiscard]] unsigned int default_framebuffer() const noexcept override { return framebuffer_; }

    [[nodiscard]] u32 width() const noexcept override;
    [[nodiscard]] u32 height() const noexcept override;
    [[nodiscard]] u32 framebuffer_width() const noexcept override;
    [[nodiscard]] u32 framebuffer_height() const noexcept override;

    void set_title(const std::string& title) override;
    void set_vsync(bool enabled) override;

    [[nodiscard]] Result<void> set_cursor_mode(CursorMode mode) override;
    [[nodiscard]] Result<void> set_fullscreen(bool fullscreen) override;

    [[nodiscard]] void* get_proc_address(const char* name) const override;

    [[nodiscard]] bool has_context() const noexcept override { return true; }

    // --- Called by the Objective-C++ view ---------------------------------
    // These are public because the view's Objective-C methods are free
    // functions from C++'s point of view; the class itself is internal to the
    // platform module, so this is not part of the engine's API.
    void on_touch(TouchPhase phase, u32 id, f32 x, f32 y);
    void on_layout();
    void on_close();

private:
    IosWindow();

    [[nodiscard]] bool create_buffers();
    void destroy_buffers();
    void present();

    void* context_ = nullptr; // EAGLContext*
    void* layer_ = nullptr;   // CAEAGLLayer*
    void* view_ = nullptr;    // ForkEngineView*
    unsigned int framebuffer_ = 0;
    unsigned int color_renderbuffer_ = 0;
    unsigned int depth_renderbuffer_ = 0;
    u32 width_ = 0;
    u32 height_ = 0;
    bool suspended_ = false;
    bool close_requested_ = false;
};

} // namespace fe
