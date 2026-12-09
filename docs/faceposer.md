# Faceposer

An editor for a line's lip sync, in the game, on the face that says it: the waveform, the words and the ARPAbet
phonemes on a timeline, the face curves under them, and the face itself in the view above, posed at the playhead by
the same code that plays lip sync in the game. Like Source's Faceposer, but on the line's `.lipsync`
(docs/lipsync.md) and in the engine, so what is seen is what the game draws.

## Opening it

Load a map with the character in it, then in the console:

    faceposer                         the face in the middle of the view, and the last line it said
    faceposer vo/gus_hello.wav        that face, that line
    faceposer 12 vo/gus_hello.wav     entity 12 (`entities` lists them)

The line's `.lipsync` is read from beside the sound. A sound with **no `.lipsync`** opens too, as an empty line as long
as the sound (the title says `(new)`): type its words (`T`), put phonemes under them (`A`), and save (below). The game
is paused while the Faceposer is up
(`fp_pause`, on a local game), its keys and mouse are the Faceposer's, and the world is drawn as always; the view
goes to the face (`C` turns that off). Put the console away to use it.

## The screen

- **Toolbar**: Play, Loop, Fit, Derive, Words, Auto-align, Re-bake, Undo, Redo, Save, Camera, Help, Close; the file, the entity and the
  time at the right. `*` after the file: changes not saved.
- **Ruler and waveform**: click or drag to move the playhead and scrub.
- **Words** and **Phonemes**: the line's two tracks. A word that is new or retyped, whose phonemes are not an aligner's
  yet, is orange (and the track says how many are "to align"). M, B, P (the lips closed) and F, V (lip on teeth) are coloured;
  a phoneme not in ARPAbet is red, and makes no mouth.
- **JALI jaw/lip**: the jaw (JA) and lip (LI) axes the mouth is made with, from how loud and how high the voice is,
  and the line's `emotion` and `expressive` from its INFO.
- **Lanes**: a curve each, the shapes pinned in the list on the right first, then those that move most (`fp_lanes`
  of them). Mouth shapes say "mouth: phonemes", others "face: kept".
- **Status line**: what was just done, or the keys.

## Keys and mouse

| | |
| --- | --- |
| Space | play from the playhead, or stop (the sound and the face together) |
| L | loop: the line, or the chosen word or phoneme with a little either side |
| Home / End, Left / Right | start / end; a frame back or on (Shift: ten) |
| F, + / -, wheel | fit the line; zoom; zoom about the pointer |
| Shift+wheel, right- or middle-drag the ruler | pan |
| click a word or phoneme | choose it; drag its middle to move it, an edge to time it |
| Alt while dragging an edge | leave the neighbour it touches where it is (else it goes with it) |
| double-click a word or phoneme, Enter, F2 | retype it (Enter keeps it, Tab keeps it and goes to the next, Esc leaves it) |
| double-click a gap, right-click a gap, I, Ins | insert one (in the gap, or at the playhead) |
| right-click, Del, Backspace | delete the chosen word, phoneme or key |
| X | split the chosen word or phoneme at the playhead |
| Tab, ], [ | the next or last word or phoneme |
| drag a key | move it (Shift: in time only, Alt: in weight only) |
| double-click a lane | add a key there |
| Up / Down, Alt+Left / Right | the chosen key's weight (Shift: by 0.1), its frame |
| K | a key in every lane at the playhead |
| click a shape in the list | pin it to the lanes, or unpin it |
| T | type or paste the line's words in a box: Enter sets them, Shift+Enter sets them and aligns, Ctrl+V pastes, Ctrl+U clears, Esc leaves |
| A, Shift+A | auto-align: phonemes under the new or retyped words; Shift: the whole line again |
| D, Shift+D | make the mouth again from the phonemes; from the phonemes alone |
| Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z | undo, redo (64 steps; a drag is one) |
| Ctrl+S | save |
| Ctrl+B | re-bake with the bake tool |
| C; drag above the panel; wheel above the panel | camera on the face or not; turn it; nearer or further |
| F1 | all of this, on the screen |
| Esc | leave typing, the help, a drag, the choice; then close (asks first if there are changes) |

The console has the same as commands: `faceposer_save`, `faceposer_close [force]`, `faceposer_derive [full]`,
`faceposer_rebake`, `faceposer_undo`, `faceposer_redo`, `faceposer_play [seconds]`, `faceposer_seek seconds`,
`faceposer_select phone|word index`, `faceposer_phone index ARPA [start end]`, `faceposer_info`, and for words:
`faceposer_text words...` (sets the line's words; with none given, shows them), `faceposer_autoalign [full]` and
`faceposer_words` (every word with its time and phonemes, and which are still to align).

## The mouth made again

When phonemes change, the mouth follows them (`fp_autoderive 1`; at most 30 times a second while dragging). It is
made by the bake's own rules, ported to C (Quake/lipsync_mouth.c, as Tools/lipsync's visemes.py): each phoneme's
viseme targets, Cohen-Massaro coarticulation, the JALI jaw and lip axes from the voice's loudness and pitch
(measured from the sound, as audio.py does), M, B, P closing the lips and F, V the lip to the teeth, and the keys cut
down as the bake cuts them. The settings it was baked with are read from INFO (`lead`, `pause`, `jaw`, `lip`,
`jali_range`; lines baked before these were written get the bake's defaults).

Only the mouth changes, and only by what the phonemes changed: the new mouth is the old curves, less the mouth the
old phonemes made, plus the mouth the new ones make. What Audio2Face or the procedural layer added, and keys moved by
hand, stay where the phonemes did not change; the eyes, brows and the rest of the face are not touched. Shift+D
(`faceposer_derive full`) makes the mouth from the phonemes alone instead, as a bake with `--expressive none` would.

## Re-bake

Ctrl+B runs the bake tool on the line with its phonemes as they are now:

    python3 Tools/lipsync bake SOUND.wav --phones-from LINE.faceposer-in.lipsync -o LINE.faceposer-out.lipsync \
        --sound-name SOUND --fps RATE  [fp_bake_args]

and takes its curves and INFO back (one undo step); the words, phonemes and caption stay as edited. A bake that had
no Audio2Face when the line had (not installed on this computer, say) gives only the mouth: the face around it is
kept. `fp_python` is the Python with the tool's requirements (numpy; Audio2Face's for that layer), `fp_tools` the
Tools/lipsync folder (found beside the engine or in the base folder when empty), `fp_bake_args` more flags (for
example `--expressive procedural --emotion happy`). The same works outside the engine:
`bake line.wav --phones-from line.lipsync` bakes from a file's words and phonemes, its transcript and caption too.

## Words and auto-align

The words are the line's transcript, and giving them phonemes is **Auto-align** (`A`, the toolbar button, or
`faceposer_autoalign`). Nothing has to be typed phoneme by phoneme.

**The words.** `T` opens a box with the line's words (those it has; for a line with none, the `.txt` or `.lab` beside
the sound, else its caption from `sound/captions.txt`, as a place to start). Enter sets them: the words that are the same
as before (apart from capitals and punctuation) stay as they are, with their times and phonemes; each run of words that is
new or changed takes the gap between the words that stayed, shared out by how long they take to say, and the phonemes of
words that went go with them. A gap too small for its words (under 0.09 s a word) takes the next word in with it, which
is done again too. Retyping one word by hand (double-click, Enter) or inserting one does the same for that word. Words
that are new show orange. They have a **guess** at their phonemes at once (below), so the mouth moves while you work.

**Aligning.** `A` asks the aligner (Tools/lipsync: MFA, else MMS, else even spacing, as the bake) for the orange words
only, in the time round them: from the end of the word before to the start of the word after. Only that stretch of the
sound is aligned, in the background; the panel says "aligning 3 words... 12 s" and goes on working (playing, scrubbing
and editing elsewhere all work). The answer replaces those words' times and phonemes, and the mouth is made again for
them: one step to undo (the words and phonemes of the rest of the line, the curves outside the changed words, and
phonemes put right by hand are all as they were). If the words changed while it ran, the answer is not used (press A again).
A line with every word orange (a new line, a new transcript) is aligned whole as a bake: words, phonemes and the face
curves from the bake, as Re-bake gives them. **Shift+A** (`faceposer_autoalign full`) aligns the whole line again from its
words, and so replaces hand-set phonemes too. With nothing orange, `A` says so and does nothing, so that it never undoes
hand edits.

    python3 Tools/lipsync align SOUND.wav --segment START END "words" [--segment ...] -o OUT.lipsync --sound-name SOUND --fps RATE
    python3 Tools/lipsync bake  SOUND.wav --text "words" -o OUT.lipsync --sound-name SOUND --fps RATE [fp_bake_args]

(the first for stretches, the second for a whole line). `fp_python`, `fp_tools` and `fp_bake_args` are as for Re-bake;
`fp_aligner` picks the aligner (`auto`, `mfa`, `mms`, `even`). MFA is found as `mfa` on the path or as the command in
`QUIVER_MFA` (docs/lipsync.md).

**Without the aligner.** If Python or Tools/lipsync cannot be found or run, the sound is in a pak, or the aligner fails
(no MFA, no model, an error), Auto-align still does something: the **in-engine guess** (Quake/lipsync_align.c). Each
word is looked up in a short table of irregular common words, else sounded out by letter-to-sound rules, and its phonemes
are spread over the word's time by how long each usually lasts. It is right for plain words and wrong for many others
(names, odd spellings); it is what any new word gets until an aligner has been, and the message says that it was used and
why the aligner was not. Its times are only as good as the words' (new words share the gap evenly), so it is a starting
point to correct by hand, not an alignment. The dictionary behind the Python tool (cmudict, if installed) is not in the
engine: it is 130,000 words, and the rules and table are the part that fits in the source.

## Saving

Ctrl+S writes the `.lipsync` over the old one, which is kept beside it as `.lipsync.bak`, and reads lip sync files
again (`lipsync_reload`), so the game has the new one at once. It is a version 1 file as the bake writes: the
caption (CAPT, docs/captions.md) and any chunks the Faceposer does not know are kept as they were, so files from a
newer bake lose nothing. `python -m quiver_lipsync show` reads it.

## Console variables

| | |
| --- | --- |
| `fp_pause` | pause the game while it is up (1) |
| `fp_autoderive` | make the mouth again as phonemes change (1) |
| `fp_lanes` | lanes shown (6) |
| `fp_panel` | how much of the screen the panel has (0.5) |
| `fp_camera`, `fp_cam_dist` | the view on the face when opened (1), how far (40) |
| `fp_python`, `fp_tools`, `fp_bake_args` | for re-baking and auto-align, above |
| `fp_aligner` | the aligner auto-align asks for: `auto` (MFA, then MMS, then even spacing), `mfa`, `mms`, `even` |
| `r_lipsync_scale` | multiplies the face's weights, in the Faceposer as in the game (1) |

The face in the view is drawn with the line's weights times `r_lipsync_scale`, as a line played in the game is
(docs/lipsync.md); there is no clamping of the scale in either. The lanes show the curves as the file has them, and
saving writes them unscaled, so the scale is never baked into a `.lipsync`.

## Not there yet

- English ARPAbet only, and the bake's default viseme table: a line baked with `--viseme-table` is made again
  in-engine with the default one (re-bake with the table in `fp_bake_args` instead).
- The aligner works on a word's letters, so the words are English as the bake's are. A word is its letters and
  apostrophes (digits and symbols are not words: write numbers out). A transcript is at most 1,024 words, and 2,048 bytes
  as typed or pasted (longer: use `.txt` and the bake).
- Which words are "to align" is the Faceposer's, not the file's: saving a line with orange words keeps their guessed
  phonemes, and opening it again shows them as done. Align first, or keep them in mind.
- A retyped word whose old phonemes were put right by hand loses them (it is a different word); undo brings them back.
- A line whose phonemes came only from the in-engine guess has just the mouth the phonemes make (no procedural or
  Audio2Face layer: the eyes and brows stay at rest); auto-align it whole with the aligner working (Shift+A), or Re-bake
  it, to get the bake's face.
- The camera turns about the face's middle at rest (the jaw and mouth shapes' vertices), from the entity's yaw.
- Text is ASCII; a word is at most 63 characters.
- The sound plays where the player is, not from the character.
- Pausing needs a local game; in a network game the world goes on.
- Re-bake and the aligner need Python with numpy (MMS: torch and torchaudio) and the sound as a file of its own (not in
  a pak); the in-engine guess needs neither. A new line needs the sound to be a WAV (the sound is measured as the mouth is).
- Aligning with MFA starts it each time and took about a minute here (50 s for the 4.7 s test line, 52 s for one word
  of it: the start is most of that); MMS spends about as long loading its model.
