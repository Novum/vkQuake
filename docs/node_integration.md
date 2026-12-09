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


## The node file (`maps/<mapname>.nodes.json`)

Version 2 of the format. Every key but a component's `"type"` may be left out
(it keeps its default), keys that are not listed are ignored, and a version 1
file, where a component is only `{"type": "Transform"}`, still reads (with the
defaults). A file that is not a node document is refused whole. A full example
is `docs/examples/door.nodes.json`.

```json
{"version": 2, "nodes": [
  {"id": 1, "name": "hinged door", "parent": 0, "components": [
    {"type": "Transform", "origin": [256,128,48], "angles": [0,0,0], "scale": 1},
    {"type": "Interactable", "kind": "grab", "prompt": "Open", "strength": 1},
    {"type": "PhysicsJoint", "joint": "revolute", "axis": [0,0,1], "anchor": [0,0,0],
     "limits": [-100,0], "enableLimit": true, "mass": 40, "damping": 1},
    {"type": "Model", "path": "progs/door.mdl", "mins": [0,-4,-48], "maxs": [56,4,48]},
    {"type": "Geometry", "ref": "*1"} ]} ]}
```

| Component | Keys (defaults) |
| --- | --- |
| node | `id` (a fresh one), `name`, `parent` (0, none: a relation, a parent may come after its child; loops are cut) |
| Transform | `origin` 0, `angles` 0, `scale` 1. World space; `scale` is kept, not used yet. Optional |
| Interactable | `kind` "grab", `prompt` "", `strength` 1 |
| PhysicsJoint | `joint` "revolute" (or "prismatic", "fixed"), `axis` (0,0,1), `anchor` 0, `limits` [lower, upper] in degrees, `enableLimit` (true if `limits` are given and differ), `mass` kg, `damping`; 0 for mass or damping is the server's 50 kg and 1.0 |
| Model | `path`, `mins`, `maxs`: the body's box about the node's origin |
| Geometry | `ref`: "worldspawn" or "*N", a reference to brush data that stays in the map |

`axis` is in the world; the pivot is the Transform's `origin` plus `anchor`.
Limits are measured from the pose the body starts in. A node with an
Interactable and a PhysicsJoint gets a Box3D body (revolute only so far),
whose box is the Model's bounds, else the bounds of the model `path` names,
else the brush model of the Geometry `ref` (about the origin), else a cube of
32 units. A Model `path` that exists is precached and shown while the map is
loading.
