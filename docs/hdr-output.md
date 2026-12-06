# HDR10 output

`vid_hdr 1` sends the screen HDR10: a picture in which light may be brighter
than white, for a screen that can show it. It comes off, and with it off
nothing here does anything. It is taken up at `vid_restart`, or the next
time the game is started.

| File | What it is |
| --- | --- |
| `Quake/hdr_output.c` | The curve of ST 2084, the colours of Rec. 2020, and a picture made for an ordinary screen again. No engine dependencies. |
| `Shaders/hdr_output.glsl` | The same curve and colours for the last pass. |
| `Shaders/agx.glsl` | `agx_display_hdr`: AgX for a screen with more than white. |
| `Shaders/postprocess.frag` | The last pass: all that was drawn goes to the screen, as HDR10 where the screen is sent that. |

## What is needed

- A screen that shows HDR, switched to it in the system's settings. With it
  switched off the system may still take the picture and bring it down to
  what the screen shows.
- A system and a driver that offer a surface in HDR10: ten bits a colour,
  in the colours of Rec. 2020, through the curve of ST 2084. Where none is
  offered the console says so, and the screen is sent an ordinary picture.
- The picture kept as floating point, which it is with Radiance on
  (`r_radiance` above 0 and `r_radiance_hdr 1`). Without that there is no
  light brighter than white to send, and the screen is sent the ordinary
  picture as HDR10, with white where `vid_hdr_white` has it.

## What changes

White is `vid_hdr_white` nits. That is what the status bar, the console and
the menus are drawn at, and all of the picture that an ordinary screen shows
as it is. 203 is the white the standards give an HDR picture, and a system
that mixes ordinary windows with HDR ones shows it as bright as the white of
those windows.

The screen is sent no more than `vid_hdr_peak` nits. What the screen itself
gives at most is the number to put there. The picture has that much room
over white: five times, near enough, as it comes.

AgX uses the room. Up to twice middle grey the picture is what an ordinary
screen is sent, so that it is the same picture. From there AgX bends toward
white, since white is all the room it has; here the light goes on up as
steeply as AgX has it at that point, and bends toward the most the screen
has instead. Fire, a lamp's face and the sun are brighter than the wall
beside them, and a strong colour that an ordinary screen has to take toward
white keeps itself: a red far brighter than white is sent with half the
green in it that the ordinary picture has. `r_tonemap 2` gives more contrast
and colour as before. Without AgX the shoulder the picture has always had is
under the most the screen has, and not under white.

`gamma` and `contrast` are applied to the whole as before. Where they made
the ordinary picture brighter than white and it was cut off there, it now
goes on over white.

8-bit colour (`vid_palettize`) has Quake's palette and nothing brighter:
it is shown as it always was, with white where `vid_hdr_white` has it.

What is drawn over the picture is drawn on floating point, so that the
picture under it keeps its light. Nothing is done to it otherwise.

A screenshot is a picture for an ordinary screen: white comes out white,
and what is brighter than white comes out as bright as white, in its own
colour.

The swap chain is told what the picture is made for, where the device has a
way to be told (`VK_EXT_hdr_metadata`): the colours of Rec. 2020, and no
light brighter than `vid_hdr_peak`.

## Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `vid_hdr` | `0` | The screen is sent HDR10, where it can be. Taken up at `vid_restart`. |
| `vid_hdr_white` | `203` | How many nits white is. |
| `vid_hdr_peak` | `1000` | The most nits the screen is sent. |

## What is not there

- Only HDR10. Not scRGB, not Dolby Vision, not HLG.
- The colours are an ordinary screen's, sent in the wider ones: nothing is
  drawn in a colour an ordinary screen does not have.
- There is nothing in the menus for it.
- The picture has not been looked at on an HDR screen by whoever wrote it:
  how bright things are over white is by the numbers.

## Tests

`tests/hdr_output_test.c` runs with the unit tests: the curve against the
numbers ST 2084 and BT.2408 give for it, the colours there and back, how
much room over white there is, and a picture made for an ordinary screen
again with red at either end of a point.

`tests/hdr_gpu_test.c` runs the shaders on a Vulkan device, with
`QUIVER_TEST_VULKAN=1`: that up to twice middle grey a screen with headroom
is sent what an ordinary one is, that above it more is sent, the brighter
the more, and never more than the screen has, that a screen with no more
than white is sent the ordinary picture, that a bright colour keeps more of
itself, and that what the last pass sends is what the C has for that light.
