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
