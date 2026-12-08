#!/usr/bin/env python3
"""A map's quiver_character entities on a dedicated server: no window.

The map editor writes a model placed as a character as a point entity,
"quiver_character", with the keys of a static model. The game code of this
test (id1's) has no function of that name, so the engine spawns them itself.
Compiles a small room with four of them and reads the entities back from the
server's console:

- one turned a quarter turn at twice its size: it has the model, is solid, and
  its box is the model's, scaled and turned;
- one with "collision" "0": the same, and not solid;
- one whose model file is not there, and one with no model at all: each is
  left out, with a warning that says which, and the map still runs.

Requires a built engine, the map compiler and local Quake PAK files (the id1
progs.dat runs the map).
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import Server  # noqa: E402
from smoke_model_reload import level, md5mesh, md5anim, check  # noqa: E402

GAME = 'quiver_character_spawn'
MODEL = 'progs/person.md5mesh'

PEOPLE = '''{
"classname" "quiver_character"
"model" "progs/person.md5mesh"
"origin" "64 0 0"
"angles" "0 90 0"
"modelscale" "2"
"skin" "0"
"collision" "1"
"targetname" "first"
}
{
"classname" "quiver_character"
"model" "progs/person.md5mesh"
"origin" "160 96 0"
"angles" "0 0 0"
"modelscale" "1"
"skin" "0"
"collision" "0"
"targetname" "second"
}
{
"classname" "quiver_character"
"model" "progs/nobody.md5mesh"
"origin" "0 -96 0"
}
{
"classname" "quiver_character"
"origin" "0 -160 0"
}
'''


def edicts(text):
    """The entities the console listed: for each, its fields by name."""
    found = []
    for block in re.split(r'\nEDICT\s+\d+:\n', '\n' + text)[1:]:
        fields = {}
        for line in block.splitlines():
            match = re.match(r'(\w+)\s+(.*)', line.strip())
            if match:
                fields[match[1]] = match[2].strip()
        found.append(fields)
    return found


def vector(text):
    return tuple(float(v) for v in text.replace("'", ' ').split())


def near(got, wanted):
    return all(abs(g - w) < 0.01 for g, w in zip(got, wanted))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--basedir', type=Path, required=True, help='a directory with Quake PAK files, or one with an id1 folder')
    p.add_argument('--qbsp', type=Path, required=True, help='the map compiler the build makes, quiver-qbsp')
    a = p.parse_args()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-character-spawn-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    progs, maps = work / GAME / 'progs', work / GAME / 'maps'
    progs.mkdir(parents=True)
    maps.mkdir()
    # a box 32 deep, 16 wide and 32 high, standing on its origin
    joints = [('origin', -1, (0, 0, 0))]
    (progs / 'person.md5mesh').write_text(md5mesh(joints, [((-16, -8, 0), (16, 8, 32), 0)]))
    (progs / 'person.md5anim').write_text(md5anim(joints, 1))
    (maps / 'people.map').write_text(level() + PEOPLE)
    made = subprocess.run([str(a.qbsp.resolve()), str(maps / 'people.map'), str(maps / 'people.bsp')], capture_output=True, text=True)
    if made.returncode or not (maps / 'people.bsp').is_file():
        raise RuntimeError('the map did not compile:\n' + (made.stdout + made.stderr)[-2000:])

    server = Server(a.binary.resolve(), work, GAME)
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        mark = server.mark()
        server.command('developer 1', r'.*')
        server.command('map people', r'.*')
        listed, deadline = [], time.time() + 30
        while not any(e.get('classname') == 'worldspawn' for e in listed):
            check(time.time() < deadline, 'the map did not load:\n' + server.text()[-2000:])
            time.sleep(0.3)
            listed = edicts(server.command('edicts', r'Total: \d+ entities'))
        time.sleep(0.5)
        listed = edicts(server.command('edicts', r'Total: \d+ entities'))
        loading = server.text(mark)
        people = [e for e in listed if e.get('classname') == 'quiver_character']
        check(len(people) == 2, f'two of the four should have been spawned, and {len(people)} were:\n{loading[-1500:]}')
        first, second = sorted(people, key=lambda e: e.get('targetname', ''))
        check(first.get('targetname') == 'first' and second.get('targetname') == 'second', f'not the two that have models: {people}')
        for person in people:
            check(person.get('model') == MODEL and float(person.get('modelindex', 0)) >= 2, f'it has not the model: {person}')
            check('movetype' not in person, f'it should not move: {person}')
        # twice its size and a quarter turn: 32 deep by 16 wide becomes 32 wide by 64 deep, and 64 high
        check(first.get('solid') == 'SOLID_BBOX', f'the first should be solid, as a box: {first}')
        mins, maxs = vector(first['mins']), vector(first['maxs'])
        check(near(mins, (-16, -32, 0)) and near(maxs, (16, 32, 64)), f'the first one\'s box should be -16 -32 0 to 16 32 64, and is {mins} {maxs}')
        check(abs(float(first.get('scale', 0)) - 2) < 1e-6, f'the first is drawn at twice its size: {first}')
        check(vector(first['absmin'])[0] < 64 < vector(first['absmax'])[0], f'it is not linked into the world where it stands: {first}')
        # as it is, and nothing collides with it
        check('solid' not in second, f'the second should not be solid: {second}')
        mins, maxs = vector(second['mins']), vector(second['maxs'])
        check(near(mins, (-16, -8, 0)) and near(maxs, (16, 8, 32)), f'the second one\'s box should be the model\'s, and is {mins} {maxs}')
        check(abs(float(second.get('scale', 1)) - 1) < 1e-6, f'the second is drawn at its own size: {second}')
        # the two that could not be made say why, and nothing else was refused
        check(re.search(r'quiver_character at 0 -96 0: progs/nobody\.md5mesh is not a model that can be one', loading),
              'no warning for the model that is not there:\n' + loading[-1500:])
        check(re.search(r'quiver_character at 0 -160 0: it has no model', loading), 'no warning for the one with no model:\n' + loading[-1500:])
        check('No spawn function' not in loading, 'the engine should spawn them itself:\n' + loading[-1500:])
        for key in ('modelscale', 'collision'):
            check(f'"{key}" is not a field' not in loading, f'{key} was taken for a field the game has not:\n' + loading[-1500:])
    finally:
        server.close()
    print('PASS: a map\'s characters are spawned by the engine as entities with their models, scaled and turned boxes and collision as set; '
          'one with a model that is not there, and one with none, are left out with a warning')


if __name__ == '__main__':
    main()
