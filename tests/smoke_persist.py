#!/usr/bin/env python3
"""What QuiverScript keeps from one level into the next, on a dedicated server.

Builds tests/persist_test.qs into a game package with the prototype's level
and changes level in it: `persist` variables and the story's numbers are in
the next level what they were when the last was left, a variable that is not
`persist` is not, a level begun again begins as it was entered, a saved game
holds both what its variables are and what its level was entered with, and a
new game begins with nothing. Requires a built engine, quiverscript and
fteqcc, the staged id1 QuakeC sources and local Quake PAK files.

A dedicated server has no player in it, so a `persist component` going along
on a player is not covered here.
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
    a = p.parse_args()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-persist-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    built = subprocess.run([sys.executable, str(ROOT / 'Tools/build_script_package.py'), str(a.quiverscript.resolve()), str(a.qcc.resolve()),
                            str(ROOT / 'tests/persist_test.qs'), str(a.qc_source.resolve()), str(work / 'keep'), str(work / 'stamp'),
                            str(ROOT / 'Misc/beloved')], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if built.returncode:
        raise RuntimeError('the package did not build:\n' + built.stdout[-3000:])
    server = Server(a.binary.resolve(), work, 'keep')

    def story(name):
        found = re.search(rf'{name} is (-?[\d.e+]+)', server.command(f'story {name}', rf'{name} is .*'))
        if not found:
            raise RuntimeError(f'the game did not say what {name} is:\n' + server.text()[-1500:])
        return float(found.group(1))

    def level(command, visits, what):
        """Runs a command that begins a level, and waits until the level's code shows the count of visits expected of it."""
        server.command(command, r'')
        deadline = time.time() + 30
        while time.time() < deadline:
            time.sleep(0.25)
            if story('see_visits') == visits:
                time.sleep(0.3)
                return
        raise RuntimeError(f'{what}: the count of visits is {story("see_visits")}, not {visits}:\n' + server.text()[-2500:])

    def carried():
        text = server.command('carried', r'things were carried into this level')
        return [line.strip() for line in text.splitlines() if line.startswith('  ')], int(re.search(r'(\d+) things were carried', text).group(1))

    def expect(what, **numbers):
        for name, value in numbers.items():
            if story(name) != value:
                raise RuntimeError(f'{what}: {name} is {story(name)}, not {value}')

    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        # A new game: each variable is what it was declared as, and the level's start has counted a visit.
        level('map beloved', 11, 'a new game')
        expect('a new game', see_plain=4, see_word=1, see_spot=0, see_seen=0)
        if carried()[1] != 0:
            raise RuntimeError('a new game was entered with something')

        # Things happen in it.
        for line in ('story add_visits 5', 'story add_plain 5', 'story set_word 1', 'story set_spot 2', 'story mark 9'):
            server.command(line, r'')
        time.sleep(0.4)
        expect('after things happen', see_visits=16, see_plain=9, see_word=2, see_spot=642, see_seen=1)

        # The next level: what is persist is as it was left (and the start has counted another visit), the story is,
        # and what is not persist is as it was declared.
        level('changelevel beloved', 17, 'the next level')
        expect('the next level', see_plain=4, see_word=2, see_spot=642, see_seen=1, mark=9)
        lines, count = carried()
        for wanted in ('g f visits 16', 'g v spot 2 4 6', 'g f seen 1', r'g s word left*\sright and more', 'story.v "mark" 9'):
            if wanted not in lines:
                raise RuntimeError(f'{wanted!r} is not among what was carried: {lines}')
        if count != len(lines) or any(line.startswith('c ') for line in lines):
            raise RuntimeError(f'what was carried is not what was expected: {count} {lines}')

        # Begun again, the level begins as it was entered: nothing done in it since is kept.
        for line in ('story add_visits 100', 'story mark 20', 'story only_here 1'):
            server.command(line, r'')
        time.sleep(0.4)
        expect('before beginning again', see_visits=117, mark=20)
        level('restart', 17, 'the level begun again')
        expect('the level begun again', see_word=2, see_spot=642, mark=9, only_here=0)

        # A saved game holds what the variables are, also one that is not persist, and what the level was entered with.
        for line in ('story add_visits 3', 'story add_plain 2', 'story mark 30'):
            server.command(line, r'')
        time.sleep(0.4)
        expect('before saving', see_visits=20, see_plain=6)
        server.command('save kept', r'Saving game|done|Not')
        time.sleep(0.5)
        saved = list(work.rglob('kept.sav'))
        text = saved[0].read_text(errors='replace') if saved else ''
        for wanted in ('"visits" "20.000000"', '"plain" "6.000000"', '"word" "left*/right and more"', '"spot" "2.000000 4.000000 6.000000"',
                       'carry.l g f visits 16', r'carry.l g s word left*\sright and more', 'carry.l story.v "mark" 9'):
            if wanted not in text:
                raise RuntimeError(f'{wanted!r} is not in the saved game')
        level('map beloved', 11, 'a new game after the first')
        expect('a new game after the first', see_plain=4, see_word=1, see_spot=0, mark=0)
        if carried()[1] != 0:
            raise RuntimeError('a new game was entered with what an earlier one carried')
        # A loaded game waits for its player, and on a server with none it waits for ever: none of its code runs. What
        # it holds is seen in what the level after it begins with, and in what it is begun again as.
        server.command('load kept', r'Loading game|ERROR|Couldn')
        time.sleep(1.5)
        if 'g f visits 16' not in carried()[0]:
            raise RuntimeError('a loaded game does not know what its level was entered with')
        level('changelevel beloved', 21, 'the level after a loaded game')
        expect('the level after a loaded game', see_plain=4, see_word=2, see_spot=642, mark=30)
        if 'g f visits 20' not in carried()[0]:
            raise RuntimeError('the level after a loaded game was not entered with what the saved game held')
        server.command('load kept', r'Loading game|ERROR|Couldn')
        time.sleep(1.5)
        # (Plain `restart` after a load loads the saved game again; `noload` begins the level again instead.)
        level('restart noload', 17, 'a loaded game begun again')
        expect('a loaded game begun again', see_plain=4, see_word=2, see_spot=642, mark=9)

        # And twice over: what is carried is what the last level was left with, not the one before.
        server.command('story add_visits 1', r'')
        time.sleep(0.4)
        level('changelevel beloved', 19, 'a third level')
        if 'g f visits 18' not in carried()[0]:
            raise RuntimeError('what was carried into the third level is not what the second was left with')
        print('PASS: persist variables and the story go into the next level; others do not; a level begun again begins as it was entered; '
              'a saved game holds what it was entered with; a new game begins with nothing')
    finally:
        server.close()


if __name__ == '__main__':
    main()
