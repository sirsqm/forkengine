# Fork Engine Shipping Queue

The ordered backlog the daily automation works through, one item per run. This
document is the single source of truth for *what to do next*.

The [strategy](STRATEGY.md) is the *why*; the [roadmap](ROADMAP.md) is the
*sequence* of capabilities; this file is the *front line* — the concrete work,
in order, that moves the engine toward a shipped game.

**How the automation reads it:** Run node tools/next_shipping_task.cjs to
print the first unfinished slug. Completion is recorded explicitly in
docs/shipping-completed.txt after the acceptance criteria pass. A partial
implementation stays in the queue until its acceptance criteria are met.

**Goal of the queue:** a 2D game built in Fork Engine runs in a browser, then on
phones, then as a downloadable desktop build, and is then a game worth playing.

## How an item is worked

- The commit subject is `fe-task: <slug> - <short summary>`.
- "Done when" is the acceptance test. Satisfy it literally.
- Add or update tests. A change with no test is not finished.
- Build and test clean with `-DFE_WARNINGS_AS_ERRORS=ON` before committing.
- If an item is too large for one run, land a coherent tested first step and end
  the commit body with a `Remaining:` line naming what is left.
- Do not reorder or skip items. Take the first unfinished one.
- Add the slug to docs/shipping-completed.txt only after the acceptance test passes.

## Phases at a glance

| Phase | Ship bar |
| --- | --- |
| 1 — a 2D game renders in a browser | A game runs in a headless Chromium and is verified to draw |
| 2 — the same game on a phone | The same game accepts touch and runs on a mobile browser |
| 3 — a downloadable desktop build | A per-OS artifact a player can download and run |
| 4 — the game is worth shipping | The slice is a real game, not a demo |
| 5 — engine completeness | The refinements each subsystem's first cut left open are closed, each with a test |

Each phase's bar is deliberately a *runnable* artifact, not a merge. A phase that
ends with code that compiles but has never run on its target is not finished.

---

## Phase 1 — a 2D game renders in a browser

The bar: `fork_export --target web` produces a directory, and a headless
browser loads it, runs the frame loop, and draws a non-blank frame.

### `glsl-dialect-seam`

Translate engine shader sources to a GLSL ES dialect behind the RHI, so WebGL2
can compile them, with desktop translation the identity.

**Done when** a unit test proves desktop passes through byte for byte and the ES
translation rewrites the version and adds a fragment precision exactly once.

### `shader-dialect-wiring`

Select the dialect where the device is created, not per shader.

**Done when** the graphics tests pass with the desktop dialect and a test proves
the dialect is applied at creation.

### `emscripten-toolchain`

An Emscripten CMake toolchain file that leaves the desktop build untouched.

**Done when** a documented, reproducible configure command exists and CI can run
it.

### `web-window-backend`

A canvas-backed window backend with a WebGL2 context and no GLFW.

**Done when** the web target builds and a headless smoke test constructs the
window.

### `frame-loop-stepping`

Expose `initialize()` / `step_frame()` / `shutdown()` so a browser's
`requestAnimationFrame` can drive the engine without blocking.

**Done when** a test drives N frames via `step_frame()` and observes the same
per-frame invariants as `run()`.

### `pack-fetch-source`

A `ResourceSource` that reads the pack over HTTP, because a browser has no
filesystem.

**Done when** a test serves a pack from an in-process HTTP server and reads an
asset through the fetch source, matching the disk source's bytes.

### `web-export-template`

`fork_export --target web` writes the wasm runtime, the pack, a manifest, and an
HTML/JS shell.

**Done when** the export produces that directory and the shell's expected file
names match what the export writes.

### `web-smoke-test-ci`

A CI job that configures and builds the web target so the web path cannot rot.

**Done when** the job exists, is green on a push, and runs on every change.

### `headless-browser-verification`

Load the exported build in headless Chromium and assert the game renders.

**Done when** the check runs in CI against a real export and fails when the
renderer is deliberately broken.

### `3d-in-the-browser`

Phase 1's bar is met by the 2D path, but the 3D renderer shares the whole
shipping path with it and had never been run in a browser. Three desktop-only
assumptions in it fail on a WebGL2 context, none with a build-time signal: the
shadow map's depth texture used a format/type pair GLSL ES 3.00 rejects, the
shadow pass drew into a framebuffer with a colour attachment enabled, and the
pruning tracer registered only the 2D builtins so a 3D scene traced to zero
references and shipped an empty pack. Make 3D render in a browser and cover it
in the web check.

**Done when** an exported 3D project renders a non-blank frame in headless
Chromium with no GL error, a pruned 3D export carries its mesh and texture, and
the web game check runs both renderers. See
[ADR-0076](adr/0076-3d-in-the-browser.md).

Both hold. The check runs the 2D demo, the 3D game, a 3D touch run and a
phone-sized 2D run, and asserts a live canvas, a live loop, a non-blank frame
and a pruned export that carries its mesh and texture. The "no GL error" half
was the last to be checked: a non-blank frame is blind to a *rejected* draw, and
the two defects this item fixed — a depth-texture format GLSL ES 3.00 rejects,
and a colour-attached depth pass — both left a non-blank frame behind. The
device now has a `drain_errors()` seam (the null backend reports none), the
player reports the count as `glerr=N` and logs each error, and the web game
check fails on a non-zero count ([ADR-0095](adr/0095-web-gl-error-verification.md)).
All four runs report `glerr=0`.

### `web-gameplay-logic`

A 3D scene rendered in a browser but nothing responded to input: gameplay logic
lived only in C++ modules, and a browser has no dynamic loader, so a web export
had no logic to consume the actions the input path was already delivering.
Compile a small, useful set of behaviours into the engine and register them
in-process, so every target — including wasm — has gameplay to run.

**Done when** a web build runs a scene whose bound behaviour reads the movement
actions and moves its node, verified by the browser input probe. See
[ADR-0078](adr/0078-engine-shipped-gameplay-behaviours.md).

### `playable-3d-web-game`

A 3D test game that is playable in a browser, not merely rendered: a fly camera,
a movable player, and something to look at, driven by the engine-shipped
behaviours with a keyboard and a touchscreen.

**Done when** the project exports for the web, runs in headless Chromium, and the
input probe observes the player node move in response to a synthetic key.

### `world-hook-and-camera-clear`

A 3D host had to draw its world from `on_render()`, which the frame calls *after*
the UI pass, so a 3D game painted its scene over its own HUD; and the frame took
its clear colour from a `Camera2D` only, so a 3D-only scene cleared to black and
`Camera3D`'s `clear_*` fields were dead. Both defects survived the web game check
because the geometry still drew.

**Done when** `Application` runs a world hook before the 2D and UI passes, the
clear colour follows the active 3D camera when there is no 2D one, and a test
proves a 3D-only frame clears to the camera's colour rather than to black. See
[ADR-0148](adr/0148-world-render-hook-and-camera-clear.md).

Landed as `Application::on_render_world()` (called before the 2D and UI passes,
empty for a 2D game) and `Application::scene_clear_color()` (a 2D camera's colour
when one exists, else the active 3D camera's, else black); `examples/collect3d`,
`tools/player`, and `examples/headless` moved their 3D draw into the hook. A
headless test checks the ordering and the clear-colour selection, and a graphics
test proves the colour reaches the framebuffer.

### `collect3d-scene-font-references`

The shipped `collect3d.fescene` carried an empty font reference on every
`UiCanvas`, so the M11 slice drew a HUD and menus with no words on them. The file
is regenerated from the code-built scene, and the run was `--null-window`, which
has no device — and the font loader is registered only when a device exists,
because a font resolves its atlas through the texture loader. A device-free save
therefore wrote `"font": ""` for every canvas. The reference is written from the
*loaded* resource, so the fix is to give the regenerating run the loaders a real
run has, not to hand-edit the file.

**Done when** a `--save-scene` run registers the font loader (a null RHI device
is enough), the shipped scene's canvases carry a font reference, and a test fails
if any shipped example scene has a canvas with no font.

Landed by setting `Engine::Config::headless_render` on a `--save-scene` run in
`examples/collect3d/src/main.cpp` (a no-op when a window already gave a real
device), regenerating `examples/collect3d/scenes/collect3d.fescene`, and adding
"every shipped example scene gives its UI canvases a font" to
`tests/src/test_example_projects.cpp`, which walks every `examples/**/*.fescene`.

### `fixed-simulation-step`

The browser input probe measured wall-clock distance, so the same run reported
different values on a loaded runner and the check was flaky by construction. Let
the engine pin a fixed simulation step so a run is reproducible.

**Done when** a test drives the frame loop with a fixed step and observes the
same delta every frame, and the web input probe reports the same distance across
repeated runs. See [ADR-0079](adr/0079-fixed-simulation-step.md).

### `web-renderer3d-frame-allocations`

The 3D renderer rebuilt its per-frame working set — the extracted instances, the
mesh-liveness list, and the light lists — on the heap every frame, and swept
cached mesh buffers with a scan that was quadratic in the number of on-screen
meshes. Reuse the buffers across frames and make the sweep linear, so a 3D game's
frame time is not dominated by allocator noise.

**Done when** a steady-state frame reuses capacity rather than allocating and the
mesh-buffer sweep visits each cached mesh once.

### `web-window-buffer-size-cache`

Every `framebuffer_width()`/`framebuffer_height()` call crossed into JavaScript —
`emscripten_webgl_get_drawing_buffer_size` and `emscripten_get_canvas_element_size`
are not free — and the frame loop asks for the size several times a frame. The
buffer only changes when the page resizes the canvas, which is exactly when the
resize callback already runs, so cache it there.

**Done when** a steady-state frame reads the drawing-buffer size from the cache
rather than querying the browser, and the resize path keeps the cache honest.

### `web-resize-and-dpr`

A browser canvas is resized by the page, not by the game, and a phone reports a
device pixel ratio above 1. Make the engine follow the canvas size and the DPR.

**Done when** a test changes the canvas size and observes the renderer's
viewport and the input coordinate space both follow.

### `web-audio-context`

A browser will not start an audio context until a user gesture. Make the web
audio device resume on the first gesture and stay silent rather than crash
before one.

**Done when** a headless test proves the device tolerates a context that starts
suspended and plays after a resume.

### `web-visibility-pause`

A backgrounded tab stops receiving animation frames, so the engine's clock
jumps on return. Clamp the frame delta when a page becomes visible again.

**Done when** a test feeds a large time step after a visibility change and
observes the simulation advance by a bounded amount.

### `web-build-in-ci-artifacts`

The web build is compiled in CI but thrown away. Publish the exported game as a
CI artifact so a run can hand a reviewer a link.

**Done when** the CI job uploads the export directory and the artifact downloads
and runs.

---

## Phase 2 — the same game on a phone

The bar: the breakout slice accepts touch and runs in a mobile browser, then
builds for Android.

### `webgl2-mobile-parity`

GLES3 on Android and iOS is close to WebGL2 but not identical. Confirm the ES
dialect and the RHI work under a GLES3 context and fix any divergence.

**Done when** the ES dialect sources compile under a GLES3 context (a software
GLES implementation is acceptable) and any divergence found is fixed with a
test.

### `touch-input-actions`

Express input as abstract actions so touch maps onto the same gameplay code as
keyboard and mouse. This item carried the web input plumbing it depends on: DOM
keyboard, pointer and touch events feed `InputState` from the web backend, and
browser `KeyboardEvent.code` maps onto the engine's `Key` enum so bindings are
layout-independent. Touch is therefore usable, not merely present.

**Done when** a test drives a touch sequence and observes the same gameplay
action a keyboard press produces.

### `touch-gesture-regions`

Bind screen regions to actions declaratively, so a game declares "the left third
steers" once instead of reading raw touch points. Shipped as
`fe::player::ActionBindings`: a `fork_input` document lists actions with their
keys (by UI Events code), mouse buttons, and normalised touch regions, and
`fork_export` packs it and records its key so the player applies it after the
built-ins. `"replace": true` lets a game override the engine's default layout
rather than stack on it ([ADR-0090](adr/0090-declarative-input-bindings.md)).

**Done when** a game declares regions and a test proves a touch in each region
fires the bound action and a touch outside fires none. Both hold: a unit test
drives touches in, between, and outside the declared regions, and the web game
check dispatches a real synthetic touch at a point only the game's own document
covers, with no keys pressed, so the node moving means the document was packed,
parsed and applied end to end in a browser.

### `mobile-viewport-meta`

A mobile browser needs a viewport meta tag and a full-bleed canvas or the game
renders at desktop scale with scrollbars. Shipped as a full-bleed, non-scrolling
page: the canvas is `position: fixed; inset: 0` over the whole window, the
viewport meta carries `width=device-width` and `viewport-fit=cover`, and the page
suppresses scroll, overscroll and browser touch gestures so a drag reaches the
game ([ADR-0091](adr/0091-mobile-viewport-and-full-bleed-canvas.md)). The shell
also measures its own layout into a hidden `#layout` element, because a headless
browser can read a number but cannot judge "looks right".

**Done when** the export shell carries the viewport meta and a test asserts the
canvas fills the window under a simulated phone size. Both hold: a unit test
asserts the meta's contents and the canvas rules, and the web game check runs the
2D slice at a phone's CSS size (844x390) and fails unless the canvas box equals
the window box.

### `touch-fullscreen-prompt`

Offer a fullscreen request on the first touch, so a phone game is not stuck in a
browser chrome frame. Shipped as a best-effort request on the first touch or
pointer press on the canvas: `{ once: true }`, and every refusal — a missing API,
a rejected promise, a synchronous throw — is swallowed, because the game is
already playable in the frame it has
([ADR-0092](adr/0092-fullscreen-from-first-touch.md)).

**Done when** the shell requests fullscreen from a gesture and degrades silently
where the browser refuses. Both hold: the request is bound to the first
`touchstart`/`pointerdown` on the canvas and its failure paths are all caught;
the unit test asserts the request and the gesture binding, since a headless
Chromium cannot grant fullscreen to a synthetic event.

### `mobile-safe-area`

Notches and home indicators cover a full-bleed canvas. Keep interactive regions
inside the safe area. Shipped as a normalised seam on `ActionMap`:
`set_safe_area_insets` takes four fractions of the viewport, and the insets
*shrink the space a region is measured in* rather than being subtracted from
each region, so one declared layout stays valid on a notched and an unnotched
phone alike. The shell reads CSS `env(safe-area-inset-*)`, converts the pixels
to fractions at the boundary that measured them, and passes them as the
`--safe-area` flag; the player forwards them
([ADR-0093](adr/0093-safe-area-insets-seam.md)).

**Done when** the shell reads the safe-area insets and a test proves a declared
region is offset by them. Both hold: unit tests drive a touch into a reserved
band (fires nothing) and into the usable area's own edge (fires), and a nonsense
report is asserted to fall back to the identity mapping; the web game check
prints the value the runtime was given. The insets are always zero in a desktop
headless browser, so the behaviour is proved by the unit tests and the plumbing
by the browser.

### `android-window-backend`

Implement the Android window backend: native activity, EGL surface, lifecycle
(suspend/resume), and touch.

**Done when** the Android target builds and a documented command produces a
runnable APK.

Landed: `AndroidWindow` is an EGL/GLES3 native-activity backend. It creates an
EGL surface from the activity's `ANativeWindow`, handles the activity lifecycle
(including the suspend/resume seam the engine's `Application` consumes), and
maps native touch events onto `InputState`; `android_main` is the player entry
point and the NDK's native-activity glue is compiled into `libfork_player.so`
([ADR-0105](adr/0105-android-window-backend.md)). The checked-in
`cmake/toolchains/android.cmake` forwards the NDK path through `try_compile`, and
`fork_export --target android` carries the platform macro on the runtime target.
Verified with NDK r27c: `cmake --build build-android --target fork_player`
produces a shared library exporting `ANativeActivity_onCreate` and
`android_main`, and a Gradle `assembleDebug` on the generated project produces
an APK carrying `lib/arm64-v8a/libfork_player.so`, `lib/x86_64/libfork_player.so`,
and the pack. Installing and launching that APK on a device or emulator is the
remaining acceptance run; no emulator is available in the desktop CI.

### `android-export-template`

Extend `fork_export` to produce an Android build.

**Done when** `fork_export --target android` produces a directory that installs
and launches on a device or emulator.

The export template landed: `fork_export --target android` writes a Gradle
project whose app module compiles the player for the phone's ABIs, stages the
pack and the manifest in the app's assets, and declares the native activity
([ADR-0113](adr/0113-android-export-template.md)). It is pure and unit-tested on
the desktop CI, because it invokes no toolchain — exactly as the web export does
not invoke Emscripten. With `android-window-backend` landed, the generated
project assembles: the JNI build compiles `android_main` and the native-activity
glue into `libfork_player.so`, the manifest names that library, and Gradle
packages both ABIs and the assets into `app-debug.apk`. The generated Gradle
build pins CMake 3.31.6, because the SDK's default 3.22.1 is below the engine's
3.24 floor. Installing and launching the APK on a device is the final run.

### `ios-window-backend`

Implement the iOS window backend: a Metal or GLES surface, lifecycle, and touch.

**Done when** the iOS target builds and produces a runnable app bundle. Note:
this needs a macOS host; record the constraint rather than stubbing it.

Landed: `IosWindow` is an EAGL/OpenGL ES 3 backend over a `CAEAGLLayer`. It
creates a `UIView` with a `CAEAGLLayer` inside the host window, rebuilds its
framebuffers on layout, forwards touches to `InputState`, and reports
`suspended()` from the UIKit active/inactive notifications. The player's iOS
entry point is `UIApplicationMain`, and the generated export project compiles
the runtime as Objective-C++ with UIKit and QuartzCore linked
([ADR-0114](adr/0114-ios-window-backend.md)). The build itself needs a macOS
host and Xcode, which this environment does not have; the constraint is recorded
rather than stubbed, and a macOS run of
`fork_export --target ios` + the iOS toolchain is the remaining acceptance
step.

### `ios-export-template`

Extend `fork_export` to produce an iOS build.

**Done when** `fork_export --target ios` produces an Xcode project or archive
that a macOS host can sign and run.

Landed: `fork_export --target ios` now writes a CMake/Xcode project — a
top-level `CMakeLists.txt` that builds the player as an app bundle
(`MACOSX_BUNDLE`) from source, an `app/Info.plist` carrying the keys iOS needs to
launch, and the pack and manifest in `app/assets` for the project to copy into
the bundle's Resources ([ADR-0115](adr/0115-ios-export-template.md)). The export
is complete and tested on the desktop CI, because the template is pure and never
invokes CMake or Xcode. The iOS backend now exists, so the generated project
compiles against a real runtime rather than stopping at the mobile-backend
check; it also carries `FE_PLATFORM_IOS` on the runtime target, which is a
sibling of the engine subdirectory and would otherwise miss the macro. A macOS
host is still required to configure, sign, and launch the bundle; that is the
remaining acceptance run.

---

## Phase 3 — a downloadable desktop build

The bar: a player downloads one file per OS, runs it, and plays the game.

### `install-rules`

Every packaging step in this phase starts from an installed engine, and there
was none: `cmake --install` did nothing, so the only way to use the tools or
build against the public headers was from the source checkout. Add install rules
for the engine library, its public headers, the editor shell, and the three
shipping tools, with the layout decided in one place (GNUInstallDirs, Windows
libraries in `bin`, a relative RPATH on Linux), and cover the installed tree with
a smoke test that runs every installed tool from the prefix. See
[ADR-0084](adr/0084-install-rules.md).

**Done when** `cmake --install` produces a tree with `bin`, `lib`, `include`, and
`share`; every installed tool runs from the prefix; and the smoke test asserts
it in CI.

### `desktop-export-templates`

The export path copies the player built beside it. Shipping needs a *prebuilt*
runtime per desktop OS so a developer without the engine's toolchain can export.

**Done when** a documented, reproducible release build produces a per-OS runtime
artifact that `fork_export` accepts via `--player`, and the smoke test runs it.

Landed: `packaging/package_release.cmake` writes a third archive,
`fork-engine-<ver>-<platform>-<arch>-runtime.<ext>`, carrying a prebuilt
`fork_player` staged from the *installed* tree so it is relocatable (the
`$ORIGIN/../lib` RPATH), plus any shared libraries and a README
([ADR-0116](adr/0116-prebuilt-runtime-archive.md)). It is produced by the same
per-OS release job as the game and SDK archives, `SHA256SUMS` covers it, and the
packaging smoke now checks the flow, not the file: it unpacks the runtime, runs
`fork_export --player <unpacked player>` against `examples/demo_project`, and
(where a GL context exists, as the Linux CI job provides) runs that player on
that export. The `release_workflow` guard test asserts the archive, the
`--player` flow, and the installed-prefix staging.

### `linux-appimage`

Produce a single-file Linux artifact that runs on a clean machine without the
engine's shared libraries.

**Done when** the AppImage builds reproducibly in CI and launches the game on a
clean container.

Landed as `packaging/package_appimage.cmake`: one script assembles an AppDir from
a build tree and runs `appimagetool` over it, producing
`fork-engine-<version>-<arch>.AppImage`. The AppDir carries the game, its content,
and the C++ runtime, and deliberately *not* glibc or the graphics driver — the
AppImage runtime runs the host's loader, so a bundled libc cannot work, and the
game must use the player's driver. Each bundled library is written by resolving
its symlink, because copying `libstdc++.so.6` as a symlink leaves a dangling link
and the loader silently falls back to the host's copy; the script asserts every
bundled file is a real, non-empty file so that mistake cannot pass. The build is
reproducible (`SOURCE_DATE_EPOCH` is pinned), which is what makes a published
checksum meaningful, and `appimagetool` is fetched and SHA-256-checked rather than
vendored. It runs from the Linux CI job as well as the release workflow, and the
release publishes it beside the archives. The acceptance test is
`tests/appimage/run_appimage_container_smoke.sh`, which runs the artifact in a
container with none of the engine's libraries: `--help` first, then a headless
play under a virtual display and Mesa, checking the loader's own report to confirm
the *bundled* runtime was used. See
[ADR-0103](adr/0103-linux-appimage.md).

Remaining: the artifact's glibc floor is the build host's, so a distribution older
than the host still cannot run it; building against an older glibc needs a
container build image, which is separate work. The build host is pinned
(`ubuntu-24.04` in CI and the release workflow) so the floor no longer follows a
runner-image rotation, and both the container smoke test and the workflow guards
fail if it does.

The artifact now carries the editor as well as the game, and defaults to the
editor on the bundled demo project ([ADR-0108](adr/0108-appimage-ships-the-editor.md)):
the download is the whole product rather than the game alone, and the sample
`assets/` tree ships so the demo scene's path-keyed `tex:` reference resolves from
the AppDir root the way it does from the repository root. Resolving a path-keyed
reference against the project's asset root, rather than the working directory, is
named there as the follow-up; this entry ships the packaging fix, not that
resource-system change.

### `windows-zip`

Produce a Windows artifact a player can unzip and run.

**Done when** the zip builds in CI and the game launches from it on a clean
machine.

Landed as the Windows platform of `packaging/package_release.cmake`, which
already writes the zip ([ADR-0102](adr/0102-downloadable-release-builds.md)). Two
gaps closed the item. The zip is self-contained and needs no VC++ redistributable
on a clean machine — the redistributable C runtime DLLs are installed beside the
binaries and carried in the archive, with the runtime kept *shared* because a
gameplay module exchanges `std::` objects with the host ([ADR-0122](adr/0122-msvc-runtime-shared-and-bundled.md),
which supersedes the static-CRT approach first tried in [ADR-0118](adr/0118-windows-zip.md));
and CI packages and *plays* the zip on every push — the same script the release
runs, with the game started against the null backend (`--null-window`, ADR-0041)
so a headless runner with no GL context still exercises the whole artifact. See
[ADR-0118](adr/0118-windows-zip.md).

### `macos-app-bundle`

Produce a `.app` bundle, then a DMG, with the runtime's dependencies bundled.

Landed as `packaging/package_macos.cmake`: it builds `Fork Engine Breakout.app`
(with a `Contents/Info.plist`, an entry-point script that `cd`s into
`Contents/Resources` because macOS launches an app with the working directory at
`/`, and the game, editor, and content inside), ad-hoc signs it, and writes a
UDZO DMG holding it. The library rule is the inverse of Linux's — the OS's own
`libc++` and frameworks stay on the host, and any third-party dylib linked by a
build-host path is bundled into `Contents/Frameworks` and rewritten to `@rpath`.
The smoke mounts the DMG, runs the bundle from inside it, and plays the game
against the null backend, so a headless runner exercises the whole artifact; the
release workflow builds it and the `macos_packaging` test guards the decisions.
See [ADR-0119](adr/0119-macos-app-bundle.md). Signing with a Developer ID and
notarizing are the remaining gap, recorded in the ADR.

**Done when** the DMG builds in CI and the game launches from it on a clean
machine.

### `desktop-packaging`

Script the packaging for all three desktop targets behind one command.

**Done when** each packaging step is scripted, reproducible in CI, and produces
an artifact that runs on a clean machine.

Landed as `packaging/package_release.cmake`: one script produces a game archive
and an SDK archive per platform, checksums them, and unpacks the game archive and
plays it, so the artifact is exercised the way a download is. It runs from the
ordinary CI job as well as from the release workflow, because the release path
only fires on a tag and a mistake in it would otherwise reach a downloader before
anyone saw it. The SDK archive was made genuinely consumable in the same change:
it carries the third-party headers and archives a link needs, plus a CMake package
config, so `find_package(ForkEngine)` works against an unpacked archive. See
[ADR-0102](adr/0102-downloadable-release-builds.md).

What the queue still owes: the per-OS wrappers a downloader expects — an AppImage,
a `.app` bundle, a signed installer — are separate items below; this produces the
archives they wrap.

### `release-version-stamping`

A downloadable build must say which version it is. Stamp the engine version into
the exported manifest and show it in the game. Shipped as an optional
`engine_version` field on the export manifest, stamped by `fork_export` from
`fe::version::kEngineVersionString` so it comes from the one source of truth
(the root `CMakeLists.txt`, through the generated `Version.h`) and cannot be
typed in wrong. The web page's `<title>` carries it as `Name 0.1.0`, and the
player logs one line when a manifest recorded one. The field is optional and
`format_version` is not bumped: an added optional field a reader may ignore does
not change the document's shape ([ADR-0094](adr/0094-export-version-stamping.md)).

**Done when** the export manifest carries the version from
`CMakeLists.txt` and a test proves it matches `fe::version::kEngineVersion`.
Both hold: a unit test round-trips the field and rejects a wrong type, and the
packaging smoke exports `examples/demo_project` with the prebuilt runtime and
asserts the written `fork.export.json` carries the build tree's version (and
fails if it does not), so the end-to-end claim is checked on every packaged
build rather than only in a unit test. A manifest written before the field
existed still loads, reading no version rather than a guess.

---

## Phase 4 — the game is worth shipping

The bar: the slice is a game a stranger can play, not a demo.

### `text-label`

The engine cannot draw a character: text lives only in the editor's ImGui
panels and the web shell's HTML. Nothing in Phase 4 can be built without it —
a title, a score, a menu, and a settings screen are all strings. Add a
`TextLabel` component that emits one glyph quad per character through the
existing 2D extraction seam, and a generated bitmap-font atlas behind it
([ADR-0083](adr/0083-in-engine-text-rendering.md)).

**Done when** a test lays out a string, extracts it, and observes one instance
per glyph with the expected advance, and the breakout slice draws its score and
lives on screen in a headless browser run.

### `in-game-ui`

Text alone cannot make a menu. A `TextLabel` is a world-space object: its
glyphs are placed by the node transform and drawn through the world camera, so
a HUD built from labels drifts out of its corner when the window's aspect ratio
changes, and nothing can be pointed at, so no button and no menu is possible.
Add screen-space UI as scene components — a `UiCanvas` and a `UiElement` — laid
out by one pure solver that drawing and hit testing both consume, drawn as quads
through the existing 2D seam, and driven by one input system
([ADR-0086](adr/0086-in-game-ui-layout-and-extraction.md)).

**Done when** a test asserts that the rectangle the renderer draws a button in
equals the rectangle the input system hit tests, and the breakout HUD is a
screen-space canvas whose score and lives stay in the window's corners at any
aspect ratio.

### `ui-focus-navigation`

The pointer is not the only way into a menu. A console has no cursor, and a
keyboard-only player expects the arrow keys to walk a menu and Enter to pick, so
a UI that only responds to a mouse or a touch is unplayable on a TV and awkward
at a desk. Add a focus model: a `focusable` flag on `UiElement`, and a
`UiFocusSystem` that moves focus between the focusable elements by geometry on a
d-pad, a stick, or the arrow keys and confirms the focused one, writing `focused`
and `activated` onto the same `UiInteraction` the pointer path writes
([ADR-0145](adr/0145-ui-focus-navigation.md)).

**Done when** a test drives an `InputState` and asserts that a direction press
moves focus to the geometrically next element and that a confirm activates it,
and that a disabled or non-focusable element is not a focus stop.

Landed as `UiFocusSystem` (geometry-scored direction navigation, a held-direction
repeat cadence, and a confirm that writes `activated`) plus `UiElement::focusable`
and the `focused`/`activated` fields on `UiInteraction`
([ADR-0145](adr/0145-ui-focus-navigation.md)).

### `collision-filtering-and-triggers`

Every collider collides with every other collider, so a game cannot say "these
two never touch" or "this shape is a zone, not a solid". A pickup the player
passes through, a projectile that ignores its owner, and team collision are all
the same missing idea. Add `layer`/`mask` filtering and a trigger flag to
`Collider2D` and `Collider3D`, applied in one place in each solver
([ADR-0087](adr/0087-collision-filtering-and-triggers.md)).

**Done when** a test proves two colliders with non-overlapping masks pass
through each other and report no contact, and a trigger reports a contact
without applying an impulse, in both 2D and 3D.

### `slice-title-and-menus`

A title screen, a pause, and a game-over screen, so the slice has a shape.

**Done when** a test drives the state machine through title → play → game over →
title.

### `slice-scoring-and-progression`

Score, lives, and levels that get harder, so there is a reason to keep playing.

**Done when** a test proves a level advances on a clear and the difficulty
increases.

### `slice-persistence`

Save the best score locally, so progress survives a reload.

**Done when** a test writes and reads a score through the storage seam on both
desktop and web.

### `slice-settings`

Volume and control settings, persisted, with a touch-friendly menu
([ADR-0098](adr/0098-persisted-settings-and-a-settings-screen.md)).

**Done when** a test changes a setting, reloads, and observes it retained.

### `scripting-native-modules`

The scripting seam plus C++ native modules as the primary language (M7), so game
logic can live outside the engine.

**Done when** a game's rules load from a module the engine did not compile in,
with a test covering load and reload.

Met. The seam, the C++ module ABI, hot reload, reflection-backed properties, and
editor integration all landed earlier ([ADR-0044](adr/0044-scripting-seam.md),
[ADR-0061](adr/0061-cpp-gameplay-modules-hot-reload.md),
[ADR-0063](adr/0063-reflection-backed-script-properties.md),
[ADR-0066](adr/0066-editor-driven-module-hot-reload.md)), and `fork_player`
loads the modules an export manifest names before it reads the scene
([ADR-0064](adr/0064-export-runtime-and-player.md)). What was missing was a test
of the *shipped* path: the loader tests attached a script programmatically and the
binding tests used an in-process registry, so neither read a scene *document*
whose binding is satisfied by a loaded image. `test_script_module.cpp` now does —
a hand-written scene names a behaviour, the module is loaded, the scene is read
through the same `ScriptBinding` seam `fork_player` uses, and the behaviour runs
through the ordinary schedule with the image's own counter proving its code
executed; a second case proves the same document is inert (and not fatal) with no
module loaded. Reload was already covered. Verified end to end as well: a real
`fork_export --module` writes a manifest naming the module, and the real
`fork_player --export` loads it and reports `1 script(s)`.

---
## Phase 5 — engine completeness

Phase 4 made the slice a game. Phase 5 closes the *engine* gaps the roadmap's
remaining rows name — the refinements each subsystem's first cut left open — so
the next game does not have to work around them. Every item is a headless,
pure-logic increment with a test, drawn from a `[~]`/`[ ]` roadmap row.

### `gamepad-input`

The platform contract's gamepad row (ADR-0041) is the last unwired input device.
Touch reaches gameplay through the action layer; a controller does not exist, so
a game cannot offer one.

**Done when** `InputState` takes gamepad connection/button/axis events keyed by a
device slot and reads them back, `ActionMap` binds a button and a signed axis
direction (with a deadzone) to an action, `declare_builtin_actions` binds the
conventional controller layout, and a test proves a gamepad button drives the
same action a key does and a stick drives a pair of opposite actions.

Landed as `InputState`'s slot-keyed gamepad state plus the action-layer binding
and a polled desktop backend reading GLFW's standard-layout pad
([ADR-0120](adr/0120-gamepad-input-seam.md)). It landed under the subject
`platform: a gamepad is a device on the input seam`, not an `fe-task:` subject,
so the slug-in-history check does not see it done: treat this item as finished
and start at `suspend-resume`.

### `suspend-resume`

The platform contract's lifecycle row (ADR-0041): a mobile app is suspended and
resumed by the OS, and a long background pause must not become one enormous
physics step on resume. The frame loop caps a single delta, but nothing tells
the systems the app was away or re-baselines the clock cleanly.

**Done when** the engine exposes an explicit suspend/resume seam that pauses the
schedule, and a test proves a resume after a long gap advances the simulation by
one step, not by the whole gap.

Landed as `Engine::notify_suspend` / `notify_resume` (the latter rebaselines the
clock) and `Application::step_frame` gating the update and render phases while
suspended ([ADR-0041](adr/0041-platform-contract-and-null-backend.md)).

### `physics2d-ccd`

The 2D refinement row (ADR-0037) leaves continuous collision detection open, so a
fast body (a bullet) tunnels through a thin wall between steps.

**Done when** a test fires a small body at a thin static wall fast enough to pass
through it in one step and proves it is stopped at the surface, while a slow body
behaves exactly as before.

Landed as a swept test against static geometry, clamping a fast body to its first
touch; a body already touching at the start of the step is left to the discrete
solver ([ADR-0037](adr/0037-physics2d-oriented-boxes-offsets.md)).

### `physics3d-oriented-box`

The 3D refinement row (ADR-0043) leaves oriented colliders open: the solver
integrates a body's orientation but collides its axis-aligned bounding box, so a
rotated crate collides as if unrotated.

**Done when** a test collides two boxes at an angle and proves the contact uses
the true rotated shape (a separating-axis test over the oriented boxes), not the
axis-aligned bounds.

Landed as an `Obb3D` separating-axis test over the fifteen candidate axes, with
the world-aligned bounds used only to gather broad-phase candidates
([ADR-0043](adr/0043-physics3d-angular-dynamics.md)).

### `tilemap-collision`

The tilemap row (ADR-0062) leaves tile collisions open: a level made of tiles has
no solid geometry, so a platformer cannot stand on its ground.

**Done when** a test builds a collider set from a tilemap's solid cells and proves
a body rests on the tiles' surface, with `kEmpty` and non-solid tiles contributing
nothing.

Landed as `Tilemap::is_solid` plus `physics2d::append_tilemap_colliders`, which
turns each solid cell into a static box placed exactly where the renderer draws
the tile, gathered by `Physics2DSystem` and bounded so the O(n²) island pass never
walks a map's thousands of tiles ([ADR-0062](adr/0062-tilemaps.md)).

### `skeletal-state-machine`

The skeletal animation row (ADR-0104) names skeletal state machines as remaining,
mirroring the sprite machine (ADR-0059) that already exists.

**Done when** a state machine over an `Animator` — named states each naming a
clip, transitions gated on finish and triggers — advances in the frame step and
drives the animator's clip, with a test covering entry, a trigger transition, and
a finish-gated return.

Landed as `SkeletalStateMachine` + `SkeletalStateMachineSystem` and a `graph`
reflection property carrying the whole document as one JSON string, mirroring the
sprite machine's shape ([ADR-0123](adr/0123-skeletal-state-machines.md)). The
system resolves clip keys through the frame's manager, advances each machine,
and rebinds the node's `Animator` on a state change when `drive_animator` is set.

### `animation-blend-tree`

The same row names blend trees and additive layers: locomotion wants a
speed-parameterised blend of walk and run, and a hit reaction wants an additive
layer over whatever is playing.

**Done when** a blend tree samples two clips by a continuous parameter and an
additive layer composes over the base, both proven by a test that checks the
palette at the extremes and the midpoint.

Landed as `AnimationBlendTree` + `AnimationBlendTreeSystem` ([ADR-0124](adr/0124-animation-blend-trees.md)).
Each sample carries a threshold pair, so the weight is the parameter's position
between two authored values rather than a bare 0-to-1 lerp; the additive clip is
sampled over the identity pose (a joint its tracks do not mention is a no-op) and
composed with the rotation applied as a quaternion, not an Euler add. The system
runs after `SkeletonAnimationSystem`, replaces the pose with the blend when
`drive_animator` is set, composes the additive layer, and recomputes the palette
so the renderer reads the blend. The pure pose functions are free functions, so
the whole behaviour is testable with no scene.

### `audio-front-back`

The audio refinement row (ADR-0112) leaves a head-related filter for front/back
cues: a source directly in front and one directly behind pan identically, so a
player cannot tell them apart.

**Done when** a source in front and an identical one behind produce measurably
different output (a shadow/comb filter keyed on the elevation angle), while a
source to the side is unchanged from the pre-filter mix.

Landed as a per-voice head-shadow low-pass in the pure mixer
([ADR-0125](adr/0125-audio-head-shadow-front-back.md)). `shadow_strength` is the
listener-to-source direction's component along the listener's backward axis, so
it is 0 in front, 1 directly behind, and the cosine between; the mixer resolves a
one-pole coefficient from `head_shadow_cutoff_hz` and mixes the filtered signal
in by that strength, so the side (strength 0) is a bit-for-bit bypass and the
filter state carries the tail across calls. `AudioSystem::set_front_back_enabled`
opts a scene in; it is off by default, so an existing mix is unchanged.

### `pack-compression`

The `fork_pack` polish row (ADR-0030) leaves compression open, so a shipped pack
is as large as its assets.

**Done when** the pack writer can compress an entry and the reader decompresses
it transparently, a round-trip test proves the bytes survive, and an uncompressed
pack still loads byte for byte.

Landed as a per-entry codec on the pack format
([ADR-0126](adr/0126-pack-compression.md)). The index records a codec and the
payload's original length per entry; `None` is the identity, so a pack with no
compressed entry is written as format version 1 and is byte for byte the format
before compression. A payload is compressed only when DEFLATE makes it smaller,
so enabling compression never grows a pack, and the reader decompresses
transparently and rejects a stream that does not decode to the promised length.
The codec is vendored miniz (MIT); `fork_pack` and `fork_export` take
`--compress none|fast|best`.

### `render-graph-target-ownership`

The render-graph row (ADR-0100, ADR-0110) leaves render-target ownership open:
the graph reasons about resource *names* but does not own, allocate, or alias
targets.

**Done when** the graph owns its render targets, allocates them from a declared
description, and aliases two whose lifetimes do not overlap, with a test proving
the alias and the non-overlap.

### `renderer3d-graph-passes`

The render-graph row's other open half (ADR-0100): `Renderer2D::render_frame`
drives its world and UI passes through `render::RenderGraph`, but `Renderer3D`
still runs its shadow, main, and post sequence by hand, so the 3D path cannot
benefit from pass ordering or culling.

**Done when** `Renderer3D`'s shadow, main, and post passes are declared on a
`render::RenderGraph` (shadow feeding main, main feeding post) and run through
`run()`, with a test proving the observed order is shadow, main, post and that
the draw counts are unchanged from the hand-ordered path.

### `per-object-shadow-casting`

The shadow-map row (ADR-0014) leaves a per-object shadow flag open, recorded
there as "the first thing a user will want for a large ground plane": the
single-cascade map covers the whole scene, so a large floor plane stretches it
over the world and starves the objects whose shadows are actually seen, and the
floor's own shadow is never visible because the sun is above it.

**Done when** a mesh can stop casting while it still draws, a non-caster is left
out of the shadow-map fit as well as the draw, the flag defaults to casting so
every existing scene is unchanged, and a test proves a non-casting mesh draws
without becoming a shadow caster.

Landed as a `casts_shadow` bool on `MeshRenderer3D` and
`SkinnedMeshRenderer3D`, default true, reflected and serialized beside
`specular` ([ADR-0150](adr/0150-per-object-shadow-casting.md)). A non-caster is
skipped when the shadow pass builds the light's orthographic fit, so a large
ground plane no longer widens the map, and it is skipped in both shadow draws
(the static batch loop and the per-instance skinned loop). The flag is part of
the batch merge key, so a caster and a non-caster of one mesh never share a
batch and the pass can drop a whole batch; the main pass draws every batch, and
receiving is unchanged, so a non-casting floor still receives the shadows the
props cast onto it. Tests prove a non-casting mesh draws but adds no caster, a
scene whose only mesh does not cast runs zero casters, and the flag round-trips
through serialization (a false reaches the renderer; an old document with no key
keeps the true default). A `receives_shadow` flag stays deferred, as it has
nothing to switch off until a second material path exists.

### `render-graph-target-resize`

The render-target ownership row (ADR-0100) leaves resizing open: an owned target
is allocated once, so a window resize or an editor panel resize leaves a target
sized for the old viewport and the image is stretched or clipped.

**Done when** re-declaring a target with new dimensions and re-allocating the
graph rebuilds it at the new size, with a test proving a target's `width()` and
`height()` follow the new description and that a second `allocate()` at the same
size reuses nothing stale.

### `render-graph-barriers`

The render-graph row (ADR-0100) reasons about read/write *names* but emits no
barriers: two passes that write the same resource, or a write followed by a read
of the same name, are ordered only if the caller declared a dependency by hand.

**Done when** the graph derives an ordering edge from a write-then-read (or
write-then-write) of the same resource and `order()` places the producer first
without an explicit `add_dependency`, with a test proving the derived edge orders
two passes and that an unrelated pair keeps its declared order.

Landed as a derivation inside `order()` ([ADR-0128](adr/0128-render-graph-derived-edges.md)).
For each resource the first live pass that writes it is the producer and every
other live pass that reads or writes the name runs after it, so write-then-read
and write-then-write both order the producer first with no hand-declared edge. A
read-modify-write pass produces no self-edge, and a derived edge between two
passes the caller already ordered is dropped so a declared order still wins; a
cycle made only of derived edges is reported.

### `render-graph-timings`

The render-graph row (ADR-0100) profiles each pass as `pass/<name>` but the graph
exposes no way to read those timings back, so a caller cannot find which pass
dominates a frame.

**Done when** the graph exposes the last run's per-pass times, taken from the
profiler frame report, keyed by pass name, with a test that runs a graph under a
real profiler frame and reads a named pass's time back.

Landed as a readback on the graph ([ADR-0129](adr/0129-render-graph-pass-timings.md)).
`run()` now records `last_pass_timings()` — one `PassTiming{name, duration_ms}`
per pass, in run order — by reading each pass's `pass/<name>` scope out of the
profiler frame in progress during the run. It is a query over the frame `run()`
executes inside, not a second recording, so it never disagrees with a
`FrameReport`; it is empty when the run is outside a profiler frame, and
`clear()` drops it with the passes.

### `physics3d-ccd`

The 3D refinement row (ADR-0043) leaves continuous collision detection open, as
2D once did, so a fast 3D body (a thrown object) tunnels through a thin wall
between steps.

**Done when** a test fires a small body at a thin static wall fast enough to pass
through it in one step and proves it is stopped at the surface, while a slow body
behaves exactly as before.

Landed as a swept pass on the 3D solver
([ADR-0130](adr/0130-physics3d-continuous-collision.md)).
`physics3d::sweep_shape` is the 3D Minkowski slab test, and
`Physics3DSystem::apply_continuous_collisions` runs after integration and before
the discrete solver: it sweeps each awake dynamic body that moves more than its
own size in one step against static geometry, clamps the motion to the first
touch, and removes the velocity into the surface. A contact already present at
the start of the sweep is left to the discrete solver, so a resting or sliding
body is unaffected; `continuous_hit_count()` reports whether the pass fired.

### `physics2d-rotational-ccd`

The 2D refinement row (ADR-0037) leaves sweeping a *rotating* body open: linear
CCD is done, but a body spinning fast enough to sweep its corners through a wall
between steps still passes through.

**Done when** a test spins a long thin body fast enough that an end would cross a
thin static wall in one step and proves the contact is found, while the same body
without spin behaves as the linear sweep already does.

Landed as an angular sweep in `Physics2DSystem::apply_continuous_collisions`: the
turn is cut into substeps, the shape bounds at sampled orientations are unioned
to bound the corner arc, and the first substep whose bound reaches a static
target clamps the turn there and sheds the spin. Only boxes are swept for spin
(a circle cannot tunnel by rotation alone), and a contact present at the start of
the turn is left to the discrete solver, so a body resting on the surface it
spins against is unaffected. The rotation each body had before integration is
kept alongside its previous position. Tests spin a long thin bar a half-turn in
one step past a ledge only its tips' arc reaches and prove the turn is clamped
short of the half-turn (without the sweep it reaches `rotation pi`), and that the
same bar with no spin is still stopped by the linear sweep. The ADR-0037
consequence that said fast rotation still tunnels is corrected.

### `physics3d-rotational-ccd`

The 3D refinement row (ADR-0043, ADR-0130) leaves sweeping a *rotating* body
open, the counterpart of the 2D row above: linear CCD is done, but a long thin
box spinning fast enough to sweep its corners through a wall between steps still
passes through, because its centre barely moves and neither the discrete pass nor
the linear sweep looks at the arc a corner traces.

**Done when** a test spins a long thin body fast enough that an end would cross a
thin static wall in one step and proves the contact is found, while the same body
without spin behaves as the linear sweep already does.

Landed as an angular sweep in `Physics3DSystem::apply_continuous_collisions`,
mirroring the 2D pass: the turn is cut into substeps, the orientation bounds at
sampled intermediate orientations are unioned to bound the corner arc, and the
first substep whose bound reaches a static target clamps the turn and sheds the
spin. Only boxes are swept for spin (a sphere's shape is orientation-invariant
and cannot tunnel by rotation alone), and a contact present at the start of the
turn is left to the discrete solver, so a body resting on the surface it spins
against is unaffected. The orientation each body had before integration is kept
alongside its previous position. Tests spin a long thin bar a half-turn in one
step past a ledge only its tips' arc reaches and prove the turn is clamped short
of it (without the sweep it spins on past the ledge), and that a spinning sphere
never fires the pass ([ADR-0149](adr/0149-physics3d-rotational-ccd.md)).

### `physics-more-joints`

The physics refinement rows (ADR-0037, ADR-0043) leave the joint set minimal
(a distance/pin joint), so a ragdoll or a hinge cannot be built.

**Done when** a hinge joint (two bodies sharing an anchor, with one rotation
axis) is solved and a test proves a body hanging from a static anchor swings
about the axis and comes to rest hanging below it, while the existing joint types
are unchanged.

Landed as `RevoluteJoint3D`: two bodies share an anchor, their relative
translation is removed and their relative rotation is left free, so one body
swings about the shared point -- a pendulum, a wheel on an axle, a ragdoll limb.
It names its bodies by node id like `DistanceJoint3D` and serializes as a stable
reference; the system gathers both joint types in one scene-walk and links their
ends into the same islands ([ADR-0043](adr/0043-physics3d-angular-dynamics.md)).
The row builder already carried angular terms, so a local anchor off a body
centre couples the constraint to rotation with no new solver machinery, and the
reflection type is registered so the joint round-trips. The done-when test hangs
a point mass from a static pivot by a local anchor one unit off its centre and
proves it swings down and comes to rest hanging below the pivot at the pinned
radius (removing the joint lets the mass free-fall, which the test catches), with
the existing distance-joint behaviour unchanged.

Extended since with the rest of the set, in both worlds
([ADR-0134](adr/0134-extended-joint-set.md)): a fixed (weld) joint holds a
captured relative pose, a prismatic (slider) joint leaves one axis of sliding
free, and the distance joint gained `min_length`/`max_length` bounds so it can be
a rope, a leash, or a slack line. Each kind is one component with a parameter
struct decoupled from the maths, registered with reflection, gathered in the same
scene-walk, and linked into the islands.

Motors, limits, and breaking then completed the joint model
([ADR-0135](adr/0135-joint-reactions-and-breaking.md)). A revolute joint takes a
motor (a target speed and a maximum torque), a prismatic joint takes a motor
(a target speed and a maximum force), and both take translation limits that hold
the slide between a lower and an upper bound. A joint also reports the reaction
it carried -- the net force and torque on its second body and the largest
single-row force, in force units, via `joint_reaction(body_a, body_b)` -- and
snaps when that peak exceeds `break_force` or the torque exceeds `break_torque`,
with `broken` clearing to re-arm. A joint with both thresholds at zero never
breaks, so the frozen default is unchanged, and the tests pin a hanging 2 kg bob
at ~19.6 N and a rod breaking under a 5 kg load.

### `audio-pack-streaming`

The `fork_pack` polish row (ADR-0030) leaves streaming open: a large pack is
fully read into memory at load, so a big audio asset set inflates the resident
set even when most of it is never played.

**Done when** a pack can be opened without reading every payload and a single
entry read on demand, with a test proving an entry reads back byte-identical to
the fully-loaded read and that opening a pack does not touch payload bytes.

Landed as an index open plus an on-demand payload read
([ADR-0131](adr/0131-pack-index-and-on-demand-payloads.md)). `PackFile` gained
`parse_header` (the fixed header alone), a `parse_index` that validates entry
spans against the true container size even when only the header and index are in
memory, and `decode_payload` (the half of `read_payload` that needs no
container). `fe::fs` gained `read_binary_file_range` and `file_size`.
`PackSource::open` now reads the header, then the header and index together, and
materialises a single entry's span on first read, memoising the last payload.
The whole-file path is unchanged, and the format is untouched, so a streaming
reader and a whole-file reader accept the same bytes. Tests prove an index open
leaves every payload empty, that an entry reads back byte-identical to the
whole-file parse (stored and compressed), and that a corrupt payload fails on
read rather than at open.

### `scene-prefab-instancing`

The scene row leaves prefab instancing open: a repeated object (a bullet, a
tile's decoration) is a full node subtree each time, so a scene with many copies
costs memory and load time proportional to the count.

**Done when** a prefab can be declared once and instantiated many times, with a
test proving two instances share the prefab's definition but carry independent
per-instance transforms, and that editing one instance leaves the other
unchanged.

Landed as `serialization::Prefab` ([ADR-0133](adr/0133-prefab-instancing.md)).
A prefab is a scene fragment, not a second format: `capture` serialises the
chosen subtree with the scene serializer's own writer and `instantiate` reads it
back with the same reader, appended to a live scene, so a component that persists
is one that instantiates with no per-type work in the prefab code. Instances are
independent because their identities are -- instantiation gives every node and
component a fresh id and rewrites the intra-prefab references (a joint's
`body_a`/`body_b`) to the new ones, while resource references, which name a shared
asset, are left alone. Tests prove two instances share the definition but carry
independent transforms, that editing one instance's sprite leaves the other and
the definition unchanged, that an instance's joint points at its own bodies
rather than the definition's, that a prefab round-trips through its own document,
and that an empty prefab reports an error and leaves the scene untouched.

### `contact-event-geometry`

A contact event says which two nodes touched but not where, so a listener that
wants to spawn an effect at the point of impact has to re-run the narrow phase.

**Done when** a Begin event reports the world-space contact point and the normal
of the touch, with a test proving a box resting on the floor reports a point on
the floor's top face and a circle reports one on the face it landed on.

Landed as `Contact2D::point` plus `ContactEvent::point`/`normal`
([ADR-0140](adr/0140-contact-event-geometry.md)). Each 2D narrow-phase test
computes one representative point: the centre of the overlap span on the
separating axis for boxes, and halfway between the surfaces for a circle. The
`BodyPair` key carries the point and normal alongside the ids, so the sort and
diff see the same key as before and the frozen contact stream is unchanged; the
normal is flipped to run from `pair.first` to `pair.second`. Tests pin a box
resting on the floor reporting a point on its top face at y = 0 with a vertical
normal, and a circle landing on the floor reporting a point near its x.

### `physics-body-forces`

The force and impulse rows (ADR-0136, ADR-0137) leave a body's motion inputs
thin: a body can be pushed by a per-step force or a one-shot impulse, but its
relation to gravity is still a switch, so a balloon, a moon, or a paper plane
cannot be expressed as a property.

**Done when** a body can scale the world gravity it feels, with a test proving a
body at scale 2 falls twice as far as a normal one in the same steps and a body
at scale 0 does not fall at all, and the value round-trips through the
serializer.

Landed as `RigidBody2D::gravity_scale` and `RigidBody3D::gravity_scale`
([ADR-0139](adr/0139-per-body-gravity-scale.md)). Integration multiplies world
gravity by the scale inside the existing `affected_by_gravity` check, so the
boolean still gates the whole term and a scale of 1.0 is the frozen default. A
negative scale lets a body rise, and 0.0 is a composable weightless. The field is
registered with the reflection registry and round-trips through a scene file in
both worlds. Tests pin a 2x body falling twice as far as a 1x body over the same
steps, a 0x body not falling, and the 2D and 3D round trips.

### `ui-scroll-and-masks`

The in-game UI row (ADR-0058) leaves scrolling and clipping open: a list longer
than its panel has no scroll, and a child drawn past its parent's bounds is not
clipped, so a menu overflows its frame.

**Done when** a layout node can clip its children to its rect and offset them by
a scroll value, with a test proving a child outside the rect is culled and one
inside is offset by exactly the scroll amount.

Landed as a clip on the container plus a scissor on the RHI
([ADR-0132](adr/0132-ui-clipping-and-scrolling.md)). `UiElement` gained `clip`
and `scroll`; the layout walk carries a design-space clip region down the tree,
culls a wholly-outside child with its subtree, shifts a clipping container's
children by `-scroll`, and records the region on each resolved element. `hit_test`
consults that region, so a partly-scrolled element is hittable only where it is
visible. `rhi::ScissorRect` and `Device::set_scissor` are new, `SpriteInstance`
carries the clip per instance, and `Renderer2D` splits a batch when the clip
changes and scissors each. The backend clamps a scissor to the framebuffer's
edges, so a panel taller than the frame paints its visible part instead of
nothing. Both fields are registered for reflection and round-trip through a
scene file, so a saved panel reopens clipped and scrolled. Tests prove the cull,
the exact scroll offset, the nested-clip intersection, the batch split, the
scene round trip, and — under a real GL context — that the scissor actually cuts
a pixel the unclipped control paints.

### `joint-position-motors`

The joint motors (ADR-0153) drive a *rate*: a revolute motor drives a target
speed and a prismatic motor drives a slide speed, each clamped to a maximum
force or torque. That is a wheel or a piston, not a servo. A robot arm that holds
a pose, a door held ajar, a lift that holds a floor, or a turret tracking a
bearing all need the joint to drive a *position*: apply whatever torque it takes
(up to a maximum) to reach and hold it against gravity or a load. ADR-0154 named
this as the one remaining refinement — "a position/spring motor target remains."

**Done when** a revolute joint and a prismatic joint each take a position target
that drives the joint towards an authored angle or translation with stiffness and
damping gains, clamped to the joint's maximum force/torque, in both 2D and 3D;
the mode is off by default so an existing scene is unchanged; and a test proves a
motor with a target holds a joint against gravity where the same joint with no
target falls, with the fields round-tripping through the serializer.

Landed as `motor_use_target`/`motor_target_angle`/`motor_stiffness`/`motor_damping`
on the revolute joints and `motor_target_translation` on the prismatic joints, in
both worlds ([ADR-0155](adr/0155-joint-position-motors.md)). Each joint type gets
a position builder beside its speed builder that builds the same row with a
spring bias (`stiffness * error + damping * row_velocity`), reusing the speed
motor's clamp, reaction reporting, and breaking threshold. Tests pin the row
driving the coordinate towards its target, the clamp giving way under a load it
cannot hold, a scene servo holding a joint against gravity, and the round trip.


### `pack-index-streaming`

ADR-0030 and ADR-0126 leave the pack reader's streaming story half-open: a
container can now be opened by reading only its header and index, and a payload
is materialised on demand, but a pack parsed whole (`PackFile::parse`) still
holds every entry's bytes in memory at once, so a mounted audio bank or texture
set is resident in full the moment it is read. The reader needs a way to drop
each payload's bytes and keep only its span, so the same pack that was read whole
is served with the same on-demand read the index path uses.

**Done when** a whole-parsed pack can release its entries' in-memory payloads
while keeping each entry's `payload_offset`/`payload_length`/`codec`, with a test
proving an entry read after the release returns byte-for-byte the same bytes it
returned before, a compressed entry still decompresses, and a malformed span is
still rejected rather than read as garbage.

### `pack-file-backed-whole-parse`

The complement of the item above: today a caller who wants on-demand payloads
must call `PackFile::parse_index` and hand the container path to `PackSource`
separately, so a whole-file parse always keeps its bytes. The two-step is easy to
get wrong — the pack and the container path must agree, and nothing checks that
the path is the file the index came from.

**Done when** a pack read whole from a path can be re-pointed at that path for
on-demand payload reads, with a test proving a payload read after the re-point
comes from the container (the in-memory copy dropped) and equals the bytes from
the original parse, and that a re-point at a truncated or wrong-version container
fails the read with an error rather than returning a stale in-memory copy.

### `audio-bus-mute-solo`

ADR-0034 defers hierarchical buses, mute/solo state, and per-bus effect chains;
the first of those is the cheapest and the one a game's settings menu wants
first. An `AudioBus` today carries only a `gain`, so a designer who wants a
"Mute" toggle or an "Solo" audition must overwrite the authored gain and lose it.

**Done when** an `AudioBus` carries an independent `mute` flag and a `solo` flag,
a muted bus contributes silence while keeping its authored `gain`, a soloed bus
silences every non-soloed bus, and both are opt-in (no mute, no solo) so an
existing scene mixes unchanged, with a test proving a muted bus's voice is silent
and its `gain` is intact after unmuting, and a soloed bus silences the others.

### `audio-pan-smoothing`

ADR-0099 leaves a pan that crosses the listener in a single frame unsmoothed: the
pan the mixer computes is a pure function of the current geometry, so a source
that passes the listener snaps from hard left to hard right between two frames
and clicks.

**Done when** a voice's recorded pan is rate-limited toward the freshly computed
pan, with a time constant the mixer owns, and a test proving a source teleported
from the far left to the far right moves its recorded pan by a bounded step per
frame rather than jumping the full span, while a source whose pan is already at
its target is unchanged.

### `audio-distance-model-rolloff`

ADR-0099 names a listener "distance model" other than inverse-distance-clamped as
deferred. A game that wants a linear falloff, or an exponential one, cannot
express it: the curve is hard-wired to inverse distance with a cutoff.

**Done when** the mixer's distance attenuation can be authored as a model
(inverse, linear, or exponential) with a rolloff factor, the inverse-clamped curve
is the default so an existing scene is unchanged, and a test proves each model
returns unity at the reference distance and a lower, monotonic gain as distance
grows, with the chosen model round-tripping through the serializer.

### `physics-world-point-force`

ADR-0136 and ADR-0137 leave the force and impulse forms taking an offset in the
body's *local* frame: a caller with a world contact point must subtract the
body's centre and rotate into the local frame by hand, and nothing stops a caller
from passing a world point as if it were local.

**Done when** a rigid body takes a force at a *world* point that internally
converts to the local offset and applies the same force plus torque the
local-offset form would, in both 2D and 3D, with a test proving a force at the
body's centre equals the same force at a world point coincident with the centre,
and a force at an off-centre world point spins the body the same way the
equivalent hand-computed local offset does.

### `physics-break-event`

ADR-0135 leaves a broken joint with a diagnostic-free hole: the joint's `broken`
flag flips, but nothing reports *that* it broke on the step it broke, so gameplay
cannot react (play a snap sound, spawn debris, mark a structure failed).

**Done when** a joint that snaps records a break event naming the joint and the
peak reaction that exceeded its threshold on the step it breaks, readable for
that step and cleared the next, in both 2D and 3D, with a test proving a joint
driven past its threshold reports exactly one break event on the snapping step
and none on the steps before or after.

### `physics-per-collider-restitution-threshold`

ADR-0138 leaves the restitution velocity threshold a single global value per
world, so a material that wants a different threshold than the default has no
per-collider override — the friction and restitution *combine* rules are
per-collider, but the threshold is not.

**Done when** a collider can author its own restitution velocity threshold, with
the world value as the fallback when the collider does not set one, so an
existing scene is unchanged, and a test proving a collider with a high threshold
reports no bounce where a collider with the default does, with the field
round-tripping through the serializer.

### `character-jump-buffer`

ADR-0152 adds coyote time but names the jump *buffer* — the mirror feature — as
not added: a press made a moment *before* landing is forgotten, so a player who
mashes jump just before touching down gets no jump, which reads as an input drop.

**Done when** `CharacterController3D` carries a `jump_buffer` window in seconds
that remembers a jump press for that long and fires it on the first frame the
character is grounded, zero disables it so behaviour is unchanged, and a test
proving a press made while airborne a moment before landing jumps on the landing
frame, while a press made long before landing is not remembered.

### `ui-scroll-clamp-and-inertia`

ADR-0132 lands clipping and scrolling but leaves a scroll value unclamped: a list
scrolled past its content or in the negative direction shows blank space, and
there is no momentum, so a flick stops dead.

**Done when** a scrolling container clamps its scroll to its content extent (zero
to content minus viewport, never negative, and zero when the content fits), with
a test proving an over-scrolled list clamps to the end, a negative scroll clamps
to zero, a list shorter than its viewport reports zero scroll, and the clamp is
applied on the resolved layout so `hit_test` and drawing agree with it.

### `physics-face-contact-support-point`

The 2D and 3D solvers built their contact point from body A's centre along the
contact normal, so a box landing anywhere but over A's centre line got a lever arm
as long as its distance to A's middle. For a small box on a wide floor that lever
arm inflated the effective mass, the impact impulse could no longer cancel the
fall, and the body sank while spinning at ~15 rad/s -- a player dropping onto any
floor away from the world origin fell through it.

**Done when** a box dropped away from a floor's centre comes to rest on it without
spinning, in both 2D and 3D, and a body whose centre hangs past a ledge still tips
off rather than floating.

### `ui-wheel-scroll`

`InputState` has carried a wheel/trackpad delta since the platform layer landed,
and nothing in the UI consumed it: a list panel could be scrolled only by a script
setting `UiElement::scroll`, so a player could not scroll a menu, an inventory, or
any list longer than its frame. The clamp the layout applies was a local, so a
caller that overshot had its value silently clamped on the way out and then had to
scroll back through the overshoot before anything moved.

**Done when** the wheel over a panel scrolls it, stops at the end of its content,
and moves the panel around it once an inner list has reached its own end; and the
layout reports each element's scroll range so the stored offset is the clamped one.

### `render-graph-target-alias-verify`

ADR-0100 aliases two render targets onto one slot when their lifetimes do not
overlap, keyed on identical descriptions, but nothing verifies the aliased pair
truly do not overlap: a mis-declared lifetime would silently share one buffer and
show a torn frame.

**Done when** `RenderGraph` can report which targets share a slot, with a test
proving two targets whose lifetimes do not overlap are reported as sharing one
slot, two whose lifetimes *do* overlap are given separate slots, and a resize
that re-describes one target re-aliases (or un-aliases) it correctly.

### `ui-focus-navigation-wrap`

Directional focus navigation stops dead at the edge of the focus set:
`UiFocusSystem::next_stop` returns -1 when nothing lies ahead, so a short menu
forces the player to reverse direction and a d-pad on a two-item pause menu feels
broken.

**Done when** `set_wrap_navigation(true)` makes a direction pressed at an edge
move focus to the stop at the opposite edge (Down on the last stop moves to the
first, Up on the first moves to the last), the default stays non-wrapping, and a
test proves both cases for a three-button column.

### `ui-focus-repeat-tuning`

The auto-repeat cadence for a held direction is a private 0.25 s constant with no
way to change it and no way to turn repeat off, so a caller cannot tune a menu to
its own feel or make a list that moves once per press.

**Done when** `UiFocusSystem` exposes the repeat interval, a positive value
repeats focus movement at that cadence, zero disables repeat while the initial
press still moves once, and tests assert both against a held Down key.

### `sprite2d-flip`

A `Sprite2D` can select a sub-rectangle of its texture but cannot mirror it, so a
character walking left has to carry a second texture or a script has to author a
flipped UV rect by hand.

**Done when** `Sprite2D` carries `flip_x`/`flip_y`, extraction swaps the U (or V)
endpoints of the emitted instance's uv rect, a flipped sprite draws the same quad
with mirrored sampling, the defaults are false and leave existing output
unchanged, and a test asserts the four uv endpoints.

### `camera2d-pixel-snap`

A 2D camera that moves by fractional world units makes pixel art shimmer, because
`view_projection` translates by whatever the node position is and there is no way
to ask it to land on whole pixels.

**Done when** `Camera2D` has an opt-in snap flag, when set the view translation is
rounded to the nearest whole pixel at the target viewport (rotation and zoom
unchanged), the default is off and existing matrices are unchanged, and a test
asserts an integral translation for a fractional position.

### `text-label-tracking`

`TextLabel` lays glyphs out at their font advances with no letter-spacing control,
so a title or a HUD caption cannot be tightened or opened up without editing the
atlas metrics.

**Done when** `TextLabel` has a `tracking` value in world units added after each
glyph's advance, `measured_width()` includes it, extraction offsets each glyph by
the accumulated tracking, zero is the default and existing output is unchanged,
and a test asserts a two-glyph label's second glyph and measured width at a
non-zero tracking.

### `render-graph-pass-disable`

A pass can only be removed by rebuilding the graph, so a feature that wants to
turn a pass off for one frame (an effect toggle, a debug view) has to reconstruct
its declarations and loses the stable order.

**Done when** `RenderGraph` can mark a declared pass disabled and re-enable it,
the run order omits disabled passes while leaving the order of the rest
unchanged, a disabled pass's resource accesses stop creating dependencies (so its
producer and consumer re-derive), and a test proves both the omission and the
re-derived order.

### `collider-enabled-flag`

`Collider2D` and `Collider3D` are always active once attached, so disabling a
hitbox (a dead enemy, a door that opens) requires removing the component and
remembering how to rebuild it.

**Done when** both collider components carry `enabled` (default true), the 2D and
3D broadphase and solver skip a disabled collider entirely (no contacts, no
triggers, no response), re-enabling restores collisions on the next step, and a
test proves a disabled collider passes through a body that an enabled one stops.

### `input-text-events`

`InputState` reports key edges but no text, so a game cannot read what the player
typed for a name entry or a cheat code; a key code is not a character once
modifiers and layouts are involved.

**Done when** `InputState` accepts a codepoint text event, exposes the frame's
accumulated text in order, clears it on `begin_frame`, the GLFW backend forwards
character callbacks, and a test proves two codepoints arrive in order and are
gone the next frame.

### `audio-source-start-offset`

An `AudioSource` always starts at sample zero, so a game cannot resume a sound,
start a music loop at a downbeat, or randomise an impact's entry point.

**Done when** `AudioSource` carries a start offset in seconds (clamped to the
clip length), a play request begins reading there, an offset past the end is
documented and handled rather than reading out of bounds, the default zero leaves
playback unchanged, and a test asserts the first mixed sample for a non-zero
offset.

### `scene-node-reparent-preserve-world`

A node moved under a new parent keeps its local transform, so it jumps in world
space; `add_child` detaches and reattaches without a way to preserve where it
was.

**Done when** `Node` exposes a reparent that preserves world position, rotation,
and scale by rewriting the local transform against the new parent, the old and
new parents' child lists are updated, a reparent to the same parent is a no-op,
and a test asserts the world matrix is unchanged.

### `sprite2d-pivot`

A sprite quad is always centred on its node's origin, so a character whose feet
should sit on the node's position, or an icon that should hang from its
top-left corner, needs a second child transform offset by half the sprite, which
goes stale as soon as the size changes.

**Done when** `Sprite2D` carries a normalised pivot (default `{0.5, 0.5}`),
extraction offsets the instance's world matrix so the pivot lands on the node
origin, values outside [0, 1] are documented as allowed and move the quad
further, the default leaves an existing sprite's world matrix unchanged, the
pivot is reflected so it round-trips through a scene file, and a test asserts the
world-space position of the pivot corner for a corner pivot and that the default
reproduces the old output.

### `text-label-multiline`

`TextLabel` lays out exactly one line, so a dialogue box, a wrapped hint, or a
two-line menu entry has to be several labels positioned by hand and re-positioned
whenever the font size changes.

**Done when** a `\n` in the text starts a new line at the same pen X with the
baseline advanced by `size * line_height`, `measured_width()` reports the widest
line, alignment applies per line, `line_height` defaults to 1.0 so a single-line
label's instances are byte-identical, and a test asserts the second line's first
glyph sits below the first line's and is left-aligned with it.

### `sprite-animation-finish-event`

A non-looping `SpriteAnimator` stops on its last cell and nothing reports it, so
a one-shot animation (an attack, a death, a pickup) cannot drive what happens
next without the game polling the sprite's UVs every frame.

**Done when** `SpriteAnimationSystem` records the animators that finished during
the most recent update as a queryable count plus the finishing nodes, a looping
animator never finishes, a finished animator is reported once and not again on a
later update, and a test drives a two-frame one-shot past its end and asserts the
report and its absence on the next frame.

### `audio-source-fade`

A source starts and stops at full gain, so a music change or a pickup clicks; a
game that wants a fade has to ramp the gain itself each frame and cannot express
a fade-out at all, because stopping releases the voice immediately.

**Done when** `AudioSource` carries fade-in and fade-out durations in seconds, a
play request ramps the gain from zero over the fade-in, a stop ramps down over
the fade-out before the voice is released, zero (the default) leaves the current
behaviour, and a test asserts the mixed level of a faded-in source rises across
the ramp and reaches the authored gain afterwards.

### `camera2d-follow`

A `Camera2D` sits wherever its node is, so following a player means a gameplay
script copying a position every frame; there is no deadzone and no smoothing, so
the camera is either welded rigidly to the body or jitters with it.

**Done when** a `Camera2DFollow` component names a target node, a smoothing time,
and a deadzone rectangle, a system moves the camera node toward the target with
frame-rate-independent exponential smoothing, a target inside the deadzone leaves
the camera still, the target itself is not modified, and a test proves the camera
converges toward a target outside the deadzone and does not move for one inside
it.

### `tilemap-animated-tiles`

A tilemap draws one static cell per coordinate, so water, a torch, or a portal
cannot animate without the game rewriting the map's cells every frame and losing
the authored level.

**Done when** the tileset carries an animation for a tile index (an ordered list
of tile indices and a frames-per-second), extraction resolves the current frame
from a clock advanced by the update, a tileset with no animation leaves the UVs
unchanged, and a test advances the clock and asserts the drawn cell changes and
wraps back to the first frame.

### `ui-element-rotation`

Every UI quad is axis-aligned, so a rotated badge, a compass needle, or a
spinning icon cannot be drawn inside a canvas without dropping to a world-space
sprite that ignores the canvas scale and the UI layer.

**Done when** `UiElement` carries a rotation in radians (default zero) applied
about the element's own centre in the extracted instance's world matrix, the
canvas scale and anchors still apply, the default leaves an existing element's
matrix unchanged, and a test asserts the extracted quad's corners rotate about
its centre by the requested angle.

### `cursor-capture-and-hide`

The window has no cursor mode, so a game cannot hide the pointer for a cinematic
or capture it for mouse-look; the OS pointer always sits over the canvas.

**Done when** the platform contract exposes a cursor mode (normal, hidden,
locked) on the window, the null backend records it so a test can read it back,
the GLFW backend implements all three, the web backend maps hidden and locked
onto the browser's cursor and pointer-lock APIs, and a test proves the mode
round-trips through the null backend and that a rejected request is reported
rather than silently ignored.

### `audio-doppler`

A moving source has no pitch shift, so a car or a projectile sounds the same
going away as coming toward the listener; the 3D slice's roadmap row names
Doppler as left open.

**Done when** `AudioSource` carries a velocity, the mixer derives a playback-rate
factor from the source and listener velocities and a configurable speed of
sound, a zero velocity (the default) leaves playback unchanged, and a test
asserts the factor is below one for a receding source, above one for an
approaching one, and exactly one at rest.

### `camera2d-screen-shake`

An impact cannot kick the camera: a game that wants a hit to shake the view has
to jitter the camera node itself, which then fights the follow logic and leaks
the jitter into anything else parented to it.

**Done when** `Camera2D` carries a shake magnitude and a decay rate, the camera's
`view_projection` adds a deterministic offset that shrinks with the remaining
trauma and returns exactly to zero when trauma is exhausted, the node's own
transform is never modified, and a test asserts a fresh shake moves the view, the
same trauma produces the same offset twice, and an exhausted shake reproduces
the unshaken matrix exactly.

### `window-fullscreen-mode`

The window contract has no fullscreen control, so a game cannot offer a
borderless fullscreen toggle and a phone build cannot ask the browser to fill the
screen; the caller would have to reach past the platform seam.

**Done when** the platform contract exposes a fullscreen request (enter and
leave) on the window, the null backend records the accepted state so a test can
read it back, the GLFW backend maps it onto the monitor's video mode, the web
backend maps it onto the browser's fullscreen API, and a test proves the state
round-trips through the null backend and that a backend which cannot honour the
request reports an error instead of silently ignoring it.

### `audio-master-volume`

Every voice mixes at its own gain, so a game's pause menu cannot duck the whole
mix; lowering the volume means walking every playing source and remembering the
old gain to restore it.

**Done when** the mixer carries a master gain that scales every mixed sample, the
default of one leaves existing output byte-identical, a master gain of zero
produces silence while the voices keep advancing, and a test asserts a mixed
level scales by the master gain and returns to its previous value when the gain
is restored.

### `camera2d-zoom-clamp`

A `Camera2D` zoom is unbounded, so a pinch or a script can drive it to zero or
negative and invert or collapse the view; a game that wants limits has to guard
every assignment.

**Done when** `Camera2D` carries an optional minimum and maximum zoom, a request
outside the range is clamped to the nearest bound, an unset range leaves the
authored zoom untouched, and a test asserts the clamped zoom appears in the
view-projection matrix and that the default configuration accepts the same zoom
as before.

### `ui-element-opacity`

Every UI quad draws at full alpha, so fading a panel or a whole menu means
editing the colour of each element; there is no per-element opacity that composes
with the authored tint.

**Done when** `UiElement` carries an opacity in the range zero to one (default
one) multiplied into the extracted instance's colour, an opacity of one leaves
the existing instance unchanged, and a test asserts a half-opacity element's
extracted colour has half the authored alpha while its position and size are
unchanged.

### `sprite-animation-speed`

A `SpriteAnimator` advances at the clip's authored frame rate only, so a slow
walk and a fast run cannot share one clip and a hit-stop cannot freeze a sprite
without stopping the whole system.

**Done when** a `SpriteAnimator` carries a playback-rate multiplier (default
one), the update advances its clock by the frame delta scaled by that rate, a
rate of zero holds the current frame, and a test advances the same elapsed time
at half and double rate and asserts the frame index advances half and twice as
far respectively.

### `scene-node-active-flag`

Every node in the scene is updated and drawn, so hiding a subtree means
detaching it and remembering where to put it back; a disabled enemy still ticks
and still renders.

**Done when** a node carries an active flag (default true), an inactive node and
its descendants are skipped by the update and the render traversal, the node's
own transform and children are preserved, and a test deactivates a parent and
asserts its child's update does not run and its draw is absent while reactivating
the parent restores both.

### `text-label-max-width-ellipsis`

A text label lays out every glyph it is given, so a long name overflows its
panel; there is no way to fit a label to a width and show that it was truncated.

**Done when** a text label carries an optional maximum width in layout units, the
layout stops adding glyphs before the width is exceeded and appends a single
ellipsis glyph when it truncated, a label that fits is laid out unchanged, and a
test asserts the measured width stays within the limit and the final glyph is
the ellipsis only for the truncated case.

### `camera2d-bounds-clamp`

A `Camera2D` follows its node anywhere, so a body walking to the level's edge
drags the view past the map and shows empty space beyond it.

**Done when** `Camera2D` carries an optional world-space bounds rectangle, the
view translation is clamped so the visible box stays inside it when the box is
smaller than the bounds, an unset (zero-size) bounds leaves the view untouched,
and a test asserts a target outside the bounds keeps the visible box inside them
while a camera already within them is unchanged.

### `tilemap-layer-offset`

A tilemap draws at its node's transform only, so a parallax background cannot
scroll at a different rate from the foreground without a second node per layer
and a script moving each one.

**Done when** a `Tilemap` carries a draw offset in world units applied during
extraction, the default zero leaves every extracted instance exactly as before,
and a test asserts a non-zero offset shifts every cell's instance position by
that amount while a zero offset reproduces the old output byte for byte.

### `physics2d-velocity-clamp`

A 2D body's linear velocity is unbounded, so a stack of impulses or a bad script
can fling it through the level in a single step.

**Done when** a 2D rigid body carries a maximum speed, the world clamps the
velocity magnitude after integration while leaving its direction intact, a
default of zero disables the clamp, and a test asserts a body launched faster
than the limit ends the step at the limit while one below it is untouched.

### `scene-node-tag-query`

Finding gameplay nodes means walking the whole graph and comparing names, which
is fragile when several nodes share a name and cannot express "all enemies".

**Done when** a node carries an optional tag string and `Scene` offers a query
returning every node with a given tag in scene order, an empty tag matches
nothing, and a test asserts the query returns exactly the tagged nodes and omits
the untagged ones.

### `audio-source-loop-region`

A looping `AudioSource` repeats the whole clip, so a music track with an intro
cannot loop only its body and a footstep cannot skip its attack transient.

**Done when** `AudioSource` carries loop start and end offsets in seconds, a
looping source wraps from the end back to the start, the default zero-length
region loops the whole clip as before, an out-of-range region is clamped to the
clip rather than reading out of bounds, and a test asserts a non-zero region's
read position wraps to the start instead of to sample zero.

### `sprite2d-nine-slice`

Scaling a panel sprite stretches its borders, so a UI box built from one texture
distorts its corners and its outline thickness with the panel size.

**Done when** `Sprite2D` carries a nine-slice border (four edge insets in
texels), extraction emits nine instances with the corners unscaled and the edges
and centre stretched between them, a zero border leaves the single stretched
quad exactly as before, and a test asserts a bordered sprite produces nine
instances whose corner quads keep their authored texel size.

### `tilemap-tile-flip`

A tile can only draw in its authored orientation, so a mirrored wall or a
flipped ground tile needs a duplicate in the tileset.

**Done when** a tilemap cell carries horizontal and vertical flip flags applied
to the tile's UVs during extraction, a cell with no flags keeps its UVs
unchanged, and a test asserts a flipped cell's UV rectangle is mirrored on the
requested axis and an unflipped cell is identical to before.

### `camera2d-follow-offset`

A follow camera always centres the target, so framing a player slightly above
the centre or leading a side-scroller in the direction of travel means moving
the target node or adding a second rig between the camera and the body.

**Done when** `Camera2DFollow` carries a world-space offset vector (default
zero) added to the followed target's position, the deadzone is measured against
the offset point, a zero offset leaves the camera's path unchanged, and a test
asserts a camera with an offset converges to the target plus the offset while
the same rig without one converges to the target.

### `sprite-animator-ping-pong`

A sprite clip can only loop forward or stop on its last frame, so a bounce, a
pulse, or a two-frame idle has to duplicate the sheet reversed or drive the
frame from a script.

**Done when** `SpriteAnimator` carries a ping-pong mode (default off), the
update reverses the frame direction at each end without repeating the end frame,
the default leaves a looping clip advancing forward exactly as before, and a
test advances a three-frame ping-pong clip and asserts the sequence is 0,1,2,1,0
while the forward mode still produces 0,1,2,0.

### `text-label-visible-characters`

A label draws every glyph at once, so a dialogue box cannot reveal its line one
character at a time without rebuilding the string and losing the authored text.

**Done when** `TextLabel` carries an optional visible-character count (zero, the
default, means all), layout draws only the first that many source bytes and
applies its alignment and width limit to that prefix, a label with no limit lays
out exactly as before, and a test reveals a prefix of a line and asserts only
the prefix's glyphs are extracted and the last one sits at the prefix's pen
position.

### `tilemap-animation-pause`

An animated tilemap has no pause switch, so a game that freezes on a menu or for
a hit-stop must stop the whole tilemap update and remember where playback was.

**Done when** `Tilemap` carries an animation-playing flag (default true), the
update leaves `animation_time` untouched while it is false and resumes from the
same point when it is set again, and a test advances the clock, pauses, advances
twice as long, asserts the drawn frame is unchanged, then resumes and asserts it
advances from where it stopped.

### `ui-element-nine-slice`

A UI panel texture stretches with the element's box, so a bordered frame or a
rounded button distorts its corners and its outline thickness as the panel
grows.

**Done when** `UiElement` carries a nine-slice border (four edge insets in
texels) for its texture layer, extraction emits nine texture quads with the
corners unscaled and the edges and centre stretched between them, a zero border
leaves the single stretched texture quad exactly as before, and a test asserts a
bordered element produces nine texture quads whose corner quads keep their
authored texel size.

### `sprite2d-uv-rotation`

A sprite can mirror its UVs but cannot rotate them, so a tile or atlas cell
authored sideways needs a duplicate image in the sheet.

**Done when** `Sprite2D` carries a UV rotation in quarter turns (zero to three,
default zero) applied to its UV rectangle during extraction, a zero rotation
keeps the rectangle unchanged, and a test asserts each quarter turn maps the
rectangle's corners to the next rotation and that four turns reproduce the
authored rectangle.

### `physics3d-velocity-clamp`

A 3D rigid body's linear velocity is unbounded, so a stack of impulses or a bad
script can fling it through the level in a single step; the 2D body already has
a limit.

**Done when** a 3D rigid body carries a maximum speed, the world clamps the
velocity magnitude after integration while leaving its direction intact, a
default of zero disables the clamp, and a test asserts a body launched faster
than the limit ends the step at the limit while one below it is untouched.

### `tilemap-animation-speed`

Every animated tile runs at its authored frames-per-second only, so a slow torch
and a fast portal cannot share one tilemap clock.

**Done when** a `Tilemap::TileAnimation` carries a playback-rate multiplier
(default one), the update advances that animation's frame by the elapsed time
scaled by the rate, a rate of zero holds its current frame while other
animations keep advancing, and a test advances the same elapsed time at half and
double rate and asserts the chosen frame advances half and twice as far.

### `text-label-shadow`

A label cannot cast a drop shadow, so text over a busy background has to be
duplicated as a second node with its own offset and colour.

**Done when** `TextLabel` carries a shadow offset and shadow colour, extraction
emits one extra glyph quad per drawn glyph, offset by the shadow vector and
tinted by the shadow colour and drawn behind the main glyphs, a zero offset (the
default) emits no shadow quads, and a test asserts a shadowed label emits twice
the quads with the first half offset and tinted.

### `physics2d-angular-velocity-clamp`

A 2D body's angular velocity is unbounded, so a stack of torques or a bad script
can spin it arbitrarily fast; the linear velocity already has a limit.

**Done when** a 2D rigid body carries a maximum angular speed, the world clamps
the angular velocity magnitude after integration while keeping its sign, a
default of zero disables the clamp, and a test asserts a body spinning faster
than the limit ends the step at the limit while one below it is untouched.

### `physics3d-angular-velocity-clamp`

A 3D rigid body's angular velocity is unbounded, so a stack of torques or a bad
script can spin it arbitrarily fast; the linear velocity already has a limit and
the 2D body has both.

**Done when** a 3D rigid body carries a maximum angular speed, the world clamps
the angular velocity magnitude after integration while keeping its sign, a
default of zero disables the clamp, and a test asserts a body spinning faster
than the limit ends the step at the limit while one below it is untouched.

### `tilemap-cell-tint`

Every cell in a tilemap draws in the map's single colour, so a darkened cave
corner or a lit window needs its own node and its own copy of the grid.

**Done when** a tilemap cell carries an optional colour tint multiplied with the
map colour during extraction, a cell with no tint draws exactly as before, the
tint is stored beside the grid and round-trips through the grid document only
when some cell sets one, and a test asserts a tinted cell's instance colour is
the product of the two colours while an untinted cell's is unchanged.

### `tilemap-tileset-margin`

`tile_uv` assumes the tileset's tiles are packed edge to edge, so a tileset
exported with a margin around the sheet or spacing between tiles samples the
neighbouring tile's border.

**Done when** a `Tilemap` carries a tileset margin and spacing in texels (both
default zero), `tile_uv` offsets and insets each tile's rectangle by them, a
default of zero reproduces the current UVs byte for byte, and a test asserts a
map with a margin and spacing produces the expected rectangle for a known cell
in a small grid.

### `tilemap-animation-loop-count`

An animated tile loops forever, so a one-shot effect — a torch flaring out, a
door opening — has to be driven from a script that reports when it finished.

**Done when** a `Tilemap::TileAnimation` carries a loop count (zero, the default,
means forever), playback stops on the last frame after that many cycles instead
of wrapping, the returned frame stays on that last frame for later updates, and a
test plays a two-frame animation with a loop count of two and asserts it wraps
once and then holds the last frame through further updates.

### `text-label-outline`

A label cannot outline itself, so text over a bright or busy background has to be
duplicated as four offset nodes or drawn as an image.

**Done when** `TextLabel` carries an outline width and outline colour, extraction
emits one extra glyph quad per drawn glyph offset by the width in each of the
four directions behind the main glyphs, a zero width (the default) emits no
outline quads, and a test asserts an outlined label emits five times the quads of
the same label without one and that the first four are tinted with the outline
colour.

### `text-label-word-wrap`

A label either lays its line out in full or truncates it at a maximum width, so a
sentence that does not fit is cut mid-word instead of flowing onto the next line.

**Done when** `TextLabel` carries a word-wrap flag (default off), layout breaks a
line at its last space before the maximum width and continues on the next line,
a word that alone exceeds the width still truncates with the existing ellipsis,
the flag off lays out exactly as before, and a test asserts a wrapped label's
second line starts with the word after the break and its measured width stays
within the limit.

### `text-label-vertical-align`

A label is anchored at its node's origin, so centring a two-line label in a panel
means measuring the text and moving the node by hand.

**Done when** `TextLabel` carries a vertical alignment (top, middle, bottom;
default top), extraction shifts the whole laid-out block so its box meets the
anchor without changing any line's internal layout, the default leaves every
glyph where it is, and a test asserts a middle-aligned two-line label's block is
centred on the anchor while a top-aligned one is unchanged.

### `ui-element-text-wrap`

A UI element's text is one line that overflows its box, so a dialogue panel or a
tooltip has to be authored as several elements with hand-broken strings.

**Done when** `UiElement` carries a text-wrap flag (default off), layout breaks
its text at spaces to the element's content width and measures the element's
height from the resulting line count, the flag off leaves the existing single
line and its height unchanged, and a test lays out the same text with wrapping on
and off and asserts the wrapped element reports the multi-line height while every
line stays inside the content width.

---
## Backlog — not yet ordered

- Additional graphics backends (Vulkan, Metal, WebGPU) as targets demand.
- Skeletal animation, continued: the one-axis blend tree, the additive layer, the
  skeletal state machine, and the two-axis blend space have landed on the runtime,
  glTF import, and skinned draw ([ADR-0104](adr/0104-skeletal-animation.md),
  [ADR-0123](adr/0123-skeletal-state-machines.md),
  [ADR-0124](adr/0124-animation-blend-trees.md),
  [ADR-0141](adr/0141-two-axis-blend-space.md),
  [ADR-0142](adr/0142-per-layer-joint-mask.md),
  [ADR-0143](adr/0143-stacked-additive-layers.md),
  [ADR-0144](adr/0144-animation-events.md)). Additive-on-additive has landed too:
  a component carries an ordered stack of additive layers, each with its own clip,
  weight, clock, and joint mask, composed in order, and a clip now carries named
  timeline events the animation system reports on the frame playback crosses
  them, so a walk cycle can drive a footstep sound and an attack can open a live
  hitbox window -- the blend tree and blend space report the markers of every
  clip that contributes to the blend, once each, so a blended walk/run pair sounds
  one footstep. A tree feeding a tree has landed too: a blend entry may be
  another whole tree, evaluated recursively with a depth cap, so a character with
  independent upper- and lower-body blends is one component rather than an
  enumeration of clips ([ADR-0146](adr/0146-nested-blend-trees.md)). The skeletal
  animation backlog is complete.
- More example games beyond the breakout slice. The second one has shipped: the
  roadmap's [M11](ROADMAP.md#m11--a-second-vertical-slice-a-3d-game-end-to-end),
  a finished 3D game, landed as `examples/collect3d` (Gem Rush,
  [ADR-0147](adr/0147-second-vertical-slice-3d.md)) — the 3D counterpart of
  breakout, built from the 3D systems that had landed but never run together. It
  is an integration test like breakout: its rules and systems compile into
  `fork_engine_tests` and it builds for desktop and web. One row it deliberately
  left open (a skinned character) is noted in the roadmap as deferred, not
  claimed; the audio row has since landed its positional sources and bus layout
  ([ADR-0157](adr/0157-positional-audio-in-the-3d-slice.md)), leaving directivity
  and Doppler. A third slice, if one is ever wanted, has a template in the two
  that exist.

## Ongoing

- Keep the build reproducible and warning-clean.
- Keep the tests green; every fix gets a test that would have caught it.
- Run the suite under AddressSanitizer and UndefinedBehaviorSanitizer while the
  codebase is small enough to keep them cheaply green (`-DFE_ENABLE_ASAN=ON`);
  a dedicated CI job does this ([ADR-0035](adr/0035-ci-quality-gates.md)).
- Keep the benchmark a regression gate, not just a dev tool: CI records the
  numbers and fails on a large regression (see `benchmarks/` and
  [ADR-0033](adr/0033-performance-regression-gate.md)).
- Keep the architecture documentation and ADRs current.
- Review dependency licenses for compatibility with MIT.
