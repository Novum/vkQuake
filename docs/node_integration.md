# Node document integration

## Map start
In `SV_SpawnServer` (sv_main.c), after `ED_LoadFromFile` and the stress bind, add:

```c
#include "sv_node_loader.h"
// ...
if (!restoring)
    SV_NodeLoader_TryLoadMap ();
```

`SV_NodeLoader_TryLoadMap` looks for `maps/<mapname>.nodes.json` and loads it.

## Editor UI
In the editor draw path (editor_ui.c `EditorUI_Draw` or the inspector panel), call:

```c
#include "editor_node_inspector.h"
// when the node document is active:
EditorNodeInspector_Draw ();
```

Wire selection changes to `EditorNodeInspector_Select`.

## meson.build
Add to the sources list:

```
'Quake/sv_node_loader.c',
'Quake/sv_node_loader_hook.c',
'Quake/editor_node_inspector.c',
```

