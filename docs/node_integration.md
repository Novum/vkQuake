# Node document integration

A map's free point nodes (hinged doors, levers, anything with an Interactable
and a PhysicsJoint) live in `maps/<mapname>.nodes.json`. The format is below.

## Where it is wired

| Place | What it does |
| --- | --- |
| `SV_SpawnServer` (`sv_main.c`), after `ED_LoadFromFile` | `if (!restoring) SV_NodeLoader_TryLoadMap ();` reads `maps/<mapname>.nodes.json`, spawns the `node_entity` entities and gives each its node components in the server's ECS |
| `SV_ECS_ProgsLoaded` (`sv_ecs.c`) | declares the node components (`node_components.h`) after game code's own, every time game code is loaded |
| `SV_Box3D_Tick` (`sv_box3d.c`) | `SV_NodeLoader_Bind ()` gives every entity with a `NodeInteractable` and a `NodeJoint` its `NodeBody` and its Box3D body and joint (hinge, slider or weld) once the world exists; the use key then grabs them (`sv_grab.c`) |
| `Editor_Init` (`editor.c`) | `EditorNodeUI_Init ()` makes the editor's one shared node document (`editor_node_ui.c`) and gives it to the inspector |
| `Editor_ResetDocument`, `Editor_ResetSectorDocument` | opening or creating a map reads `maps/<name>.nodes.json` into the shared document, and clears it on a map change |
| `Editor_Save` | `editor_save` writes the nodes beside the map when there are any or they changed; a file that could not be read is never overwritten |
| `EditorUI_Update` (`editor_ui.c`) | snapshots the node markers (`editor_node_markers.c`) on the main thread; the draw reads only the snapshot |
| `EditorUI_Draw`, `Editor3D_Draw` (`editor_ui.c`) | draw the node markers in the 2D and 3D views; the mouse handlers pick them |
| `EditorUI_Draw` (`editor_ui.c`) | draws the node panel (the nodes, and the selected one's components) over the bottom left of the scene |

A playtest (`editor_play`) builds the map under a temporary name
(`__quiver_editor_…`) that has no `.nodes.json`. It sees the nodes in the
editor's memory, saved or not: `Editor_LaunchPlaytest` hands them to
`SvNodeSource_SetOverride` (`sv_node_source.c`), and `SV_NodeLoader_TryLoadMap`
uses that text when the starting map's name is the temporary one. The override
is kept for that name (so `restart` in the playtest sees it), and dropped when
any other map starts or the editor is returned to. A normal `map <name>` reads
its file as ever. A scripted playtest is another process, so its nodes are
written beside its copy of the map in its package instead.

## In the editor

### The Hierarchy and the Inspector

In a window at least 900 interface units wide the editor shows the node
document as panels around the scene, laid out the way scene editors usually
are:

- **Toolbar** under the menus: the map tools (Select, Box, Face, Vertex,
  Edge, Knife, Merge) and **Play** in the middle (`map.play`, Ctrl+P / F9).
- **Hierarchy** at the left: every node as a tree by parent. Click a row to
  select the node (the map's selection is let go). Drag a row onto another to
  make it that node's child, or onto the empty space below the rows to make it
  a root; a loop is refused. The **+** on its title, or a right click, opens
  **Create Node** (a node with a Transform in front of the camera, or under
  the cursor in a 2D view, snapped to the grid), **Create Empty** (no
  components), **Create Child Node**, the templates there are
  ([Templates](#templates)), **Unparent** and **Delete**.
- **Inspector** at the right, with a second tab, **Map Properties**, that is
  the map's own inspector as it was (brushes, lights, models, entity
  properties). The dock turns to the Inspector when a node is selected and to
  Map Properties when something of the map is.
- **Create > Node** (`N`) and the scene's right-click **Create Node Here** make
  a node at the pointer the same way.

**The node is the object.** Its card, **Node**, is the object itself: its name,
its parent (a dropdown of the other nodes), its id and Delete. The components
are the cards below it, each with a fold arrow, its title and a **x** that
removes it. A PhysicsJoint's card is titled by its type: **Hinge Joint**
(revolute), **Slider Joint** (prismatic), **Fixed Joint**. There is no Hinge
component in the document: **Add Component > Hinge** adds a revolute
PhysicsJoint, and an Interactable and a Transform if the node lacks them, so a
hinge is the grab path Interactable + PhysicsJoint. **Slider** and **Fixed
Joint** do the same with their types (a slider's axis starts as 1 0 0); on a
node that already has a joint they change its type. **Add Component** also
offers Transform, Model, Geometry, Interactable and Physics Joint on their own;
what the node has already is greyed. It also lists every component the map's
QuiverScript declares (`_quiver_script`, read from the `.qs` while the map is
open). **Add Component > Spin** gives the node that component, every field at
its default, as one undo step. A script that does not parse is said on the
status line and in the menu, and the components read before the error are
still offered. The **x** on a script component's card removes it, one step.

Fields: three boxes with red, green and blue X, Y and Z tags for a vector;
number boxes whose tag or label can be dragged left and right to scrub the
value; text boxes; dropdowns for the joint type, the interaction kind and the
parent; a checkbox for **Use Limits** (`joint.enable_limit`), and Min and Max
for the limits, in degrees or units by the joint's type. A Model has its path
with a **...** list of the game's `progs/*.mdl`, `progs/*.bsp` and
`maps/*.bsp`, and its bounds; a new Model's bounds start as a 32-unit box. A
node with a Model has the model drawn at its Transform in every view, and its
bounds drawn as a box (both follow a drag).

Every edit goes through the same checks as `editor_node_set`
(`EditorNodeUI_SetField`) and is one undo step: a typed value when Enter is
pressed or the field is left (Escape gives it up), a dropdown choice, a
checkbox, a component added (a preset with all it adds) or removed, a
reparenting drag, and a whole scrub from press to release. A refused value
stays in its box with the reason on the status line. The panels are
`editor_node_panels.c`, built on the retained controls (`ui_control.c`) with
nothing of the engine, and tested headless (`editor_node_panels_test`).

A narrower window has no toolbar, Hierarchy or cards: the map's inspector
floats over the scene and lists the selected node's fields as rows, as below,
and the scene shows the node overlay at its bottom left. The console commands
work at any size.

### Markers in the views

Every node with a Transform is drawn as a diamond at its origin, in the 3D
view and the 2D views: blue, or green with a centre dot if it is grabbable
(an Interactable and a PhysicsJoint), white and larger if selected. A revolute
joint also draws its hinge: a short line along the axis from the pivot
(origin + anchor). A prismatic joint draws its slide instead: a line running
both ways along the axis through the pivot, with a tick across each end, so
the two are told apart at a glance. A fixed joint draws no line. The Transform origin is in the world, so a child's marker
is at its own origin; the hierarchy is not walked. A node without a Transform
has no place in the map and no marker (select it by name). At most 256
markers are drawn.

A click on a marker selects the node (the inspector shows it) and unselects
the map; dragging it moves its Transform origin, snapped to the grid, in the
2D view's plane or the 3D view's plane facing the camera, and marks the nodes
changed (`editor_save` writes them; Escape cancels the drag). A drag is one
step of the editor's undo history, in order with the map's own steps: Undo and
Redo move the node back and forth, select it, and mark the nodes changed.
Ctrl+click toggles the node and leaves the map's
selection as it is. A click without Ctrl on anything else unselects the node.

Which wins a click: the gizmo's arrows first; then a marker over a brush or
sector; between a marker and a point entity, the one nearer the mouse in a 2D
view or nearer the camera in the 3D view, and the point entity if they are as
near. In the 3D view a marker hidden behind solid geometry cannot be clicked,
and its lines are hidden by the depth test.

Selecting a point entity whose `targetname` is a node's name selects that
node. Otherwise use the console:

| Command | |
| --- | --- |
| `editor_nodes` | print the panel |
| `editor_node_new <name> [x y z] [parent id or name]` | place a free point node (it is selected) |
| `editor_node_select <id or name>` | select a node |
| `editor_node_interactable`, `editor_node_joint` | add the component, with its defaults, to the selected node |
| `editor_node_set` | list the selected node's fields and values |
| `editor_node_set <field>` | show one |
| `editor_node_set <field> <value...>` | set one, checked; a field of a component the node lacks adds the component |
| `editor_node_delete [id or name]` | delete a node, or the selected one (Delete does the same for the selected node when nothing of the map is selected) |
| `editor_node_remove <component>` | take a component off the selected node: transform, interactable, joint (physicsjoint), model, geometry |
| `editor_nodes_save` | write the nodes alone (they are also saved by `editor_save`) |

### Fields

In a narrow window (no panels) the floating inspector lists the selected
node's fields first, as rows like an entity's properties: a heading `Node <id> <name>`, a row for each field the
node has, and a `Set field` row that takes a field's name and value (and adds
its component). Enter applies a row; a refused value stays in the row to mend,
with the reason on the status line. `editor_node_set` does the same from the
console. Both go through `EditorNodeUI_SetField` (`editor_node_fields.h` has
the rules). Markers and hinge lines follow at once: they are rebuilt from the
document every frame.

| Field | Value |
| --- | --- |
| `name` | one word, unique |
| `parent` | a node's id or name, or `none`; a loop is refused |
| `transform.origin` (`origin`), `transform.angles` (`angles`) | x y z |
| `interactable.kind` | one word (grab, use, toggle...) |
| `interactable.prompt` | any text, no quotes; empty shows the kind |
| `interactable.strength` | 0 or more |
| `joint.type` | revolute, prismatic, fixed |
| `joint.axis` | x y z, not zero; made unit length |
| `joint.anchor` | x y z from the node's origin |
| `joint.limits` | lower upper, lower <= upper; degrees in -180..180 for a revolute joint, any units for a prismatic one (the unit is the joint type's; changing `joint.type` to revolute is refused while the limits are beyond 180 degrees). A range turns `enable_limit` on, `0 0` off |
| `joint.enable_limit` | 1/0 (yes/no, on/off); on needs a range |
| `joint.mass`, `joint.damping` | 0 or more (0: the server's default); damping is angular for a hinge, linear for a slider |
| `model.path` | one path, or nothing |
| `model.mins`, `model.maxs` | x y z; mins <= maxs unless the other is all zero |
| `geometry.ref` | `worldspawn`, `*N`, or the name of a referencable brush or brush group |
| `qs.<Component>.<field>` | a field of a component the map's script declares. A number, `1` or `0`, `x y z`, a targetname (or nothing, the world), or any text for a string. Setting one of a component the node has not got gives it that component first |

Examples: `editor_node_set joint.axis 0 0 1`, `editor_node_set joint.limits
-100 0`, `editor_node_set interactable.prompt "Open the door"`,
`editor_node_set parent frame`.

In a brush map, **Edit > Make Referencable** (or the same command on the
scene menu) names the selected brushes so they appear in that dropdown. One
brush that is already its own entity keeps that entity and gains a
targetname; brushes of the world, or several brushes, become one `func_wall`.
A `func_group` or `func_detail` is turned into a `func_wall`, because those
are folded into the world at compile time and would lose the name. Ctrl-click
selects more than one brush. The name is what `geometry.ref` stores. At
spawn the server uses that brush for the body's box, and the brush moves
with the node: a door swings it and a slider carries it. It is not left
where it was built, and it is not a loose `prop_movable` of its own.
`worldspawn` only sizes the box; the world is not moved.

In a sector map the same command names the selected props. A world room is
empty space, so it is refused: press `O` to make the sector a prop first.
One prop is named `brush` (then `brush2`, and so on); several share `group`.
At playtest they compile as one brush model, a `func_wall` (or a
`func_illusionary` when every one of them has collision off), with that
targetname, instead of being folded into the world. The name is listed in
the Geometry dropdown with `worldspawn`. A node that names it takes that
brush with it when the node moves.

### Undo

Deleting a node (`editor_node_delete`, or Delete) and removing a component are
undo steps too. **Children of a deleted node are not deleted**: they take its
parent (or become roots), because the hierarchy is a relation, not ownership.
Undo brings the node back with its id, components and children. Removing an
Interactable or a PhysicsJoint makes the node not grabbable, and its marker
turns blue at once (markers are rebuilt each frame); a node without a
Transform has no marker. A component is removed with the **x** on its card or
`editor_node_remove` (a node's fields can be empty by themselves, a prompt or
a model path, so emptying a field does not remove its component). One node is
selected at a time, so one is deleted.

Every node change is one step of the editor's undo history, in order with the
map's own steps: a drag, `editor_node_new`, `editor_node_interactable`,
`editor_node_joint`, and each field or parent set. Undo and Redo carry it
out, select the node it changed (none for an undone placing), and mark the
nodes changed. A refused value or one that changes nothing is no step. A drag
is kept as the node's origin before and after; any other change as the node
document's text before and after (it is small). The map's own snapshots are
as they were (`editor.c`); `editor_node_ui.c` keeps the node steps and the
order of both, 32 at most like the map's history. A new or reloaded document
forgets them.

## Templates

A template is a node, and any nodes under it, kept in a file of its own to
be placed again and again, the way a classname is placed in a Quake map:
`templates/<name>.node.json` in the game's folder (or a pak). Its schema is
the node file's below; the name is the file's (letters, digits, `_` and `-`).
Transform origins in it are relative to the template's origin, which is its
root node's place, so the root's origin is `0 0 0`.

- **Placing**: the Hierarchy's **+** or right-click menu lists every
  template as **Template: <name>**; choosing one places it like Create Node
  (in front of the camera, or under the cursor in a 2D view, snapped), selects
  it, and is one undo step. The root is named after the template
  (`door_hinged`, then `door_hinged_2`...), the others keep their names or get
  a `_2`; ids are fresh, the relation inside the template is kept, and every
  Transform origin is moved by the place.
- **Saving**: **Save as Template** on the Node card writes the selected node
  and every node under it to `templates/<node name>.node.json` in the game's
  folder (a name that is not a file name has its other characters made `_`),
  replacing a template of that name, with origins made relative to the node.

**Instances are copies, not links.** A placed template is ordinary nodes in
the map's nodes.json with nothing that points back at the template, so
editing or deleting a template later changes no map. A link with per-field
overrides would need the document, the fields, undo and both loaders to know
which values were overridden; that is more than this needs, so copy on place
it is. Because instances are plain nodes the server's loader
(`sv_node_loader.c`) needed no change, and a template file is itself a node
document the loader (and `EditorNode_Parse`) reads.

The engine's own pak ships two starters:

| Template | |
| --- | --- |
| `door_hinged` | Interactable grab ("Open"), revolute PhysicsJoint about Z at the hinge edge, limits -100..0 degrees, 40 kg, damping 1; Model bounds 0 -4 -48 .. 56 4 48 (a 56x8x96 door), no model path yet |
| `drawer_slider` | Interactable grab ("Pull"), prismatic PhysicsJoint along X, limits 0..24 units, 8 kg, damping 4; Model bounds -12 -16 -6 .. 12 16 6, no model path yet |

Give an instance its Model path in the Inspector (or save your own template
with one). `editor_node_template.c` is the pure part (placing, writing,
names; tested by `editor_node_template_test`); `editor.c` lists, reads and
writes the files.

## On the server: components in the ECS

The node components are not a model of their own on the server. Each node's
entity has them as components of the server's ECS, the same kind a
QuiverScript script declares: `NodeTransform`, `NodeInteractable`,
`NodeJoint`, `NodeModel` and `NodeGeometry`, with the values of the file, and
the engine's `NodeBody` for a grabbable one. A component the script declares,
attached in the editor, is given too, by that name, once the game code has
registered it (`ecs_add` sees the same component). A float field is the
number, a bool is `0` or `1`, a vector is three words, a string is a level
string, and an entity field is the entity of that targetname, or a node of
this file by its name when no targetname matches, or the world. A component
the loaded game does not declare is skipped. Scripts see all of these by name
in `with`, `without` and `ecs_has` and read and write their fields; a saved
game keeps them. The layouts, the names and how a body is made are in
[ecs.md](ecs.md#the-node-components); a script's view of them in
[quiverscript.md](quiverscript.md#the-engines-node-components).
`ecs_components <entity>` in the console lists what one entity has.

Nothing of the document is kept once the entities are made: what a node is,
is on its entity. A loaded game has its entities and their components from
the save, not from the file, so a node file changed since the game was saved
changes nothing in it.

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
| PhysicsJoint | `joint` "revolute" (or "prismatic", "fixed"), `axis` (0,0,1), `anchor` 0, `limits` [lower, upper] in degrees (revolute) or game units (prismatic), `enableLimit` (true if `limits` are given and differ), `mass` kg, `damping`, `stopPlayer` ("off", or "limits", "always"; a bool is accepted, true meaning always); 0 for mass or damping is the server's 50 kg and 1.0. `stopPlayer` off, the default: walking into the body pushes it and does not stop the player. "always": it is a wall. "limits": it stops the player only when that push would drive a hinge or a slider past a limit, and is pushed otherwise, so a closed door still opens the way it can swing. A brush the node's Geometry drives uses this too. A fixed joint cannot be pushed and always stops the player (a locked door); `stopPlayer` is ignored. "limits" with the limits off is the same as off |
| Model | `path`, `mins`, `maxs`: the body's box about the node's origin |
| Geometry | `ref`: "worldspawn", "*N", or the targetname of a referencable brush or group |
| a script component | `type` is the name the script declares (`Spin`), and every other key is a field: a number, `true`/`false`, a vector of three, or a string. A key the script does not name is kept. A field the file leaves out is the default (0, false, or nothing) once the script is known |

```json
{"type": "Spin", "turns": 1.5, "axis": [0, 0, 1], "fast": true, "partner": "lever", "note": "creaks"}
```

A node with a Transform, an Interactable, or any script component becomes an
entity. `axis` is in the world; the pivot is the Transform's `origin` plus `anchor`.
Limits are measured from the pose the body starts in. A node with an
Interactable and a PhysicsJoint gets a Box3D body and joint, whose box is the Model's bounds, else the bounds of the model `path` names,
else the brush model of the Geometry `ref` (about the origin), else a cube of
32 units. A Model `path` that exists is precached and shown while the map is
loading.

## Joint types and the grab

The grab (`sv_grab.c`, use key held, look moving) asks the ECS for the
entities with a `NodeInteractable`, a `NodeJoint` and a `NodeBody`, casts the
look's ray at each one's body, and takes the nearest within reach; the
joint's type decides what it does (the pure part is `sv_grab_joint.c`). Any
entity with those components is grabbable, a node of the map or one game
code gave them to. `SV_NodeLoader_Joint` reads the type from the `NodeJoint`
and the pivot and axis from the `NodeBody`. `grab_probe x y z pitch yaw` in
the console says what an eye there, looking that way, would take hold of.

| `joint` | Box3D | Axis | Limits | Grab applies |
| --- | --- | --- | --- | --- |
| `revolute` | revolute joint to a still anchor body at the pivot (`PhysB3_CreateHinge`) | the hinge axis | degrees, -180..180 | a torque about the axis: lever from the axis to the held point x the pull of the look |
| `prismatic` | prismatic joint (`PhysB3_CreateSlider`; `b3CreatePrismaticJoint`) | the slide direction | **game units** (32 to a metre), any ordered pair, from the starting position | a force along the axis (`PhysB3_ApplyForce`, newtons): the look's pull projected on the axis; a pull across it does nothing |
| `fixed` | weld joint to the world (`PhysB3_CreateWeld`; `b3CreateWeldJoint`, maximum stiffness) | unused | ignored | nothing: it can be taken hold of and does not give. It always stops the player, a locked door included |

A prismatic body does not turn and does not move off its axis, and stops at
its limits when `enable_limit` is set; without them it slides on, slowed only
by `damping` (a linear damping a second, 1.0 by default). The Box3D weld is a
soft constraint solved iteratively, so a very large force can still stretch it
a little; the grab never applies any. Force is in newtons as Box3D has it: the
grab's strength (`sv_grab_strength`, newtons) times the share of effort, along
a unit direction, so nothing is converted; a torque's lever is in units, so
its newton-units are divided by 32 to newton metres.

## What the player is shown

An interactable's `prompt` is drawn over it while the player can see it: in
front, within 1024 units, and not behind a wall. A listen server draws that
for its own player; a remote client does not have the server's components to
read. A prompt left empty shows the kind instead (`grab`), so a thing that
can be taken hold of is not silent. `+use` is `R` in the engine's defaults, and
its name is drawn with the words (`[R] Open`). A game may bind another key.

A shot pushes the body. The weapons' tracelines (a shotgun's pellets, the
axe) and a missile that hits the brush a node drives, or the node itself,
give its Box3D body an impulse along the shot, at the point that was hit. A
hinge swings the way the shot was going: a shotgun blast into a door of the
usual mass (about 40 to 50 kg) carries it open, and one pellet nudges it. A
shot into the stop does not open it; the joint will not turn that way. A
slider is shoved by as much of the shot as lies along it. A weld does not
give. A loose prop is pushed the same way, as itself. A heavier door takes
more. A rocket hits harder than a nail.
