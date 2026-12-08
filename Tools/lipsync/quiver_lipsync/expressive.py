# SPDX-License-Identifier: GPL-2.0-or-later
"""The expressive layer: the face above and around the mouth, from the sound of the voice.

A layer is anything with run(): given the line, its alignment and its
measurements, it gives weights a frame for any of the FACS shapes. Two are
here:

- Audio2Face: NVIDIA Audio2Face-3D (the SDK is MIT; the models are under the
  NVIDIA Open Model License), its v2.3 regression network run on the CPU with
  onnxruntime. The network gives a whole face mesh a frame (its actor's,
  61520 vertices); the same blendshape solve the SDK does turns that into the
  ARKit weights of that actor's 52 shapes, which have our names. No CUDA, no
  TensorRT: about real time on a laptop CPU.
- Procedural: blinks, brows that go up on pitch peaks, eyes and cheeks that
  follow emphasis. No model, always there.

blend() puts a layer together with the precise layer: the precise layer
owns the jaw and lips, the expressive layer the rest, and it may add to the
mouth what the precise layer does not do (a smile, a frown) and a little of
its own motion on top.
"""

import hashlib
import json
import math
import os
from pathlib import Path

import numpy as np

from . import visemes


class Layer:
    name = "none"

    def run(self, x, rate, fps, n, alignment, level_db, f0):
        return {}


# ---------------------------------------------------------------- procedural

class Procedural(Layer):
    name = "procedural"

    def __init__(self, strength=1.0, seed=None):
        self.strength, self.seed = strength, seed

    def run(self, x, rate, fps, n, alignment, level_db, f0):
        seed = self.seed if self.seed is not None else int(hashlib.sha1(x[: rate].tobytes()).hexdigest()[:8], 16)
        rng = np.random.default_rng(seed)
        t = np.arange(n) / fps
        out = {k: np.zeros(n) for k in ("eyeBlinkLeft", "eyeBlinkRight", "browInnerUp", "browInnerUpLeft",
                                         "browInnerUpRight", "browOuterUpLeft", "browOuterUpRight", "browDownLeft",
                                         "browDownRight", "eyeWideLeft", "eyeWideRight", "eyeSquintLeft",
                                         "eyeSquintRight", "cheekSquintLeft", "cheekSquintRight", "noseSneerLeft",
                                         "noseSneerRight", "cheekPuff")}
        dur = n / fps

        # blinks: at the start of phrases after a pause (people blink as they begin), and every 2.5-5 s besides
        times = []
        for a, b in visemes.phrases(alignment.phones, visemes.Settings()):
            if rng.random() < 0.7:
                times.append(max(0.0, a - 0.05 - 0.1 * rng.random()))
        tt = 0.4 + rng.random() * 1.5
        while tt < dur:
            times.append(tt)
            tt += 2.5 + 2.5 * rng.random()
        times.sort()
        kept = []
        for b in times:
            if not kept or b - kept[-1] > 1.2:
                kept.append(b)
        for b in kept:
            # down in 70 ms, held 40 ms, up in 160 ms; the right eye a few ms behind the left
            for name, lag in (("eyeBlinkLeft", 0.0), ("eyeBlinkRight", 0.008)):
                u = t - b - lag
                w = np.where(u < 0, 0, np.where(u < 0.07, np.sin(u / 0.07 * math.pi / 2) ** 2,
                             np.where(u < 0.11, 1.0, np.where(u < 0.27, np.cos((u - 0.11) / 0.16 * math.pi / 2) ** 2, 0))))
                out[name] = np.maximum(out[name], w)

        # brows on pitch peaks: smoothed log pitch, peaks a step above their phrase
        lf = np.where(f0 > 0, np.log(np.maximum(f0, 1)), np.nan)
        k = max(1, int(fps * 0.06))
        valid = ~np.isnan(lf)
        if valid.sum() > 5:
            filled = np.interp(np.arange(n), np.nonzero(valid)[0], lf[valid])
            sm = np.convolve(filled, np.ones(2 * k + 1) / (2 * k + 1), mode="same")
            base = np.median(lf[valid])
            span = int(fps * 0.25)
            for i in range(span, n - span):
                if not valid[max(0, i - k):i + k].any():
                    continue
                if sm[i] == sm[i - span:i + span].max() and sm[i] - base > 0.06:
                    amp = min(1.0, (sm[i] - base) / 0.25) * 0.55
                    g = np.exp(-((t - t[i]) / 0.22) ** 2) * amp
                    for nm in ("browInnerUp", "browInnerUpLeft", "browInnerUpRight"):
                        out[nm] = np.maximum(out[nm], g)
                    for nm in ("browOuterUpLeft", "browOuterUpRight"):
                        out[nm] = np.maximum(out[nm], g * 0.7)
                    for nm in ("eyeWideLeft", "eyeWideRight"):
                        out[nm] = np.maximum(out[nm], g * 0.3)

        # emphasis: the loudest parts of the line squint the eyes and lift the cheeks a little
        voiced = level_db > np.percentile(level_db, 95) - 35
        if voiced.any():
            ref = np.percentile(level_db[voiced], 80)
            e = np.clip((level_db - ref) / 6, 0, 1)
            e = np.convolve(e, np.ones(2 * k + 1) / (2 * k + 1), mode="same")
            for s in ("Left", "Right"):
                out["eyeSquint" + s] = np.maximum(out["eyeSquint" + s], 0.25 * e)
                out["cheekSquint" + s] = np.maximum(out["cheekSquint" + s], 0.2 * e)
                out["browDown" + s] = np.maximum(out["browDown" + s], 0.12 * e)
            # and a slow breathing of the cheeks with the voice
            out["cheekSquintLeft"] += 0.05 * np.clip((level_db - (ref - 20)) / 20, 0, 1)
            out["cheekSquintRight"] += 0.05 * np.clip((level_db - (ref - 20)) / 20, 0, 1)
        # a puff of air held behind closed lips before a P or B
        for p, a, b in alignment.phones:
            if p in ("P", "B"):
                out["cheekPuff"] = np.maximum(out["cheekPuff"], 0.12 * np.exp(-((t - (a + b) / 2) / 0.04) ** 2))
        return {k: np.clip(v * self.strength, 0, 1) for k, v in out.items()}


# ---------------------------------------------------------------- Audio2Face

class Audio2Face(Layer):
    """NVIDIA Audio2Face-3D v2.3 (regression) on the CPU. model_dir is a downloaded Hugging Face model folder
    (nvidia/Audio2Face-3D-v2.3-Mark, -Claire or -James): network.onnx, network_info.json, model_config.json,
    model_data.npz, implicit_emo_db.npz, bs_skin.npz, bs_skin_config.json."""
    name = "audio2face"

    def __init__(self, model_dir, emotion=None, fps=30.0, threads=0, relative=True):
        self.dir = Path(model_dir)
        self.relative = relative
        need = ["network.onnx", "network_info.json", "model_config.json", "model_data.npz", "implicit_emo_db.npz",
                "bs_skin.npz", "bs_skin_config.json"]
        missing = [f for f in need if not (self.dir / f).exists()]
        if missing:
            raise FileNotFoundError(f"{self.dir}: no {', '.join(missing)}")
        import onnxruntime  # noqa: F401  (fail here, not half way through)
        self.emotion = emotion or {}
        self.fps = fps
        self.threads = threads

    def _solver(self, info, cfg):
        bs = np.load(self.dir / "bs_skin.npz")
        md = np.load(self.dir / "model_data.npz")
        bc = json.load(open(self.dir / "bs_skin_config.json"))["blendshape_params"]
        names = [x.decode() for x in bs["poseNames"]][1:]          # the first is the neutral
        neutral = bs["neutral"].astype(np.float64)
        sel = bs["frontalMask"].astype(np.int64) if "frontalMask" in bs.files else np.arange(len(neutral))
        active = np.array(bc["bsSolveActivePoses"], bool)
        act = [i for i, a in enumerate(active) if a]
        B = np.stack([bs[names[i]][sel].reshape(-1) for i in act], 1).astype(np.float64)   # (3V', A)

        # the network's face, composed as the SDK's AnimatorSkin does: upper and lower face apart
        mean = md["shapes_mean_skin"].astype(np.float64)
        y = mean[:, 1]
        level, soft = cfg["face_mask_level"], cfg["face_mask_softness"]
        mask_lower = 1 / (1 + np.exp(-(level - (y - y.min()) / (y.max() - y.min())) / soft))
        M = md["shapes_matrix_skin"][:, sel].astype(np.float64)                             # (272, V', 3)
        ml = mask_lower[sel][None, :, None]
        Pl = (M * ml).reshape(M.shape[0], -1) @ B          # (272, A): what lower-face PCA weights solve to
        Pu = (M * (1 - ml)).reshape(M.shape[0], -1) @ B
        lip = md["lip_open_pose_delta"][sel].astype(np.float64)
        eye = md["eye_close_pose_delta"][sel].astype(np.float64)
        off = (mean[sel] - neutral[sel]).reshape(-1) @ B   # the PCA mean against the blendshapes' neutral
        lip_l = (lip * ml[0]).reshape(-1) @ B
        lip_u = (lip * (1 - ml[0])).reshape(-1) @ B
        eye_l = (eye * ml[0]).reshape(-1) @ B
        eye_u = (eye * (1 - ml[0])).reshape(-1) @ B

        # the SDK's regularisation, scaled by the face's size against the template's
        bb = np.linalg.norm(neutral.max(0) - neutral.min(0))
        scale = (bb / bc["templateBBSize"]) ** 2
        A_n = len(act)
        sym = []
        sp = bc.get("bsSolveSymmetryPoses", [])
        if sp:
            groups = {}
            for i, g in enumerate(sp):
                if g >= 0 and active[i]:
                    groups.setdefault(g, []).append(act.index(i))
            for g in groups.values():
                if len(g) == 2:
                    r = np.zeros(A_n)
                    r[g[0]], r[g[1]] = 1, -1
                    sym.append(r)
        S = np.array(sym) if sym else np.zeros((0, A_n))
        temporal = bc["strengthTemporalSmoothing"] * 100 * scale
        A = B.T @ B + bc["strengthL1regularization"] ** 2 * 0.25 * scale * np.ones((A_n, A_n)) + \
            bc["strengthL2regularization"] * 10 * scale * np.eye(A_n) + temporal * np.eye(A_n) + \
            bc["strengthSymmetry"] * 10 * scale * S.T @ S
        mult = np.array(bc.get("bsWeightMultipliers") or [1.0] * len(names))
        offs = np.array(bc.get("bsWeightOffsets") or [0.0] * len(names))
        return dict(names=names, act=act, A=A, Pl=Pl, Pu=Pu, off=off, lip=(lip_l, lip_u), eye=(eye_l, eye_u),
                    temporal=temporal, mult=mult, offs=offs)

    def run(self, x, rate, fps, n, alignment, level_db, f0):
        import onnxruntime as ort
        from scipy.optimize import lsq_linear
        from . import audio
        info = json.load(open(self.dir / "network_info.json"))
        cfg = json.load(open(self.dir / "model_config.json"))["config"]
        p, ap = info["params"], info["audio_params"]
        sr, blen, bofs = ap["samplerate"], ap["buffer_len"], ap["buffer_ofs"]
        x16 = audio.resample(x, rate, sr) * cfg.get("input_strength", 1.0)

        emo = np.zeros(p["implicit_emotion_len"] + len(p["explicit_emotions"]), np.float32)
        db = np.load(self.dir / "implicit_emo_db.npz")
        shots = [s.decode() for s in db["emo_spec_names"]]
        shot = cfg.get("source_shot", shots[0])
        si = shots.index(shot) if shot in shots else 0
        frame = min(int(cfg.get("source_frame", 0)), int(db["emo_spec_size"][si]) - 1)
        emo[:p["implicit_emotion_len"]] = db["emo_db"][int(db["emo_spec_start"][si]) + frame]
        for k, v in self.emotion.items():
            if k not in p["explicit_emotions"]:
                raise ValueError(f"no emotion {k}; there are {', '.join(p['explicit_emotions'])}")
            emo[p["implicit_emotion_len"] + p["explicit_emotions"].index(k)] = v

        so = ort.SessionOptions()
        if self.threads:
            so.intra_op_num_threads = self.threads
        sess = ort.InferenceSession(str(self.dir / "network.onnx"), so, providers=["CPUExecutionProvider"])
        nf = int(math.ceil(len(x16) / sr * self.fps)) + 1
        pad = np.concatenate([np.zeros(blen, np.float32), x16, np.zeros(blen, np.float32)])
        batch = 32
        coefs = []
        for f0_ in range(0, nf, batch):
            fr = range(f0_, min(nf, f0_ + batch))
            inp = np.stack([pad[blen + int(i * sr / self.fps) - bofs: blen + int(i * sr / self.fps) - bofs + blen]
                            for i in fr])[:, None, :].astype(np.float32)
            res = sess.run(None, {"input": inp, "emotion": np.repeat(emo[None, None], len(fr), 0)})[0][:, 0]
            coefs.append(res[:, :p["num_shapes_skin"]])
        C = np.concatenate(coefs).astype(np.float64)                         # (nf, 272)
        # the network's face for silence, so that the solve sees how the face moves from it: our characters' neutral
        # is their rest, and the actor's neutral is not quite the network's silent face
        quiet = sess.run(None, {"input": np.zeros((1, 1, blen), np.float32), "emotion": emo[None, None]})[0][0, 0, :p["num_shapes_skin"]]

        sv = self._solver(info, cfg)
        dt = 1.0 / self.fps
        ss = cfg.get("skin_strength", 1.0)
        # the SDK smooths upper and lower face apart: a second-order exponential follow, half-life `smoothing`
        def smooth(X, half):
            if half <= 0:
                return X
            a = 1 - 0.5 ** (dt / half)
            y1, y2 = X[0].copy(), X[0].copy()
            out = np.empty_like(X)
            for i in range(len(X)):
                y1 += (X[i] - y1) * a
                y2 += (y1 - y2) * a
                out[i] = y2
            return out
        rl = (C * ss) @ sv["Pl"] + cfg.get("lip_open_offset", 0) * sv["lip"][0] - cfg.get("eyelid_open_offset", 0) * sv["eye"][0]
        ru = (C * ss) @ sv["Pu"] + cfg.get("lip_open_offset", 0) * sv["lip"][1] - cfg.get("eyelid_open_offset", 0) * sv["eye"][1]
        rhs_all = cfg.get("lower_face_strength", 1.0) * smooth(rl, cfg.get("lower_face_smoothing", 0)) + \
            cfg.get("upper_face_strength", 1.0) * smooth(ru, cfg.get("upper_face_smoothing", 0)) + sv["off"][None]
        if self.relative:
            q = (quiet * ss) @ (cfg.get("lower_face_strength", 1.0) * sv["Pl"] + cfg.get("upper_face_strength", 1.0) * sv["Pu"])
            rhs_all = rhs_all - q[None] - sv["off"][None]
        R = np.linalg.cholesky(sv["A"]).T                                     # A = R^T R
        prev = np.zeros(len(sv["act"]))
        Wf = np.zeros((nf, len(sv["names"])))
        for i in range(nf):
            b = rhs_all[i] + sv["temporal"] * prev
            y = np.linalg.solve(R.T, b)
            w = lsq_linear(R, y, bounds=(0, 1), method="bvls").x
            prev = w
            Wf[i, sv["act"]] = w
        Wf = np.clip(Wf * sv["mult"][None] + sv["offs"][None], 0, 1)
        # to the line's frame rate
        tf = np.arange(nf) / self.fps
        to = np.arange(n) / fps
        out = {}
        for j, name in enumerate(sv["names"]):
            out[name] = np.interp(to, tf, Wf[:, j])
        # the face around the eyes sits a little off rest for a whole line (a touch wide-eyed, say): what is held
        # throughout is taken off, what moves is kept
        for name in out:
            if not name.startswith(("jaw", "mouth")):
                out[name] = np.clip(out[name] - np.percentile(out[name], 10), 0, 1)
        if "browInnerUp" in out:
            out["browInnerUpLeft"] = out["browInnerUpRight"] = out["browInnerUp"]
        return out


# ---------------------------------------------------------------- blending

DEFAULT_MIX = {
    "upper": 1.0,            # the expressive layer's brows, eyes, cheeks and nose
    "mouth_secondary": 0.6,  # its mouth shapes the precise layer leaves alone (smile, frown, dimple, jaw sideways...)
    "mouth_detail": 0.35,    # the quick part of its motion on the shapes the precise layer drives
    "procedural": 0.5,       # procedural brows, eyes and cheeks on top (1.0 when there is no other expressive layer)
    "blinks": 1.0,           # procedural blinks (Audio2Face's regression models do not blink by themselves)
}


def precise_owned(table=None):
    owned = {"jawOpen", "mouthClose", "mouthPressLeft", "mouthPressRight"}
    for mix in (table or visemes.VISEMES).values():
        owned |= set(mix)
    return owned


def _highpass(v, fps, seconds=0.25):
    k = max(1, int(fps * seconds))
    kernel = np.hanning(2 * k + 1)
    kernel /= kernel.sum()
    pad = np.pad(v, k, mode="edge")
    return v - np.convolve(pad, kernel, mode="valid")


def blend(precise, expressive, procedural, n, fps, mix=None, table=None, names=None):
    """{name: weights} for the line: the precise layer's mouth, the expressive layer's face around it."""
    mix = {**DEFAULT_MIX, **(mix or {})}
    owned = precise_owned(table)
    names = names or visemes.FACS
    out = {}
    for name in names:
        v = np.zeros(n)
        mouth = name in visemes.MOUTH
        if mouth:
            v += precise.get(name, 0)
            if name in expressive:
                if name in owned:
                    v += mix["mouth_detail"] * _highpass(expressive[name], fps)
                else:
                    v += mix["mouth_secondary"] * expressive[name]
        else:
            if name in expressive:
                v += mix["upper"] * expressive[name]
            if name in procedural:
                k = mix["blinks"] if name.startswith("eyeBlink") else mix["procedural"]
                v = np.maximum(v, k * procedural[name])
        out[name] = np.clip(v, 0, 1)
    # what the precise layer shut stays shut: no secondary motion may open the lips of an M, B or P
    if "mouthPressLeft" in precise:
        seal = np.clip((precise["mouthPressLeft"] - 0.3) / 0.3, 0, 1)
        for name in ("jawOpen", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight",
                     "mouthFunnel"):
            if name in out:
                out[name] = out[name] + (np.minimum(out[name], precise.get(name, 0)) - out[name]) * seal
    return out
