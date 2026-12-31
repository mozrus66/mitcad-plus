<!-- SPDX-License-Identifier: MIT -->
# MitCad Plus

Direct-modeling commands added in this fork, in `app/plus/`.

- `solid.transform_gizmo` shows move, rotate and scale handles on the
  selected body, face or edge. A face orients the handles to the face
  normal. `solid.transform_world_axes` switches to the model axes.
  `solid.transform_pivot` places the pivot on the next click.
  `solid.transform_values` types the distances, angles and scale. A
  finished transform is a `move`, `move_face` or `scale` feature.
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
- The FPV tab holds the print helpers as commands with panels:
  `fpv.mount`, `fpv.face_edit`, `fpv.symmetric`, `fpv.dressup`,
  `fpv.pad`, `fpv.channel`, `fpv.copy_align`, `fpv.clearance`,
  `fpv.fairing` and `fpv.print`. Each reads the current selection, a
  click in the view sets a center or a channel point, and OK adds the
  ordinary timeline features as one undo step. Dress-up lowers a refused
  radius by 0.2 mm down to the smallest size. Print preparation offers
  the K2 Plus bed, 350 × 350 × 350 mm, and the QIDI Plus 5 bed,
  320 × 320 × 300 mm.
