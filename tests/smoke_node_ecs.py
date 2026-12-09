#!/usr/bin/env python3
"""The node components in the server's ECS, on a dedicated server: no window,
no GPU.

A map with a node document (maps/<map>.nodes.json) and a QuiverScript game
(tests/node_components_test.qs): the loader gives each node's entity its
components, a script's systems match them by name and read their fields, a
script makes a thing of its own grabbable by giving it the components, the
grab finds what it may take hold of by an ECS query, and all of it is the
same after a saved game is loaded. Requires a built engine, quiverscript and
fteqcc, the staged id1 QuakeC sources and local Quake PAK files (the stub
ones will do).

  tests/smoke_node_ecs.py --binary build/vkquake --basedir ~/quake \\
      --quiverscript build/quiverscript --qcc build/fteqcc --qc-source build/id1-quakec
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
GAME = 'nodes_game'


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(('', 0))
        return probe.getsockname()[1]


class Server:
    """A dedicated server driven through its console, a line at a time."""

    def __init__(self, binary, work):
        self.lines = []
        self.lock = threading.Lock()
        (work / 'user').mkdir(exist_ok=True)
        unbuffered = [shutil.which('stdbuf'), '-oL', '-eL'] if shutil.which('stdbuf') else []
        self.process = subprocess.Popen(
            [*unbuffered, str(binary), '-dedicated', '1', '-basedir', str(work), '-userdir', str(work / 'user'), '-game', GAME,
             '-nosound', '-port', str(free_port())],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=work)
        threading.Thread(target=self._read, daemon=True).start()
        self.wait_for(r'Quake Initialized')
        time.sleep(3)  # the console is read once the host runs frames

    def _read(self):
        for raw in self.process.stdout:
            with self.lock:
                self.lines.append(raw.decode('utf-8', 'replace').rstrip('\n'))

    def text(self, start=0):
        with self.lock:
            return '\n'.join(self.lines[start:])

    def mark(self):
        with self.lock:
            return len(self.lines)

    def wait_for(self, pattern, start=0, timeout=60):
        deadline = time.time() + timeout
        while time.time() < deadline:
            found = re.search(pattern, self.text(start))
            if found:
                return found
            if self.process.poll() is not None:
                raise RuntimeError(f'server exited ({self.process.returncode}) waiting for {pattern!r}:\n{self.text()[-3000:]}')
            time.sleep(0.05)
        raise RuntimeError(f'timed out waiting for {pattern!r}:\n{self.text(start)[-3000:]}')

    def send(self, line):
        self.process.stdin.write((line + '\n').encode())
        self.process.stdin.flush()
        time.sleep(0.3)

    def command(self, line, done):
        start = self.mark()
        self.send(line)
        self.wait_for(done, start)
        time.sleep(0.1)
        return self.text(start)

    def close(self):
        if self.process.poll() is None:
            try:
                self.send('quit')
                self.process.wait(timeout=10)
            except (OSError, subprocess.TimeoutExpired):
                pass
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def fixture_map(path):
    """A plain level with a world script: the 32,768-marker level without its markers."""
    data = bytearray((ROOT / 'Misc/vq_pak/maps/ecs32768.bsp').read_bytes())
    offset, length = struct.unpack_from('<ii', data, 4)
    entities = bytes(data[offset:offset + length]).rstrip(b'\0')
    entities = entities.replace(b'"_quiver_ecs_stress" "32768"', b'')
    pos = entities.index(b'{') + 1
    entities = entities[:pos] + b'\n"_quiver_script" "scripts/node_components_test.qs"\n' + entities[pos:] + b'\0'
    struct.pack_into('<ii', data, 4, len(data), len(entities))
    data.extend(entities)
    path.write_bytes(data)


def transform(x, y, z):
    return {'type': 'Transform', 'origin': [x, y, z], 'angles': [0, 0, 0], 'scale': 1}


NODES = {'version': 2, 'nodes': [
    {'id': 1, 'name': 'door', 'parent': 0, 'components': [
        transform(0, 0, 64),
        {'type': 'Interactable', 'kind': 'grab', 'prompt': 'Open', 'strength': 1},
        {'type': 'PhysicsJoint', 'joint': 'revolute', 'axis': [0, 0, 1], 'anchor': [-24, 0, 0], 'limits': [-90, 90], 'enableLimit': True},
        {'type': 'Model', 'path': '', 'mins': [-24, -2, -32], 'maxs': [24, 2, 32]}]},
    {'id': 2, 'name': 'drawer', 'parent': 0, 'components': [
        transform(256, 0, 64),
        {'type': 'Interactable', 'kind': 'use', 'prompt': 'Pull', 'strength': 1},
        {'type': 'PhysicsJoint', 'joint': 'prismatic', 'axis': [0, 2, 0], 'limits': [0, 24], 'enableLimit': True},
        {'type': 'Model', 'path': '', 'mins': [-16, -16, -8], 'maxs': [16, 16, 8]}]},
    {'id': 3, 'name': 'gear', 'parent': 0, 'components': [
        transform(-256, 0, 64),
        {'type': 'PhysicsJoint', 'joint': 'revolute', 'axis': [1, 0, 0]}]},
    {'id': 4, 'name': 'marker', 'parent': 0, 'components': [transform(-512, 0, 64)]},
]}


def declared(text):
    return {m.group(1): (m.group(2), int(m.group(3))) for m in re.finditer(r'ECS component (\w+): fields="(\w*)" words=\d+ entities=(\d+)', text)}


def systems(text):
    return {m.group(1): int(m.group(2)) for m in re.finditer(r'ECS system (\w+):.* entities=(\d+) ticks', text)}


def edict_fields(text):
    fields = {}
    for line in text.splitlines():
        parts = line.split(None, 1)
        if len(parts) == 2 and re.fullmatch(r'[a-z_]+', parts[0]):
            fields[parts[0]] = parts[1].strip()
    return fields


PROBES = {  # an eye 60 units in front of each, looking at it (yaw 90: along +y)
    'door': ('0 -60 64 0 90', 'revolute'),
    'drawer': ('256 -60 64 0 90', 'prismatic'),
    'crate': ('512 -60 64 0 90', 'prismatic'),
    'gear': ('-256 -60 64 0 90', None),
}


def probe(server):
    found = {}
    for name, (where, joint) in PROBES.items():
        text = server.command(f'grab_probe {where}', r'grab_probe: (entity \d+ joint \w+|nothing)')
        m = re.search(r'grab_probe: entity (\d+) joint (\w+)', text)
        check((m.group(2) if m else None) == joint, f'{name}: {text.strip()!r}, expected a {joint} joint')
        if m:
            found[name] = int(m.group(1))
    return found


def sample(server):
    text = server.command('ecs_components', r'ECS component NodeBody:.*')
    kinds = declared(text)
    text = server.command('ecs_systems', r'ECS system loose:.*')
    return kinds, systems(text)


def look(server, number):
    start = server.mark()
    server.send(f'edict {number}')
    server.command('echo edict-done', r'edict-done')
    return edict_fields(server.text(start))


def run(args, work):
    result = subprocess.run([str(args.quiverscript), 'build', '--script', str((ROOT / 'tests/node_components_test.qs').resolve()),
                             '--game-dir', str(work / GAME), '--qcc', str(args.qcc.resolve()), '--qc-source', str(args.qc_source.resolve())],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    check(result.returncode == 0, f'could not build the script:\n{result.stdout[-3000:]}')
    (work / GAME / 'maps').mkdir(exist_ok=True)
    fixture_map(work / GAME / 'maps/nodes.bsp')
    (work / GAME / 'maps/nodes.nodes.json').write_text(json.dumps(NODES))
    server = Server(args.binary, work)
    try:
        server.command('map nodes', r'NodeLoader: 4 nodes')
        time.sleep(1.5)
        kinds, ran = sample(server)
        expected = {'NodeTransform': ('vvf', 4), 'NodeInteractable': ('ssf', 3), 'NodeJoint': ('fvvffffff', 4), 'NodeModel': ('svv', 2),
                    'NodeGeometry': ('s', 0), 'NodeBody': ('ffvvvv', 3)}
        check(all(kinds.get(k) == v for k, v in expected.items()), f'node components: {kinds}')
        check(ran.get('jointed') == 3 and ran.get('loose') == 1, f'systems over node components: {ran}')
        grabbed = probe(server)
        door, drawer, crate = (look(server, grabbed[n]) for n in ('door', 'drawer', 'crate'))
        check(door.get('classname') == 'node_entity' and float(door['health']) == 10 and door.get('netname') == 'grab' and float(door['frags']) == 2,
              f'the door as the script saw it: {door}')
        check(float(drawer['health']) == 11 and drawer.get('netname') == 'use', f'the drawer as the script saw it: {drawer}')
        check(crate.get('classname') == 'script_crate' and float(crate['health']) == 11 and float(crate['frags']) == 2,
              f'the script\'s crate: {crate}')
        text = server.command(f'ecs_components {grabbed["door"]}', r'ECS entity %d: \d+ components' % grabbed['door'])
        check(re.search(r'NodeInteractable: "grab" "Open" 1', text) and re.search(r"NodeJoint: 0 '0 0 1' '-24 0 0' -90 90 1 0 0", text) and
              re.search(r"NodeTransform: '0 0 64' '0 0 0' 1", text), f'the door\'s components:\n{text}')
        text = server.command(f'ecs_components {grabbed["drawer"]}', r'ECS entity %d: \d+ components' % grabbed['drawer'])
        check(re.search(r"NodeBody: \d+ 1 '256 0 64' '0 1 0' '-16 -16 -8' '16 16 8'", text), f'the drawer\'s body:\n{text}')
        # A saved game: the components come back with their entities, and the bodies are made again from them.
        server.command('save nodes_smoke', r'done|Saving game|saved')
        time.sleep(0.5)
        save = (work / 'user' / GAME / 'nodes_smoke.sav')
        if not save.exists():
            save = next(work.rglob('nodes_smoke.sav'))
        lines = [l for l in save.read_text(errors='replace').splitlines() if l.startswith('ecs.c ')]
        check(sum(' NodeJoint ' in l for l in lines) == 4 and sum(' NodeInteractable ' in l for l in lines) == 3, f'saved component lines: {len(lines)}')
        server.command('load nodes_smoke', r'NodeLoader|loaded|Loading game|ECS')
        time.sleep(2)
        kinds_after, ran_after = sample(server)
        check(kinds_after == kinds, f'node components after a load: {kinds_after}, before {kinds}')
        # (A loaded game waits for its players before it runs a tick: grab_probe makes the bodies first, as a tick would.)
        check(set(ran_after) == {'jointed', 'loose'}, f'systems after a load: {ran_after}')
        check(probe(server) == grabbed, 'the grab finds other things after a load')
        text = server.command(f'ecs_components {grabbed["crate"]}', r'ECS entity %d: \d+ components' % grabbed['crate'])
        check(re.search(r"NodeBody: \d+ 1 '512 0 64' '1 0 0' '-16 -16 -16' '16 16 16'", text) and 'NodeInteractable: "grab" "" 0' in text,
              f'the crate after a load:\n{text}')
    finally:
        server.close()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--basedir', type=Path, required=True, help='a directory with Quake PAK files, or one with an id1 folder')
    p.add_argument('--quiverscript', type=Path, required=True)
    p.add_argument('--qcc', type=Path, required=True)
    p.add_argument('--qc-source', type=Path, required=True)
    a = p.parse_args()
    a.binary = a.binary.resolve()
    a.quiverscript = a.quiverscript.resolve()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAK files in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-node-ecs-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    run(a, work)
    print('PASS: node components given at spawn, matched by script systems and read by them, a script-made grabbable, '
          'the grab by ECS query, and all of it after a save and a load')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
