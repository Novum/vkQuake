#!/usr/bin/env python3
"""Takes every skeleton out of a Quake pak, for tests/ragdoll_probe.c.

    python3 tests/ragdoll_probe_skeletons.py /path/to/id1/pak0.pak out_dir

One file a model: how many joints, and then for each its name, the joint it
hangs from, where it is and how it is turned in the bind pose, and whether
any of the mesh is weighted to it."""
import re
import struct
import sys
from pathlib import Path

JOINT = re.compile(r'"([^"]+)"\s+(-?\d+)\s+\(\s*([-\d.e]+)\s+([-\d.e]+)\s+([-\d.e]+)\s*\)\s+\(\s*([-\d.e]+)\s+([-\d.e]+)\s+([-\d.e]+)\s*\)')


def main():
    pak, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    with pak.open('rb') as f:
        magic, offset, length = struct.unpack('<4sii', f.read(12))
        assert magic == b'PACK', 'not a pak'
        f.seek(offset)
        directory = f.read(length)
        for i in range(length // 64):
            name, at, size = struct.unpack_from('<56sii', directory, i * 64)
            name = name.split(b'\0')[0].decode()
            if not name.endswith('.md5mesh'):
                continue
            f.seek(at)
            text = f.read(size).decode('latin1')
            joints = JOINT.findall(text)
            weighted = {int(j) for j in re.findall(r'weight\s+\d+\s+(\d+)\s', text)}
            if len(joints) < 4:
                continue
            target = out / (Path(name).stem + '.txt')
            with target.open('w') as skeleton:
                skeleton.write(f'{len(joints)}\n')
                for index, joint in enumerate(joints):
                    skeleton.write(' '.join((joint[0].replace(' ', '_'),) + joint[1:]) + f' {1 if index in weighted else 0}\n')
            print(target, len(joints))


if __name__ == '__main__':
    main()
