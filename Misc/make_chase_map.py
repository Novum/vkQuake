#!/usr/bin/env python3
"""Write the source of the navigation showcase level, maps/ecschase.map.

A hall of 3072 by 2304 units: rows of pillars, three long walls with gaps
set apart from each other so that the way through winds, and a raised deck
in the north-east reached by stairs on one side and a ramp on the other. The
player starts in the south-west corner; the 8192 markers the level asks the
engine for are placed and sent after the player by the game code
(Misc/scripts/ecs_chase.qs).

Compile it from Misc with the engine's map tools:

    ../build/vkquake --quiver-map-tool qbsp -bsp2 -nopercent -leaktest -wadpath . maps/ecschase.map vq_pak/maps/ecschase.bsp
    ../build/vkquake --quiver-map-tool vis -threads 4 vq_pak/maps/ecschase.bsp
    ../build/vkquake --quiver-map-tool light -threads 4 vq_pak/maps/ecschase.bsp
"""
from pathlib import Path

TEXTURE = 'stone1 0 0 0 1 1'
HALF_X, HALF_Y, HEIGHT, WALL = 1536, 1152, 384, 32


def box(x0, y0, z0, x1, y1, z1):
    """An axis-aligned brush, its six planes wound as the map tools expect."""
    planes = [
        ((x1, y1, z0), (x1, y0, z0), (x1, y1, z1)),
        ((x0, y0, z0), (x0, y0, z1), (x1, y0, z0)),
        ((x0, y1, z1), (x0, y1, z0), (x1, y1, z1)),
        ((x0, y0, z1), (x0, y1, z1), (x1, y0, z1)),
        ((x0, y1, z0), (x0, y0, z0), (x1, y1, z0)),
        ((x0, y1, z1), (x0, y0, z1), (x0, y1, z0)),
    ]
    return brush(planes)


def ramp(x0, y0, z0, x1, y1, z1):
    """A wedge rising along +y from z0 at y0 to z1 at y1."""
    planes = [
        ((x1, y1, z0), (x1, y0, z0), (x1, y1, z1)),            # +x
        ((x0, y1, z1), (x0, y1, z0), (x1, y1, z1)),            # +y, the tall end
        ((x0, y0, z0), (x0, y1, z1), (x1, y0, z0)),            # the slope
        ((x0, y1, z0), (x0, y0, z0), (x1, y1, z0)),            # -z
        ((x0, y1, z1), (x0, y0, z0), (x0, y1, z0)),            # -x
    ]
    return brush(planes)


def brush(planes):
    lines = ['{']
    for plane in planes:
        lines.append(' '.join('( %d %d %d )' % point for point in plane) + ' ' + TEXTURE)
    lines.append('}')
    return '\n'.join(lines)


def main():
    brushes = [
        box(-HALF_X - WALL, -HALF_Y - WALL, -WALL, HALF_X + WALL, HALF_Y + WALL, 0),               # floor
        box(-HALF_X - WALL, -HALF_Y - WALL, HEIGHT, HALF_X + WALL, HALF_Y + WALL, HEIGHT + WALL),  # ceiling
        box(-HALF_X - WALL, -HALF_Y - WALL, 0, -HALF_X, HALF_Y + WALL, HEIGHT),
        box(HALF_X, -HALF_Y - WALL, 0, HALF_X + WALL, HALF_Y + WALL, HEIGHT),
        box(-HALF_X, -HALF_Y - WALL, 0, HALF_X, -HALF_Y, HEIGHT),
        box(-HALF_X, HALF_Y, 0, HALF_X, HALF_Y + WALL, HEIGHT),
    ]
    # Long walls across the hall, each with one gap, at different places.
    for x, gap in ((-768, -704), (0, 512), (768, -256)):
        brushes.append(box(x - 16, -HALF_Y, 0, x + 16, gap - 128, 192))
        brushes.append(box(x - 16, gap + 128, 0, x + 16, HALF_Y, 192))
    # Pillars between them.
    for x in (-1152, -384, 384, 1152):
        for y in (-768, -256, 256, 768):
            if x == 1152 and y == 768:
                continue  # the deck stands here
            brushes.append(box(x - 48, y - 48, 0, x + 48, y + 48, HEIGHT))
    # The deck: 96 high, stairs up its west side, a ramp up its south side.
    deck = (896, 512, 1408, 1024)
    brushes.append(box(deck[0], deck[1], 0, deck[2], deck[3], 96))
    for step in range(6):
        brushes.append(box(deck[0] - 32 * (6 - step), deck[1] + 128, 0, deck[0] - 32 * (5 - step), deck[3] - 128, 16 * (step + 1)))
    brushes.append(ramp(deck[0] + 128, deck[1] - 256, 0, deck[2] - 128, deck[1], 96))
    entities = ['{\n"classname" "worldspawn"\n"message" "Navigation: 8192 entities after you"\n"_quiver_ecs_stress" "8192"\n"wad" "editor_defaults.wad"\n' +
                '\n'.join(brushes) + '\n}']
    entities.append('{\n"classname" "info_player_start"\n"origin" "-1408 -1024 32"\n"angle" "45"\n}')
    for x in range(-1280, 1281, 512):
        for y in range(-896, 897, 448):
            entities.append('{\n"classname" "light"\n"origin" "%d %d 320"\n"light" "420"\n"wait" "0.6"\n}' % (x, y))
    here = Path(__file__).resolve().parent
    (here / 'maps/ecschase.map').write_text(
        '// Written by Misc/make_chase_map.py; edit that and run it again.\n' + '\n'.join(entities) + '\n')


if __name__ == '__main__':
    main()
