# Physics: bodies, ragdolls and props

A monster that dies falls down as a ragdoll, and a map's movable props
fall, tumble and stack. Both are rigid bodies of Box3D by default
([Props moved by Box3D](#props-moved-by-box3d),
[Ragdolls on Box3D](#ragdolls-on-box3d)), in one world, so that a body lands
on a crate and a crate on a body. The engine also has a small solver of its
own, of particles, which made the ragdolls before Box3D did and still makes
them with `sv_ragdoll_box3d 0` or `sv_box3d 0`. All of it is simulated on the
server.

| File | What it is |
| --- | --- |
| `Quake/phys_body.c` | The solver: particles, links, hinges and bones. No engine dependencies. |
| `Quake/phys_ragdoll.c` | A ragdoll from a model's skeleton, and its pose back. No engine dependencies. |
| `Quake/sv_ragdoll.c` | The server's bodies: which entities have one, what stops them, what carries them. |
| `Quake/phys_box3d.c` | Rigid bodies by Box3D (`ThirdParty/box3d`), in Quake's units and angles. No engine dependencies. |
| `Quake/phys_box3d_ragdoll.c` | A ragdoll of Box3D's rigid bodies from the same rig, and its pose back. No engine dependencies. |
| `Quake/sv_box3d.c` | The server's props: which entities Box3D moves, what pushes them, what they stop. |

## The solver

It is position based. Each step, of 1/120 of a second, a particle is carried
on by its speed and by gravity. Then, over six rounds, what holds the body
together puts each particle where it may be. Then each particle is kept out
of the world by a trace the caller supplies. A particle's speed is whatever
distance it ended up covering. There are no forces to grow without bound, so
it does not blow up, and a body of twenty particles costs about 0.05 ms a
tick while it moves and nothing once it is at rest.

The model of particles and links, and of a bounded number of whole steps a
frame, follows the cloth solver in OpenF4. Its barrier and Newton solve are
not here.

What holds a body together:

- **Links** keep two particles between a shortest and a longest distance.
  The same for both is a rod, which is a bone and a ball joint at each end.
- **Hinges** make a knee of three particles in a row. The lower one is kept
  to the side the joint bends to, no further back than straight, and within
  a wedge about the plane it bends in. The wedge is as wide as the bone
  above may turn about itself: a thigh turns at the hip. The hinge's axis is
  remembered against three particles that keep their shape, a pelvis or a
  chest, and is carried from there by the least turn that takes the bone
  from where it lay to where it lies. A hinge below another, an ankle under
  a knee, takes its axis from that one.
- **Twist limits** keep one pair of particles from turning about an axis
  against another pair by more than so much: a pair of shoulders against a
  pair of hips, about the spine. A pair that has turned too far is turned
  back and the other pair the other way, so nothing is set spinning.
- **Bones** are the stretches between particles, with thickness. Two bones
  of one body are kept from passing through each other, unless they share a
  joint or lay nearer than their thickness when the body was made.

Three things keep it calm:

- A particle that ended a step against a surface is held to its side of
  that surface through the rounds of the next step. Without this a hinge
  pushes a foot through the floor, the floor puts the foot back afterwards,
  and the knee keeps the push: it bounces for ever.
- A hinge moves the joint above, the joint and the joint below together, by
  amounts that leave the three with no push or turn they did not have. A
  hinge that pushed only two of them made bodies crawl.
- A hinge puts a joint back by no more than 0.3 units a round, and bones are
  parted by no more than 1 unit a step. A joint that is a long way out comes
  back over a few steps and is not thrown.

A body is at rest, and costs nothing, when for 0.6 seconds all of it has
been slower than 6 units a second or none of it has gone further than 1.5
units from where it was. A body whose middle has gone nowhere for 3 seconds
is at rest too, whatever one part of it is doing between two joints that
cannot both have their way.

## A ragdoll from a skeleton

A rig is made once for a skeleton. Joints that carry some of the mesh, and
those between them, are particles. Joints that carry none, a model's `root`,
are carried by the nearest particle above them.

- Every bone is a rod.
- A joint and the joint two above it are kept between folded and straight: a
  limb folds to 0.45 of its length laid straight, the trunk hardly at all.
- Joints that hang from the same joint are rodded to each other, which makes
  a pelvis and a chest that keep their shape.
- The trunk is the joints with a quarter of the body's bones hanging from
  more than one place below them, and those between them. A hand with
  fingers branches too, but little hangs from it, and its arm is a limb.
- Each part of the trunk that branches may turn 35 degrees either way about
  the spine against the part below it. Without that a body lying down was,
  four times in ten, wrung more than a third of a turn round: flat on the
  floor, a chest lies as easily face down as face up.
- A joint whose bone is under three tenths as long as the longest bone that
  hangs from the same joint is no branch of it, and says nothing of how it
  is turned. The soldier and the player have the place a muzzle's flame is
  drawn at hung on the lower spine, a unit away, and it carries some of the
  mesh. Counted as a branch it made the spine a part of the trunk with
  nothing across it to measure a turn by, so there was no limit at all, and
  the spine was drawn turned as that one unit of bone lay: any way.
- A joint said to be stiff, a neck or a collarbone, bends only a little. The
  joint below it is held within an eighth of where it was against the joint
  above the stiff one and against those beside it: a head between its
  shoulders, a shoulder by its chest. Left as joints that turn any way, a
  head lay folded more than 60 degrees over in three bodies of four, and a
  shoulder that far out of place in half of them.
- Where both collarbones and the head begin at one point, as on the fiend
  and the shambler, the two shoulders are held against each other as well,
  and the chest's turn against the hips is measured across them.
- A part that hangs from nothing simulated, a soldier's gun, is rodded to
  the three particles nearest it in the pose the ragdoll began from.

### Which joints are hinges

A joint of a limb with one bone above it and one below, that is not the
limb's first, may be a hinge. Shape alone cannot tell a knee from a shoulder
that sits behind a collarbone, so the server says what it knows from what
the joints are called:

| Called something with | Is |
| --- | --- |
| `lower`, `calf`, `shin`, `forearm`, `knee`, `elbow` | a hinge |
| `neck`, `clav`, `collar` | stiff |
| `shoulder`, with an arm of two bones or more below it | stiff: it is a collarbone |
| `upper`, `thigh`, `shoulder`, `tail`, `tentacle`, `spine`, `head`, `jaw`, `hand`, `wrist` | a ball joint |
| anything else | a hinge if it is drawn bent by between 2 and 100 degrees in the bind pose |

The way a hinge bends is read from the bind pose, so a knee must be drawn at
least a little bent. Every knee and elbow in the game's models is.

How far the bone above a hinge may turn about itself, either way:

| Bone | Turns |
| --- | --- |
| A thigh, at the hip: the first bone of a limb on the lowest part of the trunk | 15 degrees |
| An upper arm, at the shoulder: the first bone of a limb higher up | 60 degrees |
| A bone with a hinge above it too: a shin over an ankle | 25 degrees |

A neck, a forearm and a hand have no turn of their own: they are drawn as
the chest or the arm above them lies.

### The pose

`Ragdoll_Pose` gives a transform for every joint, to skin the model with. A
pelvis or a chest is turned as two of the bones below it lie. A bone with a
hinge at its end is turned so that the joint is drawn bending about the axis
it does bend about. Any other joint is turned as the joint above it, and
then by the least more that lays its bone where it lies.

## On the server

`SV_Ragdoll_Tick` runs after the game's systems and after navigation.

- A monster (`FL_MONSTER`) whose health is gone becomes a body on that tick,
  in the pose of the frame it was in. It is thrown away from its `enemy`,
  the harder the more the last blow did beyond killing, and its top hardest.
  If it has no enemy it is thrown away from the first player.
- Game code can make a body of any entity with a skeletal model by giving it
  the component `Ragdoll { vector push; float state; }`. `push` is added to
  the body's speed and cleared. `state` is 0 moving, 1 at rest, 2 for an
  entity no body can be made of. Taking the component away gives the entity
  back to its animation, standing where the body lay in the box it had.
- The entity goes with its body: its origin is the body's root, its box is
  the body's, and its `movetype` is `MOVETYPE_NONE`.
- A body of the engine's own particles is stopped by whatever stops a thing
  that passes monsters by: the world, static models and brush entities. A
  body of Box3D's is stopped by what is in Box3D's world
  ([What is in Box3D's world](#what-is-in-box3ds-world)).

### Lifts, doors and trains

This is how a body of the engine's own particles rides. One of Box3D's rides
as a prop does, and goes down with a lift all of it
([Ragdolls on Box3D](#ragdolls-on-box3d)).

Each tick the server notes which brush entities have moved and how far.

- A particle lying on one is carried as far as it went, and the surface it
  is held to goes with it. A lift going down would otherwise leave the
  particle held up where the lift had been, and throw it there each tick.
- A particle that lies on nothing but the rest of the body, an arm across
  a chest, is carried too, by as much of the way as the mover has of what
  holds the body up: all of it for a body wholly on a lift, none for one
  with only a hand on it. Left behind, such a particle pulls those on the
  lift up off it, and in a few ticks nothing is on the lift at all.
- A particle the mover has come upon, from below or from the side, is put
  back on the mover's face.
- A body anywhere by a mover that moved is woken, and so is one at rest
  whose support has been freed or is no longer solid.

Only a mover's change of place is followed. One that turns is not.

### Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `sv_ragdolls` | `1` | A monster that dies becomes a ragdoll. `0` leaves the dead to their animations. |
| `sv_ragdoll_max` | `256` | The most bodies at once. Past that the dead keep their animations. |
| `sv_ragdoll_push` | `180` | How hard a kill throws the body, in units a second. `0` for not at all. |
| `sv_ragdoll_box3d` | `1` | A body is made of Box3D's rigid bodies, when Box3D is on (`sv_box3d 1`). `0` makes it of the engine's own particles. A body keeps what it was made of, but that turning Box3D off makes its bodies again of particles, where they lay, without throwing them. |

`ragdoll_stats` prints how many bodies there are, how many moved last tick
and what the tick cost. `ragdoll_stats <entity>` prints one body. Among the
rest it says how fast the fastest part of the body has gone since it was
last asked: a body of particles riding a lift has no part going at any
speed to speak of, and one of Box3D's goes at the lift's speed. It also says
how far the body went in the last tick and how far what it lies on went:
riding a lift, the two are the same. For a body of particles it says whether
the chest is kept from turning on its hips, and how far it lies turned; for
one of Box3D's, how many parts and joints it is, how heavy, and which joint
is furthest out of place and past its limit. `ragdoll_stats <entity> joints`
lists where each joint is as well.

## Drawing

On a listen server the client takes each visible body's pose straight from
the server each frame and skins the model with it, in the place of the
animation's joints. The shadow and reflection geometry is skinned from the
same pose.

The server keeps each body's pose of the tick before as well as its last.
When the server ticks less often than frames are drawn (`host_maxfps` of 0
or above 72, where the server keeps to 72 ticks a second, or a
`host_phys_max_ticrate`), the client draws a body
between the two, as far along as it draws every other entity between its two
places. A body on a lift is then drawn still against the lift. Drawn at its
last pose it was a part of a tick ahead of the lift, by a different amount
each frame, and shook on it. A body at rest has the same pose twice.

## Props moved by Box3D

A map's `prop_movable`, made in the map editor, is a rigid body of
[Box3D](https://github.com/erincatto/box3d), Erin Catto's 3D successor to
Box2D. It falls, slides, tumbles, stacks, rides lifts and is pushed. Players
and monsters are still moved by Quake's own collision: Box3D moves only the
props, and everything else is told to it as something that pushes them or
stops them.

Box3D works in metres. `phys_box3d.c` gives it Quake's units, 32 to a metre,
and Quake's angles: a prop's `angles` are what the renderer turns a brush
model by, so a tilted prop is drawn where it lies.

### What is in Box3D's world

Nothing is made until a map has a prop in it.

- **The map.** The world model's convex pieces (`box_world.h`), each cut to
  the map's bounds and into parts no larger than 1024 units, as one body
  that never moves. A small map is a few shapes, made in well under a
  millisecond.
- **Props.** A `prop_movable` whose game code has no `prop_movable` of its
  own. Its pieces are one body, of `sv_box3d_density` kilograms a cubic metre:
  a crate 32 units on a side is a cubic metre, 150 kg by default. Its
  `movetype` becomes `MOVETYPE_NONE`, so Quake's toss and pushers leave it
  alone. Each tick its `origin`, `angles`, `velocity` and box are set from
  the body.
- **Movers.** Every `SOLID_BSP` brush entity: doors, lifts, trains,
  `prop_static`. Each tick Box3D is told where it is, and moves it there at
  the speed that takes it there, pushing the props in its way. A crate on a
  train rides it. One that goes more than 128 units in a tick is put there
  instead.
- **Players and monsters.** Each `SOLID_SLIDEBOX`, and each `SOLID_BBOX`
  thing that does not move, as a box that is not turned, put where it is
  each tick. A crate lands on one and rests on its head. While the box is
  moving it pushes props only up and down: one walked into is pushed by the
  rule below, not shoved aside at full speed. Standing still, it is a wall
  beside it too, so a door with no damping does not swing through a player
  who is not walking. A player in noclip is not in it.
- **The step.** Box3D's step is a fixed length of time, and a long one breaks
  it: a ragdoll's joints go past their limits and a crate is left behind a
  lift. A tick about as long as those before it is one step, however slowly
  the server runs; one much longer is a hitch, and is stepped in a few slices
  no shorter than 30 ms. A mover is told to be where it is by the end of the
  same time.

### What a prop stops

A trace against a prop is a sweep against its Box3D shapes, so a turned
prop stops a monster, a shot or a thrown thing where it is drawn. A walking
player is the exception, below: unless the prop's Stop Player option is on,
walking into it pushes it and does not stop them. Standing on it still does.
A box that stops against one is kept about a sixth of a unit off it. A box
that begins inside a prop is not stopped by it: it is on its way out.

### Fences with holes

A fence or a grate whose texture has holes in it ([Cutouts](stance.md#cutouts)) has holes to
Box3D too. This holds in the map and in a prop made of one. When a shape touches a piece of the
fence, the piece asks whether a kept texel is in the outline of the
shape's box, seen square on to the fence's faces. This is the same rule a player's box
meets. Where there is none, the two go through each other for that step.

- A crate dropped on a grate rests on a strand, and falls through a hole it
  fits.
- The fence does the asking, so this holds for anything Box3D moves: props, and the parts of a ragdoll.
- Box3D's contacts begin a little before two shapes touch. Because of that, a face of
  the piece that is not a cutout's holds what is within a unit of it.
- Box3D asks about a shape's box, not the shape. A long part lying slantwise
  over a hole can be held by a strand that only its box reaches.

A shot at a prop made of a fence goes through its holes: it is traced
through the prop's model, placed and turned as the prop is drawn. A box that Quake moves,
a player or a monster, still meets such a prop as its whole body.

### Pushing

A player who walks into a prop or a door pushes it, as fast as half their
pace, and is not stopped by it. One heavier than `sv_box3d_push` goes slower,
in proportion: at the default density, a prop of 1800 kg goes at about 13
units a second. The push is at the player's middle height or the prop's,
whichever is lower, so a crate slides rather than tips. Standing on one
still holds the player, and walking away from it does not push it. A door is
a node with a joint, or the brush that node drives: the push is on the
node's body, so a hinge swings. **Stop Player**, off by default, is the
node's `stopPlayer` and a movable prop's own checkbox (the map key
`stop_player`). **Always** makes the object a wall again. **When At Limits**
stops the player only when the walk would drive a hinge or a slider past a
stop: a closed door still opens the way it can swing, and does not let you
through the frame. Between the stops, and with it **Off** (the default), the
walk pushes the body. A fixed joint cannot be pushed, so it always stops the
player: a locked door is a wall, and Stop Player is not offered for one.
Limits have to be on for When At Limits to be different from Off. Box3D is told
how fast the player means to go, from their movement keys.

### Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `sv_box3d` | `1` | Props are moved by Box3D. `0` gives them back to Quake's toss, upright where they lie: boxes that slide when walked into and never turn. |
| `sv_box3d_density` | `150` | Kilograms a cubic metre, for a prop made from then on. |
| `sv_box3d_push` | `150` | The heaviest prop, in kilograms, pushed at half a player's pace. |

`box3d_stats` prints how many bodies there are and how many are awake, how
many shapes the map is and what the tick cost. `box3d_stats <entity>` prints
one: what it is to Box3D, where it is, how it is turned, how fast it goes,
its mass and whether it is asleep.

### What is not there yet

- A player standing on a prop is not carried by it.
- Shots and explosions do not push props. Monsters do not push them either.
- Static models do not stop props, nor Box3D's ragdolls. They stop bodies of
  particles.
- A door does not stop for a prop. A prop caught between a mover and a wall
  can be thrown out hard.
- A prop always starts upright: the editor's prop spawn clears its angles.
- Box3D's tick on a large map, and the time it takes to make a large map's
  shapes, have not been measured.

## Ragdolls on Box3D

With `sv_box3d 1` and `sv_ragdoll_box3d 1`, the defaults, a body is made of
Box3D's rigid bodies, in the world the props are in. It is made from the same
rig as a body of particles ([A ragdoll from a skeleton](#a-ragdoll-from-a-skeleton)),
in the pose the monster was in, going as fast as it went, and thrown the same
way. It meets the map, movers, props and other bodies, and goes through a
fence's holes as a prop does ([Fences with holes](#fences-with-holes)). It does not meet the
boxes of players and monsters: a living thing walks through a body as it
always has, and the body of one that has just died is not caught in its own
box.

- **Parts.** Each joint whose bone is long enough to be a part of its own,
  three quarters of a limb's thickness, is a rigid body turned as the joint
  is turned, so the pose is read straight from the bodies. A part is the
  capsules of the bones that hang from its joint, as thick as a body of
  particles is (0.09 of the skeleton's reach, from 2 to 6 units) and a
  quarter thicker along the trunk. A hand or a foot is a ball. A joint too
  near the one above it, such as the place a muzzle's flame is drawn, and a
  joint nothing of the mesh is on, are carried by a part. A loose part of
  the skeleton, the soldier's gun, which hangs from nothing simulated, is a
  ball on the part nearest it as it dies, its right hand, and stays in it.
- **Weight.** 70 kg for a skeleton that reaches 27 units from its root, a
  man, and as the cube of its reach for others: a shambler is several
  hundred.
- **Joints.** A knee or an elbow, as the rig has the hinges, is a hinge that
  bends from 3 degrees past straight to 145 folded. Every other joint turns
  any way within a cone about how its bone lay in the bind pose, and about
  that bone only so far:

  | Joint | Cone | Twist | Friction |
  | --- | --- | --- | --- |
  | A joint of the spine, on another | 25° | 18° | all of it |
  | A stiff joint with a head on it, a neck | 30° | 30° | 0.4 |
  | A stiff joint with an arm on it, a collarbone | 12° | 10° | 0.5 |
  | A limb on the lowest part of the trunk that branches, a hip | 70° | 15° | 0.5 |
  | A limb higher up, or on a collarbone, a shoulder | 90° | 60° | 0.4 |
  | A head on a stiff joint | 20° | 20° | 0.2 |
  | A hand or a foot: nothing below it | 40° | 25° | 0.1 |
  | Anything else: a tail, a tentacle, a finger, a jaw | 35° | 20° | 0.3 |

- **Friction.** Each joint has some, so that a body comes to rest and does
  not flop for ever: 6 newton metres for a man under Quake's gravity, more
  for one heavier or taller, times the share in the table, and 0.3 at a
  hinge. A joint further than a degree past its limit has none until it is
  back: Box3D brings a joint back to its limit softly, and friction would
  hold it where it is, past it, for good.
- **Parts that lie against each other**, in the bind pose, and are not
  joined, do not collide: a thigh and the other thigh, a neck and a
  shoulder. Nor does the gun with what it lay in as the body began.
- **Lifts.** What lies on a mover going down goes down at its speed, and
  what lies on one that slows, stops or sets off upwards goes as it now
  goes, as a prop does. A body goes so all of it, the parts that lie on
  other parts as well, an arm across a chest, a knee left up, unless
  something else holds some of it up: a body with a hand on a lift and the
  rest of it on the floor is not pulled down by the lift.

The entity goes with its body as with a body of particles: its origin is
the root part's, its box the box the parts' shapes are in.

Against bodies of particles, measured:

- `tests/ragdoll_probe.c`, sixty throws of each of the game's fourteen
  skeletons each of its three ways, 2520 bodies: every body of Box3D's came
  to rest, in 70 to 190 steps on the whole and 443 at most (an ogre's). Of
  particles, an enforcer, an ogre and a shalrath did not in 2500 steps. A
  soldier's joints are wrung far less: its hips 60 degrees at worst against
  159, its upper arms 99 against 178. At rest a joint was at most 0.28
  units apart and 9 degrees past its limit (a hell knight's).
- Big monsters lie high: on the whole, in the way of throwing that left
  them highest, a shambler's highest joint at rest was 43 units up, a
  demon's 37 and an ogre's 36. Whether that is a limb left up or a body on
  its side has not been looked at in the game.
- A body slides further. The soldier killed in `tests/smoke_ragdoll.py`
  comes to rest about 540 units from where it stood, against 335 for a body
  of particles. A body may come to rest on its side, as tall as it is
  across its shoulders.
- Reading the poses costs about 0.01 ms a tick in `ragdoll_stats`. Box3D's
  own step for them is in `box3d_stats`.

## What is not there yet

These are of bodies of the engine's own particles, but the last two.

- Two bodies pass through each other, and so do a body and a living monster.
- Bones are kept apart by their middles. A limb thrown hard enough, at more
  than about 120 units a second against another, can still get through.
- A hinge can end up resting a few units past its limit where a bone lies in
  its way.
- A body whose chest is turned as far as it may be against a floor that
  holds it there can creep, a few units a second, and not come to rest: one
  ogre in a hundred thrown does, and one player in four hundred.
- A neck still bends about 30 degrees as a body lies, and more against a
  step.
- Only the game's own joint names are known. A model with other names gets
  hinges by shape, which makes a shoulder behind a collarbone a hinge.
- A mover that turns does not carry what lies on it.
- Clients of a network game do not get the poses: they see the animation.
- Box3D's bodies, with their limits and friction, have been measured and
  tested without a window, but not yet looked at in the game.

## Tests

`tests/phys_body_test.c` and `tests/phys_ragdoll_test.c` cover the solver
and the rig, and run with the unit tests. So does
`tests/phys_box3d_ragdoll_test.c`, for Box3D's bodies: the man of the
other test made of parts and joints as heavy as he should be, his pose read
back as it was begun, fallen where he stood and thrown, each time lying on
the floor with his joints together and within their limits and his gun in
his hand; fallen in his own box; and lying on a lift that goes down at 150
units a second and stops at once, which he goes down with, all of him, and
stops with.

`tests/ragdoll_probe.c` is not run with them. It throws a model's own
skeleton a few hundred ways and says how every joint is drawn at rest: how
far it is wrung about the bone from the joint above, how far turned in all,
how many bodies never came to rest and how high the highest joint lies.
The unit tests have a man made for them, and passed while the game's own
soldier had no limit on its chest. The file says how to build and run it,
of particles or, built with `PROBE_BOX3D`, of Box3D's bodies;
`tests/ragdoll_probe_skeletons.py` takes the skeletons out of a pak.

`tests/smoke_ragdoll.py` runs three soldiers on a dedicated server, with no
window, once with bodies of Box3D's and once with bodies of particles
(`--solver` picks one). One is killed and must lie on the floor with four
hinges in it, none past its limit, and, of particles, with its chest kept
from turning on its hips. One is made a ragdoll alive and must stand again
when its component is taken away. One dies where a floor of crates then
rises: the body must go up on it, rest on it, go down with it without being
thrown about, a tick behind itself by as much as the crates went in that
tick, and fall when the crates are removed. With Box3D, Box3D is then turned
off, and the dead soldier must be a body of particles, at rest where it lay.

`tests/ecs_client_relink_test.c` checks that the client draws a body half
way between its two poses half way between two ticks.

```sh
python3 tests/smoke_ragdoll.py --binary build/vkquake --basedir /path/to/quake \
    --quiverscript build/quiverscript --qcc build/fteqcc --qc-source build/id1-quakec
```

`tests/phys_box3d_test.c` runs with the unit tests. It checks the angles
against the renderer's turn, the corners of pieces, a crate dropped on a
floor, a box swept along, onto and away from it, a point shot at it, a mover
pushing it, and a player's box that holds a crate up but does not shove it.

`tests/phys_box3d_holes_test.c` runs with the unit tests. It uses a slab that holds
only what is over a strand along it, placed off the origin, unturned and turned. A cube and a
capsule (a ragdoll's parts are capsules) dropped over the strand rest on it.
Dropped over a hole, they fall through to the floor below. `tests/smoke_cutout.py`
([Cutouts](stance.md#cutouts)) drops two of a map's crates on a grate shelf,
one over a strand and one over a hole, and shoots at a grate made a prop.

`tests/smoke_box3d.py` runs a small map on a dedicated server, with no
window: a crate falls to the floor, another lands on it and rests there, a
flown box is stopped at the first one's side and a shot meets it, and a
third crate rides a train up and down.

```sh
python3 tests/smoke_box3d.py --binary build/vkquake --basedir /path/to/quake \
    --quiverscript build/quiverscript --qcc build/fteqcc --qc-source build/id1-quakec \
    --qbsp build/quiver-qbsp
```
