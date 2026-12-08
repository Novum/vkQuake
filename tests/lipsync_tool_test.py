#!/usr/bin/env python3
"""Bake a made-up line with Tools/lipsync and check what must happen does: the lips close for every M, B and P,
the lower lip comes up to the teeth for F and V, and the engine reads the file to the same weights."""
import math
import os
import re
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'Tools/lipsync'))
try:
    import numpy as np
except ImportError:
    print('numpy is not installed; skipped')
    sys.exit(77)
from quiver_lipsync import cli, sidecar

# Sparse keys stay within the tolerance of every frame, and keep a step.
t = np.arange(240) / 60
dense = np.clip(0.5 + 0.5 * np.sin(t * 7) * np.exp(-t), 0, 1)
dense[100:110] = 1.0
keys = sidecar.reduce_curve(dense, 0.004)
assert len(keys) < len(dense) / 3, len(keys)
ls = sidecar.Lipsync(rate=60, frames=len(dense), sound='vo/test.wav', curves={'jawOpen': keys})
for i, v in enumerate(dense):
    assert abs(ls.sample('jawOpen', i / 60) - v) < 0.004 + 1 / 65535 + 1e-6, (i, v)
assert sidecar.reduce_curve(np.zeros(50)) == []          # a shape that never moves is left out

# Written and read back the same, and refused when broken.
ls.words = [('test', 0.1, 0.5)]
ls.phones = [('T', 0.1, 0.2), ('EH', 0.2, 0.35)]
ls.info = {'tool': 'test'}
data = sidecar.write(ls)
back = sidecar.read(data)
assert back.curves == ls.curves and back.sound == ls.sound and back.frames == ls.frames
assert back.words[0][0] == 'test' and abs(back.words[0][1] - 0.1) < 1e-6 and abs(back.words[0][2] - 0.5) < 1e-6
assert back.info.get('tool') == 'test', back.info
assert [p for p, _, _ in back.phones] == ['T', 'EH']
for broken in (data[:20], b'QLIX' + data[4:], data[:4] + b'\x09' + data[5:]):
    try:
        sidecar.read(broken)
    except sidecar.LipsyncError:
        pass
    else:
        raise AssertionError('a broken file was read')

with tempfile.TemporaryDirectory() as d:
    # A line of syllables: a buzz for each, loud enough to find, with gaps between the words.
    rate = 16000
    text = 'mop fob vim'
    x = np.zeros(int(rate * 2.4))
    for a, b in ((0.30, 0.75), (0.95, 1.40), (1.60, 2.05)):
        s = np.arange(int(a * rate), int(b * rate))
        f = 120 + 20 * np.sin((s / rate - a) * 6)
        x[s] = 0.3 * np.sin(2 * math.pi * np.cumsum(f) / rate) * np.sin(math.pi * (s / rate - a) / (b - a))
    wav = os.path.join(d, 'line.wav')
    with wave.open(wav, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((x * 32767).astype('<i2').tobytes())
    out = os.path.join(d, 'line.lipsync')
    assert cli.main(['bake', wav, '--text', text, '--aligner', 'even', '--expressive', 'procedural', '--seed', '1',
                     '--sound-name', 'vo/line.wav', '-o', out, '-q']) in (0, None)
    ls = sidecar.read(Path(out).read_bytes())
    assert ls.sound == 'vo/line.wav' and abs(ls.duration - 2.4) < 0.05, (ls.sound, ls.duration)
    assert [w for w, _, _ in ls.words] == text.split()
    assert {'jawOpen', 'mouthClose', 'mouthRollLower', 'eyeBlinkLeft'} <= set(ls.curves)
    lead = 0.035
    closed = tucked = 0
    for p, a, b in ls.phones:
        mid = (a + b) / 2 - lead
        if p in ('M', 'B', 'P'):
            jaw = ls.sample('jawOpen', mid)
            seal = ls.sample('mouthClose', mid)
            assert jaw <= 0.06 and seal >= 2 * jaw - 0.01, (p, mid, jaw, seal)
            assert ls.sample('mouthFunnel', mid) < 0.2 and ls.sample('mouthLowerDownLeft', mid) < 0.2, p
            closed += 1
        elif p in ('F', 'V'):
            assert ls.sample('mouthRollLower', mid) >= 0.8, (p, mid, ls.sample('mouthRollLower', mid))
            assert ls.sample('jawOpen', mid) <= 0.11, p
            tucked += 1
        elif p in ('AA', 'IH'):
            assert ls.sample('jawOpen', mid) > 0.1, (p, ls.sample('jawOpen', mid))
    assert closed >= 4 and tucked >= 2, (closed, tucked)

    # The engine's reader gives the same weights.
    if len(sys.argv) > 1:
        got = subprocess.run([sys.argv[1], out], capture_output=True, text=True, check=True).stdout
        seen = 0
        for line in got.splitlines():
            m = re.match(r'\s+(\w+)\s+(\d+) keys, peak ([\d.]+), at 1 s ([\d.]+)', line)
            if m:
                name = m.group(1)
                assert int(m.group(2)) == len(ls.curves[name]), name
                assert abs(float(m.group(4)) - ls.sample(name, 1.0)) < 1e-4, (name, m.group(4), ls.sample(name, 1.0))
                seen += 1
        assert seen == len(ls.curves), (seen, len(ls.curves))
print('lipsync_tool_test: all passed')
