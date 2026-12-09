# Lip sync

A character who says a line moves their face with it: the lips close for
every M, B and P, the lower lip comes up to the teeth for F and V, the jaw
opens as far as the voice is loud, and the brows, eyes and cheeks move with
how it is said. The face is baked offline from the recording and its
transcript, into a small file beside the sound, a `.lipsync`; the engine
plays it on the entity that plays the sound, on the face shapes of its
[`.mdx`](mdx.md) model.

| File | What it is |
| --- | --- |
| `Tools/lipsync/quiver_lipsync/` | The baking tool, in Python: `python -m quiver_lipsync bake` and `show`. |
| `Quake/lipsync.h`, `Quake/lipsync.c` | Reading a `.lipsync`, checking it, sampling its curves. No engine dependencies. |
| `Quake/snd_lipsync.c` | Which entity is saying which line, and the weights it gives that entity's face now. |
| `Quake/mdx_morph.h`, `Quake/mdx_morph.c` | An `.mdx` surface's vertices with morph targets added, for the GPU skinning to draw. |
| `Quake/snd_caption.c`, `Quake/caption.c` | [Closed captions](captions.md): the words of a line, from its `.lipsync` or a captions file. |
| `Quake/lipsync_edit.c`, `Quake/lipsync_mouth.c`, `Quake/faceposer.c` | The [Faceposer](faceposer.md): a `.lipsync` opened whole and edited, the mouth made again in C, and the editor itself. |
| `Quake/lipsync_align.c` | Words to phonemes in the engine: a transcript's words, a spelling-rule guess at each, a transcript set on a line so that only what changed is new, and the aligner's answer for those words taken back. |
| `tests/lipsync_align_test.c` | All of that: words, pronunciations, an empty line given a transcript, one word retyped (the rest untouched), the aligner's answer merged. |
| `tests/lipsync_test.c` | The reader and the sampling, and files it must refuse. |
| `tests/lipsync_tool_test.py` | A line baked: closures, F and V, and the engine reading the file back the same. |
| `tests/mdx_morph_test.c` | Morphs on skinned vertices, at the bind pose and posed. |

## Baking a line

```text
cd Tools/lipsync
python -m quiver_lipsync bake ../../id1/sound/vo/ada_hello.wav
python -m quiver_lipsync show ../../id1/sound/vo/ada_hello.lipsync --at 1.5
```

The transcript is `ada_hello.txt` beside the sound, or `--text "..."`. The
`.lipsync` is written beside the sound, or where `-o` says; several sounds
at once are aligned together, which is quicker. The sound the file belongs to
is its path under `sound/` (`vo/ada_hello.wav`), or `--sound-name`.

It needs Python 3.10 or later and numpy. What else it uses, it uses when it
is there:

| For | What | Licence |
| --- | --- | --- |
| Where each phoneme is | [Montreal Forced Aligner](https://montreal-forced-aligner.readthedocs.io/) 3, with its `english_us_arpa` model and dictionary (`mfa model download acoustic english_us_arpa`, the same for `dictionary`). Found as `mfa` on the path, or as the command in `QUIVER_MFA`. | MIT; the models CC BY 4.0 |
| ... when there is no MFA | torchaudio's `MMS_FA` model, with the `cmudict` package for the phonemes of each word. | torchaudio BSD; the model's weights CC BY-NC 4.0 |
| ... when there is neither | Nothing: words and phonemes spread over the voiced part of the line by their usual lengths. Rough. | |
| The face around the mouth | [NVIDIA Audio2Face-3D](https://github.com/NVIDIA/Audio2Face-3D-SDK) v2.3, run on the CPU with `onnxruntime`. A model folder downloaded from Hugging Face (`nvidia/Audio2Face-3D-v2.3-Mark`, `-Claire` or `-James`), given as `--a2f-model` or `QUIVER_A2F_MODEL`. | The SDK MIT; the models the NVIDIA Open Model License |
| ... when there is no Audio2Face | Blinks, brows on the pitch, eyes and cheeks on emphasis, made up from the sound. | |

`python -m quiver_lipsync align line.wav --segment START END "words" [--segment ...] -o words.lipsync` aligns only
those stretches of the sound (cut out, aligned as above, the times put back in the whole line) and writes a `.lipsync`
of just their words and phonemes, with no curves. It is what the Faceposer's auto-align asks for when words were
retyped, so that the rest of the line, and what was put right in it by hand, is left as it was; `bake --text "..."`
is what it asks for a whole line (docs/faceposer.md).

A sound with no `.lipsync` and no transcript file can be opened in the Faceposer as an empty line: type the words
(or take the caption's), press A, and save. The pronunciations the Faceposer uses with no aligner (a table of irregular
words, then spelling rules) are rough and are its own; the tool's `cmudict` is more exact where it is installed.

`--speaker`, `--color` and `--caption` put the line's [closed caption](captions.md) in the file, and
`python -m quiver_lipsync caption` does it for a line baked already, without baking it again.

`--aligner mfa|mms|even` and `--expressive audio2face|procedural|none`
choose one rather than the best there is. MFA is slow to start (about a
minute), whatever the number of lines.

The Audio2Face models may be used, changed and shipped in a game, the
baked weights too; the licence asks that its text go with the models
themselves if they are passed on. Nothing of them is in a `.lipsync`, which is
weights only. `MMS_FA` is for not-for-profit use: fine for baking in-house,
not to be shipped.

### How the mouth is made

The mouth is made from the phonemes, not from the sound:

1. Each phoneme is a viseme of the add-on's (`V_MBP`, `V_O`...), so its
   FACS shapes, and how much it matters to the lips and to the jaw. An M
   matters to the lips a great deal, a K hardly at all, so a K takes the shape
   of the vowels about it.
2. Each phoneme's weight rises before it and falls after it (dominance,
   as Cohen and Massaro have it), and the mouth at each frame is the
   phonemes about it, each as much as it matters there. The lips start for an
   O before the sound does; a rounded vowel rounds the consonants before it.
3. The jaw and the lips are two axes, as in JALI: how far the jaw opens
   follows how loud each phrase is against the line, and each syllable's
   loudness within it; how much the lips do follows how loud and how varied
   in pitch it is. `--jaw` and `--lip` scale them (below one mumbled, above
   one shouted or careful).
4. Then what must happen does: lips together for every M, B and P (the jaw
   nearly closed, whatever opens the lips held back, `V_MBP` at full), and
   the lower lip at the teeth for every F and V. After the axes, so a shout
   still closes for its Ms.

The mouth is `--lead` (35 ms) ahead of the sound, as a mouth is.

The expressive layer gives the rest of the face, and adds to the mouth what
the precise layer does not do: a smile, a frown, the jaw a little to one side,
and a little of its own quick motion on the lips, never opening them where
they are closed. `--mix` sets how much of each:

| Key | Default | What |
| --- | --- | --- |
| `upper` | 1 | its brows, eyes, cheeks and nose |
| `mouth_secondary` | 0.6 | its mouth shapes the phonemes leave alone |
| `mouth_detail` | 0.35 | the quick part of its motion on the shapes the phonemes drive |
| `procedural` | 0.5 | the procedural layer on top (1 when there is no Audio2Face) |
| `blinks` | 1 | procedural blinks: Audio2Face's models do not blink |

`--emotion joy=0.6,anger=0.2` tells Audio2Face how the line is said
(`amazement`, `anger`, `cheekiness`, `disgust`, `fear`, `grief`, `joy`,
`outofbreath`, `pain`, `sadness`).

Another expressive layer can be added: a class in `expressive.py` with a
`run` that gives a weight a frame for any of the FACS shapes, the names of
the add-on's (ARKit's).

`--dense-json` also writes every layer at every frame, for looking at.

## In the game

A sound with a `.lipsync` beside it (`sound/vo/ada_hello.wav` and
`sound/vo/ada_hello.lipsync`) moves the face of the entity it is played on,
when that entity's model is an `.mdx` with face shapes. Game code does
nothing more than play the sound:

```c
sound (self, CHAN_VOICE, "vo/ada_hello.wav", 1, ATTN_NORM);
```

The face follows what is heard: the time into the line is counted from when
the sound starts, plus how far the mixer was ahead of the speakers then.
Each curve drives the morph target of the same name; one the model does not
have is passed over. A line cut off, or another sound on its channel, lets
the face go back to rest over a moment. It needs the sound system to be running, as any sound does (with
`-nosound`, or no sound device, no sound is played, and no face moves); a speaker is not needed: SDL's dummy audio
driver (`SDL_AUDIODRIVER=dummy`) runs it with nothing to hear.

The face is made on the CPU for the surfaces that have morphs, for each
entity that is talking, each frame, and drawn by the GPU skinning as before;
an entity that is not talking costs nothing.

With `r_radiance` on, the shape the lighting traces its rays against moves
with the face too (`radiance_scene_alias.c`): the same morphs at the same
weights, skinned to the entity's pose. Left as the model was loaded, an open
jaw is drawn inside the shut one the rays meet, and is shadowed by it. That
copy is made again only when a weight has changed by a 128th or more.

`float lipsync_length (string sample)` gives how long a sound's lip sync
lasts, or 0 when it has none, for game code that waits for a line to be
said. QuiverScript has it as it is.

| Console | What |
| --- | --- |
| `r_lipsync 0` | No lip sync (1 by default). |
| `r_lipsync_scale` | Every weight times this (1). |
| `r_lipsync_offset` | Seconds the face is ahead of the sound (0); for a sound device that is late. |
| `lipsync_play 12 vo/ada_hello.wav` | Plays a sound from entity 12 on its voice channel, to see its face. |
| `lipsync_info` | Who is talking, and which sounds have lip sync. |
| `lipsync_reload` | Reads the `.lipsync` files again, for lines baked again. |

To edit a line's phonemes, words and curves on the face in the game, see docs/faceposer.md (`faceposer`).

## The file

Little-endian, laid out as an [`.mdx`](mdx.md#the-file) is: sixteen bytes
of header, then chunks.

| Bytes | Header |
| --- | --- |
| 4 | `QLIP` |
| 4 | version, 1 |
| 4 | number of chunks |
| 4 | flags, 0 |

Each chunk is a kind of four letters, a `u32` length not counting the
padding, the chunk, and zeros to a multiple of four. A reader skips kinds it
does not know. Names are offsets into the string table, `STRS`: NUL-ended
UTF-8 strings, the first of them empty.

| Chunk | What it holds |
| --- | --- |
| `STRS` | The string table. One. |
| `HEAD` | `f32` keys a second, `u32` length in keys, `u32` sample rate of the sound it was baked from, `f32` length in seconds, the name of the sound (`vo/ada_hello.wav`). One. |
| `SHAP` | `count`, then the names of the shapes the curves drive, in the order of the curves. One. |
| `CURV` | For each shape in order: `u32` number of keys, then for each key `u16` frames since the key before (since frame 0 for the first) and `u16` weight, 0 to 65535 for 0 to 1. One. |
| `INFO` | `count`, then pairs of names: key and value. What baked it, and how. Optional. |
| `WORD` | `count`, then for each word its text, `f32` start and `f32` end in seconds. Optional. |
| `PHON` | The same for each phoneme, ARPAbet without stress (`AA`, `B`, `SH`). Optional. |
| `CAPT` | What the line says, who says it and their colour, for [closed captions](captions.md#the-capt-chunk). Optional. Files without it show the `INFO` transcript. |

A curve's weight is a straight line between its keys, its first key's
before it and its last key's after. A shape that never moves has no curve.
Keys are as few as keep every frame within 0.004 of the line baked; a line
of a few seconds is 10 to 20 KB.

A file is refused whole, with the reason in the console, when something in
it does not hold: a chunk past the end, a name outside the string table, a
shape named twice, a curve whose keys run past `CURV`, two keys on one frame,
a rate that is not above zero.

## Not there yet

- Morph targets on the GPU: the face is made on the CPU each frame.
- Lines in other languages: the aligners and phoneme tables are English.
- A line of one phrase has nothing to be louder or quieter than, so its jaw
  and lips are as `--jaw` and `--lip` say; a reference level for a whole
  character's lines would let a quiet line be quiet.
- The dialogue files do not yet play voice lines themselves; game code plays
  them from the `on` events.
