# MDX models

An `.mdx` is Quiver's own model format: a skeleton, skinned meshes and morph
targets in one binary file. It is what an MD5 model is, with the shapes a face
makes added: the Blender add-on `quiver_autorig` writes the muscle shapes of a
face (`jawOpen`, `mouthSmileLeft`, `eyeBlinkRight`...) and the mouth shapes of
speech made from them, and the engine reads them with the model. It is not
Warcraft III's `.mdx`.

| File | What it is |
| --- | --- |
| `Quake/mdx.h`, `Quake/mdx.c` | Reading an `.mdx`, checking it, and moving its morph targets. No engine dependencies. |
| `Quake/gl_model.c` | Loading it as a model, like an `.md5mesh`: `Mod_LoadQuiverMDXModel`, and the `mdx_pose` and `mdx_info` commands. |
| `tests/mdx_test.c` | The reader and the morphs, and files it must refuse. |
| `Quake/mdx_morph.c` | Morphs on the vertices the GPU skins, for a face that is talking (see [Lip sync](lipsync.md)). |

## In the game

An `.mdx` is a model like any other: `setmodel (self, "progs/scientist.mdx")`, a
precache, a static model. It is drawn by the MD5 path (GPU skinning, 4 or 8
weights a vertex), so what works for an MD5 model works for it: skins by the
MD5 names, materials (`.openpbr`, `.mtlx`) beside its skins, radiance, ragdolls
on its skeleton. The map editor places one as it places an MD5: the inspector's
**Place static model** path and **Add model ahead of view**, or
`editor_model progs/scientist.mdx`, and playtesting compiles it and its
collision triangles into the map ([the map editor](map-editor.md),
[compiled static models](static-models.md)).

Its animation is an `.md5anim` beside it with the same name
(`progs/scientist.md5anim`); with none, it has one frame, its bind pose. The
skeleton of the animation must be the skeleton of the model, as for MD5.

Animation clips of its own, `.mdxanim`, play on it over that: the joints by name, its face shapes as curves, events
and root motion, with a masked or additive layer over them (`anim_play`, `anim_layer`). See
[Animation clips](mdxanim.md), and [animgraph.md](animgraph.md) for the animation graph they are for.

It is read again while the game runs when it changes on disk, as an MD5 model
is (see [Models read again while the game runs](model-reload.md)): the `.mdx`,
its `.md5anim`, its skins and materials are watched. `model_reload
progs/scientist.mdx` reads it when asked.

## Morph targets

A morph target is a shape: how far each vertex it moves goes, at full weight,
and how its normal turns. Shapes add: the model drawn is the bind pose plus
each shape times its weight, normals made unit length again.

An entity saying a line with [lip sync](lipsync.md) has weights of its own:
its face is made again each frame from the line's curves, on the surfaces
that have morphs, and drawn by the GPU skinning as before. Besides that:

```text
mdx_pose progs/scientist.mdx jawOpen 1 mouthSmileLeft 0.5
mdx_pose progs/scientist.mdx V_O 1
mdx_pose progs/scientist.mdx
```

`mdx_pose` reads the model again with up to eight shapes or visemes at the
weights given, for every entity that has it; with no shapes it goes back to its
bind pose. A name that is neither is said in the console. It is for looking at
the shapes in the game, and for a face that holds one expression.
`mdx_info progs/scientist.mdx` lists the model's joints, surfaces, morphs and
visemes.

## Visemes

A viseme is a mouth shape of speech: `V_rest`, `V_AI`, `V_E`, `V_O`, `V_U`,
`V_CDGKNRSThYZ`, `V_FV`, `V_L`, `V_MBP`, `V_WQ`, `V_TH`. The file keeps each
as a list of morph targets and weights (`V_O` is `jawOpen` 0.4, `mouthFunnel`
0.65, `mouthPucker` 0.3), so a viseme is the shapes it is made of; changing a
shape changes every viseme with it. The add-on also writes each viseme as a
morph target of its own, baked, under the same name; `mdx_pose` takes the
baked one when there is one.

## The file

Little-endian. Sixteen bytes of header, then chunks:

| Bytes | Header |
| --- | --- |
| 4 | `QMDX` |
| 4 | version, 1 |
| 4 | number of chunks |
| 4 | flags, 0 |

| Bytes | Chunk |
| --- | --- |
| 4 | kind: four letters |
| 4 | length of what follows, not counting the padding |
| length | the chunk |
| 0-3 | zeros, to a multiple of four |

A reader skips the kinds it does not know, so chunks can be added (an
animation, say) without breaking what reads the file now. Names are offsets
into the string table, `STRS`, which there must be one of: NUL-ended UTF-8
strings, the first of them empty. Counts are `u32`, numbers `f32`.

| Chunk | What it holds |
| --- | --- |
| `STRS` | The string table. |
| `INFO` | `count`, then `count` pairs of names: key and value. What wrote the file, and how. Optional. |
| `JNTS` | `count`, then for each joint: `name`, `i32 parent` (-1, or a joint before it), position `3f`, rotation `4f` (x y z w). Model space, bind pose, Quake axes and units. `w` is not above zero, as in MD5. One chunk. |
| `SURF` | A surface: `name`, `shader`, `numverts`, `numtris`, `influences` (4 or 8), `flags` (1: there are tangents); then per vertex position `3f`, normal `3f`, tangent `4f` if there are tangents (xyz, and the sign of the bitangent), UV `2f` (t down, as the engine reads it), joints `u16 × influences`, weights `f32 × influences` summing to one; then `3 × numtris` indexes `u32`, each triangle counter-clockwise seen from the side its normals point to. At most 65535 vertices. One chunk a surface, in the order the shaders' skins are numbered. |
| `MRPH` | A morph target on one surface: `name`, `surface`, `count`, then `count` vertex indexes `u32` rising, `count` position deltas `3f`, `count` normal deltas `3f`. A morph that moves several surfaces has a chunk for each, under the same name. |
| `VISM` | `count`, then for each viseme: `name`, `count` of terms, and each term a morph `name` and its weight `f32`. Optional. |

Shaders are named as the MD5 exporter names them, `progs/scientist_00`, and the
skin is found as an MD5 model's is, `progs/scientist_00_00_00.png`.

A triangle's points go round the other way from an `.md5mesh`'s, whose front
faces are clockwise. The engine draws clockwise ones and leaves out their
backs, so the loader turns each triangle round as it reads it
(`MDX_ClockwiseIndexes`); drawn as the file has them a model is inside out in
the game, its far side showing through its near one. The map editor and the
model editor draw both sides of every triangle and do not show that, so a
model is to be looked at in the game too. `mdx_test <file>` says, for each
surface, how many of its triangles go round counter-clockwise by their own
normals: it should be all of them, or nearly.

A file is refused whole, with the reason in the console, when something in it
does not hold: a joint whose parent comes after it, an index past what there
is, weights that are not numbers or do not add to one, a morph on a surface
that is not there, its vertices out of order or one of them twice, a chunk
that runs past the end.

## From Blender

`File > Export > Quiver MDX (.mdx)` in the `quiver_autorig` add-on. Its
options are the MD5 exporter's: the game folder the skins go to (`progs`), the
scale, which way the model faces, 4 or 8 weights. It writes the `.mdx` and a
`_00_00.png` skin for each surface (the material's base colour picture,
copied, or its colour); materials that need baking are the MD5 exporter's
work. The bind skeleton is every bone of the armature, roots first and in
name order, as the MD5 exporter writes it, so an `.md5anim` the MD5 exporter
writes for the same armature fits.

## Not there yet

- Weights for each entity from QuakeC: only a line's lip sync sets them.
- Morph targets on the GPU: a pose is made when the model is read, and a
  talking face on the CPU each frame.
- Animation in the file itself.
