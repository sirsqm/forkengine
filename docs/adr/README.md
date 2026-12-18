# Architecture Decision Records

An Architecture Decision Record (ADR) captures a decision that has real
trade-offs, the context in which it was made, and the consequences. ADRs are
immutable once accepted: if a decision changes, a new ADR supersedes the old one
rather than editing it.

## Index

| ID | Title | Status |
| --- | --- | --- |
| [0001](0001-engine-architecture-overview.md) | Engine architecture overview | Accepted |
| [0002](0002-hybrid-scene-ecs-architecture.md) | Hybrid scene-graph / entity-component architecture | Accepted |
| [0003](0003-error-handling.md) | Errors as values, not exceptions | Accepted |
| [0004](0004-resource-ownership-weak-cache.md) | Resource ownership with a weak cache | Accepted |
| [0005](0005-reflection-and-serialization.md) | Reflection and serialization strategy | Accepted |
| [0006](0006-component-reflection.md) | Component reflection for serialization and the editor | Accepted |
| [0007](0007-editor-ui-toolkit.md) | Editor UI toolkit: Dear ImGui with a docking host | Accepted |
| [0008](0008-systems-and-frame-schedule.md) | Systems and the frame schedule | Accepted |
| [0009](0009-physics2d-system.md) | 2D physics as the first gameplay system | Accepted |
| [0010](0010-3d-rendering-foundation.md) | A 3D rendering foundation on the shared RHI | Accepted |
| [0011](0011-frustum-culling.md) | Conservative frustum culling in the 3D renderer | Accepted |
| [0012](0012-forward-lighting-model.md) | A forward lighting model with a bounded light budget | Accepted |
| [0013](0013-physics2d-queries-events-angular.md) | Physics queries, contact events, and angular dynamics | Accepted |
| [0014](0014-directional-shadow-mapping.md) | Directional shadow mapping | Accepted |
| [0015](0015-editor-undo-redo.md) | Editor undo/redo: a command stack with coalescing | Accepted |
| [0016](0016-audio-module.md) | Audio as a module with a device seam and a pure mixer | Accepted |
| [0017](0017-performance-strategy.md) | Performance strategy: measurement first, a data-oriented seam | Proposed |
| [0018](0018-multi-platform-shipping.md) | Multi-platform shipping: one runtime, many targets | Proposed |
| [0019](0019-collaborative-editing.md) | Collaborative editing: operations, a replicated log, an authority | Deprecated |
| [0020](0020-resource-identity-guid-sidecar.md) | Stable resource identity via a per-asset GUID sidecar | Accepted |
| [0021](0021-physics2d-joints.md) | 2D joints (distance and revolute constraints) | Accepted |
| [0022](0022-profiler-and-frame-timing.md) | A frame profiler in `core` | Proposed |
| [0023](0023-physics2d-broadphase.md) | A uniform-grid broad phase for 2D physics | Proposed |
| [0024](0024-profiler-instrumentation.md) | Profiler instrumentation, runtime integration, and the frame report | Proposed |
| [0025](0025-project-file.md) | The project file: settings as a JSON document the editor opens | Accepted |
| [0026](0026-physics2d-islands-sleeping.md) | 2D island detection and body sleeping | Accepted |
| [0027](0027-asset-import-settings.md) | Per-asset import settings stored in the sidecar | Accepted |
| [0028](0028-editor-hint-metadata.md) | Editor hint metadata: typed hints on a reflected property | Accepted |
| [0029](0029-import-cache.md) | A content-addressed import cache | Accepted |
| [0030](0030-asset-pack-format.md) | Asset packs: one container the runtime mounts like a directory | Accepted |
| [0031](0031-physics3d-and-backend-seam.md) | 3D physics, and a backend seam so the solver can be replaced | Accepted |
| [0032](0032-near-term-platform-scope.md) | Near-term platform scope: desktop is the target, shipping is the plan | Accepted |
| [0033](0033-performance-regression-gate.md) | A performance regression gate | Accepted |
| [0034](0034-audio-attenuation-buses.md) | Audio attenuation and mixing buses | Accepted |
| [0035](0035-ci-quality-gates.md) | CI quality gates: sanitizers and an optimised warnings build | Accepted |
| [0036](0036-breakout-vertical-slice.md) | The breakout vertical slice, and the integration test it is | Accepted |
| [0037](0037-physics2d-oriented-boxes-offsets.md) | Oriented-box colliders and collider offsets | Accepted |
| [0040](0040-gltf-importer.md) | A glTF 2.0 importer for 3D content | Accepted |
| [0041](0041-platform-contract-and-null-backend.md) | The platform contract and a null/headless backend | Accepted |
| [0042](0042-null-rhi-device.md) | A null RHI device for headless rendering | Accepted |
| [0043](0043-physics3d-angular-dynamics.md) | 3D angular dynamics, and a quaternion orientation | Accepted |
| [0044](0044-scripting-seam.md) | The scripting seam, and C++ as the first language behind it | Accepted |
| [0045](0045-component-identity.md) | Stable component identity | Accepted |
| [0046](0046-resource-change-detection-and-reload.md) | Resource change detection and reload | Accepted |
| [0047](0047-local-operation-model.md) | The local operation model | Accepted |
| [0048](0048-replicated-operation-log.md) | The replicated operation log, local only | Accepted |
| [0049](0049-net-transport-and-session-server.md) | The transport and the authoritative session server | Accepted |
| [0051](0051-frame-arena.md) | A per-frame arena in `core` | Accepted |
| [0052](0052-render-extraction-seam.md) | The render extraction seam | Accepted |
| [0053](0053-spatial-bvh.md) | A spatial BVH over static geometry in `core` | Accepted |
| [0054](0054-frame-loop-arena.md) | The frame arena in the frame loop | Accepted |
| [0055](0055-editor-profiler-panel.md) | An in-editor profiler panel fed by the core profiler | Accepted |
| [0056](0056-renderer3d-spatial-cull.md) | A spatial-hierarchy cull in the 3D renderer | Accepted |
| [0057](0057-environment-and-post-processing.md) | Environment rendering and a post-processing chain | Accepted |
| [0058](0058-editor-physics3d-and-debug-draw.md) | 3D physics in the editor, and debug drawing | Accepted |
| [0059](0059-animation-state-machines.md) | Animation state machines | Accepted |
| [0060](0060-compressed-audio-and-streaming.md) | Compressed audio codecs and streaming playback | Accepted |
| [0061](0061-cpp-gameplay-modules-hot-reload.md) | C++ gameplay modules and hot reload | Accepted |
| [0062](0062-tilemaps.md) | Tilemaps | Accepted |
| [0063](0063-reflection-backed-script-properties.md) | Reflection-backed script properties and script persistence | Accepted |
| [0064](0064-export-runtime-and-player.md) | Export: a runtime that plays a pack | Accepted |
| [0065](0065-pack-reachability-pruning.md) | Pack reachability pruning | Accepted |
| [0066](0066-editor-driven-module-hot-reload.md) | Editor-driven gameplay-module hot reload | Accepted |
| [0067](0067-debouncing-a-module-build.md) | Debouncing a gameplay-module build | Accepted |
| [0068](0068-job-system.md) | A job system: thread pool, `parallel_for`, and a task graph | Accepted |
| [0069](0069-parallel-extraction-and-culling.md) | Parallel extraction and culling | Accepted |
| [0070](0070-instancing-arena-seam-and-parallel-broadphase.md) | Instancing, an arena-backed extraction seam, and a parallel broad phase | Accepted |
| [0071](0071-web-first-2d-shipping-path.md) | Shipping a 2D game to every platform — the web-first critical path | Accepted |
| [0072](0072-glsl-dialect-seam.md) | A GLSL dialect translation seam in the RHI | Accepted |
| [0073](0073-emscripten-toolchain.md) | The Emscripten toolchain and the web platform macro | Accepted |
| [0074](0074-web-window-backend.md) | The web window backend (canvas + WebGL2) | Accepted |
| [0075](0075-gameplay-actions-input-seam.md) | Gameplay actions as the input seam | Accepted |
| [0076](0076-3d-in-the-browser.md) | 3D in the browser | Accepted |
| [0077](0077-web-canvas-resize-and-dpr.md) | The web canvas size and the input coordinate space | Accepted |
| [0078](0078-engine-shipped-gameplay-behaviours.md) | Engine-shipped gameplay behaviours | Accepted |
| [0079](0079-fixed-simulation-step.md) | A fixed simulation step | Accepted |
| [0080](0080-required-and-candidate-references.md) | Required references and candidate references | Accepted |
| [0081](0081-web-audio-autoplay-gesture.md) | The browser autoplay policy and the user gesture | Accepted |
| [0082](0082-page-visibility-wiring.md) | The page visibility event is what the clock is told about | Accepted |
| [0083](0083-in-engine-text-rendering.md) | In-engine text rendering | Accepted |
| [0084](0084-install-rules.md) | Install rules and an installed-tree smoke test | Accepted |
| [0085](0085-editor-file-dialog-and-dirty-tracking.md) | The editor File menu, file dialog, and unsaved-changes tracking | Accepted |
| [0086](0086-in-game-ui-layout-and-extraction.md) | In-game UI: screen-space layout through the 2D extraction seam | Accepted |
| [0087](0087-collision-filtering-and-triggers.md) | Collision filtering (layers and masks) and trigger colliders | Accepted |
| [0088](0088-transitive-pack-references.md) | Following an asset's own references when packing | Accepted |
| [0089](0089-editor-transform-editing.md) | Editing a node's transform in the editor (SetTransform operation, inspector section, viewport drag) | Accepted |
| [0090](0090-declarative-input-bindings.md) | Declarative input bindings (touch regions and keys as data) | Accepted |
| [0091](0091-mobile-viewport-and-full-bleed-canvas.md) | A mobile viewport and a full-bleed canvas | Accepted |
| [0092](0092-fullscreen-from-first-touch.md) | A fullscreen request from the first touch | Accepted |
| [0093](0093-safe-area-insets-seam.md) | Safe-area insets as a normalised seam | Accepted |
| [0094](0094-export-version-stamping.md) | Stamping the engine version into an export | Accepted |
| [0095](0095-web-gl-error-verification.md) | Verifying a web run for GL errors, not just pixels | Accepted |
| [0096](0096-writable-user-data-storage.md) | Writable user-data storage (a store per application id, durable on desktop and web) | Accepted |
| [0097](0097-audio-listener-from-camera.md) | Driving the audio listener from the active camera | Accepted |
| [0098](0098-persisted-settings-and-a-settings-screen.md) | Persisted settings and a settings screen | Accepted |
| [0099](0099-stereo-panning-from-listener-orientation.md) | Stereo panning from the listener's orientation | Accepted |
| [0100](0100-render-graph-seam.md) | A render-graph seam | Accepted |
| [0101](0101-instanced-3d-draws.md) | Instanced 3D draws | Accepted |
| [0102](0102-downloadable-release-builds.md) | Downloadable release builds, and an installed SDK a consumer can link | Accepted |
| [0103](0103-linux-appimage.md) | A single-file Linux download: the AppImage | Accepted |
| [0104](0104-skeletal-animation.md) | Skeletal animation and skinning | Accepted |
| [0105](0105-android-window-backend.md) | The Android target's toolchain and platform macro | Accepted |
| [0106](0106-one-mark-for-the-engine.md) | One mark for the engine, the window, and the web page | Accepted |
| [0107](0107-editor-typeface-and-palette.md) | A real typeface and a role-named palette for the editor UI | Accepted |
| [0108](0108-appimage-ships-the-editor.md) | The AppImage ships the editor, and defaults to it | Accepted |
| [0109](0109-in-engine-debugging-surface.md) | An in-engine debugging surface: a bounded log buffer and recorded script failures | Accepted |
| [0110](0110-render-graph-pass-culling.md) | Render-graph pass culling | Accepted |
| [0111](0111-shared-island-graph.md) | A shared island graph for 2D and 3D physics | Accepted |
| [0112](0112-audio-directivity-and-doppler.md) | Audio directivity and Doppler | Accepted |
| [0113](0113-android-export-template.md) | The Android export template | Accepted |
| [0114](0114-ios-window-backend.md) | The iOS target's toolchain and platform macro | Accepted |
| [0115](0115-ios-export-template.md) | The iOS export template | Accepted |
| [0116](0116-prebuilt-runtime-archive.md) | A prebuilt runtime archive for `fork_export --player` | Accepted |
| [0117](0117-path-keyed-references-resolve-against-the-project.md) | A path-keyed reference resolves against the project, not the working directory | Accepted |
| [0118](0118-windows-zip.md) | A self-contained Windows zip, played in CI with the null backend | Accepted (decision 1 superseded by [0122](0122-msvc-runtime-shared-and-bundled.md)) |
| [0119](0119-macos-app-bundle.md) | A macOS app bundle and DMG, smoke-run from the mounted image | Accepted |
| [0120](0120-gamepad-input-seam.md) | The gamepad input seam | Accepted |
| [0121](0121-3d-authoring-view.md) | The 3D authoring view | Accepted |
| [0122](0122-msvc-runtime-shared-and-bundled.md) | The MSVC runtime stays shared, and the zip bundles it | Accepted |
| [0123](0123-skeletal-state-machines.md) | Skeletal animation state machines | Accepted |
| [0124](0124-animation-blend-trees.md) | Animation blend trees and additive layers | Accepted |
| [0125](0125-audio-head-shadow-front-back.md) | A head shadow for the audio front/back cue | Accepted |
| [0126](0126-pack-compression.md) | Compressed pack payloads | Accepted |
| [0127](0127-renderer3d-graph-passes.md) | The 3D frame as a graph | Accepted |
| [0128](0128-render-graph-derived-edges.md) | Render-graph edges derived from resource access | Accepted |
| [0129](0129-render-graph-pass-timings.md) | Per-pass timings read back from the render graph | Accepted |
| [0130](0130-physics3d-continuous-collision.md) | Continuous collision detection for the 3D solver | Accepted |
| [0131](0131-pack-index-and-on-demand-payloads.md) | A pack is opened by its index, and a payload is read on demand | Accepted |
| [0132](0132-ui-clipping-and-scrolling.md) | UI clipping: a scissor rect on the RHI, carried through extraction | Accepted |
| [0133](0133-prefab-instancing.md) | Prefab instancing: a subtree captured once, instantiated many | Accepted |
| [0134](0134-extended-joint-set.md) | The extended joint set: fixed and prismatic joints, and distance-joint length limits, in both worlds | Accepted |
| [0135](0135-joint-reactions-and-breaking.md) | Joint reactions and breaking: a joint reports the force it carries and snaps past a threshold | Accepted |
| [0136](0136-per-step-force-accumulator.md) | A per-step force and torque accumulator on a rigid body | Accepted |
| [0137](0137-impulse-api.md) | An impulse API on a rigid body: a one-shot velocity change, at the centre or off it | Accepted |
| [0138](0138-restitution-velocity-threshold.md) | A restitution velocity threshold: a barely-approaching pair does not bounce | Accepted |
| [0139](0139-per-body-gravity-scale.md) | A per-body gravity scale: a multiplier on world gravity | Accepted |
| [0140](0140-contact-event-geometry.md) | A contact event carries the point and normal of the touch | Accepted |
| [0141](0141-two-axis-blend-space.md) | A two-axis blend space for directional locomotion | Accepted |
| [0142](0142-per-layer-joint-mask.md) | A per-layer joint mask for additive animation | Accepted |
| [0143](0143-stacked-additive-layers.md) | Stacked additive layers: several additive effects over one base | Accepted |
| [0144](0144-animation-events.md) | Animation events on the clip timeline | Accepted |
| [0145](0145-ui-focus-navigation.md) | Keyboard and gamepad focus navigation for UI | Accepted |
| [0146](0146-nested-blend-trees.md) | A blend tree feeding a blend tree | Accepted |
| [0147](0147-second-vertical-slice-3d.md) | The second vertical slice, and the 3D integration test it is | Accepted |
| [0148](0148-world-render-hook-and-camera-clear.md) | A world render hook, and the 3D camera's clear colour | Accepted |
| [0149](0149-physics3d-rotational-ccd.md) | Continuous collision detection for a spinning 3D body | Accepted |
| [0150](0150-per-object-shadow-casting.md) | A per-object shadow-casting flag | Accepted |
| [0151](0151-contact-event-geometry-3d.md) | The 3D contact event carries the point and normal of the touch | Accepted |
| [0152](0152-coyote-time.md) | Coyote time in the character controller | Accepted |
| [0153](0153-joint-motors-and-limits.md) | Joint motors and prismatic translation limits | Accepted |
| [0154](0154-revolute-angular-limits.md) | Revolute joint angular limits | Accepted |
| [0155](0155-joint-position-motors.md) | Joint position (servo) motors | Accepted |
| [0156](0156-navigation-and-ai.md) | Navigation and AI | Accepted |
| [0157](0157-positional-audio-in-the-3d-slice.md) | Positional audio in the shipped 3D slice | Accepted |
| [0158](0158-listener-velocity-from-camera.md) | The listener's Doppler velocity is derived, not authored | Accepted |
| [0159](0159-audio-pan-smoothing.md) | Audio pan smoothing across the listener | Accepted |
| [0160](0160-3d-transparency-and-particles.md) | 3D transparency and particle billboards | Accepted |
| [0161](0161-cascaded-directional-shadows.md) | Cascaded directional shadows | Accepted |
| [0162](0162-view-matrix-rows.md) | The view matrix's basis vectors are rows | Accepted |
| [0163](0163-animated-tiles.md) | Animated tiles on the tilemap's own clock | Accepted |
| [0164](0164-authored-source-velocity.md) | A source may author its own Doppler velocity | Accepted |
| [0165](0165-editor-authoring-and-windows-distribution.md) | Editor authoring and Windows distribution | Accepted |
| [0166](0166-windows-only-release.md) | Windows-only editor releases | Accepted |

## Format

Each record has the following sections:

- **Status** — Proposed, Accepted, Superseded by NNNN, or Deprecated.
- **Context** — the forces at play, without a decision.
- **Decision** — what was decided.
- **Consequences** — what becomes easier and harder as a result.
- **Alternatives considered** — the options that were rejected and why.

To propose a new ADR, copy the structure of an existing record, give it the next
number, and set its status to Proposed.
