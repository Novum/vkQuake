#!/usr/bin/env python3
"""MD5 models read again while a dedicated server runs: no window.

Compiles a small room and puts a crate in it as a compiled static model (the
map's Q_STATIC_MODELS lump, as the editor writes it for quiver_static_model),
whose collision is made of the crate's triangles. Then rewrites the crate's
files under the running server:

- a bigger crate with a second joint, written in two halves a little apart, as
  a tool that writes a file in pieces does: the server waits for the file to be
  left alone and reads it once, whole. model_info shows the new triangles,
  joints and bounds, and the game's own trace (static_models_trace) meets the
  new crate's face where the old one's was not;
- a file cut short, and an .md5anim with fewer frames than it says it has: the
  crate is kept as it was, collision and all;
- an animation of four frames: refused, since the map draws its static models
  from one frame and collides with that frame's shape;
- with model_hotreload 0 nothing is read, and model_reload reads it when asked.

An animated model that no map places, with its joints going from two to three
and its frames from four to six, is read again too.

Requires a built engine, the map compiler and local Quake PAK files (the id1
progs.dat runs the map).
"""
import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import Server  # noqa: E402

GAME = 'quiver_model_reload'
CRATE = 'progs/crate.md5mesh'
WALKER = 'progs/walker.md5mesh'
PLACE = (128.0, 0.0, 0.0)  # where the map puts the crate


def brush(mins, maxs, texture='wall'):
    (a, b, c), (x, y, z) = mins, maxs
    faces = [((a, b, c), (a, b + 1, c), (a, b, c + 1)), ((a, b, c), (a, b, c + 1), (a + 1, b, c)), ((a, b, c), (a + 1, b, c), (a, b + 1, c)),
             ((x, y, z), (x, y + 1, z), (x + 1, y, z)), ((x, y, z), (x + 1, y, z), (x, y, z + 1)), ((x, y, z), (x, y, z + 1), (x, y + 1, z))]
    return '{\n' + '\n'.join(' '.join('( %d %d %d )' % p for p in face) + f' {texture} 0 0 0 1 1' for face in faces) + '\n}'


def level():
    lo, hi, t = (-256, -256, 0), (512, 256, 128), 16
    brushes = [
        brush((lo[0] - t, lo[1] - t, lo[2] - t), (hi[0] + t, hi[1] + t, lo[2])),
        brush((lo[0] - t, lo[1] - t, hi[2]), (hi[0] + t, hi[1] + t, hi[2] + t)),
        brush((lo[0] - t, lo[1] - t, lo[2]), (lo[0], hi[1] + t, hi[2])),
        brush((hi[0], lo[1] - t, lo[2]), (hi[0] + t, hi[1] + t, hi[2])),
        brush((lo[0], lo[1] - t, lo[2]), (hi[0], lo[1], hi[2])),
        brush((lo[0], hi[1], lo[2]), (hi[0], hi[1] + t, hi[2])),
    ]
    return ('{\n"classname" "worldspawn"\n' + '\n'.join(brushes) + '\n}\n'
            '{\n"classname" "info_player_start"\n"origin" "-200 0 24"\n}\n'
            '{\n"classname" "light"\n"origin" "0 0 96"\n}\n')


# A box's corners are numbered x + 2y + 4z; its faces, two triangles each.
QUADS = ((0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5))


def corners(lo, hi):
    return [(hi[0] if i & 1 else lo[0], hi[1] if i & 2 else lo[1], hi[2] if i & 4 else lo[2]) for i in range(8)]


def box_triangles(lo, hi):
    c = corners(lo, hi)
    return [(c[a], c[b], c[d]) for a, b, _, d in QUADS] + [(c[b], c[cc], c[d]) for _, b, cc, d in QUADS]


def md5mesh(joints, boxes):
    """joints: (name, parent, absolute position); boxes: (mins, maxs, joint). Joints are not turned."""
    verts, tris, weights = [], [], []
    for lo, hi, joint in boxes:
        base = len(verts)
        for corner in corners(lo, hi):
            at = joints[joint][2]
            weights.append((joint, tuple(corner[k] - at[k] for k in range(3))))
            verts.append(len(weights) - 1)
        for a, b, c, d in QUADS:
            tris += [(base + a, base + b, base + d), (base + b, base + c, base + d)]
    lines = ['MD5Version 10', 'commandline ""', '', f'numJoints {len(joints)}', 'numMeshes 1', '', 'joints {']
    lines += [f'\t"{name}" {parent} ( {p[0]:g} {p[1]:g} {p[2]:g} ) ( 0 0 0 )' for name, parent, p in joints]
    lines += ['}', '', 'mesh {', '\tshader "progs/crate_00"', f'\tnumverts {len(verts)}']
    lines += [f'\tvert {i} ( {(i % 2) * 0.5:g} {(i // 2 % 2) * 0.5:g} ) {w} 1' for i, w in enumerate(verts)]
    lines += [f'\tnumtris {len(tris)}'] + [f'\ttri {i} {a} {b} {c}' for i, (a, b, c) in enumerate(tris)]
    lines += [f'\tnumweights {len(weights)}']
    lines += [f'\tweight {i} {j} 1 ( {p[0]:g} {p[1]:g} {p[2]:g} )' for i, (j, p) in enumerate(weights)]
    lines += ['}', '']
    return '\n'.join(lines)


def md5anim(joints, frames, written=None):
    """The last joint rises a unit a frame; every other stays where it is bound. `written` frames, if fewer, are there."""
    moving = len(joints) > 1
    lines = ['MD5Version 10', 'commandline ""', '', f'numFrames {frames}', f'numJoints {len(joints)}', 'frameRate 10',
             f'numAnimatedComponents {3 if moving else 0}', '', 'hierarchy {']
    for index, (name, parent, _) in enumerate(joints):
        animated = moving and index == len(joints) - 1
        lines.append(f'\t"{name}" {parent} {7 if animated else 0} 0')
    lines += ['}', '', 'bounds {'] + ['\t( -64 -64 0 ) ( 64 64 96 )'] * frames + ['}', '', 'baseframe {']
    for name, parent, p in joints:
        at = joints[parent][2] if parent >= 0 else (0, 0, 0)
        lines.append(f'\t( {p[0] - at[0]:g} {p[1] - at[1]:g} {p[2] - at[2]:g} ) ( 0 0 0 )')
    lines += ['}', '']
    for frame in range(frames if written is None else written):
        lines.append(f'frame {frame} {{')
        if moving:
            name, parent, p = joints[-1]
            at = joints[parent][2]
            lines.append(f'\t{p[0] - at[0]:g} {p[1] - at[1]:g} {p[2] - at[2] + frame:g}')
        lines += ['}', '']
    return '\n'.join(lines)


def qsm_lump(model, place, triangles):
    record = model.encode().ljust(256, b'\0')
    record += struct.pack('<3f3ff4I', *place, 0, 0, 0, 1.0, 0, 1, 0, len(triangles))  # skin 0, collision on
    data = struct.pack('<4I', 1, 1, len(triangles), 300) + record
    for triangle in triangles:
        data += struct.pack('<9f', *[c + place[k] for corner in triangle for k, c in enumerate(corner)])
    return data


def attach_bspx(bsp, name, lump):
    """The BSP with a BSPX lump of that name, as QSM_AttachNamedBSPX writes it: other lumps kept."""
    end = 124
    for i in range(15):
        offset, length = struct.unpack_from('<2I', bsp, 4 + 8 * i)
        end = max(end, offset + length)
    base = (end + 3) & ~3
    lumps = []
    if len(bsp) >= base + 8 and bsp[base:base + 4] == b'BSPX':
        (count,) = struct.unpack_from('<I', bsp, base + 4)
        for i in range(count):
            entry = bsp[base + 8 + 32 * i: base + 40 + 32 * i]
            offset, length = struct.unpack_from('<2I', entry, 24)
            if entry[:24].rstrip(b'\0') != name.encode():
                lumps.append((entry[:24], bsp[offset:offset + length]))
    lumps.append((name.encode().ljust(24, b'\0'), lump))
    out = bytearray(bsp[:base].ljust(base, b'\0'))
    out += b'BSPX' + struct.pack('<I', len(lumps))
    offset = base + 8 + 32 * len(lumps)
    directory, payload = bytearray(), bytearray()
    for lump_name, data in lumps:
        directory += lump_name + struct.pack('<2I', offset, len(data))
        padded = data + b'\0' * ((4 - len(data) % 4) % 4)
        payload += padded
        offset += len(padded)
    return bytes(out + directory + payload)


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--basedir', type=Path, required=True, help='a directory with Quake PAK files, or one with an id1 folder')
    p.add_argument('--qbsp', type=Path, required=True, help='the map compiler the build makes, quiver-qbsp')
    p.add_argument('--log', type=Path, help='write all the server printed here')
    a = p.parse_args()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-model-reload-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    game = work / GAME
    progs, maps = game / 'progs', game / 'maps'
    progs.mkdir(parents=True)
    maps.mkdir()

    one = [('origin', -1, (0, 0, 0))]
    two = one + [('lid', 0, (0, 0, 48))]
    small = md5mesh(one, [((-16, -16, 0), (16, 16, 32), 0)])
    tall = md5mesh(two, [((-32, -32, 0), (32, 32, 48), 0), ((-8, -8, 48), (8, 8, 64), 1)])
    middle = md5mesh(one, [((-24, -24, 0), (24, 24, 40), 0)])
    (progs / 'crate.md5mesh').write_text(small)
    (progs / 'crate.md5anim').write_text(md5anim(one, 1))
    (progs / 'walker.md5mesh').write_text(md5mesh(two, [((-8, -8, 0), (8, 8, 40), 0)]))
    (progs / 'walker.md5anim').write_text(md5anim(two, 4))

    (maps / 'reload.map').write_text(level())
    made = subprocess.run([str(a.qbsp.resolve()), str(maps / 'reload.map'), str(maps / 'reload.bsp')], capture_output=True, text=True)
    if made.returncode or not (maps / 'reload.bsp').is_file():
        raise RuntimeError('the map did not compile:\n' + (made.stdout + made.stderr)[-2000:])
    bsp = (maps / 'reload.bsp').read_bytes()
    (maps / 'reload.bsp').write_bytes(attach_bspx(bsp, 'Q_STATIC_MODELS', qsm_lump(CRATE, PLACE, box_triangles((-16, -16, 0), (16, 16, 32)))))

    server = Server(a.binary.resolve(), work, GAME)

    def info(model):
        text = server.command(f'model_info {model}', r'Model \S+: [^\n]*maxs \([^)]*\)|is not a model')
        found = re.search(r'Model (\S+): (\d+) surfaces?, (\d+) triangles, (\d+) vertices, (\d+) joints?, (\d+) frames?, '
                          r'\d+ skins?, mins \(([-\d.e ]+)\) maxs \(([-\d.e ]+)\)', text)
        check(found, f'model_info said nothing of {model}:\n{text}')
        return dict(triangles=int(found.group(3)), vertices=int(found.group(4)), joints=int(found.group(5)), frames=int(found.group(6)),
                    mins=tuple(float(v) for v in found.group(7).split()), maxs=tuple(float(v) for v in found.group(8).split()))

    def hit():
        """Where the game's trace across the room at the crate's middle height stops: the crate's near face."""
        text = server.command('static_models_trace -64 0 16 300 0 16', r'StaticModels: trace [^\n]*allsolid=\d|no map is running')
        found = re.search(r'StaticModels: trace fraction=([-\d.e]+) endpos=\(([-\d.e]+) ', text)
        check(found, f'the trace said nothing:\n{text}')
        return float(found.group(2))

    def wait(pattern, start, timeout=8.0):
        return server.wait_for(pattern, start, timeout)

    def quiet(start, seconds):
        time.sleep(seconds)
        text = server.text(start)
        check(not re.search(r'Reloaded progs/crate|Kept progs/crate', text), f'something was read when nothing should have been:\n{text}')

    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command('map reload', r'.*')
        deadline = time.time() + 30
        while 'instances=1 ' not in server.command('static_models_stats', r'StaticModels: instances=\d+ '):
            check(time.time() < deadline, 'the map with the crate did not load:\n' + server.text()[-2000:])
            time.sleep(0.2)
        before = info(CRATE)
        check(before['triangles'] == 12 and before['joints'] == 1 and before['frames'] == 1 and before['maxs'] == (16, 16, 32),
              f'the crate is not as it was written: {before}')
        first = hit()
        check(abs(first - (PLACE[0] - 16)) < 0.2, f'the trace should stop at the crate as compiled, x = {PLACE[0] - 16}, and stops at {first}')
        walker = info(WALKER)
        check(walker['joints'] == 2 and walker['frames'] == 4, f'the walker is not as it was written: {walker}')
        time.sleep(1.0)  # both are watched by now

        # 1. A bigger crate with a second joint, written in two halves, the second 0.35 s after the first: the server
        # looks at the files every quarter of a second, so it sees the half, and waits half a second after the last change.
        mark = server.mark()
        (progs / 'crate.md5anim').write_text(md5anim(two, 1))
        with open(progs / 'crate.md5mesh', 'w') as stream:
            stream.write(tall[:len(tall) // 2])
            stream.flush()
            os.fsync(stream.fileno())
            time.sleep(0.35)
            stream.write(tall[len(tall) // 2:])
        wait(r'Reloaded progs/crate\.md5mesh', mark)
        wait(r'Remade the collision of 1 placement of progs/crate\.md5mesh', mark)
        time.sleep(1.0)
        text = server.text(mark)
        check(not re.search(r'Kept progs/crate', text), f'the half-written crate was read before it was whole:\n{text}')
        check(len(re.findall(r'Reloaded progs/crate\.md5mesh', text)) == 1, f'the crate was read more than once:\n{text}')
        grown = info(CRATE)
        check(grown['triangles'] == 24 and grown['vertices'] == 16 and grown['joints'] == 2 and grown['frames'] == 1 and
              grown['mins'] == (-32, -32, 0) and grown['maxs'] == (32, 32, 64), f'the crate read again is not the one written: {grown}')
        second = hit()
        check(abs(second - (PLACE[0] - 32)) < 0.2, f'the trace should stop at the bigger crate, x = {PLACE[0] - 32}, and stops at {second}')
        stats = server.command('static_models_stats', r'StaticModels: index=0 [^\n]*maxs=\([^)]*\)')
        check(re.search(r'instances=1 triangles=24 ', stats), f'the map\'s collision is not of the new crate:\n{stats}')

        # 2. A file cut short: the crate is kept, collision and all.
        mark = server.mark()
        (progs / 'crate.md5mesh').write_text(middle[:len(middle) * 2 // 3])
        wait(r'Kept progs/crate\.md5mesh as it was', mark)
        kept = info(CRATE)
        check(kept == grown, f'the crate changed when its file would not load: {kept}')
        check(abs(hit() - second) < 0.01, 'the collision changed when the file would not load')

        # 3. An animation with fewer frames than it says: kept.
        (progs / 'crate.md5mesh').write_text(middle)
        mark = server.mark()
        (progs / 'crate.md5anim').write_text(md5anim(one, 3, written=1))
        wait(r'Kept progs/crate\.md5mesh as it was', mark)
        check(re.search(r'1 of its 3 frames are there', server.text(mark)), 'the short animation was not what was said to be wrong:\n' + server.text(mark))
        check(info(CRATE) == grown, 'the crate changed when its animation was cut short')

        # 4. A whole animation of four frames: a compiled static model has one, so it is kept.
        mark = server.mark()
        (progs / 'crate.md5anim').write_text(md5anim(one, 4))
        wait(r'Kept progs/crate\.md5mesh as it was: it is a static model in the compiled map, which has one frame, and it has 4 now', mark)
        check(info(CRATE) == grown, 'the crate changed when it was given an animation')

        # 5. Put right, by replacing the files as the Blender exporter does (a new file renamed over the old): read.
        mark = server.mark()
        for name, text in (('crate.md5anim', md5anim(one, 1)), ('crate.md5mesh', middle)):
            (progs / ('.staging-' + name)).write_text(text)
            os.replace(progs / ('.staging-' + name), progs / name)
        wait(r'Reloaded progs/crate\.md5mesh', mark)
        settled = info(CRATE)
        check(settled['triangles'] == 12 and settled['joints'] == 1 and settled['maxs'] == (24, 24, 40), f'the crate put right is not as written: {settled}')
        third = hit()
        check(abs(third - (PLACE[0] - 24)) < 0.2, f'the trace should stop at the crate put right, x = {PLACE[0] - 24}, and stops at {third}')

        # 6. Watching off: nothing is read until asked.
        server.command('model_hotreload 0', r'.*')
        mark = server.mark()
        (progs / 'crate.md5mesh').write_text(small)
        quiet(mark, 1.5)
        check(info(CRATE) == settled, 'the crate was read with model_hotreload 0')
        server.command(f'model_reload {CRATE}', r'Reloaded progs/crate\.md5mesh|Kept progs/crate')
        check(re.search(r'Reloaded progs/crate\.md5mesh', server.text(mark)), 'model_reload did not read the crate:\n' + server.text(mark))
        check(info(CRATE)['maxs'] == (16, 16, 32), 'model_reload did not read the crate as it is')
        check(abs(hit() - first) < 0.01, 'the collision is not the small crate\'s again')
        server.command('model_hotreload 1', r'.*')

        # 7. A model no map places, its joints from two to three and its frames from four to six while it would be playing.
        three = two + [('hand', 1, (0, 0, 56))]
        mark = server.mark()
        (progs / 'walker.md5anim').write_text(md5anim(three, 6))
        (progs / 'walker.md5mesh').write_text(md5mesh(three, [((-8, -8, 0), (8, 8, 40), 0), ((-4, -4, 52), (4, 4, 60), 2)]))
        wait(r'Reloaded progs/walker\.md5mesh', mark)
        walked = info(WALKER)
        check(walked['joints'] == 3 and walked['frames'] == 6 and walked['triangles'] == 24, f'the walker read again is not as written: {walked}')
        check(server.process.poll() is None, 'the server stopped')
    finally:
        server.close()
        if a.log:
            a.log.write_text(server.text() + '\n')
    print(f'PASS: a crate placed as a compiled static model was read again under a running server, half written and then whole, once: '
          f'12 triangles and 1 joint became 24 and 2, and the game\'s trace met it at x = {second:.1f} where it had at {first:.1f}; '
          f'a file cut short, an animation short of its frames and one of four frames were each refused and the crate kept; '
          f'renamed into place it was read, met at x = {third:.1f}; with model_hotreload 0 nothing was read until model_reload; '
          f'an animated model went from 2 joints and 4 frames to 3 and 6')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
