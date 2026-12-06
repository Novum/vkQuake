# The 2x2 tent

`r_tent` smooths edges in place of multisampling. The picture is drawn
larger than it is wanted and brought down to its size through a tent: each
pixel is the larger picture weighed by `W(x, y) = (1 - |x|)(1 - |y|)` about
the pixel's middle, with `x` and `y` in pixels of the size wanted. The tent
is two pixels wide each way and reaches the middles of the pixels beside it.

The size the picture is wanted at is the screen's, or the render resolution
if one is set (`r_width` and `r_height`, "Render resolution" in the video
menu). The tent brings the picture down to that, and from there it is put on
the screen as a picture of that size always is, through `r_upscalefilter`.

A square one pixel wide, which is what multisampling and plain
supersampling weigh by, gives a line thinner than a pixel all its light in
one pixel when it lies within that pixel and half in each of two when it
lies between them: the line is a pixel wide whatever its width, and beats
as it moves. Through the tent its light is shared between the pixels it is
near by how near it is, and stays the same as it moves.

| File | What it is |
| --- | --- |
| `Shaders/tent_resolve.glsl` | The tent: a larger picture's pixels weighed into one of the size wanted. |
| `Shaders/post_tent.comp` | The step that makes the picture at the size wanted, of the larger one. |
| `Quake/r_post.c` | That picture, and the step run when the larger one is done. |
| `Quake/gl_vidsdl.c` | `r_tent`, the sizes, the fall back, and the picture put on the screen. |
| `tests/tent_gpu_test.c` | The shader against the tent weighed by small steps in C. |

## Settings

| Setting | Default | What it does |
| --- | --- | --- |
| `r_tent` | `0` | How many times its size the picture is drawn each way. `2` is the one to use. `1` or less is off. |
| `r_tent_lighting` | `0` | `1` has Radiance find its lighting at the larger picture's size too. |

- `r_tent 2` draws four pixels for each one wanted, and each is weighed
  from sixteen. `1.5` draws two and a quarter; `3`, the most, nine. Sizes
  that do not line up are weighed just as exactly.
- With a render resolution set, that is the size the tent brings the picture
  down to. On a screen 2560 by 1440, `r_width 1280`, `r_height 720` and
  `r_tent 2` draw 2560 by 1440, bring it down to 1280 by 720 through the
  tent, and put that on the screen with `r_upscalefilter`: `0` keeps its
  pixels whole, `1` is smooth. It is the work of drawing at the screen's
  size, for a picture of the smaller size with its edges smoothed.
- While it is on the picture is not multisampled, whatever `vid_fsaa` is:
  the tent is in place of it. Put `r_tent` back to `0` and `vid_fsaa` is
  used again.
- It is also in the menu: Options, Graphics, "AA mode" goes round
  Multisample, Supersample and 2x2 tent, and with the tent chosen
  "Antialiasing" is the size.
- No side of the larger picture is longer than 8192 pixels, or than the
  device has: for a picture 3840 wide the most is a little over twice.

## The lighting is not drawn larger

Radiance finds its lighting, the light that comes straight from lamps with
its shadows and the light that comes round by way of other things, in
passes of its own at a size of its own, and lays it on the picture
(`r_radiance_resolution_scale`, `docs/radiance-receiver-filter.md`). With
the tent that size is the one it would have had without it: at `r_tent 2`
with the scale at 1 the lighting is found at the size the picture is wanted
at and laid on a picture twice as large, by the same means that lay
half-size lighting on a whole picture. A scale under 1 is still of the size
wanted: 0.5 at `r_tent 2` is lighting at half that size.

So the edges of things, their textures and what is shaded as the picture is
drawn have the tent, and the lighting costs what it did. `r_tent_lighting 1`
has the lighting found at the larger size as well.

What is not Radiance's is drawn at the larger size still: lightmaps and
moving lights with Radiance off, `r_ssao` (whose own half size, `r_ssao 1`,
is half of the larger picture), the depth of field and the glow.

## How it is weighed

Each pixel of the larger picture is taken as a small square of one colour.
Its share of a pixel of the size wanted is the tent's volume over that square, found
exactly: the area under one side of the tent from nought to `x` is
`x - x|x| / 2`, and the share is the difference of that at the square's two
edges, across, times the same down. The shares one small square has in all
those pixels come to one whatever the two sizes are, so no light is
made or lost and nothing is divided by what the shares came to. At twice
the size the shares along a side are 1, 3, 3 and 1 eighths.

The picture is kept as the numbers a screen is sent. The tent weighs light:
each number is made light before it is weighed, and the sum is made a
number for the screen again. It is done last, after the glow, the lens and
AgX, so that an edge against a lamp is weighed as the screen shows it and
not as the many times brighter light the lamp has.

## What it costs, and what it is not

- What is done for each pixel as the picture is drawn, and after it, is
  done for four times as many at `r_tent 2`: textures and materials, the
  depth of field, the glow. Radiance's lighting is not, unless
  `r_tent_lighting` is on. Multisampling at 4x shades each pixel once. The
  tent is the better picture and the dearer one. `1.5` is a little over
  twice the work.
- What is shaded is smoothed as well as what is at an edge: a texture that
  glitters and a bright point on a rounded thing are weighed from sixteen
  shadings, where multisampling has one.
- It is a little softer than a square. That is the tent, not a fault.
- It is weighed from samples. The demonstration this follows finds how much
  of the tent each triangle covers exactly, which can be done for a few
  triangles that are known and not for a level. A spoke under half a pixel
  wide can still fall between the samples, at `r_tent 2`, and show as
  dashes; at `3` less so.
- The memory for the picture, its depth and Radiance's own pictures grows
  with it. If there is no room, the console says so and the picture is
  drawn at its own size until `r_tent` is put to `0` and on again.

## Testing

```sh
QUIVER_TEST_VULKAN=1 QUIVER_VOLUME_PICTURES=/tmp/pictures \
  meson test -C build-editor -t 8 "A picture brought down through the 2x2 tent GPU"
```

It weighs squares of chance at once, one and a half, twice and three times
the size, against the tent weighed over each small square by four thousand
steps in C, and counts the light before and after. `tent.ppm` has a wheel of
spokes thinner than a pixel four times: as drawn at the screen's size, twice
the size with four pixels made one, twice the size through the tent, and one
and a half times through the tent.
