# SPDX-License-Identifier: GPL-2.0-or-later
"""Forced alignment: where each word and each phoneme of a transcript falls in its recording.

Three aligners, best first:

- "mfa": the Montreal Forced Aligner (MIT), with its english_us_arpa acoustic
  model and dictionary. Phone boundaries from a trained acoustic model.
  Found as `mfa` on the PATH, or as the command in QUIVER_MFA (for example
  "micromamba run -p /opt/mfa mfa").
- "mms": torchaudio's MMS_FA wav2vec2 model (CC-BY-NC 4.0 weights: fine for
  baking a game's lines in-house, but read the licence before shipping the
  model itself) aligns letters; phonemes come from the CMU dictionary
  (`cmudict` package) and are shared out over each word's span.
- "even": no model at all. Words and phonemes spread over the voiced parts of
  the line by their usual lengths. Rough; for a line no aligner will take.

Phonemes are ARPAbet without stress digits ("AA", "B", "SH"...), silences "sil".
"""

import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np


@dataclass
class Alignment:
    words: list = field(default_factory=list)    # [(word, start, end)] seconds
    phones: list = field(default_factory=list)   # [(ARPAbet, start, end)] seconds, silences left out
    aligner: str = ""


VOWELS = {"AA", "AE", "AH", "AO", "AW", "AY", "EH", "ER", "EY", "IH", "IY", "OW", "OY", "UH", "UW"}
# usual lengths (s) for sharing a word's span out when only the word is aligned
_LEN = {p: 0.11 for p in VOWELS} | {"AY": 0.15, "AW": 0.15, "OY": 0.15, "EY": 0.13, "OW": 0.13, "AH": 0.07, "IH": 0.08,
                                     "P": 0.08, "B": 0.07, "M": 0.07, "F": 0.09, "V": 0.06, "S": 0.10, "SH": 0.10,
                                     "Z": 0.07, "CH": 0.10, "JH": 0.09, "HH": 0.05, "DH": 0.04, "TH": 0.08}


def _strip(p):
    return re.sub(r"\d", "", p).upper()


def words_of(text):
    return [w for w in re.findall(r"[a-z']+", text.lower().replace("’", "'")) if w.strip("'")]


# ---- MFA ----

def mfa_command():
    env = os.environ.get("QUIVER_MFA")
    if env:
        return shlex.split(env)
    exe = shutil.which("mfa")
    return [exe] if exe else None


def align_mfa(items, acoustic="english_us_arpa", dictionary="english_us_arpa", log=print):
    """items: [(wav path, transcript)] -> [Alignment]. One MFA run for all of them (it is slow to start)."""
    cmd = mfa_command()
    if not cmd:
        raise RuntimeError("MFA not found: put `mfa` on the PATH or set QUIVER_MFA")
    with tempfile.TemporaryDirectory(prefix="qlip_mfa_") as tmp:
        corpus, out = Path(tmp, "corpus"), Path(tmp, "out")
        corpus.mkdir()
        for i, (wav, text) in enumerate(items):
            shutil.copy(wav, corpus / f"line{i:04d}.wav")
            (corpus / f"line{i:04d}.lab").write_text(" ".join(words_of(text)) + "\n")
        args = cmd + ["align", "--clean", "--single_speaker", "--output_format", "json", "-j", str(os.cpu_count() or 2),
                      "--temporary_directory", str(Path(tmp, "mfa_tmp")), str(corpus), dictionary, acoustic, str(out)]
        log("mfa: " + " ".join(shlex.quote(a) for a in args[len(cmd):]))
        r = subprocess.run(args, capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError("MFA failed:\n" + r.stdout[-2000:] + r.stderr[-2000:])
        result = []
        for i, _ in enumerate(items):
            f = out / f"line{i:04d}.json"
            if not f.exists():
                raise RuntimeError(f"MFA did not align line {i} ({items[i][0]}): see its log")
            d = json.loads(f.read_text())
            tiers = d["tiers"]
            words = [(w, a, b) for a, b, w in tiers["words"]["entries"] if w and w not in ("<eps>",)]
            phones = [(_strip(p), a, b) for a, b, p in tiers["phones"]["entries"] if p and p not in ("sil", "sp", "spn", "")]
            result.append(Alignment(words, phones, "mfa"))
        return result


# ---- dictionary ----

_CMU = None


def pronounce(word):
    """ARPAbet phones of a word from the CMU dictionary, or from spelling rules when it is not there."""
    global _CMU
    if _CMU is None:
        try:
            import cmudict
            _CMU = cmudict.dict()
        except ImportError:
            _CMU = {}
    w = word.lower()
    if w in _CMU:
        return [_strip(p) for p in _CMU[w][0]]
    if w.strip("'") in _CMU:
        return [_strip(p) for p in _CMU[w.strip("'")][0]]
    return _spell(w)


_RULES = [("tion", ["SH", "AH", "N"]), ("ough", ["AO"]), ("igh", ["AY"]), ("sh", ["SH"]), ("ch", ["CH"]), ("th", ["TH"]),
          ("ph", ["F"]), ("wh", ["W"]), ("ck", ["K"]), ("ng", ["NG"]), ("qu", ["K", "W"]), ("ee", ["IY"]), ("ea", ["IY"]),
          ("oo", ["UW"]), ("ou", ["AW"]), ("ow", ["OW"]), ("ai", ["EY"]), ("ay", ["EY"]), ("oi", ["OY"]), ("oy", ["OY"]),
          ("a", ["AE"]), ("e", ["EH"]), ("i", ["IH"]), ("o", ["AA"]), ("u", ["AH"]), ("y", ["IY"]), ("b", ["B"]),
          ("c", ["K"]), ("d", ["D"]), ("f", ["F"]), ("g", ["G"]), ("h", ["HH"]), ("j", ["JH"]), ("k", ["K"]), ("l", ["L"]),
          ("m", ["M"]), ("n", ["N"]), ("p", ["P"]), ("r", ["R"]), ("s", ["S"]), ("t", ["T"]), ("v", ["V"]), ("w", ["W"]),
          ("x", ["K", "S"]), ("z", ["Z"])]


def _spell(w):
    w = w.strip("'")
    if w.endswith("e") and len(w) > 2:
        w = w[:-1]
    out, i = [], 0
    while i < len(w):
        for k, ph in _RULES:
            if w.startswith(k, i):
                if not (out and out[-1:] == ph[:1] and len(ph) == 1 and ph[0] not in VOWELS):
                    out += ph
                i += len(k)
                break
        else:
            i += 1
    return out or ["AH"]


def spread(word_spans):
    """[(word, start, end)] -> phones shared out over each word by their usual lengths."""
    phones = []
    for w, a, b in word_spans:
        ps = pronounce(w)
        lens = np.array([_LEN.get(p, 0.06) for p in ps])
        edges = a + (b - a) * np.concatenate([[0], np.cumsum(lens) / lens.sum()])
        phones += [(p, float(edges[i]), float(edges[i + 1])) for i, p in enumerate(ps)]
    return phones


# ---- MMS (torchaudio) ----

def align_mms(wav, text, log=print):
    import torch
    import torchaudio
    from torchaudio.pipelines import MMS_FA as bundle
    from . import audio
    x, rate = audio.load(wav)
    x = audio.resample(x, rate, bundle.sample_rate)
    model = bundle.get_model(with_star=False)
    labels = bundle.get_labels(star=None)
    index = {c: i for i, c in enumerate(labels)}
    words = words_of(text)
    tokens = [[index[c] for c in w if c in index] for w in words]
    with torch.inference_mode():
        emission, _ = model(torch.from_numpy(x)[None])
    flat = [t for w in tokens for t in w]
    ali, scores = torchaudio.functional.forced_align(emission, torch.tensor([flat], dtype=torch.int32), blank=0)
    spans = torchaudio.functional.merge_tokens(ali[0], scores[0].exp())
    sec = x.shape[0] / emission.shape[1] / bundle.sample_rate
    out, k = [], 0
    for w, t in zip(words, tokens):
        if not t:
            continue
        s = spans[k:k + len(t)]
        k += len(t)
        out.append((w, s[0].start * sec, s[-1].end * sec))
    return Alignment(out, spread(out), "mms")


# ---- even ----

def align_even(wav, text, log=print):
    from . import audio
    x, rate = audio.load(wav)
    fps = 100
    n = audio.frame_count(x, rate, fps)
    lv = audio.loudness(x, rate, fps, n)
    voiced = lv > max(float(np.percentile(lv, 95)) - 35.0, -60.0)
    idx = np.nonzero(voiced)[0]
    a, b = (idx[0] / fps, idx[-1] / fps) if len(idx) else (0.0, len(x) / rate)
    words = words_of(text)
    lens = np.array([sum(_LEN.get(p, 0.06) for p in pronounce(w)) for w in words])
    edges = a + (b - a) * np.concatenate([[0], np.cumsum(lens) / lens.sum()])
    spans = [(w, float(edges[i]), float(edges[i + 1])) for i, w in enumerate(words)]
    return Alignment(spans, spread(spans), "even")


def align(items, method="auto", log=print):
    """items: [(wav, transcript)] -> [Alignment]. auto: MFA, else MMS, else even; says which it used."""
    order = ["mfa", "mms", "even"] if method == "auto" else [method]
    last = None
    for m in order:
        try:
            if m == "mfa":
                return align_mfa(items, log=log)
            if m == "mms":
                return [align_mms(w, t, log=log) for w, t in items]
            if m == "even":
                return [align_even(w, t, log=log) for w, t in items]
            raise ValueError(f"no aligner called {m}")
        except (RuntimeError, ImportError, OSError) as e:
            last = e
            log(f"aligner {m} not used: {str(e).splitlines()[0] if str(e) else type(e).__name__}")
    raise RuntimeError(f"no aligner could align these lines: {last}")
