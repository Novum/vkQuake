# Physics: bodies, ragdolls and props

The engine has a small solver of its own, and one thing built on it so far:
a monster that dies falls down as a ragdoll. A map's movable props are moved
by another, Box3D ([Props moved by Box3D](#props-moved-by-box3d)). Both are
simulated on the server.

| File | What it is |
| --- | --- |
| `Quake/phys_body.c` | The solver: particles, links, hinges and bones. No engine dependencies. |
| `Quake/phys_ragdoll.c` | A ragdoll from a model's skeleton, and its pose back. No engine dependencies. |
| `Quake/sv_ragdoll.c` | The server's bodies: which entities have one, what stops them, what carries them. |
| `Quake/phys_box3d.c` | Rigid bodies by Box3D (`ThirdParty/box3d`), in Quake's units and angles. No engine dependencies. |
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
- Particles are stopped by whatever stops a thing that passes monsters by:
  the world, static models and brush entities.

### Lifts, doors and trains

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

`ragdoll_stats` prints how many bodies there are, how many moved last tick
and what the tick cost. `ragdoll_stats <entity>` prints one body. Among the
rest it says how fast the fastest part of the body has gone since it was
last asked: a body riding a lift has no part going at any speed to speak of.
It also says how far the body went in the last tick and how far what it lies
on went: riding a lift, the two are the same. And it says whether the body's
chest is kept from turning on its hips, and how far it lies turned.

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
  each tick. A crate lands on one and rests on its head. A box pushes props
  only up and down: one walked into is pushed by the rule below, not shoved
  aside at full speed. A player in noclip is not in it.

### What a prop stops

A trace against a prop is a sweep against its Box3D shapes, so a turned
prop stops a player, a monster, a shot or a thrown thing where it is drawn.
A box that stops against one is kept about a sixth of a unit off it. A box
that begins inside a prop is not stopped by it: it is on its way out.

### Pushing

A player who walks into a prop pushes it, as fast as half their pace. One
heavier than `sv_box3d_push` goes slower, in proportion: at the default
density, a prop of 1800 kg goes at about 13 units a second. The push is at
the player's middle height or the prop's, whichever is lower, so a crate
slides rather than tips. A player standing on a prop does not push it, and
neither does one walking away from it. Box3D is told how fast the player
means to go, from their movement keys, because a player walked up against a
crate is stopped each tick and is going at hardly any speed.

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
- Static models, which stop ragdolls, do not stop props.
- A door does not stop for a prop. A prop caught between a mover and a wall
  can be thrown out hard.
- A prop always starts upright: the editor's prop spawn clears its angles.
- Ragdolls are still the engine's own solver, and do not meet props.
- Box3D's tick on a large map, and the time it takes to make a large map's
  shapes, have not been measured.

## What is not there yet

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
- Clients of a network game do not get the poses: they see the animation.
- A mover that turns does not carry what lies on it.

## Tests

`tests/phys_body_test.c` and `tests/phys_ragdoll_test.c` cover the solver
and the rig, and run with the unit tests.

`tests/ragdoll_probe.c` is not run with them. It throws a model's own
skeleton a few hundred ways and says how every joint is drawn at rest: how
far it is wrung about the bone from the joint above, how far turned in all,
how many bodies never came to rest and how high the highest joint lies.
The unit tests have a man made for them, and passed while the game's own
soldier had no limit on its chest. The file says how to build and run it;
`tests/ragdoll_probe_skeletons.py` takes the skeletons out of a pak.

`tests/smoke_ragdoll.py` runs three soldiers on a dedicated server, with no
window. One is killed and must lie on the floor with four hinges in it, none
past its limit, and with its chest kept from turning on its hips. One is made a ragdoll alive and must stand again when its
component is taken away. One dies where a floor of crates then rises: the
body must go up on it, rest on it, go down with it without being thrown
about, a tick behind itself by as much as the crates went in that tick, and
fall when the crates are removed.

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

`tests/smoke_box3d.py` runs a small map on a dedicated server, with no
window: a crate falls to the floor, another lands on it and rests there, a
flown box is stopped at the first one's side and a shot meets it, and a
third crate rides a train up and down.

```sh
python3 tests/smoke_box3d.py --binary build/vkquake --basedir /path/to/quake \
    --quiverscript build/quiverscript --qcc build/fteqcc --qc-source build/id1-quakec \
    --qbsp build/quiver-qbsp
```
