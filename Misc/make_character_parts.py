#!/usr/bin/env python3
"""Writes the parts EVERYLOVE's people are put together from: Misc/beloved/parts.

Stand-ins made of lathed shapes, to be replaced one by one by modelled parts.
Every part is an MD5 mesh on the same skeleton, with its pictures beside it;
parts/human.md5anim holds the skeleton's poses and parts/human.poses names
them. The character builder (docs/characters.md) puts parts together into a
model the engine loads.

A part's file is <slot>_<name>.md5mesh. A mesh whose shader ends in `_skin`
takes the character's skin colour; any other takes the part's own colour, so
pictures are painted pale and coloured by the character. A head's faces are
pictures beside its first: <shader>.<expression>.png.

Run from anywhere; it needs nothing but Python.
"""
import math
from pathlib import Path
import struct
import zlib

OUT = Path(__file__).resolve().parent / 'beloved/parts'

# ---- the skeleton: a name, a parent and where the joint is, standing. X is forward, Y is the left, Z is up, and the
# ---- floor is 24 below the origin, as it is under a Quake player.
JOINTS = [
    ('root', -1, (0, 0, 4)),
    ('spine', 0, (0, 0, 10)),
    ('chest', 1, (0, 0, 17)),
    ('neck', 2, (0, 0, 24.5)),
    ('head', 3, (0, 0, 26.5)),
    ('upperarm_l', 2, (0, 7.6, 22.4)),
    ('forearm_l', 5, (0, 8.4, 13.6)),
    ('hand_l', 6, (0, 8.8, 5.6)),
    ('upperarm_r', 2, (0, -7.6, 22.4)),
    ('forearm_r', 8, (0, -8.4, 13.6)),
    ('hand_r', 9, (0, -8.8, 5.6)),
    ('thigh_l', 0, (0, 3.4, 3)),
    ('shin_l', 11, (0, 3.4, -10)),
    ('foot_l', 12, (0, 3.4, -21.5)),
    ('thigh_r', 0, (0, -3.4, 3)),
    ('shin_r', 14, (0, -3.4, -10)),
    ('foot_r', 15, (0, -3.4, -21.5)),
]
J = {name: i for i, (name, _, _) in enumerate(JOINTS)}
FLOOR = -24.0


# ---- pictures ----


class Picture:
    def __init__(self, size, colour):
        self.size = size
        self.pixels = [list(colour) for _ in range(size * size)]

    def put(self, x, y, colour, alpha=1.0):
        if 0 <= x < self.size and 0 <= y < self.size:
            p = self.pixels[y * self.size + x]
            for k in range(3):
                p[k] = int(round(p[k] * (1 - alpha) + colour[k] * alpha))

    def rect(self, x0, y0, x1, y1, colour, alpha=1.0):
        for y in range(int(y0), int(y1)):
            for x in range(int(x0), int(x1)):
                self.put(x, y, colour, alpha)

    def ellipse(self, cx, cy, rx, ry, colour, alpha=1.0):
        for y in range(int(cy - ry - 1), int(cy + ry + 2)):
            for x in range(int(cx - rx - 1), int(cx + rx + 2)):
                d = ((x + 0.5 - cx) / rx) ** 2 + ((y + 0.5 - cy) / ry) ** 2
                if d <= 1:
                    self.put(x, y, colour, alpha)

    def line(self, x0, y0, x1, y1, width, colour, alpha=1.0):
        steps = int(max(abs(x1 - x0), abs(y1 - y0)) * 2) + 1
        for i in range(steps + 1):
            t = i / steps
            self.ellipse(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, width / 2, width / 2, colour, alpha)

    def curve(self, points, width, colour):
        for a, b in zip(points, points[1:]):
            self.line(a[0], a[1], b[0], b[1], width, colour)

    def shade(self, amount=0.22):
        """Darker toward the bottom and the back, so a shape reads as one without any light on it."""
        for y in range(self.size):
            for x in range(self.size):
                back = abs(x / self.size - 0.5) * 2
                k = 1 - amount * (y / self.size) * 0.6 - amount * back * back * 0.7
                p = self.pixels[y * self.size + x]
                for c in range(3):
                    p[c] = int(p[c] * k)

    def png(self):
        raw = b''.join(b'\x00' + bytes(v for p in self.pixels[y * self.size:(y + 1) * self.size] for v in (p[0], p[1], p[2], 255)) for y in range(self.size))

        def chunk(kind, data):
            return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
        return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', self.size, self.size, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')


PALE = (232, 226, 220)
INK = (38, 30, 34)


def face(expression, long=False, mask=False):
    """A head's picture, 128 square. The face looks out of the middle of it: the lathe that makes a head puts the
    front of the head at the middle of the picture's width."""
    p = Picture(128, (238, 214, 200) if not mask else (226, 222, 226))
    p.shade(0.18)
    cy = 60 if not long else 62
    left, right = 64 - 13, 64 + 13
    if mask:
        # Something that has studied faces. Eyes too far apart, too tall; the mouth is an afterthought.
        left, right = 64 - 17, 64 + 17
        tall = {'neutral': 9, 'smile': 9, 'adoring': 12, 'hurt': 5, 'wrong': 14}[expression]
        p.ellipse(left, cy, 3.5, tall, INK)
        p.ellipse(right, cy + (3 if expression == 'wrong' else 0), 3.5, tall if expression != 'wrong' else 6, INK)
        if expression in ('smile', 'adoring'):
            p.curve([(64 - 20, cy + 22), (64 - 8, cy + 30), (64 + 8, cy + 30), (64 + 20, cy + 22)], 2.2, INK)
        elif expression == 'hurt':
            p.curve([(64 - 9, cy + 30), (64, cy + 26), (64 + 9, cy + 30)], 2.2, INK)
        elif expression == 'wrong':
            p.curve([(64 - 24, cy + 18), (64 - 6, cy + 34), (64 + 12, cy + 24), (64 + 26, cy + 36)], 2.6, INK)
            p.ellipse(64 + 3, cy - 22, 3, 5, INK)
        else:
            p.line(64 - 5, cy + 26, 64 + 5, cy + 26, 2.0, INK)
        return p
    brow = {'neutral': (0, 0), 'smile': (-1, -1), 'sad': (-3, 1.5), 'afraid': (-4, -2), 'angry': (3, 1), 'wrong': (-5, 4)}[expression]
    eye = {'neutral': 4.6, 'smile': 3.4, 'sad': 4.0, 'afraid': 6.2, 'angry': 3.6, 'wrong': 7.0}[expression]
    for side, x in ((-1, left), (1, right)):
        p.ellipse(x, cy, 5.2, eye + 1.2, (250, 248, 244))
        p.ellipse(x + (1.5 if expression == 'wrong' and side > 0 else 0), cy + (0.6 if expression == 'sad' else 0), 3.0, min(eye, 4.2), (70, 58, 60))
        p.ellipse(x, cy, 1.5, 1.8, INK)
        inner, outer = brow
        p.line(x - side * 6.5, cy - 10 + inner * 0.8, x + side * 6.5, cy - 10 - outer * 0.8 + (inner * -0.6), 2.2, INK)
    p.line(64, cy + 6, 63, cy + 13, 1.4, (190, 160, 150))
    my = cy + 23
    if expression == 'smile':
        p.curve([(64 - 10, my - 2), (64 - 5, my + 3), (64 + 5, my + 3), (64 + 10, my - 2)], 2.0, (150, 60, 66))
    elif expression == 'sad':
        p.curve([(64 - 8, my + 3), (64 - 4, my), (64 + 4, my), (64 + 8, my + 3)], 2.0, (150, 60, 66))
    elif expression == 'afraid':
        p.ellipse(64, my + 1, 4.5, 5.0, (90, 34, 40))
    elif expression == 'angry':
        p.line(64 - 8, my + 1, 64 + 8, my - 1, 2.4, (150, 60, 66))
    elif expression == 'wrong':
        p.curve([(64 - 14, my - 4), (64 - 4, my + 6), (64 + 6, my - 2), (64 + 16, my + 8)], 2.4, (150, 60, 66))
    else:
        p.line(64 - 7, my, 64 + 7, my, 2.0, (150, 60, 66))
    return p


def plain(colour, shade=0.22, size=64):
    p = Picture(size, colour)
    p.shade(shade)
    return p


def coat():
    p = plain(PALE)
    for x in (31, 33):
        p.rect(x, 4, x + 1, 64, (150, 146, 150))  # where it closes, down the front
    for y in (18, 28, 38):
        p.ellipse(36.5, y, 1.4, 1.4, (120, 116, 124))
    p.line(32, 4, 24, 14, 1.6, (176, 170, 172))
    p.line(32, 4, 40, 14, 1.6, (176, 170, 172))
    p.rect(40, 34, 48, 35, (170, 166, 170))  # a pocket
    return p


def shirt():
    p = plain(PALE)
    p.line(32, 2, 27, 9, 1.6, (180, 176, 178))
    p.line(32, 2, 37, 9, 1.6, (180, 176, 178))
    return p


def armour():
    p = plain((206, 208, 214), 0.3)
    for y in (14, 30, 46):
        p.rect(0, y, 64, y + 1, (120, 122, 132))
    for x in range(4, 64, 8):
        for y in (10, 26, 42):
            p.ellipse(x, y, 1.1, 1.1, (150, 152, 162))
    p.line(32, 4, 32, 60, 1.2, (140, 142, 152))
    return p


def trousers():
    p = plain(PALE)
    p.rect(0, 0, 64, 3, (150, 146, 150))    # a belt
    p.rect(0, 56, 64, 64, (60, 54, 56))     # shoes
    return p


def skirt():
    p = plain(PALE)
    p.rect(0, 0, 64, 3, (150, 146, 150))
    for x in range(0, 64, 8):
        p.rect(x, 3, x + 1, 64, (196, 190, 188))
    return p


def shroud():
    p = plain((222, 216, 220), 0.5)
    for x in range(3, 64, 7):
        p.line(x, 10, x + (x % 3) - 1, 64, 1.2, (150, 140, 150))
    return p


# ---- shapes ----


class Mesh:
    """Triangles with a picture. A vertex is held by one joint or shared between several."""

    def __init__(self, shader):
        self.shader, self.vertices, self.triangles = shader, [], []

    def vertex(self, position, uv, weights):
        self.vertices.append((position, uv, weights))
        return len(self.vertices) - 1

    def lathe(self, rings, sides=10, top=True, bottom=True, keep=None):
        """A stack of ellipses from the top down. Each ring is (z, rx, ry, weights) or with a centre: (z, rx, ry,
        weights, (cx, cy)). The picture wraps round it with its middle to the front."""
        rows = []
        for i, ring in enumerate(rings):
            z, rx, ry, weights = ring[:4]
            cx, cy = ring[4] if len(ring) > 4 else (0, 0)
            row = []
            for k in range(sides + 1):
                a = -math.pi + 2 * math.pi * k / sides
                row.append(self.vertex((cx + rx * math.cos(a), cy + ry * math.sin(a), z), (k / sides, i / (len(rings) - 1)), weights))
            rows.append(row)
        for i in range(len(rows) - 1):
            for k in range(sides):
                a, b, c, d = rows[i][k], rows[i][k + 1], rows[i + 1][k + 1], rows[i + 1][k]
                middle = [sum(self.vertices[v][0][n] for v in (a, b, c, d)) / 4 for n in range(3)]
                if keep and not keep(middle):
                    continue
                self.triangles += [(a, b, c), (a, c, d)]
        for wanted, row, flip in ((top, rows[0], False), (bottom, rows[-1], True)):
            if not wanted:
                continue
            ring = rings[0] if row is rows[0] else rings[-1]
            cx, cy = ring[4] if len(ring) > 4 else (0, 0)
            centre = self.vertex((cx, cy, ring[0]), (0.5, 0.0 if row is rows[0] else 1.0), ring[3])
            for k in range(sides):
                self.triangles.append((centre, row[k], row[k + 1]) if flip else (centre, row[k + 1], row[k]))
        return self

    def ball(self, centre, radii, weights, rings=7, sides=10, keep=None, v0=0.0, v1=1.0, low=None):
        """An ellipsoid, as a lathe. The picture's rows run from v0 at the top to v1 at the bottom. `low` is how far
        it reaches below its middle, where that is not as far as it reaches above."""
        stack = []
        for i in range(rings + 1):
            phi = math.pi * (0.04 + 0.92 * i / rings)
            reach = radii[2] if phi <= math.pi / 2 or low is None else low
            stack.append((centre[2] + reach * math.cos(phi), radii[0] * math.sin(phi), radii[1] * math.sin(phi), weights, (centre[0], centre[1])))
        first = len(self.vertices)
        self.lathe(stack, sides, keep=keep)
        for i in range(first, len(self.vertices)):
            position, (u, v), w = self.vertices[i]
            self.vertices[i] = (position, (u, v0 + (v1 - v0) * v), w)
        return self

    def box(self, low, high, weights):
        x0, y0, z0 = low
        x1, y1, z1 = high
        corners = [(x, y, z) for z in (z0, z1) for y in (y0, y1) for x in (x0, x1)]
        v = [self.vertex(c, ((c[1] - y0) / max(y1 - y0, 1e-6), 1 - (c[2] - z0) / max(z1 - z0, 1e-6)), weights) for c in corners]
        for a, b, c, d in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            self.triangles += [(v[a], v[c], v[b]), (v[a], v[d], v[c])]
        return self


def one(joint):
    return [(J[joint], 1.0)]


def two(a, b, share=0.5):
    return [(J[a], 1 - share), (J[b], share)]


def write_mesh(path, meshes):
    lines = ['MD5Version 10', 'commandline "Misc/make_character_parts.py"', '', f'numJoints {len(JOINTS)}', f'numMeshes {len(meshes)}', '', 'joints {']
    for name, parent, (x, y, z) in JOINTS:
        lines.append(f'\t"{name}" {parent} ( {x:g} {y:g} {z:g} ) ( 0 0 0 )')
    lines.append('}')
    for mesh in meshes:
        weights = []
        lines += ['', 'mesh {', f'\tshader "{mesh.shader}"', f'\tnumverts {len(mesh.vertices)}']
        for i, (position, (u, v), shares) in enumerate(mesh.vertices):
            lines.append(f'\tvert {i} ( {u:.5f} {v:.5f} ) {len(weights)} {len(shares)}')
            for joint, share in shares:
                # Every joint stands unturned, so where a vertex is in a joint's own space is where it is, less where the joint is.
                origin = JOINTS[joint][2]
                weights.append((joint, share, tuple(position[n] - origin[n] for n in range(3))))
        lines.append(f'\tnumtris {len(mesh.triangles)}')
        lines += [f'\ttri {i} {a} {b} {c}' for i, (a, b, c) in enumerate(mesh.triangles)]
        lines.append(f'\tnumweights {len(weights)}')
        lines += [f'\tweight {i} {joint} {share:g} ( {x:.4f} {y:.4f} {z:.4f} )' for i, (joint, share, (x, y, z)) in enumerate(weights)]
        lines.append('}')
    path.write_text('\n'.join(lines) + '\n')


# ---- the parts ----

# Every head is the same above the eyes, so that any hair sits on any head; heads differ below.
HEAD = (0.4, 0, 31.3)
CROWN = (4.3, 4.1, 4.9)


def head(name, chin, pictures):
    mesh = Mesh(f'parts/head_{name}_skin')
    mesh.ball(HEAD, CROWN, one('head'), rings=10, sides=14, low=chin)
    mesh.lathe([(27.4, 1.7, 1.7, one('head')), (24.0, 1.9, 1.9, one('neck')), (22.6, 2.3, 2.6, one('chest'))], 8, top=False, bottom=False)
    return [mesh], pictures


def hair(name, grow, reach):
    """A shell over the head, kept wherever `reach` says hair grows."""
    mesh = Mesh(f'parts/hair_{name}')
    radii = (CROWN[0] + grow, CROWN[1] + grow, CROWN[2] + grow)
    mesh.ball((HEAD[0] - 0.2, 0, HEAD[2] + 0.2), radii, one('head'), rings=10, sides=14, keep=reach)
    return mesh


def arms(mesh, thick=1.0, sleeve=True):
    for side, sign in (('l', 1), ('r', -1)):
        upper, fore, hand = JOINTS[J['upperarm_' + side]][2], JOINTS[J['forearm_' + side]][2], JOINTS[J['hand_' + side]][2]
        mesh.lathe([
            (upper[2] + 1.6, 1.5 * thick, 1.5 * thick, two('chest', 'upperarm_' + side, 0.6), (0, upper[1] - sign * 0.6)),
            (upper[2], 1.9 * thick, 1.9 * thick, one('upperarm_' + side), (0, upper[1])),
            (fore[2] + 1.2, 1.6 * thick, 1.6 * thick, one('upperarm_' + side), (0, fore[1] - sign * 0.1)),
            (fore[2], 1.55 * thick, 1.55 * thick, two('upperarm_' + side, 'forearm_' + side), (0, fore[1])),
            (fore[2] - 1.2, 1.5 * thick, 1.5 * thick, one('forearm_' + side), (0, fore[1] + sign * 0.05)),
            (hand[2] + 0.6, (1.25 if sleeve else 1.1) * thick, (1.25 if sleeve else 1.1) * thick, one('forearm_' + side), (0, hand[1])),
        ], 8)


def hands():
    mesh = Mesh('parts/hands_skin')
    for side in ('l', 'r'):
        hand = JOINTS[J['hand_' + side]][2]
        mesh.ball((0.3, hand[1], hand[2] - 1.5), (1.15, 0.8, 2.1), one('hand_' + side), rings=5, sides=8)
    return mesh


def torso(mesh, chest=1.0, waist=1.0, hem=None):
    rings = [
        (24.6, 2.0, 2.4, one('chest')),
        (23.4, 3.0 * chest, 6.4 * chest, one('chest')),
        (20.0, 3.7 * chest, 6.2 * chest, one('chest')),
        (15.0, 3.3 * chest, 5.2 * chest, two('chest', 'spine')),
        (10.0, 3.0 * waist, 4.6 * waist, one('spine')),
        (5.5, 3.3 * waist, 5.1 * waist, two('spine', 'root')),
        (2.5, 3.5 * waist, 5.3 * waist, one('root')),
    ]
    if hem is not None:
        # It hangs on past the hips: each ring is shared between the hips and the legs it hangs beside, so it goes with a stride without tearing.
        for z, grow in ((-3.0, 1.12), (hem, 1.26)):
            rings.append((z, 3.5 * waist * grow, 5.3 * waist * grow, [(J['root'], 0.6), (J['thigh_l'], 0.2), (J['thigh_r'], 0.2)]))
    mesh.lathe(rings, 12, top=False, bottom=hem is None)
    return mesh


def legs(mesh, thick=1.0, bare=False):
    for side in ('l', 'r'):
        thigh, shin, foot = JOINTS[J['thigh_' + side]][2], JOINTS[J['shin_' + side]][2], JOINTS[J['foot_' + side]][2]
        y = thigh[1]
        mesh.lathe([
            (thigh[2] + 2.0, 2.6 * thick, 2.5 * thick, two('root', 'thigh_' + side), (0, y)),
            (thigh[2] - 2.0, 2.7 * thick, 2.6 * thick, one('thigh_' + side), (0, y)),
            (shin[2] + 1.5, 2.1 * thick, 2.1 * thick, one('thigh_' + side), (0, y)),
            (shin[2], 2.0 * thick, 2.0 * thick, two('thigh_' + side, 'shin_' + side), (0, y)),
            (shin[2] - 1.5, 1.9 * thick, 1.9 * thick, one('shin_' + side), (0, y)),
            (foot[2] + 0.5, 1.5 * thick, 1.5 * thick, one('shin_' + side), (0, y)),
        ], 8, top=True, bottom=True)
        if not bare:
            shoe(mesh, side, thick)
    return mesh


def shoe(mesh, side, thick=1.0):
    foot = JOINTS[J['foot_' + side]][2]
    first = len(mesh.vertices)
    mesh.ball((1.6, foot[1], FLOOR + 1.5), (3.6 * thick, 1.9 * thick, 1.5), one('foot_' + side), rings=4, sides=8)
    for i in range(first, len(mesh.vertices)):
        position, (u, v), w = mesh.vertices[i]
        mesh.vertices[i] = (position, (u, 0.9 + 0.08 * v), w)  # the dark strip at the foot of the picture


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    for old in OUT.iterdir():
        old.unlink()
    pictures = {}

    def part(name, meshes, colour=None):
        write_mesh(OUT / f'{name}.md5mesh', meshes)

    # Heads. A round one, a long one, and one that is not a head.
    for name, chin in (('round', 4.9), ('long', 6.2)):
        meshes, _ = head(name, chin, None)
        part(f'head_{name}', meshes)
        pictures[f'head_{name}_skin_00_00'] = face('neutral', name == 'long')
        for expression in ('smile', 'sad', 'afraid', 'angry', 'wrong'):
            pictures[f'head_{name}_skin.{expression}'] = face(expression, name == 'long')
    meshes, _ = head('mask', 7.4, None)
    part('head_mask', meshes)
    pictures['head_mask_skin_00_00'] = face('neutral', mask=True)
    for expression in ('smile', 'adoring', 'hurt', 'wrong'):
        pictures[f'head_mask_skin.{expression}'] = face(expression, mask=True)

    # Hair grows on the top and the back of a head, and as far down as its cut.
    top = HEAD[2]
    part('hair_short', [hair('short', 0.35, lambda p: p[2] > top + 1.4 - max(0, -p[0]) * 0.9 and not (p[0] > 3.0 and p[2] < top + 2.8))])
    part('hair_bob', [hair('bob', 0.55, lambda p: (p[0] < 1.4 or p[2] > top + 2.2) and p[2] > top - 4.4)])
    long = hair('long', 0.55, lambda p: p[0] < 1.4 or p[2] > top + 2.2)
    long.lathe([(top - 3.0, 3.6, 4.4, one('head'), (-1.6, 0)), (20.0, 2.6, 4.6, two('head', 'chest', 0.4), (-3.0, 0)),
                (13.0, 1.6, 4.0, two('head', 'chest', 0.75), (-3.4, 0))], 10, top=False, bottom=True, keep=lambda p: p[0] < -1.2)
    part('hair_long', [long])
    for name in ('short', 'bob', 'long'):
        pictures[f'hair_{name}_00_00'] = plain((226, 222, 216), 0.35)

    # Tops: what covers the trunk and the arms, and the hands that come out of it.
    shirt_mesh = torso(Mesh('parts/top_shirt'))
    arms(shirt_mesh)
    part('top_shirt', [shirt_mesh, hands()])
    coat_mesh = torso(Mesh('parts/top_coat'), chest=1.06, waist=1.1, hem=-9.0)
    arms(coat_mesh, 1.12)
    part('top_coat', [coat_mesh, hands()])
    plate = torso(Mesh('parts/top_armour'), chest=1.16, waist=1.08)
    arms(plate, 1.22, sleeve=False)
    for side, sign in (('l', 1), ('r', -1)):
        upper = JOINTS[J['upperarm_' + side]][2]
        plate.ball((0, upper[1] + sign * 0.7, upper[2] + 0.8), (3.3, 3.2, 2.8), two('chest', 'upperarm_' + side), rings=5, sides=10)
    part('top_armour', [plate, hands()])
    robe = torso(Mesh('parts/top_shroud'), chest=0.96, waist=1.0, hem=-13.0)
    robe.lathe([(-13.0, 4.5, 6.8, [(J['root'], 0.5), (J['thigh_l'], 0.25), (J['thigh_r'], 0.25)]),
                (FLOOR + 0.3, 6.4, 8.6, [(J['root'], 0.3), (J['shin_l'], 0.35), (J['shin_r'], 0.35)])], 12, top=False, bottom=False)
    arms(robe, 1.2)
    part('top_shroud', [robe, hands()])
    pictures.update({'top_shirt_00_00': shirt(), 'top_coat_00_00': coat(), 'top_armour_00_00': armour(), 'top_shroud_00_00': shroud(),
                     'hands_skin_00_00': plain((238, 214, 200), 0.12)})

    # Legs, and what is on the feet.
    part('legs_trousers', [legs(Mesh('parts/legs_trousers'))])
    part('legs_greaves', [legs(Mesh('parts/legs_greaves'), 1.2)])
    skirted = Mesh('parts/legs_skirt')
    skirted.lathe([(4.0, 3.5, 5.3, one('root')), (-2.0, 4.4, 6.2, [(J['root'], 0.6), (J['thigh_l'], 0.2), (J['thigh_r'], 0.2)]),
                   (-9.5, 5.4, 7.0, [(J['root'], 0.3), (J['thigh_l'], 0.35), (J['thigh_r'], 0.35)])], 12, top=False, bottom=False)
    bare = legs(Mesh('parts/legs_skin'), 0.9, bare=True)
    shoes = Mesh('parts/shoes')
    for side in ('l', 'r'):
        shoe(shoes, side)
    part('legs_skirt', [skirted, bare, shoes])
    pictures.update({'legs_trousers_00_00': trousers(), 'legs_greaves_00_00': armour(), 'legs_skirt_00_00': skirt(),
                     'legs_skin_00_00': plain((238, 214, 200), 0.12), 'shoes_00_00': plain((60, 54, 56), 0.1)})

    # Things worn besides.
    glasses = Mesh('parts/extra_glasses')
    for y in (-2.1, 2.1):
        glasses.box((4.35, y - 1.5, 30.9), (4.75, y + 1.5, 31.2), one('head'))
        glasses.box((4.35, y - 1.5, 29.3), (4.75, y + 1.5, 29.6), one('head'))
        glasses.box((4.35, y - 1.6, 29.3), (4.75, y - 1.4, 31.2), one('head'))
        glasses.box((4.35, y + 1.4, 29.3), (4.75, y + 1.6, 31.2), one('head'))
    glasses.box((4.35, -0.6, 30.5), (4.75, 0.6, 30.75), one('head'))
    for y in (-3.7, 3.55):
        glasses.box((0.4, y, 30.6), (4.6, y + 0.15, 30.85), one('head'))
    part('extra_glasses', [glasses])
    crown = Mesh('parts/extra_crown')
    points = 8
    crown.lathe([(top + 5.4, 3.5, 3.4, one('head'), (0.1, 0)), (top + 3.0, 3.6, 3.5, one('head'), (0.1, 0))], points * 2, top=False, bottom=False)
    for i in range(len(crown.vertices)):
        position, uv, w = crown.vertices[i]
        if uv[1] == 0 and round(uv[0] * points * 2) % 2:
            crown.vertices[i] = ((position[0], position[1], position[2] - 1.5), uv, w)  # every other point of the rim dips: a ring of spikes
    part('extra_crown', [crown])
    pictures.update({'extra_glasses_00_00': plain((40, 40, 46), 0.0, 16), 'extra_crown_00_00': plain((236, 208, 120), 0.2, 32)})

    for name, picture in pictures.items():
        (OUT / f'{name}.png').write_bytes(picture.png())
    # Metal is metal whoever wears it.
    for name in ('top_armour', 'legs_greaves', 'extra_crown'):
        (OUT / f'{name}_00_00.openpbr').write_text('// plate: see docs/openpbr.md\nbase_metalness 1\nspecular_roughness 0.42\nacoustic metal\n')
    write_poses()
    print(f'{len(list(OUT.glob("*.md5mesh")))} parts and {len(pictures)} pictures in {OUT}')


# ---- poses ----


def quaternion(rx, ry, rz):
    """Turns about X, then Y, then Z, in degrees: about the forward axis, the left one and the upward one."""
    q = (0.0, 0.0, 0.0, 1.0)
    for axis, degrees in ((0, rx), (1, ry), (2, rz)):
        half = math.radians(degrees) / 2
        r = [0.0, 0.0, 0.0, math.cos(half)]
        r[axis] = math.sin(half)
        ax, ay, az, aw = r
        bx, by, bz, bw = q
        q = (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)
    return q


# A pose: for each joint it turns, the turn in degrees; `root_z` lowers or raises the whole body.
# Arms: about X lifts an arm out to the side (the left arm with a positive turn, the right with a negative one);
# about Y swings it forward (negative) or back.
STAND = {'upperarm_l': (6, 0, 0), 'upperarm_r': (-6, 0, 0), 'forearm_l': (0, -6, 0), 'forearm_r': (0, -6, 0)}
POSES = [
    ('stand', STAND),
    ('shrug', {'upperarm_l': (22, -6, 0), 'upperarm_r': (-22, -6, 0), 'forearm_l': (30, -70, 0), 'forearm_r': (-30, -70, 0), 'hand_l': (0, -30, 60), 'hand_r': (0, -30, -60),
               'head': (0, 0, 0), 'neck': (8, 0, 0), 'chest': (0, -3, 0)}),
    ('arms_crossed', {'upperarm_l': (10, -32, -18), 'upperarm_r': (-10, -32, 18), 'forearm_l': (-78, -62, 0), 'forearm_r': (78, -70, 0), 'chest': (0, 3, 0)}),
    ('hand_on_hip', {'upperarm_l': (48, 14, 0), 'forearm_l': (-104, -10, 0), 'upperarm_r': (-6, 0, 0), 'forearm_r': (0, -6, 0), 'spine': (-3, 0, 0), 'head': (0, 0, -8)}),
    ('think', {'upperarm_r': (-6, -40, 0), 'forearm_r': (10, -128, 0), 'upperarm_l': (12, -24, -14), 'forearm_l': (-70, -58, 0), 'head': (0, 10, 6), 'neck': (0, 4, 0)}),
    ('point', {'upperarm_r': (-8, -84, 0), 'forearm_r': (0, -6, 0), 'upperarm_l': (6, 0, 0), 'forearm_l': (0, -6, 0), 'chest': (0, 0, 10), 'head': (0, 0, -8)}),
    ('wave', {'upperarm_r': (-128, 0, 0), 'forearm_r': (-34, 0, 0), 'hand_r': (-10, 0, 0), 'upperarm_l': (6, 0, 0), 'forearm_l': (0, -6, 0), 'head': (4, 0, 0)}),
    ('reach', {'upperarm_l': (10, -86, 0), 'upperarm_r': (-10, -86, 0), 'forearm_l': (-8, -4, 0), 'forearm_r': (8, -4, 0), 'chest': (0, 8, 0), 'head': (0, -6, 0)}),
    ('bow', {'spine': (0, 26, 0), 'chest': (0, 22, 0), 'neck': (0, 12, 0), 'upperarm_l': (6, -30, 0), 'upperarm_r': (-6, -30, 0), 'forearm_r': (60, -70, 0)}),
    ('kneel', {'root_z': -9.5, 'thigh_l': (0, -92, 0), 'shin_l': (0, 94, 0), 'thigh_r': (0, 4, 0), 'shin_r': (0, 96, 0), 'foot_r': (0, 46, 0), 'spine': (0, 6, 0),
               'neck': (0, 10, 0), 'upperarm_r': (-8, -40, 0), 'forearm_r': (70, -84, 0), 'upperarm_l': (10, -28, 0), 'forearm_l': (0, -30, 0)}),
    ('slump', {'spine': (0, 10, 0), 'chest': (0, 12, 0), 'neck': (0, 22, 0), 'head': (0, 8, 0), 'upperarm_l': (3, 4, 0), 'upperarm_r': (-3, 4, 0)}),
    ('recoil', {'spine': (0, -8, 0), 'chest': (0, -8, 0), 'upperarm_l': (30, -50, 0), 'upperarm_r': (-30, -50, 0), 'forearm_l': (-30, -90, 0), 'forearm_r': (30, -90, 0),
                'head': (0, -6, 0), 'thigh_r': (0, 10, 0), 'shin_r': (0, 6, 0)}),
    ('head_tilt', {**STAND, 'head': (16, 0, 0), 'neck': (6, 0, 0)}),
]
IDLE = 8  # frames of standing and breathing, after the poses


def frame(pose, breath=0.0):
    """A frame of the animation: for each joint, where it is and how it is turned, in its parent's space."""
    values = []
    for name, parent, position in JOINTS:
        base = JOINTS[parent][2] if parent >= 0 else (0, 0, 0)
        offset = [position[n] - base[n] for n in range(3)]
        turn = list(pose.get(name, (0, 0, 0)))
        if name == 'root':
            offset[2] += pose.get('root_z', 0.0)
        if breath:
            if name == 'chest':
                turn[1] -= 1.6 * breath
            if name == 'head':
                turn[1] += 1.2 * breath
            if name in ('upperarm_l', 'upperarm_r'):
                turn[0] += (1.5 if name.endswith('l') else -1.5) * breath
        x, y, z, w = quaternion(*turn)
        if w > 0:
            x, y, z = -x, -y, -z  # the file keeps three parts of the four, and the reader takes the fourth to be negative
        values.append((offset, (x, y, z)))
    return values


def write_poses():
    frames = [frame(pose) for _, pose in POSES]
    frames += [frame(STAND, math.sin(2 * math.pi * i / IDLE)) for i in range(IDLE)]
    lines = ['MD5Version 10', 'commandline "Misc/make_character_parts.py"', '', f'numFrames {len(frames)}', f'numJoints {len(JOINTS)}', 'frameRate 10',
             f'numAnimatedComponents {len(JOINTS) * 6}', '', 'hierarchy {']
    lines += [f'\t"{name}" {parent} 63 {i * 6}' for i, (name, parent, _) in enumerate(JOINTS)]
    lines += ['}', '', 'bounds {'] + ['\t( -22 -22 -25 ) ( 22 22 42 )'] * len(frames) + ['}', '', 'baseframe {']
    lines += ['\t( %g %g %g ) ( %g %g %g )' % (*offset, *turn) for offset, turn in frames[0]]
    lines.append('}')
    for i, values in enumerate(frames):
        lines += ['', f'frame {i} {{'] + ['\t%.5f %.5f %.5f %.6f %.6f %.6f' % (*offset, *turn) for offset, turn in values] + ['}']
    (OUT / 'human.md5anim').write_text('\n'.join(lines) + '\n')
    names = ['# The poses and animations of parts/human.md5anim: a character built on this skeleton has them all.']
    names += [f'pose {name} {i}' for i, (name, _) in enumerate(POSES)]
    names.append(f'anim idle {len(POSES)} {len(POSES) + IDLE - 1} 6 loop')
    (OUT / 'human.poses').write_text('\n'.join(names) + '\n')


if __name__ == '__main__':
    build()
