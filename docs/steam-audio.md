# Steam Audio: sounds that have a place

Without it a sound is louder in one ear than the other, and that is all the
engine knows of where it is. With Valve's Steam Audio built in, a sound is
heard from where it is:

- **By two ears.** Each ear gets the sound as a head would have it there
  (a head-related transfer function): in front, behind, above and below are
  told apart, on headphones.
- **Past what is in its way.** The map stands between a sound and the
  listener. What is behind a wall is only what gets through the wall, the
  low notes more than the high, and a sound comes round a corner by degrees.
- **In a room.** The room the listener stands in rings with what is heard in
  it, for as long as a room of that size and those walls would: found by
  sending rays out from the listener, four times a second, on another
  thread.

| File | What it is |
| --- | --- |
| `Quake/snd_spatial.c` | All of Steam Audio's part. No engine dependencies; without the SDK it is a few functions that say no. |
| `Quake/snd_mix.c` | `S_PaintPlaced`: the channels mixed a frame at a time, each sound that has a place through the above. |
| `Quake/snd_dma.c` | The settings, the world made of the map, and when each thing is done. |

## Getting it

Steam Audio is not in this repository. Its SDK is a release of
<https://github.com/ValveSoftware/steam-audio>: `steamaudio_4.8.1.zip`
(sha256 `4a0aa5ec1176f38f0b0993a37c2259d9e86f27e22d5e24f83ec4c3cb9a1d5449`)
is what this was written against. Two folders of it are wanted, at
`ThirdParty/steamaudio`, which git is told to pass over:

```text
ThirdParty/steamaudio/include/phonon.h         (and the two headers beside it)
ThirdParty/steamaudio/lib/linux-x64/libphonon.so
```

Meson finds it there and builds it in; `-Dsteam_audio_sdk=/somewhere/else`
names another place, `-Dsteam_audio=disabled` leaves it out, and with no SDK
the engine is built without it and sounds as it always did. The engine is
told where the library is when it runs, so nothing has to be installed. Only
the Meson build knows of it: the makefile and the Visual Studio project
build the engine without.

Steam Audio is under the Apache licence, version 2.0. This engine is under
the GNU General Public Licence, version 2 or later; the two go together only
under version 3 of that licence, so an engine built with Steam Audio in it
is to be passed on under version 3.

## What changes

`snd_steamaudio 1`, which is how it comes where the engine has it, turns it
on; `0` is sound as it always was, at once. It needs two channels out.

- A sound with a place of its own, a monster's, a door's, a torch's, an
  explosion's, is heard by two ears from there. How loud it is for how far
  off is as it always was: Steam Audio does not change that.
- The listener's own sounds, a weapon fired, a pickup, have no place and
  are in both ears as before. So are the wind and water of the place.
- Torches and other sounds of the map are each heard from where they are.
  The old mixer ran every torch of the same kind together as one, louder.
- What is in a sound's way is found thirty times a second, the sound taken
  for a ball 0.4 metres in radius: a wall's edge hides it by degrees.
  `snd_steamaudio_occlusion` is how much that counts. At `1` a sound behind
  a wall is only what gets through it, which for most walls is very little;
  at `0.8`, as it comes, a fifth of it is heard whatever is in the way, as
  one hears a monster through a wall in Quake.
- What a thing is made of is what its material says it is: see below. A
  room of brick rings for longer than one of wood, and a curtain lets
  through what a wall does not.
- The room's ringing is no louder than `snd_steamaudio_reverb` has it, and
  is taken to last no more than two seconds. The listener's own sounds ring
  in the room too.
- Sixty-four sounds at once have a place. Past that the rest are mixed as
  they always were.

Sound is mixed 256 samples at a time when it is on, and only whole frames
of that: up to six thousandths of a second is left for the next time, well
inside what the mixer keeps ahead.

## What things are made of

The world sound is in is the map's own faces, but for its sky and its water,
and the models that stand in the map as part of it and stop what runs into
them (`quiver_static_model` with `collision`): a level that is one model, as
the Sponza is, is all there.

Each face is of a material, which says how much of the low, middle and high
notes it keeps of what falls on it and how much it lets through. Steam
Audio's own are `generic`, `brick`, `concrete`, `ceramic`, `gravel`,
`carpet`, `glass`, `plaster`, `wood`, `metal` and `rock`; `cloth` is added
here, a heavy hanging that keeps much and lets a good part through.

Which one a surface is, in this order:

1. Its material file says so (`docs/openpbr.md`): a line `acoustic brick` in
   the `.openpbr` file of the texture or the skin. This is read whether
   `r_openpbr` is on or not.
2. Its material file lets light through (`transmission_weight` above 0): it
   is `cloth`. What a lamp shines through, a voice comes through.
3. Its material file has it metal all over (`base_metalness` of a half or
   more, and no map to say where): it is `metal`.
4. What its texture is called: names with `met`, `tech`, `door` or `plat` in
   them are metal, `wood`, `wiz` or `crate` wood, `rock`, `stone`, `cliff` or
   `ground` rock, `brick`, `city` or `wall` brick. The maps of the game name
   their textures so; a model's skins mostly do not.
5. Failing all of those, `generic`.

### What moves

A door, a lift, a train, a wall that a button takes away: every part of the
map that the game moves about is in the sound world as well, and goes where
it goes. Its shape is given to Steam Audio once, as the map has it, and put
where the client draws it thirty times a second; one the client no longer
knows of is taken out. A shut door is in a sound's way and an open one is
not, and a room rings differently with its door shut. Its faces are of
what their textures say, as the map's are.

Only what the server tells the client of is there, which is what the
player could see from where they stand, or nearly: a door three rooms off
is not in the way of anything until it is that near. Nothing is moved
while the room's ringing is being found, a few hundredths of a second in
each quarter: a door then waits for the next time.

A model's triangles are counted off against its surfaces, so each skin of a
model is its own material. `steamaudio_stats` says how many faces of the
world are of each, names an `acoustic` word it did not know, and says how
many parts of the map that move are in the world.

The world is made again a second after any material file is written.

## Settings

| Cvar | Default | Meaning |
| --- | --- | --- |
| `snd_steamaudio` | `1` | Sounds have places. `0` for sound as it always was. Does nothing in an engine built without Steam Audio. |
| `snd_steamaudio_occlusion` | `0.8` | How much of what is in a sound's way counts, 0 to 1. `0` for nothing in the way of anything. |
| `snd_steamaudio_reverb` | `0.25` | How loud the room's ringing is beside the sounds themselves. `0` for none, and no rays sent. |

`steamaudio_stats` says how many sounds have a place, what map the world was
made of and how many faces it has, how much of the last sound looked at is
in the clear, and how long the room rings, low notes to high.

## What is not there

- A monster, a player and anything else that is a model and moves is not in
  a sound's way: only the parts of the map that move are.
- A door the client has not been told of, out of sight some rooms off, is
  not there.
- A model that stands in the map with no collision is not there either.
- Making the world of a large level takes a moment: near half a second for
  a quarter of a million faces, when the map is loaded and a second after a
  material file is written.
- Water is not in the way, and a sound heard from under it is no different
  for that but for the filter the engine always had.
- The ringing is one for the listener's room, the same in both ears. A
  sound in the next room rings as if it were in this one.
- Nobody has listened to it: it was written where nothing could be heard.
  How loud the ringing is, how much a wall counts, and the make-up of level
  after the ears' filters are by the numbers.
- The ears are one measured head's. A sound straight ahead is not quite as
  loud in one ear as the other.

## Tests

Both are built only where the SDK is found.

`tests/snd_spatial_test.c` runs `Quake/snd_spatial.c` with the library: a
sound to one side is in that ear, and follows the listener's turning; what
is behind a wall is much quieter and its high notes more so, and is as it
was with walls said not to count; a hanging of cloth lets through far more
than a wall; a door is in the way shut, and not when it is slid aside,
turned edge on or gone; a room of brick ten metres across rings
for over a second, a clap in it rings on after it has stopped, and the same
room lined with something softer rings for less; only so many sounds have a
place at once.

`tests/snd_placed_mix_test.c` runs the engine's own mixer, `Quake/snd_mix.c`,
with stand-ins for the rest of the engine: the listener's own sound is as
loud as the old mixer had it, a sound off to the right is in the right ear,
a loop goes round, a sound with no loop stops and is followed by silence,
one that cannot be heard is left where it is, a hundred at once are all
mixed, and turned off again the mixer is the old one.
