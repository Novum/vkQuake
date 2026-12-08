# Characters

A person in a game can be put together from parts: a head, hair, what they
wear. Every part is a mesh on the joints of one skeleton, a character is a
short text file that says which parts and what colours, and building it
makes one model the engine loads like any other. An entity with that model
can then be told a pose, an animation or a face by name, from game code or
from a line of a [dialogue](dialogue.md).

| File | What it is |
| --- | --- |
| `Quake/character.c` | Reading and writing a character, and building its model from its parts. No engine dependencies. |
| `Quake/sv_character.c` | Characters in a running game: poses, animations and faces by name. |
| `Tools/quivercharacter.c` | The builder as a program of its own, for a game's build. |
| `Misc/make_character_parts.py` | Writes the stand-in parts EVERYLOVE's people are made of. |

## A character file

`characters/<name>.chr` in the game's folder:

```
# who this is
name "Dr. Wren Halloran"
skeleton parts/human
skin 0.96 0.80 0.70
part head    parts/head_round
part hair    parts/hair_bob      tint 0.42 0.26 0.16
part top     parts/top_coat      tint 0.96 0.97 1
part legs    parts/legs_trousers tint 0.30 0.33 0.42
part extra   parts/extra_glasses
expression smile
expression afraid
pose lean 3
anim fidget 20 31 8 loop
```

| Line | Meaning |
| --- | --- |
| `name "..."` | Who they are, as people are to read it. |
| `skeleton path` | The skeleton every part is on: `path.md5anim` holds its poses and `path.poses` names them. |
| `skin r g b` | The colour of every mesh that is skin. |
| `part slot path [tint r g b]` | A part, `path.md5mesh`, in a slot. A slot is a name of your choosing and holds one part; sixteen at most. `tint` colours the part's meshes that are not skin. |
| `expression name` | A face they can make. `neutral` is always there, first. Thirty-two at most with it. |
| `pose name frame` | A frame of the skeleton's animation to hold. |
| `anim name first last rate [loop]` | Frames to run through, so many a second, once or over and over. |

The poses and animations in the skeleton's `.poses` file (the same `pose`
and `anim` lines) belong to every character on that skeleton; a character
adds its own, and one of its own wins over the skeleton's of the same name.

## Parts

A part is an MD5 mesh, `parts/<slot>_<name>.md5mesh` by custom, whose joints
are exactly the skeleton's: the same names, parents and places. It may have
several meshes. Each mesh has a picture named as the engine names a model's,
`<shader>_00_00.png` (or `.tga`, `.jpg`), and may have a material beside it,
`<shader>_00_00.openpbr`.

- A mesh whose shader ends in `_skin` is skin: it takes the character's
  `skin` colour. Any other takes its part's `tint`. A colour multiplies the
  picture, so parts are painted pale and coloured by whoever wears them. The
  pictures a character is built with are the parts' own multiplied by the
  colour, written as PNG, so the colour is there whatever the renderer does
  with materials.
- A mesh has faces if, beside its first picture, there are pictures named
  `<shader>.<expression>.png`. Such a mesh shows the picture for the
  character's expression, and its first picture for an expression it has
  none for. A mesh with no such pictures looks the same whatever the face.

The stand-in parts are written by `Misc/make_character_parts.py` into
`Misc/beloved/parts`: three heads that share one crown so that any hair sits
on any of them, three cuts of hair, four tops, three sets of legs, glasses
and a crown, on a skeleton of seventeen joints, `parts/human`, with thirteen
poses (`stand`, `shrug`, `arms_crossed`, `hand_on_hip`, `think`, `point`,
`wave`, `reach`, `bow`, `kneel`, `slump`, `recoil`, `head_tilt`) and an
`idle` animation. They are lathed shapes with painted faces, there to be
replaced part by part with modelled ones.

## Building

Building `characters/wren.chr` writes, beside it:

- `characters/wren.md5mesh`: every part's meshes on the one set of joints,
  each mesh's shader renamed `characters/wren_<slot>` (and
  `characters/wren_<slot>-2` and so on for a part's further meshes);
- `characters/wren.md5anim`: the skeleton's animation;
- for each mesh, its picture as `characters/wren_<slot>_00_00.png`, and one
  more for each expression if the mesh has faces (`_01_00`, `_02_00`, in the
  order the expressions are written);
- for each picture, the part's material `.openpbr` if it had one. A material
  an earlier build left for a mesh that has none now is taken away. (A
  picture that cannot be read to be coloured is copied as it is, and its
  colour is put in a material instead, as `base_color`: that shows only with
  `r_openpbr 1`.)

Expressions are the model's skins and poses are its frames, so a character
is an ordinary model to everything else: it is lit, casts shadows and can be
placed in a map like any other.

Building fails, and says why, if a part is missing, is not on the same
joints as the others, has a mesh with no picture, if the skeleton has other
joints than the parts or has not the frame a pose names.

The [model editor](model-editor.md) shows a character, and is where its parts
and colours are chosen with the result in view.

Three ways to build without it:

- `quivercharacter GAME_DIR characters/NAME...`, a program the build makes;
- `Tools/build_script_package.py`, given that program as its last argument,
  builds every `characters/*.chr` of a game package: this is how EVERYLOVE's
  people are built by `meson`;
- `character_build <name>` in the game's console builds
  `characters/<name>.chr` into the running game's folder.

## In a game

An entity is a character if its model is one that has a `.chr` beside it.

| Builtin | What it does |
| --- | --- |
| `float character_tell(entity e, string names)` | Tells a character a pose, an animation or an expression by name: it takes the pose, begins the animation, or shows the face. Several names divided by commas or blanks are all told. Returns 1 if the one name was something it has; for several, if the entity is a character. |
| `string character_name(entity e)` | The `name` of its `.chr`, or an empty string. |

A pose is held until something else is told. An animation that does not loop
ends on its last frame and holds it. Animations under way are in a saved
game and go on from where they were.

A line of a dialogue says how its speaker is to look, in brackets before the
colon, and whoever the player is talking with takes it up as the line comes
on show:

```
wren (wave, smile): Oh good, you're up.
wren (arms_crossed): It was not, as it turns out, one door.
```

Each name is a pose, an animation or an expression of theirs; one they have
not got is passed over. What they do when the talk is over is the game
code's affair: the prototype has them go back to `idle` and `neutral`.

`character <entity number>` in the console lists what a character can be
told, and `character <entity number> <name>...` tells it.

## In a map

The [map editor](map-editor.md) places a model either as a static model,
compiled into the map, or as a character: an entity of the game. Select a
placed model and tick **Character (game entity)** in the Properties
inspector, or place one as a character from the start with
`editor_character progs/gus.mdx`. Its path, origin, angles, scale, skin and
**Collision** are the same fields either way, and the box can be unticked
again.

A character is saved as a point entity, `quiver_character`, with the keys of
a static model (`model`, `origin`, `angles`, `modelscale`, `skin`,
`collision`). When the map starts, the engine spawns it unless the game code
has a function of that name of its own: it precaches the model, stands the
entity where it was placed, and makes it solid as a box around the model,
scaled and turned as it is drawn, or not solid with **Collision** off. Any
model the engine draws will do: one built from a `.chr`, which can then be
told poses and faces, or an [`.mdx`](mdx.md), whose face moves with the
[voice lines](lipsync.md) the entity says. Unlike a static model it may be
animated.

Game code finds it as any entity: by `classname`, or by a `targetname` given
it under **Add property** in the inspector.

```c
entity gus = find(world, targetname, "gus");
sound(gus, CHAN_VOICE, "vo/hello.wav", 1, ATTN_NORM);
```

- A sound a script plays must be precached while the map loads. The engine
  precaches the character's model, not its lines: put `precache_sound` for
  each in `quiver_map_start`, which runs while the map is still loading.
- Scale reaches the game in sixteenths, up to 15.9375: a scale between two
  of them is drawn as the nearest below, and the console says so.
- A character whose model file is not there is left out, with a warning.
- It is not drawn on the Tab map and has no triangle collision: both belong
  to models compiled into the map.

## What is not there yet

- A line's looks go to whoever the player talks with, whoever speaks the
  line: a talk with three people in it cannot pose them separately.
- Faces are whole pictures swapped, not shapes moved: there is no lip
  movement and nothing between one face and the next.
- Every part must be on all of the skeleton's joints. Parts for other
  builds of body need a skeleton, and parts, of their own.

## Tests

`tests/smoke_character_spawn.py` compiles a room with characters in it and
reads them back from a server with no window: their models, boxes, scale and
collision, and the warnings for those that cannot be made.
`character_test` reads and writes characters and builds one from parts kept
in memory: the meshes under the character's name on one set of joints, a
face for each expression, colours and materials, and each thing that cannot
be built. `dialogue_test` covers a line's looks. `tests/smoke_dialogue.py`
plays the prototype on a server with no window, and checks that the
physicist is the character she should be, waves and smiles at her first
line, and stands and breathes again when the talk is over.
