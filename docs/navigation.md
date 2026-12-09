# Navigation

Path finding for agents that walk. The model is Areafinder's, ported to plain C
with `z` up and one world space:

```text
Areas and Portals          the world's topology
polygons of one Area       where an agent can stand, and which share an edge
semantic bits              what an Area, polygon or Portal is
traversal policy           what one agent may cross and what it costs it
path                       guidance: Areas, Portals, a corridor, steering targets
```

A path moves nothing. What follows it decides how.

The `nav_*` modules have no engine dependencies. The server builds a map's
floors with them and moves entities that game code marks as agents; see
[In the game](#in-the-game) and the [showcase level](#the-showcase-level).
A map made in the editor's sectors also has its rooms and the openings
between them made into Areas and Portals; see
[Rooms from the map editor](#rooms-from-the-map-editor-quakenav_sectorsh).

## The graph (`Quake/nav_graph.h`)

A graph is flat arrays addressed by index: Areas, convex polygons, their
vertices, directed adjacency between polygons of one Area, and Portals between
Areas. Index order is the tie-break of every search, so the same build gives
the same paths.

- A polygon is planar, convex and has 3 to 16 corners; it may slope. Either
  winding is taken and stored counter-clockwise.
- `NavGraph_Finish` finds the edges that polygons of an Area share: edges that
  run against each other within the tolerances and overlap by at least a unit.
  A generator that already knows its neighbours joins them with
  `NavGraph_Connect` instead, and an Area joined that way is not searched for
  shared edges.
- A Portal leads from a span on an edge of one polygon to a span on an edge of
  a polygon in another Area, one way or both. Where the two spans lie apart it
  is a teleporter.
- Polygons, adjacencies and Portals each have an `enabled` flag: a door closes
  by clearing one.
- A finished graph is changed through `NavGraph_SetPolygonEnabled`,
  `NavGraph_SetAdjacencyEnabled` and `NavGraph_SetPortalEnabled`. Each Area
  counts the changes made in it (`revision`), which is what a
  [Portal-pair cache](#the-portal-pair-cache) checks its entries against. A
  change written straight into the arrays (a flag, an Area's or a polygon's
  masks) is counted with `NavGraph_Changed`; without it a cache keeps ways
  the change made wrong. Every finished graph has a `generation` of its own,
  so a graph rebuilt in the same place is still a new one.

Areas, polygons and Portals carry two masks of up to 256 bits each: semantics
(what the element is) and required capabilities (what crossing it takes).

## Policies (`Quake/nav_search.h`)

A `nav_policy_t` belongs to a kind of agent:

- **Capabilities.** An element is usable only if the agent has every
  capability it requires.
- **Predicates**, one per kind of element: semantic bits it must all have, of
  which it must have at least one, and of which it may have none.
- **Cost rules**, per semantic bit: a multiplier for distances inside elements
  with that bit, and a penalty for entering one. Multipliers multiply and
  penalties add.

An Area's multiplier applies to every distance inside it and its penalty is
paid once for each stretch of the path inside it. A Portal costs its base cost
times its multiplier, plus its penalty.

## Searches

`NavSearch_FindPath` runs two searches.

**Between Areas.** A node is "having come through this Portal in this
direction", plus one for the start. Nodes are settled cheapest first. The cost
from one to the next is a search inside the Area between the one's exit and
the other's entry.

**Inside an Area.** A node is a polygon and steps run from centroid to
centroid; the start and the goal add the legs to their own points. The search
is A* with an estimate that never overstates: the straight line at the
cheapest rate the policy gives any polygon of the Area. The goal therefore
comes off the queue with its final cost, and the search stops there. Equal
costs are settled by index, so equal routes always come out the same.
`NavSearch_Local` with `reference` runs the plain exhaustive search instead;
the test suite holds the two to the same cost and the same corridor on random
worlds.

**Steering.** For each stretch inside an Area the corridor's shared edges are
pulled taut: the targets are the corners the shortest line through them turns
on, then the stretch's end. A stretch that leaves by a Portal ends at the
middle of the Portal's span.

A `nav_search_t` and a `nav_path_t` own their memory and reuse it: after the
first few calls a search allocates nothing.

What is not ported from Areafinder: asynchronous requests and their scheduler,
copy-on-write snapshots, 128-bit stable identities, Area frames and Portal
transforms, and the alternative search strategies.

## The Portal-pair cache

Without it every node settled between Areas searches inside its Area again,
for every Portal it may leave by, on every request. Areafinder keeps those
searches, and so does `NavSearch_FindPathCached` given a `nav_cache_t`
(`NavSearch_FindPath` is the same with none):

- **What is kept.** Per Area, keyed by the Portal side come in by, the
  Portal side gone out by and the policy: the exact cost of the way across
  and its corridor, or that there is none. A way from a start or to a goal
  is not kept: those points are the request's own. Building the path at the
  end reads the same entries, so a kept corridor is steered along without
  being searched for again.
- **When it is forgotten.** An entry holds while its Area's revision does: a
  polygon or adjacency enabled or disabled, or `NavGraph_Changed`, forgets
  that Area's entries and no other's. A Portal costs nothing inside either
  Area it joins, so opening or shutting one forgets nothing; the search
  between Areas simply does or does not take it. A graph finished anew (a
  rebuild, even at the same address) forgets everything.
- **Policies** are told apart by what they hold, not where they are: the
  capabilities, predicates and rules the graph can see, compared whole (a
  hash finds the candidate, a byte comparison decides). A policy changed in
  place is a new one; changed back, it finds its old entries. The cache
  knows 16 policies at once, and the one used longest ago makes way.
- **Size.** Each Area keeps at most `capacity` entries
  (`NAV_CACHE_CAPACITY`, 256, is Areafinder's default) and when full forgets
  the one used longest ago. A capacity of 0 keeps nothing.

With a cache, a small one or none, a search returns the same path to the
bit: `tests/nav_cache_test.c` holds the three to that on random worlds of
Areas, Portals, teleporters and policies while doors and floors change
between requests, and holds their costs to a search between Areas built on
the plain exhaustive local search. A cache serves one graph at a time and
one thread, like a `nav_search_t`. `NavCache_Stats` counts hits, misses,
entries kept and evicted, and what was forgotten.

## Generated floors (`Quake/nav_tile.h`)

Hand-made polygons are not required. A tile is 32 by 32 columns; a build
rasterizes the triangles that reach into it and keeps, per column, the
surfaces an agent can stand on:

1. Triangles become solid spans per column. A triangle no steeper than
   `walkable_slope` gives its span a walkable top. Spans that touch merge,
   and surfaces within a step of each other count as one: a kerb or a
   stair's riser on a floor is part of it, a wall is not.
2. A top is a floor if there is `agent_height` of room above it.
3. Each floor links to the floor it can step onto in each of the four
   neighbouring columns: no more than `agent_step` apart, with room to pass.
4. Floors nearer than `agent_radius` to an edge are removed.

Heights are whole steps of `cell_height`, so a tile is small integers. A build
works on the tile and an apron of four columns, which is why the radius may
not exceed three columns and why neighbouring tiles agree on their shared
edge.

Geometry that moves but is not walked on needs no rebuild. `NavTile_Stamp`
marks the floors a box stands in as blocked: a handful of bit writes for a
crate or a door. Only geometry that agents walk on (a lift, a fallen floor)
needs its tiles built again.

A builder keeps its scratch memory between builds.

## From floors to polygons (`Quake/nav_build.h`)

`NavBuild_AddTile` merges a tile's floors into rectangles: floors of equal
height that link to each other, east as far as they go, then north while the
whole row follows. Each rectangle is a polygon of the graph, and rectangles
whose floors link are joined along the stretch of edge they share. Stairs
become one strip a step; a ramp becomes strips across its slope. Stamped
floors belong to no polygon, so a crate in a doorway closes it.
`NavBuild_JoinTiles` joins two neighbouring tiles the same way across their
shared edge.

A graph is not changed once finished: after a stamp or a rebuild it is built
again from the tiles.

## A navigable world (`Quake/nav_world.h`)

`NavWorld_Build` takes a flat list of triangles, builds every tile they reach,
and makes one graph of them. It answers the two questions an agent asks:

- **Where am I?** `NavWorld_Locate` goes from a point to its tile, its column
  and the floor nearest its height, and from there to the polygon: a few
  array lookups, whatever the size of the world.
- **Which way?** `NavWorld_Step` moves a point up to a distance along the
  floors toward a goal and stops within reach of it.

Agents that share a goal share its search. The way from every polygon to the
goal's polygon is found once (`NavSearch_Field`: the search run backwards from
the goal, each polygon remembering the edge that leads on) and kept while
agents ask for it, eight goals at a time. A step is then a lookup: leave the
polygon by its remembered edge, where the straight line to the goal crosses
that edge, so that agents coming from different places walk different lines.
Where the line misses the edge the agent rounds the nearer end of it, each
in a lane of its own (a number from 0 to 1 that the caller gives it), up to
half of that edge out from the corner.

`NavWorld_Stamp` and `NavWorld_Update` block floors under obstacles and remake
the graph.

## Rooms from the map editor (`Quake/nav_sectors.h`)

The editor's sector documents (`QSECTOR 1`, `Quake/editor_sector.h`) are
Areafinder's model already: rooms drawn by an author, and the openings
between them linked face to face. `NavSectors_Build` adds them to an
unfinished graph:

- **Rooms are Areas.** Each world sector with a floor is one Area, in sector
  order. A prop is no room.
- **Floors are polygons.** A face of a room whose outside faces down (the
  upward part of its unit normal, seen from inside, at least
  `walkable_slope`, 0.7) is a floor. A convex face of up to 16 corners is one
  polygon; any other is the editor's triangles of it. `NavGraph_Finish` then
  joins the floors of a room that share an edge, so a room merged from two
  keeps both floors, joined.
- **Openings are Portals.** The faces of two rooms linked to each other, in
  one plane and touching, are one opening, however many pieces cutting it
  made. An opening in a wall at least `agent_height` tall becomes a two-way
  Portal of no cost along each level edge at its foot, between the floor of
  each room that meets that edge, and is as wide as both floors there. A
  sill may stand up to `agent_step` above a floor, so a step up into a
  passage is a way; a window is not. An opening in a floor or a ceiling is a
  drop or a climb, not a walk, and gets no Portal; a room all opening
  underfoot has no floor and no Area.

The stats say how many rooms, Areas, floors, polygons, openings and Portals
there were, and how many openings stayed closed.

## Agents among each other

The steps above know nothing of other agents. `Quake/nav_crowd.c` takes the
steps of a tick and gives back the moves to make in their place, so that
agents with a radius keep out of each other. Like the rest it has no engine
dependencies.

Bodies are taken one at a time, each among the others as they are by then:

- A body that stands in another is moved out by half of the overlap. The
  other takes half of what is left when its turn comes.
- Its step is cut short where it would run into a body ahead. A step can
  therefore put no body into another, and of two that want the same gap the
  one listed first has it.
- Behind a body that is on the move it waits. Round a body that has settled
  (it arrived, or was held a tick ago) it goes, with what is left of its
  step turned along that body's side: the side the step leans to, or the
  right when it leans to neither.
- Left with less than a quarter of its step, it does not take it, and is
  held. A crowd that has closed up stands still instead of shuffling.

Nobody looks further ahead than one step. The result is a crowd that closes
up behind those who have stopped, with a body's width between centres, and
streams that keep in file through an opening. Two agents walking at each
other stop, and a tick later go round each other by the right.

`NavWorld_Nudge` then makes each changed move on the floors: all of it, or
what there is of it along a wall, or short of the wall, or along the cut
corner of a floor.

## In the game

Game code declares a component and gives it to the entities the engine
should move:

```c
component NavAgent { entity target; vector goal; float speed; float reach; float lift; float radius; float state; }
```

| Field | Meaning |
| --- | --- |
| `target` | An entity to go to, or `world` to go to `goal` |
| `goal` | A place on a floor; with a target, where it last was over a floor |
| `speed` | Units a second |
| `reach` | How near the goal is near enough |
| `lift` | How far the entity's origin is above the floor it stands on |
| `radius` | The room it takes among other agents; 0 for none, and then it passes through them and they through it |
| `state` | Written by the engine each tick: 0 moving, 1 arrived, 2 no route (the goal is on no floor, or no floor leads to it), 3 the entity stands on no floor, 4 waiting: on its way, and held up by agents ahead |

The name and the fields must be exactly these. Once a server tick, after the
game's own systems, the engine steps every such entity (`Quake/sv_nav.c`),
lets the crowd have its say about agents with a radius, turns each to face
the way it means to go, and writes its state. Game code decides everything
else: who chases what, how fast, and what to do about an agent that reports
it is lost.

A target need not stand on a floor. The engine goes by the floor under its
feet, up to 96 units above or below them, so that a target that jumps (45
up at most) or steps off a ledge is followed all the while. A target over
no floor at all, far up in the air or nearer a wall than an agent can stand,
is gone after to where it last was over one.

An agent that arrived, has no route or was waiting counts as settled, and
the others go round it. A waiting agent is asked where it would go on one
tick in four, and stands as an obstacle on the other three, so a crowd that
has come to a stand costs a quarter of one on the move, and an agent behind
a gap that opens takes up to three ticks to see it. Agents more than 24
units apart in height are on different floors and do not meet. The player
and other entities that are not agents are in no agent's way.

The floors are built the first time an agent needs them, from the world's
faces and the collision triangles of its static models; sky and liquid
surfaces are left out. A face of the world is walked on only from its
front, so the underside of a ceiling is no floor, though it still takes the
standing room from the floor beneath it; a static model's triangles are
walked on from either side, since a model's winding says nothing reliable.
A map without agents builds nothing. The agent's size
comes from `sv_nav_radius` (16), `sv_nav_height` (56) and `sv_nav_step` (18),
read when the floors are built. `nav_stats` prints what was built, how many
agents there are in each state, and what the last tick cost; `nav_build`
builds the floors again.

When the floors are built, the server also reads the map's source,
`maps/<name>.map`. When the editor made it, it is a sector document, and its
rooms and openings become a graph of their own beside the floors, with the
doorway height and step of `sv_nav_height` and `sv_nav_step`. A map made
otherwise has no rooms and loses nothing. `nav_route x y z [x y z]` finds the
way through the rooms from the player's feet, or from the first point, to the
last, through a Portal-pair cache kept for the map, and prints each room, the
Portal it leaves by and what the cache saved; `nav_stats` counts the rooms
too.

## The showcase level

`ecschase` is a hall with pillars, three long walls with gaps, and a deck
reached by stairs and a ramp. It asks the engine for 8,192 marker entities;
the game code in `Misc/scripts/ecs_chase.qs` makes each an agent that goes
after the player, each at its own speed and content to stop when it all but
touches. Few get that near: the rest close up behind them and wait. Markers
put down where there is no floor are put down again until they stand on
one. Until a player has joined they make for the far corner.

Each agent is a box of its own, 16 to 64 units wide and as tall as it is
wide to twice that, so from 16 by 16 by 16 to 64 by 64 by 128; its radius
among the others is half its width, and the wide ones are slower. Most are
small: 8,192 boxes of middling width would need more floor than the hall
has, so about one in twenty is over 40 wide and one in two hundred over 60.
The game code gives each entity its box with `setsize`, and the engine
[draws the marker as that box](ecs-stress.md).

The build makes the game package as `quiver_chase` in the build directory.
Put or link it beside `id1` and run:

```sh
vkquake -game quiver_chase +map ecschase
```

`tests/smoke_ecs_chase.py` runs the level on a dedicated server, with no
window, and checks the navigation system's own figures: every marker an
agent, none off the floors or without a route, some arrived and nine in ten
arrived or waiting behind them within a minute and a half, and none standing
a quarter of its width in another, though they are put down at random and
many start out that way.

## First timings

From `tests/nav_build_test.c` on a Ryzen 9 7900X, one thread, `-O2`. The scene
is synthetic: a hall of 1024 by 1024 units with 64 pillars and a floor cut
into 8-unit squares. Nothing has been timed on a real map yet.

| Step | Time |
| --- | --- |
| Build one tile from 3,568 triangles | 0.53 ms |
| Stamp a crate and clear it | 0.09 µs |
| Build the graph of 16 tiles (496 polygons) | 0.32 ms |
| A path corner to corner (15 polygons) | 20 µs |

On maps, from the server console (`nav_stats`) on the same machine:

| Map | Triangles | Tiles | Polygons | Floors and graph built in |
| --- | ---: | ---: | ---: | ---: |
| `ecschase` | 2,432 | 120 | 359 | 17 ms |
| the Sponza as a static model | 263,270 | 100 | 1,776 | 69 ms, of which the graph 2.2 ms |

Stepping 8,192 agents toward one moving goal takes 0.44 ms a tick in
`tests/nav_world_test.c` (54 ns an agent). Keeping 8,192 bodies out of each
other takes 1.4 ms a tick in `tests/nav_crowd_test.c` while they walk and
2.5 ms once they stand packed, when every one of them has neighbours on all
sides; most of that is looking up the nine or more cells round each body.

With sizes as mixed as the showcase's, most of radius 8 and a few up to 32,
the same test takes 3.4 ms and 4.4 ms: bodies are kept in grids by size, so
a small one is looked for in small cells, but each body then looks through
the cells of every size.

On `ecschase` with 8,192 agents all of radius 7, steps, crowd, component
access and relinking of each entity that moved together took 3.1 ms a tick
over the first five seconds on a dedicated server, when the agents are put
down in each other and set off, and 1.5 to 1.9 ms once most were waiting,
of which the crowd was about 0.9 ms. With the showcase's boxes of 16 to 64
it is 3.0 to 3.6 ms at first and 2.4 to 2.9 ms once most are waiting, of
which the crowd is 1.5 to 2.1 ms. Without the crowd the level took about
1.2 ms.

## Known limits

- **Routes follow polygon centres.** Where polygons are large the chosen route
  can be noticeably longer than the shortest one: 19% in an open aisle of the
  test hall. Searching over shared edges instead of centres, or limiting how
  large merged polygons get, would mend it.
- **A wall exactly on a line between columns takes the column on both sides**,
  so floors start 24 units from it for a radius of 16, where 16 would do.
  Quake maps put most walls on such lines. Knowing each triangle's front
  would let it take only the column behind it.
- **A crowd piles up; it does not flow round.** Agents go round the body in
  front of them, not round the crowd: the first to stop make a wall, the
  rest queue behind it the way they came, and floor beside the queue stays
  empty. A mob that all comes through one door meets its quarry from one
  side. Giving each agent its own place round the target, or routes that
  count how crowded a way is, would mend it.
- **Nobody looks ahead.** Two agents meeting head on stop before they pass,
  and an agent held back sees a gap up to three ticks late.
- **Floors are made for one size of agent** (`sv_nav_radius`, 16), whatever
  radius an agent has among the others. The showcase's widest boxes are 32
  from middle to side and so stand up to 16 into walls and pillars, and a
  tall one walks under anything `sv_nav_height` clears. Floors made for
  each size of agent would mend it.
- **Among the others an agent is round.** Boxes that touch corner to corner
  overlap a little at the corners.
- **Only agents are in an agent's way.** The player, monsters and other
  entities are walked through unless game code stops short of them by
  `reach`.
- **A move the crowd changed is checked against the floors, not the walls
  between them**: it is no longer than the step it replaces, or the agent's
  radius, which no wall of the maps tried is thin enough to let through.
- **Agents in each other at a floor's edge can stay so** when the way out of
  each other leads off the floor for both.
- **The order agents are listed in decides who has a gap**, and so the
  lowest-numbered entities get through first.
- **Only the world and its static models make floors.** Doors, lifts and
  other brush entities neither carry agents nor stop them, and nothing stamps
  moving things yet.
- **One policy.** Agents all use the neutral policy; semantics and costs are
  in the library but not reachable from game code.
- **The whole graph is remade** after a stamp. Tiles as Areas with Portals
  between them would remake one tile's polygons, and let long paths be found
  between tiles first.
- **The underside of a static model's ceiling is a floor**, an island
  inside the model that no route leads to; only the world's own faces are
  known by their fronts. A target nearer such an island than its own floor
  would be gone after there, and never reached.
- **The hall floor under a hollow shape is floor too**: an island no route
  leads to. An agent put there reports no route.
- **Agents walk the floors, not the rooms.** The rooms made of the editor's
  sectors are found through by `nav_route` and by code that calls
  `NavSearch_FindPathCached` on them; `NavWorld_Step` does not yet take an
  agent through the rooms first and its floors after.
- **A room's floor is its sector's floor faces as drawn.** Props are not cut
  out of it, and stairs drawn inside one sector are risers between floors
  that are not joined. The generated floors know both.
- **No way up or down between rooms.** An opening in a floor or ceiling has
  no Portal, so stacked rooms are joined only by a doorway in a wall.
- **An opening's height is that of all its pieces together**: a window and a
  doorway cut side by side in one wall, touching, count as one opening as tall
  as the taller. The window's sill still stands above the floor and makes no
  Portal.
