# Entity-component system

The engine has a small native C ECS for incrementally migrating entity work.
It is not a replacement for the QuakeC virtual machine, edict ABI, wire entity
numbers, or renderer-owned entity storage. Server QuakeC, client QuakeC, and
network-render entities each have their own world. Worlds and their contents
are owned by the main thread; there is no concurrent mutation or automatic
system scheduling.

The server and client `max_edicts` setting defaults to 1,048,576, the most
the engine supports. The count includes the world and reserved client slots. QuakeC represents entity addresses as signed 32-bit
byte offsets, so a mod with unusually large entity fields may have a lower
effective limit; the engine rejects configurations whose edict allocation
would exceed that address space.

The limit reserves address space, not memory. The edicts, the client's
entities and the ECS slot table are set aside for `max_edicts` entries, and
an entry takes memory when it is first used: a dedicated server on `e1m1`
holds 69 MiB at the default, as it does at `max_edicts 32000`, and a server
filled by a script grew from 97 MiB with 26,000 entities to 488 MiB with
401,000, about a kilobyte each with stock game code. Memory an entity took
is kept until the map changes. A component's storage is likewise reserved
for every slot and touched only where an entity has the component. Debug
builds still write to every edict at map load, and so hold all of it.

Older network protocols retain their entity limits. PEXT2 remote clients are
limited to 32,000 by default because their actual capacity is not negotiated;
server operators may raise `sv_pext2_maxentities` for known-capable clients
whose own `max_edicts` is configured high enough. A local PEXT2 client uses the
server's configured limit. Beam, lightning, and trail messages with entity
owners above 32,767 are omitted where their legacy wire formats cannot safely
encode them; custom mod messages must also respect their peers' protocols.

## Using the core

`Quake/ecs.h` declares the interface. Create a world with a fixed slot capacity,
register components (up to 64 per world), and spawn entities at the slots owned
by the calling subsystem. Each handle contains a world identity, slot, and
generation. `ECS_Alive`, `ECS_Get`, `ECS_Add`, `ECS_Remove`, and `ECS_Despawn`
reject handles from another world or an earlier occupant. Destroying and
recreating a world invalidates all of its handles. Spawning an already-live
slot returns its current handle. Components are zero-initialized on addition;
removing and adding one again clears it. Component pointers remain at stable
addresses until world destruction, but their contents stop belonging to an
entity when that component or entity is removed.

Use `ECS_NextUntil` with `ECS_MASK(component)` to query matching live slots in
ascending order, or `ECS_Next` to search the whole world. Re-query starting at
one past the last slot after each entity: mutations are immediate and a later
slot spawned during a callback must be visible in that same ordered traversal.
These APIs do not implicitly defer structural changes. Registered component
storage is allocated for the world's full capacity; `ECS_BytesAllocated`
reports core allocations, excluding allocator overhead and referenced external
objects.

## Systems

Server game code can have *systems*: QuakeC functions that the engine calls
once each physics tick for every entity that has the components the system
asks for. A system is registered with the `ecs_system` builtin, normally by
the `quiver_ecs_register` function that [QuiverScript](quiverscript.md) writes
for a script's `system` declarations; the engine calls that function when the
game code is loaded, before any entity is spawned.

```
void(string name, void(entity e, float time) fn, string with, optional string without) ecs_system = #0;
```

`with` and `without` are component names divided by spaces or commas, at most
eight in each. An entity is given to the system when it has every component
of `with` and none of `without`. The world entity is never given to a system.
Components are known by name: those game code declares (below), and the
engine's own, which are `StressMarker` and `RippleMarker` on the stress
levels described in [ECS stress measurements](ecs-stress.md). A system that
asks for a component nobody has provided waits, and is not run, until one
is; a component it refuses and nobody provides is no reason to wait.

Systems run in the order they were registered, after the map's
`quiver_map_tick` and before entity physics, on every tick that runs physics;
not while the game is paused, and not during the two settling frames of a map
start. Each call has the entity as its first parameter and as `self`, the
tick's time as its second parameter and as `time`, and `world` as `other`.

All the calls of one system are made in a single run of the interpreter
(`PR_ExecuteBatch`): the engine finds the next entity and re-enters the
function without leaving it, which costs about half as much per entity as
calling `PR_ExecuteProgram` for each. The query is made afresh after every
call, from the slot after the last entity, so a call may free or spawn
entities, itself included: a freed entity is not visited, and one spawned in
a later slot is visited in the same tick. Each call has the runaway-loop
allowance of an ordinary call.

`ecs_systems` in the console lists the registered systems with their
queries, whether each is running or waiting, how many entities the last tick
gave it, and its mean and last time per tick in milliseconds.

## Components declared by game code

Server game code can declare components of its own. Their data is kept in
the server's ECS world, beside the entity rather than in its QuakeC fields:
an entity that does not have the component pays nothing for it, and a system
can ask for the entities that have it.

```
float(string name, string layout, string fields) ecs_component = #0;
void(entity e, float component) ecs_add = #0;
void(entity e, float component) ecs_remove = #0;
float(entity e, float component) ecs_has = #0;
float(entity e, float component, float word) ecs_get_f = #0;
entity(entity e, float component, float word) ecs_get_e = #0;
vector(entity e, float component, float word) ecs_get_v = #0;
void(entity e, float component, float word, float value) ecs_set_f = #0;
void(entity e, float component, float word, entity value) ecs_set_e = #0;
void(entity e, float component, float word, vector value) ecs_set_v = #0;
string(entity e, float component, float word) ecs_get_s = #0;
void(entity e, float component, float word, string value) ecs_set_s = #0;
```

`ecs_component` declares a component and returns the number the other
builtins know it by. The layout has a letter for each field: `f` for a float,
`v` for a vector, `e` for an entity, `s` for a string; an empty layout is a
tag, which an entity has or has not. The third argument, which may be left
out, names the fields, divided by spaces, a name for each letter: the engine
needs the names only to give an entity the component from a map's node
document ([below](#the-node-components)). Up to 32 components of up to 32
fields each can be declared, besides the engine's node components. Declaring
a name again with the same layout returns the same number; with another
layout, or with the name of one of the engine's own components, it is an
error. [QuiverScript](quiverscript.md) writes these
calls for a script's `component` declarations, and field access as
`e->Name.field`.

A field is named by the number of 32-bit words before it in the component:
one for each float, entity or string, three for each vector. A string field
holds a string as an entity's string field does: give it one that lasts (a
literal, or one game code keeps), not a temporary one. `ecs_add` gives an
entity the component with every field zero, and does nothing to one that has
it; the world entity cannot have components. Reading or writing a field of a
component the entity does not have is a program error that names the entity
and the component, as is a word past the component's end. Removing an entity
removes its components with it, and the entity that later takes its number
starts with none.

A saved game carries the components. They are written in its extended block
as one line for each component on each entity,
`ecs.c <entity> <component> "<layout>" <values>`, with floats in enough
digits to read back exactly, entities by number and strings in quotes (their
first 255 characters, a double quote in one written as a single quote), and
put back when the game is loaded. An engine without this ignores the lines. If the game code
has changed since the save, so that a component is gone or has other fields,
that component's lines are left out with a warning. A component's number is
a QuakeC global like any other and is saved with the rest.

A component game code marks with `persist_component` (`persist component` in
QuiverScript) stays on a player through a level change: see
[Between levels](quiverscript.md#between-levels).

`ecs_components` in the console lists the components game code has declared
and the node components, with their layouts, how many entities have each and
their fields' names, and the engine's;
`ecs_components <entity number>` prints the components one entity has, with
their values.

Each access is a builtin call, which costs about as much as five ordinary
instructions. A component earns its keep by what it lets a system skip, by
making a query pick out a few entities among many, and by keeping data off
entities that do not need it; not by being faster to read than a field.
Rewriting the ripple to keep each marker's distance from the middle in a
component, instead of working it out every tick, removed a square root and
three instructions and added one access, and ran in the same time.

### Components the engine works on

A component declared by game code can also be the input of a system of the
engine's own. The engine looks for a name and a layout it knows
(`SV_ECS_ScriptComponent`) and works on the entities that have it, in C,
after the game's systems have run. Navigation is the first: game code
declares `NavAgent`, fills in where each entity is to go, and the engine
moves it. See [navigation](navigation.md#in-the-game). `Ragdoll` is the
second: an entity that has it is a body of particles and joints that falls
down. See [physics](physics.md#on-the-server). `ExactBox` is the third: an
entity that has it is moved as the box it is, of whatever size. See
[stance](stance.md#for-game-code).

## The node components

The components a map's node document gives its entities
(`maps/<map>.nodes.json`, [node_integration.md](node_integration.md)) are
components of this same kind: the engine declares them as game code declares
its own, with `ecs_component`'s layouts, after game code has said what it
has, so that game code's components keep the numbers they had before these
existed. They are in the same table, kept in the same world, listed by
`ecs_components`, saved and loaded with a game as game code's are, and a
system asks for them by name. One table, `Quake/node_components.h`, says what
they are for the engine and for the QuiverScript compiler.

| Component | Layout | Fields | From the node file |
| --- | --- | --- | --- |
| `NodeTransform` | `vvf` | `origin`, `angles`, `scale` | Transform: where the node was placed. The entity's own `origin` and `angles` are where it is now |
| `NodeInteractable` | `ssf` | `kind`, `prompt`, `strength` | Interactable |
| `NodeJoint` | `fvvffffff` | `joint` (0 revolute, 1 prismatic, 2 fixed), `axis`, `anchor`, `lower`, `upper`, `limited`, `mass`, `damping`, `stop` (0 off, 1 always, 2 when at limits) | PhysicsJoint (`limits` are `lower` and `upper`, `enableLimit` is `limited`, `stopPlayer` is `stop`). A fixed joint always stops the player; `stop` is ignored |
| `NodeModel` | `svv` | `path`, `mins`, `maxs` | Model |
| `NodeGeometry` | `s` | `ref` | Geometry |
| `NodeBody` | `ffvvvv` | `body`, `state` (0 waiting, 1 bound, 2 failed), `pivot`, `axis`, `mins`, `maxs` | none: the engine's record of the Box3D body made for the entity |

The names begin with `Node` because a component's name is a global variable
of the compiled game code: `Model` would be a near miss of the standard
`model` field, and a game may well have a `Transform` of its own. In the
editor and the node file they keep their short names.

Any entity that has a `NodeInteractable` and a `NodeJoint` is grabbable,
whoever gave them to it: the first time the engine sees one with both (at
spawn, for a node, or on the next tick, for one game code gives them to) it
adds a `NodeBody` that says where the pivot and axis are in the world and
what box the body is, and makes the Box3D body and joint when there is a
Box3D world. The grab (`sv_grab.c`) asks the ECS for the entities with all
three, then casts a ray at each body. The joint is made from the
`NodeJoint` as it is then; changing it later changes nothing until the
entity loses its `NodeBody` (`ecs_remove`), when it is described and made
again. A saved game keeps the components and not the bodies: after a load,
the `NodeBody` that says `bound` finds no body and the body is made again
where the entity is.

Game code reads and writes them as its own components; a QuiverScript
script names them without declaring them (see
[QuiverScript](quiverscript.md#the-engines-node-components)). Other QuakeC
declares them with the layouts above, which returns their numbers:
`NodeJoint = ecs_component("NodeJoint", "fvvffffff");`. The engine's
`NodeBody` is for reading.

## Compatibility bindings

Each QCVM binds its live edict slots to components pointing to stable edicts and
their engine-owned timing data. The timing component's backing storage stays
inside the edict: this preserves full-edict snapshots, fast-load behavior, and
retained pointers during QuakeC callbacks without maintaining a second copy.
QuakeC fields, including mod-defined fields, are still authoritative. The
server physics system visits live bindings in edict order and continues to run
QuakeC callbacks synchronously. A load or fast-load rebuilds the world and
invalidates its previous ECS handles; ordinary edict slot reuse advances the
slot generation. World, client slots, edict free-list and protocol numbers
retain their existing rules.

The client render world binds initialized network protocol slots to existing
`entity_t` objects. These ECS handles identify client protocol slots, not
individual server-edict incarnations. Relinking iterates bindings in protocol
order while retaining the existing interpolation, effects and render-entity
pointers. Static and temporary render entities and the viewmodel still use
their original paths. Map changes and connection resets destroy the bindings;
demo seeking keeps the existing protocol slot storage.

Run `ecs_stats` in the console to report the currently allocated server,
client-QuakeC, and client-render ECS storage and the number of initialized
client protocol slots. It does not include legacy edict and render entity
storage or allocator bookkeeping.

## Validation and benchmarks

`meson test -C build --print-errorlogs` includes core lifetime and mutation
coverage. On Linux with GCC or Clang, it also tests isolated server and client
QuakeC VM bindings and client relinking with synthetic network state and
renderer stubs; this does not simulate actual packet loss. With local Quake
PAK files and a Vulkan display, use
`tests/smoke_ecs_gameplay.py --binary build/vkquake --basedir /path/to/quake`
to exercise live save/load, map resets and demo seeking. The existing
`tests/smoke_sector_props_runtime.py` exercises player pushing and physics.

To compare a preserved pre-ECS executable with a new release build, run:

```
python3 tests/bench_ecs.py --baseline /path/to/old/vkquake \
    --candidate build/vkquake --basedir /path/to/quake
```

Each engine runs separately with disposable configuration. Alternating pairs
compare warmed, uninstrumented timedemos and independently sampled live server
physics times. Results include ECS-owned allocation and whole-process RSS;
RSS includes renderer, game assets and allocator effects, so its difference is
not a precise ECS allocation measurement. The timing samples are workload- and
machine-dependent; ECS does not by itself guarantee a speedup.

Further stages can migrate additional engine-owned components and systems after
measuring them, while retaining the QuakeC ABI and synchronously ordered
callbacks for compatibility. Parallelism requires an explicit proof that a
system cannot observe or mutate shared gameplay or renderer state concurrently.

A local release comparison on a Ryzen 9 7900X / RTX 4080 at 1280×720,
using four alternating pairs and three measured `demo1` replays per process,
measured median frame times of 0.553 ms before and 0.557 ms after (median
paired change +0.3%). In separate six-second `e1m1` samples with `sv_speeds`,
median physics cost was 0.0365 ms before and 0.0405 ms after (median paired
change +8.8%). The first ECS implementation measured +17.4% for that physics
sample; replacing three lookups per entity with one reduced the observed
increase. These microsecond-scale samples vary across runs, so the residual
increase is a limitation to investigate on other maps and machines rather than
a general performance claim. The ECS worlds reported 1,025,056 bytes each for
the server and client render worlds, with client QuakeC inactive. Whole-process
RSS varied by several MiB between runs and is not a reliable isolated measure
of that allocation.

`tests/smoke_ecs_quakec.py` additionally builds a custom-field and callback
mutation probe with an external `fteqcc`, GPL id1 QuakeC sources and local PAKs.
It checks same-frame changes and slot reuse against actual QuakeC execution;
run it against both the baseline and candidate when those dependencies are
available. The source and compiler are inputs, not installed or modified by the
test. For example:

```
python3 tests/smoke_ecs_quakec.py --binary build/vkquake \
    --basedir /path/to/quake --compiler /path/to/fteqcc \
    --quakec-source /path/to/id1-quakec
```
