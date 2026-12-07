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
- Solid walls are red: an outer wall, the side of a pillar. The side of a
  wall that faces the viewer is drawn faintly, so the rooms read as boxes;
  the far side is left out so that one can see into them.
- Ledges are yellow: a drop to a lower floor, or a lintel over a doorway or
  any lower ceiling, where one can see from one side to the other.
- Stairs are a run of close red lines.
- Doors, lifts and other moving brushes are yellow, where they are now.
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
sky and water. Whether a wall is solid or a ledge is asked of the BSP: is
there room behind it above its top or below its bottom? A ledge no higher
than a step with another such step behind it is a stair.

Because it is the compiled level, a wall between two rooms is two lines,
one on each side, as thick as the wall; and the sector editor's own splits
of a room, where nothing is built, do not show.
