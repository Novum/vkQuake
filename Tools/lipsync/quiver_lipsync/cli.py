# SPDX-License-Identifier: GPL-2.0-or-later
"""quiver-lipsync: bake voice lines into .lipsync sidecars, and look inside them.

    python3 -m quiver_lipsync bake sound/vo/ada_hello.wav            # transcript in ada_hello.txt beside it
    python3 -m quiver_lipsync bake line.wav --text "You're early." -o line.lipsync
    python3 -m quiver_lipsync bake line.wav --speaker Ada --color "#ffd166" --caption "You're early."
    python3 -m quiver_lipsync caption sound/vo/ada_hello.lipsync --speaker Ada       # captions of a line already baked
    python3 -m quiver_lipsync caption sound/vo/narrator.wav --speaker Narrator       # captions only, no face
    python3 -m quiver_lipsync align line.wav --segment 1.2 1.9 "retyped words" -o words.lipsync   # only those stretches
    python3 -m quiver_lipsync show sound/vo/ada_hello.lipsync
"""

import argparse
import json
import math
import os
import sys
import tempfile
import time
import wave
from pathlib import Path

import numpy as np

from . import __version__, align, audio, expressive, sidecar, visemes


def _transcript(wav, text, phones_from=None):
    if text is not None:
        return text
    if phones_from:
        given = sidecar.read(Path(phones_from).read_bytes())
        return given.info.get("transcript") or " ".join(w for w, _, _ in given.words)
    for ext in (".txt", ".lab"):
        p = Path(wav).with_suffix(ext)
        if p.exists():
            return p.read_text()
    raise SystemExit(f"{wav}: no transcript; give --text or put {Path(wav).with_suffix('.txt').name} beside it")


def _sound_name(wav, given):
    if given:
        return given
    parts = Path(wav).resolve().parts
    if "sound" in parts:
        i = len(parts) - 1 - parts[::-1].index("sound")
        return "/".join(parts[i + 1:])
    return Path(wav).name


def _pairs(text, kind):
    out = {}
    for item in filter(None, (text or "").split(",")):
        k, _, v = item.partition("=")
        try:
            out[k.strip()] = float(v)
        except ValueError:
            raise SystemExit(f"--{kind}: {item!r} is not name=number")
    return out


def _caption_fields(args):
    """(caption, speaker, color) as asked for on the command line; None for what was not."""
    color = sidecar.parse_color(args.color) if args.color else None
    return args.caption, args.speaker, color


def _duration(wav):
    import wave
    try:
        with wave.open(str(wav), "rb") as w:
            return w.getnframes() / w.getframerate(), w.getframerate()
    except wave.Error:
        x, rate = audio.load(wav)
        return len(x) / rate, rate


def caption(args):
    """Words, speaker and colour for a line's captions, without baking it again: written into a .lipsync (its face
    kept as it is), or into a new one beside a sound that has no face (a narrator)."""
    target = Path(args.target)
    log = (lambda *a: None) if args.quiet else (lambda *a: print(*a, file=sys.stderr))
    existing = target if target.suffix == ".lipsync" else target.with_suffix(".lipsync")
    out = Path(args.output) if args.output else existing
    cap, speaker, color = _caption_fields(args)
    if existing.exists():
        ls = sidecar.read(existing.read_bytes())
    else:
        if target.suffix == ".lipsync":
            raise SystemExit(f"{target}: no such file")
        seconds, rate = _duration(target)
        ls = sidecar.Lipsync(rate=60.0, frames=int(math.ceil(seconds * 60.0)) + 1, sample_rate=rate,
                             sound=_sound_name(target, args.sound_name))
        if cap is None:
            try:
                cap = " ".join(_transcript(target, None).split())
            except SystemExit:
                raise SystemExit(f"{target}: no words for it; give --caption or put {target.with_suffix('.txt').name} beside it")
        ls.info = {"tool": f"quiver_lipsync {__version__}", "aligner": "none", "expressive": "none (captions only)"}
    if cap is not None:
        ls.caption = " ".join(cap.split())
    if speaker is not None:
        ls.speaker = speaker
    if color is not None:
        ls.color = color
    if args.sound_name:
        ls.sound = args.sound_name
    ls.caption = ls.caption_text() or ""
    out.write_bytes(sidecar.write(ls))
    log(f"{out}: {ls.speaker + ': ' if ls.speaker else ''}{ls.caption!r}"
        + (f", colour #{ls.color[0]:02x}{ls.color[1]:02x}{ls.color[2]:02x}" if ls.color else "")
        + (f" ({len(ls.curves)} shapes kept)" if ls.curves else " (captions only)"))
    return 0


def expressive_layer(args, log):
    want = args.expressive
    model = args.a2f_model or os.environ.get("QUIVER_A2F_MODEL")
    if want in ("auto", "audio2face"):
        try:
            if not model:
                raise FileNotFoundError("no Audio2Face model folder (--a2f-model or QUIVER_A2F_MODEL)")
            return expressive.Audio2Face(model, emotion=_pairs(args.emotion, "emotion"))
        except (FileNotFoundError, ImportError) as e:
            if want == "audio2face":
                raise SystemExit(f"Audio2Face: {e}")
            log(f"Audio2Face not used: {e}; the procedural layer alone")
    return None


def bake(args):
    log = (lambda *a: None) if args.quiet else (lambda *a: print(*a, file=sys.stderr))
    if len(args.wav) > 1 and (args.text is not None or args.output):
        raise SystemExit("--text and -o are for one line; give several lines their .txt files and --out-dir")
    if len(args.wav) > 1 and args.caption is not None:
        raise SystemExit("--caption is for one line; several lines have their transcripts (--speaker and --color are for all)")
    cap, speaker, color = _caption_fields(args)
    items = [(w, _transcript(w, args.text, args.phones_from)) for w in args.wav]
    table = visemes.load_table(args.viseme_table) if args.viseme_table else None
    s = visemes.Settings(fps=args.fps, lead=args.lead, jaw=args.jaw, lip=args.lip, jali_range=args.jali_range)
    t0 = time.time()
    if args.phones_from:
        # the words and phonemes of a .lipsync (the Faceposer's, edited), as they are: no aligning
        if len(items) > 1:
            raise SystemExit("--phones-from is for one line")
        given = sidecar.read(Path(args.phones_from).read_bytes())
        alignments = [align.Alignment(words=list(given.words), phones=list(given.phones), aligner="file")]
        # and its caption, unless asked for another
        cap = given.caption if cap is None else cap
        speaker = given.speaker if speaker is None else speaker
        color = given.color if color is None else color
    else:
        alignments = align.align(items, args.aligner, log=log)
    log(f"aligned {len(items)} line(s) with {alignments[0].aligner} in {time.time() - t0:.1f} s")
    a2f = expressive_layer(args, log) if args.expressive != "none" else None
    proc = expressive.Procedural(strength=args.procedural_strength, seed=args.seed) if args.expressive != "none" else None
    mix = _pairs(args.mix, "mix")
    if a2f is None and "procedural" not in mix:
        mix["procedural"] = 1.0
    written = []
    for (wav, text), al in zip(items, alignments):
        x, rate = audio.load(wav)
        n = audio.frame_count(x, rate, s.fps)
        level = audio.loudness(x, rate, s.fps, n)
        f0 = audio.pitch(x, rate, s.fps, n)
        precise, report = visemes.bake(al, level, f0, n, s, table)
        t1 = time.time()
        expr = a2f.run(x, rate, s.fps, n, al, level, f0) if a2f else {}
        if a2f:
            log(f"{Path(wav).name}: Audio2Face in {time.time() - t1:.1f} s")
        pr = proc.run(x, rate, s.fps, n, al, level, f0) if proc else {}
        final = expressive.blend(precise, expr, pr, n, s.fps, mix, table)
        ls = sidecar.Lipsync(rate=s.fps, frames=n, sample_rate=rate, sound=_sound_name(wav, args.sound_name),
                             words=[(w, a, b) for w, a, b in al.words], phones=[(p, a, b) for p, a, b in al.phones],
                             info={"tool": f"quiver_lipsync {__version__}", "aligner": al.aligner,
                                   "expressive": (a2f.name + "+" if a2f else "") + ("procedural" if proc else "none"),
                                   "transcript": " ".join(text.split()),
                                   # how the mouth was made, so that the Faceposer makes it again the same way
                                   "lead": f"{s.lead:g}", "pause": f"{s.pause:g}", "jaw": f"{s.jaw:g}", "lip": f"{s.lip:g}",
                                   "jali_range": f"{s.jali_range:g}"},
                             caption=" ".join(cap.split()) if cap is not None else None, speaker=speaker or "", color=color)
        if args.emotion:
            ls.info["emotion"] = args.emotion
        if args.viseme_table:
            ls.info["viseme_table"] = Path(args.viseme_table).name
        for name, v in final.items():
            keys = sidecar.reduce_curve(v, args.tolerance)
            if keys:
                ls.curves[name] = keys
        out = Path(args.output) if args.output else (Path(args.out_dir) if args.out_dir else Path(wav).parent) / (Path(wav).stem + ".lipsync")
        data = sidecar.write(ls)
        out.write_bytes(data)
        written.append(out)
        nkeys = sum(len(k) for k in ls.curves.values())
        log(f"{out}: {len(ls.curves)} shapes, {nkeys} keys, {len(data)} bytes, {ls.duration:.2f} s; JALI (start, end, JA, LI): {report}")
        if args.dense_json:
            dense = {"fps": s.fps, "frames": n, "precise": {k: v.round(4).tolist() for k, v in precise.items()},
                     "expressive": {k: np.asarray(v).round(4).tolist() for k, v in expr.items()},
                     "procedural": {k: v.round(4).tolist() for k, v in pr.items()},
                     "final": {k: v.round(4).tolist() for k, v in final.items()},
                     "words": al.words, "phones": al.phones, "jali": report}
            out.with_suffix(".dense.json").write_text(json.dumps(dense))
    return 0


def align_segments(args):
    """Words and phonemes for stretches of a line, to put into a line already made (the Faceposer's auto-align of words
    typed or changed): each --segment START END "words" is cut out of the sound and aligned, MFA then MMS then even
    spacing, as bake does for a whole line; the times in the .lipsync written are in the whole line."""
    log = (lambda *a: None) if args.quiet else (lambda *a: print(*a, file=sys.stderr))
    if not args.segment:
        raise SystemExit("align: give at least one --segment START END \"words\"")
    x, rate = audio.load(args.wav)
    total = len(x) / rate
    cuts = []
    for a, b, text in args.segment:
        a, b = max(0.0, float(a)), min(total, float(b))
        if not align.words_of(text):
            raise SystemExit(f"--segment {a:g} {b:g}: {text!r} has no words")
        if b - a < 0.02:
            raise SystemExit(f"--segment {a:g} {b:g}: too short to align")
        cuts.append((a, b, text))
    t0 = time.time()
    with tempfile.TemporaryDirectory(prefix="quiver_align_") as tmp:
        items = []
        for i, (a, b, text) in enumerate(cuts):
            seg = x[int(round(a * rate)):int(round(b * rate))]
            path = Path(tmp) / f"seg{i}.wav"
            with wave.open(str(path), "wb") as w:
                w.setnchannels(1)
                w.setsampwidth(2)
                w.setframerate(rate)
                w.writeframes((np.clip(seg, -1.0, 1.0) * 32767.0).astype("<i2").tobytes())
            items.append((path, text))
        alignments = align.align(items, args.aligner, log=log)
    words, phones = [], []
    for (a, b, _), al in zip(cuts, alignments):
        words += [(w, a + s, a + e) for w, s, e in al.words]
        phones += [(p, a + s, a + e) for p, s, e in al.phones]
    log(f"aligned {len(cuts)} stretch(es) with {alignments[0].aligner} in {time.time() - t0:.1f} s")
    ls = sidecar.Lipsync(rate=args.fps, frames=audio.frame_count(x, rate, args.fps), sample_rate=rate,
                         sound=_sound_name(args.wav, args.sound_name), words=words, phones=phones,
                         info={"tool": f"quiver_lipsync {__version__}", "aligner": alignments[0].aligner})
    Path(args.output).write_bytes(sidecar.write(ls))
    return 0


def show(args):
    ls = sidecar.read(Path(args.file).read_bytes())
    print(f"{args.file}: {ls.sound or '(no sound named)'}, {ls.duration:.2f} s at {ls.rate:g} keys/s, "
          f"baked from {ls.sample_rate} Hz")
    for k, v in ls.info.items():
        print(f"  {k}: {v}")
    words = ls.caption_text()
    if words is not None or ls.speaker:
        print(f"  caption: {ls.speaker + ': ' if ls.speaker else ''}{words!r}"
              + (f" #{ls.color[0]:02x}{ls.color[1]:02x}{ls.color[2]:02x}" if ls.color else ""))
    print(f"  {len(ls.curves)} shapes:")
    for name, keys in ls.curves.items():
        peak = max(v for _, v in keys)
        print(f"    {name:22s} {len(keys):4d} keys, peak {peak:.2f}")
    if ls.words:
        print("  words: " + " ".join(f"{w}@{a:.2f}" for w, a, _ in ls.words))
    if args.at is not None:
        for name in ls.curves:
            print(f"  {name} at {args.at:g} s: {ls.sample(name, args.at):.3f}")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(prog="quiver_lipsync", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("bake", help="bake voice lines into .lipsync files beside them")
    b.add_argument("wav", nargs="+")
    b.add_argument("--text", help="the transcript of a single line (else LINE.txt or LINE.lab beside it)")
    b.add_argument("-o", "--output", help="the .lipsync to write, for a single line")
    b.add_argument("--out-dir", help="where to write them (default: beside each sound)")
    b.add_argument("--sound-name", help="the sound as the game names it (default: its path under sound/)")
    b.add_argument("--fps", type=float, default=60.0, help="keys a second (60)")
    b.add_argument("--aligner", choices=["auto", "mfa", "mms", "even"], default="auto")
    b.add_argument("--expressive", choices=["auto", "audio2face", "procedural", "none"], default="auto")
    b.add_argument("--a2f-model", help="an Audio2Face-3D v2.3 model folder (or QUIVER_A2F_MODEL)")
    b.add_argument("--emotion", help="Audio2Face explicit emotions, e.g. joy=0.6,anger=0.2")
    b.add_argument("--mix", help="layer mix, e.g. upper=1,mouth_secondary=0.6,mouth_detail=0.35,procedural=0.5,blinks=1")
    b.add_argument("--jaw", type=float, default=1.0, help="JALI jaw multiplier: below 1 mumbles, above 1 shouts")
    b.add_argument("--lip", type=float, default=1.0, help="JALI lip multiplier: below 1 lazy lips, above 1 precise")
    b.add_argument("--jali-range", type=float, default=1.0, help="how much the voice moves JA and LI (0: fixed)")
    b.add_argument("--lead", type=float, default=0.035, help="seconds the mouth leads the sound")
    b.add_argument("--procedural-strength", type=float, default=1.0)
    b.add_argument("--seed", type=int, help="seed for blinks (default: from the sound)")
    b.add_argument("--viseme-table", help="JSON viseme table (the add-on's QAR_VisemeTable text)")
    b.add_argument("--tolerance", type=float, default=0.004, help="how far keys may stray from the dense curve")
    b.add_argument("--speaker", help="who says it, shown before the words of its caption")
    b.add_argument("--color", help="the speaker's caption colour: #rrggbb, or red green blue (default: one picked from the name)")
    b.add_argument("--caption", help="the words of the caption, if not the transcript (empty: no caption)")
    b.add_argument("--dense-json", action="store_true", help="also write LINE.dense.json with every layer per frame")
    b.add_argument("--phones-from", help="take the words and phonemes of this .lipsync rather than aligning (a line edited in the Faceposer)")
    b.add_argument("-q", "--quiet", action="store_true")
    b.set_defaults(func=bake)
    c = sub.add_parser("caption", help="set the caption of a .lipsync, or make captions for a sound without a face")
    c.add_argument("target", help="a .lipsync to change, or a sound (its .lipsync beside it is changed, or made without a face)")
    c.add_argument("--caption", "--text", help="the words (default: what it has, else the transcript beside the sound; empty: no caption)")
    c.add_argument("--speaker", help="who says it")
    c.add_argument("--color", help="the speaker's colour: #rrggbb, or red green blue")
    c.add_argument("--sound-name", help="the sound as the game names it (default: its path under sound/)")
    c.add_argument("-o", "--output", help="write here instead of over the file")
    c.add_argument("-q", "--quiet", action="store_true")
    c.set_defaults(func=caption)
    g = sub.add_parser("align", help="words and phonemes for stretches of a line only (no curves): what the Faceposer's auto-align asks for")
    g.add_argument("wav")
    g.add_argument("--segment", nargs=3, action="append", metavar=("START", "END", "WORDS"), default=[],
                   help="a stretch (seconds) and the words said in it; repeat for more")
    g.add_argument("--aligner", choices=["auto", "mfa", "mms", "even"], default="auto", help="auto: MFA, else MMS, else even spacing")
    g.add_argument("--fps", type=float, default=60.0)
    g.add_argument("--sound-name", help="the sound as the game names it (default: its path under sound/)")
    g.add_argument("-o", "--output", required=True, help="the .lipsync to write: words and phonemes at times in the whole line")
    g.add_argument("-q", "--quiet", action="store_true")
    g.set_defaults(func=align_segments)
    s = sub.add_parser("show", help="what is in a .lipsync")
    s.add_argument("file")
    s.add_argument("--at", type=float, help="also sample every curve at this time")
    s.set_defaults(func=show)
    args = ap.parse_args(argv)
    return args.func(args)
