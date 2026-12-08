# SPDX-License-Identifier: GPL-2.0-or-later
"""Reading a voice line and measuring it: loudness and pitch, a value a frame."""

import math
import wave

import numpy as np


def load(path):
    """(mono float32 samples in -1..1, sample rate). WAV through the standard library; anything else through
    soundfile if it is installed."""
    try:
        with wave.open(str(path), "rb") as w:
            rate, ch, width, n = w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes()
            raw = w.readframes(n)
        if width == 2:
            x = np.frombuffer(raw, "<i2").astype(np.float32) / 32768.0
        elif width == 1:
            x = (np.frombuffer(raw, np.uint8).astype(np.float32) - 128.0) / 128.0
        elif width == 4:
            x = np.frombuffer(raw, "<i4").astype(np.float32) / 2147483648.0
        elif width == 3:
            b = np.frombuffer(raw, np.uint8).reshape(-1, 3).astype(np.int32)
            v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
            x = (np.where(v >= 1 << 23, v - (1 << 24), v)).astype(np.float32) / float(1 << 23)
        else:
            raise ValueError(f"{path}: {width * 8}-bit samples")
        x = x.reshape(-1, ch).mean(axis=1)
        return x.astype(np.float32), rate
    except wave.Error:
        import soundfile
        x, rate = soundfile.read(str(path), dtype="float32", always_2d=True)
        return x.mean(axis=1), rate


def resample(x, rate, to):
    if rate == to:
        return x.astype(np.float32)
    try:
        from scipy.signal import resample_poly
        g = math.gcd(int(rate), int(to))
        return resample_poly(x, to // g, rate // g).astype(np.float32)
    except ImportError:
        t = np.arange(int(len(x) * to / rate)) * (rate / to)
        return np.interp(t, np.arange(len(x)), x).astype(np.float32)


def frame_count(x, rate, fps):
    return int(math.ceil(len(x) / rate * fps)) + 1


def loudness(x, rate, fps, n):
    """RMS level in dB for each frame (a window two frames wide around it)."""
    half = int(rate / fps)
    out = np.empty(n, np.float32)
    for i in range(n):
        c = int(i * rate / fps)
        w = x[max(0, c - half):c + half]
        out[i] = 10 * math.log10(float(np.mean(w * w)) + 1e-10) if len(w) else -100.0
    return out


def pitch(x, rate, fps, n, fmin=70.0, fmax=400.0):
    """F0 in Hz for each frame, 0 where unvoiced: a normalised autocorrelation (YIN's difference function) over a
    40 ms window. Good enough to find a phrase's pitch and its peaks; not a pitch tracker for music."""
    x16 = resample(x, rate, 16000)
    r = 16000
    win = int(0.04 * r)
    lo, hi = int(r / fmax), int(r / fmin)
    out = np.zeros(n, np.float32)
    level = loudness(x16, r, fps, n)
    gate = max(float(np.percentile(level, 90)) - 30.0, -60.0)
    for i in range(n):
        c = int(i * r / fps)
        w = x16[max(0, c - win // 2):c + win // 2 + hi]
        if len(w) < win + hi or level[i] < gate:
            continue
        w = w - w.mean()
        # YIN difference function, cumulative mean normalised
        d = np.array([np.sum((w[:win] - w[tau:tau + win]) ** 2) for tau in range(1, hi + 1)])
        cm = d * np.arange(1, hi + 1) / np.maximum(np.cumsum(d), 1e-12)
        seg = cm[lo - 1:]
        k = int(np.argmin(seg))
        below = np.nonzero(seg < 0.15)[0]
        if len(below):
            k = int(below[0])
            while k + 1 < len(seg) and seg[k + 1] < seg[k]:
                k += 1
        if seg[k] < 0.35:
            out[i] = r / (k + lo)
    return out
