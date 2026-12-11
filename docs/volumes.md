# Volumes: smoke and clouds

What hangs in the air is a volume: a fluid on a grid, stepped by a solver of
the engine's own and drawn by going through it along each line of sight.
Smoke is one, and the clouds of a map's sky are another.

| File | What it is |
| --- | --- |
| `Quake/volume_sim.c` | The solver: cells in blocks, puffs, the step. No engine dependencies. |
| `Quake/r_volume.c` | A volume on the graphics card: its textures, what is put in them, the draw. |
| `Quake/volume_clouds.c` | A sky of clouds: a volume of a size, and its weather. No engine dependencies. |
| `Quake/cl_volume.c` | Smoke and clouds in the game: what makes them, the threads they are stepped on, their settings. |
| `Shaders/volume.inc` | Going through smoke along a line of sight. |
| `Shaders/volume_cloud.inc` | Going up through clouds along a line of sight. |

## The solver

Space is cut into cells of 8 units, kept in blocks of 8 cells a side. A
block is there only where there is something in it, so smoke may be a trail
through a whole map and costs nothing where there is none. A volume may
also be given a size, come round on itself at its sides and be all there
from the start.

A cell has how thick the smoke in it is, how warm it is, and which way it is
going. A step does this:

1. The puffs made since the last step are put in. A puff puts in as much as
   a ball of its size holds, however the cells lie under it.
2. What is warm is sent up and what is thick down, and all of it slows.
3. The turning that a grid loses is put back: each cell is pushed about the
   place near it that turns most.
4. The going is made such that nothing piles up and nothing goes into a
   wall, over 16 rounds.
5. Each cell takes what was where it has come from.
6. What is there thins and cools.
7. A block with something near one of its faces has a block made beyond it,
   and a block that has had nothing in it for a while is given up.

This is the solver of Stam's "Stable Fluids", with the swirl put back as
Fedkiw has it. Carrying is not exact about how much there is, so what all
the cells have between them is put right after it, by no more than one part
in a hundred a step.

What is solid is asked of the map once for each cell of a block when the
block is made. Smoke stops under a ceiling and goes along it, and finds a
doorway that is not over it. Water stops it too.

A step of smoke costs about 0.04 ms a block. An explosion is about twenty
blocks.

## Smoke

| What | Makes |
| --- | --- |
| A rocket in flight | A puff every 12 units, warm. Of its particles only those that are fire are made, and each for as long as it is fire. |
| A grenade in flight | The same, thinner and cooler. None of its particles are made. |
| An explosion | A ball of fire 34 units in radius, thrown outward, four lumps of it that go their own ways, and thinner smoke about it. The explosion's own particles are not made, and the picture of an explosion the game puts there is not drawn: the fire is in the smoke. |
| A shot that hits a wall | A little dust. The grey particles are made as before. |
| A gun that is fired | A warm puff out of the muzzle, going the way the gun points, and with it a burst of sparks that burn from yellow down to red in a third of a second. Once for each shot. |

A gun is known to have been fired by its muzzle flash. The player's own gun
smokes where the weapon is drawn, and as much as the weapon is: a nailgun a
little, a double-barrelled shotgun and a rocket launcher most, the axe and
the lightning gun not at all. A monster's or another player's smokes where
its flash is.

### Fire

There is an explosion where the game says there is one, and where a thing
turns into the picture of an explosion (`progs/s_explod.spr`), which is all
a barrel that is shot does. A rocket does both, and is one ball of fire: two
tellings within a fifth of a second and 56 units of each other are one. The
burst of particles a barrel sends is not made.

Smoke that is warm enough is fire. An explosion is put in far hotter than
that, since it thins as it spreads and is to be fire still a second on. As
it spreads, rises and cools it goes from near white through yellow and
orange to a dull red, and what is left is smoke. Fire is seen with smoke
about it or without, is in the way of what is behind it as smoke is, has
tongues along the smoke's curls, and is far brighter than a screen can
show: it glows, and AgX takes it toward white (`docs/post-processing.md`).

What is hotter than twice as warm as smoke goes up no faster than that, or
a ball of fire would be gone through the ceiling.

Fire gives light. At each step the blocks with fire in them are found,
those near each other are put together as one fire, and each of the four
largest is given a light of the game's: where the middle of the fire is, as
far-reaching as there is fire, about 300 units for a whole explosion, and
redder as it cools. The light goes with the fire as it rises and is gone
when the fire is. It lights the walls, the smoke the fire makes, and
whatever else the game's lights do: it goes through Radiance, and it flares
(`docs/lens-flare.md`). The flash the game itself gives an explosion, half a
second long, is there as before.

Smoke is stepped 30 times a second on another thread. Each frame, if the
last step is done and the next is due, what the step made is sent to the
graphics card, the puffs made since are put in, and the next step is begun.
The frame never waits for a step. What is drawn is between the last two
steps, as far along as the frame is, so that smoke does not move in jerks at
a frame rate above the step's.

Before a map is let go the step in hand is waited for: it reads the map.

### Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `r_smoke` | `1` | Smoke is a volume. `0` for the particles Quake has always had. |
| `r_smoke_amount` | `1` | How much of it is made. |
| `r_smoke_time` | `5` | Seconds in which it thins to about a third. |
| `r_smoke_rise` | `150` | How fast what is as warm as 1 is sent upward, in units a second squared. |
| `r_smoke_curls` | `0.5` | How uneven its curls make it: `0` for smooth. |
| `r_smoke_stops` | `0.08` | How much of the light a unit of it stops where it is as thick as 1. |
| `r_smoke_fire` | `1` | How bright the fire in it is. |
| `r_smoke_light` | `1` | How far the light of its fire reaches, beside what it would. `0` for fire that lights nothing. |
| `r_smoke_stride` | `0.75` | How many cells between two looks along a line of sight. Less is finer and slower. |
| `r_smoke_rate` | `30` | Steps a second. |
| `r_smoke_blocks` | `768` | The most blocks at once, each 64 units a side. |

`smoke_stats` prints how many blocks there are, how many are shown and what
a step costs.

## Drawing

The cells are in a texture of 256 by 256 by 128 that the world is laid over
again and again: a place is at its own texel, and nothing is moved when the
eye moves. Smoke is shown within 15 blocks of the eye, 960 units, and 7
blocks up and down. A cell has how thick it was at the step before the last
and how thick it is at the last, and how warm it is. A second texture has a
texel to each block: whether there is anything in it, and the light of the
map at its corner.

Smoke is drawn once over the whole view, where the soft particles are: after
everything else, with the depth of what has been drawn to read. For each
point of the screen the line of sight is cut to the box all the smoke is in,
stepped block by block, and looked at every 6 units inside the blocks that
have something in them. It stops at what has been drawn and when next to
nothing shows through any more. With no smoke nothing is drawn.

At each look:

- The smoke is made uneven by curls, noise that drifts up with it, and
  broken into wisps where it is thin.
- It has the light of the map where it is, read from the lightmaps under the
  block's corners, and less of it under smoke that is over it.
- The lights the game has made light it: the twelve strongest that reach
  it, the flashlight among them with its cone. The four strongest are shaded
  by the smoke between them and the place. It throws more light on the way
  the light was going than back, so a beam shows most looked into.
- Where it is fire it gives light of its own, by how hot it is.
- The map's fog is over it.

## God rays

The sun's light in the air is drawn on its own, once over the scene and
under the smoke: the same line of sight, but through a thin fog that is
everywhere rather than only where there is smoke. It is only drawn with the
ray-traced radiance scene up (`r_radiance`), because it asks that scene
whether the sun reaches each place.

For each point of the screen the line of sight runs from the eye to what has
been drawn, or `r_godrays_reach` units, whichever is nearer, in
`r_godrays_steps` steps. At each step a ray is traced toward the sun against
the same triangles (and doors) the radiance renderer shades, up to
`r_godrays_shadow` units. A sky portal is a way out and not a wall; liquids,
glass, and grates let the sun through. Where nothing stands in the way the
step gathers sunlight toward the eye, more of it looked into than away (the
phase, `r_godrays_phase`, 0.6 by default), and each step cuts down what the
later steps see. So the shafts are strongest when the sun is in front of the
eye and faint when it is behind it, as the light itself is. The fog is
thickest near the ground, thinning over `r_godrays_height` units.
`r_godrays_density` is how thick a unit of it is, `r_godrays_strength` how
bright the result is, and `r_godrays 0` draws none of it.

`r_godrays_shading_rate 2` shades one fragment per 2×2 block on Vulkan
devices that support it with the current antialiasing mode. The ray march
still takes the selected number of steps. A block shares one depth sample,
which can soften shaft edges at silhouettes. The default rate is `1`.

The sun is the map's directional light (`_sunlight`); a map without one uses
the sun the sky and its clouds are lit by, so the shafts agree with the sky
when there is one to see. `r_godrays_debug 1` says in the console what the
pass found and why it may have drawn nothing; 2 tints what it covers, 3 shows
how far each line of sight reaches, and 4 shows where the sun reaches it.

## Clouds

A map's own sky, the kind with two painted layers that slide over each
other, is drawn as a plain sky with clouds in it that are a volume. Neither
painted layer is drawn. A sky that is a skybox is left as it is, and so is a
sky drawn as one colour (`r_fastsky`, or fog over all of it).

The clouds are a volume of 128 by 128 by 32 cells that comes round on
itself at its sides and is all there from the start. It begins with clouds
where its weather has them, flat underneath and heaped on top. From then on
warm damp air is let into the bottom of it where the weather has air rise,
goes up, spreads and thins, so that about as much of the sky stays under
cloud as is asked for while the clouds themselves come and go. It is the
same sky every time the game is run.

It is stepped twice a second on another thread, for as long as the sky is
being drawn: under a roof it waits. A step costs about 55 ms of that thread.
What is drawn is between the last two steps.

The sky's shader goes up through the clouds along each line of sight in 40
looks. The clouds are 20 of their cells above the eye wherever the eye is:
like the sky they replace, they do not come nearer as the player moves. The
wind carries all of them along. Their curls eat their edges. They are the
colour the map's own painted clouds were on the whole, lighter where the sun
reaches and darker in their own shade, and the sky behind them is the
colour the far painted layer was, darker and lighter toward the horizon. So
each map keeps the colours of its sky. Toward the horizon they fade out.

The sky has a sun in it, high and off to one side: a small bright disc with
the sky lighter about it, behind the clouds. It flares (`docs/lens-flare.md`)
by as much of it as comes through them.

| Cvar | Default | Meaning |
| --- | --- | --- |
| `r_clouds` | `1` | The sky's clouds are a volume. `0` for the two painted layers. |
| `r_clouds_cover` | `0.45` | How much of the sky is under cloud, 0 to 1. A change comes about over a minute or so. |
| `r_clouds_wind` | `0.6` | How fast the wind carries them, in their cells a second. |
| `r_clouds_looks` | `40` | How many looks along a line of sight. Less is coarser and faster. |

`r_skyalpha` thins them as it thinned the near painted layer.
`smoke_stats` also prints how much of the sky is under cloud and what a step
of it costs.

## Grain in 8-bit colour

With 8-bit colour on (`vid_palettize`), every point of the screen is drawn
in the nearest colour of Quake's palette. A smooth shade of smoke or sky has
only a few of those to be drawn with, and comes out in bands.

`r_volume_noise` (default `0.06`) makes each point of smoke, cloud and the
sky behind the clouds lighter or darker than the next by up to that share
of full brightness, differently every frame. The bands are broken up into a
shade that reads as smooth. Smoke has as much grain as there is smoke in
the way, so nothing else on the screen has any. `0` is none. In full colour
there are no bands, and there is no grain whatever the setting.

## What is not there yet

- Brush entities do not stop smoke: it goes through a closed door.
- Nothing pushes it but itself: not a rocket going through it, a player, or
  an explosion beside it.
- It is lit by the lightmaps and the game's lights, not by the radiance
  cascades, and what the game's lights do to it is not shadowed by the map.
- It casts no shadow on the map.
- Smoke further than 960 units from the eye is not drawn.
- It is not sent to other players as a volume, nor does it need to be: each
  client makes its own from the same rockets and explosions.
- The sun the clouds are lit by is in one place for every map, and the
  clouds light nothing and cast no shadow on the map.
- A step of the sky goes over all of its cells, with cloud in them or not.
- God rays are drawn before the smoke and do not know it is there: smoke
  covers a shaft as it covers anything, but does not stop or catch its light.
  They come from the one sun the radiance renderer has, and their fog is the
  same at every height above the map's floor rather than following the floor
  of a storey.

## Tests

`tests/volume_sim_test.c` covers the solver and runs with the unit tests:
that smoke rises, stops under a ceiling and goes along it, finds a doorway,
is all still there when shut in, thins, comes round a volume of a size,
keeps no block it has no use for, says where it is warmest, and that what
is very hot goes up no faster than what is hot.

`tests/volume_clouds_test.c` covers the sky: that there is about as much
cloud as is asked for, that the weather keeps it so while the clouds move,
and that it is the same sky each time.

`tests/volume_march_gpu_test.c` goes through a volume the solver made with
`Shaders/volume.inc` on a Vulkan device, with a floor in the place of what
the game has drawn. It checks that smoke hides what is behind it, that the
fire in an explosion gives light of its own, that a lamp and a torch light
it, and that nothing of it shows through what is nearer. It runs with `QUIVER_TEST_VULKAN=1`. With `QUIVER_VOLUME_PICTURES`
set to a directory it writes the pictures there, and `QUIVER_VOLUME_AGE`
is how many steps old the explosion in them is.

`tests/volume_cloud_gpu_test.c` does the same for a sky, with
`Shaders/volume_cloud.inc`: that overhead and out toward the horizon there
is cloud and there is sky, and none below the horizon. It writes pictures
the same way.
