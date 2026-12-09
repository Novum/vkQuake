# quiver_lipsync

Bakes a voice line's face into a `.lipsync` beside its sound: the mouth from
the phonemes of its transcript, the rest of the face from the sound.

```text
python -m quiver_lipsync bake sound/vo/ada_hello.wav            # transcript in ada_hello.txt
python -m quiver_lipsync bake line.wav --text "..." -o line.lipsync
python -m quiver_lipsync bake line.wav --speaker Ada --color "#ffd166" --caption "You're early."
python -m quiver_lipsync caption line.lipsync --speaker Ada          # captions of a line baked already
python -m quiver_lipsync caption narrator.wav --speaker Narrator     # captions only, no face
python -m quiver_lipsync align line.wav --segment 1.2 1.9 "retyped words" -o words.lipsync   # only those stretches
python -m quiver_lipsync show line.lipsync --at 1.5
```

Needs numpy; the Montreal Forced Aligner, torchaudio and cmudict, NVIDIA
Audio2Face-3D and onnxruntime are used when they are there. See
[docs/lipsync.md](../../docs/lipsync.md) and [docs/captions.md](../../docs/captions.md).
