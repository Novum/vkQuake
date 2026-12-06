# After the picture is drawn: depth of field, glow and AgX

Three things are done to the picture between its being drawn and its being
shown: what is not at the distance the lens is set to is put out of focus,
the glow about what is bright is added, and its light is brought within
what a screen can show.

All need a picture that can hold more light than a screen can show: the
floating point scene, which is what is drawn to while Radiance is on
(`r_radiance_hdr`, `docs/radiance-hdr-design.md`). Without it there is
none of them, and the picture is as it always was. The views that show the
map plainly, fullbright and lightmap only, have none of them.

| File | What it is |
| --- | --- |
| `Quake/r_post.c` | The images and steps of all three, and the settings. |
| `Shaders/post_dof.comp` | The steps of depth of field. |
| `Shaders/dof_depth_frag.inc` | How far each point is, written into the picture. |
| `Shaders/post_bloom.comp` | One step of the glow. |
| `Shaders/agx.glsl` | AgX. |
| `Shaders/screen_effects.inc` | Where all three are put to the picture, before the palette and the tints. |

## Depth of field

The lens is a Helios 44-2: 58 millimetres, wide open at f/2. What is at the
distance it is set to is sharp. Each point of what is nearer or further is
spread into a disc, the wider the further it is from that distance.

The discs are that lens's, and are what it is liked for:

- Away from the middle of the picture a disc is not round. The far rim of
  the lens cuts a second circle off it, so that it is a cat's eye with its
  long side across the line to the middle, and it is squeezed along that
  line as well. All the discs lie round the middle of the picture, and the
  background seems to turn about it.
- The edge of a disc is brighter than its middle, in a thin line: a bubble.
  This is so of what is behind the distance the lens is set to. What is in
  front is soft.
- As it comes, what is in front is left sharp altogether: a monster that
  runs up is not a blur. `r_dof_near 1` puts it out of focus as a lens
  would.
- A point that is very bright shows as a disc however little else does.

### Focus

With `r_dof_focus 0`, which is how it comes, the lens focuses itself. It is
set to the nearest of what is in the middle of the picture, under the
crosshair, the weapon in the hand aside, and goes there quickly and not at
once: `r_dof_focus_speed` is how quickly. It goes as a lens's glass moves,
by one over the distance and not by the distance: how far out of focus a
thing is goes by one over the distance too, so what is being looked at
comes into focus at the same rate whether it is nearer than the lens was
set to or further. Looked at the sky, the lens is set as far as can be and
all of the picture is sharp.

`r_dof_focus` above 0 keeps the lens at that distance and it focuses on
nothing: a setting saved so is why a lens does not follow the eye.

The lens has some depth about the distance it is set to, in which all is
sharp: `r_dof_range`, as a share of that distance. A thing has thickness,
and the lens is set to its nearest point; without the depth, and with much
`r_dof_blur`, the rest of the thing would be out of focus. At `0.15` what
is up to a sixth further than the lens is set to is sharp, and what is far
off is as far out of focus as with none.

The distance the lens is set to is kept on the graphics card from frame to
frame, as a round number and what is over: a part of a picture holds a
number to three figures, and a lens going a hundredth of the way each
frame would stop short by a tenth and leave what is looked at soft.

Counted as that lens on film would have it, a thing a room away is hardly
out of focus at all, so `r_dof_blur` makes everything so many times as far
out of focus. The weapon in the hand is always sharp.

How it is done:

1. Last of all in the scene, how far each point is from the eye is written
   into the picture's fourth part, which nothing else uses, from the depth
   of what has been drawn.
2. The distance the lens is set to, one texel kept from frame to frame, goes
   toward the nearest of what is at the middle of the picture.
3. The picture is made smaller, as light: half its size, or less for a
   picture more than 800 lines high, so that it is no more than 400 lines.
4. At that size the picture out of focus is made. Each place looks at rings
   of places about it, 216 of them as it comes, and takes of each as much as
   that place's disc gives it: nothing if the disc does not reach, more at
   the disc's edge, less the wider the disc. What is behind a place does not
   spread over it further than the place is itself out of focus, so the
   edge of a sharp thing in front stays sharp.
5. The screen effects lay the picture out of focus over the picture, all of
   it where a place is well out of focus and none where it is sharp.

| Cvar | Default | Meaning |
| --- | --- | --- |
| `r_dof` | `1` | Depth of field. `0` for all of the picture sharp. |
| `r_dof_blur` | `2.5` | How many times as far out of focus things are as the lens would have them. |
| `r_dof_fstop` | `2` | The stop. The smaller it is the more is out of focus. |
| `r_dof_focal` | `58` | The focal length, in millimetres. |
| `r_dof_most` | `0.04` | The widest a point may be spread, as a radius and a share of the picture's height. |
| `r_dof_swirl` | `1` | How much the discs are cut and squeezed away from the middle. `0` for round everywhere. |
| `r_dof_rim` | `2.5` | How much brighter a disc's edge is than its middle. |
| `r_dof_focus` | `0` | The distance the lens is kept at, in units. `0` for a lens that focuses itself on what is in the middle of the picture. |
| `r_dof_focus_speed` | `7` | How fast the lens goes to what it focuses on. In a seventh of a second it has gone two thirds of the way; `2` is a slow pull, `30` is at once. |
| `r_dof_range` | `0.15` | The depth about the distance the lens is set to in which all is sharp, as a share of that distance. `0` for none. |
| `r_dof_near` | `0` | Whether what is nearer than the lens is set to is out of focus as well. `0` leaves it sharp: only what is further is out of focus. |
| `r_dof_rings` | `8` | How many rings of places are looked at: 6 in the first, 12 in the next, and so on. More is smoother and slower. |

## Glow

The bright part of the picture is taken out as light, at half the picture's
size. It is made smaller and smaller, each size half the last, six sizes if
the picture has room. Then the sizes are added back up from the smallest,
each spread over the one above it and counting for 0.65 of it. What the
largest size ends with is the glow: tight about a bright thing and wide
about it too. It is added to the light of the picture.

A thing glows when it is brighter than `r_bloom_threshold`, counted as a
screen is sent it, and comes to by degrees from half that below. A single
very bright point counts for less while the picture is first made smaller,
so that it does not flicker as it moves.

The steps are compute passes run just before the screen effects, eleven of
them for six sizes, all but the first on images a quarter of the picture's
size or less.

## AgX

Cut off at the most a screen has, a bright colour is a flat patch of one of
the screen's own strongest colours, and everything brighter than white is
white. AgX lets the brightest light roll off to white as film does, losing
colour as it goes, and leaves what is of middling brightness about where it
was. Light four times as bright as white is still told from light twice as
bright.

The picture is kept as the numbers a screen is sent. It is made into light,
the glow is added, the whole is multiplied by `r_tonemap_exposure`, and AgX
makes of that what the screen is sent. With AgX off the picture has the
shoulder it has always had (`r_radiance_highlight`), and the glow is added
before it.

AgX of itself is flat. `r_tonemap 2` gives it more contrast and colour.

The picture formation is Troy Sobotka's. The matrices and the fit to its
curve are those of Benjamin Wrensch's "Minimal AgX".

For a screen that shows light brighter than white, AgX has that much more
room and uses it: see [HDR10 output](hdr-output.md).

With `r_tent` on the picture is drawn larger than it is wanted, all of this
is done to the larger picture, and it is brought down to its size last of
all: see [The 2x2 tent](tent.md).

## Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `r_bloom` | `0.15` | How much glow, as a share of the light of what glows. `0` for none. |
| `r_bloom_threshold` | `0.85` | How bright a thing is before it glows: 1 is white. |
| `r_tonemap` | `1` | `0` the shoulder the picture always had, `1` AgX, `2` AgX with more contrast and colour. |
| `r_tonemap_exposure` | `1` | What the light is multiplied by before AgX: `2` is a stop brighter. |

## What is not there yet

- With Radiance off, or `r_radiance_hdr 0`, there is no depth of field, no
  glow and no AgX.
- The picture out of focus is at half the picture's size or less and is laid
  over it by how far out of focus each place is: at the edge of a sharp
  thing against a far background there can be a soft fringe.
- What is seen through glass or water is as far out of focus as what is
  behind it, and smoke and lens flares are put out of focus with what is
  behind them.
- The glow is made of the picture before it is put out of focus.
- The exposure is a setting: nothing adapts to how bright the view is.
- In 8-bit colour the palette is chosen after both, from what they made.

## Tests

`tests/dof_gpu_test.c` puts a picture with how far each point is in its
fourth part through `Shaders/post_dof.comp`, in the steps the game runs:
far leaves with points of light in them, a box 70 units off, and the corner
of something near. It checks that the lens finds the box for itself and
leaves it as it was, that it goes there by one over the distance, and gets
there however little of the way it goes in a frame, that what
is far and what is near is out of focus, that
what is near can be left sharp while what is far is not, that what is a
little further than the lens is set to is within its depth, and that the points
of light are spread into discs. It writes two pictures, one
with the discs as the lens has them and one with them round everywhere.

`tests/post_gpu_test.c` puts a picture with more light in it than a screen
can show through `Shaders/post_bloom.comp`, in the steps the game runs, and
shows it with `Shaders/agx.glsl`. It checks that there is a glow about a
lamp's face and less of it further off, that a grey card does not glow, that
AgX keeps the brightest greys apart where cutting off makes them all white,
leaves a middling grey where it was, and lets a strong red go pale, and that
the second look has more contrast and colour. It runs with
`QUIVER_TEST_VULKAN=1`, and with `QUIVER_VOLUME_PICTURES` set to a directory
writes the pictures there.
