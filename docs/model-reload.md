# Models read again while the game runs

An MD5 model whose files change on disk is read again by the running game and
the map editor, between two frames, without a restart or a map reload. The
usual way is exporting from Blender with the Quiver MD5 add-on
(`Tools/blender`) into the game folder, over the files that are already there:
every entity, character and static model that has the model is drawn with the
new one where it stood, and goes on animating. A model placed in a compiled map
collides as its new shape at once.

## What is watched

Every MD5 model the engine has loaded from a file of its own (not from a pak),
an MDL with an MD5 beside it included, has these files watched:

- its `.md5mesh` (or its `.mdx`, see [MDX models](mdx.md)) and `.md5anim` (the
  `.md5anim` even when it is not there yet);
- the pictures of its skins and their fullbright pictures;
- its materials' files (`.openpbr`, `.mtlx`, `.usda`, `.usdc`, `.usd`) and the
  pictures they name: the normal, ORM and height maps.

The files are looked at four times a second. Once something has changed and
then been left alone for half a second, the model is read again. An exporter
that writes the mesh, then the animation, then each picture therefore makes
one reading, after the last file; so does one that writes each file under
another name and renames it into place, as the Blender add-on does.

A change only to a material or its pictures reads that material again and
leaves the mesh as it is. A change to the mesh, the animation or a skin's
picture reads the whole model again, with its skins; its materials are read
again only when their own files have changed.

## What is kept

The new files are read into a model of their own first. Only if that works is
the old one put away and the new one put in its place, so a file that will not
load leaves the model as it was, and says why in the console:

```text
Warning: Kept progs/bmlogo.md5mesh as it was: the file would not load
```

A file caught half written by an exporter that writes it in place (not by
renaming) usually will not load, and is read again once it is whole. An
`.md5anim` with fewer frames than its header promises is taken to be half
written and refused, where at the game's first load the frames that are there
would be used.

What has a model is not changed: an entity keeps its frame, skin, place and
angles. A frame past the new model's last is drawn as its last frame, and a
ragdoll whose skeleton no longer has as many joints as the model falls back to
the model's own pose. A new joint count is read like any other change.

## Static models in a compiled map

A model placed in a compiled map (a `quiver_static_model`, see
[Compiled static models](static-models.md)) keeps the placement the map has
for it: where it stands, its turn and its scale. When it is read again, its collision in that map is made again from the new shape, and
the console says so:

```text
Reloaded 2 materials of progs/bmlogo.md5mesh
Reloaded progs/bmlogo.md5mesh: 2 surfaces, 690 triangles, 455 vertices, 1 joint, 1 frame, 1 skin, mins (-3.60974 -11.8137 -0.810642) maxs (3.60974 11.8137 2.03648)
Remade the collision of 1 placement of progs/bmlogo.md5mesh
```

(The add-on writes the model's materials again too, so they are read again
first; the mins and maxs are the model's own, before its placement's scale.)

Its shadows and light with Radiance are made again too, and the map editor's
bounds for it. A dedicated server keeps the model's triangles for this, so a
server reads collision again as the game does.

What the compiled map has written for the placement it still has: a static
model draws its first frame, so a model that now has more than one frame is
refused (compile the map again to use it), as is one that no longer has the
skin the placement names, or one whose triangles would not fit in the map's
collision.

## Turning it off and asking for it

| Console | What it does |
|---------|--------------|
| `model_hotreload 0` | stop watching; `1`, the default, watches again. It is saved with the configuration. |
| `model_reload` | read every watched model again now, changed or not |
| `model_reload progs/a.md5mesh ...` | read those loaded MD5 or MDL models again now, watched or not, even with `model_hotreload 0` |
| `model_info progs/a.md5mesh` | what the model has as loaded now: surfaces, triangles, vertices, joints, frames, skins and bounds, and how many of its files are watched |
| `static_models_trace x y z x y z [mins maxs]` | a trace through the server's world, static models included, from the first point to the second: what it meets, where and how |

The model editor and the character builder read a model they save in the
same way, so a level running behind them is changed as it is by an export, and
a file they write that will not load leaves the level's model as it was.

## Not done yet

- A model in a pak, an MDL or MD3 with no MD5 beside it, and a sprite are not
  watched.
- A skin's picture or a material file that was not there when the model was
  read is found only when the mesh changes next or on `model_reload`.
- A dedicated server watches only the models it has loaded itself. A game that
  is a listen server reads a model once, for both.
- Steam Audio's world takes a static model's new shape only when the map's
  triangle count changes or a material is read again (the Blender add-on
  writes the materials each time, so an export from it does), and navigation
  (`sv_nav`) keeps the shape the map loaded with until the map is loaded again.
- Anything the compiler worked out from a static model's shape, such as the
  lightmaps under it, stays as it was compiled.

## Tests

`tests/smoke_model_reload.py` runs a dedicated server on a little map with a
crate placed as a compiled static model, and rewrites the crate's files under
it: written in two halves with a pause, it is read once, its triangle and
joint counts are the new ones and a trace meets the bigger crate; a file cut
short, an `.md5anim` short of its frames and one with four frames are each
refused and the crate kept; renamed into place it is read again; with
`model_hotreload 0` nothing is read until `model_reload` asks; and a model
that is not placed goes from two joints and four frames to three and six.

```bash
python3 tests/smoke_model_reload.py --binary build-editor/vkquake --basedir ~/Desktop --qbsp build-editor/quiver-qbsp
```

In the engine (build-editor, a copy of `hld_e1m1` played from the editor), the
logo `progs/bmlogo.md5mesh` was exported again from Blender, squashed into an
ellipse, while the level ran: about a second later it was drawn as an ellipse
where the ring had been, its shadow on the wall had the new shape, and traces
through the server met its edge 176 units from its middle where they had met
the ring's at 96. Copying the old files back over it read it back the same
way. The editor's own 3D view of a model read again has not been looked at.
