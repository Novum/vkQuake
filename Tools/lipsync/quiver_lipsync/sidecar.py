# SPDX-License-Identifier: GPL-2.0-or-later
"""Quiver lip sync sidecar, version 1: writing and reading. No numpy needed to read.

A .lipsync sits beside the sound it was baked from (sound/vo/foo.wav and
sound/vo/foo.lipsync) and holds, for each face shape it moves, a curve of
weights: keys at whole frames of a fixed rate, straight lines between them.
docs/lipsync.md describes the layout. Little-endian, a 16-byte header
("QLIP", version, chunk count, flags), then chunks as in an .mdx: a
four-letter kind, a length, the bytes, padding to four. Readers skip kinds
they do not know.
"""

import struct
from dataclasses import dataclass, field

MAGIC = b"QLIP"
VERSION = 1
MAX_STEP = 0xFFFF   # frames between two keys of a curve
QUANT = 0xFFFF      # a weight is kept as an unsigned 16-bit fraction of one


class LipsyncError(ValueError):
    pass


@dataclass
class Lipsync:
    rate: float                       # keys per second
    frames: int                       # length, in keys
    sample_rate: int = 0              # of the sound it was baked from; for information
    sound: str = ""                   # the sound it belongs to, as the game names it ("vo/foo.wav")
    curves: dict = field(default_factory=dict)   # shape name -> [(frame, weight)], frames rising
    words: list = field(default_factory=list)    # [(word, start s, end s)]
    phones: list = field(default_factory=list)   # [(phone, start s, end s)]
    info: dict = field(default_factory=dict)
    caption: str = None               # what the line says, for closed captions; "" for none; None to leave it to the transcript
    speaker: str = ""                 # who says it, for the caption
    color: tuple = None               # the speaker's colour as (red, green, blue), 0 to 255; None for the engine's pick

    @property
    def duration(self):
        return self.frames / self.rate if self.rate else 0.0

    def caption_text(self):
        """The words a caption shows, as the engine finds them: the caption, else the transcript the line was baked
        from, else its words put together; None when there are none."""
        if self.caption is not None:
            return self.caption
        if self.info.get("transcript"):
            return self.info["transcript"]
        return " ".join(w for w, _, _ in self.words) or None

    def sample(self, name, t):
        """The weight of a shape at t seconds, as the engine samples it."""
        keys = self.curves.get(name)
        if not keys:
            return 0.0
        f = t * self.rate
        if f <= keys[0][0]:
            return keys[0][1]
        for (f0, v0), (f1, v1) in zip(keys, keys[1:]):
            if f <= f1:
                return v0 + (v1 - v0) * (f - f0) / (f1 - f0)
        return keys[-1][1]


def parse_color(text):
    """(red, green, blue) from 0 to 255 for "#rrggbb", "#rgb" or three numbers ("1 0.8 0.4", or "255 204 102"
    when any is above 1), as the engine reads a colour."""
    t = text.strip()
    try:
        if t.startswith("#"):
            h = t[1:]
            if len(h) == 3:
                return tuple(int(c, 16) * 17 for c in h)
            if len(h) == 6:
                return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))
        else:
            v = [float(x) for x in t.replace(",", " ").split()]
            if len(v) == 3 and all(x >= 0 for x in v):
                k = 255.0 if max(v) > 1.0 else 1.0
                return tuple(int(round(min(x / k, 1.0) * 255)) for x in v)
    except ValueError:
        pass
    raise LipsyncError(f"{text!r} is not a colour: use #rrggbb or three numbers")


def reduce_curve(values, tolerance=0.004):
    """Sparse keys for a dense curve (one value a frame): the fewest keys whose straight lines stay within
    tolerance of every frame (Ramer-Douglas-Peucker on frame/value), values quantised as they will be kept."""
    n = len(values)
    q = [round(min(max(float(v), 0.0), 1.0) * QUANT) / QUANT for v in values]
    if n == 0:
        return []
    if max(q) <= tolerance:
        return []                      # a shape that never moves is not written
    keep = {0, n - 1}
    stack = [(0, n - 1)]
    while stack:
        a, b = stack.pop()
        if b - a < 2:
            continue
        va, vb = q[a], q[b]
        worst, at = -1.0, -1
        for i in range(a + 1, b):
            line = va + (vb - va) * (i - a) / (b - a)
            err = abs(q[i] - line)
            if err > worst:
                worst, at = err, i
        if worst > tolerance:
            keep.add(at)
            stack.append((a, at))
            stack.append((at, b))
    frames = sorted(keep)
    # no gap longer than a u16 step
    out = []
    for f in frames:
        while out and f - out[-1] > MAX_STEP:
            g = out[-1] + MAX_STEP
            out.append(g)
        out.append(f)
    return [(f, q[f]) for f in out]


class _Strings:
    def __init__(self):
        self.data = bytearray(b"\0")
        self.offsets = {"": 0}

    def add(self, text):
        if text not in self.offsets:
            raw = text.encode("utf-8")
            if b"\0" in raw:
                raise LipsyncError(f"string {text!r} has a NUL in it")
            self.offsets[text] = len(self.data)
            self.data += raw + b"\0"
        return self.offsets[text]


def _chunk(fourcc, payload):
    return fourcc + struct.pack("<I", len(payload)) + bytes(payload) + b"\0" * ((-len(payload)) % 4)


def validate(ls):
    if not ls.rate > 0:
        raise LipsyncError("the key rate is above zero")
    if ls.frames < 0:
        raise LipsyncError("a length of no frames or more")
    for name, keys in ls.curves.items():
        if not name:
            raise LipsyncError("a curve without a name")
        last = None
        for f, v in keys:
            if last is not None and not (0 < f - last <= MAX_STEP):
                raise LipsyncError(f"curve {name}: keys rising, at most {MAX_STEP} frames apart")
            if not 0.0 <= v <= 1.0:
                raise LipsyncError(f"curve {name}: weights from 0 to 1")
            last = f
        if keys and keys[0][0] > MAX_STEP:
            raise LipsyncError(f"curve {name}: its first key at most {MAX_STEP} frames in")


def write(ls):
    validate(ls)
    s = _Strings()
    chunks = []
    if ls.info:
        p = struct.pack("<I", len(ls.info))
        for k, v in ls.info.items():
            p += struct.pack("<II", s.add(str(k)), s.add(str(v)))
        chunks.append((b"INFO", p))
    chunks.append((b"HEAD", struct.pack("<fIIfI", float(ls.rate), int(ls.frames), int(ls.sample_rate),
                                        float(ls.duration), s.add(ls.sound))))
    names = list(ls.curves)
    chunks.append((b"SHAP", struct.pack(f"<I{len(names)}I", len(names), *[s.add(n) for n in names])))
    p = bytearray()
    for n in names:
        keys = ls.curves[n]
        p += struct.pack("<I", len(keys))
        prev = 0
        for f, v in keys:
            p += struct.pack("<HH", f - prev, int(round(v * QUANT)))
            prev = f
    chunks.append((b"CURV", p))
    for kind, items in ((b"WORD", ls.words), (b"PHON", ls.phones)):
        if items:
            p = struct.pack("<I", len(items))
            for text, a, b in items:
                p += struct.pack("<Iff", s.add(text), float(a), float(b))
            chunks.append((kind, p))
    if ls.caption is not None or ls.speaker or ls.color:
        text = ls.caption_text() or ""
        r, g, b = ls.color if ls.color else (0, 0, 0)
        chunks.append((b"CAPT", struct.pack("<IIBBBB", s.add(text), s.add(ls.speaker or ""), r, g, b,
                                            1 if ls.color else 0)))
    chunks.insert(0, (b"STRS", bytes(s.data)))
    out = bytearray(MAGIC + struct.pack("<3I", VERSION, len(chunks), 0))
    for fourcc, payload in chunks:
        out += _chunk(fourcc, payload)
    return bytes(out)


def read(data):
    if len(data) < 16 or data[:4] != MAGIC:
        raise LipsyncError("not a lip sync file")
    version, count, _ = struct.unpack_from("<3I", data, 4)
    if version != VERSION:
        raise LipsyncError(f"version {version}; this reader knows {VERSION}")
    strings, pos = b"", 16
    head = names = curv = None
    info, words, phones = {}, [], []
    caption = None
    speaker, color = "", None

    def text(o):
        if o >= len(strings):
            raise LipsyncError("a string offset past the string table")
        return strings[o:strings.index(b"\0", o)].decode("utf-8")

    bodies = []
    for _ in range(count):
        if pos + 8 > len(data):
            raise LipsyncError("the file ends inside a chunk header")
        fourcc = data[pos:pos + 4]
        (size,) = struct.unpack_from("<I", data, pos + 4)
        body = data[pos + 8:pos + 8 + size]
        if len(body) != size:
            raise LipsyncError(f"chunk {fourcc!r} runs past the end of the file")
        pos += 8 + size + ((-size) % 4)
        if fourcc == b"STRS":
            strings = body
            if strings[-1:] != b"\0":
                raise LipsyncError("the string table does not end with a NUL")
        else:
            bodies.append((fourcc, body))
    for fourcc, body in bodies:
        if fourcc == b"HEAD":
            head = struct.unpack_from("<fIIfI", body)
        elif fourcc == b"SHAP":
            (n,) = struct.unpack_from("<I", body)
            names = [text(o) for o in struct.unpack_from(f"<{n}I", body, 4)]
        elif fourcc == b"CURV":
            curv = body
        elif fourcc == b"INFO":
            (n,) = struct.unpack_from("<I", body)
            for i in range(n):
                k, v = struct.unpack_from("<II", body, 4 + 8 * i)
                info[text(k)] = text(v)
        elif fourcc == b"CAPT":
            if len(body) < 12:
                raise LipsyncError("CAPT is shorter than its 12 bytes")
            t, sp, r, g, b, flags = struct.unpack_from("<IIBBBB", body)
            caption, speaker = text(t), text(sp)
            color = (r, g, b) if flags & 1 else None
        elif fourcc in (b"WORD", b"PHON"):
            (n,) = struct.unpack_from("<I", body)
            lst = words if fourcc == b"WORD" else phones
            for i in range(n):
                o, a, b = struct.unpack_from("<Iff", body, 4 + 12 * i)
                lst.append((text(o), a, b))
    if head is None or names is None or curv is None:
        raise LipsyncError("a HEAD, a SHAP and a CURV chunk are needed")
    ls = Lipsync(rate=head[0], frames=head[1], sample_rate=head[2], sound=text(head[4]), info=info,
                 words=words, phones=phones, caption=caption, speaker=speaker, color=color)
    o = 0
    for n in names:
        if o + 4 > len(curv):
            raise LipsyncError("CURV ends before its curves do")
        (k,) = struct.unpack_from("<I", curv, o)
        o += 4
        if o + 4 * k > len(curv):
            raise LipsyncError(f"curve {n} runs past CURV")
        keys, f = [], 0
        for i in range(k):
            step, v = struct.unpack_from("<HH", curv, o + 4 * i)
            f += step
            keys.append((f, v / QUANT))
        o += 4 * k
        ls.curves[n] = keys
    validate(ls)
    return ls
