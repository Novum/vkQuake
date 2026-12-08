# Animation clips (.mdxanim)

An `.mdxanim` is an animation clip for an [MDX model](mdx.md): each joint's turn, place and size frame by frame,
the face's shape curves, events (footsteps, sounds, sync points, tagged ranges) and, if it has any, the root motion
taken out of it. The Blender add-on `quiver_autorig` (0.1.3) writes and reads them; the engine plays them on any
entity whose model is an `.mdx`, under the [lip sync](lipsync.md) face. It is the clip that the animation graph of
[docs/animgraph.md](animgraph.md) will sample; for now a clip plays on its own, with one masked layer over it.

| File | What it is |
| --- | --- |
| `Quake/mdxanim.h`, `Quake/mdxanim.c` | Reading a clip, checking it, sampling a joint, a pose, a curve, events, root motion and the sync track. No engine dependencies. |
| `Quake/anim_pose.h`, `Quake/anim_pose.c` | Poses: blending (whole or under a per-joint mask), additive poses (made and added), model-space matrices, and masks from a short text. No engine dependencies. |
| `Quake/cl_anim.h`, `Quake/cl_anim.c` | Clips playing on entities: a base clip with crossfades, one layer under a mask, events, the face curves; the console commands and the game builtins. |
| `tests/anim_test.c` | The reader, files it must refuse, sampling, poses, additive clips and masks. With file names, it describes the files (for checking the add-on's output). |

Why the name: `.mda` is taken many times over (Microsoft Access add-ins, EPICS, LightWave's "Motion Data
Archive", NEngine models), and `MDXA` is the animation of Raven's Ghoul2 `.glm` models. `.mdxanim` says what it is
for, beside `.mdx`.

## Playing a clip

From the console (`entities` lists entity numbers):

    anim_play 9 progs/gus_idle.mdxanim            loop it on entity 9, faded in over 0.25 s
    anim_play 9 progs/wave.mdxanim 0.3 1.5 once   faded over 0.3 s, half as fast again, once (holds the last frame)
    anim_layer 9 progs/nod.mdxanim "neck+" 1 0.2  a layer over the base: the neck and what hangs from it
    anim_layer 9 none                             the layer off (anim_layer 9 none 0.5 fades it)
    anim_stop 9 0.5                               back to the model's own pose over half a second
    anim_info                                     what plays where; anim_reload reads clips again

From game code ([QuiverScript](quiverscript.md) declares them):

| Builtin | What it does |
| --- | --- |
| `float anim_play(entity e, string clip, float blend)` | Plays a clip as e's base, crossfaded over blend seconds from what played. Loops if the clip was made to. Its length in seconds, 0 if it could not be read. |
| `void anim_stop(entity e, float blend)` | Back to the model's own pose over blend seconds. |
| `float anim_layer(entity e, string clip, string mask, float weight)` | A layer over the base under a mask, faded in over 0.3 s; `""` or `"none"` takes it off. 1 if it plays. |
| `float anim_length(string clip)` | A clip's length in seconds, 0 if none. |

These work where the game runs on this machine (a local game, which is how Quiver is played); in a network game the
client has no way to know them yet, and they do nothing.

The base is replaced by a new `anim_play` with a crossfade from where the old one was. A clip that has no track
for a joint leaves that joint at the model's bind pose. The layer is blended over the base by its weight times the
mask's weight for each joint; an **additive** clip (below) is added over it instead, so a nod plays on whatever the
body is doing. A layer may play with no base: it plays over the bind pose.

### Masks

A mask gives each joint a weight from 0 to 1:

| Mask | Joints |
| --- | --- |
| `*` | all (the default) |
| `neck+` | the neck and every joint under it |
| `spine=0.3 spine1=0.6 chest+` | the spine a little, more higher up, the chest and all it carries fully |
| `* jaw+=0` | all but the jaw and what hangs from it |

Weights clamp to 0..1; a name the model has not is an error (`anim_layer: no joint called ...`) and the layer
does not play.

### The face

A clip's shape curves move the model's morph targets: by the morph's name (`eyeBlinkLeft`), or a viseme's
(`V_MBP`), as lip sync does. Lip sync is drawn over them: where a line has a shape, the clip's is faded out under it
by how much the line has the face (`final = clip * (1 - cover) + lip`), so a clip's blinks and breathing go on under
the mouth, and the face goes back to the clip as a line lingers or is cut. Morphs are applied before skinning, so
the face works at any angle the head is turned to.

### Events

`anim_debug 1` prints each event as the play passes it. `sound` events play their sound at the entity. Others
(`foot`, `id`, `sync`, `tag`) are for the graph to come: footsteps, sync between clips, ranges for motion matching.

### Console variables

| | |
| --- | --- |
| `r_anim` | draw entities in their clips' poses (1); 0 draws the model's own pose, for comparing |
| `anim_debug` | print events as they pass (0) |

## Making a clip in Blender

The add-on's **Export Animation Clip** (`File > Export > Quiver Animation Clip (.mdxanim)`, or the panel's button)
writes the active armature's animation, frame Start to End, against the skeleton the `.mdx` was exported with:
choose the same **Scale** and **Forward** as for the model. With a control rig selected, the deform rig behind it is
the one written.

- **Loop**: frame End + 1 is written as the last frame, which a cycle has the same as frame Start, so the loop has
  no seam.
- **Root Motion**: *From Root Joint* takes the root's travel over the ground and its turn about up out of it, into
  the clip's root motion; the clip plays in place.
- **Face Shapes**: curves for the shape keys that move or are animated. One only left set to a value is how the
  file was left, not the clip, and is not written (a warning says so).
- **Additive**: *From Rest Pose*, *From First Frame* or *From Frame*: each joint's change from that pose is written
  instead of the pose, and the engine adds it over what plays under it (a gesture, a breath, a flinch).
- **Frame Step**: every Nth frame, for a lower rate.

Timeline markers (the scene's, and the action's pose markers) become events, by their names:

| Marker | Event |
| --- | --- |
| `step_l`, `id:grab` | an `id` event |
| `foot:left`, `sound:vo/huff.wav`, `sync:pass`, `tag:idle` | a footstep, a sound, a sync point, a tag |
| `tag:walk_fwd` then `tag:walk_fwd.end` | a range: a tag with a duration (for motion matching) |

**Import Animation Clip** keys a clip back onto an armature as a new action, its curves on the shape keys and its
events as markers. Onto a deform rig with constraints from a control rig, the constraints win; key the control rig,
or mute them to see it.

### Mocap

**Import Mocap (BVH)** brings a BVH recording in through Blender's own importer (Rokoko Studio, CMU, Mixamo: Y
up, centimetres, so a scale of 0.01; Blender's own BVH export is Z up). **Retarget Mocap to Rig** (select the mocap
armature, then the rig or its control rig, active) keys the rig from it by bone names: `Hips`, `Spine`...`Spine2`,
`Neck`, `Head`, `LeftShoulder`, `LeftArm`, `LeftForeArm`, `LeftHand`, `LeftUpLeg`... (Rokoko and Mixamo names,
`mixamorig:` prefixes too, and the rig's own names), the mocap spine spread over the rig's three. A text block
named `QuiverRetargetMap` puts it right where the guesses are wrong, a line each: `chest = Spine3`, or `jaw =` for
none. Turns are carried over in world space from the mocap's rest pose (or a calibration frame) to the rig's rest
pose, each bone first pointed where its mocap bone points (a T-pose actor on an A-pose rig); the hips' travel is
scaled by how high the two hips are. IK and copy constraints on the rig are muted, with a warning, since the mocap
drives those bones now. Then export the clip as above. Cleaning up a recording (feet that slide, a root that drifts)
is planned; see [animgraph.md](animgraph.md#the-mocap-path).

## The file

Little-endian. A 16-byte header: `QMDA`, `u32` version (1), `u32` number of chunks, `u32` flags (0). Then chunks,
each a kind of four letters, a `u32` length not counting padding, the chunk, and zeros to a multiple of four. A
reader skips kinds it does not know; each kind is at most once.

| Chunk | What it holds |
| --- | --- |
| `STRS` | The string table: names are offsets into it, NUL-terminated. |
| `INFO` | `count`, then pairs of names: what made it, from where, the scale and forward axis it was written with. Optional. |
| `CLIP` | Its name, `f32` frames a second, `u32` frames, `u32` flags: 1 it loops (its last frame is its first again), 2 additive. The length is (frames - 1) / rate. |
| `TRCK` | `count`, then for each joint 60 bytes: name, `i32` parent track (-1, or one before it), `u32` flags (1 it turns, 2 it moves, 4 it changes size), its turn when it does not (`4 f32`, x y z w), place minimum and range (`3 f32` each), size minimum and range. |
| `KEYS` | `u16` words, frame by frame: for each track that turns, 3 words; that moves, 3; that changes size, 1. |
| `CURV` | `count`, then for each face curve its name, `u32` number of keys, the keys' `u32` frames (rising), then their `f32` values. Optional. |
| `EVNT` | `count`, then for each event `u32` kind (0 id, 1 foot, 2 sound, 3 sync, 4 tag), name, `f32` time and `f32` duration in seconds, in time order. Optional. |
| `ROOT` | `u32` frames, then for each 7 `f32`: where the character is (x y z) and its turn (x y z w), from where the clip began. Optional. |

A turn is 48 bits, the "smallest three": the largest of the four parts is left out (it is made positive), the
other three are in -1/√2..1/√2, 15, 15 and 16 bits, and which part was left out is in the top bit of the first two
words. The worst error is about 0.006°. A place is 16 bits a part across the track's range; a size, 16 bits.
Joint transforms are relative to the parent joint: model = parent · translate(place) · turn · scale(size), in
Quake units, as the `.mdx`'s joints are. In an additive clip, a track is the change from a reference pose: the turn
after the joint's own (reference⁻¹ · turn), the place added, the size a ratio.

A file is refused, with the reason, for a wrong magic or version, a chunk past the end, twice or missing (`STRS`,
`CLIP`), a name outside the string table, a parent after its track, two tracks of one name, a range that is not a
number, a still turn that is not of unit length, `KEYS` of the wrong size, curve keys out of order or past the end,
events out of order or past the end, root motion of the wrong length, or flags it does not know.

## Not there yet

- No animation graph: one base and one layer an entity, played by command or builtin (docs/animgraph.md has the
  plan).
- Clips are the client's: not sent to network clients, not in saved games (a saved game comes back in the model's
  own pose).
- Root motion is read and shown (`anim_info`) but does not move the entity.
- A character built from parts ([characters.md](characters.md)) plays its `.md5anim` frames by name; a clip playing
  on it wins over those while it plays.
