# Editor authoring

Open a starter project from **File > New project from template**. Right-click
empty space in the hierarchy and choose **Create UI** for a HUD or menu.
Right-click a node under a canvas to add a button. Edit anchors, text, colors
and font resources in the inspector. Buttons expose interaction state to scripts.

Select a node and attach **TransformAnimation** in the inspector. In the
Animation panel, position the node, choose a key time and add its current pose.
Repeat for additional keys. Enable viewport preview to scrub or play the
timeline. Applying a sampled pose changes the scene through the undo stack.

Instantiate a prefab from the File menu. Right-click its root and choose
**Refresh linked prefab** after changing the source. Local field overrides are
preserved. Changes to hierarchy, scripts and resource references require a new
instance or manual reconciliation. Keep the source file available at the path
recorded in the link.

For simple movement, attach **ActionScript** and set its file to a project-relative
JSON file. The platformer template includes `assets/scripts/movement.fscript`
as an example. Edit the file while playing to reload rules. The console reports
invalid files and retains the last valid rules. Action names must exist in the
project input bindings. A rule named `ui:Start` also fires when the UI element
on the node named Start is clicked or activated.

On Windows, run the editor setup executable from the release. It installs for
the current user and adds a Start menu shortcut. The installed `bin` directory
contains the exporter, player and templates. The installer is unsigned.
