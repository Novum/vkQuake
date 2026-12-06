#!/usr/bin/env python3
"""Generate the ball a drop of blood is drawn as, and its material.

The ball is an icosahedron divided once: 42 corners, 80 faces, one unit in
radius about the model's origin, so that an entity's stretch is the drop's
size along each axis. Its corners are directions in Quake's table of vertex
normals, so each corner is shaded as it faces and the ball is shaded round.

The material is OpenPBR's, in the engine's text form: a wet, dark dielectric
that lets a good share of the light through it, coloured as it goes.
"""
import math
import re
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SKIN = 8
COLOUR = 72  # a red of the Quake palette's fifth row

MATERIAL = """// The ball a drop of blood is drawn as: Misc/make_blood_model.py
// Wet and dark, and it lets light through, reddened: a drop with a light
// behind it glows, and lays red light on what is under it.
base_color 0.62 0.03 0.03
specular_roughness 0.08
specular_ior 1.36
transmission_weight 0.6
transmission_color 0.85 0.05 0.03
// a liquid, not a cloth: what it lets in goes on through it, and none of it comes back
transmission_scatter_anisotropy 1
// and gives a very little light of its own, so that it is made out in the dark
emission_luminance 0.02
emission_color 0.8 0.04 0.03
"""
# A drop that lies on something has the same ball under another name, and so
# another material: the same but that no light comes through it. A material
# that lets light through is lit from behind as well as in front, and behind
# a pool is the floor it lies on: asked what light reaches it from there,
# the renderer looks from inside the floor, where no wall or door is in the
# way of anything.
LYING = """// A drop of blood lying on something: Misc/make_blood_model.py
// As the drop in the air, but no light comes through it: what is behind it
// is the floor or the wall it lies on.
base_color 0.62 0.03 0.03
specular_roughness 0.08
specular_ior 1.36
emission_luminance 0.02
emission_color 0.8 0.04 0.03
"""



def normals():
    text = (ROOT / 'Quake/anorms.h').read_text()
    found = re.findall(r'\{\s*(-?[\d.]+)f?\s*,\s*(-?[\d.]+)f?\s*,\s*(-?[\d.]+)f?\s*\}', text)
    table = [tuple(float(v) for v in n) for n in found]
    assert len(table) == 162, len(table)
    return table


def ball():
    """Quake's vertex normals are the corners of an icosahedron divided twice.
    The ball is that icosahedron divided once: its twelve corners, which are
    the normals with five neighbours and not six, and the middles of its
    thirty edges, which are normals too. 42 corners and 80 faces: a drop is
    small, and there are many."""
    table = normals()

    def dot(a, b):
        return sum(a[k] * b[k] for k in range(3))

    near = math.cos(0.42)  # neighbours in the table are under a third of a radian apart
    twelve = [i for i in range(len(table)) if sum(1 for j in range(len(table)) if j != i and dot(table[i], table[j]) > near) == 5]
    assert len(twelve) == 12
    # corners of an icosahedron that share an edge are 63 degrees apart
    beside = {a: set(b for b in twelve if b != a and dot(table[a], table[b]) > 0.4) for a in twelve}
    assert all(len(n) == 5 for n in beside.values())

    def middle(a, b):
        m = tuple(table[a][k] + table[b][k] for k in range(3))
        length = math.sqrt(dot(m, m))
        m = tuple(c / length for c in m)
        found = max(range(len(table)), key=lambda n: dot(table[n], m))
        assert dot(table[found], m) > 0.9999
        return found

    used, faces = [], []

    def place(index):
        if index not in used:
            used.append(index)
        return used.index(index)

    for a in twelve:
        for b in beside[a]:
            if b < a:
                continue
            for c in beside[a] & beside[b]:
                if c < b:
                    continue
                ab, bc, ca = middle(a, b), middle(b, c), middle(c, a)
                for face in ((a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)):
                    p, q, r = (table[n] for n in face)
                    u = tuple(q[k] - p[k] for k in range(3))
                    v = tuple(r[k] - p[k] for k in range(3))
                    cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
                    x, y, z = (place(n) for n in face)
                    # anticlockwise seen from outside
                    faces.append((x, y, z) if dot(cross, p) > 0 else (x, z, y))
    assert len(used) == 42 and len(faces) == 80, (len(used), len(faces))
    # each corner, and its place in the table, which is how it is shaded
    return [(table[n], n) for n in used], faces


def make_model():
    corners, faces = ball()
    data = bytearray(struct.pack('<4si3f3ff3f8if', b'IDPO', 6,
                                 2 / 255, 2 / 255, 2 / 255, -1., -1., -1., 1.,
                                 0., 0., 0., 1, SKIN, SKIN, len(corners),
                                 len(faces), 1, 0, 0, 1.))
    data += struct.pack('<i', 0)  # single skin
    data += bytes([COLOUR]) * (SKIN * SKIN)
    for (x, y, z), _ in corners:
        s = int(round((math.atan2(y, x) / (2 * math.pi) + 0.5) * (SKIN - 1)))
        t = int(round((z * 0.5 + 0.5) * (SKIN - 1)))
        data += struct.pack('<iii', 0, s, t)
    for a, b, c in faces:
        # The faces above wind anticlockwise seen from outside; Quake's alias
        # models wind clockwise.
        data += struct.pack('<4i', 1, a, c, b)
    data += struct.pack('<i', 0)  # single frame
    data += bytes((0, 0, 0, 0, 255, 255, 255, 0))
    data += b'ball\0'.ljust(16, b'\0')
    for corner, index in corners:
        # each corner is shaded as it faces: its own place in the table
        data += bytes(tuple(int(round((c + 1) * 127.5)) for c in corner) + (index,))
    return bytes(data)


if __name__ == '__main__':
    target = ROOT / 'Misc/vq_pak/progs/quiver_blood.mdl'
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(make_model())
    (ROOT / 'Misc/vq_pak/progs/quiver_blood.mdl_0.openpbr').write_text(MATERIAL)
    (ROOT / 'Misc/vq_pak/progs/quiver_blood_lying.mdl').write_bytes(make_model())
    (ROOT / 'Misc/vq_pak/progs/quiver_blood_lying.mdl_0.openpbr').write_text(LYING)
