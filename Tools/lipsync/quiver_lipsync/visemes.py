# SPDX-License-Identifier: GPL-2.0-or-later
"""The precise layer: phonemes to face shapes, the way JALI does it.

Each phoneme has a target for the lips (a mix of the Preston Blair visemes
the auto-rig add-on builds from FACS shapes) and a target for the jaw, each
with a dominance: how hard it holds its shape against its neighbours, and
how far before (anticipation) and after (carry-over) it reaches. Lips and jaw
are blended separately (Cohen and Massaro's dominance model), so the lips of
an S before an OO are already rounding while the jaw does what the vowels
say. Then the two JALI axes scale them, phrase by phrase, from how loud and
how high the voice is: jaw (JA) for loudness, lips (LI) for articulation.
Last, what must happen does: lips shut for M, B and P, lower lip to the upper
teeth for F and V, whatever the blend said.

Output is a weight a frame for the FACS shapes (jawOpen, mouthFunnel...).
"""

from dataclasses import dataclass

import numpy as np

# The add-on's viseme table (addon/quiver_autorig/face.py VISEMES): visemes as FACS mixes. Kept in step with it;
# a table exported from Blender (the QAR_VisemeTable text, JSON) can be given instead with --viseme-table.
VISEMES = {
    "V_rest": {},
    "V_AI": {"jawOpen": 0.55, "mouthStretchLeft": 0.2, "mouthStretchRight": 0.2, "mouthUpperUpLeft": 0.15,
             "mouthUpperUpRight": 0.15, "mouthLowerDownLeft": 0.2, "mouthLowerDownRight": 0.2},
    "V_E": {"jawOpen": 0.25, "mouthStretchLeft": 0.45, "mouthStretchRight": 0.45, "mouthSmileLeft": 0.25,
            "mouthSmileRight": 0.25, "mouthUpperUpLeft": 0.2, "mouthUpperUpRight": 0.2,
            "mouthLowerDownLeft": 0.3, "mouthLowerDownRight": 0.3},
    "V_O": {"jawOpen": 0.4, "mouthFunnel": 0.65, "mouthPucker": 0.3},
    "V_U": {"jawOpen": 0.12, "mouthPucker": 0.8, "mouthFunnel": 0.35},
    "V_CDGKNRSThYZ": {"jawOpen": 0.15, "mouthStretchLeft": 0.3, "mouthStretchRight": 0.3,
                      "mouthUpperUpLeft": 0.15, "mouthUpperUpRight": 0.15, "mouthLowerDownLeft": 0.2,
                      "mouthLowerDownRight": 0.2, "mouthSmileLeft": 0.1, "mouthSmileRight": 0.1},
    "V_FV": {"jawOpen": 0.04, "mouthRollLower": 1.0, "mouthUpperUpLeft": 0.5, "mouthUpperUpRight": 0.5,
             "mouthShrugLower": 0.3},
    "V_L": {"jawOpen": 0.35, "mouthUpperUpLeft": 0.2, "mouthUpperUpRight": 0.2, "mouthStretchLeft": 0.15,
            "mouthStretchRight": 0.15},
    "V_MBP": {"mouthPressLeft": 0.6, "mouthPressRight": 0.6, "mouthRollLower": 0.12, "mouthRollUpper": 0.2,
              "mouthClose": 0.1},
    "V_WQ": {"jawOpen": 0.1, "mouthPucker": 1.0, "mouthFunnel": 0.2},
    "V_TH": {"jawOpen": 0.12, "mouthLowerDownLeft": 0.2, "mouthLowerDownRight": 0.2, "mouthUpperUpLeft": 0.1,
             "mouthUpperUpRight": 0.1, "mouthStretchLeft": 0.2, "mouthStretchRight": 0.2},
}

# Every FACS shape the add-on makes (face.py build_shapes), in a fixed order.
FACS = ["jawOpen", "jawForward", "jawLeft", "jawRight", "mouthClose", "mouthFunnel", "mouthPucker", "mouthLeft",
        "mouthRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper", "cheekPuff"]
for _s in ("Left", "Right"):
    FACS += [f"nasolabial{_s}", f"mouthSmile{_s}", f"mouthFrown{_s}", f"mouthDimple{_s}", f"mouthStretch{_s}",
             f"mouthPress{_s}", f"mouthLowerDown{_s}", f"mouthUpperUp{_s}", f"cheekSuck{_s}", f"cheekSquint{_s}",
             f"noseSneer{_s}", f"eyeBlink{_s}", f"eyeWide{_s}", f"eyeSquint{_s}", f"browInnerUp{_s}",
             f"browOuterUp{_s}", f"browDown{_s}"]
FACS.append("browInnerUp")

# What the precise layer owns: jaw and lips. The rest of the face is the expressive layer's.
MOUTH = [n for n in FACS if n.startswith(("jaw", "mouth"))]

# Lip shapes JALI's LI axis scales (articulation: rounding, spreading, lip raising and lowering).
LIP_SHAPES = [n for n in MOUTH if not n.startswith("jaw") and n != "mouthClose"]


@dataclass
class Phone:
    mix: dict          # viseme -> weight: the lip target
    jaw: float         # jawOpen target
    lip_dom: float     # dominance of its lip target
    jaw_dom: float     # dominance of its jaw target
    ante: float        # anticipation, s: how long before it its lips begin to show
    carry: float       # carry-over, s


def _p(mix, jaw, lip_dom, jaw_dom, ante=0.08, carry=0.06):
    return Phone(mix if isinstance(mix, dict) else {mix: 1.0}, jaw, lip_dom, jaw_dom, ante, carry)


# ARPAbet -> targets. Bilabials and labiodentals dominate hard and briefly; rounded sounds reach far ahead (lip
# rounding is anticipated by up to a couple of hundred ms); tongue consonants hardly hold the lips at all, so their
# lips are their neighbours' (the s in "soon" is rounded, in "seen" spread).
PHONES = {
    "AA": _p("V_AI", 0.60, 0.55, 0.8), "AE": _p("V_AI", 0.50, 0.55, 0.8), "AH": _p("V_AI", 0.42, 0.45, 0.7),
    "AO": _p("V_O", 0.50, 0.6, 0.8, 0.12), "EH": _p("V_E", 0.35, 0.55, 0.7), "IH": _p("V_E", 0.22, 0.45, 0.6),
    "IY": _p("V_E", 0.15, 0.6, 0.6), "UH": _p("V_U", 0.18, 0.6, 0.6, 0.14), "UW": _p("V_U", 0.12, 0.8, 0.6, 0.18, 0.1),
    "ER": _p({"V_CDGKNRSThYZ": 0.6, "V_WQ": 0.4}, 0.2, 0.5, 0.6, 0.1),
    # diphthongs: two targets, each half the phone
    "AY": [_p("V_AI", 0.55, 0.55, 0.8), _p("V_E", 0.2, 0.45, 0.6)],
    "AW": [_p("V_AI", 0.55, 0.55, 0.8), _p("V_U", 0.15, 0.6, 0.6)],
    "OY": [_p("V_O", 0.42, 0.6, 0.8), _p("V_E", 0.18, 0.45, 0.6)],
    "EY": [_p("V_E", 0.32, 0.55, 0.7), _p("V_E", 0.18, 0.45, 0.6)],
    "OW": [_p("V_O", 0.42, 0.7, 0.8, 0.14), _p("V_U", 0.15, 0.7, 0.6)],
    "M": _p("V_MBP", 0.0, 1.0, 0.9, 0.05, 0.04), "B": _p("V_MBP", 0.0, 1.0, 0.9, 0.05, 0.04),
    "P": _p("V_MBP", 0.0, 1.0, 0.9, 0.05, 0.04),
    "F": _p("V_FV", 0.06, 1.0, 0.8, 0.06, 0.04), "V": _p("V_FV", 0.06, 1.0, 0.8, 0.06, 0.04),
    "W": _p("V_WQ", 0.08, 0.9, 0.5, 0.18, 0.08), "R": _p({"V_CDGKNRSThYZ": 0.5, "V_WQ": 0.5}, 0.15, 0.5, 0.4, 0.12),
    "SH": _p({"V_CDGKNRSThYZ": 0.5, "V_O": 0.5}, 0.12, 0.6, 0.5, 0.1),
    "ZH": _p({"V_CDGKNRSThYZ": 0.5, "V_O": 0.5}, 0.12, 0.6, 0.5, 0.1),
    "CH": _p({"V_CDGKNRSThYZ": 0.5, "V_O": 0.5}, 0.12, 0.6, 0.5, 0.1),
    "JH": _p({"V_CDGKNRSThYZ": 0.5, "V_O": 0.5}, 0.12, 0.6, 0.5, 0.1),
    "TH": _p("V_TH", 0.12, 0.5, 0.5), "DH": _p("V_TH", 0.10, 0.3, 0.4),
    "L": _p("V_L", 0.25, 0.25, 0.5), "S": _p("V_CDGKNRSThYZ", 0.08, 0.3, 0.6), "Z": _p("V_CDGKNRSThYZ", 0.08, 0.25, 0.5),
    "T": _p("V_CDGKNRSThYZ", 0.12, 0.15, 0.4), "D": _p("V_CDGKNRSThYZ", 0.12, 0.15, 0.4),
    "N": _p("V_CDGKNRSThYZ", 0.12, 0.15, 0.4), "K": _p("V_CDGKNRSThYZ", 0.18, 0.12, 0.4),
    "G": _p("V_CDGKNRSThYZ", 0.18, 0.12, 0.4), "NG": _p("V_CDGKNRSThYZ", 0.15, 0.12, 0.4),
    "Y": _p("V_E", 0.12, 0.3, 0.4), "HH": _p("V_AI", 0.3, 0.05, 0.15),
}
REST = _p("V_rest", 0.0, 0.8, 0.8, 0.1, 0.12)
BILABIAL = {"M", "B", "P"}
LABIODENTAL = {"F", "V"}


@dataclass
class Settings:
    fps: float = 60.0
    lead: float = 0.035        # the mouth moves this much ahead of the sound
    pause: float = 0.14        # a gap between words at least this long lets the mouth rest
    jaw: float = 1.0           # JA and LI multipliers on top of what the voice gives
    lip: float = 1.0
    jali_range: float = 1.0    # how much loudness and pitch move JA and LI (0: not at all)
    shape: float = 1.5         # the dominance falloff's power


def _target_vector(mix, table, index):
    v = np.zeros(len(index))
    for vis, w in mix.items():
        for facs, a in table.get(vis, {}).items():
            if facs in index and facs != "jawOpen":
                v[index[facs]] += w * a
    return v


def segments(phones, words, s):
    """Timed targets: [(Phone, start, end, ARPAbet)] with diphthongs split and rests in the pauses."""
    out = []
    end_prev = 0.0
    for p, a, b in phones:
        if a - end_prev >= s.pause:
            out.append((REST, end_prev, a, "sil"))
        spec = PHONES.get(p, PHONES["AH"])
        if isinstance(spec, list):
            m = (a + b) / 2
            out += [(spec[0], a, m, p), (spec[1], m, b, p)]
        else:
            out.append((spec, a, b, p))
        end_prev = b
    out.insert(0, (REST, -1.0, phones[0][1] if phones else 0.0, "sil"))
    out.append((REST, end_prev, end_prev + 10.0, "sil"))
    return out


def dominance(segs, t, s):
    """(n frames, m segments) lip and jaw dominances. Full inside the middle half of a segment, falling off
    exp(-(d / reach)^shape) with the distance d past its edge; reach is its anticipation before, carry-over after."""
    a = np.array([x[1] for x in segs])
    b = np.array([x[2] for x in segs])
    mid, half = (a + b) / 2, (b - a) / 4
    lo, hi = mid - half, mid + half
    ante = np.array([x[0].ante for x in segs]) + half
    carry = np.array([x[0].carry for x in segs]) + half
    tt = t[:, None]
    d_before = np.clip(lo[None] - tt, 0, None)
    d_after = np.clip(tt - hi[None], 0, None)
    fall = np.exp(-(d_before / ante[None]) ** s.shape - (d_after / carry[None]) ** s.shape)
    lip = fall * np.array([x[0].lip_dom for x in segs])[None]
    jaw = fall * np.array([x[0].jaw_dom for x in segs])[None]
    return lip, jaw


def phrases(phones, s):
    """[(start, end)] runs of speech between pauses."""
    out = []
    for p, a, b in phones:
        if out and a - out[-1][1] < s.pause * 1.8:
            out[-1][1] = b
        else:
            out.append([a, b])
    return [tuple(x) for x in out]


def jali_axes(phones, t, level_db, f0, s):
    """JA and LI a frame. Per phrase: JA from its loudness against the line's, LI from its loudness and how far its
    pitch moves; within a phrase the jaw also follows the syllables' energy."""
    n = len(t)
    JA, LI = np.full(n, s.jaw), np.full(n, s.lip)
    voiced = level_db > (np.percentile(level_db, 95) - 35)
    if not voiced.any():
        return JA, LI, []
    ref_db = float(np.median(level_db[voiced]))
    f0v = f0[f0 > 0]
    ref_f0 = float(np.median(f0v)) if len(f0v) else 0.0
    ref_range = float(np.std(np.log(f0v))) if len(f0v) > 4 else 0.0
    report = []
    for a, b in phrases(phones, s):
        m = (t >= a) & (t <= b)
        if not m.any():
            continue
        loud = float(np.median(level_db[m & voiced])) if (m & voiced).any() else ref_db
        pf = f0[m & (f0 > 0)]
        prange = float(np.std(np.log(pf))) if len(pf) > 4 else ref_range
        phigh = float(np.median(pf)) if len(pf) else ref_f0
        z_loud = np.clip((loud - ref_db) / 6.0, -1.5, 1.5)           # 6 dB louder: one step
        z_pitch = np.clip((prange - ref_range) / max(ref_range, 0.02), -1, 1) * 0.5 + \
            (np.clip(np.log(phigh / ref_f0) / 0.15, -1, 1) * 0.5 if ref_f0 and phigh else 0)
        ja = 1.0 + s.jali_range * 0.25 * z_loud
        li = 1.0 + s.jali_range * (0.15 * z_loud + 0.2 * z_pitch)
        JA[m] *= ja
        LI[m] *= li
        report.append((a, b, round(float(ja * s.jaw), 3), round(float(li * s.lip), 3)))
    # syllable energy within the phrase: the jaw opens more on the loud parts of a phrase, less on the soft
    e = np.clip((level_db - (ref_db - 18)) / 18, 0, 1.3)
    k = max(1, int(s.fps * 0.04))
    e = np.convolve(e, np.ones(2 * k + 1) / (2 * k + 1), mode="same")
    JA *= 0.75 + 0.3 * e * s.jali_range + 0.25 * (1 - s.jali_range)
    return JA, LI, report


def _trapezoid(t, a, b, ramp, fps):
    """1 over [a, b] (widened to cover at least one frame), ramping to 0 over ramp either side."""
    if b - a < 1.0 / fps:
        c = (a + b) / 2
        a, b = c - 0.5 / fps, c + 0.5 / fps
    return np.clip(np.minimum((t - (a - ramp)) / ramp, ((b + ramp) - t) / ramp), 0, 1)


def bake(alignment, level_db, f0, n, s=Settings(), table=None):
    """{FACS name: weights, a frame} for the mouth and jaw, and a report of the JALI axes."""
    table = table or VISEMES
    index = {name: i for i, name in enumerate(FACS)}
    t = np.arange(n) / s.fps + s.lead
    phones = alignment.phones
    segs = segments(phones, alignment.words, s)
    lip_d, jaw_d = dominance(segs, t, s)
    targets = np.stack([_target_vector(x[0].mix, table, index) for x in segs])           # m x F
    jaw_t = np.array([x[0].jaw for x in segs])
    lips = (lip_d @ targets) / np.maximum(lip_d.sum(1, keepdims=True), 1e-6)
    jaw = (jaw_d @ jaw_t) / np.maximum(jaw_d.sum(1), 1e-6)

    JA, LI, report = jali_axes(phones, t - s.lead, level_db, f0, s)
    W = lips.copy()
    li = [index[x] for x in LIP_SHAPES]
    W[:, li] *= LI[:, None]
    W[:, index["jawOpen"]] = jaw * JA

    # what must happen does: closures after the axes, so a shout still closes for its Ms
    J, C = index["jawOpen"], index["mouthClose"]
    closure = np.zeros(n)
    labio = np.zeros(n)
    for p, a, b in phones:
        if p in BILABIAL:
            closure = np.maximum(closure, _trapezoid(t, a + 0.15 * (b - a), b - 0.1 * (b - a), 0.03, s.fps))
        elif p in LABIODENTAL:
            labio = np.maximum(labio, _trapezoid(t, a + 0.1 * (b - a), b - 0.1 * (b - a), 0.035, s.fps))
    openers = [index[x] for x in ("mouthFunnel", "mouthPucker", "mouthLowerDownLeft", "mouthLowerDownRight",
                                  "mouthUpperUpLeft", "mouthUpperUpRight", "mouthStretchLeft", "mouthStretchRight")]
    mbp = _target_vector({"V_MBP": 1.0}, table, index)
    shut = W.copy()
    shut[:, openers] *= 0.15
    shut[:, J] = np.minimum(W[:, J], 0.05)
    shut = np.maximum(shut, mbp[None])
    shut[:, C] = np.maximum(shut[:, C], 2.0 * shut[:, J])        # lips sealed over what jaw is left
    W = W + (shut - W) * closure[:, None]
    fv = _target_vector({"V_FV": 1.0}, table, index)
    tuck = W.copy()
    for name in ("mouthFunnel", "mouthPucker", "mouthLowerDownLeft", "mouthLowerDownRight"):
        tuck[:, index[name]] *= 0.3
    tuck[:, J] = np.minimum(W[:, J], 0.1)
    tuck = np.maximum(tuck, fv[None] * 0.9)
    W = W + (tuck - W) * labio[:, None]

    W = np.clip(W, 0, 1)
    return {name: W[:, i] for name, i in index.items() if name in MOUTH}, report


def load_table(path):
    import json
    with open(path) as f:
        return json.load(f)
