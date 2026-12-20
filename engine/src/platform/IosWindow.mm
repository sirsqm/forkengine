// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "IosWindow.h"

#include "fe/core/Log.h"

#import <QuartzCore/CAEAGLLayer.h>
#import <UIKit/UIKit.h>
#include <OpenGLES/EAGL.h>
#include <OpenGLES/ES3/gl.h>

#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <utility>

// The view the engine renders into. It is layer-backed by a CAEAGLLayer and
// forwards touches to the backend. The owner is a plain C++ pointer because the
// backend outlives every event the view can deliver: the view is removed in the
// backend's destructor.
@interface ForkEngineView : UIView {
  @public
    fe::IosWindow* owner;
}
@end

@implementation ForkEngineView

+ (Class)layerClass {
    return [CAEAGLLayer class];
}

- (void)forwardTouch:(UITouch*)touch phase:(fe::TouchPhase)phase {
    if (owner == nullptr) {
        return;
    }
    const CGPoint point = [touch locationInView:self];
    const CGFloat scale = self.contentScaleFactor;
    owner->on_touch(phase, static_cast<fe::u32>(reinterpret_cast<uintptr_t>(touch)),
                    static_cast<fe::f32>(point.x * scale), static_cast<fe::f32>(point.y * scale));
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    for (UITouch* touch in touches) {
        [self forwardTouch:touch phase:fe::TouchPhase::Began];
    }
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    for (UITouch* touch in touches) {
        [self forwardTouch:touch phase:fe::TouchPhase::Moved];
    }
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    for (UITouch* touch in touches) {
        [self forwardTouch:touch phase:fe::TouchPhase::Ended];
    }
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
    (void)event;
    for (UITouch* touch in touches) {
        [self forwardTouch:touch phase:fe::TouchPhase::Ended];
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    if (owner != nullptr) {
        owner->on_layout();
    }
}

@end

namespace fe {

IosWindow::IosWindow() : Window("ios") {}

IosWindow::~IosWindow() {
    destroy_buffers();
    if (context_ != nullptr) {
        [EAGLContext setCurrentContext:nil];
        [(EAGLContext*)context_ release];
        context_ = nullptr;
    }
    if (view_ != nullptr) {
        [(UIView*)view_ removeFromSuperview];
        [(UIView*)view_ release];
        view_ = nullptr;
    }
    layer_ = nullptr;
}

Result<std::unique_ptr<Window>> IosWindow::create(const WindowDesc& desc) {
    auto* root = static_cast<UIView*>(desc.platform_handle);
    if (root == nil) {
        return Error("ios window: no UIView was passed in WindowDesc::platform_handle");
    }

    auto window = std::unique_ptr<IosWindow>(new IosWindow());

    ForkEngineView* view = [[ForkEngineView alloc] initWithFrame:[root bounds]];
    view->owner = window.get();
    view.multipleTouchEnabled = YES;
    view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    view.contentScaleFactor = [UIScreen mainScreen].scale;

    CAEAGLLayer* layer = (CAEAGLLayer*)view.layer;
    layer.opaque = YES;
    layer.contentsScale = view.contentScaleFactor;
    layer.drawableProperties = @{
        kEAGLDrawablePropertyRetainedBacking : @NO,
        kEAGLDrawablePropertyColorFormat : kEAGLColorFormatRGBA8,
    };
    [root addSubview:view];

    EAGLContext* context = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3];
    if (context == nil) {
        [view removeFromSuperview];
        [view release];
        return Error("ios window: could not create an OpenGL ES 3 EAGL context");
    }
    if (![EAGLContext setCurrentContext:context]) {
        [context release];
        [view removeFromSuperview];
        [view release];
        return Error("ios window: could not make the EAGL context current");
    }

    window->context_ = context;
    window->layer_ = layer;
    window->view_ = view;
    if (!window->create_buffers()) {
        window->context_ = nullptr;
        window->layer_ = nullptr;
        window->view_ = nullptr;
        [EAGLContext setCurrentContext:nil];
        [context release];
        [view removeFromSuperview];
        [view release];
        return Error("ios window: could not create the CAEAGLLayer framebuffer");
    }

    window->set_native_handle(view);
    FE_LOG_INFO("ios window: EAGL OpenGL ES 3, %ux%u", static_cast<unsigned>(window->width_),
                static_cast<unsigned>(window->height_));
    return std::unique_ptr<Window>(std::move(window));
}

bool IosWindow::create_buffers() {
    if (context_ == nullptr || layer_ == nullptr) {
        return false;
    }
    EAGLContext* context = (EAGLContext*)context_;
    [EAGLContext setCurrentContext:context];

    destroy_buffers();

    glGenFramebuffers(1, &framebuffer_);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);

    glGenRenderbuffers(1, &color_renderbuffer_);
    glBindRenderbuffer(GL_RENDERBUFFER, color_renderbuffer_);
    if (![context renderbufferStorage:GL_RENDERBUFFER fromDrawable:(CAEAGLLayer*)layer_]) {
        FE_LOG_WARN("ios window: the CAEAGLLayer has no drawable to allocate");
        return false;
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_renderbuffer_);

    GLint width = 0;
    GLint height = 0;
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &width);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &height);
    if (width <= 0 || height <= 0) {
        FE_LOG_WARN("ios window: the color renderbuffer has no size");
        return false;
    }
    width_ = static_cast<u32>(width);
    height_ = static_cast<u32>(height);

    glGenRenderbuffers(1, &depth_renderbuffer_);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_renderbuffer_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_renderbuffer_);

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        FE_LOG_WARN("ios window: the CAEAGLLayer framebuffer is incomplete (0x%x)", static_cast<unsigned>(status));
        return false;
    }
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    return true;
}

void IosWindow::destroy_buffers() {
    if (context_ == nullptr) {
        return;
    }
    [EAGLContext setCurrentContext:(EAGLContext*)context_];
    if (depth_renderbuffer_ != 0) {
        glDeleteRenderbuffers(1, &depth_renderbuffer_);
        depth_renderbuffer_ = 0;
    }
    if (color_renderbuffer_ != 0) {
        glDeleteRenderbuffers(1, &color_renderbuffer_);
        color_renderbuffer_ = 0;
    }
    if (framebuffer_ != 0) {
        glDeleteFramebuffers(1, &framebuffer_);
        framebuffer_ = 0;
    }
}

void IosWindow::present() {
    if (suspended_ || context_ == nullptr || color_renderbuffer_ == 0) {
        return;
    }
    EAGLContext* context = (EAGLContext*)context_;
    [EAGLContext setCurrentContext:context];
    glBindRenderbuffer(GL_RENDERBUFFER, color_renderbuffer_);
    [context presentRenderbuffer:GL_RENDERBUFFER];
}

void IosWindow::poll_events() {}

void IosWindow::swap_buffers() {
    present();
}

bool IosWindow::should_close() const {
    return close_requested_;
}

void IosWindow::request_close() {
    close_requested_ = true;
}

u32 IosWindow::width() const noexcept {
    return width_;
}

u32 IosWindow::height() const noexcept {
    return height_;
}

u32 IosWindow::framebuffer_width() const noexcept {
    return width_;
}

u32 IosWindow::framebuffer_height() const noexcept {
    return height_;
}

void IosWindow::set_title(const std::string& title) {
    (void)title;
}

void IosWindow::set_vsync(bool enabled) {
    (void)enabled;
}

Result<void> IosWindow::set_cursor_mode(CursorMode mode) {
    (void)mode;
    return Error("ios window: a touch screen has no pointer to hide or capture");
}

Result<void> IosWindow::set_fullscreen(bool fullscreen) {
    (void)fullscreen;
    return Error("ios window: fullscreen is controlled by the app's Info.plist");
}

void* IosWindow::get_proc_address(const char* name) const {
    // The device links GLES3 directly on iOS and does not load through this, but
    // the interface is still honoured for a caller that asks. dlsym returns a
    // function pointer; memcpy into a void* avoids a function-to-object pointer
    // cast, which is conditionally supported and warns under -Wpedantic.
    const auto function = dlsym(RTLD_DEFAULT, name);
    void* result = nullptr;
    static_assert(sizeof(result) == sizeof(function), "function and object pointers must have the same representation");
    std::memcpy(&result, &function, sizeof(result));
    return result;
}

void IosWindow::on_touch(TouchPhase phase, u32 id, f32 x, f32 y) {
    input().on_touch(phase, id, x, y);
}

void IosWindow::on_layout() {
    if (context_ != nullptr && !suspended_) {
        create_buffers();
    }
}

void IosWindow::set_suspended(bool suspended) noexcept {
    const bool was_suspended = suspended_;
    suspended_ = suspended;
    // UIKit may discard the layer's drawable while the app is inactive; a
    // resume therefore has to rebuild the renderbuffers, not just clear a flag.
    if (was_suspended && !suspended_) {
        create_buffers();
    }
}

void IosWindow::on_close() {
    close_requested_ = true;
}

} // namespace fe
