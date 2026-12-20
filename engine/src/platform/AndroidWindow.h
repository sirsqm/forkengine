// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/platform/Window.h"

#include <memory>

struct android_app;
struct AInputEvent;

namespace fe {

// The Android window backend: a native activity with an EGL OpenGL ES 3
// surface, touch and key events from the activity's input queue, and the
// suspend/resume lifecycle Android delivers as app commands.
//
// A phone has no OS window and no GLFW, so this backend stands in for the
// desktop one on Android. It is a Window like any other — same interface, same
// frame-loop contract — with the two differences that matter:
//
//   * it owns an EGL window surface and a GLES3 context, so `has_context()` is
//     true and the runtime creates a device for it;
//   * its surface is an `ANativeWindow` supplied by the native activity, and its
//     input arrives as `AInputEvent`s rather than a poll, so `poll_events()`
//     drains the activity's event queue and translates what it finds.
//
// The player's `android_main` creates the native activity glue's `android_app`
// and passes it through `WindowDesc::platform_handle`; the backend records it as
// the event queue's user data. See docs/adr/0105-android-window-backend.md.
class AndroidWindow final : public Window {
public:
    // Creates the EGL display, config, surface, and context for the native
    // window in `desc.platform_handle`. Returns an Error when the handle is not
    // an `android_app*`, the activity has no native window yet, or EGL could not
    // make a GLES3 context current.
    [[nodiscard]] static Result<std::unique_ptr<Window>> create(const WindowDesc& desc);

    ~AndroidWindow() override;

    AndroidWindow(const AndroidWindow&) = delete;
    AndroidWindow& operator=(const AndroidWindow&) = delete;

    // Drains the native activity's event queue without blocking. The activity
    // glue queues lifecycle commands and input events here; each is translated
    // into InputState or into a surface/lifecycle change.
    void poll_events() override;

    void swap_buffers() override;

    [[nodiscard]] bool should_close() const override;
    void request_close() override;

    // True while the activity has no surface (backgrounded, or between
    // APP_CMD_TERM_WINDOW and the next APP_CMD_INIT_WINDOW). The application
    // skips simulation and drawing in that span.
    [[nodiscard]] bool suspended() const noexcept override { return suspended_; }

    [[nodiscard]] u32 width() const noexcept override;
    [[nodiscard]] u32 height() const noexcept override;
    [[nodiscard]] u32 framebuffer_width() const noexcept override;
    [[nodiscard]] u32 framebuffer_height() const noexcept override;

    // Android has no title bar on a fullscreen native activity.
    void set_title(const std::string& title) override;

    void set_vsync(bool enabled) override;

    // A native activity has no pointer to hide or capture; the default
    // rejection is the honest answer.
    [[nodiscard]] Result<void> set_cursor_mode(CursorMode mode) override;
    [[nodiscard]] Result<void> set_fullscreen(bool fullscreen) override;

    [[nodiscard]] void* get_proc_address(const char* name) const override;

    [[nodiscard]] bool has_context() const noexcept override { return true; }

private:
    AndroidWindow();

    [[nodiscard]] Error init_egl();
    void create_surface();
    void destroy_surface();
    void shutdown_egl();
    void update_size();

    void handle_app_cmd(i32 cmd);
    [[nodiscard]] i32 handle_input_event(AInputEvent* event);
    void feed_touch(AInputEvent* event, usize index, TouchPhase phase);

    static void app_cmd_callback(android_app* app, i32 cmd);
    static i32 input_event_callback(android_app* app, AInputEvent* event);

    android_app* app_ = nullptr;
    void* display_ = nullptr;
    void* surface_ = nullptr;
    void* context_ = nullptr;
    void* config_ = nullptr;
    u32 width_ = 0;
    u32 height_ = 0;
    bool suspended_ = true;
    bool close_requested_ = false;
    bool vsync_ = true;
};

} // namespace fe
