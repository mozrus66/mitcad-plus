# Plugins

MitCad Plus loads plugins from a per-user folder:

- Windows: `%APPDATA%\MitCad Plus\plugins`
- Otherwise: `MitCad Plus/plugins` under the user's data folder
- `MITCAD_PLUGIN_DIR` overrides the folder, for tests

Tools › Macro › Plugins installs a plugin from a `.zip` or a folder, and can enable, disable, or uninstall it. Restart MitCad Plus after a change.

## Manifest

Each plugin folder contains `plugin.json`:

```json
{
  "id": "example-plugin",
  "name": "Example",
  "name_ru": "Пример",
  "version": "1.0.0",
  "author": "Example",
  "description": "What the plugin does.",
  "description_ru": "Что делает плагин.",
  "min_app_version": "0.99.0",
  "commands": [
    {
      "id": "plugin.example.hello",
      "name": "Hello",
      "name_ru": "Привет",
      "tooltip": "Runs the example command",
      "shortcut": "Ctrl+Shift+H",
      "params": [{"name": "distance", "label": "Distance", "default": 10}],
      "steps": [{"cmd": "add_feature", "def": {"type": "move", "bodies": ["$selection.bodies"]}}]
    }
  ],
  "ribbon": {
    "tab": "EXAMPLE",
    "tab_name": "Example",
    "tab_name_ru": "Пример",
    "groups": [{"name": "TOOLS", "commands": ["plugin.example.hello"]}]
  }
}
```

`id`, `name`, and `version` are required. Command steps use the same model commands and `$selection` / `$param.<name>` placeholders as user commands. A finished command is one undo step. The ribbon tab is optional; every command is also in Command Search.

The FPV and print helpers are the optional plugin `mitcad-plus-fpv`. Its manifest sets `"builtin": "fpv"`. Installing and enabling that plugin shows the FPV and print tab. Designs made with those helpers store ordinary timeline features, so they still open when the plugin is not installed.

A command may set `"native"` instead of `steps`. The app then runs a built-in geometry operation. `mesh_to_solid` is the Mesh to Solid plugin. Its dialog follows the same choices as a mesh-to-solid converter: **Method** is **Reconstruct** (the default) or **Standard**, **Repair mesh first** is on, and **Replace source mesh** is on.

- **Reconstruct** paints the closed mesh into regions and fits each region a plane, cylinder, cone, sphere or torus within the tolerance (0.05 mm by default). A fit that is only doubtful is kept when every corner lies within twice the tolerance, or within a thousandth of the mesh diagonal when that is more. Neighbouring regions that fit one surface are merged. Shared edges become lines or circles when the mesh edges lie on one. A region no surface holds stays planar facets, merged within the merge angle. The solid is a new body and the mesh is hidden when **Replace source mesh** is on.
- **Standard** rebuilds a mesh of one profile extruded straight as planar and cylindrical faces. Any other closed mesh becomes a faceted solid whose neighbouring triangles merge within the merge angle.

**Repair mesh first** welds corners, turns the triangles to face one way and fills holes before either method. The dialog shows the triangle, open-edge, non-manifold and hole counts, warns above a triangle limit, and **Preview** shows the solid before OK. If Reconstruct cannot close the solid, the plugin falls back to the faceted solid and says so.

The approach of Reconstruct follows the published behaviour of SolidCraft's Convert Mesh Reconstruct method. SolidCraft is MIT-licensed. This converter is MitCad's own implementation on MitCad's mesh fitters; it does not copy SolidCraft source.

## Command line

```text
mitcad-cli plugin install <plugin.zip|folder>
mitcad-cli plugin list
```
