#!/usr/bin/env python3
"""Fences with holes, on a dedicated server: no window.

Writes a WAD with one fence texture, {grate, 64 by 64: a strand 16 texels
wide along each axis, and a hole 48 by 48. Then a small map, compiled: a room
crossed by a func_detail_fence 4 thick, as the map editor makes a fence prop;
a fence panel of world brush in one corner; and a func_wall 16 thick with the
texture on the face that looks to -x and skip on the rest, as the editor
makes a dynamic prop with one fence face. tests/cutout_test.qs shoots at them
and flies boxes at them.

A shot through a hole goes on and one at a strand stops on it, from in front
and from behind; one steep enough to come to the floor inside a fence's
thickness stops on the floor; and from behind the func_wall, whose fence is
drawn on its front only, a shot at a strand goes through. Boxes 32 wide go
through holes 48 wide, moved as they are or as the map's hulls have them,
from in front, from behind and from inside the fence; at a strand, or one 60
tall whose top reaches the strand along z, they are stopped where the fence
is, as before.

Requires a built engine, quiverscript, fteqcc and the map compiler, the staged
id1 QuakeC sources and local Quake PAK files.
"""
import argparse
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import ROOT, Server, build  # noqa: E402

GRATE = '{grate'
SIZE = 64


def grate_texels(size):
    """Palette indices: 255 is the hole, 15 a strand."""
    return bytes(15 if (x * SIZE // size) < 16 or (y * SIZE // size) < 16 else 255 for y in range(size) for x in range(size))


def wad():
    """A WAD2 with the one miptex lump."""
    mips = [grate_texels(SIZE >> level) for level in range(4)]
    header = GRATE.encode().ljust(16, b'\0') + struct.pack('<II', SIZE, SIZE)
    offsets, at = [], 16 + 8 + 16
    for mip in mips:
        offsets.append(at)
        at += len(mip)
    lump = header + struct.pack('<4I', *offsets) + b''.join(mips)
    directory = struct.pack('<iiibbh', 12, len(lump), len(lump), 0x44, 0, 0) + GRATE.encode().ljust(16, b'\0')
    return b'WAD2' + struct.pack('<ii', 1, 12 + len(lump)) + lump + directory


def box(mins, maxs, texture='wall', faces=None):
    """A brush; `faces` names a texture for some sides: -x, -y, -z, +x, +y, +z."""
    (a, b, c), (x, y, z) = mins, maxs
    planes = [((a, b, c), (a, b + 1, c), (a, b, c + 1)), ((a, b, c), (a, b, c + 1), (a + 1, b, c)), ((a, b, c), (a + 1, b, c), (a, b + 1, c)),
              ((x, y, z), (x, y + 1, z), (x + 1, y, z)), ((x, y, z), (x + 1, y, z), (x, y, z + 1)), ((x, y, z), (x, y, z + 1), (x, y + 1, z))]
    # The first three are the -x, -y and -z sides, the rest +z, +y and +x.
    sides = ['-x', '-y', '-z', '+z', '+y', '+x']
    lines = ['{']
    for side, plane in zip(sides, planes):
        name = (faces or {}).get(side, texture)
        lines.append(' '.join('( %d %d %d )' % p for p in plane) + f' {name} 0 0 0 1 1')
    lines.append('}')
    return '\n'.join(lines)


def level(wad_path):
    # A room from (-256, -384, 0) to (512, 128, 128), walled 16 thick.
    lo, hi, t = (-256, -384, 0), (512, 128, 128), 16
    walls = [
        box((lo[0] - t, lo[1] - t, lo[2] - t), (hi[0] + t, hi[1] + t, lo[2])),  # floor
        box((lo[0] - t, lo[1] - t, hi[2]), (hi[0] + t, hi[1] + t, hi[2] + t)),  # ceiling
        box((lo[0] - t, lo[1] - t, lo[2]), (lo[0], hi[1] + t, hi[2])),
        box((hi[0], lo[1] - t, lo[2]), (hi[0] + t, hi[1] + t, hi[2])),
        box((lo[0], lo[1] - t, lo[2]), (hi[0], lo[1], hi[2])),
        box((lo[0], hi[1], lo[2]), (hi[0], hi[1] + t, hi[2])),
        box((150, 64, 0), (154, 128, 128), GRATE),  # a fence panel of world brush, in the corner
        # A grate shelf, 64 up: a strand along y over x -192 to -176, and
        # one along x over y -272 to -256; a hole from x -176 to -128, y -320 to -272.
        box((-192, -320, 64), (-128, -256, 68), GRATE),
    ]
    fence = box((0, lo[1], lo[2]), (4, hi[1], hi[2]), GRATE)
    one_sided = box((300, lo[1], lo[2]), (316, hi[1], hi[2]), 'skip', {'-x': GRATE})
    return (f'{{\n"classname" "worldspawn"\n"wad" "{wad_path}"\n' + '\n'.join(walls) + '\n}\n'
            '{\n"classname" "func_detail_fence"\n' + fence + '\n}\n'
            '{\n"classname" "func_wall"\n' + one_sided + '\n}\n'
            # Crates for Box3D, 12 wide, dropped on the shelf: over its strand and over its hole.
            '{\n"classname" "prop_movable"\n"targetname" "crate_strand"\n' + box((-190, -302, 90), (-178, -290, 102)) + '\n}\n'
            '{\n"classname" "prop_movable"\n"targetname" "crate_hole"\n' + box((-158, -302, 90), (-146, -290, 102)) + '\n}\n'
            # A grate prop lying on the floor, 4 thick, for Box3D too: a
            # strand along y over x -64 to -48, a hole from x -100 to -64.
            '{\n"classname" "prop_movable"\n"targetname" "grate_prop"\n' + box((-100, -380, 0), (-36, -316, 4), GRATE) + '\n}\n'
            '{\n"classname" "info_player_start"\n"origin" "-200 0 40"\n}\n'
            '{\n"classname" "cutout_test"\n"origin" "-200 64 64"\n}\n'
            # Something on each side of each fence: the compiler fills in, for the hulls, what nothing could reach.
            '{\n"classname" "light"\n"origin" "-100 0 96"\n}\n'
            '{\n"classname" "light"\n"origin" "200 0 96"\n}\n'
            '{\n"classname" "light"\n"origin" "400 0 96"\n}\n')


def fields(text):
    found = {}
    m = re.search(r"\n\s*targetname\s+'?([\w]+)", text)
    if m:
        found['targetname'] = m.group(1)
    for name in ('origin', 'health', 'armorvalue'):
        m = re.search(r"\n" + name + r"\s+'?\s*(-?[\d.]+(?:\s+-?[\d.]+\s+-?[\d.]+)?)'?", text)
        if m:
            values = tuple(float(v) for v in m.group(1).split())
            found[name] = values if len(values) == 3 else values[0]
    return found


def near(a, b, within=0.1):
    return all(abs(x - y) <= within for x, y in zip(a, b))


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
    work = Path(tempfile.mkdtemp(prefix='quiver-cutout-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    build(a, work, ROOT / 'tests/cutout_test.qs', 'quiver_cutout')
    maps = work / 'quiver_cutout' / 'maps'
    maps.mkdir(parents=True, exist_ok=True)
    (maps / 'grate.wad').write_bytes(wad())
    (maps / 'cutout.map').write_text(level(maps / 'grate.wad'))
    made = subprocess.run([str(a.qbsp.resolve()), str(maps / 'cutout.map'), str(maps / 'cutout.bsp')], capture_output=True, text=True)
    if made.returncode or not (maps / 'cutout.bsp').is_file():
        raise RuntimeError('the map did not compile:\n' + (made.stdout + made.stderr)[-2000:])
    server = Server(a.binary, work, 'quiver_cutout')
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command('developer 1', r'.*')
        mark = server.mark()
        server.command('map cutout', r'.*')
        # The boxes set off a second in, at 150 units a second, with 632 units at most to go.
        time.sleep(7.0)
        found = {}
        for entity in range(1, 64):
            text = server.command(f'edict {entity}', r'EDICT|FREE|free|Bad edict')
            m = re.search(r'classname\s+(\w+)', text)
            if m and (m.group(1).startswith('shot_') or m.group(1).startswith('box_')):
                found[m.group(1)] = fields(text)
            elif m and m.group(1) == 'prop_movable':
                f = fields(text)
                found[f.get('targetname', 'prop_movable')] = f
        log = server.text(mark)
    finally:
        server.close()
        shutil.rmtree(work, ignore_errors=True)

    failures = []

    def expect(name, ok, what):
        if name not in found:
            failures.append(f'{name}: not found')
        elif not ok(found[name]):
            failures.append(f'{name}: {what}, but it is {found[name]}')

    through = lambda end: lambda f: f.get('health', 0) >= 0.999 and near(f['origin'], end)  # noqa: E731
    stopped = lambda at: lambda f: f.get('health', 0) < 0.999 and near(f['origin'], at)  # noqa: E731
    expect('shot_hole', through((100, 40, 24)), 'a shot through a hole should go on to its end')
    expect('shot_strand_y', stopped((-0.03, 8, 24)), 'a shot at a strand along y should stop on the fence at x = 0')
    expect('shot_strand_z', stopped((-0.03, 40, 56)), 'a shot at a strand along z should stop on the fence at x = 0')
    expect('shot_back_hole', through((-100, 40, 24)), 'a shot from behind through a hole should go on')
    expect('shot_back_strand', stopped((4.03, 8, 24)), 'a shot from behind at a strand should stop on the fence\'s back at x = 4')
    expect('shot_floor', stopped((2.03, 40, 0.03)), 'a shot down through a hole should stop on the floor inside the fence')
    expect('shot_panel_hole', through((200, 104, 24)), 'a shot through the world brush panel\'s hole should go on')
    expect('shot_panel_strand', stopped((149.97, 72, 24)), 'a shot at the panel\'s strand should stop on it at x = 150')
    expect('shot_wall_hole', through((350, 40, 24)), 'a shot through the func_wall\'s hole should go on')
    expect('shot_wall_strand', stopped((299.97, 8, 24)), 'a shot at the func_wall\'s strand should stop on it at x = 300')
    expect('shot_wall_behind', through((250, 8, 24)), 'from behind, the func_wall\'s fence is not drawn: the shot should go on')
    expect('shot_still', lambda f: f.get('armorvalue', 0) == 0, 'a point inside a fence where it has a hole is not in solid')
    far_wall, near_wall = 512 - 16 - 0.03125, -256 + 16 + 0.03125
    at_fence = -16 - 0.03125
    lane = lambda x: lambda f: abs(f['origin'][0] - x) < 0.2  # noqa: E731
    expect('box_hole', lane(far_wall), f'a box through the holes should reach the far wall, x = {far_wall:.2f}')
    expect('box_strand_y', lane(at_fence), f'a box at a strand along y should stop at the fence, x = {at_fence:.2f}')
    expect('box_strand_z', lane(at_fence), f'a box whose top reaches the strand along z should stop at the fence, x = {at_fence:.2f}')
    expect('box_hole_hull', lane(far_wall), f'a box moved as the hulls have it should go through the holes too, to x = {far_wall:.2f}')
    expect('box_strand_hull', lane(at_fence), f'a box moved as the hulls have it should stop at a strand, x = {at_fence:.2f}')
    expect('box_tall', lane(at_fence), f'a box 60 tall should stop at the fence, x = {at_fence:.2f}')
    expect('box_back_hole', lane(near_wall), f'a box from behind through the holes should reach the near wall, x = {near_wall:.2f}')
    expect('box_back_strand', lane(316 + 16 + 0.03125), 'a box from behind at a strand should stop at the func_wall\'s back, x = 332.03')
    expect('box_inside', lane(far_wall), f'a box begun inside the fence at a hole should not be stuck, and reach x = {far_wall:.2f}')
    expect('box_inside_hull', lane(far_wall), f'a box moved as the hulls have it, begun inside the fence, should reach x = {far_wall:.2f}')
    # The crates' origins start at 0, their brushes 90 up: one rests on the
    # shelf's top, 68, and one falls through the hole to the floor.
    origin = lambda f: f.get('origin', (0.0, 0.0, 0.0))  # noqa: E731
    expect('crate_strand', lambda f: abs(origin(f)[2] - (68 - 90)) < 1.0, 'a crate dropped over the shelf\'s strand should rest on it, its origin at z = -22')
    expect('crate_hole', lambda f: abs(origin(f)[2] - (0 - 90)) < 1.0, 'a crate dropped over the shelf\'s hole should fall through it to the floor, z = -90')
    expect('grate_prop', lambda f: abs(origin(f)[2]) < 1.0, 'the grate prop should lie on the floor where it was')
    expect('shot_prop_hole', stopped((-80, -360, 0.03)), 'a shot down at the grate prop\'s hole should go through it to the floor')
    expect('shot_prop_strand', lambda f: f.get('health', 0) < 0.999 and near(f['origin'], (-56, -360, 4.03), 0.3),
           'a shot down at the grate prop\'s strand should stop on it, z = 4')
    faces = re.findall(r'(\S+): (\d+) cutout faces in (\d+) leaves, for collision', log)
    if not faces:
        failures.append('the cutouts were not found:\n' + log[-1500:])
    if failures:
        raise RuntimeError('\n'.join(failures))
    print(f'PASS: shots through holes go on and shots at strands stop, from in front and behind, at a func_detail_fence, a world brush and a func_wall; '
          f'a shot down through a hole stops on the floor; boxes go through holes they fit and stop at strands, as they are and as the hulls have them, '
          f'begun inside a fence too; Box3D crates rest on a grate shelf\'s strand and fall through its hole, and shots go through a Box3D grate '
          f'prop\'s hole and stop on its strand; cutouts found: ' + ', '.join(f'{m} {n} faces in {l} leaves' for m, n, l in faces))


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
