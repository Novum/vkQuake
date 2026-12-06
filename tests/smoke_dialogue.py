#!/usr/bin/env python3
"""The talking prototype on a dedicated server: no window, no GPU.

Builds the prototype's game package (Misc/scripts/beloved.qs with the map and
the dialogue files of Misc/beloved) and plays it through from the console:
the three people are in the flat, each a character built from parts, who
pose as their lines have them; talking to two of them
is remembered and opens the door down the hall; being kind to what is behind
it is counted, shows a reply that turns into another, has the knight speak
wrong and then be gone; and shutting the door sends everyone home. What is
remembered is in a saved game and comes back from it. Requires a built
engine, quiverscript and fteqcc, the staged id1 QuakeC sources and local
Quake PAK files.
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import ROOT, Server  # noqa: E402


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--basedir', type=Path, required=True, help='a directory with Quake PAK files, or one with an id1 folder')
    p.add_argument('--quiverscript', type=Path, required=True)
    p.add_argument('--qcc', type=Path, required=True)
    p.add_argument('--qc-source', type=Path, required=True)
    p.add_argument('--character-tool', type=Path, required=True, help='quivercharacter, which builds the people of the flat from their parts')
    a = p.parse_args()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-dialogue-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    built = subprocess.run([sys.executable, str(ROOT / 'Tools/build_script_package.py'), str(a.quiverscript.resolve()), str(a.qcc.resolve()),
                            str(ROOT / 'Misc/scripts/beloved.qs'), str(a.qc_source.resolve()), str(work / 'quiver_beloved'), str(work / 'stamp'),
                            str(ROOT / 'Misc/beloved'), str(a.character_tool.resolve())], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if built.returncode:
        raise RuntimeError('the package did not build:\n' + built.stdout[-3000:])
    server = Server(a.binary.resolve(), work, 'quiver_beloved')

    def story(name):
        found = re.search(rf'{name} is (-?[\d.e+]+)', server.command(f'story {name}', rf'{name} is .*'))
        if not found:
            raise RuntimeError(f'the game did not say what {name} is:\n' + server.text()[-1500:])
        return float(found.group(1))

    def talk(line):
        """What is on show after a command: who speaks and what, the replies, or None when nobody is talking."""
        mark = server.mark()
        server.command(line, r'Dialogue: .*')
        time.sleep(0.15)
        text = server.text(mark)
        if 'nobody is talking' in text:
            return None
        found = re.search(r'Dialogue: (.*?)( \(wrong\))?: (.*)', text)
        if not found:
            raise RuntimeError(f'did not understand what {line!r} showed:\n{text}')
        return dict(who=found.group(1), wrong=bool(found.group(2)), says=found.group(3), replies=re.findall(r'^  \d+\. (.*)$', text, re.M))

    def through(shown, choose=()):
        """Goes on through a talk to its end, giving the replies named as they come up; everything said on the way."""
        said, choose = [], list(choose)
        for _ in range(60):
            if shown is None:
                return said
            said.append(shown)
            if shown['replies']:
                if not choose:
                    raise RuntimeError(f'nothing left to answer {shown["replies"]} with')
                wanted = choose.pop(0)
                index = next((i for i, reply in enumerate(shown['replies']) if wanted in reply), None)
                if index is None:
                    raise RuntimeError(f'no reply with {wanted!r} among {shown["replies"]}')
                shown = talk(f'dialogue reply {index + 1}')
            else:
                shown = talk('dialogue next')
        raise RuntimeError('the talk did not end')

    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        mark = server.mark()
        server.command('map beloved', r'')
        # The level is up when its code has run: it begins with three arrivals counted.
        deadline = time.time() + 40
        while time.time() < deadline and not re.search(r"Couldn.t spawn server", server.text(mark)):
            time.sleep(0.25)
            if 'arrivals is 3' in server.command('story arrivals', r'arrivals is .*'):
                break
        time.sleep(0.5)
        if re.search(r"Couldn.t spawn server|no spawn function", server.text(mark)):
            raise RuntimeError('the map did not start as it should:\n' + server.text(mark)[-2000:])
        # Three people, each with a model and a file of things to say; and a door.
        people, door = {}, None
        for entity in range(1, 40):
            text = server.command(f'edict {entity}', r'EDICT|FREE|free|Bad edict')
            file = re.search(r'\nmessage\s+(\w+)', text)
            if 'beloved_person' in text and file:
                people[file.group(1)] = entity
                if not re.search(rf'\nmodel\s+characters/{file.group(1)}\.md5mesh', text) or not re.search(r'\nsolid\s+SOLID_SLIDEBOX', text):
                    raise RuntimeError(f'{file.group(1)} has no model or cannot be looked at:\n{text}')
            if 'bedroom_door' in text:
                door = entity
        if sorted(people) != ['corvin', 'wren', 'yours'] or door is None:
            raise RuntimeError(f'expected three people and a door, found {people} and {door}')
        if story('arrivals') != 3 or story('met_wren') != 0:
            raise RuntimeError('the game does not begin remembering what it should')

        # The physicist explains. It is remembered that she was met, and that she was asked about the marriage.
        # She is a character built from parts: the line she opens with has her wave and smile, and when the talk is
        # over she stands and breathes as she did before it.
        listed = server.command(f'character {people["wren"]}', r'poses and animations:.*')
        if 'Dr. Wren Halloran' not in listed or ' smile' not in listed or ' wave' not in listed or ' idle' not in listed:
            raise RuntimeError(f'she is not the character she should be:\n{listed}')
        shown = talk(f'dialogue wren start {people["wren"]}')
        posed = server.command(f'edict {people["wren"]}', r'EDICT')
        if not re.search(r'\nframe\s+6(\.0+)?\s', posed) or not re.search(r'\nskin\s+1(\.0+)?\s', posed):
            raise RuntimeError(f'her first line did not have her wave and smile:\n{posed}')
        said = through(shown, ['Married?', 'Can you close it?'])
        time.sleep(0.4)
        posed = server.command(f'edict {people["wren"]}', r'EDICT')
        frame = re.search(r'\nframe\s+(\d+)', posed)
        if not frame or not 13 <= int(frame.group(1)) <= 20 or re.search(r'\nskin\s', posed):
            raise RuntimeError(f'she did not go back to standing and breathing with a face at rest:\n{posed}')
        if said[0]['who'] != 'Dr. Wren Halloran' or 'Oh good' not in said[0]['says'] or said[0]['wrong']:
            raise RuntimeError(f'the first thing said is not hers: {said[0]}')
        if not any('3' in line['says'] and "We're at" in line['says'] for line in said):
            raise RuntimeError('the count is not in what she says: ' + str([line['says'] for line in said]))
        if story('met_wren') != 1 or story('trust_wren') != 1 or story('door_open') != 0:
            raise RuntimeError('talking to her was not remembered as it should be')
        # The knight. With both met, the game opens the door down the hall: the door is where it was not.
        before = server.command(f'edict {door}', r'EDICT')
        said = through(talk(f'dialogue corvin start {people["corvin"]}'), ["I'm sorry about your Quinn."])
        if said[0]['who'] != 'Ser Corvin' or story('love_corvin') != 2 or story('door_open') != 1:
            raise RuntimeError('talking to the knight was not remembered, or the door did not open')
        after = server.command(f'edict {door}', r'EDICT')
        if 'origin' in before or not re.search(r"\norigin\s+'\s*0\s+0\s+-136\s*'", after):
            raise RuntimeError(f'the door has not gone down into the floor:\n{after}')
        # She has something new to say now, and a reply that was not there before.
        shown = talk(f'dialogue wren start {people["wren"]}')
        said = through(shown, ["What's in the bedroom?"])
        if not any('Did you hear a door' in line['says'] for line in said):
            raise RuntimeError('she does not speak of the door: ' + str([line['says'] for line in said]))

        # What is behind the door. All it says is shown wrong. A kindness is counted.
        said = through(talk(f'dialogue yours start {people["yours"]}'), ['(Stay very still.)', 'You can stay.'])
        if not all(line['wrong'] and line['who'] == 'Yours' for line in said) or story('corruption') != 1 or story('met_yours') != 1:
            raise RuntimeError('what is behind the door did not speak as it should, or a kindness was not counted')
        # The next time, one of the replies is written as one thing and turns into another.
        shown = talk(f'dialogue yours start {people["yours"]}')
        while shown and not shown['replies']:
            shown = talk('dialogue next')
        if not shown or not any('Stop. Please. ~> Don\'t stop.' in reply for reply in shown['replies']):
            raise RuntimeError(f'no reply that turns into another: {shown}')
        through(shown, ['Stop. Please.'])
        if story('corruption') != 2:
            raise RuntimeError('the second kindness was not counted')
        # The knight is going: he speaks wrong, and no longer knows his name.
        said = through(talk(f'dialogue corvin start {people["corvin"]}'), ['Your name is Corvin.'])
        if not said[0]['wrong'] or 'I am sworn' not in said[0]['says']:
            raise RuntimeError(f'the knight speaks as he did before: {said[0]}')
        # A third kindness, and he is gone, and the count has fallen.
        counted = story('arrivals')
        through(talk(f'dialogue yours start {people["yours"]}'), ['Stay close to me.'])
        gone = server.command(f'edict {people["corvin"]}', r'EDICT|FREE|free')
        if story('corruption') != 3 or story('corvin_gone') != 1 or 'beloved_person' in gone or not story('arrivals') < counted:
            raise RuntimeError(f'the knight is still there, or the count did not fall:\n{gone}')
        shown = talk(f'dialogue corvin start {people["corvin"]}')
        through(shown)

        # What is remembered is in a saved game and comes back from it.
        mark = server.mark()
        server.command('save talked', r'Saving game|done|Not')
        time.sleep(0.5)
        saved = list(work.rglob('talked.sav'))
        if not saved or 'story.v "corruption" 3' not in saved[0].read_text(errors='replace'):
            raise RuntimeError('what is remembered is not in the saved game:\n' + server.text(mark)[-800:])
        server.command('story corruption 0', r'')
        server.command('story never_was 5', r'')
        server.command('load talked', r'Loading game|ERROR|Couldn')
        time.sleep(1.5)
        if story('corruption') != 3 or story('never_was') != 0 or story('love_corvin') != 2:
            raise RuntimeError('a loaded game does not remember what it was saved remembering')
        server.command('pause', r'')

        # She notices, and offers to shut the door. Asked to, she does: everyone goes home.
        said = through(talk(f'dialogue wren start {people["wren"]}'), ['Close it. Send everyone home.', "I'll remember."])
        if not any('The count went down' in line['says'] for line in said) or not any('generally' in line['says'] for line in said):
            raise RuntimeError('she did not say what she should at the end: ' + str([line['says'] for line in said]))
        if story('ending') != 1 or story('arrivals') != 0:
            raise RuntimeError('the door was not shut')
        left = [name for name, entity in people.items() if 'beloved_person' in server.command(f'edict {entity}', r'EDICT|FREE|free')]
        if left:
            raise RuntimeError(f'still in the flat after everyone went home: {left}')
        if talk('dialogue') is not None:
            raise RuntimeError('somebody is still talking')
        # A file that is not there, and a node that is not, begin nothing and say so.
        mark = server.mark()
        server.command('dialogue nobody', r'Dialogue: .*')
        server.command('dialogue wren nowhere', r'Dialogue: .*')
        text = server.text(mark)
        if 'no dialogue file' not in text or "no node called 'nowhere'" not in text:
            raise RuntimeError('a talk that cannot begin did not say why:\n' + text)
        print('PASS: three people in the flat; two met and the door opens; three kindnesses and the knight is gone; a saved game remembers; the door is shut and everyone goes home')
    finally:
        server.close()


if __name__ == '__main__':
    main()
