# Patches

Apply the node-document integration:

```sh
cd Quiver
git apply patches/sv_main_node_loader.patch
git apply patches/editor_ui_inspector.patch
```

Then add the new sources to `meson.build` if not already present:

```
'Quake/sv_node_loader.c',
'Quake/sv_node_loader_hook.c',
'Quake/sv_node_loader_call.c',
'Quake/editor_node_inspector.c',
'Quake/editor_node.c',
'Quake/editor_node_ui.c',
```

Rebuild. A `maps/<mapname>.nodes.json` will load at map start, and the editor will show the node inspector.

