# Game controls

The engine's own defaults, from `Misc/vq_pak/default.cfg`. A player's saved
bindings take their place; **Options > Controls** or `bind` changes them, and
`exec default.cfg` in the console puts these back (along with the default
volume, sensitivity and view size).

| Key | Does |
| --- | --- |
| `E` `S` `D` `F` | Forward, left, back, right |
| Arrow keys | Forward, back, turn left and right |
| `Space` | Jump, and swim up |
| `C` | Swim down |
| `Shift` | Run, while there is wind to |
| `Ctrl` | Crouch |
| Right mouse button | Lean: held, the mouse leans the player and does not turn the view |
| Left mouse button | Attack. The Glock fires once per pull |
| `Q` | Reload the Glock. The spare with the most rounds, and only if it has more than the one in the gun. A chambered round stays. An empty magazine is discarded |
| `R` | Use (`+use`) |
| `B` | Flashlight on and off |
| `1` to `8`, mouse wheel | Nothing. The Glock stays out while any round is left, in the gun or in a magazine. The baton comes out only when nothing is left |
| `Y` | Chat |
| `Tab` | The [map](automap.md) and the scores; the scores alone in deathmatch |

Walking, running, crouching and leaning are in [stance](stance.md).

Movement is on `E` `S` `D` `F` so that `A` and `W` on one side of the hand
and `T` `G` on the other are free. `Q` reloads. `R` is use.

`+use` is the use key, bound to `R`. A game may bind another in its own
settings, as EVERYLOVE gives it `E` (see [dialogue](dialogue.md#the-prototype)).
Game code reads it as the player's `button1`, beside `button0` for attack and
`button2` for jump. Quake's own game code never reads that field, and some
old game code keeps other things in it: `sv_use_button 0` leaves the field
alone for those.

## Flashlight

`flashlight` turns on and off a spotlight that looks where the player looks.
It is a dynamic light like any other, so it lights and casts shadows in
both renderers. It is held a little to the right of the eye and below it:
a light exactly at the eye hides every shadow it makes.

It goes with the view as the view is drawn: with its bob, its breathing and
its shift of weight from foot to foot (see [view motion](view-motion.md)),
and with the classic bob when that is on instead. Being in a hand, the beam
goes a little further than the view does. It dips half a degree for each
unit the body dips at a footfall and leans a degree and a half for each
unit the weight shifts, in step with the view's own bob. And it wavers: a
slow drift of the beam, made of waves that never fall into step, so that it
is not the same twice. Neither changes where the player aims.

The beam is not lit evenly, as no torch's is. It has a bright middle, the
hotspot; a ring round that, the corona, where the reflector's light thins
out; and a wide dim spill, the light that leaves the bulb without meeting
the reflector. Each has its own tint: the middle near white, the corona
warm, the spill cool. It is made of three spotlights in one place, widest
first, each lighting all within its edge, so the middle has all three and
is as bright as `cl_flashlight_intensity`. All three cast shadows.

| Setting | Default | Meaning |
| --- | --- | --- |
| `cl_flashlight` | 0 | Whether it is on; what the command switches |
| `cl_flashlight_radius` | 1024 | How far it reaches, in units |
| `cl_flashlight_cone` | 30 | From the middle of the beam to its edge, in degrees |
| `cl_flashlight_hotspot` | 6 | From the middle of the beam to the edge of the hotspot, in degrees; 0 for none |
| `cl_flashlight_corona` | 13 | And to the edge of the corona; 0 for none. With neither, the beam is one cone lit evenly |
| `cl_flashlight_spill` | 0.2 | How bright the spill is, as a share of the middle |
| `cl_flashlight_corona_light` | 0.5 | How bright the corona is, as a share of the middle |
| `cl_flashlight_intensity` | 10 | Its brightness, on the scale of a `dynamiclight` entity's |
| `cl_flashlight_bob` | 1 | How much the hand swings the beam with each step, 0 to 4; 0 keeps it rigid with the view |
| `cl_flashlight_waver` | 0.75 | How far the beam drifts from an unsteady hand, in degrees, 0 to 5; 0 holds it still |
| `cl_flashlight_battery` | 45 | Seconds of light a full battery is good for; 0 for a battery that never runs down |
| `cl_flashlight_recharge` | 8 | Seconds off that fill an empty battery |

The battery runs down while the light is on and fills while it is off. With
a fifth of it left the light dims and gutters. Flat, the light goes out, and
will not come on again until the battery is a tenth full. It is used with a
weapon in the hand, not in place of one.
