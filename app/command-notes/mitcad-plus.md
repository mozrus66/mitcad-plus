<!-- SPDX-License-Identifier: MIT -->
# MitCad Plus

Direct-modeling commands added in this fork, in `app/plus/`.

- `tools.save_user_command` saves the recorded macro as a command in the
  application data file `user-commands.json`. The saved body, faces, edges
  and sketch become `$selection` placeholders. An optional parameter is
  stored for `$param.<name>`. `tools.user_commands` lists the commands, and
  Tools › Macro shows them. A command with parameters asks for them and
  previews the result.
- `sketch.quick_on_face` (Shift+S) starts a sketch on the selected planar
  face and the line tool. `solid.knife` (K) finishes the sketch and adds
  `split_face` or `split_body`.
- `solid.delete_redundant` and `solid.remove_fillets` are timeline
  features. `file.export_sketch_svg` writes the selected sketch at true
  millimetre scale.
- The interface language follows Preferences, `--language`,
  `MITCAD_LANGUAGE` or the system language. The new commands, panels,
  tooltips and messages are English source strings with Russian
  translations. Russian is shown when the interface language is Russian.
- `tools.plugins` installs a plugin from a zip or a folder, and lists,
  enables, disables and uninstalls plugins in the per-user plugins folder.
  A plugin manifest names the plugin and can add macro commands, command
  search entries, shortcuts and a ribbon tab. See `docs/plugins.md`.
- The FPV and print helpers are the optional plugin `mitcad-plus-fpv`.
  They are not registered until that plugin is installed and enabled.
  The helpers are `fpv.mount`, `fpv.face_edit`, `fpv.symmetric`,
  `fpv.dressup`, `fpv.pad`, `fpv.channel`, `fpv.copy_align`,
  `fpv.clearance`, `fpv.fairing` and `fpv.print`. Each adds ordinary
  timeline features as one undo step. Designs that already contain those
  features still open when the plugin is not installed.
