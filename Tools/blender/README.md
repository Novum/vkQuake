# Quiver / vkQuake MD5 importer and exporter

A Blender 4.2+ importer and exporter for vkQuake's Quake rerelease variant of MD5 version 10. Version 0.7 adds the importer: meshes, skeletons, weights, normals, skins, OpenPBR materials and animations come back into Blender, so a model can be exported, edited and exported again. The exporter writes meshes with their materials as authored: source textures with the mesh's own UVs, which may repeat outside the 0–1 tile, plus an OpenPBR material file and its normal and roughness/metalness maps for `r_openpbr`. Material baking onto generated UVs remains as a legacy option for procedural materials. Rest skeletons and skin weights are optional; exporting animation clips is a later step.

## Install

Build the extension archive from the repository root:

```sh
python3 Tools/blender/package_addon.py
```

In Blender, open **Edit → Preferences → Add-ons**, use the dropdown menu's **Install from Disk**, and select `/tmp/quiver-md5-exporter.zip`. Enable **Quiver / vkQuake MD5** if necessary. The extension archive contains `blender_manifest.toml` and the add-on's Python files at its root.

For traditional add-on installation, build a ZIP containing the `io_export_quiver_md5/` package:

```sh
python3 Tools/blender/package_addon.py --legacy --output /tmp/quiver-md5-exporter-legacy.zip
```

Install that archive through the same **Install from Disk** command. Use either installation, not both. Packaging uses Python's standard library and does not require Blender.

## Export a model

1. Model your mesh and assign materials. If you have existing texture UVs, set the intended map as the render UV map (camera icon). The exporter can generate separate bake UVs without editing this source map.
2. Use a **Principled BSDF** material with image textures or constant colors. Procedural color networks have no source image; export those with **Material Baking → Procedural Only (Legacy)**.
3. Select the mesh objects to include.
4. Choose **File → Export → Quiver / vkQuake MD5**.
5. Set **Game Model Directory** to the model's eventual directory inside your Quake game directory, for example `progs` or `progs/props`.
6. Export into that directory, or copy all resulting files there together.

For a model exported as `crate.md5mesh` with texture prefix `progs/props`, a single surface produces files like:

```text
my_mod/
└── progs/
    └── props/
        ├── crate.md5mesh
        ├── crate.md5anim
        └── <surface-stem>_00_00.png
```

Each MD5 mesh surface's `shader` contains `progs/props/<surface-stem>`. Textures are written beside the exported mesh; the prefix changes the in-game reference, not the disk export location. Therefore the prefix must match where you install the files. A material's shader-name override supplies a filename stem only; leave out directories, extensions, and `_00_00` suffixes.

The companion `.md5anim` contains one bind frame and must be installed with the mesh even for a static prop. There are no animation clips in this version. Use frame `0` for static models.

The exporter also keeps a hidden `.crate.md5mesh.quiver.json` ownership file beside the bundle. Keep it in your working export directory: subsequent exports use it to remove obsolete generated PNG skins and fullbrights, including after changing texture stems. Unrelated images are preserved. Texture stems must be unique across exported models in the same directory; ownership conflicts are reported before writing. This file is not needed by the engine and does not need to ship with the model. Output files are staged first, and existing files are restored if publishing fails.

## Import a model

Choose **File → Import → Quiver / vkQuake MD5**, or drop an `.md5mesh` file on the 3D viewport or outliner. Use the **Scale** and **Blender Forward** the model was exported with: the importer undoes exactly what the exporter did with them, so importing and exporting again with the same settings gives back the same triangles, UVs, normals, weights, joints and texture names.

- **Objects and materials:** the exporter writes `// Surface: Object:Material` before each mesh, and the importer rebuilds those objects with their materials in slots. Files from other tools have no such comments: their meshes become one object with a material per shader.
- **Vertices:** MD5 splits a vertex wherever its UV or normal differs. **Join Split Vertices** (on by default) joins corners with the same position and weights back into one vertex; UVs and normals stay per corner, so seams and hard edges are kept. A triangle that would then lie on another, such as the back of a two-sided card, keeps vertices of its own. Vertices no triangle uses are left out, as the engine does not draw them.
- **Normals:** a file's `numnormals` block becomes custom normals. Without one, faces are smooth-shaded.
- **Skeleton:** the joints become an armature in its rest pose, each mesh parented to it with an Armature modifier and a vertex group per joint, so it exports again with **Export Armature Bind Pose**. Bone lengths are made up (the format has none). **Skeleton → Automatic** leaves out the armature of a static model, one joint and no animation, which is what the exporter writes for props.
- **Animation:** the `.md5anim` beside the mesh becomes an action on the armature, keyed linearly at every frame. File frame N is Blender frame N, the number QuakeC uses. **Set Scene Frames** sets the scene's frame range and frame rate to the animation's. The exporter's one-frame bind pose is recognised and not imported. Joints are matched by name, and joints the animation leaves out follow their parent, as in the engine.
- **Skins:** for each shader the importer looks where the engine looks: beside the model, then under each folder above it, directly and in `progs/` and `textures/`, for `<shader>_<skin>_00` as PNG, TGA, JPEG or EXR. Skin 0 is wired into the Principled BSDF's Base Color, its alpha into Alpha where the image has clear texels, and a `_glow` or `_luma` fullbright into Emission. With more than one skin the material's **Quiver MD5 Skins** list is filled. A shader that names an image file itself, as many non-Quake tools write, is the fallback.
- **OpenPBR:** a `<shader>_00_00.openpbr` file sets the Principled BSDF's metalness, roughness, IOR, specular, coat, sheen, thin film, subsurface and transmission, Casts Shadow, and the normal and roughness/metalness maps. Settings Blender has no input for are listed in a warning.
- **Texture Stem:** a shader whose name the exporter would not make itself, such as the rerelease's `progs/player`, is kept as the material's **Texture Stem**, so the exported skins keep their names.

## Skins and fullbright textures

By default, the exporter copies Principled base-color images and emission images, and converts constant colors to flat-color skins. Nothing is baked: the surface keeps the UVs its textures were authored for, including coordinates below zero and above one. PNGs support packed and generated source images. Principled Alpha determines diffuse coverage independently of Base Color's alpha channel.

These node setups are resolved without baking:

- A **Mix (Multiply)** of the base-color image with a constant color, as glTF imports create for the base color factor. The factor is multiplied into the exported skin.
- **Alpha** from the base-color image's alpha, directly or through glTF's mask nodes (`1 - (alpha < cutoff)`, Greater Than, Round). A mask is written as binary alpha.
- A **Mapping** node (Point type, constant scale, location and Z rotation) in front of the textures. Its transform is applied to the exported UVs.
- A **UV Map** node naming another UV map. The surface is exported with that map.

All textures of one material must share the same UV map and Mapping. A material with **Casts Shadow** turned off is written with `casts_shadow 0` in its `.openpbr` file: Quiver's lighting then lets light pass it, which is what a decal lying on a wall needs. A material with **Leave Out of Export** set (Material properties > Quiver MD5 Skins) has none of its faces written: the engine turns every glowing surface into a light source, which is wrong for painted effect cards such as light shafts. The glow carries the surface's opacity in its alpha, which the engine's lighting weighs emission by, so the clear part of a card does not shine. An emission image may be multiplied by a constant colour, and a constant Emission Strength is folded into the glow, which as an 8-bit image is cut off at white. Emission Strength may also be one channel of an image (directly or through Separate Color) on those same UVs: an emission mask, multiplied into the glow texel by texel. Procedural colors, other projections and any other linked emission strength have no source image and are refused with **Material Baking → Off**.

For explicit control, use the material's **Quiver MD5 Skins** panel. Add skins in index order, starting with skin `0`, and assign their diffuse and optional fullbright images. An explicit list overrides automatic material-node discovery. Every exported surface must have the same number of skins, with no gaps, so QuakeC's `self.skin` selects a consistent variant across the model.

A mesh can use several material slots. Each used slot exports as a separate surface, and temporary bake materials preserve every face's original slot assignment, including meshes with unused slots.

vkQuake loads textures using these names:

| Purpose | Filename |
| --- | --- |
| Skin 0 | `<surface-stem>_00_00.png` |
| Skin 1 | `<surface-stem>_01_00.png` |
| Skin 2 | `<surface-stem>_02_00.png` |
| Skin 0 fullbright | `<surface-stem>_00_00_glow.png` |

The first number selects the skin; the second is the texture-animation frame and is `00` in this exporter. MD5 does not use MD3-style `.skin` mapping files. Fullbright images are separate glow masks, not PBR emission shaders. If texture copying is disabled, supply the correctly named textures yourself.

## OpenPBR materials

With **Export OpenPBR Materials** (default on), each surface with a Principled BSDF also gets the files vkQuake's `r_openpbr 1` reads (see `docs/openpbr.md`):

| Purpose | Filename |
| --- | --- |
| Material parameters | `<surface-stem>_00_00.openpbr` (one per skin) |
| Tangent-space normal map | `<surface-stem>_00_00_normal.png` |
| Roughness (green) and metalness (blue) | `<surface-stem>_00_00_orm.png` |

| Principled BSDF | OpenPBR |
| --- | --- |
| Metallic, Roughness, IOR | `base_metalness`, `specular_roughness`, `specular_ior` |
| Specular IOR Level × 2, Specular Tint | `specular_weight`, `specular_color` |
| Anisotropic, Diffuse Roughness | `specular_roughness_anisotropy`, `base_diffuse_roughness` |
| Coat Weight, Roughness, IOR, Tint | `coat_weight`, `coat_roughness`, `coat_ior`, `coat_color` |
| Sheen Weight, Roughness, Tint | `fuzz_weight`, `fuzz_roughness`, `fuzz_color` |
| Thin Film Thickness (nm), IOR | `thin_film_weight 1`, `thin_film_thickness` (µm), `thin_film_ior` |
| Subsurface Weight, Transmission Weight | `subsurface_weight`, `transmission_weight` |

Roughness and Metallic may each be a constant or one channel of an image (directly or through Separate Color); the exporter packs them into the `_orm.png` map. Normal must come from a tangent-space **Normal Map** node; its Strength becomes `normal_scale`. Maps must use the same UVs as the base color. Any other linked input exports its unlinked value and is named in a warning. Base Color and Emission are not repeated in the material: they are the skin and its fullbright image. A baked surface gets the constants only, because its generated UVs do not fit the source maps.

### MaterialX

With **Export MaterialX** (default on, under Export OpenPBR Materials), each `.openpbr` file also gets a MaterialX 1.39 document beside it, `<surface-stem>_<skin>_00.mtlx`, for tools other than the engine: MaterialX viewers, USD, renderers that read MaterialX. The engine reads only the `.openpbr`. Each document is one `surfacematerial` with an `open_pbr_surface` made of the same values, reading the bundle's own files by name, so it works from the folder it is in:

- the skin is `base_color` (sRGB), its alpha `geometry_opacity` where the material's Alpha comes from the image; a plain-coloured skin is a constant colour;
- the fullbright is `emission_color` at `emission_luminance` 1, as Blender's own MaterialX export writes Emission Strength 1;
- the normal map goes through a `normalmap` node with `normal_scale` as its scale into `geometry_normal`;
- the `_orm.png` map's green and blue give `specular_roughness` and `base_metalness` where the material mapped them.

`materialx.py` writes the documents without Blender or the MaterialX library. The export test loads each document with the MaterialX library that comes with Blender, validates it against MaterialX's own definitions and generates a GLSL shader from it. Turning the option off removes `.mtlx` files an earlier export wrote.

## Material baking (legacy)

Baking flattens a material onto a generated UV layout inside the 0–1 tile. It discards the authored UVs and texel density, so it is off by default and is being phased out; use it only for materials without a source image. The export dialog's **Material Baking** controls offer:

- **Off** (default): export source images and constant colors with the mesh's own UVs, with a clear error when a channel has no source image.
- **Procedural Only (Legacy)**: as Off, but bake the materials that would otherwise be refused.
- **Always Bake (Legacy)**: bake every node material without an explicit MD5 skin list, including directly usable textures.

**Bake Margin** pads UV islands (default 8 pixels, limited to half a small texture), and **Bake Samples** controls Cycles sampling (default 16). Each material slot on each object gets its own texture rather than sharing the entire object's texture space. Enable **Export PNG Skins** for baking. Cycles must be available; baking uses the CPU independently of your configured GPU renderer.

**Bake UVs → Automatic** (default) reuses an existing valid bake layout. Otherwise it unwraps only the material's faces on a temporary copy. If Smart Project still overlaps, it tries separate-face Lightmap packing and a disjoint face atlas as a final fallback. Every resulting layout is validated. The baked MD5 surface uses those new UVs, while material inputs continue sampling the original render UVs. This preserves repeating textures and Mapping nodes. **Use Existing** keeps strict validation and requires a non-overlapping layout inside 0–1. Larger textures improve detail; non-overlapping UVs are still required at any resolution.

Baking exports unlit Base Color, Alpha coverage, and Emission Color multiplied by Emission Strength. It excludes scene lighting, shadows, metallic reflections, and the display view transform, allowing vkQuake to light the model. Nonzero emission becomes an additive `_glow.png` texture; HDR emission above the PNG range is clamped. A direct Emission surface exports black diffuse plus emission in the glow map. Upstream color nodes and color-output groups are supported; final Mix/Add shader closures and shader-output groups are not converted to a Quake material. Identity-dependent Object Info Random inputs are rejected. Apply modifiers that generate or reassign materials before baking.

Procedural materials using Generated/Object coordinates can be baked even without an existing UV map. Materials that read UV coordinates still need their source map, and explicit MD5 skin-image lists require an existing UV map. Automatic generation affects only baked surfaces; directly copied skins retain their authored UVs. The generated layout is evaluated through the modifier stack; if a modifier duplicates UVs or changes topology incompatibly, apply that modifier on a working copy before exporting.

Baking keeps the full object's coordinate space and modifier evaluation so Generated/Object textures remain aligned. Temporary scenes, objects, materials, and images are removed after export or failure; your render settings, node trees, selection, poses, source UVs, and source images are preserved.

## Automatic texture sizing

**Bake Size → From Surface Area** (default) gives each baked surface a square power-of-two size that holds **Texel Density**, in pixels per game unit, steady across the model. A surface is one material slot on one object.

```text
size = density × √(world area ÷ UV coverage)
```

- **World area** is the surface's triangle area in game units², after object transforms and the export **Scale**. Size therefore follows the model's in-game size, not its size in Blender.
- **UV coverage** is the fraction of the 0–1 tile the surface's bake layout fills. Pixels outside the islands are wasted, so a layout filling a quarter of the tile needs twice the size.
- The result rounds to the nearest power of two, which keeps density within a factor of √2 of the target for existing UV layouts, then is held between **Min Size** (default 64) and **Max Size** (default 2048). Surfaces stopped by Max Size fall below the target; the export reports how many.

The default density of 4 means a 64-unit crate side gets about 256 pixels. Quake's own textures are about 1 pixel per unit.

Existing UV layouts are measured directly. A generated layout's coverage depends on its size, because island margins are a fixed number of pixels, so the exporter projects candidate sizes and measures them, and picks the smallest that reaches the target. This costs a few extra projections on the first export of a surface; the measurements are stored, so later exports and material edits skip them. Measured coverage ranges from over 90% on a cube to under 5% on dense surfaces, which is why no single estimate works. Coverage can jump between sizes, so a generated layout can land above the √2 band: on Sponza at density 4, surfaces under Max Size came out between 3.9 and 9.4. Dense surfaces with many small islands spend most of their tile on margins; a lower **Bake Margin** or hand-made UVs give them far more detail per pixel.

To set sizes by hand, choose **Bake Size → Fixed** and use **Bake Resolution** for every surface, or set **Bake Size Override** in a material's **Quiver MD5 Skins** panel. The override beats both modes and can be any size from 32 to 4096. Zero means no override.

## Bake cache

Each finished bake is stored and reused until something that affects it changes, so re-exporting an unchanged model does no Cycles work. The cache survives restarts and is shared between projects and export directories.

A bake's key covers:

- The surface's mesh data: positions, topology, UV maps, and color and other attributes.
- The material channels that are baked: every node reachable from Base Color, Alpha, and Emission, including node groups, color ramps, curves, and the pixels of each image.
- Bake size, margin, samples, UV mode, and destination UV map.
- Modifiers, Blender's version, and the exporter's baking code.
- Where the material reads them: the object's transform and properties, the whole mesh, or the animation frame.

Only what can affect the pixels counts, which means:

- Editing one material slot's faces or nodes rebakes that slot only, unless its material reads data from outside those faces. Generated coordinates follow the mesh bounds, and nodes such as Geometry or Ambient Occlusion also read neighboring faces, so those rebake with any edit to the object. Node types the exporter does not recognize are treated the same way.
- Moving an object, renaming things, rearranging nodes, adding unconnected nodes, and changing Roughness or Metallic do not rebake.
- Surfaces with identical inputs bake once per export, and their PNGs are shared. Copies of an object placed around a scene count as identical unless their material reads world position. Different scales still share a bake if they round to the same size.
- Changing **Texel Density** rebakes only the surfaces whose size changes.

Every lookup checks each stored file's size and digest. A damaged entry is deleted, rebaked, and reported in the export warnings. A cached export writes byte-identical PNGs and mesh files. If the cache can't be written, the export still succeeds with a warning. Image sequences, movies, and UDIM tiles can't be fingerprinted reliably, so surfaces using them bake on every export; identical ones still share within that export.

**Force Rebake** ignores stored bakes for one export and replaces them; it resets itself afterward. **Clear Bake Cache** deletes all stored bakes. **Bake Cache** chooses another directory; the default is `~/.cache/quiver_md5/bakes` on Linux, `~/Library/Caches/quiver_md5/bakes` on macOS, and `%LOCALAPPDATA%\quiver_md5\bakes` on Windows. The least recently used entries are deleted once the cache passes 4 GiB.

After each export, the status bar shows how many surfaces were baked, cached, and shared, plus the size range. The system console lists each surface's size and status.

## Geometry, transforms, and optional rigging

- **Default static export:** exports the current evaluated mesh, including its current posed shape when modifiers are enabled, and binds it to a generated root joint. This is suitable for props and baked poses.
- **Selection:** exports selected mesh objects by default; disable selection filtering to include meshes in the current view layer. Export from Object Mode.
- **Modifiers:** enabled by default. Triangulation and UV seam splitting happen during export without changing the source mesh.
- **Cleanup:** zero-area faces are removed from temporary mesh copies before baking and export. The saved mesh stays unchanged, and the export report gives the number removed. Large surfaces are split automatically to fit vkQuake's 16-bit vertex indices; chunks keep the same skin textures.
- **Coordinates:** Blender `+Z` remains up. The default forward direction is Blender `-Y`, which becomes Quake `+X`. Scale `1` means one Blender unit equals one Quake game unit; use the export scale to fit your asset to the game.
- **Origin:** world origin becomes model origin, with object transforms baked in. Position the asset around world origin before exporting.
- **UVs:** exported as authored, unclamped, from the render UV layer or the UV map the material's textures name, with any Mapping node applied. Copying an image requires Flat projection and Repeat extension. Baked skins use the selected or generated bake layout instead.
- **Rest rig:** enable rig export to preserve an armature's rest skeleton and vertex-group weights. All armature bones, including parent and control bones, are included in parent-first order. Mesh geometry is evaluated without armature deformation for this mode, and temporary evaluation changes are restored. The strongest four bone influences per vertex are normalized before writing.
- **Rig scope:** every mesh must share one enabled Armature modifier using vertex groups. Disable envelopes, Preserve Volume, masks, and multi-modifier blending. Bone parenting, unweighted vertices, reflected armatures, and nonuniform or sheared joint transforms are rejected. This exports a bind skeleton and a single matching bind frame. It does not export actions, NLA strips, constraints as runtime behavior, animated scale, or animation clips.

The rerelease's MD5 does not store normals, and an engine that reads only that makes them up from positions, smoothing every hard edge. With **Export Normals** on (the default) each mesh ends with a `numnormals` block: one `normal <vertex> ( x y z )` line per vertex, unit length, in the bind pose's model space. Quiver reads it, so custom split normals, sharp edges and flat faces are shaded as authored; vertices are doubled where normals differ. Turn the option off for engines that refuse anything beyond the rerelease's format.

## Engine integration

Install the model, companion animation, and skins inside a game directory loaded by vkQuake. Use game-relative forward-slash paths in QuakeC:

```c
precache_model ("progs/props/crate.md5mesh");
// Later, on an entity:
setmodel (self, "progs/props/crate.md5mesh");
self.frame = 0;
self.skin = 0;
```

For a replacement of an existing `.mdl`, use the same basename and preserve the original model's expected animation-frame layout before using it for an animated actor. This version's one bind frame is primarily for static assets; it does not replace a monster's animation set. Standalone MD5 models do not carry Quake's legacy model trail/rotation flags.

A game that is running picks up a model exported again over its files within about a second, without a restart or a map reload; see `docs/model-reload.md`.

The implementation follows the local engine's loader in `Quake/gl_model.c`: MD5 texture names append `_skin_frame`, the animation uses the mesh's basename, bind joints are absolute transforms, animation joints are parent-relative, and quaternions reconstruct a negative `w` component.

## Validation limits

The exporter targets conservative vkQuake compatibility:

| Item | Export limit |
| --- | --- |
| Bones | 256, including non-deform ancestors |
| Bone name | 31 UTF-8 bytes |
| Split vertices per surface | 65,535 |
| Bone influences per vertex | Strongest 4, normalized |
| Skins per surface | 32, contiguous and consistent across surfaces |
| Shader reference | 48 characters, reserving room for texture suffixes |

UV seams increase the split-vertex count. Oversized surfaces are chunked automatically. Missing source UVs, unsupported image/material setups, invalid paths, and incompatible rig data should be corrected using the export error message rather than relying on engine fallbacks.

## Python entry point and future format

Inside Blender, the exporter can also be called directly after importing the installed package:

```python
from io_export_quiver_md5 import exporter

exporter.export(
    context=bpy.context,
    filepath="/path/to/my_mod/progs/crate.md5mesh",
    selected_only=True,
    scale=1.0,
    forward_axis="NEG_Y",
    export_rig=False,
    apply_modifiers=True,
    texture_prefix="progs",
    copy_textures=True,
    bake_mode="AUTO",
    bake_size_mode="AUTO",
    bake_texel_density=4.0,
    bake_min_size=64,
    bake_max_size=2048,
    bake_size=2048,  # Used when bake_size_mode="FIXED".
    bake_margin=8,
    bake_samples=16,
    bake_uv_mode="AUTO",
    force_rebake=False,
    bake_cache_dir="",
)
```

The returned result's `bakes` field lists each surface's size, status, world area, UV coverage, and achieved density.

The importer is called the same way:

```python
from io_export_quiver_md5 import importer

result = importer.import_md5(
    bpy.context,
    "/path/to/my_mod/progs/crate.md5mesh",
    scale=1.0,
    forward_axis="NEG_Y",
    skeleton="AUTO",  # or "ALWAYS", "NEVER"
    merge_vertices=True,
    import_normals=True,
    import_textures=True,
    import_animation=True,
    update_scene=True,
)
print(result.objects, result.armature, result.frames, result.warnings)
```

`md5_read.py` reads `.md5mesh` and `.md5anim` text into the same `model.py` structures without Blender; it accepts Doom 3's files too, with any number of weights per vertex.

Add `import bpy` to your script. Extension installations use Blender's extension namespace; obtain the `exporter` module through that installed package instead of the legacy import shown above.

The format-neutral structures in `model.py` are separate from Blender extraction and the MD5 writer in `md5.py`. Extend those structures for animation clips and richer material data, then add a writer for Quiver's own asset format while retaining MD5 as an interchange/export target.

## Verification

From the repository root:

```sh
python3 -m unittest discover -s tests -p 'test_blender_md5_*.py' -v
blender --background --factory-startup --python-exit-code 1 --python tests/blender_md5_export_test.py
blender --background --factory-startup --python-exit-code 1 --python tests/blender_md5_bake_test.py
blender --background --factory-startup --python-exit-code 1 --python tests/blender_md5_bake_cache_test.py
blender --background --factory-startup --python-exit-code 1 --python tests/blender_md5_uv_test.py
blender --background --factory-startup --python-exit-code 1 --python tests/blender_md5_import_test.py
python3 Tools/blender/package_addon.py
blender --factory-startup --command extension validate /tmp/quiver-md5-exporter.zip
```

The integration tests create temporary scenes and verify exported geometry and bind transforms using an independent MD5 reader. The import tests export a scene, import it and export it again, comparing the two exports, and check an imported animation against MD5 skinning computed in the test. They use throwaway caches, and the bake cache test includes a real Blender restart. No Quake assets are required. This version was exercised with Blender 5.4.0 Alpha; the minimum supported API target is Blender 4.2.
