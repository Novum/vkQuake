# Blood and lit particles

## Particles are lit

Quake's particles are as bright as their colour wherever they are, which in
a dark map makes a spray of blood glow. With `r_particles_lit 1`, the
default, the particles that are stuff and not light are lit by what is
about them, and are dark in the dark:

| Lit | As bright as their colour |
| --- | --- |
| Blood, gunshot dust and chips, splashes | Explosions, fire and sparks |
| A rocket's smoke, once it is no longer fire | Tracers, the teleport flash, a vore's trail |
| | Lava, and anything in the palette's own bright colours (224 and up) |

The light at a particle is the map's own, read from its lightmaps under the
particle, and the lights the game makes as it runs: a flashlight, a muzzle
flash, a rocket. Particles within 24 units of each other share the map's
light for a frame, so a spray asks once. Under Radiance the map's share is
dimmed by `r_radiance_world_gain`, as the map is.

It is reckoned on the processor from the lightmaps, not taken from
Radiance's own lighting, so a particle does not see bounced light or
Radiance's shadows. `r_particles_lit 0` puts Quake's particles back.

## Blood as drops

With `cl_blood 1`, the default, a wound throws drops, and what flies
bleeding leaves drops behind it. Quake's own particles of blood, the spray
and the trail, are not made as well, unless `cl_blood_spray 1` asks for
them. A drop is a small ball that
does a little of what a liquid does (`Quake/blood_sim.c`):

- In the air it falls. Nothing draws drops toward each other.
- Two drops that touch become one, as large as both, up to a radius of 5.
- On a floor a drop of radius 1.5 or more spreads into a pool, over half a
  second. Of the smaller ones two in three do, and the rest stay round
  where they landed: a bead. Which a drop does is settled as it lands.
- A pool is thin, and a large one hardly thicker than a small one: a pool
  of radius 1 is 4.4 across and 0.4 thick, one of radius 4 is 25 across
  and 0.8 thick. It holds what the drop held, spread as thin as its width
  leaves.
- Half the pools go on spreading after they land: slowly, over eight
  seconds, to between 1.3 and 1.7 times as wide, thinner as they go. A
  pool that creeps out to a bead or another pool takes it in.
- A drop that falls on a pool is taken into it, and two pools whose edges
  touch are one. A bead a pool's edge reaches is taken into the pool. Two
  beads that touch are one bead, which spreads once it is no longer small.
- On a wall it runs down, the faster the larger it is: a drop of radius 1
  at 9 units a second, one of radius 2 at 36. At the foot of the wall it
  lies on the floor; off the end of a ledge it falls.
- Under a ceiling it hangs for a moment, the larger the shorter, and falls.
- It dries up after `cl_blood_time` seconds, smaller over its last three.
  A drop that takes in another is as new as the newer.

Only a drop that is doing something is looked at, with what is near it: a
floor of pools that lie still costs nothing to simulate, however many.

It is no fluid: nothing flows, and a pool is one flat drop. Drops meet the
map as the client has it, and not doors, lifts or models. A fence's holes
are holes to them, as they are to shots ([Cutouts](stance.md#cutouts)).

### How it is drawn

Each drop is a model: a ball of one unit and 80 faces (`progs/quiver_blood.mdl`, made by
`Misc/make_blood_model.py` and packed with the engine), stretched to the
drop's shape. A falling drop is a little long the way it falls, a pool wide
and flat, a bead a ball sat a little into the floor, a drop on a wall long
downward. Drops that overlap look like one
mass; there is no surface drawn between two that are only near.

Being models, drops are lit by whichever renderer is on as any model is,
shadows and bounced light falling on them included. They cast no shadow
themselves and nothing is bounced off them: a drop takes no part in the
scene that light is traced through, which with a hundred of them cost five
frames in six. And a drop is never quite black: it is given the least
light Quake gives a player's model, so that blood is made out in the dark.

Under `r_openpbr 1` they have a material,
`progs/quiver_blood.mdl_0.openpbr`:

```text
base_color 0.62 0.03 0.03
specular_roughness 0.08
specular_ior 1.36
transmission_weight 0.6
transmission_color 0.85 0.05 0.03
transmission_scatter_anisotropy 1
emission_luminance 0.02
emission_color 0.8 0.04 0.03
```

Wet, dark, letting light through, and giving a very little of its own: a
drop with a light behind it glows red (see
[OpenPBR materials](openpbr.md#transmission)). Casting no shadow, it lays
no red light on what is under it.

That is a drop in the air. A drop that lies on a floor, a wall or a
ceiling is the same ball under another name, `progs/quiver_blood_lying.mdl`,
whose material is the same without the three `transmission` lines. A
material that lets light through is lit from behind as well as in front,
and behind a pool is the floor it lies on: asked what light reaches a pool
from there, the renderer looks from inside the floor, where no wall or
door is in the way of anything, and the pool was lit by lamps in other
rooms. A game's own file of that
name takes its place. With `r_openpbr 0` a drop is a plain dark red ball.

### Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `cl_blood` | `1` | Blood as drops. `0` for the spray alone. |
| `cl_blood_drops` | `1024` | The most drops at once, up to 2048. With no room, a new drop takes the oldest one's place. |
| `cl_blood_time` | `20` | Seconds a drop lasts, as many as are wanted. `0` for a drop that never dries: then a drop goes only when a new one needs its place. |
| `cl_blood_amount` | `1` | How many drops a wound throws, as a share of the usual: about one for every five particles the game asks for, twelve at most. |
| `cl_blood_spray` | `0` | Quake's own particles of blood as well as the drops. |
| `cl_blood_pools` | `0.667` | The share of small drops that spread into a pool on a floor, 0 to 1. The rest stay round. |
| `cl_blood_creep` | `0.5` | The share of pools that go on spreading after they land, 0 to 1. |
| `r_particles_lit` | `1` | Whether particles are lit. |

Every drop is an entity drawn on its own, so many drops cost what many
small models cost to draw.

## Tests

- `tests/blood_sim_test.c`: a drop falling, pooling or staying a bead,
  running down a wall, hanging, drops becoming one where they touch and
  not being drawn together, drying up.
- `tests/blood_model_test.py`: the packed ball is round, shaded as it
  faces, and its material lets light through.
- `tests/ecs_client_relink_test.c`: each drop is among the entities drawn.
