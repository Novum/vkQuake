# Steam Deck playtest profile

Use `+exec steamdeck.cfg` to apply the Deck profile at startup. For the
local HLD project, run the editor's installed executable from the Quiver checkout.

```sh
./build/vkquake -basedir ~/Desktop -game hld \
  +vid_fullscreen 1 +vid_desktopfullscreen 1 +vid_fsaa 0 +exec steamdeck.cfg
```

The profile draws the scene at 512×320 and uses KRU to reconstruct the
Deck's 1280×800 image. The interface uses the display resolution. The
profile enables triple-buffered VSync and Split Radiance Cascades
(`r_radiance 2`). Opaque
draws share the full-light resolve, probes are eight world units apart, and
the god-ray pass takes three steps per ray. On supported Vulkan devices, one
god-ray fragment covers a 2×2 block. These settings trade scene and lighting
detail for frame time. The profile sets `r_lensflare_ghost 0` to remove
the mirrored image of bright objects while keeping the flare sprites and bloom.

F9 playtests inherit the editor's current video, Radiance and post-processing
settings. The editor stops drawing while its playtest is running and the editor
window is unfocused. It continues polling the child and resumes drawing on
return.

## KRU temporal upscaling

Open **Options → Video Options** and set **Upscaler** to **KRU temporal**.
From Native, the menu selects a 40% render resolution, or 512×320 on the
Deck panel. You can then change **Render resolution** to trade image
detail for performance. On supported hardware, choosing KRU from the
menu also disables incompatible MSAA and tent sampling. KRU accumulates
jittered scene samples in display-linear color and sharpens the output
before the HUD is drawn. With the Radiance
receiver active, KRU uses tracked rigid-object motion and discards history
where depth or object motion cannot verify the surface.

KRU needs single-sample depth (`vid_fsaa 0`), `r_tent 0`, and Vulkan
buffer atomics on 64-bit shader integers. When KRU is unavailable for the
current video mode, the game uses the smooth filter. The smooth filter is
also available directly with `r_upscalefilter 1`.

## Measured on Deck OLED

The editor launched a freshly compiled `hld_e1m1` via F9 at 1280×800 on the
active 90 Hz panel. The child inherited live menu settings from the editor.
Each capture ran for about six seconds after a four-second warmup, with KRU,
Split Radiance Cascades and the Deck profile active.

| Playtest sample | Average FPS | 95th-percentile GPU time |
| --- | ---: | ---: |
| Spawn | 90.1 | 9.63 ms |
| Rooftop turn | 90.1 | 11.45 ms |
| Accident route | 90.1 | 10.51 ms |
| Tunnel turn | 90.3 | 10.97 ms |
| Door route | 90.0 | 11.58 ms |
| Lower shaft route | 90.1 | 11.58 ms |
| Walking and turning around Gus | 89.4 | 12.18 ms |
