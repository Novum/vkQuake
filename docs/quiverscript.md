# QuiverScript

QuiverScript is a small C-style scripting language that is transpiled to
QuakeC and compiled together with bundled id1 1.01 game sources. Scripts run
in the existing server QuakeC VM. The current language is an initial subset,
not full C: it supports named functions, globals and locals, `float`, `bool`,
`vector`, `string`, and `entity` values, assignment, arithmetic and comparison
expressions, function calls, `if`/`else`, `while`, `for`, and `return`. Declare
loop variables before a `for` loop. `bool` is represented by a QuakeC float.
Vector members use QuakeC's `_x`, `_y`, `_z` spelling, such as `position_z`.
`sin`, `sqrt`, and standard id1 QuakeC builtins such as `setorigin` are
available. Arrays, structures, classes, and switch statements are not yet
supported; [components](#components) are the way to keep a record for an
entity. The FTEQCC compilation step checks expression and function types;
its diagnostics point back to the `.qs` source.

For maps with a `_quiver_script` property, `void quiver_map_start()` is called
once after a fresh map starts and `void quiver_map_tick(float tick_time)` runs
once per server physics tick. Both callbacks are optional. Loading a save
restores game state without running the start callback again.

## Systems

A script declares a *system* with the entity it is given, optionally the
tick's time, and the components an entity must have for the system to be
given it:

```c
system ripple(entity target, float tick_time) with RippleMarker {
    vector position = target.origin;
    position_z = 160.0 + 24.0 * sin(tick_time);
    setorigin(target, position);
}
```

The engine calls the body once each server physics tick for every entity
that has all the components after `with` and none of those after `without`;
both lists are optional, and are names divided by commas, at most eight each.
`system name(entity e)` is the form without the time. Inside the body the
entity is also `self` and the time is also `time`. A system is an ordinary
function in the compiled game code, and the script may call it itself. The
words `system`, `with` and `without` mean something only in a declaration at
the top level of a script. Systems, the order they run in and what may be
done inside one are described in [Entity-component system](ecs.md).

## Components

A script declares a *component*: a small record that some entities have,
kept by the engine's ECS instead of in the entity's fields.

```c
component Spin {
    float turns;
    vector axis;
    entity partner;
    bool fast;
}
component Frozen { }        // no fields: a tag

system setup(entity e) with RippleMarker without Spin {
    ecs_add(e, Spin);       // every field starts at zero
    e->Spin.axis = '0 0 1';
    e->Spin.partner = e;
}

system spin(entity e, float t) with Spin without Frozen {
    e->Spin.turns += 1;
    e->Spin.axis_z = t;
    if (e->Spin.turns > 100) { ecs_add(e, Frozen); }
}
```

Fields are `float`, `bool`, `vector`, `entity` or `string`. A string field
holds a string as an entity's string field does: a literal, or a string that
lasts, not a temporary one such as `ftos` returns. `e->Name.field` reads a field and, at the start of a statement,
assigns one, with `=`, `+=`, `-=`, `*=` or `/=`. A vector field's parts are
`field_x`, `field_y` and `field_z`, as for a vector variable. The entity
before `->` is a single name (`e`, `self`, `other`), so for
`self.enemy->Spin.turns` put the entity in a variable first; one field is
assigned in a statement, and an assignment is a statement of its own, not
part of a condition. `ecs_add(e, Name)`, `ecs_remove(e, Name)` and
`ecs_has(e, Name)` give, take and test for a component. Using a field of a
component the entity does not have stops the game with an error that says
which entity and which component, so test with `ecs_has`, or let a system's
`with` guarantee it.

A component's name is a global variable in the compiled game code (it holds
the component's number), so it must not be the name of anything else there:
`touch`, `use` and `think`, for instance, are entity fields of the standard
game code, and cannot be a component's or a system's name. Components are
saved with the game. How they are stored and what they cost is in
[Entity-component system](ecs.md).

### The engine's node components

The components a map's node document gives its entities are known to every
script by name, without being declared: `NodeTransform`, `NodeInteractable`,
`NodeJoint`, `NodeModel`, `NodeGeometry` and `NodeBody`. Their fields are in
[ecs.md](ecs.md#the-node-components). A script uses them as its own, in
`with` and `without`, `ecs_has`, `ecs_add` and `e->NodeJoint.axis`:

```c
component Creak { float swung; }

// Every grabbable node of the map that has been given its body: how far it
// has turned from where it was placed.
system creak(entity e, float t) with NodeInteractable, NodeJoint, NodeBody, NodeTransform {
    if (e->NodeBody.state != 1) { return; }
    if (!ecs_has(e, Creak)) { ecs_add(e, Creak); }
    e->Creak.swung = vlen(e.angles - e->NodeTransform.angles);
}

// A crate the map does not have, made grabbable by its components alone:
// it slides along x.
void quiver_map_start() {
    entity crate = spawn();
    setorigin(crate, '512 0 64');
    ecs_add(crate, NodeInteractable);
    crate->NodeInteractable.kind = "grab";
    ecs_add(crate, NodeJoint);
    crate->NodeJoint.joint = 1;
    crate->NodeJoint.axis = '1 0 0';
}
```

Declaring one of them is an error. They
do not count towards the 32 components a script may declare. The example is
`Misc/scripts/node_components.qs`.

The same script's own components can be put on a node in the editor. Add
Component lists every `component` the map's `_quiver_script` declares, the
fields edit like the built-in ones, and at map start the node's entity is
given those components in the ECS (see
[node_integration.md](node_integration.md)). `e->Spin.turns` is then the value
set in the inspector.

The ripple example is `Misc/scripts/ecs_ripple.qs`: one system, given every
ripple marker of the stress levels. It receives the actual authoritative
entity, and `setorigin` updates it. Game code built before systems existed,
with a `quiver_ripple_tick(entity target, float tick_time)` function and no
systems of its own, still works: the engine runs that function as a system
over the ripple markers.

## Story and events

A name that begins with `$` is a number the [story](dialogue.md#the-story)
remembers: it is kept across levels and in saved games, and the dialogue files
read and change the same numbers. For a script's own variables of other kinds,
see [Between levels](#between-levels).

```c
if ($trust >= 3) { $door_open = 1; }
$visits += 1;
```

`$name` may be read anywhere in a function and set with `=`, `+=`, `-=`, `*=`
and `/=` as a statement of its own. It cannot be used outside a function.

`on name { ... }` is what happens when a dialogue reaches `@ name`, or, for
`dialogue_start` and `dialogue_end`, when a talk begins and ends. In it `self`
is the player and `other` is whom they talk with.

```c
on door_opens {
    entity door = find(world, targetname, "bedroom_door");
    if (door != world) { remove(door); }
}
```

`dialogue_start`, `dialogue_active`, `dialogue_end`, `story_get` and
`story_set` are described in [dialogue.md](dialogue.md#game-code), and
`character_tell` and `character_name`, for people built from parts, in
[characters.md](characters.md#in-a-game).
`lipsync_length`, how long the lip sync of a voice line lasts, is in
[lipsync.md](lipsync.md#in-the-game).
`anim_play`, `anim_stop`, `anim_layer` and `anim_length`, animation clips on MDX models, are in
[mdxanim.md](mdxanim.md#playing-a-clip).
`animgraph_set`, `animgraph_param`, `animgraph_paramv`, `animgraph_paramid`, `animgraph_get`, `animgraph_state` and
`animgraph_rootmotion`, animation graphs on MDX models, are in
[animgraph.md](animgraph.md#phase-2-the-graph-runtime-as-built).

## Between levels

A level change (`changelevel`) loads the game code afresh, so an ordinary
variable begins the next level as it was declared, and every entity of the
old level is gone. What is marked `persist` goes along.

```c
persist float day = 1;          // 1 in a new game
persist string came_from = "home";
persist vector last_seen;
persist bool told;

persist component Purse { float coins; }

void quiver_map_start() { day += 1; }
```

A `persist` variable is a `float`, `bool`, `vector` or `string`, declared on
its own outside any function, with or without a value to begin a new game
with. Code uses it like any other variable. In the next level it is what it
was when the last one was left, from before the first entity of the new level
is spawned. An `entity` cannot be `persist`: none of them come along.

A `persist component` stays on a player: one who has it when a level is left
has it in the next, with its fields as they were, before the game code is
told the player has arrived. An `entity` field comes through as `world`. On
anything but a player the component goes with its entity, like any other.

What is carried, together with the [story's numbers](#story-and-events), is
what the next level begins with, and it is kept while that level lasts, as
Quake keeps a player's weapons and health:

- `restart` (and dying, in a game with no saved game to go back to) begins
  the level again as it was entered: `persist` variables, kept components and
  the story are as they were on arrival, not as they were a moment ago.
- A saved game holds the variables and components as they are, and also what
  the level was entered with, so the same is true after a load.
- `map`, which starts a new game, begins with nothing carried.

`carried` in the console lists what the running level was entered with.

Under this the engine has seven builtins that other QuakeC can use directly;
`sv_carry.h` describes them. QuiverScript writes the calls: a function
`quiver_persist_save` the engine runs as a level is left, which hands over
each variable, and lines that take each back as the game code is loaded.

Saved games hold every script variable, `persist` or not, including vectors
and those declared with a value.

## Building

A normal Meson build produces `build/quiverscript`, `build/fteqcc`, a staged
`build/id1-quakec` source directory, and `build/quiver_ripple/progs.dat`. GNU
Make on Unix stages corresponding files beside `Quake/vkquake`. No Python is
needed by the compiled script builder or at game runtime. To compile another
script into a separate game package, pass absolute tool and source paths:

```sh
build/quiverscript build --script "$PWD/Misc/scripts/ecs_ripple.qs" \
  --game-dir "$PWD/build/my_script_game" \
  --qcc "$PWD/build/fteqcc" --qc-source "$PWD/build/id1-quakec"
```

The game code is compiled with FTEQCC's optimisations off except four that
leave fewer instructions to run and that FTEQCC itself has on by default
(`-O0 -Ot -Oi -Op -Oa`): an assignment in one instruction instead of two,
`if (!x)` in one, a float parameter passed as one float, and arithmetic on
constants done by the compiler. The ones that strip names from the compiled
file stay off, so error messages and `edict` listings read as before.

The generated `quiverscript/generated.qc` is retained in the package for
inspection. A failed transpilation or QuakeC compile does not replace an
existing `progs.dat`. To run the bundled demo from a standalone game directory,
copy `build/quiver_ripple` into the directory holding your `id1` folder, then
start vkQuake with `-game quiver_ripple +map ecs1024` (or `ecs32768` for the
larger workload). This package is separate
from and does not replace the active mod. Quake game assets remain required.

FTEQCC is vendored from fte-team/fteqw commit
`f09ac7cccd2d713ddf881d3f1324703082c2cfe4`; the id1 sources are from
id-Software/Quake-Tools commit `c0d1b91c74eb654365ac7755bc837e497caaca73`,
`qcc/v101qc`. Both are distributed under GPLv2; see the LICENSE in each
vendored directory. FTEQCC is built without zlib support because this workflow
compiles plain source files.
