#!/usr/bin/env python3
"""Boxes of a size the map was not cut for, on a dedicated server: no window.

Writes a small map and compiles it: a room with a lintel across it whose
underside is 40 units above the floor, and beyond the lintel, across five
lanes, a clip brush. tests/exact_box_test.qs flies eight boxes at the lintel.

A box 30 tall with the ExactBox component is moved as the box it is: it goes
under the lintel and on to the far wall. The same box without the component is
moved as the 56-tall box the map's hulls were cut for, as Quake has always
done, and is stopped at the lintel. A box 44 tall with the component is too
tall. And five boxes 30 tall with it go under the lintel and are stopped by
the clip brush, which is in the map's hulls and is not drawn; they set off a
little apart so that they come to it at different points in a tick's step.

Three boxes are thin and tall, as a player is with sv_player_width 24 and
sv_player_height 68: the hull the map was cut for is wider than they are and
reaches 8 further on their +x and +y sides. One flown at the far wall goes up
to it, not 8 short; one flown at the clip brush is still stopped by it; and
one dropped beside a low ledge on its +x side falls to the floor rather than
standing on the ledge's edge in the air, which a player did.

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
from smoke_ecs_systems import ROOT, Server, build  # noqa: E402


def box(mins, maxs, texture='wall'):
    (a, b, c), (x, y, z) = mins, maxs
    faces = [((a, b, c), (a, b + 1, c), (a, b, c + 1)), ((a, b, c), (a, b, c + 1), (a + 1, b, c)), ((a, b, c), (a + 1, b, c), (a, b + 1, c)),
             ((x, y, z), (x, y + 1, z), (x + 1, y, z)), ((x, y, z), (x + 1, y, z), (x, y, z + 1)), ((x, y, z), (x, y, z + 1), (x, y + 1, z))]
    lines = ['{']
    for face in faces:
        lines.append(' '.join('( %d %d %d )' % p for p in face) + f' {texture} 0 0 0 1 1')
    lines.append('}')
    return '\n'.join(lines)


def level():
    # A room from (-256, -384, 0) to (512, 128, 128), walled 16 thick.
    lo, hi, t = (-256, -384, 0), (512, 128, 128), 16
    brushes = [
        box((lo[0] - t, lo[1] - t, lo[2] - t), (hi[0] + t, hi[1] + t, lo[2])),  # floor
        box((lo[0] - t, lo[1] - t, hi[2]), (hi[0] + t, hi[1] + t, hi[2] + t)),  # ceiling
        box((lo[0] - t, lo[1] - t, lo[2]), (lo[0], hi[1] + t, hi[2])),
        box((hi[0], lo[1] - t, lo[2]), (hi[0] + t, hi[1] + t, hi[2])),
        box((lo[0], lo[1] - t, lo[2]), (hi[0], lo[1], hi[2])),
        box((lo[0], hi[1], lo[2]), (hi[0], hi[1] + t, hi[2])),
        box((0, lo[1], 40), (64, hi[1], hi[2])),  # the lintel
        box((200, lo[1], lo[2]), (216, -64, hi[2]), 'clip'),  # what is not drawn, across five lanes
        box((400, lo[1], lo[2]), (hi[0], -300, 32)),  # a low ledge past the clip brush, its face at x = 400
    ]
    return ('{\n"classname" "worldspawn"\n' + '\n'.join(brushes) + '\n}\n'
            '{\n"classname" "info_player_start"\n"origin" "-200 0 40"\n}\n'
            '{\n"classname" "exact_box_test"\n"origin" "-200 64 64"\n}\n'
            # Something beyond the lintel, as a room has that is lit: the compiler fills in, for a standing
            # player's hull, whatever nothing in the map could reach standing, and a clip brush in there is lost.
            '{\n"classname" "light"\n"origin" "300 0 96"\n}\n')


def origin(text):
    found = re.search(r"\norigin\s+'\s*(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)", text)
    return tuple(float(v) for v in found.groups()) if found else None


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
    work = Path(tempfile.mkdtemp(prefix='quiver-exact-box-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    build(a, work, ROOT / 'tests/exact_box_test.qs', 'quiver_exact_box')
    maps = work / 'quiver_exact_box' / 'maps'
    maps.mkdir(parents=True, exist_ok=True)
    (maps / 'exactbox.map').write_text(level())
    made = subprocess.run([str(a.qbsp.resolve()), str(maps / 'exactbox.map'), str(maps / 'exactbox.bsp')], capture_output=True, text=True)
    if made.returncode or not (maps / 'exactbox.bsp').is_file():
        raise RuntimeError('the map did not compile:\n' + (made.stdout + made.stderr)[-2000:])
    server = Server(a.binary, work, 'quiver_exact_box')
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command('developer 1', r'.*')
        mark = server.mark()
        server.command('map exactbox', r'.*')
        # The boxes set off a second in, at 150 units a second, with 616 units to the far wall.
        time.sleep(7.0)
        where = {}
        for entity in range(1, 48):
            text = server.command(f'edict {entity}', r'EDICT|FREE|free|Bad edict')
            for name in ('flyer_exact', 'flyer_plain', 'flyer_tall', 'flyer_clip0', 'flyer_clip1', 'flyer_clip2', 'flyer_clip3', 'flyer_clip4',
                         'thin_wall', 'thin_clip', 'thin_ledge'):
                if name in text:
                    where[name] = origin(text)
        if len(where) != 11:
            raise RuntimeError(f'expected eleven boxes, found {where}:\n' + server.text(mark)[-1500:])
        exact, plain, tall = (where[name] for name in ('flyer_exact', 'flyer_plain', 'flyer_tall'))
        clips = [where[f'flyer_clip{n}'][0] for n in range(5)]
        # A box reaches 16 ahead of its middle. The lintel's near face is at x = 0, the far wall at 512, the clip brush at 200.
        if not (-16.2 <= plain[0] <= -15.9) or not (-16.2 <= tall[0] <= -15.9):
            raise RuntimeError(f'the boxes that should have been stopped at the lintel are at {plain} and {tall}')
        if not (495.8 <= exact[0] <= 496.1) or abs(exact[2] - 24.5) > 0.01 or abs(exact[1] - 96) > 0.01:
            raise RuntimeError(f'the box that is moved as it is did not go under the lintel to the far wall: it is at {exact}')
        if not all(183.8 <= x <= 184.1 for x in clips):
            raise RuntimeError(f'the boxes in the lanes with the clip brush are at x = {clips}: each should have gone under the lintel and stopped at the brush')
        thin_wall, thin_clip, thin_ledge = (where[name] for name in ('thin_wall', 'thin_clip', 'thin_ledge'))
        # A thin box reaches 12 ahead of its middle: the far wall stops it at 500, and its hull's box would at 492.
        if not (499.8 <= thin_wall[0] <= 500.1):
            raise RuntimeError(f'the thin, tall box flown at the far wall is at {thin_wall}: it should be up to the wall at x = 500')
        # Its hull's box reaches 20 ahead: the clip brush at 200 stops it at 180, short of where the box itself would touch.
        if not (179.8 <= thin_clip[0] <= 188.1):
            raise RuntimeError(f'the thin, tall box flown at the clip brush is at {thin_clip}: the clip brush should have stopped it')
        if abs(thin_ledge[2] - 24) > 0.1 or abs(thin_ledge[0] - 387) > 0.01:
            raise RuntimeError(f'the thin, tall box dropped beside the ledge is at {thin_ledge}: it should have fallen to the floor, z = 24')
        pieces = re.search(r'exactbox\.bsp: (\d+) pieces of (\d+) planes', server.text(mark))
        if not pieces or int(pieces.group(1)) < 8:
            raise RuntimeError('the map was not made into pieces:\n' + server.text(mark)[-1500:])
    finally:
        server.close()
    print(f'PASS: a box 30 tall moved as it is went under a lintel 40 up to the far wall, x = {exact[0]:.1f}; the same box moved as the map was cut for, and one 44 tall, '
          f'were stopped at the lintel, x = {plain[0]:.1f} and {tall[0]:.1f}; five were stopped past the lintel by a clip brush, x = {min(clips):.1f} to {max(clips):.1f}; '
          f'a thin, tall box went up to the far wall, x = {thin_wall[0]:.1f}, was stopped by the clip brush, x = {thin_clip[0]:.1f}, and fell past a ledge to the floor, '
          f'z = {thin_ledge[2]:.1f}; the map is {pieces.group(1)} pieces of {pieces.group(2)} planes')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
