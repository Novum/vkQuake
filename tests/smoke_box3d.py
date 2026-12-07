#!/usr/bin/env python3
"""Props moved by Box3D, on a dedicated server: no window.

Writes a small map and compiles it: a room, a crate in the air above the
floor, another above that one, and a train going up and down with a third
crate on it. Each crate is a map's prop_movable, which the engine gives to
Box3D (sv_box3d 1). tests/box3d_test.qs flies a box at the first crate once
it has fallen, and fires a shot along its side.

The first crate falls to the floor and rests there, upright. The second
falls onto the first and rests on it: a stack. The flown box is stopped at
the first crate's side, a sixth of a unit off it, and the shot meets the
side. The third crate rides the train up and down, its bottom on the train's
top all the way, and stays on it.

Requires a built engine, quiverscript, fteqcc and the map compiler, the staged
id1 QuakeC sources and local Quake PAK files.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import Server, build  # noqa: E402
from smoke_exact_box import box  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def entity(fields, *brushes):
    lines = ['{'] + [f'"{k}" "{v}"' for k, v in fields.items()] + list(brushes) + ['}']
    return '\n'.join(lines)


def level():
    # A room from (-512, -512, 0) to (512, 512, 256), walled 16 thick.
    lo, hi, t = (-512, -512, 0), (512, 512, 256), 16
    world = [
        box((lo[0] - t, lo[1] - t, lo[2] - t), (hi[0] + t, hi[1] + t, lo[2])),
        box((lo[0] - t, lo[1] - t, hi[2]), (hi[0] + t, hi[1] + t, hi[2] + t)),
        box((lo[0] - t, lo[1] - t, lo[2]), (lo[0], hi[1] + t, hi[2])),
        box((hi[0], lo[1] - t, lo[2]), (hi[0] + t, hi[1] + t, hi[2])),
        box((lo[0], lo[1] - t, lo[2]), (hi[0], lo[1], hi[2])),
        box((lo[0], hi[1], lo[2]), (hi[0], hi[1] + t, hi[2])),
    ]
    return '\n'.join([
        entity({'classname': 'worldspawn'}, *world),
        entity({'classname': 'info_player_start', 'origin': '-400 -400 24'}),
        entity({'classname': 'box3d_test', 'origin': '-400 400 64'}),
        entity({'classname': 'light', 'origin': '0 0 200'}),
        # *1: a crate 160 above the floor; *2: one above that.
        entity({'classname': 'prop_movable'}, box((0, -16, 160), (32, 16, 192))),
        entity({'classname': 'prop_movable'}, box((0, -16, 220), (32, 16, 252))),
        # *3: a train 64 square and 16 thick, going between the floor and 96 up and waiting 2 seconds at each.
        entity({'classname': 'func_train', 'target': 'p1', 'speed': '50'}, box((-32, 200, 0), (32, 264, 16))),
        entity({'classname': 'path_corner', 'targetname': 'p1', 'target': 'p2', 'wait': '2', 'origin': '-32 200 0'}),
        entity({'classname': 'path_corner', 'targetname': 'p2', 'target': 'p1', 'wait': '2', 'origin': '-32 200 96'}),
        # *4: a crate on the train.
        entity({'classname': 'prop_movable'}, box((-16, 216, 16), (16, 248, 48))),
    ]) + '\n'


def fields(text):
    """Each entity an `edict` command printed: its number and fields."""
    found = {}
    for block in re.split(r'\nEDICT\s+', '\n' + text)[1:]:
        number = int(re.match(r'(\d+)', block).group(1))
        values = {}
        for name, value in re.findall(r"\n(\w+)\s+(.*)", block):
            values[name] = value.strip().strip("'")
        found[number] = values
    return found


def vector(text):
    return tuple(float(v) for v in text.split())


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--basedir', type=Path, required=True, help='a directory with Quake PAK files, or one with an id1 folder')
    p.add_argument('--quiverscript', type=Path, required=True)
    p.add_argument('--qcc', type=Path, required=True)
    p.add_argument('--qc-source', type=Path, required=True)
    p.add_argument('--qbsp', type=Path, required=True, help='the map compiler the build makes, quiver-qbsp')
    a = p.parse_args()
    a.binary = a.binary.resolve()
    a.quiverscript = a.quiverscript.resolve()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-box3d-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    build(a, work, ROOT / 'tests/box3d_test.qs', 'quiver_box3d')
    game = work / 'quiver_box3d'
    maps = game / 'maps'
    maps.mkdir(parents=True, exist_ok=True)
    (maps / 'box3d.map').write_text(level())
    made = subprocess.run([str(a.qbsp.resolve()), str(maps / 'box3d.map'), str(maps / 'box3d.bsp')], capture_output=True, text=True)
    if made.returncode or not (maps / 'box3d.bsp').is_file():
        raise RuntimeError('the map did not compile:\n' + (made.stdout + made.stderr)[-2000:])
    server = Server(a.binary, work, 'quiver_box3d')
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command('developer 1', r'.*')
        mark = server.mark()
        server.command('map box3d', r'.*')
        server.wait_for(r'Box3D: maps/box3d\.bsp is \d+ shapes', mark, timeout=60)
        # Which entity is which: the props and the train by their models.
        listing = fields(''.join(server.command(f'edict {n}', r'EDICT|FREE|free|Bad edict') + '\n' for n in range(1, 40)))
        number = {values.get('model'): n for n, values in listing.items() if values.get('model', '').startswith('*')}
        if not all(m in number for m in ('*1', '*2', '*3', '*4')):
            raise RuntimeError(f'the props and the train were not all found: {number}')
        # The train and the crate on it, read in the same frame, over its trip up and back down.
        (game / 'sample.cfg').write_text(f'edict {number["*3"]}\nedict {number["*4"]}\necho sample-done\n')
        rides = []
        for _ in range(24):
            text = server.command('exec sample.cfg', r'sample-done')
            got = fields(text)
            train, crate = got.get(number['*3']), got.get(number['*4'])
            if train and crate:
                rides.append((vector(train.get('origin', '0 0 0')), vector(crate.get('origin', '0 0 0')), vector(crate.get('angles', '0 0 0'))))
            time.sleep(0.4)
        heights = [train[2] for train, _, _ in rides]
        if len(rides) < 20 or max(heights) - min(heights) < 80:
            raise RuntimeError(f'the train did not go up and down: it was at {heights}')
        gaps = []
        for train, crate, angles in rides:
            # The crate's bottom is 16 above its origin, the train's top 16 above its own.
            gap = (crate[2] + 16) - (train[2] + 16)
            gaps.append(gap)
            if not (-0.5 <= gap <= 2.5) or abs(crate[0]) > 4 or abs(crate[1]) > 4 or max(abs(v) for v in angles) > 3:
                raise RuntimeError(f'the crate on the train came off it: with the train at {train} it was at {crate}, turned {angles}; '
                                   f'its bottom {gap:.2f} off the train\'s top')
        listing = fields(''.join(server.command(f'edict {n}', r'EDICT|FREE|free|Bad edict') + '\n' for n in range(1, 48)))
        first = vector(listing[number['*1']].get('origin', '0 0 0'))
        second = vector(listing[number['*2']].get('origin', '0 0 0'))
        flyer = next((vector(v['origin']) for v in listing.values() if v.get('classname') == 'box3d_flyer'), None)
        shot = next((vector(v['origin']) for v in listing.values() if v.get('classname') == 'box3d_shot'), None)
        # The first crate was 160 up: on the floor its origin is 160 down. The second, 220 up, rests on it, 32 up: 188 down.
        if abs(first[2] + 160) > 0.5 or abs(first[0]) > 1 or abs(first[1]) > 1:
            raise RuntimeError(f'the first crate did not fall to the floor: it is at {first}')
        if abs(second[2] + 188) > 0.75 or abs(second[0]) > 2 or abs(second[1]) > 2:
            raise RuntimeError(f'the second crate is not stacked on the first: it is at {second}')
        if not flyer or not (-16.4 <= flyer[0] <= -16.0):
            raise RuntimeError(f'the box flown at the first crate\'s side, at x = 0, is at {flyer}: it should be stopped 16 and a little short of it')
        if not shot or not (-0.1 <= shot[0] <= 0.0):
            raise RuntimeError(f'the shot along the crate\'s side, at x = 0, ended at {shot}')
        stats = server.command('box3d_stats', r'Box3D:.*')
        shapes = re.search(r'the map is (\d+) shapes', stats)
        if not shapes or int(shapes.group(1)) < 6:
            raise RuntimeError('the map was not made into shapes:\n' + stats)
        resting = server.command(f'box3d_stats {number["*2"]}', r'entity \d+ is .*')
        if 'asleep' not in resting:
            raise RuntimeError('the stacked crate is not at rest:\n' + resting)
    finally:
        server.close()
    print(f'PASS: a crate fell 160 to the floor, z = {first[2]:.2f}; another fell onto it and rests there asleep, z = {second[2]:.2f}; a box flown at the '
          f'first was stopped at x = {flyer[0]:.2f} and a shot met its side at x = {shot[0]:.3f}; a crate rode a train {max(heights) - min(heights):.0f} up and '
          f'back down on its top, {min(gaps):.1f} to {max(gaps):.1f} off it; the map is {shapes.group(1)} shapes')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
