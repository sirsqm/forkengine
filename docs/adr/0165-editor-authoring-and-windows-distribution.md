# ADR-0165: Editor authoring and Windows distribution

- **Status:** Accepted
- **Date:** 2026-12-18
- **Related:** [ADR-0047](0047-local-operation-model.md), [ADR-0086](0086-in-game-ui-layout-and-extraction.md),
  [ADR-0089](0089-editor-transform-editing.md), [ADR-0102](0102-downloadable-release-builds.md),
  [ADR-0133](0133-prefab-instancing.md)

## Context

The editor already supports reflected components, transform operations, prefab
copies and native gameplay modules. Authors need direct access to common UI
layouts, animation keys and lightweight gameplay rules. A Windows user also needs
an installable editor with the tools and starter projects beside it.

## Decision

- Exercise viewport manipulation through synthetic ImGui input in a hidden
  graphics host. Keep edits on the existing operation and undo stack.
- Create HUD, menu and button presets as ordinary canvas and element trees.
  Render the same screen-space UI in the viewport and runtime, and schedule
  pointer and focus handling before scripts.
- Materialize prefab instances as before, with optional link metadata recording
  the source, original document and identity mapping. An explicit refresh
  updates unchanged local fields while preserving overrides. Structural,
  script and resource-reference changes require re-instantiation or manual
  reconciliation. Source paths must remain accessible to the editor.
- Store local transform keys in a reflected script property. The timeline
  samples linearly in local space, with Euler angles in radians. Preview poses
  are applied only during viewport extraction and restored immediately.
- Ship an action-rule script that reloads project-relative JSON while running.
  Invalid edits keep the previous valid rules. Existing native module reload
  remains available for arbitrary C++ gameplay.
- Build a per-user Windows installer from the CMake install tree using NSIS.
  Package the editor, exporter, player, runtime libraries and starter templates.
  Publish it through the existing tagged release workflow with checksums.

## Consequences

The editor uses the same scene data and command history as other edits.
Prefab refresh is explicit and currently limited to existing scalar fields,
node names and transforms. Linked instances carry their source baseline in the
scene, increasing file size. The installer is unsigned and Windows may display
a reputation warning. Native modules still require a matching toolchain.
