// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "AndroidWindow.h"

#include "fe/core/Log.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/input.h>
#include <android/keycodes.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

#include <cstring>
#include <string>
#include <utility>

#ifndef EGL_OPENGL_ES3_BIT
#define EGL_OPENGL_ES3_BIT EGL_OPENGL_ES3_BIT_KHR
#endif

namespace fe {
namespace {

// The engine's physical key identity, translated from Android's key codes. The
// mapping is explicit rather than arithmetic because Android's numeric values
// are an implementation detail and a future API level must not silently move a
// key.
[[nodiscard]] Key translate_android_key(i32 code) noexcept {
    switch (code) {
    case AKEYCODE_A:
        return Key::A;
    case AKEYCODE_B:
        return Key::B;
    case AKEYCODE_C:
        return Key::C;
    case AKEYCODE_D:
        return Key::D;
    case AKEYCODE_E:
        return Key::E;
    case AKEYCODE_F:
        return Key::F;
    case AKEYCODE_G:
        return Key::G;
    case AKEYCODE_H:
        return Key::H;
    case AKEYCODE_I:
        return Key::I;
    case AKEYCODE_J:
        return Key::J;
    case AKEYCODE_K:
        return Key::K;
    case AKEYCODE_L:
        return Key::L;
    case AKEYCODE_M:
        return Key::M;
    case AKEYCODE_N:
        return Key::N;
    case AKEYCODE_O:
        return Key::O;
    case AKEYCODE_P:
        return Key::P;
    case AKEYCODE_Q:
        return Key::Q;
    case AKEYCODE_R:
        return Key::R;
    case AKEYCODE_S:
        return Key::S;
    case AKEYCODE_T:
        return Key::T;
    case AKEYCODE_U:
        return Key::U;
    case AKEYCODE_V:
        return Key::V;
    case AKEYCODE_W:
        return Key::W;
    case AKEYCODE_X:
        return Key::X;
    case AKEYCODE_Y:
        return Key::Y;
    case AKEYCODE_Z:
        return Key::Z;
    case AKEYCODE_0:
        return Key::Num0;
    case AKEYCODE_1:
        return Key::Num1;
    case AKEYCODE_2:
        return Key::Num2;
    case AKEYCODE_3:
        return Key::Num3;
    case AKEYCODE_4:
        return Key::Num4;
    case AKEYCODE_5:
        return Key::Num5;
    case AKEYCODE_6:
        return Key::Num6;
    case AKEYCODE_7:
        return Key::Num7;
    case AKEYCODE_8:
        return Key::Num8;
    case AKEYCODE_9:
        return Key::Num9;
    case AKEYCODE_ESCAPE:
        return Key::Escape;
    case AKEYCODE_ENTER:
        return Key::Enter;
    case AKEYCODE_TAB:
        return Key::Tab;
    case AKEYCODE_DEL:
        return Key::Backspace;
    case AKEYCODE_INSERT:
        return Key::Insert;
    case AKEYCODE_FORWARD_DEL:
        return Key::Delete;
    case AKEYCODE_DPAD_RIGHT:
        return Key::Right;
    case AKEYCODE_DPAD_LEFT:
        return Key::Left;
    case AKEYCODE_DPAD_DOWN:
        return Key::Down;
    case AKEYCODE_DPAD_UP:
        return Key::Up;
    case AKEYCODE_PAGE_UP:
        return Key::PageUp;
    case AKEYCODE_PAGE_DOWN:
        return Key::PageDown;
    case AKEYCODE_MOVE_HOME:
        return Key::Home;
    case AKEYCODE_MOVE_END:
        return Key::End;
    case AKEYCODE_SPACE:
        return Key::Space;
    case AKEYCODE_MINUS:
        return Key::Minus;
    case AKEYCODE_EQUALS:
        return Key::Equal;
    case AKEYCODE_LEFT_BRACKET:
        return Key::LeftBracket;
    case AKEYCODE_RIGHT_BRACKET:
        return Key::RightBracket;
    case AKEYCODE_BACKSLASH:
        return Key::Backslash;
    case AKEYCODE_SEMICOLON:
        return Key::Semicolon;
    case AKEYCODE_APOSTROPHE:
        return Key::Apostrophe;
    case AKEYCODE_COMMA:
        return Key::Comma;
    case AKEYCODE_PERIOD:
        return Key::Period;
    case AKEYCODE_SLASH:
        return Key::Slash;
    case AKEYCODE_GRAVE:
        return Key::Grave;
    case AKEYCODE_F1:
        return Key::F1;
    case AKEYCODE_F2:
        return Key::F2;
    case AKEYCODE_F3:
        return Key::F3;
    case AKEYCODE_F4:
        return Key::F4;
    case AKEYCODE_F5:
        return Key::F5;
    case AKEYCODE_F6:
        return Key::F6;
    case AKEYCODE_F7:
        return Key::F7;
    case AKEYCODE_F8:
        return Key::F8;
    case AKEYCODE_F9:
        return Key::F9;
    case AKEYCODE_F10:
        return Key::F10;
    case AKEYCODE_F11:
        return Key::F11;
    case AKEYCODE_F12:
        return Key::F12;
    case AKEYCODE_SHIFT_LEFT:
        return Key::LeftShift;
    case AKEYCODE_SHIFT_RIGHT:
        return Key::RightShift;
    case AKEYCODE_CTRL_LEFT:
        return Key::LeftControl;
    case AKEYCODE_CTRL_RIGHT:
        return Key::RightControl;
    case AKEYCODE_ALT_LEFT:
        return Key::LeftAlt;
    case AKEYCODE_ALT_RIGHT:
        return Key::RightAlt;
    default:
        return Key::Unknown;
    }
}

} // namespace

AndroidWindow::AndroidWindow() : Window("android") {}

AndroidWindow::~AndroidWindow() {
    shutdown_egl();
    if (app_ != nullptr) {
        app_->userData = nullptr;
        app_->onAppCmd = nullptr;
        app_->onInputEvent = nullptr;
    }
}

Result<std::unique_ptr<Window>> AndroidWindow::create(const WindowDesc& desc) {
    auto* app = static_cast<android_app*>(desc.platform_handle);
    if (app == nullptr) {
        return Error("android window: no android_app handle was passed in WindowDesc::platform_handle");
    }
    if (app->window == nullptr) {
        return Error("android window: the native activity has no ANativeWindow yet; "
                     "pump APP_CMD_INIT_WINDOW before creating the engine");
    }

    auto window = std::unique_ptr<AndroidWindow>(new AndroidWindow());
    window->app_ = app;
    window->width_ = desc.width;
    window->height_ = desc.height;
    window->vsync_ = desc.vsync;
    app->userData = window.get();
    app->onAppCmd = &AndroidWindow::app_cmd_callback;
    app->onInputEvent = &AndroidWindow::input_event_callback;

    if (Error error = window->init_egl(); error) {
        app->userData = nullptr;
        app->onAppCmd = nullptr;
        app->onInputEvent = nullptr;
        return error;
    }
    window->set_native_handle(app);
    return std::unique_ptr<Window>(std::move(window));
}

Error AndroidWindow::init_egl() {
    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display_ == EGL_NO_DISPLAY) {
        return Error("android window: eglGetDisplay failed");
    }
    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(display_, &major, &minor) != EGL_TRUE) {
        return Error("android window: eglInitialize failed (" + std::to_string(eglGetError()) + ")");
    }
    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        return Error("android window: eglBindAPI(EGL_OPENGL_ES_API) failed");
    }

    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE,
        EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE,
        EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE,
        8,
        EGL_GREEN_SIZE,
        8,
        EGL_BLUE_SIZE,
        8,
        EGL_ALPHA_SIZE,
        0,
        EGL_DEPTH_SIZE,
        24,
        EGL_STENCIL_SIZE,
        0,
        EGL_NONE,
    };
    EGLConfig config = nullptr;
    EGLint config_count = 0;
    if (eglChooseConfig(display_, config_attributes, &config, 1, &config_count) != EGL_TRUE || config_count == 0) {
        return Error("android window: no EGL config supports an OpenGL ES 3 window surface");
    }
    config_ = config;

    surface_ = eglCreateWindowSurface(display_, config, app_->window, nullptr);
    if (surface_ == EGL_NO_SURFACE) {
        return Error("android window: eglCreateWindowSurface failed (" + std::to_string(eglGetError()) + ")");
    }

    const EGLint context_attributes[] = {
        EGL_CONTEXT_CLIENT_VERSION,
        3,
        EGL_NONE,
    };
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, context_attributes);
    if (context_ == EGL_NO_CONTEXT) {
        return Error("android window: eglCreateContext(ES3) failed (" + std::to_string(eglGetError()) + ")");
    }
    if (eglMakeCurrent(display_, surface_, surface_, context_) != EGL_TRUE) {
        return Error("android window: eglMakeCurrent failed (" + std::to_string(eglGetError()) + ")");
    }
    eglSwapInterval(display_, vsync_ ? 1 : 0);
    update_size();
    suspended_ = false;
    FE_LOG_INFO("android window: EGL %d.%d, %ux%u", static_cast<int>(major), static_cast<int>(minor),
                static_cast<unsigned>(width_), static_cast<unsigned>(height_));
    return Error::none();
}

void AndroidWindow::create_surface() {
    if (app_ == nullptr || app_->window == nullptr || display_ == EGL_NO_DISPLAY || config_ == nullptr ||
        context_ == EGL_NO_CONTEXT || surface_ != EGL_NO_SURFACE) {
        return;
    }
    surface_ = eglCreateWindowSurface(display_, static_cast<EGLConfig>(config_), app_->window, nullptr);
    if (surface_ == EGL_NO_SURFACE) {
        FE_LOG_WARN("android window: could not recreate the EGL surface (%d)", static_cast<int>(eglGetError()));
        return;
    }
    if (eglMakeCurrent(display_, surface_, surface_, context_) != EGL_TRUE) {
        FE_LOG_WARN("android window: eglMakeCurrent after resume failed (%d)", static_cast<int>(eglGetError()));
        eglDestroySurface(display_, surface_);
        surface_ = EGL_NO_SURFACE;
        return;
    }
    eglSwapInterval(display_, vsync_ ? 1 : 0);
    update_size();
    suspended_ = false;
}

void AndroidWindow::destroy_surface() {
    if (display_ == EGL_NO_DISPLAY) {
        return;
    }
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surface_ != EGL_NO_SURFACE) {
        eglDestroySurface(display_, surface_);
        surface_ = EGL_NO_SURFACE;
    }
}

void AndroidWindow::shutdown_egl() {
    if (display_ == EGL_NO_DISPLAY) {
        return;
    }
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context_ != EGL_NO_CONTEXT) {
        eglDestroyContext(display_, context_);
        context_ = EGL_NO_CONTEXT;
    }
    if (surface_ != EGL_NO_SURFACE) {
        eglDestroySurface(display_, surface_);
        surface_ = EGL_NO_SURFACE;
    }
    eglTerminate(display_);
    display_ = EGL_NO_DISPLAY;
    config_ = nullptr;
}

void AndroidWindow::update_size() {
    if (app_ == nullptr || app_->window == nullptr) {
        return;
    }
    const int width = ANativeWindow_getWidth(app_->window);
    const int height = ANativeWindow_getHeight(app_->window);
    if (width > 0 && height > 0) {
        width_ = static_cast<u32>(width);
        height_ = static_cast<u32>(height);
    }
}

void AndroidWindow::poll_events() {
    if (app_ == nullptr) {
        return;
    }
    while (true) {
        int events = 0;
        android_poll_source* source = nullptr;
        const int result = ALooper_pollOnce(0, nullptr, &events, reinterpret_cast<void**>(&source));
        if (result == ALOOPER_POLL_TIMEOUT || result == ALOOPER_POLL_ERROR) {
            break;
        }
        if (source != nullptr) {
            source->process(app_, source);
        }
        if (app_->destroyRequested != 0) {
            close_requested_ = true;
            break;
        }
    }
}

void AndroidWindow::swap_buffers() {
    if (display_ == EGL_NO_DISPLAY || surface_ == EGL_NO_SURFACE) {
        return;
    }
    if (eglSwapBuffers(display_, surface_) != EGL_TRUE) {
        // A surface that went away between the frame and the present is a
        // suspend, not a render error: stop presenting and wait for the next
        // APP_CMD_INIT_WINDOW to build a fresh one.
        FE_LOG_WARN("android window: eglSwapBuffers failed (%d); suspending", static_cast<int>(eglGetError()));
        destroy_surface();
        suspended_ = true;
        input().release_all();
    }
}

bool AndroidWindow::should_close() const {
    return close_requested_ || (app_ != nullptr && app_->destroyRequested != 0);
}

void AndroidWindow::request_close() {
    close_requested_ = true;
    if (app_ != nullptr && app_->activity != nullptr) {
        ANativeActivity_finish(app_->activity);
    }
}

u32 AndroidWindow::width() const noexcept {
    return width_;
}

u32 AndroidWindow::height() const noexcept {
    return height_;
}

u32 AndroidWindow::framebuffer_width() const noexcept {
    return width_;
}

u32 AndroidWindow::framebuffer_height() const noexcept {
    return height_;
}

void AndroidWindow::set_title(const std::string& title) {
    (void)title;
}

void AndroidWindow::set_vsync(bool enabled) {
    vsync_ = enabled;
    if (display_ != EGL_NO_DISPLAY) {
        eglSwapInterval(display_, enabled ? 1 : 0);
    }
}

Result<void> AndroidWindow::set_cursor_mode(CursorMode mode) {
    (void)mode;
    return Error("android window: a touch screen has no pointer to hide or capture");
}

Result<void> AndroidWindow::set_fullscreen(bool fullscreen) {
    (void)fullscreen;
    return Error("android window: fullscreen is controlled by the activity's theme");
}

void* AndroidWindow::get_proc_address(const char* name) const {
    // The device links GLES3 directly on Android and does not load through this,
    // but the interface is still honoured for a caller that asks. EGL's resolver
    // returns a function pointer; memcpy into a void* avoids a function-to-object
    // pointer cast, which is conditionally supported and warns under -Wpedantic.
    const auto function = eglGetProcAddress(name);
    void* result = nullptr;
    static_assert(sizeof(result) == sizeof(function), "EGL and object pointers must have the same representation");
    std::memcpy(&result, &function, sizeof(result));
    return result;
}

void AndroidWindow::handle_app_cmd(i32 cmd) {
    switch (cmd) {
    case APP_CMD_INIT_WINDOW:
        if (app_ != nullptr && app_->window != nullptr) {
            create_surface();
        }
        break;
    case APP_CMD_TERM_WINDOW:
        destroy_surface();
        suspended_ = true;
        input().release_all();
        break;
    case APP_CMD_GAINED_FOCUS:
    case APP_CMD_RESUME:
    case APP_CMD_START:
        // A resume does not bring the surface back by itself: INIT_WINDOW does
        // that, so remain suspended until it arrives.
        suspended_ = surface_ == EGL_NO_SURFACE;
        break;
    case APP_CMD_LOST_FOCUS:
    case APP_CMD_PAUSE:
    case APP_CMD_STOP:
        suspended_ = true;
        input().release_all();
        break;
    case APP_CMD_WINDOW_RESIZED:
    case APP_CMD_CONFIG_CHANGED:
        update_size();
        break;
    case APP_CMD_DESTROY:
        close_requested_ = true;
        break;
    default:
        break;
    }
}

void AndroidWindow::feed_touch(AInputEvent* event, usize index, TouchPhase phase) {
    const f32 x = AMotionEvent_getX(event, index);
    const f32 y = AMotionEvent_getY(event, index);
    const i32 id = AMotionEvent_getPointerId(event, index);
    input().on_touch(phase, static_cast<u32>(id), x, y);
}

i32 AndroidWindow::handle_input_event(AInputEvent* event) {
    if (event == nullptr) {
        return 0;
    }
    switch (AInputEvent_getType(event)) {
    case AINPUT_EVENT_TYPE_MOTION: {
        const i32 action = AMotionEvent_getAction(event);
        const i32 masked = action & AMOTION_EVENT_ACTION_MASK;
        const usize index = static_cast<usize>((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >>
                                               AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
        switch (masked) {
        case AMOTION_EVENT_ACTION_DOWN:
        case AMOTION_EVENT_ACTION_POINTER_DOWN:
            feed_touch(event, index, TouchPhase::Began);
            return 1;
        case AMOTION_EVENT_ACTION_MOVE: {
            const usize count = AMotionEvent_getPointerCount(event);
            for (usize i = 0; i < count; ++i) {
                feed_touch(event, i, TouchPhase::Moved);
            }
            return 1;
        }
        case AMOTION_EVENT_ACTION_UP:
        case AMOTION_EVENT_ACTION_POINTER_UP:
            feed_touch(event, index, TouchPhase::Ended);
            return 1;
        case AMOTION_EVENT_ACTION_CANCEL: {
            const usize count = AMotionEvent_getPointerCount(event);
            for (usize i = 0; i < count; ++i) {
                feed_touch(event, i, TouchPhase::Ended);
            }
            return 1;
        }
        default:
            return 0;
        }
    }
    case AINPUT_EVENT_TYPE_KEY: {
        const i32 action = AKeyEvent_getAction(event);
        if (action != AKEY_EVENT_ACTION_DOWN && action != AKEY_EVENT_ACTION_UP) {
            return 0;
        }
        const Key key = translate_android_key(AKeyEvent_getKeyCode(event));
        if (key == Key::Unknown) {
            return 0;
        }
        input().on_key(key, action == AKEY_EVENT_ACTION_DOWN);
        return 1;
    }
    default:
        return 0;
    }
}

void AndroidWindow::app_cmd_callback(android_app* app, i32 cmd) {
    auto* window = static_cast<AndroidWindow*>(app->userData);
    if (window != nullptr) {
        window->handle_app_cmd(cmd);
    }
}

i32 AndroidWindow::input_event_callback(android_app* app, AInputEvent* event) {
    auto* window = static_cast<AndroidWindow*>(app->userData);
    return window != nullptr ? window->handle_input_event(event) : 0;
}

} // namespace fe
