#!/usr/bin/env python3
"""Verify the packed ball a drop of blood is drawn as, and its material."""
import math
import runpy
import struct
from pathlib import Path

root = Path(__file__).resolve().parents[1]
made = runpy.run_path(str(root / 'Misc/make_blood_model.py'))
data = (root / 'Misc/vq_pak/progs/quiver_blood.mdl').read_bytes()
assert data == made['make_model'](), 'the packed model is not what the script makes'
material = (root / 'Misc/vq_pak/progs/quiver_blood.mdl_0.openpbr').read_text()
assert material == made['MATERIAL']
contents = (root / 'Misc/vq_pak/vq_pak_contents.txt').read_text().splitlines()
assert 'progs/quiver_blood.mdl' in contents and 'progs/quiver_blood.mdl_0.openpbr' in contents
# The drop that lies on something is the same ball under another name, with a material no light comes through:
# behind a pool is the floor it lies on, and a material lit from behind would be lit through that floor.
assert (root / 'Misc/vq_pak/progs/quiver_blood_lying.mdl').read_bytes() == data
lying = (root / 'Misc/vq_pak/progs/quiver_blood_lying.mdl_0.openpbr').read_text()
assert lying == made['LYING'] and 'transmission' not in '\n'.join(l for l in lying.splitlines() if not l.startswith('//'))
assert 'progs/quiver_blood_lying.mdl' in contents and 'progs/quiver_blood_lying.mdl_0.openpbr' in contents
for line in material.splitlines():
    if line and not line.startswith('//') and not line.startswith('transmission'):
        assert line in lying.splitlines(), line
header = struct.unpack_from('<4si3f3ff3f8if', data)
assert header[0:2] == (b'IDPO', 6)
scale, origin = header[2:5], header[5:8]
numskins, width, height, numverts, numtris, numframes = header[12:18]
assert (numskins, width, height, numverts, numtris, numframes) == (1, 8, 8, 42, 80, 1)
triangles = 84 + 4 + width * height + numverts * 12
frame = triangles + numtris * 16 + 4 + 24
assert len(data) == frame + numverts * 4
normals = made['normals']()
corners = []
for i in range(numverts):
    x, y, z, n = struct.unpack_from('<4B', data, frame + i * 4)
    at = tuple(v * scale[k] + origin[k] for k, v in enumerate((x, y, z)))
    # One unit from the middle, and shaded as it faces: a round ball.
    assert abs(math.sqrt(sum(c * c for c in at)) - 1) < 0.01, at
    assert sum(normals[n][k] * at[k] for k in range(3)) > 0.99
    corners.append(at)
seen = set()
for i in range(numtris):
    front, a, b, c = struct.unpack_from('<4i', data, triangles + i * 16)
    assert front == 1 and len({a, b, c}) == 3 and all(0 <= n < numverts for n in (a, b, c))
    seen.update((a, b, c))
    p, q, r = (corners[n] for n in (a, b, c))
    u = tuple(q[j] - p[j] for j in range(3))
    v = tuple(r[j] - p[j] for j in range(3))
    cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
    # Quake MDL faces wind clockwise from outside: the cross product points at the middle.
    assert sum(cross[j] * p[j] for j in range(3)) < 0
assert len(seen) == numverts
# The material lets light through, and says so in the engine's words.
values = dict(line.split(None, 1) for line in material.splitlines() if line and not line.startswith('//'))
assert 0 < float(values['transmission_weight']) <= 1 and len(values['transmission_color'].split()) == 3
assert float(values['specular_roughness']) < 0.3 and len(values['base_color'].split()) == 3
# And gives a little light of its own: a fraction, not a lamp.
assert 0 < float(values['emission_luminance']) <= 0.1 and len(values['emission_color'].split()) == 3
print('PASS: packaged ball for blood, 42 corners and 80 faces, and its material')
