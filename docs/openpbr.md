# OpenPBR materials

`r_openpbr 1` shades opaque world and model surfaces with the
[OpenPBR Surface](https://academysoftwarefoundation.github.io/OpenPBR/) model
(specification 1.1) on top of Radiance lighting. It defaults to `0`, requires
`r_radiance`, and changing it rebuilds the renderer's pipelines once.

With it on, a surface whose texture has a material file gets that material.
Every other surface keeps the existing Lambert shading, so a map without
material files looks the same as with `r_openpbr 0`.

## Material files

A material is a file named after the texture it belongs to, with the
extension `.openpbr`, `.mtlx`, `.usda`, `.usdc` or `.usd`, found through the
normal game search path and tried in that order, so an `.openpbr` file wins
when several exist for one name. A MaterialX file or USD layer may also be
picked in the editor's material browser; it is named after the file and shown
by the base-colour image inside it.

| Texture | Material file tried, in order |
| --- | --- |
| World texture `wall14_5` on `maps/e1m1.bsp` | `textures/e1m1/wall14_5.openpbr`, `textures/wall14_5.openpbr` |
| Liquid `*lava1` | `textures/<map>/#lava1.openpbr`, `textures/#lava1.openpbr` |
| World texture with a [full name](texture-names.md) `walls/brick_red` on `maps/yard.bsp` | `textures/yard/walls/brick_red.openpbr`, `textures/walls/brick_red.openpbr` (or `.mtlx`, `.usda`, `.usdc`, `.usd`) |
| MD5 / external skin `progs/sponza_00_00` | `progs/sponza_00_00.openpbr` |
| Embedded MDL skin 0 of `progs/ogre.mdl` | `progs/ogre.mdl_0.openpbr` |

Each line is `parameter value`; colours take three numbers, or one for a grey.
`//` starts a comment, and so does `#` at the start of a line. Parameter names
are the OpenPBR ones:

```text
// textures/metal1_2.openpbr
base_metalness 1
specular_roughness 0.35
specular_color 1 0.86 0.6
coat_weight 0.3
normal_map textures/metal1_2_normal
orm_map textures/metal1_2_orm
```

The surface's own texture is the base colour map: `base_color` multiplies it
and therefore defaults to white instead of OpenPBR's 0.8. All other defaults
are OpenPBR's, so an empty file already turns a surface into a dielectric with
`specular_roughness 0.3` and `specular_ior 1.5`.

### MaterialX

A `.mtlx` file is read as MaterialX: the `standard_surface` (as Poly Haven
writes) and `open_pbr_surface` shaders are supported, with constant inputs or
images reached through `tiledimage`, `image`, `normalmap`, nodegraph outputs
and the usual `fileprefix`. Relative file values are resolved beside the
`.mtlx` file. The base-colour image becomes the surface texture, so a
MaterialX material is picked and compiled exactly like the image it is named
after. In the game the surface is drawn with that image itself at its full
size, not with the map's 128-pixel stand-in, whenever a texture's material
file (`textures/<map>/<name>` or `textures/<name>`, any of the kinds above)
names a base colour.

An opacity image makes the material a cutout. Its channel becomes the
picture's alpha, and where any of it is less than half opaque the surface is
drawn as a `{` texture is: alpha-tested, with holes the Radiance lighting
also sees through. Such a picture is kept in memory (halved to at most 2048
pixels a side), because the lighting reads the holes from it. An opacity
image that is opaque everywhere changes nothing. The map editor compiles a
solid static prop with such a material as a `func_detail_fence`
([map editor](map-editor.md)), so it does not cut the floor away under its
holes. Collision follows the same holes as the renderer, `{` textures
included: shots and bodies go through where the surface is cut away and are
stopped where it is drawn ([cutouts](stance.md#cutouts)).

Cutouts, these and `{` textures alike, keep the share of texels that pass the
test in every mip level (coverage-preserving mipmaps), so thin wires stay
whole far away instead of breaking into dots. Up close, where a texture is
magnified, the four texels around each point are blended before the test
whatever `gl_texturemode` says, so a hole's edge is a smooth line rather than
steps the size of a texel. Parallax is not applied to cutouts: their holes
are cut where the surface is, and a height field that falls into the holes
would paint them onto the edges.

Separate roughness and metalness images, as Poly Haven provides, are packed
into the renderer's ORM map at load: green from roughness, blue from
metalness, and a displacement image supplies the alpha for parallax
occlusion. A constant fills the channel that has no image. Each value is read
from the channel the shader picks: the red one, unless an `extract` node, a
`separate` node's output or a USD texture's `r`, `g`, `b` or `a` output names
another, so a packed picture can feed several values. Images may be PNG,
TGA, JPEG or OpenEXR; `.exr` is looked for after the other three, so a PNG
beside an EXR still wins. Scanline OpenEXR files with NONE, RLE, ZIP, ZIPS, PIZ or DWA (DWAA/DWAB)
compression are read, including half and float channels and grey roughness
maps. Tiled, deep and multipart EXRs, and B44/PXR24 compression, are not read
yet and leave a warning. EXR values are linear, so
normal, roughness, metalness and displacement maps keep their stored values;
an EXR used as a base-colour picture is not gamma-converted. A displacement
scale of `0.2` or less is used as the height depth; larger scales use the
default, because MaterialX writes it in world units. Emission images are
read but not sampled yet, and a coat roughness image uses `0.3`
because the renderer has one coat roughness value. Advanced MaterialX nodes
other than simple images, normal maps, displacement and the nodes that pass a
picture on (`convert`, `extract`, `separate2` to `separate4`, `dot`) are
ignored.

### USD

A `.usda` (text) or `.usdc` (binary) USD layer, or a `.usd` file of either
kind, is read for its material; `.usdz` packages are not. The layer's default
prim is used when it is a material, else the material named as the file is,
else the first one under the default prim, else the first one. Both shading
networks USD files carry are read:

- `UsdPreviewSurface` with `UsdUVTexture` readers, as ambientCG and most
  exporters write. Its inputs become OpenPBR ones (`diffuseColor` is
  `base_color`, `metallic` is `base_metalness`, `roughness` is
  `specular_roughness`, `normal`, `opacity`, `ior`, `clearcoat`,
  `clearcoatRoughness`, `displacement`, and `occlusion`, which fills the ORM
  map's red channel). `emissiveColor` is split into a colour and its
  strength. With `useSpecularWorkflow` on, `specularColor` is read and
  `metallic` is not. Inputs a file leaves out take UsdPreviewSurface's
  defaults: a `0.18` grey, roughness `0.5`, IOR `1.5`.
- MaterialX nodes inside the layer (`ND_open_pbr_surface_surfaceshader`,
  `ND_standard_surface_surfaceshader`, `ND_image_color4` and the like), as
  Blender writes with **MaterialX Network** ticked in its USD export. These
  are read as a `.mtlx` file's are, through node graph outputs and interface
  inputs, and the material's `outputs:mtlx:displacement` gives the height
  map. A material with both networks is read from its MaterialX one.

Texture paths are relative to the layer's folder, as USD defines them, even
when they start with `textures/`. Composition (references, payloads,
sublayers, variants) is not followed: the material and its textures must be
in the one layer. `tests/usd_material_test.c` reads ambientCG's Fence008A and
a Blender export in both formats.

The engine carries one material itself: `textures/stone1.openpbr`, for the
placeholder stone bricks that new editor maps are built from, with a normal
map for the bevelled bricks and an occlusion and roughness map. It is packed
into the executable, so a new map shows OpenPBR shading as soon as
`r_openpbr 1` is set. Any world texture named `stone1` gets it; a mod's own
`textures/stone1.openpbr` takes precedence. `Misc/make_editor_wad.py`
generates it together with the texture.

Maps are optional and named without extension:

- `normal_map`: tangent-space normals (`geometry_normal`), OpenGL convention.
  `normal_directx 1` reads a map with the green channel pointing down;
  `normal_scale` scales its tilt. Tangents come from screen derivatives, so
  no model needs tangent data.
- `orm_map`: the glTF packing. Green multiplies `specular_roughness`, blue
  multiplies `base_metalness`, red is ambient occlusion applied to indirect
  light with `occlusion_strength` (default 1).
- `height_map`: a displacement/height picture for parallax occlusion. Its
  red channel becomes the alpha of the packed ORM map, so it needs no extra
  texture binding. White is the top of the surface and black the deepest
  part, as displacement maps are made; the parallax march goes down from the
  top, so ridges stand out and grooves sink. `height_scale` is the displacement in repeats of the
  picture (default `0.05`, up to `0.5`). When a material has no normal map
  but does have a height field, the height slope tilts the shading normal.
  The same height field
  self-shadows each direct light: a light ray that meets a taller part of
  the surface first leaves the point in shadow. The shadow is one scalar: it darkens
  direct light, while the room's Radiance still fills the crease.
  `r_openpbr_parallax_shadow_radiance` (default `0.5`) controls how much
  extra ambient/probe light reaches the shadowed part. `r_openpbr_parallax`
  turns the effect off, and `r_openpbr_parallax_steps` (default `16`) sets
  the march length; all can change while the game runs. The march samples
  the height field through its mip chain and interpolates the crossing
  instead of snapping to a whole step, and the offset fades out when the
  field is under-sampled at distance or a grazing angle, so the steps cannot
  show as broad bands. The self-shadow uses the same filtered field and a
  soft penetration edge rather than a hard on/off test.

The Blender MD5 exporter (`Tools/blender`, version 0.6) writes these files
from a Principled BSDF: the `.openpbr` parameters next to each skin, the
normal map, and roughness and metalness packed into an `orm_map`.

## What is rendered

| OpenPBR | Here |
| --- | --- |
| Base diffuse, `base_diffuse_roughness` | Energy-preserving Oren-Nayar |
| Dielectric specular, `specular_*` | Anisotropic GGX with exact dielectric Fresnel and multiple-scattering compensation |
| Metal, `base_metalness` | Same lobe with F82-tint Fresnel: `base_color` at normal incidence, `specular_color` near grazing |
| Coat | Second GGX lobe on the unperturbed normal; `coat_color`, `coat_darkening` and the roughening of the base below it |
| Fuzz | Zeltner sheen lobe |
| Thin film | Belcour-Barla Airy reflectance on the base specular lobes |
| Emission | Added unshadowed, attenuated by the coat |
| Subsurface, `subsurface_weight`, `subsurface_color`, `subsurface_radius` and its scale, `subsurface_scatter_anisotropy` | Diffuse light that scatters below the surface: it bleeds past the terminator, and half of it leaves the far side; see below |
| Transmission, `transmission_weight`, `transmission_color` and `transmission_scatter_anisotropy` | A thin sheet that scatters what enters it; see below |
| Parallax occlusion and self-shadowing | Height in the packed ORM alpha, `height_scale` and `r_openpbr_parallax_steps`; the same field shadows each direct light |
| Dispersion, transmission depth and `transmission_scatter`, `geometry_opacity`, `geometry_thin_walled` | Parsed, not rendered |

Layers combine by albedo scaling at the view direction, as in the MaterialX
reference graph. `tests/openpbr_furnace_gpu_test.c` integrates the lobes over
the hemisphere: white materials return what they receive within a few percent,
and no tested material returns more.

### Subsurface

`subsurface_weight` is the share of a surface's dielectric base whose diffuse
light goes below the surface, scatters there and comes out again. It is drawn
as two things:

- **A softened terminator.** That share of the diffuse takes a cosine widened
  by the scatter, so its light fades out past the geometric terminator instead
  of ending at it. The widened lobe reflects exactly its albedo over the lit
  hemisphere, so the softening costs no energy and an ordinary surface is
  unchanged.
- **Light out of the far side.** Half of what scatters crosses and leaves the
  far side, and the front gives that share up colour by colour. Light from
  behind a thin model therefore comes out of the near side: a hand in front of
  a lamp glows along its edge. The share is also what light crosses in the
  receivers' shadows, so a backlit hand lays warm light on the wall. The
  surface's own texture colours the glow, as it colours what crosses a sheet:
  a flat colour laid over the picture washed it out. The share the front gives
  up is scaled by how much of the far side light can cross — most at a grazing
  angle, where the path through a solid is short — so a solid surface glows at
  its rim and keeps its texture in the middle rather than lifting evenly. Only
  a `geometry_thin_walled` surface is lit on both sides by the receivers; a
  solid shell lit on both sides would simply be lit twice, so its glow comes
  from the ambient fill alone.

`subsurface_color` is the colour of what scatters, `subsurface_radius` scales
how far it travels, and `subsurface_radius_scale` is that distance per colour.
The defaults, `1` and `1 0.5 0.25`, give red the longest path and blue the
shortest, as skin has: backlit skin glows red at its edges.
`subsurface_scatter_anisotropy` (default `0`) makes the scatter forward-peaked,
which softens the terminator further: `1` is the softest, `-1` the hardest.

What is approximate:

- There is no volume: a surface is a sheet whatever the object's thickness, so
  a thick limb glows across as readily as a thin one.
- The radius gives the glow its colour and the terminator its width; it is not
  yet a distance that light is attenuated over, and nothing is diffused across
  the surface from one point to another.
- Like transmission, the far side's ambient light is taken to equal the near
  side's.

### Transmission

`transmission_weight` is the share of a surface's dielectric base that is a
thin sheet scattering what enters it, and not an opaque base. What a sheet
scatters leaves it on both sides, in `transmission_color` times the surface's
own texture: half out of the side the light came in at, as diffuse reflection,
and half out of the far side. Three things follow:

- **The surface is lit from behind.** Light arriving on its far side comes out
  of the near side. A curtain with the sun behind it glows in its own pattern.
- **Shadow rays cross it.** Light that passes through is coloured the same
  way instead of being blocked, so a red curtain lays red light on the floor.
  Each sheet crossed colours the light again; a brush counts once, where the
  ray enters it. A sun ray gives up after eight sheets.
- **Probe bounce light** sees the surface reflect only what it does not let
  through.

`transmission_scatter_anisotropy` moves the split between the two sides:

| Value | What the sheet does with the light on it |
| --- | --- |
| `0`, the default | Half comes back and half crosses: cloth, paper, a leaf |
| `1` | All of it crosses, and the lit side shows only its highlight: a liquid, glass |
| `-1` | All of it comes back: opaque, in `transmission_color` |

So a curtain exported with `transmission_weight 1` keeps its colour where it
is lit from in front, at half of what it would have opaque, and glows as
much where it is lit from behind. With a white `transmission_color`, which is
the default, the sheet's colour is the texture's.

Every transmissive surface is taken for such a sheet: nothing is refracted
and nothing behind the surface shows through it, whatever
`specular_roughness` says. `geometry_thin_walled` is not consulted. Glass you
can see through still needs a blended surface.

Where the material's map makes it a metal, nothing crosses and nothing is
scattered: embroidery in gold thread on a curtain is lit as gold from in front
and is dark from behind.

What is approximate:

- The far side's ambient light is taken to equal the near side's.
- A receiver holds one sum for both sides. The material shader gives each side
  the share its unshadowed sum has, which is exact where one light dominates.
- The glow needs the surface to be a model (alias, MD3 or MD5). A brush face of
  a transmissive material colours shadow rays and gives up its diffuse share,
  but is lit on its front only.
- In the ray-traced scene a material is a colour, not its maps. With an
  `orm_map` the surface is taken for a dielectric there; without one,
  `base_metalness` scales what crosses it. What a sheet scatters back is
  counted there by how bright `transmission_color` is, not by its colour.
- A blended surface keeps the legacy shading.

Changing whether a material transmits at all (from or to weight 0, or its
subsurface weight from or to 0) rebuilds the lighting scene, a short hitch;
changing its amount or colour does not.

### Lighting approximations

Radiance hands the forward pass shadowed direct irradiance summed over all
lights, and indirect irradiance from the probes. Neither keeps directions, so:

- The material shader repeats the light loop of the receiver's light-grid cell
  without shadow rays, and weighs each light's direction, its diffuse response
  and its highlight by its share of that sum. The receivers hand it a light
  record (`Shaders/radiance_light_record.glsl`): up to six lights and how much
  of each gets through, and one visibility for the lights it does not name. A
  light the record names counts with its own visibility, every other light
  with that one. Before records every light got the ratio of the shadowed sum
  to the unshadowed one, and a light behind a wall still steered the response:
  in hld_e1m1 ceiling panels in the next room, about 45 times as bright as the
  lamp lighting a corrugated wall, took nearly all of the weight below their
  own plane and none above it, and the wall changed in one line there. One
  shared visibility is right only when the lights it covers are all lit or all
  blocked, so a receiver names the lights that leave the rest that way, as far
  as six can: in the same room, naming the six brightest left the lamp among
  more panels wherever six panels outshone it, and the edge of its pool turned
  into a line. The shared visibility is the receivers' own, not what the
  shadowed sum leaves once the named lights have taken theirs: the material
  evaluates lights at the pixel and the receivers a little away, so past the
  edge of the spot's cone the pixel found no spot while the sum still held
  some of its light, and given to the unnamed lights that let the panels steer
  a band along the edge. Without a record, or where the receivers had no
  unnamed light, it is that leftover share. A light the record does not name
  and that is hidden while others are visible still contributes a dimmed
  highlight. The shared visibility is one number for all three colours: taken
  per colour, lights of different colours gave each colour its own share, and
  a shaded side turned red or yellow under a highlight raised by
  `r_openpbr_emissive_reflection` and `r_openpbr_specular_gain`.
- The diffuse lobe rescales the shadowed sum, so soft shadows, reduced
  resolution and the receiver filter apply to it as before.
- Indirect light has no reflection data. The specular lobes respond to it as
  to uniform light of the same irradiance; `r_openpbr_ambient_specular`
  (default 1) scales that response. A mirror therefore shows a flat tint, not
  the room.
- Emissive rectangles cast their highlight from the point where the mirror
  direction meets them. Whether an emitter reaches a surface at all is
  decided by its whole rectangle: some of it must be more than 0.125 units in
  front of the surface's plane. Its closest point used to decide, and under a
  ceiling panel that meets a wall at its edge that point lies on the wall's
  own plane: the sign of the test was rounding, and through those two gains
  the wall showed speckle. Such a wall now shows the panel's highlight
  everywhere. Its diffuse light is taken over the whole rectangle too, as the
  receivers take it (see `RC_EmissiveCosine` in radiance-status), and comes
  from where the rectangle is on average, so a normal map and the height
  shadow see the panel where it is. While the closest point gave such a wall
  almost none of the panel's light, the highlight took its visibility from
  the other lights alone, and just under the ceiling, where farther panels
  are hidden, it was dimmed in soft patches.
- Probe bounce light still treats every hit surface as diffuse with its
  texture colour (less what a transmissive material lets through).

## Materials that give light

With Radiance on, a material's `emission_color` times `emission_luminance`
lights the room, as a texture's fullbright picture does: the face becomes an
area light, and rays that meet it carry its light. A texture's fullbright
picture (`_glow`, `_luma`, or Quake's bright palette colours) wins over the
material's emission, so existing textures light as they did. With
`r_openpbr 0` a material gives no light, as it then shows none.
`r_radiance_emissive_gain` scales both. An emission image is not read: the
material then gives none of its own, and a fullbright picture beside the
texture is what lights.

`emission_luminance 1` with white `emission_color` is as bright as a white
fullbright picture. How strongly an area light lights goes by its brightness
times its size, so a small face needs a higher luminance than a large one
for the same light.

That strength is bounded: past about 1024 square units at luminance 1 a
larger face lights no more strongly. A face the map gives a multiple of its material's light
(the map editor's **Emission**, [texture-names.md](texture-names.md)) gives
that many times its light past the bound too, so a multiple tells on a face
of any size. The face is drawn with a copy of its material whose
`emission_luminance` is multiplied, and its lens flare takes the multiple. A
face lit by a fullbright picture lights the room that many times more, but
the picture itself is drawn as it is.

Blended surfaces (water, glass, alpha entities under OIT) keep the legacy
shading, as do liquids.

## For sound

`acoustic <word>` in a material file says what the surface is made of for
sound, where the engine is built with Steam Audio: `brick`, `rock`, `wood`,
`metal`, `cloth` and the rest. It is no part of OpenPBR and does nothing to
how the surface looks. See [Steam Audio](steam-audio.md).

## Console

```text
r_openpbr 1
r_openpbr_default_specular 1     // give every surface without a file a specular lobe
r_openpbr_default_roughness 0.4
openpbr_list [material]          // loaded files; with a name, its parameters
openpbr_set <material|default> <parameter> <value...>   // live edit, not saved
openpbr_reload                   // re-read all files, pick up new ones
r_openpbr_parallax 1             // use height maps for parallax occlusion
r_openpbr_parallax_steps 16      // ray-march steps; more is smoother
r_openpbr_parallax_shadow_radiance 0.5 // Radiance filling a height crease
```

`openpbr_set` accepts the end of a material path (`openpbr_set metal1_2
coat_weight 1`) when that is unambiguous. `openpbr_reload` picks up files
added while the game runs.

## Cost and structure

The OpenPBR code lives in separate shader variants (`*_pbr.frag`), so
`r_openpbr 0` runs the same shaders as before. With it on, each opaque draw
binds one more descriptor set (a 256-byte uniform record and two maps) after
the sets of its pipeline layout, and a pixel of an OpenPBR material runs one
unshadowed pass over the lights of its grid cell. Pixels of legacy surfaces
branch around it.

- `Shaders/openpbr.glsl`: the reflection model, no resources.
- `Shaders/openpbr_surface.glsl`: material block, maps and the light loop.
- `Quake/openpbr_material.c`: parameters, file format, record layout.
- `Quake/openpbr.c`: files, textures and descriptor sets.
