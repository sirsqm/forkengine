# Editor workflow

Start `fork_editor_shell` with `--project <directory>` or
`--scene <scene-file>` to open existing work.

## Scene tools

Select nodes in the hierarchy or viewport. Hold Ctrl to toggle selection.
Use W, E and R in the viewport for move, rotate and scale. Drag a colored
handle to edit its axis. Enable Snap and set the step for each tool, or hold
Ctrl while dragging. Rotation steps are in degrees. Ctrl+D duplicates the
selection and Delete removes it. Ctrl+Z and Ctrl+Y undo and redo edits.

## Assets

Open the Assets panel and choose a folder, then drop files onto the editor
window to import them into that folder. New folder creates a directory under
the asset root. Textures show thumbnails. Rescan refreshes the index. Recover
link accepts the missing asset GUID and the replacement file's path relative
to the asset root. Existing metadata is preserved and collisions are rejected.

## Play and inspection

Attach components and registered scripts in the Inspector. Drag assets from
the browser onto resource fields, or enter a reference and press Enter.
Play runs a separate scene with scripts, physics, audio and input actions.
Script failures appear in the Console. Stop returns to the authored scene.

## Recovery

Dirty scenes are saved to a separate recovery file every 30 seconds. Open the
original scene and choose File > Recover autosave to restore it. Unsaved
scenes use the project asset root, or the system temporary directory when
no project is open. Saving the scene removes its recovery file.

## Automated checks

Build `fork_editor_tests` and run it to exercise the headless editor workflow,
including scene persistence, play, asset recovery and pack export. Graphics
and physical audio devices require separate platform smoke tests.

## Starter projects and builds

Choose File > New project from template and enter a new directory. The 2D
platformer includes two linked levels, a following camera, jumping and respawn.
Move with A/D or the arrow keys and jump with Space. The 3D starter uses a
walking physics camera. Move with WASD, drag the mouse or use I/J/K/L to look,
jump with Space and hold Control to run.

Project > Build & Run saves the current scene and project, exports the startup
scene to `Build/Desktop`, and launches the exported player. Build & Run requires
`fork_export` and `fork_player` beside the editor. Select Set current scene as
startup to change the entry point.

Save each level and choose Project > Register current scene to include it in
the export. Registered scenes can be opened from the Project menu. A
`ScenePortal` script requests its `target_scene` using a project-relative
path such as `scenes/level2.fescene`. Register the target before exporting.
Failed transitions leave the current world running.

## Prefabs

Select a node and choose File > Save selection as prefab. File > Instantiate
prefab adds an independent copy of the subtree, including scripts. Instances
participate in undo and redo. Changes to a saved prefab affect future instances.

## Verification

Run `ctest --test-dir build -R "engine_tests|editor_tests|starter_projects_e2e"
--output-on-failure` to check the engine, editor and exported starters.
Graphics tests additionally exercise the hidden editor host when a graphics
context is available. To inspect a rendered editor frame without showing the
window, use `fork_editor_shell --project <directory> --headless --select Player
--capture preview.ppm`. The capture is a PPM image.

With benchmarks enabled, `fork_editor_bench 10000` reports hierarchy rebuild
and 1,000 transform-edit timings for a large scene. Property and transform edits
retain hierarchy rows until a structural change requires rebuilding them.
