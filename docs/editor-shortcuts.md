# Editor shortcuts

This file is generated from the editor's action registry. Regenerate it with
`editor_orthographic_ui_test --write-shortcuts docs/editor-shortcuts.md` from a build
directory; the test suite fails while it is out of date. Do not edit it by hand.

Every command is an action. In the editor, **Help > Command Palette...** searches them and
**Help > Keyboard Shortcuts** lists them. In the console, `editor_actions` prints the list and
`editor_action <id>` runs one.

| Menu | Command | Shortcut | Action |
| --- | --- | --- | --- |
| File | New | `Ctrl+N` | `file.new` |
| File | Open... | `Ctrl+O` | `file.open` |
| File | Save | `Ctrl+S` | `file.save` |
| File | Save As... | `Ctrl+Shift+S` | `file.save_as` |
| File | Recent map 1 |  | `recent.1` |
| File | Recent map 2 |  | `recent.2` |
| File | Recent map 3 |  | `recent.3` |
| File | Recent map 4 |  | `recent.4` |
| Edit | Undo | `Ctrl+Z` | `edit.undo` |
| Edit | Redo | `Ctrl+Y`, `Ctrl+Shift+Z` | `edit.redo` |
| Edit | Duplicate | `Ctrl+D` | `edit.duplicate` |
| Edit | Delete | `Del` | `edit.delete` |
| Edit | Select All | `Ctrl+A` | `edit.select_all` |
| Edit | Select None | `Ctrl+Shift+A` | `edit.select_none` |
| Edit | Merge Rooms | `Ctrl+M` | `edit.merge` |
| Edit | Make Referencable |  | `edit.reference` |
| Edit | Move Along View Axis + | `PgUp` | `edit.nudge_forward` |
| Edit | Move Along View Axis - | `PgDn` | `edit.nudge_back` |
| Edit | Extend Along View Axis | `Shift+PgUp` | `edit.extend` |
| Edit | Shorten Along View Axis | `Shift+PgDn` | `edit.shorten` |
| View | 3D View | `4` | `view.perspective` |
| View | Top View | `1` | `view.top` |
| View | Front View | `2` | `view.front` |
| View | Right View | `3` | `view.right` |
| View | Next View | `Tab` | `view.next` |
| View | Smaller Grid | `[` | `view.grid_smaller` |
| View | Larger Grid | `]` | `view.grid_larger` |
| View | Show Materials in 3D |  | `view.materials` |
| View | Properties Inspector | `I` | `view.inspector` |
| View | Save Screenshot | `F12` | `view.screenshot` |
| Tools | Select Tool |  | `tool.select` |
| Tools | Box Tool | `B` | `tool.box` |
| Tools | Face Tool | `F` | `tool.face` |
| Tools | Vertex Tool | `V` | `tool.vertex` |
| Tools | Merge Vertices | `Shift+M` | `tool.merge_vertices` |
| Tools | Edge Tool | `J` | `tool.edge` |
| Tools | Mark Edge Sharp | `Shift+J` | `edge.sharp` |
| Tools | Knife Tool | `K` | `tool.knife` |
| Tools | Link Portal | `L` | `face.link` |
| Tools | Unlink Portal | `U` | `face.unlink` |
| Tools | Apply Material | `T` | `face.material` |
| Tools | Pick Material From Face | `Shift+T` | `face.pick_material` |
| Tools | Face Alignment... | `Ctrl+T` | `face.align` |
| Tools | Fit Material to Face | `Ctrl+Shift+T` | `face.fit` |
| Tools | Extrude Faces | `X` | `face.extrude` |
| Tools | Recess Faces | `Shift+X` | `face.recess` |
| Tools | Materials... | `M` | `material.browse` |
| Tools | Cycle Sector Type | `O` | `sector.cycle_type` |
| Create | Cycle Created Type | `G` | `create.type` |
| Create | Light | `H` | `create.light` |
| Create | Player Start | `P` | `create.spawn` |
| Create | Node | `N` | `create.node` |
| Map | Play | `Ctrl+P`, `F9` | `map.play` |
| Help | Command Palette... | `Ctrl+Shift+P` | `help.palette` |
| Help | Keyboard Shortcuts | `F1` | `help.shortcuts` |

## Pointer and camera

These are direct input rather than actions.

| Control | Input |
| --- | --- |
| Select; drag to move | Left button |
| Draw a box | Shift+drag |
| 3D view: fly | W A S D |
| 3D view: down and up | Q E |
| 3D view: fly faster | Shift |
| 3D view: look around | Right or middle drag |
| 3D view: forward and back | Wheel |
| 2D views: pan | Right or middle drag |
| 2D views: zoom | Wheel |
| Cancel a knife cut; close a menu or dialog | Esc |
| Console | Shift+Esc |
