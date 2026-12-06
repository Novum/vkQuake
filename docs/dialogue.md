# Dialogue

People in a game can talk to the player: lines said one after another, things
the player may say back, and a story that remembers what was said. A talk is
written in a text file, run by the engine and steered by game code.

## A dialogue file

A game keeps its talks in `dialogue/<name>.dlg` in its game folder.

```
# who speaks, and how their name is shown
speaker ada "Dr. Ada Voss" color 0.6 0.8 1.0
speaker it "?" glitch

== start
[if met_ada] -> again
ada: You're early. Or I'm late.
~ met_ada = 1
* Who are you? -> who
* What did you do? -> what {trust += 1}
* [if corruption >= 2] Leave. ~> Stay. -> stay

== who
ada: The reason you have guests. {arrivals} of them so far.
@ ada_explained
-> END
```

`speaker` gives a short name used in the file, the name shown on screen and,
if wanted, a colour for it. A speaker marked `glitch` has every line shown
wrong.

`== name` begins a node. Under it, in order:

| Written | What it is |
|---|---|
| `who: words` | a line someone says; the player presses fire or jump to go on |
| `~ name = 3`, `~ name += 1`, `~ name -= 1` | a change to what the story remembers |
| `@ name` | something the game code is told of |
| `* words -> node` | something the player may say back; any number in a row, eight at most on show |
| `-> node`, `-> END` | where to go next, or the end of the talk |

A node that runs out ends the talk. A talk begins at the node `start` unless
the game names another.

Anything under a node may begin with square brackets and is then there only
when what they say holds. A reply has its brackets after its star.

- `[if met]` holds when `met` is not 0, `[if !met]` when it is.
- A name may be compared with a number: `==`, `!=`, `<`, `<=`, `>`, `>=`.
- Several are joined by `and`.
- `[glitch]`, alone or after a semicolon (`[if corruption >= 2; glitch]`), has
  that one line shown wrong.

A reply may change what is remembered when it is chosen, in braces after where
it goes: `{trust += 2; asked}` adds two to `trust` and sets `asked` to 1. A
reply written as two with `~>` between is shown as the first and turns into
the second while the player looks at it.

`{name}` in a line or a reply is the number remembered under that name.

A line may say how its speaker is to look as they say it, in brackets before
the colon: `ada (smile, shrug): You're early.` Whoever the player is talking
with takes it up if they are a [character](characters.md): each name is a
pose, an animation or an expression of theirs.

A file with a mistake is not loaded: the console says what is wrong and on
which line. A reply that goes to a node there is none of, a line outside any
node and a speaker nobody declared are mistakes.

## The story

What a talk remembers is the story: numbers by name, up to 1024 of them, 0
until set. The story belongs to the game, not to a level: it is kept across
level changes, written into saved games and cleared by `map` and by a new
game. A level begun again with `restart` begins with the story as it was when
the level was entered, like everything else a game
[carries between levels](quiverscript.md#between-levels).

## Game code

| Builtin | What it does |
|---|---|
| `float dialogue_start(entity player, entity with, string file, string node)` | Begins a talk. `with` is whom the player talks to, or `world`; `node` may be `""` for `start`. 0 if the file or the node is not there. |
| `float dialogue_active(entity player)` | Whether that player is talking. |
| `void dialogue_end(entity player)` | Ends the talk. |
| `float story_get(string name)`, `void story_set(string name, float value)` | The story's numbers. |

The engine calls a function named `quiver_on_<name>` in the game code, if
there is one, for each `@ name` a talk reaches, with `self` the player and
`other` whom they talk with. It calls `quiver_on_dialogue_start` and
`quiver_on_dialogue_end` the same way when a talk begins and ends.
[QuiverScript](quiverscript.md#story-and-events) has a shorter way to write
both.

While a player talks they stand where they are. Use, fire or jump shows the
rest of a line, then goes on; the keys bound to `impulse 1` to `impulse 8`
(the number keys, unless rebound) answer. Game code sees none of this during a
talk: the player's `button0`, `button1`, `button2` and `impulse` read 0, so
going on is not also a shot or a jump. The key that ends a talk is still down
when it ends; game code that begins talks on a key should wait for it to come
up, as the prototype does. A talk ends by itself if the player dies or
whoever they talk with is removed.

## On screen

The line is shown in a box low on the screen, a letter at a time, under the
speaker's name; the replies are listed beneath it, numbered. The crosshair,
the status bar and centre-printed text are hidden meanwhile.
`scr_dialogue_scale` (1) scales the box.

The mouse is free while the box is up: its pointer is shown, starting in the
middle of the window, and it does not turn the view. The reply under the
pointer is lit, and the left button gives it. With no replies on show the left
button goes on, as fire does, whatever it is bound to. A reply cannot be
clicked in the first quarter of a second it is up, so a press meant for the
line before is not taken for an answer. The mouse goes back to turning the
view when the talk ends.

The box is drawn from what the game's own server knows, so it shows only for
the player of a single-player or listen-server game. A client of someone
else's server sees nothing; sending talks over the network is not done.

## Console

| Command | |
|---|---|
| `story` | lists what the story remembers |
| `story <name> [value]` | shows or sets one number |
| `dialogue <file> [node] [entity number]` | begins a talk for the first player |
| `dialogue next`, `dialogue reply <n>`, `dialogue end` | go on, answer, stop |

## The prototype

`Misc/scripts/beloved.qs`, the three files in `Misc/beloved/dialogue`, the
three [characters](characters.md) in `Misc/beloved/characters` and the
level written by `Misc/make_beloved.py` are a small game made with this, a
first piece of EVERYLOVE: a flat at night and three people in it who each love
someone the player is not. A normal build puts it in `build/quiver_beloved`.
Put that folder, or a link to it, beside `id1` and start with
`-game quiver_beloved +map beloved`. Look at someone from near and press `E`
to talk. The game has keys of its own, set in `everylove.cfg` between the
engine's and the player's: `W` `A` `S` `D` move and `E` is use. A player whose
saved settings already bind `E` keeps their binding; `bind e +use` in the
console changes it.

To build the level again after changing `Misc/make_beloved.py`, from `Misc`:

```sh
python3 make_beloved.py
../build/vkquake --quiver-map-tool qbsp -bsp2 -nopercent -leaktest -wadpath maps maps/beloved.map beloved/maps/beloved.bsp
../build/vkquake --quiver-map-tool vis beloved/maps/beloved.bsp
../build/vkquake --quiver-map-tool light -threads 4 -extra beloved/maps/beloved.bsp
rm beloved/maps/beloved.log beloved/maps/beloved.prt
```

## Tests

`dialogue_test` reads and runs dialogues with no engine, `dialogue_files_test`
checks that the prototype's files load, and `tests/smoke_dialogue.py` plays
the prototype through on a server with no window: both endings, and a saved
game in the middle.
