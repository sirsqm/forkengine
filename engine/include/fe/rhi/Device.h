// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/core/Error.h"
#include "fe/core/Types.h"
#include "fe/rhi/Resources.h"
#include "fe/rhi/ShaderDialect.h"
#include "fe/rhi/Types.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fe {

class Window;

namespace rhi {

// The graphics device: a command-oriented abstraction over a graphics API.
//
// The engine talks to a Device and to the resource interfaces above it. The
// concrete backend (currently OpenGL 3.3 core) is selected once, at startup,
// through create_device(). Nothing above this line includes a backend header.
//
// Threading: a Device and the resources it creates are owned by the render
// thread. This milestone runs a single-threaded frame loop, so the constraint
// is satisfied by construction; it is stated here so it is not violated later.
class Device {
public:
    // A device is created with its dialect and keeps it for its whole life. The
    // value comes from the factory below (or from the platform default), never
    // from a renderer or a shader: the choice is made once, at creation.
    explicit Device(ShaderDialect dialect) : dialect_(dialect) {}

    virtual ~Device() = default;

    [[nodiscard]] virtual const char* backend_name() const noexcept = 0;

    // A short human-readable description: API version and renderer string.
    [[nodiscard]] virtual std::string info() const = 0;

    // --- Shader dialect ----------------------------------------------------
    // The GLSL dialect this device compiles its shaders for, fixed when the
    // device was constructed. Every shader the device builds is translated for
    // it: the dialect is never a parameter of create_shader and never named by a
    // renderer or a shader string. Not virtual, because a dialect that could
    // change after creation is exactly the per-shader choice this seam forbids.
    [[nodiscard]] ShaderDialect shader_dialect() const noexcept { return dialect_; }

    // The source this device hands its compiler for `stage`: `source` translated
    // for shader_dialect(). create_shader() calls this, so the dialect is applied
    // at creation rather than being something a caller has to do. It is public
    // because a shader-debug dump wants exactly these bytes, and because it makes
    // the device's dialect choice observable in a test. For a desktop device it
    // is the identity, byte for byte, so the desktop path cannot regress.
    [[nodiscard]] std::string compiled_shader_source(ShaderStage stage, std::string_view source) const;

    // --- Resource creation -------------------------------------------------
    [[nodiscard]] virtual Result<ShaderRef> create_shader(const ShaderDesc& desc) = 0;
    [[nodiscard]] virtual Result<BufferRef> create_vertex_buffer(const VertexLayout& layout, u32 capacity_bytes) = 0;
    [[nodiscard]] virtual Result<BufferRef> create_index_buffer(u32 capacity_indices) = 0;
    [[nodiscard]] virtual Result<TextureRef> create_texture(const TextureDesc& desc) = 0;
    [[nodiscard]] virtual Result<RenderTargetRef> create_render_target(const RenderTargetDesc& desc) = 0;

    // --- Frame lifecycle ---------------------------------------------------
    // Clears the default framebuffer and establishes per-frame state. The
    // caller has already made the context current and sized the viewport.
    virtual void begin_frame(u32 framebuffer_width, u32 framebuffer_height, const ClearColor& clear_color) = 0;
    virtual void end_frame() = 0;

    // --- Render targets ----------------------------------------------------
    // Directs subsequent drawing into `target`. Binding nullptr restores the
    // window's default framebuffer. Binding a target also sets the viewport to
    // its size, so a panel can render a scene at the panel's dimensions
    // independent of the window size.
    virtual void bind_render_target(RenderTarget* target) = 0;

    // The framebuffer currently bound for drawing, or nullptr for the window.
    [[nodiscard]] virtual RenderTarget* bound_render_target() const noexcept = 0;

    // --- State -------------------------------------------------------------
    virtual void set_viewport(u32 x, u32 y, u32 width, u32 height) = 0;
    virtual void set_blend_mode(BlendMode mode) = 0;
    virtual void set_depth_test(bool enabled) = 0;

    // Whether subsequent fragments write depth. Testing and writing are
    // separate on purpose: a transparent pass tests against the opaque
    // geometry's depth, so a nearer opaque surface still occludes it, but must
    // not write depth -- otherwise a farther transparent surface drawn later in
    // the same pass is rejected by the nearer one's depth and vanishes. Writing
    // is the default, so a pass that never calls this behaves exactly as before.
    virtual void set_depth_write(bool enabled) = 0;

    // How the next indexed draw assembles its indices. Defaults to Triangles, so
    // a pass that never calls this is unaffected. A debug-line pass binds Lines;
    // it is the caller's job to set it back.
    virtual void set_primitive_topology(PrimitiveTopology topology) = 0;

    // Confines subsequent draws to `scissor`, in framebuffer pixels (top-left
    // origin, +Y down; see ScissorRect). A disabled scissor restores the whole
    // framebuffer, so a pass that never clips never calls this and a pass that
    // does must set it back before the next one. This is what draws a clipped UI
    // panel's contents: the layout culls what is entirely outside, and the
    // scissor cuts what is only partly inside. State, not a draw parameter, so it
    // sits with the other state calls above.
    virtual void set_scissor(const ScissorRect& scissor) = 0;

    // --- Binding and drawing ----------------------------------------------
    virtual void bind_shader(Shader& shader) = 0;
    virtual void bind_vertex_buffer(Buffer& buffer) = 0;
    virtual void bind_index_buffer(Buffer& buffer) = 0;
    virtual void bind_texture(u32 slot, Texture& texture) = 0;
    virtual void draw_indexed(u32 index_count) = 0;

    // Binds the per-instance buffer for an instanced draw, starting at
    // `byte_offset`. The offset is how a batch draws its own contiguous run out of
    // one shared instance buffer: a draw of `instance_count` instances reads from
    // the offset onward, so batches of one frame share a single upload.
    //
    // The bound vertex layout must mark its per-instance attributes with a
    // non-zero divisor (`VertexAttribute::divisor`); this call only establishes
    // the buffer, it does not know which attributes read from it. Passing a buffer
    // whose layout has no instanced attribute is a caller error the backend cannot
    // detect, so the layout and the buffer are expected to come from one place.
    //
    // Kept separate from bind_vertex_buffer because the two buffers are bound to
    // different targets and a layout spans both; a single call would have to
    // guess the split. The device is single-threaded (ADR-0017), so no
    // synchronization is implied.
    virtual void bind_instance_buffer(Buffer& buffer, u32 byte_offset = 0) = 0;

    // Draws `index_count` indices `instance_count` times. The per-vertex stream
    // advances once per index (the shared quad) and the per-instance stream once
    // per instance, which is what makes one call cover every sprite in a batch.
    // A zero instance_count draws nothing, matching draw_indexed(0).
    virtual void draw_indexed_instanced(u32 index_count, u32 instance_count) = 0;

    // --- Readback ----------------------------------------------------------
    // Copies a region of the current framebuffer into `out` as tightly packed
    // RGBA8 (4 bytes per pixel), with row 0 at the bottom (OpenGL convention).
    // `out` must hold width * height * 4 bytes.
    //
    // This exists for two real consumers: the automated graphics tests, which
    // assert that something was actually drawn, and the future editor, which
    // needs screenshots and thumbnail capture. It is not a general image API.
    virtual void read_pixels(u32 x, u32 y, u32 width, u32 height, std::span<u8> out) = 0;

    // --- Diagnostics -------------------------------------------------------
    // Drains the backend's pending error queue and returns one human-readable
    // description per error found, clearing them, so a later call sees only
    // errors raised after this one. An empty result means the queue was clean.
    //
    // This exists because "it rendered" and "it rendered legally" are different
    // claims, and the difference is invisible without asking. A WebGL2 context
    // rejects calls a desktop GL 3.3 context tolerates -- an illegal
    // depth-texture format, a draw into a framebuffer whose colour attachment
    // has no fragment output -- and the frame can still come back non-blank
    // while the driver has silently dropped the pass. The web acceptance check
    // drains this after a bounded run so a browser-only GL error fails the run
    // rather than being found by eye later.
    //
    // The default returns nothing, which is honest for a backend with no error
    // queue: the null device never touches a graphics API, so it can neither
    // raise nor miss an error.
    [[nodiscard]] virtual std::vector<std::string> drain_errors() { return {}; }

private:
    ShaderDialect dialect_;
};

// Creates the default graphics device for `window`, compiling shaders for
// `dialect`.
//
// The window must already own a current graphics context. Returns an Error if
// the backend's entry points cannot be resolved (for example, a driver that
// does not provide an OpenGL 3.3 core context).
[[nodiscard]] Result<std::unique_ptr<Device>> create_device(Window& window, ShaderDialect dialect);

// Creates the default graphics device for `window` with the running platform's
// dialect (default_shader_dialect()): GLSL ES 3.00 in a browser, GLSL 330 core
// on the desktop. The overload that names a dialect exists so a host can create
// a device for a context that differs from the platform default, and so a test
// can observe that creation is where the dialect is fixed.
[[nodiscard]] Result<std::unique_ptr<Device>> create_device(Window& window);

// Creates a null (headless) device: inert resources, no-op commands, no
// graphics context.
//
// This is the backend for a run with no display that still wants the render path
// -- extraction, batching, and draw submission -- to execute rather than be
// skipped. It never fails and rasterises nothing, so it proves *submission*, not
// pixels. The runtime selects it for a contextless window when headless
// rendering is requested (see Engine::Config::headless_render); a test may also
// create one directly to drive a renderer with no GL context.
[[nodiscard]] Result<std::unique_ptr<Device>> create_null_device();

} // namespace rhi
} // namespace fe
