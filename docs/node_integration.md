# Node document integration

A map's free point nodes (hinged doors, levers, anything with an Interactable
and a PhysicsJoint) live in `maps/<mapname>.nodes.json`. The format is below.

## Where it is wired

| Place | What it does |
| --- | --- |
| `SV_SpawnServer` (`sv_main.c`), after `ED_LoadFromFile` | `if (!restoring) SV_NodeLoader_TryLoadMap ();` reads `maps/<mapname>.nodes.json` and spawns the `node_entity` entities |
| `SV_Box3D_Tick` (`sv_box3d.c`) | `SV_NodeLoader_Bind ()` gives grabbable nodes their Box3D body and hinge once the world exists; the use key then grabs them (`sv_grab.c`) |
| `Editor_Init` (`editor.c`) | `EditorNodeUI_Init ()` makes the editor's one shared node document (`editor_node_ui.c`) and gives it to the inspector |
| `Editor_ResetDocument`, `Editor_ResetSectorDocument` | opening or creating a map reads `maps/<name>.nodes.json` into the shared document, and clears it on a map change |
| `Editor_Save` | `editor_save` writes the nodes beside the map when there are any or they changed; a file that could not be read is never overwritten |
| `EditorUI_Draw` (`editor_ui.c`) | draws the node panel (the nodes, and the selected one's components) over the bottom left of the scene |

A playtest (`editor_play`) builds the map under a temporary name, so it does
not see the nodes: save the map and `map <name>` it to try them.

## In the editor

Selecting a point entity whose `targetname` is a node's name selects that
node. Otherwise use the console:

| Command | |
| --- | --- |
| `editor_nodes` | print the panel |
| `editor_node_new <name> [x y z] [parent id or name]` | place a free point node (it is selected) |
| `editor_node_select <id or name>` | select a node |
| `editor_node_interactable`, `editor_node_joint` | add the component, with its defaults, to the selected node |
| `editor_nodes_save` | write the nodes alone (they are also saved by `editor_save`) |

Components are edited in the file for now (see below); the commands add them
with their defaults.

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
