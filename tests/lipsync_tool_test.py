#!/usr/bin/env python3
"""Bake a made-up line with Tools/lipsync and check what must happen does: the lips close for every M, B and P,
the lower lip comes up to the teeth for F and V, and the engine reads the file to the same weights."""
import math
import os
import re
import shutil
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
# Captions: a file without any (a file from before them) has none of its own and falls back to the transcript; the
# caption, who says it and its colour are written, read back, and refused when broken.
assert back.caption is None and back.speaker == '' and back.color is None
assert back.caption_text() == 'test'                                  # the words, with no transcript in INFO
ls.info['transcript'] = 'Mop, fob; vim.'
assert sidecar.read(sidecar.write(ls)).caption_text() == 'Mop, fob; vim.'
ls.caption, ls.speaker, ls.color = 'Mop, fob... vim!', 'Gus', sidecar.parse_color('#ffd166')
cap = sidecar.read(sidecar.write(ls))
assert (cap.caption, cap.speaker, cap.color) == ('Mop, fob... vim!', 'Gus', (255, 209, 102)), cap
assert cap.curves == ls.curves and cap.info == ls.info and cap.words == back.words
assert sidecar.parse_color('255 128 0') == (255, 128, 0) and sidecar.parse_color('1 0.5 0') == (255, 128, 0)
assert sidecar.parse_color('#f80') == (255, 136, 0)
for bad in ('#12', 'purple', '1 2', '-1 0 0'):
    try:
        sidecar.parse_color(bad)
    except sidecar.LipsyncError:
        pass
    else:
        raise AssertionError(f'{bad!r} was taken for a colour')
ls.caption, ls.speaker, ls.color = '', '', None                       # an empty caption says there is none
assert sidecar.read(sidecar.write(ls)).caption == ''
ls.caption, ls.speaker, ls.color = None, '', None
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

    # Words, a speaker and a colour given to the bake are in the file; the face is the same as without them.
    out2 = os.path.join(d, 'line2.lipsync')
    assert cli.main(['bake', wav, '--text', text, '--aligner', 'even', '--expressive', 'procedural', '--seed', '1',
                     '--sound-name', 'vo/line.wav', '-o', out2, '-q', '--speaker', 'Gus', '--color', '#ffd166',
                     '--caption', 'Mop, fob, vim.']) in (0, None)
    l2 = sidecar.read(Path(out2).read_bytes())
    assert (l2.caption, l2.speaker, l2.color) == ('Mop, fob, vim.', 'Gus', (255, 209, 102))
    assert l2.curves == ls.curves and l2.words == ls.words and l2.info['transcript'] == text
    # With only a speaker, the words are the transcript.
    out3 = os.path.join(d, 'line3.lipsync')
    assert cli.main(['bake', wav, '--text', text, '--aligner', 'even', '--expressive', 'procedural', '--seed', '1',
                     '--sound-name', 'vo/line.wav', '-o', out3, '-q', '--speaker', 'Ada']) in (0, None)
    l3 = sidecar.read(Path(out3).read_bytes())
    assert (l3.caption, l3.speaker, l3.color) == (text, 'Ada', None)
    # `caption` changes them in a baked line without baking it again, face and all.
    assert cli.main(['caption', out, '--speaker', 'Eve', '--caption', 'Mop. Fob. Vim.', '--color', '1 0 0', '-q']) in (0, None)
    l4 = sidecar.read(Path(out).read_bytes())
    assert (l4.caption, l4.speaker, l4.color) == ('Mop. Fob. Vim.', 'Eve', (255, 0, 0)), l4
    assert l4.curves == ls.curves and l4.words == ls.words
    assert cli.main(['caption', out, '--caption', '', '-q']) in (0, None)
    l5 = sidecar.read(Path(out).read_bytes())
    assert l5.caption == '' and l5.speaker == 'Eve'                    # none, and what else was said stays
    # A sound with no face: captions only, as long as the sound.
    shutil.copy(wav, os.path.join(d, 'narr.wav'))
    assert cli.main(['caption', os.path.join(d, 'narr.wav'), '--caption', 'The narrator speaks.', '--speaker', 'Narrator',
                     '--sound-name', 'vo/narr.wav', '-q']) in (0, None)
    nar = sidecar.read((Path(d) / 'narr.lipsync').read_bytes())
    assert nar.curves == {} and nar.sound == 'vo/narr.wav' and abs(nar.duration - 2.4) < 0.05
    assert (nar.caption, nar.speaker) == ('The narrator speaks.', 'Narrator')

    # Stretches of a line aligned alone, as the Faceposer's auto-align asks for new or retyped words: the words and
    # phonemes come back at times in the whole line, inside the stretches, and with no curves.
    seg = os.path.join(d, 'seg.lipsync')
    assert cli.main(['align', wav, '--segment', '0.5', '1.5', 'mop fob', '--segment', '1.8', '2.3', "vim's", '--aligner', 'even',
                     '-o', seg, '-q']) in (0, None)
    sg = sidecar.read(Path(seg).read_bytes())
    assert [w for w, _, _ in sg.words] == ['mop', 'fob', "vim's"], sg.words
    assert sg.words[0][1] >= 0.49 and sg.words[1][2] <= 1.51 and sg.words[2][1] >= 1.79 and sg.words[2][2] <= 2.31, sg.words
    assert all(a < b for _, a, b in sg.words) and sg.words[0][2] <= sg.words[1][1] + 1e-6
    assert sg.curves == {} and sg.phones and all(0.49 <= a and b <= 2.31 for _, a, b in sg.phones), sg.phones
    assert sg.info.get('aligner') == 'even' and abs(sg.duration - 2.4) < 0.05
    for bad in (['--segment', '0.5', '1', '123'], ['--segment', '0.5', '0.51', 'mop'], []):
        try:
            cli.main(['align', wav, *bad, '--aligner', 'even', '-o', seg, '-q'])
            raise AssertionError(bad)
        except SystemExit:
            pass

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
        # ... and the same words, speaker and colour.
        for path, want in ((out2, 'Gus|colour|Mop, fob, vim.'), (out3, 'Ada|-|' + text),
                           (os.path.join(d, 'narr.lipsync'), 'Narrator|-|The narrator speaks.')):
            got = subprocess.run([sys.argv[1], path], capture_output=True, text=True, check=True).stdout
            m = re.search(r'^  caption: (.*)$', got, re.M)
            assert m and m.group(1) == want, (path, got)
print('lipsync_tool_test: all passed')
