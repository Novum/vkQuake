#!/usr/bin/env python3
"""Write the textures and the map source of the talking prototype (docs/dialogue.md).

A flat at night: a living room, a nook off it where a physicist has set up
her apparatus, and a hallway north to a bedroom whose door is shut. Three
people stand in it, each a `beloved_person` the game code gives a model and
a dialogue file (Misc/scripts/beloved.qs, Misc/beloved/dialogue).

Run it, then compile the map from Misc with the engine's map tools:

    python3 make_beloved.py
    ../build/vkquake --quiver-map-tool qbsp -bsp2 -nopercent -leaktest -wadpath maps maps/beloved.map beloved/maps/beloved.bsp
    ../build/vkquake --quiver-map-tool vis -threads 4 beloved/maps/beloved.bsp
    ../build/vkquake --quiver-map-tool light -threads 4 -extra beloved/maps/beloved.bsp
"""
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
FLOOR, CEILING, SLAB = 0, 128, 16

# ---- textures: 32 by 32, in colours of Quake's palette ----


def planks(x, y, low, high):
    board = y // 8
    seam = y % 8 == 0 or (x + board * 11) % 32 == 0
    return low if seam else low + 1 + (x * 3 + board * 5 + (x * y) % 3) % (high - low)


def painted(x, y, shades):
    return shades[(x * 7 + y * 13 + (x * y) % 5) % len(shades)]


def tiles(x, y):
    return 4 if x % 16 == 0 or y % 16 == 0 else (8 if (x // 16 + y // 16) % 2 else 39)


def panels(x, y):
    if x % 32 in (0, 31) or y % 16 == 0:
        return 4
    return 10 if (x % 32 in (3, 28) and y % 16 in (3, 12)) else 8 - ((x + y) % 7 == 0)


def door(x, y):
    if 26 <= x <= 28 and 14 <= y <= 17:
        return 107  # a brass knob
    inset = 4 <= x <= 27 and (3 <= y <= 13 or 18 <= y <= 28)
    edge = inset and (x in (4, 27) or y in (3, 13, 18, 28))
    return 20 if edge else 117 if inset else 118


TEXTURES = {
    'wood_floor': lambda x, y: planks(x, y, 116, 121),
    'wall_plaster': lambda x, y: painted(x, y, (164, 164, 163, 166, 164)),
    'ceil_plaster': lambda x, y: painted(x, y, (6, 6, 5, 6, 7)),
    'tech_floor': tiles,
    'tech_metal': panels,
    'wood_door': door,
    'wall_night': lambda x, y: painted(x, y, (35, 37, 35, 35, 39)),
    'sofa_cloth': lambda x, y: 185 if (x + y) % 8 == 0 else 182,
}


def miptex(name, colour):
    levels = []
    for level in range(4):
        side = 32 >> level
        levels.append(bytes(colour(x << level, y << level) for y in range(side) for x in range(side)))
    offsets, offset = [], 40
    for pixels in levels:
        offsets.append(offset)
        offset += len(pixels)
    return struct.pack('<16s6I', name.encode('ascii'), 32, 32, *offsets) + b''.join(levels)


def write_wad(path):
    lumps = [(name, miptex(name, colour)) for name, colour in TEXTURES.items()]
    data, entries, offset = b'', b'', 12
    for name, lump in lumps:
        entries += struct.pack('<iiiBBH16s', offset, len(lump), len(lump), 68, 0, 0, name.encode('ascii'))
        data += lump
        offset += len(lump)
    path.write_bytes(struct.pack('<4sii', b'WAD2', len(lumps), offset) + data + entries)


# ---- the map ----


def box(x0, y0, z0, x1, y1, z1, sides, top=None, bottom=None):
    """An axis-aligned brush: `sides` on its four walls, `top` and `bottom` on the others."""
    planes = [
        (((x1, y1, z0), (x1, y0, z0), (x1, y1, z1)), sides),
        (((x0, y0, z0), (x0, y0, z1), (x1, y0, z0)), sides),
        (((x0, y1, z1), (x0, y1, z0), (x1, y1, z1)), sides),
        (((x0, y0, z1), (x0, y1, z1), (x1, y0, z1)), top or sides),
        (((x0, y1, z0), (x0, y0, z0), (x1, y1, z0)), bottom or sides),
        (((x0, y1, z1), (x0, y0, z1), (x0, y1, z0)), sides),
    ]
    lines = ['{']
    for points, texture in planes:
        lines.append(' '.join('( %d %d %d )' % point for point in points) + ' %s 0 0 0 1 1' % texture)
    lines.append('}')
    return '\n'.join(lines)


# Where there is air, as rectangles on the plan, each with the floor it has and the walls it is seen from inside by.
ROOMS = [
    # x0, y0, x1, y1, floor, walls
    (-256, -192, 256, 192, 'wood_floor', 'wall_plaster'),   # the living room
    (256, -48, 272, 48, 'wood_floor', 'wall_plaster'),      # the way through to the nook
    (272, -128, 528, 128, 'tech_floor', 'tech_metal'),      # the nook, and her apparatus
    (-48, 192, 48, 464, 'wood_floor', 'wall_plaster'),      # the hallway, as far as the bedroom's door and through it
    (-176, 464, 176, 720, 'wood_floor', 'wall_night'),      # the bedroom
]
BOUNDS = (-288, -224, 560, 752)


def room_at(x, y):
    for room in ROOMS:
        if room[0] <= x < room[2] and room[1] <= y < room[3]:
            return room
    return None


def shell():
    """Everything that is not air, cut along every line a room's edge lies on: a floor and a ceiling over each piece of
    air, and a block from the one to the other everywhere else. Nothing can leak: there is no gap to leave."""
    xs = sorted({BOUNDS[0], BOUNDS[2]} | {r[0] for r in ROOMS} | {r[2] for r in ROOMS})
    ys = sorted({BOUNDS[1], BOUNDS[3]} | {r[1] for r in ROOMS} | {r[3] for r in ROOMS})
    brushes = []
    for j in range(len(ys) - 1):
        run = None  # blocks beside each other along x are one block
        for i in range(len(xs) - 1):
            room = room_at(xs[i], ys[j])
            if room:
                brushes.append(box(xs[i], ys[j], FLOOR - SLAB, xs[i + 1], ys[j + 1], FLOOR, 'wall_plaster', top=room[4]))
                brushes.append(box(xs[i], ys[j], CEILING, xs[i + 1], ys[j + 1], CEILING + SLAB, 'wall_plaster', bottom='ceil_plaster'))
            # A block is seen from the room beside it: it takes that room's walls.
            beside = None if room else next((r for r in (room_at(xs[i] - 1, ys[j]), room_at(xs[i + 1], ys[j]), room_at(xs[i], ys[j] - 1), room_at(xs[i], ys[j + 1])) if r), None)
            texture = None if room else (beside[5] if beside else 'wall_plaster')
            if run and run[2] == texture:
                run = (run[0], xs[i + 1], texture)
                continue
            if run:
                brushes.append(box(run[0], ys[j], FLOOR - SLAB, run[1], ys[j + 1], CEILING + SLAB, run[2]))
            run = (xs[i], xs[i + 1], texture) if texture else None
        if run:
            brushes.append(box(run[0], ys[j], FLOOR - SLAB, run[1], ys[j + 1], CEILING + SLAB, run[2]))
    return brushes


def entity(pairs, brushes=()):
    return '{\n' + '\n'.join('"%s" "%s"' % pair for pair in pairs) + ('\n' + '\n'.join(brushes) if brushes else '') + '\n}'


def person(name, file, origin, angle):
    """Someone to talk to. The game code reads these: who they are, their dialogue file, their model, which is a
    character built from characters/<file>.chr, and the box they take up (written as two corners)."""
    return entity([('classname', 'beloved_person'), ('netname', name), ('message', file), ('mdl', 'characters/%s.md5mesh' % file), ('origin', '%d %d %d' % origin),
                   ('angle', str(angle)), ('pos1', '-12 -12 -24'), ('pos2', '12 12 36')])


def main():
    (HERE / 'maps').mkdir(exist_ok=True)
    (HERE / 'beloved/maps').mkdir(parents=True, exist_ok=True)
    write_wad(HERE / 'maps/beloved.wad')
    world = shell()
    # A sofa and a low table in the living room; benches of apparatus and a ring of it in the nook; a bed.
    world += [
        box(-240, -176, 0, -176, -32, 28, 'sofa_cloth'), box(-240, -176, 28, -216, -32, 52, 'sofa_cloth'),
        box(-136, -136, 0, -88, -72, 18, 'wood_door', top='wood_floor'),
        box(288, 96, 0, 512, 120, 36, 'tech_metal'), box(288, -120, 0, 512, -96, 36, 'tech_metal'),
        box(488, -64, 0, 512, 64, 96, 'tech_metal'), box(472, -24, 40, 488, 24, 88, 'tech_metal'),
        box(-152, 592, 0, -56, 704, 22, 'sofa_cloth'), box(-152, 688, 22, -56, 704, 44, 'wood_door'),
    ]
    entities = [entity([('classname', 'worldspawn'), ('message', 'EVERYLOVE'), ('_quiver_script', '1'), ('wad', 'beloved.wad'), ('light', '10')], world)]
    entities.append(entity([('classname', 'info_player_start'), ('origin', '0 -120 24'), ('angle', '90')]))
    # The bedroom's door: a part of the map the game code takes away when it is time.
    entities.append(entity([('classname', 'func_wall'), ('targetname', 'bedroom_door')], [box(-48, 448, 0, 48, 464, 128, 'wood_door')]))
    entities.append(person('Ser Corvin', 'corvin', (-120, 96, 24), 300))
    entities.append(person('Dr. Wren Halloran', 'wren', (416, 0, 24), 180))
    entities.append(person('Yours', 'yours', (40, 624, 24), 250))
    # Lamps: warm ones in the living room, the cold light of the apparatus, a dim hallway and something red in the bedroom.
    for origin, light, colour, reach in (((-128, -64, 100), 340, '1 0.86 0.66', 0.5), ((128, 64, 100), 340, '1 0.86 0.66', 0.5), ((0, -150, 100), 240, '1 0.86 0.66', 0.5),
                                         ((400, 0, 108), 320, '0.62 0.8 1', 0.6), ((0, 320, 100), 220, '1 0.8 0.6', 0.6),
                                         ((0, 592, 96), 260, '0.9 0.3 0.34', 0.5)):
        entities.append(entity([('classname', 'light'), ('origin', '%d %d %d' % origin), ('light', str(light)), ('_color', colour), ('wait', str(reach))]))
    (HERE / 'maps/beloved.map').write_text('// Written by Misc/make_beloved.py; edit that and run it again.\n' + '\n'.join(entities) + '\n')


if __name__ == '__main__':
    main()
