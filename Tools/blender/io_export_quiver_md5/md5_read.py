# SPDX-License-Identifier: GPL-2.0-or-later
"""MD5 version 10 reader: the meshes and animations vkQuake loads, Doom 3's included.

Blender-independent. Meshes come back as the exporter's own model types, as the
file has them: positions in game space, MD5 quaternion XYZ (the omitted W is
negative), weights local to their joints, UVs with T running down the image and
triangles wound the MD5 way. Unlike the exporter's model, nothing here is held
to the export limits: any number of weights, Doom 3 shader paths, biases that
do not quite sum to one.
"""

from dataclasses import dataclass
import math
import re

from .model import Joint, Model, Surface, Vertex, Weight

_TOKENS = re.compile(r'"([^"\n]*)"|//([^\n]*)|/\*.*?\*/|([{}()])|([^\s{}()"]+)|(\S)', re.S)


class MD5ReadError(ValueError):
    """The file is not an MD5 version 10 mesh or animation this reader accepts."""


@dataclass(frozen=True)
class AnimJoint:
    name: str
    parent: int
    flags: int  # Bits 1, 2, 4: position X, Y, Z animated; 8, 16, 32: quaternion X, Y, Z.
    offset: int  # First of this joint's animated components in each frame.


@dataclass(frozen=True)
class Animation:
    frame_rate: float
    joints: tuple[AnimJoint, ...]
    base: tuple[tuple[tuple[float, float, float], tuple[float, float, float]], ...]
    frames: tuple[tuple[float, ...], ...]  # Each frame's animated components.

    def pose(self, frame):
        """(position, quaternion XYZ) of every joint, local to its parent, at a frame."""
        raw = self.frames[frame]
        result = []
        for joint, (position, orientation) in zip(self.joints, self.base):
            values = list(position) + list(orientation)
            cursor = joint.offset
            for component in range(6):
                if joint.flags & (1 << component):
                    values[component] = raw[cursor]
                    cursor += 1
            result.append((tuple(values[:3]), tuple(values[3:])))
        return result


class _Tokens:
    """The engine's tokens: quoted strings, braces and parentheses, words; comments
    are skipped, but those just before a token are kept for it."""

    def __init__(self, text, filename):
        self.filename = filename
        self.items = []
        line, last = 1, 0
        comments = []
        for match in _TOKENS.finditer(text):
            line += text.count("\n", last, match.start())
            last = match.start()
            quoted, comment, punctuation, word, stray = match.groups()
            if comment is not None:
                comments.append(comment.strip())
            elif match.group(0).startswith("/*"):
                continue
            elif stray is not None:
                raise MD5ReadError(f"{filename}, line {line}: unexpected {stray!r}")
            else:
                value = quoted if quoted is not None else punctuation if punctuation is not None else word
                self.items.append((value, quoted is not None, line, tuple(comments)))
                comments = []
        self.position = 0

    def _fail(self, message):
        if self.position < len(self.items):
            line = self.items[self.position][2]
        else:
            line = self.items[-1][2] if self.items else 1
        raise MD5ReadError(f"{self.filename}, line {line}: {message}")

    def peek(self):
        return self.items[self.position][0] if self.position < len(self.items) else None

    def comments(self):
        """Comments just before the next token."""
        return self.items[self.position][3] if self.position < len(self.items) else ()

    def pop(self, expected=None):
        if self.position >= len(self.items):
            self._fail(f"expected {expected!r}, found the end of the file" if expected else "unexpected end of file")
        value, quoted, _, _ = self.items[self.position]
        if expected is not None and (value != expected or quoted):
            self._fail(f"expected {expected!r}, found {value!r}")
        self.position += 1
        return value

    def check(self, expected):
        if self.position < len(self.items) and self.items[self.position][0] == expected and \
                not self.items[self.position][1]:
            self.position += 1
            return True
        return False

    def string(self):
        if self.position >= len(self.items):
            self._fail("expected a name, found the end of the file")
        return self.pop()

    def integer(self, description="a whole number"):
        token = self.peek()
        try:
            value = int(token)
        except (TypeError, ValueError):
            self._fail(f"expected {description}, found {token!r}")
        self.position += 1
        return value

    def number(self):
        token = self.peek()
        try:
            value = float(token)
        except (TypeError, ValueError):
            self._fail(f"expected a number, found {token!r}")
        if not math.isfinite(value):
            self._fail(f"{token!r} is not a finite number")
        self.position += 1
        return value

    def vector(self, count=3):
        self.pop("(")
        values = tuple(self.number() for _ in range(count))
        self.pop(")")
        return values

    def count(self, keyword):
        self.pop(keyword)
        value = self.integer(f"the {keyword} count")
        if value < 0:
            self._fail(f"{keyword} is negative")
        return value

    def index(self, keyword, limit):
        """An entry's index, which must be one of the counted entries."""
        value = self.integer(f"the {keyword} index")
        if not 0 <= value < limit:
            self.position -= 1
            self._fail(f"{keyword} {value} is out of range; the file counted {limit}")
        return value


def _header(tokens):
    tokens.pop("MD5Version")
    version = tokens.pop()
    if version != "10":
        tokens.position -= 1
        tokens._fail(f"MD5 version {version} is not supported; only version 10 is")
    if tokens.check("commandline"):
        tokens.string()


def _surface_name(comments):
    """The name the Quiver exporter writes before each mesh: '// Surface: Object:Material'."""
    for comment in reversed(comments):
        if comment.startswith("Surface:"):
            return comment[len("Surface:"):].strip()
    return ""


def _filled(entries, keyword, count, tokens):
    missing = next((i for i, entry in enumerate(entries) if entry is None), None)
    if missing is not None:
        tokens._fail(f"{keyword} {missing} of {count} is missing")
    return entries


def read_mesh(text, filename="md5mesh"):
    """A Model from .md5mesh text; each surface named by its Quiver comment, or ''."""
    tokens = _Tokens(text, filename)
    _header(tokens)
    num_joints = tokens.count("numJoints")
    num_meshes = tokens.count("numMeshes")
    if num_joints < 1:
        tokens._fail("the model has no joints")
    if num_meshes < 1:
        tokens._fail("the model has no meshes")
    tokens.pop("joints")
    tokens.pop("{")
    joints = []
    for index in range(num_joints):
        name = tokens.string()
        parent = tokens.integer("the parent joint")
        if not -1 <= parent < index:
            tokens.position -= 1
            tokens._fail(f"joint {name!r} must come after its parent; its parent is {parent}")
        joints.append(Joint(name, parent, tokens.vector(), tokens.vector()))
    tokens.pop("}")

    surfaces = []
    for _ in range(num_meshes):
        name = _surface_name(tokens.comments())
        tokens.pop("mesh")
        name = name or _surface_name(tokens.comments())
        tokens.pop("{")
        name = name or _surface_name(tokens.comments())
        tokens.pop("shader")
        shader = tokens.string()

        num_verts = tokens.count("numverts")
        verts = [None] * num_verts
        while tokens.check("vert"):
            index = tokens.index("vert", num_verts)
            uv = tokens.vector(2)
            first = tokens.integer("the vertex's first weight")
            count = tokens.integer("the vertex's weight count")
            verts[index] = (uv, first, count)
        _filled(verts, "vert", num_verts, tokens)

        num_tris = tokens.count("numtris")
        triangles = [None] * num_tris
        while tokens.check("tri"):
            index = tokens.index("tri", num_tris)
            triangles[index] = tuple(tokens.index("vertex", num_verts) for _ in range(3))
        _filled(triangles, "tri", num_tris, tokens)

        num_weights = tokens.count("numweights")
        weights = [None] * num_weights
        while tokens.check("weight"):
            index = tokens.index("weight", num_weights)
            joint = tokens.index("joint", num_joints)
            weights[index] = Weight(joint, tokens.number(), tokens.vector())
        _filled(weights, "weight", num_weights, tokens)

        normals = None
        if tokens.peek() == "numnormals":
            # Quiver's addition: one normal for each vertex, in the bind pose's model space.
            if tokens.count("numnormals") != num_verts:
                tokens._fail("a mesh that gives normals gives one for each vertex")
            normals = [None] * num_verts
            while tokens.check("normal"):
                index = tokens.index("normal", num_verts)
                normals[index] = tokens.vector()
            _filled(normals, "normal", num_verts, tokens)
        tokens.pop("}")

        vertices = []
        for index, (uv, first, count) in enumerate(verts):
            if count < 1 or first < 0 or first + count > num_weights:
                tokens._fail(f"mesh {len(surfaces)}, vert {index} has weights {first} to {first + count - 1}, "
                             f"outside the {num_weights} the mesh has")
            vertices.append(Vertex(uv, tuple(weights[first:first + count]),
                                   normals[index] if normals is not None else None))
        surfaces.append(Surface(name, shader, tuple(vertices), tuple(triangles)))
    if tokens.peek() is not None:
        tokens._fail(f"unexpected {tokens.peek()!r} after the last mesh")
    return Model(tuple(joints), tuple(surfaces))


def read_animation(text, filename="md5anim"):
    """An Animation from .md5anim text."""
    tokens = _Tokens(text, filename)
    _header(tokens)
    num_frames = tokens.count("numFrames")
    num_joints = tokens.count("numJoints")
    tokens.pop("frameRate")
    frame_rate = tokens.number()
    num_components = tokens.count("numAnimatedComponents")
    if num_frames < 1:
        tokens._fail("the animation has no frames")
    if frame_rate <= 0:
        tokens._fail("the frame rate must be greater than zero")

    tokens.pop("hierarchy")
    tokens.pop("{")
    joints = []
    for index in range(num_joints):
        name = tokens.string()
        parent = tokens.integer("the parent joint")
        if not -1 <= parent < index:
            tokens.position -= 1
            tokens._fail(f"joint {name!r} must come after its parent; its parent is {parent}")
        flags = tokens.integer("the joint's flags")
        if flags & ~63 or flags < 0:
            tokens.position -= 1
            tokens._fail(f"joint {name!r} has unknown flags {flags}")
        offset = tokens.integer("the joint's first component")
        if offset < 0 or offset + bin(flags).count("1") > num_components:
            tokens.position -= 1
            tokens._fail(f"joint {name!r} reads past the {num_components} animated components")
        joints.append(AnimJoint(name, parent, flags, offset))
    tokens.pop("}")

    tokens.pop("bounds")
    tokens.pop("{")
    while tokens.peek() == "(":
        tokens.vector()
        tokens.vector()
    tokens.pop("}")

    tokens.pop("baseframe")
    tokens.pop("{")
    base = tuple((tokens.vector(), tokens.vector()) for _ in range(num_joints))
    tokens.pop("}")

    frames = [None] * num_frames
    while tokens.check("frame"):
        index = tokens.index("frame", num_frames)
        tokens.pop("{")
        frames[index] = tuple(tokens.number() for _ in range(num_components))
        tokens.pop("}")
    _filled(frames, "frame", num_frames, tokens)
    if tokens.peek() is not None:
        tokens._fail(f"unexpected {tokens.peek()!r} after the last frame")
    return Animation(frame_rate, tuple(joints), base, tuple(frames))


def quaternion(xyz):
    """(x, y, z, w) of an MD5 orientation; W is the negative root, as the engine makes it."""
    x, y, z = xyz
    return x, y, z, -math.sqrt(max(0.0, 1.0 - (x * x + y * y + z * z)))


def bind_position(joints, weights):
    """A vertex's bind-pose position in model space, the way the engine places it."""
    result = [0.0, 0.0, 0.0]
    for weight in weights:
        joint = joints[weight.joint]
        x, y, z, w = quaternion(joint.orientation)
        px, py, pz = weight.position
        # q * p * inverse(q), expanded.
        tx, ty, tz = 2.0 * (y * pz - z * py), 2.0 * (z * px - x * pz), 2.0 * (x * py - y * px)
        rotated = (px + w * tx + y * tz - z * ty, py + w * ty + z * tx - x * tz, pz + w * tz + x * ty - y * tx)
        for axis in range(3):
            result[axis] += weight.bias * (joint.position[axis] + rotated[axis])
    return tuple(result)
