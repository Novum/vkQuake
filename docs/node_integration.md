# Node document integration

## Map start (sv_main.c)

Add at the top:
```c
#include "sv_node_loader.h"
```

In `SV_SpawnServer`, right after `ED_LoadFromFile (qcvm->worldmodel->entities);`:
```c
if (!restoring)
    SV_NodeLoader_TryLoadMap ();
```

Or call the helper:
```c
SV_NodeLoader_FromSpawnServer (restoring);
```

`SV_NodeLoader_TryLoadMap` looks for `maps/<mapname>.nodes.json`.

## Editor UI (editor_ui.c)

Add:
```c
#include "editor_node_inspector.h"
```

In the draw path (e.g. end of `EditorUI_Draw` or the inspector panel):
```c
EditorNodeInspector_Draw ();
```

When the user selects a node, call `EditorNodeInspector_Select (id)`.

## meson.build
Add to the sources list:
```
'Quake/sv_node_loader.c',
'Quake/sv_node_loader_hook.c',
'Quake/sv_node_loader_call.c',
'Quake/editor_node_inspector.c',
'Quake/editor_node.c',
'Quake/editor_node_ui.c',
```

