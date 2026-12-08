#!/usr/bin/env python3
"""The Faceposer against the bake tool: the mouth the engine makes again from phonemes is the bake's (visemes.py),
frame by frame; files the Faceposer writes are read by Tools/lipsync (`show` too) with nothing lost; and a line
whose phonemes were edited and baked again with --phones-from has the mouth the Faceposer made for it.
argv[1]: tests/faceposer_tool."""
import dataclasses
import io
import math
import os
import subprocess
import sys
import tempfile
import wave
from contextlib import redirect_stdout
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / 'Tools/lipsync'))
try:
    import numpy as np
except ImportError:
    print('numpy is not installed; skipped')
    sys.exit(77)
from quiver_lipsync import cli, sidecar, visemes

tool = sys.argv[1]


def run(*args):
    return subprocess.run([tool, *map(str, args)], capture_output=True, text=True, check=True).stdout


def bake(wav, out, *extra):
    assert cli.main(['bake', str(wav), '--seed', '1', '--sound-name', 'vo/line.wav', '-o', str(out), '-q', *map(str, extra)]) in (0, None)
    return sidecar.read(Path(out).read_bytes())


def worst(a, b, names=None):
    names = names if names is not None else set(a.curves) | set(b.curves)
    return max((abs(a.sample(n, i / a.rate) - b.sample(n, i / a.rate)) for n in names for i in range(a.frames)), default=0.0)


with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    # A line of syllables with a rising and falling pitch, phrases apart, so that the JALI axes move.
    rate = 22050
    text = 'mop fob vim shoe'
    x = np.zeros(int(rate * 3.2))
    for (a, b), base in zip(((0.30, 0.75), (0.95, 1.40), (1.95, 2.40), (2.55, 3.0)), (120, 150, 110, 180)):
        s = np.arange(int(a * rate), int(b * rate))
        f = base + 25 * np.sin((s / rate - a) * 6)
        x[s] = (0.15 + 0.2 * (base > 130)) * np.sin(2 * math.pi * np.cumsum(f) / rate) * np.sin(math.pi * (s / rate - a) / (b - a))
    wav = d / 'line.wav'
    with wave.open(str(wav), 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((x * 32767).astype('<i2').tobytes())

    # 1. The precise layer in C is the bake's, frame by frame (dense.json is rounded to 4 places).
    plain = bake(wav, d / 'plain.lipsync', '--text', text, '--aligner', 'even', '--expressive', 'none', '--dense-json')
    for key in ('lead', 'jaw', 'lip', 'jali_range'):
        assert key in plain.info, plain.info
    import json
    dense = json.loads((d / 'plain.dense.json').read_text())
    run('precise', d / 'plain.lipsync', wav, d / 'precise.txt')
    got = {line.split()[0]: [float(v) for v in line.split()[1:]] for line in (d / 'precise.txt').read_text().splitlines()}
    assert set(dense['precise']) == set(visemes.MOUTH), set(dense['precise']) ^ set(visemes.MOUTH)
    for name, want in dense['precise'].items():
        err = max(abs(p - q) for p, q in zip(want, got[name]))
        assert err < 2e-4, (name, err)
    ja = got['JA']
    assert max(ja) - min(ja) > 0.05, 'the jaw axis does not move with the voice'

    # 2. Written by the Faceposer and read by the tool, the same; `show` reads it.
    run('roundtrip', d / 'plain.lipsync', d / 'again.lipsync')
    again = sidecar.read((d / 'again.lipsync').read_bytes())
    assert again.curves == plain.curves and again.words == plain.words and again.phones == plain.phones, 'round trip'
    assert again.info == plain.info and again.frames == plain.frames and again.sound == plain.sound
    out = io.StringIO()
    with redirect_stdout(out):
        cli.main(['show', str(d / 'again.lipsync'), '--at', '1'])
    assert 'jawOpen' in out.getvalue(), out.getvalue()

    # A caption (closed captions, when the tool has them) goes through the Faceposer as it was.
    if 'caption' in {f.name for f in dataclasses.fields(sidecar.Lipsync)}:
        capt = dataclasses.replace(plain, caption='Mop, fob, vim, shoe.', speaker='Gus', color=(255, 170, 0))
        (d / 'capt.lipsync').write_bytes(sidecar.write(capt))
        run('edit', d / 'capt.lipsync', wav, d / 'capt2.lipsync', 'retype', '2', 'AA')
        back = sidecar.read((d / 'capt2.lipsync').read_bytes())
        assert (back.caption, back.speaker, back.color) == (capt.caption, capt.speaker, capt.color), (back.caption, back.speaker, back.color)
        # and baked again from its phonemes, it keeps it
        again = bake(wav, d / 'capt3.lipsync', '--phones-from', d / 'capt2.lipsync', '--expressive', 'none')
        assert (again.caption, again.speaker, again.color) == (capt.caption, capt.speaker, capt.color)

    # 3. Phonemes edited in the Faceposer, its mouth made again, against the bake's for the same phonemes.
    info = run('info', d / 'plain.lipsync').splitlines()
    phones = [l.split() for l in info if l.startswith('phone ')]
    vim = next(i for i, p in enumerate(phones) if p[1] == 'V')
    run('edit', d / 'plain.lipsync', wav, d / 'edited.lipsync',
        'edge', vim, 1, float(phones[vim][3]) + 0.05,    # V held longer
        'retype', 1, 'UW',                               # mop -> moop
        'delete', len(phones) - 1,                       # the last phoneme gone
        'insert', 3.1, 0.06, 'P')                        # one added in the silence at the end
    edited = sidecar.read((d / 'edited.lipsync').read_bytes())
    assert [p for p, _, _ in edited.phones][1] == 'UW' and len(edited.phones) == len(plain.phones), [p for p, _, _ in edited.phones]
    rebaked = bake(wav, d / 'rebaked.lipsync', '--phones-from', d / 'edited.lipsync', '--expressive', 'none')
    assert rebaked.phones == edited.phones and rebaked.info.get('aligner') == 'file'
    err = worst(edited, rebaked)
    assert err < 0.01, err                               # each within 0.004 of its dense curve
    assert worst(plain, edited) > 0.2, 'nothing moved'

    # 4. A line with a face around its mouth: making the mouth again leaves the rest of the face as it was, and
    #    keeps what the expressive layer added to the mouth where the phonemes did not change.
    full = bake(wav, d / 'full.lipsync', '--text', text, '--aligner', 'even', '--expressive', 'procedural')
    run('edit', d / 'full.lipsync', wav, d / 'full2.lipsync', 'retype', 1, 'UW')
    full2 = sidecar.read((d / 'full2.lipsync').read_bytes())
    face = [n for n in full.curves if n not in visemes.MOUTH]
    assert face and all(full2.curves[n] == full.curves[n] for n in face), 'the face around the mouth changed'
    uw_end = full.phones[1][2]
    later = [n for n in full.curves if n in visemes.MOUTH]
    tail = max(abs(full.sample(n, t / 60) - full2.sample(n, t / 60)) for n in later for t in range(int((uw_end + 0.5) * 60), full.frames))
    assert tail < 0.01, tail
print('faceposer_tool_test: all passed')
