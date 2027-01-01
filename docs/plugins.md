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

A command may set `"native"` instead of `steps`. The app then runs a built-in geometry operation. `mesh_to_solid` is the Mesh to Solid plugin: it repairs the selected mesh, then fits a sphere, cylinder or cone when every mesh point lies within the tolerance of that surface, and otherwise converts the mesh to a solid. Faceted conversion merges coplanar triangles and is the fallback. The dialog sets the tolerance, merge angle, analytic recognition and a triangle-count warning, and shows a preview.

## Command line

```text
mitcad-cli plugin install <plugin.zip|folder>
mitcad-cli plugin list
```
