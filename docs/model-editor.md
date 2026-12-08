# Model editor

A screen for looking at any model the game has: turning it about, going
through its frames and skins, playing its animation. An MD5 model's shape
can be changed in it, point by point and triangle by triangle, and a new
model begun. For a [character](characters.md), which is a model built from
parts, it is also where the parts and their colours are chosen, and the
character is built.

`model_editor` in the console opens it, and `model_editor <path>` opens it
on a model, as `model_editor progs/soldier.mdl` or
`model_editor characters/wren.md5mesh`. Escape leaves it (from a text field
the first Escape leaves the field), and so does `model_editor_close`. It can
be opened with a level running or with none; a level that is running goes on
running behind it, unseen. It is a screen of its own and not part of the map
editor: it does not open while the map editor is up.

| File | What it is |
| --- | --- |
| `Quake/model_editor.c` | The screen: the list, the view, the controls, a character's parts, the tools for a shape. |
| `Quake/mesh_edit.c` | A model's shape as something that can be changed, read from and written to MD5. No engine dependencies. |
| `Quake/r_alias.c`, `R_DrawModelEditorAlias` | Draws a model in any frame and skin under neutral light. |

## The screen

On the left is every model in the game's `characters`, `progs`, `models` and
`parts` folders, loose or in a pack: MDL, MD3, MD5 and [MDX](mdx.md), and Wavefront `.obj` files. (A character's parts
are in the list so that their shapes can be changed. A part has no animation
of its own, so it cannot be looked at as a model: only its shape, once
**Change its shape** is pressed.) Typing in the field above the
list shows only the names that have what was typed. Choosing a name opens
it.

In the middle is the model, on a floor of lines sixteen units apart at the
level of its feet.

| Do | And |
| --- | --- |
| Drag with the left button | the eye goes round the model |
| Drag with the right or middle button | the eye moves across it |
| Turn the wheel | nearer and further |
| `F`, or **Look at all of it** | the whole model is in view again |
| Left and Right | the frame before and the next |
| Space | plays every frame over and over, or stops |

On the right:

- what kind of model it is, and how many surfaces, triangles, points and
  frames it has;
- **Frame**: the buttons step through the frames, a number typed in the
  field and Enter goes to that frame, and the line under it has the frame's
  name where it has one;
- **Skin**: the buttons step through the skins. A surface that has not got
  the skin shows its first, as in a game;
- whether there is a floor, whether the box the model is taken to fill is
  drawn, and whether it turns slowly by itself.

The model is drawn under a plain light from one side, without the map's
light or shadows. The function keys keep whatever is bound to them, and so
do the keys for the console and for a screenshot.

## A character

A model with a `.chr` beside it is a character, and the right-hand side has
more:

- **Name**: who they are; Enter sets it.
- **Skin**: the colour of what is skin, three numbers for red, green and
  blue; Enter sets it.
- a row for each slot: the buttons go through the parts there are for it,
  with none at all between the last and the first. The slots are what the
  files in `parts` are named for: `parts/hair_bob.md5mesh` is a part for the
  slot `hair`. Under a slot that has a part is its **tint**.
- **Face**: steps through the character's expressions, which are its skins.
  A name typed under it and **Add** gives it another, which a part shows
  where it has a picture for it beside its own (`parts/head_round_skin.wink.png`
  for a face called `wink`); **Remove** takes the one shown away.
- **Pose**: steps through its poses and animations, each marked as its own
  or the skeleton's. A pose is held; an animation plays. A line typed under
  it and **Add** gives it another of its own: a name and a frame, as
  `lean 3`, or a name, the first and last frames, a rate and `loop` if it
  loops, as `pace 14 20 6 loop`; a frame past the skeleton's last is
  refused. **Remove** takes away one of its own; the
  skeleton's are in its `.poses` file.
- **Save and build**: writes the `.chr` and builds the model the game loads.

Each change is built at once, under a name of its own in
`characters/.preview`, and that is what the view shows; the model the game
loads is left as it was until **Save and build**. The files in
`characters/.preview` are taken away again as they are replaced and when
the screen is left. A change that cannot be built says why along the bottom
of the screen, and the view stays as it was.

The model is read again where it is loaded when it is saved and built, so a
level that is running behind the screen has the new character at once.

## Changing a shape

**Person**, with a name typed beside it, begins a character: on the
skeleton `parts/human`, with the first head, hair, top and legs there are
in colours to begin with, four faces, built and opened, to be changed from
there.

**New**, at the top of the right side, begins a model as one box: type its
name as `models/crate` and press **Begin**. The **New model** button under
the list points at that field. `model_editor_new models/crate` does the same
from the console without opening a model first, and `model_edit new
models/crate` does it with the screen already open.

**Change its shape** reads the open model's `.md5mesh` and shows its shape
to be changed. Only MD5 models can be: an MDL or an MD3 can be looked at.
An `.obj`, from Blender or any other program, opens straight into its
shape: it is taken to have up toward its Y and its front toward -Z, as most
programs write one, and each of its materials is a surface. **Save** writes
it as an MD5 model the game loads, beside it. **Export .obj** writes a shape
the other way, for another program; its joints are not in it.

A shape is points and the triangles between them. A point is where two or
more triangles meet, however the picture lies on each: moving it moves them
all. Each point is held by the model's joints as it was in the file, so a
part of a character can be reshaped and still bends with its skeleton; a
point that is added is held as the one it was made from.

| Do | And |
| --- | --- |
| Rest the pointer on the shape | what a click would choose is outlined in light blue |
| Click a triangle, or a point | it is chosen, and nothing else is |
| Shift and click | it is chosen as well, or let go |
| Click where there is nothing | nothing is chosen |
| Drag what is chosen | it moves across the view |
| `X`, `Y` or `Z` | a drag moves along that axis only; the same key lets go |
| Drag with the right button, or with the left where there is nothing | the eye goes round |
| Drag with the middle button | the eye moves across |
| Ctrl and drag | a box is drawn, and what is in it is chosen when it is let go: points, or triangles by their middles. With Shift, as well as what was chosen |
| `1`, `2`, `3` | clicks choose points, triangles, or a joint |
| `A` | everything is chosen |
| `L` | everything joined to what is chosen is chosen |
| `E` | the chosen triangles are pushed out, with walls behind them |
| `C` | every side of the chosen triangles is cut in two |
| `I` | a smaller copy is set into the chosen triangles |
| `S` | the chosen points are smoothed |
| Ctrl+D | the chosen triangles again, in the same place |
| Delete | what is chosen is taken away |
| Ctrl+Z, Ctrl+Y | back before the last change, and forward again: thirty-two changes are kept |
| Ctrl+S | the model is written |
| Escape | back to looking at models, if there is nothing to save |

The controls on the right do the same, and more:

- **Surface**: a model's surfaces each have one picture. The buttons go
  through them; what is added goes to the one shown. **New** makes another.
- **Picture**: the surface's picture, by its path without an ending:
  `models/crate` is the file `models/crate_00_00.png`.
- **Colour**, **Rough**, **Metal**, **Glow**: the surface's material, in its
  file `<picture>_00_00.openpbr`. Colour is what the picture is multiplied
  by, three numbers; Rough and Metal are from 0 to 1; Glow is how much light
  it gives, and then its colour if not white, as `4 1 0.6 0.3`. A field left
  empty takes that line out of the file. The file is written at once and the
  engine reads its materials again; the shape here is drawn in the colour,
  and a level shows all four with `r_openpbr 1`. See `docs/openpbr.md`.
- **Add**: a box, a prism of twelve sides, a ball or a flat square, where
  the eye is looking.
- **Push out**, **Delete**, **Flip** (the chosen triangles face the other
  way).
- **Cut**: every side of a chosen triangle is cut in two at its middle, so
  that a chosen triangle becomes four. With points chosen and no triangle,
  each side whose two ends are chosen is cut instead. A triangle that is not chosen but
  shares a side with one that is, is cut as far as it must be for no gap to
  be left.
- **Fill**: triangles are made between the chosen points of a surface, three
  or more, in the order they lie round their middle, facing the eye.
- **Copy**: the chosen triangles again in the same place, on points of their
  own, chosen, to be dragged away. **Mirror**: again on the other side of
  the model, left and right, or across the axis a drag is held to. A point
  held by a joint whose name ends in `_l` is held, on the other side, by the
  joint that ends in `_r`.
- **Weld**: chosen points in one place become one point. **Detach**: the
  chosen triangles get points of their own where they shared them, which
  makes the edge between a hard one and lets them come away. **Collapse**:
  the chosen points become one, at their middle.
- **Inset**: a smaller copy of the chosen triangles is set inside them,
  joined to them by a ring of triangles, and chosen, to be pushed out or in.
  **Smooth**: each chosen point is drawn halfway toward the middle of the
  points it shares a side with; again for more. A point on the rim of an
  open shape stays.
- **Joined** chooses all that is joined to what is chosen, and **Nothing**
  lets go of everything.
- **Snap**: the chosen points go to a grid of so many units.
- **Picture**: **Lay** lays the picture on the chosen triangles from the
  side each most faces, sixty-four units of the model to the picture's
  width; the two fields slide it across and down, and size it. With points
  chosen and no triangle, they move the picture at those corners only: it
  can be laid by hand, a corner at a time.
- **Joint**: the buttons go through the model's joints, which are drawn over
  the shape with the one shown marked. In **Joints** (`3`) a click chooses a
  joint and a drag moves it, taking those that hang from it along unless
  that box is cleared; moving a joint does not move the shape, only where
  it is held from. **Add** makes a joint hanging from this one, at the
  middle of what is chosen or a little above it; **Remove** takes this one
  away, and what it held and what hung from it go to the joint it hung
  from; the field beside them renames it. **Hold** has it hold what is
  chosen alone; a share typed in the field, from 0 to 1, has it hold what is
  chosen for so much and what held it before for the rest; **Its own**
  chooses what it holds more than any other joint does.

  A model's animation goes by its joints' names: a joint it does not name
  follows the one it hangs from. A part of a character must keep the joints
  of the others, or the character will not build.
- **Move**, **Scale**, **Turn**: numbers typed and entered. Move is so much
  forward, to the left and up. Scale is one number or three, about the
  middle of what is chosen. Turn is an axis and degrees, as `z 90`.
- **Save** writes `<name>.md5mesh` into the game's folder. A model that has
  no `.md5anim` beside it is given one of a single frame, since a model is
  not loaded without one; a model that has an animation keeps it, and a part
  of a character is given none. **Done** goes back to looking at models;
  with changes not saved it says so, and **Leave without saving** drops
  them.

The shape is drawn with its pictures under a plain light, what is chosen in
orange, with the sides of every triangle drawn over it; a shape of more than
eight thousand triangles is drawn without them. At the middle of what is
chosen are the three axes, forward in red, left in green and up in blue, the
one a drag is held to longer than the others; and under the count of points
and triangles is where what is chosen is and how much room it takes.

A model that is saved is read again where it is loaded: a level running
behind the screen shows the new shape at once. A character built from a part
that has changed must be built again.

Everything the controls do can be done from the console, for a script:
`model_edit shape` and `model_edit new <name>` begin; `model_edit` with
`box`, `prism`, `ball`, `square`, `push`, `delete`, `flip`, `weld`, `lay`,
`cut`, `inset`, `smooth`, `fill`, `copy`, `mirror`, `detach`, `collapse`, `hold`, `all`,
`none`, `joined`, `held`, `undo` or `redo` does that; `points`,
`triangles`, `joints`, `surface <n>`, `joint <n>` and `axis <x|y|z|none>` set how;
`move`, `scale`, `turn`, `snap`, `share`, `slide` and `size` take the
numbers their fields take, and so do `colour`, `rough`, `metal` and `glow`; `choose <surface> <number>` chooses one triangle
or point; `joint_add`, `joint_remove`, `joint_name <name>` and
`joint_move x y z` change joints; `save`, `export`, `done` and `drop` end. For a
character, `character <name>` begins one, and `face add <name>`,
`face remove`, `pose add <line>` and `pose remove` do what their controls
do.

## What is not there yet

- A joint cannot be turned, nor made to hang from another one.
- Where a triangle's corners are on its picture cannot be moved one by one:
  the picture is laid on afresh, slid and sized.
- There is no cutting along a line drawn across triangles, and no rounding
  of an edge.
- A material is shown in its colour only. Its other properties are not
  shown, and none can be changed here.
- A model's joints are not drawn.
- Models that are not triangles on a skeleton or in frames, sprites and the
  models of a map, are not shown.

## Tests

`character_test` covers what the character controls do to a character and
what is built from it. `mesh_edit_test` covers a shape: a box and a prism
that face outward, MD5 written and read back with points on the picture's
seams kept as one, a point held by a turned joint moved and written,
pushing out, deleting, flipping, welding, laying the picture, finding a
triangle by a line, an `.obj` read and written, cutting with no gap left, filling toward the eye,
copying, mirroring with joints changed for those of the other side,
choosing what is joined, detaching, collapsing, snapping, sliding and sizing
the picture, giving points to joints, and one of EVERYLOVE's parts read,
written and read again. The screen itself has no test of its own.
