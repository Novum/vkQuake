# Closed captions

A voice line that is heard shows what it says at the bottom of the screen: a
dark box, the speaker's name in their colour, the words. Lines said together
stack, oldest at the top, and each fades a moment after its sound ends. They
work for any sound, a character's, a narrator's or the world's: a face is not
needed.

```text
Gus: When the buzzer sounded, he pulled his foil from his
     second's startled grasp and ran forward.
Narrator: Somewhere, a very long time ago...
```

| File | What it is |
| --- | --- |
| `Quake/caption.h`, `Quake/caption.c` | Colours, the table of captions by sound, words cut into lines, and the captions on show with when each begins and fades. No engine dependencies. |
| `Quake/snd_caption.c` | Which sounds start a caption, and drawing them. |
| `Tools/lipsync/` | `python -m quiver_lipsync caption` and the `--speaker`, `--color` and `--caption` of `bake`: the words, the speaker and their colour, written into a `.lipsync`. |
| `tests/caption_test.c` | Colours, tables, wrapping, fades and stacking. |
| `tests/lipsync_test.c`, `tests/lipsync_tool_test.py` | The `CAPT` chunk, read by the tool and by the engine, and files from before it. |

## What a line says

When a sound starts, the words for it are looked for, first found wins:

1. **A captions file**, `sound/captions.txt`, and after it `sound/captions_<cc_language>.txt` when
   `cc_language` is set (`cc_language french` reads `captions_french.txt`; both are read, the language's last, so it
   changes only what it names). Meant for translations and for sounds without a `.lipsync`. Its lines are
   `"sound" "words" ["speaker" ["colour"]]`:

   ```text
   // sound/captions.txt
   "vo/ada_hello.wav"   "Hello there."            "Ada"      "#ffd166"
   "vo/radio_static.wav" "...copy that, base."    "Radio"
   "vo/narrator_1.wav"  "Somewhere, long ago..."  "Narrator"
   "vo/ada_cough.wav"   ""                        // no caption for this one
   ```

   The sound is as the game names it, without `sound/` or an extension counting for anything (`vo/ada_hello`,
   `VO/Ada_Hello.wav` are the same). Words and names are UTF-8. In quotes, `\n` is a new line, `\"` a quote and
   `\\` a backslash; `//` begins a comment. A line with a speaker or a colour left off takes what the sound's
   `.lipsync` has, or a colour picked from the speaker's name. Empty words say the sound has no caption. A line
   the engine cannot read is passed over with a warning in the console, with its number.

2. **The sound's `.lipsync`**, [the file lip sync reads](lipsync.md#the-file). Its `CAPT` chunk holds the words, the
   speaker and their colour. A file without one (baked before captions) shows the transcript it was baked from,
   or else its words put together, with no speaker.

A sound with neither has no caption and costs nothing but looking for the file once.

A caption lasts as long as the sound (as the mixer knows it), then `cc_linger` and a fade of `cc_fade`. A sound
stopped, or taken over by another on its channel as the mixer does it (the same entity and channel, or any
channel of an entity for a sound on channel -1), fades at once. A sound that is not heard at all (too far away)
shows nothing. The same words from the same speaker twice at once (two guards shouting the same thing) are
shown once. While a [dialogue](dialogue.md) is on screen the captions are not, since it shows what is said.

## Baking the words in

`quiver_lipsync bake` takes `--speaker`, `--color` and `--caption`; `caption` gives them to a line already baked,
with its face as it is:

```text
cd Tools/lipsync
python -m quiver_lipsync bake ../../id1/sound/vo/gus_hi.wav --speaker Gus --color "#ffd166"
python -m quiver_lipsync bake line.wav --text "you're early" --caption "You're early." --speaker Ada
python -m quiver_lipsync caption ../../id1/sound/vo/gus_hi.lipsync --speaker Gus --caption "Hi there."
python -m quiver_lipsync caption ../../id1/sound/vo/narrator_1.wav --speaker Narrator   # no face, words only
```

| Flag | What |
| --- | --- |
| `--speaker NAME` | Who says it, shown before the words. |
| `--color COLOUR` | Their colour: `#rrggbb`, `#rgb`, or three numbers (`1 0.8 0.4`, or `255 204 102`). Left off, the engine picks one from the name, always the same. |
| `--caption WORDS` | The words, when they are not the transcript. The transcript is for the aligner and is often lower case without punctuation; this is for the reader. `--caption ""` gives the line no caption. |

`caption` takes a `.lipsync`, or a sound: the `.lipsync` beside it is changed, or, when there is none, one is
made without a face (no shapes, as long as the sound) for a narrator or a radio. The words are `--caption`, or the
`.txt` beside the sound. `-o` writes somewhere else. `show` says what a file's caption is.

## In the console

| Console | What |
| --- | --- |
| `closecaption 0` | No captions (1 by default). |
| `cc_scale` | Size of the captions: 1 is 22 pixels of text on a screen 720 high, and grows with the screen (1). |
| `cc_alpha` | How dark the box is, 0 to 1 (0.72). |
| `cc_max` | Most captions on show at once (4); the newest when there are more. |
| `cc_linger` | Seconds a caption stays after its sound ends (0.6). |
| `cc_fade` | Seconds it takes to fade out (0.4). |
| `cc_bottom` | Pixels between the box and the bottom of the screen, on a screen 720 high (72: above the status bar). |
| `cc_names` | Whether speakers' names are shown (1). |
| `cc_language` | The language of the captions file read after `sound/captions.txt` (empty). |
| `cc_reload` | Reads the captions files again, after changing them. (A `.lipsync` rebaked is read again with `lipsync_reload`.) |
| `cc_test "words" [speaker [seconds]]` | Puts a caption on the screen, to see how it looks. |
| `cc_info` | The captions held, and how many there are in the captions files. |

The cvars are archived: they are in the player's config.

## The `CAPT` chunk

A [`.lipsync`](lipsync.md#the-file) may have one `CAPT` chunk. It is an addition to version 1, not a new version: a
reader that does not know the kind skips it (as the first engine to read `.lipsync` files does), and a reader that
does reads files that have none.

| Bytes | What |
| --- | --- |
| 4 | `u32` the words, an offset into the string table (`""` for none) |
| 4 | `u32` the speaker, an offset into the string table (`""` for none) |
| 1, 1, 1 | red, green and blue, 0 to 255 |
| 1 | flags: 1 when the colour is given; the rest are zero |

More bytes may follow (a later version's); they are passed over. A chunk shorter than twelve bytes, or with a name
outside the string table, is refused, and the file whole with it, as for any chunk that does not hold.

Without a `CAPT`, the engine takes the words from `INFO`'s `transcript` or else from `WORD`; a damaged one of
those is only no caption, and the line still plays.

## Not there yet

- Captions need the sound system to be running, as any sound does: with `-nosound` or no sound device there is
  none (SDL's dummy audio driver, `SDL_AUDIODRIVER=dummy`, counts as running).
- The words come out all at once; they are not timed by the word, though `WORD` has the times for it.
- Sounds of the world (a door, an explosion) have no captions of their own to show, such as `[Explosion]`: a
  captions file line for the sound gives one, with no speaker.
- The speaker's colour is a field of the line, not of the character.
