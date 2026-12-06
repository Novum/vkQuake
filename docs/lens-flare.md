# Lens flares

A bright light in view flares, as it would through a lens: a glow and rays
where it is, a row of blocks of light right across the picture opposite it,
a blue line through it with fainter lines beside it, a ring of colours about
it, the shape of the iris thrown several times along the line from the
light through the middle of the picture, and a wide faint ring opposite it.
It is meant to be too much.

The row of blocks is the part to know it by: bars and blocks of all widths
and heights, soft at the edges, most of them taller than they are wide, in
a row from one side of the picture to the other. It is not at the light's
height but as far the other side of the middle of the picture as the light
is this side, so that a lamp overhead has its row across the floor. Every
light has one, however faint.

| File | What it is |
| --- | --- |
| `Quake/flare_layout.c` | The parts one light makes, as squares on the screen. No engine dependencies. |
| `Quake/r_flare.c` | Which lights flare, whether they are in sight, and the draw. |
| `Shaders/flare.inc` | The shapes: glow, row of blocks, line, iris, ring, rays. |
| `Shaders/lens_ghost.glsl` | The bright part of the picture thrown back across it. |

## What flares

| Light | How strongly |
| --- | --- |
| The sun | Most of all, and as much of it as comes through the clouds. Only where the sky has clouds that are a volume (`docs/volumes.md`): that sky has a sun in it, a small bright disc. |
| A light the game makes as it runs: an explosion, a rocket in flight, a gun going off, a glowing thing | By how far it reaches and how near it is. A white one flares the colour of fire. |
| The flame of a torch of the map | A little, and it flickers. |
| A surface that gives light: the face of a lamp, a screen, lava | By how much light it gives in all and how much of that comes the eye's way, seen from in front. |

The flashlight in the player's hand does not: it shines away from the lens.
Nor does a light nearer than 48 units to the eye.

The surfaces that give light are of two kinds, found two ways:

- Those the lighting has: textures with parts that are bright in the dark,
  and materials that give light of themselves (an OpenPBR material with
  `emission_luminance`), on the map and on models. With Radiance off there
  are none, and there are no more than it keeps for a view, the brightest
  and nearest.
- With Radiance off, the faces of the map whose material gives light of
  itself: the map's faces are gone over for them when the map is loaded and
  when a material changes.

A surface flares from its middle, and from the side it faces if it has one.
How strongly goes by how much light it gives in all, its brightness times
its size, and not by how bright it is on the whole: a texture of which only
a lamp in the middle is bright flares as that lamp would.

`flare_stats` says how many surfaces of each kind are known, how many are in
view and facing, how many lights of all kinds were strong enough to be
looked at, and for each of the strongest what it is, how strong, how much of
it is in sight and where it is on the screen.

No more than ten lights flare at once, the strongest first. A faint light
has its glow, its rays, its row of blocks and its line, and little else:
the rings and most of the irises are a strong light's.

## Whether a light is in sight

Five lines are drawn from the eye, to the light and to four places about it.
As many as reach it, so much of it flares: a light goes behind a corner by
degrees. For the sun, the lines go toward it and must end on the sky. What
is drawn comes up and goes down toward that quickly, and is not switched.

Only the map is in the way. A door, a lift or a monster in front of a light
does not hide its flare.

## Drawing

Each part is a square with a shape worked out in the shader, added to all
that has been drawn, after the smoke: the last thing in the picture before
the status bar. No textures. In 8-bit colour it has the grain smoke has
(`r_volume_noise`), since a glow is a smooth shade too.

| Cvar | Default | Meaning |
| --- | --- | --- |
| `r_lensflare` | `1` | Lights flare. `0` for none. |
| `r_lensflare_amount` | `1` | How bright the flares are. |
| `r_lensflare_ratio` | `1` | The squeeze of the lens. `1` draws a round part round. `2` is a lens that squeezes the picture to half its width: every part is twice as wide as it is high, and the lines twice as long. Below `1` they are taller than wide. |

## The picture thrown back

Besides the shapes, the lens throws the bright part of the picture itself
back across it, turned through the middle of the frame: what is bright at the
top left lies again over the bottom right, upside down and left to right. It
is taken from the picture and not from a list of lights, so it has the
outline and the colours of what it comes from: the face of a lamp is thrown
back as that face, a lit sign as that sign, and what stands in front of a
light is missing from its image. A model that glows and a door with a lit
panel are thrown back like anything else.

It is made with the glow (`docs/post-processing.md`), from the same image,
with the glow itself taken out again so that the image has its own edges; it
needs the picture kept as floating point, as the glow does, and is added
before the picture is brought within the screen's range. Red, green and blue
are thrown back at sizes a little apart.

There is no picture of only what gives light of itself: what is thrown back
is what is brighter than `r_lensflare_ghost_threshold`, whatever made it so.
At 1, the default, that is what is brighter than white: a surface that gives
light, the sun, a strong highlight. A lit wall is not.

| Cvar | Default | Meaning |
| --- | --- | --- |
| `r_lensflare_ghost` | `0.3` | How much of the bright part's light is thrown back. `0` for none. `r_lensflare 0` turns it off with the rest, and `r_lensflare_amount` scales it. |
| `r_lensflare_ghost_threshold` | `1` | How bright a thing is, as a screen is sent it, before it is thrown back. Lower it and more of the picture is. |
| `r_lensflare_ghost_blur` | `0` | How soft what is thrown back is. `0` is as sharp as the picture; each 1 more is half as fine, and parts of a number fall between. |
| `r_lensflare_ghost_panini` | `0` | Bends what is thrown back as a Panini picture is bent beside a straight one: `0` not at all, `1` fully, more for more. The sides of the frame stay where they are, so it is larger about the middle and drawn in toward the sides, straight lines across it bow, and a little of its top and bottom is lost. How much it bends goes by how wide the view is (`fov`). |

## What is not there yet

- A flare is not hidden by anything but the map.
- The lights of the map itself do not flare, only its torches and the
  surfaces that give light: a light of a map is a place light comes from,
  and most have nothing to be seen there.
- A surface that gives light flares from one place, its middle, however
  large it is.
- With Radiance off, a material that gives light flares on the faces of the
  map only: not on a door or a lift, nor on a model.
- There is no dirt on the lens.

## Tests

`tests/flare_layout_test.c` covers which squares a light makes: every part
for a strong one, the row of blocks opposite the light and reaching both
edges, a line right across the picture, irises beyond the middle, fewer and
fainter for a faint one, none for a light well off the screen, and every
part twice as wide and no higher through a lens with a squeeze of 2.

`tests/flare_gpu_test.c` draws the squares with `Shaders/flare.inc` on a
Vulkan device and checks that the light is the brightest of it, that there
is a blue line through it, that an iris is thrown across the middle, and
that opposite the light there is a row with light in some places and none
in others. It
runs with `QUIVER_TEST_VULKAN=1`, and with `QUIVER_VOLUME_PICTURES` set to a
directory writes the pictures there, with the squeeze `QUIVER_FLARE_SQUEEZE`
says.

`tests/post_gpu_test.c`, the glow's test, also has the picture thrown back:
a lamp's face up and to the left of the middle is there again down and to
the right, in its own colour and with its own edges; nothing is added where
the place opposite is dark; and a grey card is not thrown back. Thrown back
soft it runs over its own edge, and bent as a Panini picture is it reaches
further from the middle.
