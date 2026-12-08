# Stance: walking, running, crouching and leaning

A player walks slowly, runs on a wind that runs down, crouches under things
and leans round them. All of it is the server's: `Quake/sv_stance.c`, on the
plain maths in `Quake/stance.c`. It needs nothing of the game's own code, so
it works with the original `progs.dat`.

The client says what it wants in the button byte of each move, beside
attack and jump: bit 8 for crouch, bit 16 for run. How far it leans it says
with a `lean` command. Nothing new is sent the other way.

## Walking and running

| Cvar | Default | Meaning |
| --- | --- | --- |
| `sv_walkspeed` | `170` | The fastest a player walks, in units a second. `0` puts the old rule back: `sv_maxspeed` and nothing else. |
| `sv_runspeed` | `300` | The fastest it runs, fresh. The old game's pace was 320. |
| `sv_runspeed_tired` | `215` | The fastest it runs with no wind left. |
| `sv_stamina` | `12` | Seconds of running a full wind is good for. `0` for a wind that is never spent. |
| `sv_stamina_recover` | `16` | Seconds of walking that get it all back. Standing still gets it back half as fast again. |

Running spends wind only while the player is going somewhere. A runner
keeps its full pace until two fifths of its wind is gone, then slows to the
tired pace as the rest goes. It is never out of wind altogether: the tired
pace is still faster than a walk.

`Shift` runs (`+speed`). `cl_alwaysrun` now defaults to `0`: with it on, a
player is running, and so spending wind, whenever it moves, and `Shift`
walks.

## Crouching

`Ctrl` crouches (`+crouch`), for as long as it is held.

| Cvar | Default | Meaning |
| --- | --- | --- |
| `sv_crouch` | `1` | Whether there is crouching. |
| `sv_crouch_height` | `30` | How tall a crouched player is. Standing it is 56. |
| `sv_crouch_speed` | `0.45` | The share of walking speed a crouched player has. It does not run. |
| `v_crouch_speed` | `110` | How fast the eye goes down and up on the screen, in units a second. `0` for at once. |

- On the ground the feet stay where they are and the head comes down. The
  eye is 5 units under the top of the box, and never level with the
  player's origin: the original game's code takes an eye there to mean the
  level is over, and runs no weapons.
- In the air the feet come up as the head comes down, 13 units each, as in
  Half-Life: a jump clears more crouched. Letting go in the air lets the
  feet down again if there is room.
- A crouched player stands only where there is room to. Under something
  low it stays crouched until it is out.
- A dead player is not crouched, and its box is left to the game's code.
- A crouched player's shots come from 21 units lower than the game's code
  aims them, which is how far its eye came down. Otherwise a rocket fired
  in a crawlspace would begin in the ceiling.

Other players see a crouched player's model standing: Quake's models have
no crouch.

## Collision box

| Cvar | Default | Meaning |
| --- | --- | --- |
| `sv_player_width` | `16` | How wide and deep a player's box is, in units. The original game's is 32. `0` leaves the game's own box alone. |
| `sv_player_height` | `0` | How tall a standing player's box is, in units. The original game's is 56. `0` leaves the game's own height and eye alone. |

The server sets the box every tick, so a player is thin with the original
`progs.dat` too, whose code sets a 32-wide box. A height grows from the same
feet, and the eye keeps the game's share of it: 46 units above the feet of
56. A map is cut for the 32-wide, 56-tall standing box, so a box of another
size is moved against what is drawn, as a crouched box is: see [Fitting
under things](#fitting-under-things). The map's clip brushes still stop it.

### Fitting under things

A Quake map is cut for two sizes of box, and a thin or crouched player is
neither. The server moves it as the box it is, against the map's drawn
geometry made into convex pieces (`Quake/box_world.c`), and keeps the map's
own hull for what the pieces do not have:

- Where the standing player's hull lets the crouched box go, it goes.
- Where the hull stops it, and what is drawn there would stop a standing
  player too, the box is moved against the pieces at its own size. That is
  a wall, or a lintel it can go under.
- Where the hull stops it and nothing drawn would stop a standing player,
  what stopped it was a clip brush, and it stays stopped.
- Where the hull has it in something from the start, the pieces are asked.
  It is under something low, or in a place the map's compiler filled in
  because no standing player could reach it.

The same goes for a box that is thinner than the hull but taller, such as
`sv_player_width 24` with `sv_player_height 68`; the pieces also stop its
top where the hull's box is lower. Quake lines the hull's box up with the
player's box at its lowest corner, so for a thin player the hull reaches
further out on the +x and +y sides. A box larger than the hull every way
is stopped by whichever of the hull and the pieces stops it first.

Against the pieces a box is kept a thirty-second of a unit off what it
meets, as Quake keeps a box off the hull. A box can still end up closer
than that to a face: stopped a thirty-second off one face of a creased wall,
it is less off the other. From there it slides along a face it stays outside
of, and is stopped where it is by one it goes across, however slowly. (Such
a box was let into the wall, and the next tick the server found it stuck and
put it back where it had been, again and again: a player hung in the air
against the wall while moving into it.)

The pieces are made the first time something crouches in a map, or by a
brush entity the first time a crouched thing meets it. `developer 1` prints
how many there are and how long they took.

A room that can only be reached crouched needs some entity in it, a light
will do, or the compiler fills it in for the standing hull and a clip brush
in it is lost. A lit room has one already.

### For game code

An entity that is no player is moved as the box it is if it has this
component:

```
component ExactBox { float on; }
```

A player is moved as the box it is whenever its box is not the map's hull:
with a width or height set, and while crouched. Without the component, an
entity that is no player is moved as the box the nearest hull was cut for, 32
by 32 by 56 or 64 by 64 by 88, as Quake has always done.

## Leaning

Holding the right mouse button (`+lean`) leans the player with the mouse:
to the side it is moved to, and up or down. Letting go stands the player
upright. Firing works as ever, and the shots come from where the player has
leant to.

How fast the mouse is moved says which it does. Moved slowly it leans, and
the view does not turn: not even when the player is leant as far as it
goes, where the rest of the movement is simply lost. Moved quickly it turns
the view as it always does, and does not lean. In between it does some of
each. The speed is the speed the view would have turned at, eased over a
twenty-fifth of a second so that one odd frame decides nothing.

What a quick mouse turns the view by is not given to the view at once. It
is owed, and paid out eased over a fraction of a second, so that the view
swings round and does not jump as the mouse goes from leaning to aiming.
All of it is paid: the view ends where it would have, a little later.

| Cvar | Default | Meaning |
| --- | --- | --- |
| `sv_lean` | `1` | Whether there is leaning. |
| `sv_lean_side` | `16` | How far the eye goes to either side, in units. |
| `sv_lean_up` | `10` | How far it goes up. |
| `sv_lean_down` | `14` | How far it goes down. |
| `sv_lean_time` | `0.15` | Seconds from upright to as far as it goes. |
| `cl_lean_angle` | `12` | How far the mouse has to move for a full lean: the degrees it would have turned the view. |
| `cl_lean_aim_slow` | `45` | Degrees a second: a mouse slower than this only leans. |
| `cl_lean_aim_fast` | `180` | A mouse faster than this only aims. `0` for a mouse that never aims while leaning. |
| `cl_lean_aim_ease` | `0.08` | Seconds the view takes to come round to where a quick mouse has sent it: the longer, the softer. `0` for at once. |
| `v_lean_roll` | `8` | Degrees the view tilts at a full lean to the side. |

The eye goes no further than there is room for, and stops 6 units short of
what is in the way. Moving while leaning is allowed.

The player's box does not lean: only its eye and where its shots come
from. For the length of the player's own game code each tick, its think
and `PlayerPostThink`, the server puts its entity where it leans to, and
puts it back after. That is what makes the original game's weapons fire
from there.

On a listen server the screen shows the lean the server has. A client of
another machine's server reckons its own from what the mouse asked for and
what the map has in the way.

## Cutouts

A fence, a grate or a foliage card is a brush whose texture has holes: a
`{` texture, whose palette colour 255 is a hole, or a material with an
opacity image ([OpenPBR](openpbr.md)). Up close the renderer blends the four
texels around each pixel and throws the pixel away where the alpha comes out
under 0.666. Collision asks the same of the same texels, so what you see is
what you hit. It is the same for a fence of world brushes, a
`func_detail_fence`, a `func_wall` or a door, and for the map editor's
static and dynamic props. A `{` texture replaced by a picture file
(`textures/<map>/<name>` or `textures/<name>`) is asked about that picture,
the one that is drawn.

Shots, `traceline` and anything moved as a point:

- Through a hole, it goes on; at a strand, it stops on it.
- A fence's faces are sheets, each drawn from the front only, as the
  renderer draws them. Between them, inside the brush, is air. A shot from
  behind a one-sided fence (the texture on one face, nodraw or `skip` on the
  rest) goes through, hole or strand, because nothing is drawn there.
- Solid that is not a cutout's still stops it. A shot down through a hole
  stops on the floor, even where the floor runs on inside the fence.

Boxes, players and monsters, as the hulls have them or as they are
([Fitting under things](#fitting-under-things)):

- A box goes through a hole it fits in, and is stopped wherever a kept
  texel is inside its outline seen square on to any of the fence's faces.
- That is from either side, and however thick the brush is.

Testing the whole outline, and not only where the box's leading face meets
the fence, keeps a player from squeezing through a mesh whose holes are
smaller than they are, or through a strand thinner than a unit. It is also
why a one-sided fence stops bodies from behind while shots go through it.
Only the holes come and go: a box stopped by a strand is stopped where the
hull would have stopped it.

The work is done after the map's own trace, and only for a trace that met a
cutout's solid. A map without cutouts, and every trace that meets none, is
traced exactly as before. For each texture, what it keeps is worked out the
first time something meets it, with a table of its kept texels so that a
box's outline is answered without looking at each one. A picture larger
than 512 texels a side is counted in blocks, so a box can be stopped up to a
block from a strand there. For each model, which faces and leaves are a
cutout's is worked out the first time it is traced. `developer 1` prints
`<model>: <n> cutout faces in <m> leaves, for collision, in <t> ms`.

Rigid bodies that Box3D moves, the map's movable props and ragdolls ([physics](physics.md)):

- They are held by the same rule. Box3D asks a fence's piece about each
  shape that touches it: the shape's box, in the fence's own frame, is held
  where a kept texel is in its outline. Where none is, the two pass through
  each other for that step.
- Box3D's contacts begin a little before two shapes touch. Because of that, a
  face of the piece that is not a cutout's holds a shape that is within a unit of it, on
  either side.
- A movable prop made of a fence material has holes too, to what Box3D moves
  and to shots. A shot at one is traced through the prop's model, placed
  and turned as it is drawn.

Blood drops are traced as shots are. They go through holes and land on
strands.

What it does not do:

- A brush entity turned by its angles has its holes for shots; a box is
  moved against its hull, holes and all solid, as before.
- Far away the renderer tests a smaller mip level, which keeps the share of
  texels that pass but not where they are. Collision always asks the full
  size.
- A thick fence brush that the compiler cut into pieces, some of them with
  none of its faces on them, stops a box in those pieces.
- A clip brush just past a hole, met in the same tick, stops the box a tick
  later.
- Box3D asks about a shape's box, not the shape. A long body lying
  slantwise over a hole can be held by a strand that only its box reaches.
- A movable prop with holes is still swept as its whole body by a box that
  Quake moves, a player or a monster. Only shots see its holes.

## Tests

- `tests/stance_test.c`: the maths of wind, pace and lean.
- `tests/sv_stance_test.c`: the server's code for a client, in a stand-in
  room: crouching and standing, in the air and under a low ceiling, wind,
  leaning against a wall, and where shots come from.
- `tests/box_world_test.c`: boxes of all sizes against a tree of planes,
  checked against a plain step-by-step reckoning, corners included; a box
  closer than a thirty-second to a face, going across it and along it; and
  one sliding down a leaning wall past a cut inside it, which must not be
  given a floor there.
- `tests/cutout_mask_test.c`: what a cutout keeps, against a plain copy of
  the shader's sums, at the threshold and where the texture repeats; and a
  box's outline, clear exactly where no point of it is kept, also along an
  edge and at a corner, and for a picture counted in blocks.
- `tests/smoke_cutout.py`: compiles a map with a grate texture on a
  `func_detail_fence`, a world brush panel and a one-sided `func_wall`, and
  on a dedicated server shoots at them and flies boxes at them. Shots through
  holes go on and shots at strands stop, from in front and behind; one down
  through a hole stops on the floor inside the fence; one that does not move,
  inside the fence at a hole, is not in solid. Boxes go through holes they
  fit, as they are and as the hulls have them, and stop at strands across
  and along the fence, from in front, from behind and begun inside it. Two
  movable crates dropped on a grate shelf of the world fall in different places. The one over a strand rests
  on it, and the one over a hole falls through to the floor. A grate made
  a movable prop lets shots through its holes and stops them at its strands.
- `tests/phys_box3d_holes_test.c`: a slab that holds only what is over a
  strand along it, off the origin, unturned and turned. Cubes and capsules
  dropped over the strand rest on it; dropped over a hole, they fall to the
  floor. What the slab is asked about is in its own frame. A slab with no
  holes holds them all.
- `tests/smoke_exact_box.py`: compiles a small map and flies boxes at a
  lintel on a dedicated server. A box moved as it is goes under and stops
  at the far wall; one moved as the hull has it stops at the lintel; one is
  stopped past the lintel by a clip brush. Three thin, tall boxes: one goes
  up to the far wall, one is stopped by the clip brush, and one dropped
  beside a low ledge falls to the floor instead of standing in the air on
  the ledge's edge.

```sh
python3 tests/smoke_exact_box.py --binary build/vkquake --basedir /path/to/quake \
    --quiverscript build/quiverscript --qcc build/fteqcc --qc-source build/id1-quakec \
    --qbsp build/quiver-qbsp
```

`tests/smoke_cutout.py` takes the same arguments.
