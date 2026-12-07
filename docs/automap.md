# The map

While `Tab` is held the screen shows the level in 3D: seen from above and
behind the player, turning with them, over a black screen. Looking down
tilts it towards straight down and looking up towards the level seen from
the side, so turning and looking about turn the map about. Everything
higher than a little above the player's head is cut away, so the floor they
stand on shows with its walls round it, and the floors below show further
off and darker. A level built over another does not hide it, as one drawn
straight down would.

- Floors are a dark violet.
- Walls are red, all of them: outer walls, pillars, the wall over a
  doorway. The side of a wall that faces the viewer is drawn faintly, so the
  rooms read as boxes; the far side is left out so that one can see into
  them.
- Yellow is the edge of a floor one can drop from to a lower one: the top
  of a ledge, the rim of a stairwell, the top of a lift. It shows only
  below the cut, where the edge is really there.
- Stairs are a run of close red lines.
- Doors, lifts and other moving brushes are drawn where they are now.
- A static model whose **On the map** box is ticked in the editor (a sign,
  a logo, a landmark) is drawn whole while its foot is below the cut, the
  way the walls are: its sides facing the viewer faintly, and lines along
  its outline, its sharp edges and its border. It is a pale grey, or the
  colour given under the box (**Map colour**, red, green and blue).
- The player is a green square with a dot in it and a mark the way they
  face, in the middle of the screen.

The status bar stays over the map, with the kills, secrets and time the
scores key shows.

## Keys

`Tab` is `+showscores`, and `+showscores` shows the map as well as the
scores, so a saved configuration that binds `Tab` to it (as Quake's own does)
needs no change. In deathmatch it shows the scores alone. `+automap` shows
the map alone, and can be bound to a key of its own (**Options > Controls >
Map**).

## Settings

| Cvar | Default | Does |
| --- | --- | --- |
| `scr_automap` | `1` | `1`: the scores key shows the map too, but not in deathmatch. `2`: in deathmatch too, under the scores. `0`: only `+automap` shows it. |
| `scr_automap_range` | `1536` | How much of the level the screen shows, in world units from top to bottom. |
| `scr_automap_pitch` | `50` | How far above the horizon the level is seen from while the player looks level, in degrees. `90` is straight down, as a flat map. |
| `scr_automap_look` | `1` | `1` tilts the map as the player looks up and down, a degree for a degree, from 5 degrees above the horizon to straight down. `0` keeps it at `scr_automap_pitch`. |
| `scr_automap_rotate` | `1` | `1` turns the map with the player, what is ahead of them up the screen. `0` keeps north up. |
| `scr_automap_cut` | `96` | Nothing higher than this above the player's feet is drawn. |
| `scr_automap_depth` | `768` | How far below the player's feet the level is still drawn, darker the further down. |

## Where it comes from

The map is made from the level's BSP when it is first shown, so every map
has one, whatever it was built with (`Quake/automap.c`, tested by
`tests/automap_test.c`; drawn by `Quake/cl_automap.c`). A face facing up is
a floor and one facing sideways a wall; ceilings are left out, and so are
sky and water. What a wall is, is asked of the BSP: with room behind it
above its top it is a drop, whose top is drawn yellow; with room behind it
below its bottom only it is a lintel; with neither it is solid. A drop no
higher than a step with another such step behind it is a stair.

A compiler cuts a tall wall into pieces, often where it passes the height of
a floor elsewhere in the level; the edges where two pieces of one wall meet
are not drawn, so a wall reads as one sheet. Nor is the top of a wall where
it meets a ceiling: a sector map's floor can be as thin as nothing, and the
rooms under it would draw their walls' tops on it. A wall's top is drawn
where the view cuts it, at a drop, and on stairs and moving brushes; where
the view cuts a wall that faces away from it, whose face is not drawn, only
its foot is.

A marked model is drawn from the triangles its placement was compiled with
([Compiled static models](static-models.md)), so it needs no model loaded,
and moves only when the map is played again. Its outline is the edges of
its mesh where it turns from facing the viewer to facing away, wherever two
of its faces meet at more than 50 degrees, and wherever the mesh ends;
corners less than a sixteenth of a unit apart count as one, so a mesh cut
along its texture's seams has no lines there. Other entities cannot be
marked: brush entities are drawn already, and point entities are not.

Because it is the compiled level, a wall between two rooms is two lines,
one on each side, as thick as the wall; and the sector editor's own splits
of a room, where nothing is built, do not show.
