#!/usr/bin/env python3
"""Script systems on a dedicated server: no window, no GPU.

Builds game packages with QuiverScript, runs each on the 1,024-marker level
and reads the results back from the server console. Requires a built
engine, quiverscript and fteqcc, the staged id1 QuakeC sources and local
Quake PAK files.
"""
import argparse
import math
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]


def free_port():
    """A UDP port nothing is listening on, so that the test server never
    contends with a game that is already running."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(('', 0))
        return probe.getsockname()[1]


class Server:
    """A dedicated server driven through its console."""

    def __init__(self, binary, work, game, extra=()):
        self.lines = []
        self.lock = threading.Lock()
        (work / f'user_{game}').mkdir(exist_ok=True)
        # The server's output is block-buffered when it is not a terminal;
        # stdbuf, where there is one, makes each line arrive as it is printed.
        unbuffered = [shutil.which('stdbuf'), '-oL', '-eL'] if shutil.which('stdbuf') else []
        self.process = subprocess.Popen(
            [*unbuffered, str(binary), '-dedicated', '1', '-basedir', str(work), '-userdir', str(work / f'user_{game}'), '-game', game,
             '-ecs-ripple-headless', '-nosound', '-port', str(free_port()), *extra],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=work)
        threading.Thread(target=self._read, daemon=True).start()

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

    def wait_for(self, pattern, start=0, timeout=40):
        deadline = time.time() + timeout
        while time.time() < deadline:
            found = re.search(pattern, self.text(start))
            if found:
                return found
            if self.process.poll() is not None:
                raise RuntimeError(f'server exited ({self.process.returncode}) waiting for {pattern!r}:\n{self.text()[-3000:]}')
            time.sleep(0.05)
        raise RuntimeError(f'timed out waiting for {pattern!r}:\n{self.text(start)[-3000:]}')

    def command(self, line, done):
        """Send one console line and return the output up to a pattern."""
        start = self.mark()
        self.process.stdin.write((line + '\n').encode())
        self.process.stdin.flush()
        self.wait_for(done, start)
        time.sleep(0.1)
        return self.text(start)

    def close(self):
        if self.process.poll() is None:
            try:
                self.process.stdin.write(b'quit\n')
                self.process.stdin.flush()
                self.process.wait(timeout=10)
            except (OSError, subprocess.TimeoutExpired):
                pass
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()


def edicts(text):
    """The fields of each entity an "edict" command printed."""
    found = {}
    for block in re.split(r'\nEDICT\s+', '\n' + text)[1:]:
        number = int(block.split(':', 1)[0])
        fields = {}
        for line in block.splitlines()[1:]:
            parts = line.split(None, 1)
            if len(parts) == 2 and re.fullmatch(r'[a-z_]+', parts[0]):
                fields[parts[0]] = parts[1].strip()
            elif not line.strip():
                break
        found[number] = fields
    return found


def vector(text):
    return tuple(float(v) for v in text.strip("'").split())


def systems(text):
    found = {}
    for line in text.splitlines():
        m = re.match(r'ECS system (\w+):(.*) state=(\w+) entities=(\d+) ticks=(\d+) mean_ms=([\d.]+)', line)
        if m:
            found[m.group(1)] = dict(query=m.group(2).strip(), state=m.group(3), entities=int(m.group(4)), ticks=int(m.group(5)), mean_ms=float(m.group(6)))
    return found


def start(args, work, game, count=1024, sample_extra=''):
    (work / game / 'sample.cfg').write_text('ecs_stress_stats\necs_systems\n' + ''.join(f'edict {n}\n' for n in MARKERS) + sample_extra + 'echo sample-done\n')
    server = Server(args.binary, work, game)
    try:
        return load(server, count)
    except BaseException:
        server.close()
        raise


def load(server, count):
    server.wait_for(r'Quake Initialized')
    # The console is read once the host runs frames; setting a variable prints nothing to wait for.
    time.sleep(3)
    server.process.stdin.write(f'max_edicts {count + 1000}\n'.encode())
    server.process.stdin.flush()
    time.sleep(1)
    server.command(f'map ecs{count}', r'ECS stress: scripted local visuals active \(%d markers\)' % count)
    return server


def build(args, work, script, game):
    result = subprocess.run([str(args.quiverscript), 'build', '--script', str(script.resolve()), '--game-dir', str(work / game),
                             '--qcc', str(args.qcc.resolve()), '--qc-source', str(args.qc_source.resolve())],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode:
        raise RuntimeError(f'could not build {script}:\n{result.stdout[-3000:]}')


MARKERS = range(200, 232)  # entity numbers that are markers on the 1,024 level


def sample(server):
    # One file, so that everything is read in the same server frame: a
    # console line is short, and lines sent apart would straddle ticks.
    text = server.command('exec sample.cfg', r'sample-done')
    stress = re.search(r'ECS stress: active=(\d+) entities=(\d+) ticks=(\d+) updates=(\d+) failures=(\d+)', text)
    ripple = re.search(r'ECS ripple: visuals=(\d+) script_mean_ms=([\d.]+) time=([-\d.]+)', text)
    if not stress or not ripple:
        raise RuntimeError(f"no stress statistics:\n{text[:1500]}")
    markers = {n: f for n, f in edicts(text).items() if f.get('classname') == 'quiver_ecs_stress'}
    if len(markers) != len(MARKERS):
        raise RuntimeError(f'expected {len(MARKERS)} markers, found {len(markers)}')
    return dict(active=int(stress.group(1)), entities=int(stress.group(2)), ticks=int(stress.group(3)), failures=int(stress.group(5)),
                script_mean_ms=float(ripple.group(2)), time=float(ripple.group(3)), systems=systems(text), markers=markers, text=text)


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


LEGACY = '''
void quiver_ripple_tick(entity target, float tick_time) {
    vector position = target.origin;
    float radius = sqrt(position_x * position_x + position_y * position_y);
    position_z = 160.0 + 24.0 * sin(tick_time * 2.0943951023931953 - radius * 0.02454369260617026);
    setorigin(target, position);
}
'''


def ripple(args, work, legacy=False):
    """The packaged demo: one system moves every marker in a wave. Game code
    from before systems, with only the old callback, is run the same way."""
    game, name = ('legacy', 'quiver_ripple_tick') if legacy else ('ripple', 'ripple')
    script = ROOT / 'Misc/scripts/ecs_ripple.qs'
    if legacy:
        script = work / 'legacy.qs'
        script.write_text(LEGACY)
    build(args, work, script, game)
    server = start(args, work, game)
    try:
        time.sleep(1.0)
        first = sample(server)
        time.sleep(0.6)
        second = sample(server)
        for s in (first, second):
            check(s['active'] == 1 and s['entities'] == 1024 and not s['failures'], f'stress workload: {s["text"][:300]}')
            system = s['systems'].get(name)
            check(system and system['state'] == 'running' and system['entities'] == 1024 and system['query'] == 'with RippleMarker', f'ripple system: {s["systems"]}')
            for number, fields in s['markers'].items():
                x, y, z = vector(fields['origin'])
                expected = 160 + 24 * math.sin(s['time'] * 2 * math.pi / 3 - math.hypot(x, y) * 2 * math.pi / 256)
                check(abs(expected - z) <= 0.06, f'marker {number} at time {s["time"]}: z {z}, expected {expected:.3f}')
        check(second['time'] > first['time'] and second['systems'][name]['ticks'] > first['systems'][name]['ticks'], 'time did not advance')
        moved = sum(vector(first['markers'][n]['origin'])[2] != vector(second['markers'][n]['origin'])[2] for n in first['markers'])
        check(moved > len(MARKERS) // 2, f'only {moved} markers moved between samples')
        # One tick of the system for each tick of the stress workload.
        check(abs(second['systems'][name]['ticks'] - second['ticks']) <= 1, 'system ticks do not follow physics ticks')
        return second['script_mean_ms']
    finally:
        server.close()


def semantics(args, work):
    """Order, refusal, waiting, parameters and the call's registers."""
    build(args, work, ROOT / 'tests/ecs_systems_test.qs', 'semantics')
    server = start(args, work, 'semantics')
    try:
        time.sleep(0.8)
        s = sample(server)
        check(not s['failures'], 'stress failures')
        systems_now = s['systems']
        check(list(systems_now) == ['counter', 'refused', 'waiting', 'follower'], f'systems are not in the order registered: {list(systems_now)}')
        check(systems_now['counter']['state'] == 'running' and systems_now['counter']['entities'] == 1024, f'counter: {systems_now["counter"]}')
        check(systems_now['refused']['state'] == 'running' and systems_now['refused']['entities'] == 0 and
              systems_now['refused']['query'] == 'with RippleMarker without StressMarker', f'refused: {systems_now["refused"]}')
        check(systems_now['waiting']['state'] == 'waiting' and systems_now['waiting']['ticks'] == 0 and
              systems_now['waiting']['query'] == 'with RippleMarker, NoSuchComponent', f'waiting: {systems_now["waiting"]}')
        check(systems_now['follower']['state'] == 'running' and systems_now['follower']['entities'] == 1024 and
              systems_now['follower']['query'] == 'with StressMarker, RippleMarker', f'follower: {systems_now["follower"]}')
        ticks = systems_now['counter']['ticks']
        check(ticks > 5 and systems_now['follower']['ticks'] == ticks and systems_now['refused']['ticks'] == ticks, f'tick counts: {systems_now}')
        for number, fields in s['markers'].items():
            health = float(fields.get('health', 0))
            check(health == ticks, f'marker {number}: counted {health} calls in {ticks} ticks')
            check(float(fields.get('armortype', 0)) == health, f'marker {number}: the later system did not see this tick\'s count')
            check(float(fields.get('ammo_shells', 0)) == 2 * ticks, f'marker {number}: follower ran {fields.get("ammo_shells")}')
            check(float(fields.get('max_health', 0)) == 1, f'marker {number}: self, other or time was not set for the call')
            check(abs(float(fields.get('frags', 0)) - s['time']) < 0.06, f'marker {number}: given time {fields.get("frags")}, tick time {s["time"]}')
            check('armorvalue' not in fields, f'marker {number}: a system that should not run did')
        # The world and the other entities are no system's.
        others = edicts(server.command('edict 0;edict 1;echo others-done', r'others-done'))
        for number, fields in others.items():
            check('health' not in fields or fields.get('classname') == 'player', f'entity {number} was given to a system: {fields}')
    finally:
        server.close()


def components_of(text):
    """What "ecs_components <entity>" printed: {entity: {component: values}}."""
    found = {}
    for m in re.finditer(r'ECS entity (\d+) (\w+):(.*)', text):
        found.setdefault(int(m.group(1)), {})[m.group(2)] = m.group(3).strip()
    return found


def declared(text):
    return {m.group(1): (m.group(2), int(m.group(3)), int(m.group(4)))
            for m in re.finditer(r'ECS component (\w+): fields="(\w*)" words=(\d+) entities=(\d+)', text)}


def components(args, work):
    """Components a script declares: their data, queries over them, entities
    spawned and removed inside a system, and a saved game."""
    build(args, work, ROOT / 'tests/ecs_components_test.qs', 'components')
    extra = 'ecs_components\n' + ''.join(f'ecs_components {n}\n' for n in MARKERS)
    (work / 'components').mkdir(exist_ok=True)
    server = start(args, work, 'components', sample_extra=extra)
    try:
        time.sleep(1.2)
        s = sample(server)
        check(not s['failures'], 'stress failures')
        ticks = s['systems']['spin']['ticks']
        check(ticks > 15, f'only {ticks} ticks')
        kinds = declared(s['text'])
        check(kinds.get('Spin') == ('fvefv', 9, 1024) and kinds.get('Tag') == ('', 0, 0) and kinds.get('Keep', ('', 0, 0))[:2] == ('', 0) and
              kinds.get('Seed') == ('f', 1, 4), f'declared components: {kinds}')
        check('ECS component RippleMarker: engine entities=1024' in s['text'], 'the engine\'s components are not listed')
        check(s['systems']['setup']['entities'] == 0 and s['systems']['setup']['query'] == 'with RippleMarker without Spin', f'setup: {s["systems"]["setup"]}')
        check(s['systems']['spin']['entities'] == 1024 and s['systems']['tagged']['entities'] == 0 and s['systems']['untagged']['entities'] == 1024, f'systems: {s["systems"]}')
        check(s['systems']['grow']['entities'] == 4 and s['systems']['census']['entities'] == 4, f'seedlings: {s["systems"]}')
        per_entity = components_of(s['text'])
        east = west = 0
        for number, fields in s['markers'].items():
            x = vector(fields['origin'])[0]
            check(float(fields['health']) == 10 + ticks, f'marker {number}: {fields["health"]} turns after {ticks} ticks')
            check(float(fields['frags']) == 1100, f'marker {number}: ecs_has and a new component\'s zero: {fields["frags"]}')
            check(float(fields.get('max_health', 0)) == 1, f'marker {number}: an entity field did not hold the entity')
            # Tagged for its first ten ticks if it is east of the middle, and never if west.
            check(float(fields.get('armorvalue', 0)) == (10 if x > 0 else 0), f'marker {number} at x={x}: tagged {fields.get("armorvalue")} ticks')
            check(float(fields.get('armortype', 0)) == (ticks - 10 if x > 0 else ticks), f'marker {number} at x={x}: untagged {fields.get("armortype")} of {ticks} ticks')
            check(float(fields.get('ammo_shells', 0)) == 4 and float(fields.get('ammo_nails', 0)) == 4, f'marker {number}: seedlings {fields.get("ammo_shells")}, eldest {fields.get("ammo_nails")}')
            mine = per_entity.get(number, {})
            check(set(mine) == ({'Spin'} if x > 0 else {'Spin', 'Keep'}), f'marker {number} at x={x} has {sorted(mine)}')
            check(vector(fields.get('view_ofs', "'0 0 0'")) == (4, 5, 6), f'marker {number}: a vector field read back as {fields.get("view_ofs")}')
            m = re.fullmatch(r"([\d.]+) '([-\d.e+]+) ([-\d.e+]+) ([-\d.e+]+)' entity (\d+) (\d) '4 5 6'", mine['Spin'])
            check(m, f'marker {number}: Spin printed as {mine["Spin"]!r}')
            check(float(m.group(1)) == 10 + ticks and float(m.group(2)) == 1 and float(m.group(3)) == 2 - 0.5 * ticks, f'marker {number}: Spin {mine["Spin"]}')
            check(abs(float(m.group(4)) - s['time']) < 1e-3 and int(m.group(5)) == number and int(m.group(6)) == (1 if x > 0 else 0), f'marker {number}: Spin {mine["Spin"]}')
            east += x > 0
            west += x < 0
        check(east and west, 'the sampled markers are all on one side')
        check(kinds['Keep'][2] == 512, f'Keep is on {kinds["Keep"][2]} markers')

        # A saved game carries the components: after loading, every entity has
        # what it had, to the last digit. (A dedicated server stays paused
        # after a load, so nothing has moved on.)
        (work / 'components' / 'save.cfg').write_text((work / 'components' / 'sample.cfg').read_text().replace('echo sample-done', 'save ecs_smoke\necho save-done'))
        before = server.command('exec save.cfg', r'save-done')
        time.sleep(1.0)
        server.command('load ecs_smoke', r'ECS stress: scripted local visuals active')
        time.sleep(0.3)
        after = sample(server)
        check(declared(after['text']) == declared(before), f'components after a load: {declared(after["text"])}, saved with {declared(before)}')
        saved, loaded = components_of(before), components_of(after['text'])
        check(len(saved) == len(MARKERS) and loaded == saved, 'component data changed across a save and a load')
        save_file = (work / 'components' / 'ecs_smoke.sav').read_text(errors='replace')
        check(save_file.count('\necs.c ') == 1024 + 512 + 4, f'{save_file.count(chr(10) + "ecs.c ")} component lines in the saved game')
        return ticks
    finally:
        server.close()


def misuse(args, work):
    """A field of a component the entity does not have is an error that names
    both, and the world cannot be given a component."""
    cases = (('absent', 'system poke(entity e) with RippleMarker { e->Absent.value = 1; }', r'ecs_set: entity (\d+) has no Absent component'),
             ('worldly', 'system poke(entity e) with RippleMarker { ecs_add(world, Absent); }', r'ecs_add: the (world) has no components'))
    for game, system, error in cases:
        script = work / f'{game}.qs'
        script.write_text('component Absent { float value; }\n' + system + '\n')
        build(args, work, script, game)
        server = Server(args.binary, work, game)
        try:
            server.wait_for(r'Quake Initialized')
            time.sleep(3)
            server.process.stdin.write(b'max_edicts 2024\n')
            server.process.stdin.flush()
            time.sleep(1)
            start_mark = server.mark()
            server.process.stdin.write(b'map ecs1024\n')
            server.process.stdin.flush()
            found = server.wait_for(error, start_mark)
            check(found.group(1) != '0', 'the error does not name the entity')
        finally:
            server.close()


def main():
    p = argparse.ArgumentParser(description=__doc__)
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
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-ecs-systems-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    mean = ripple(a, work)
    ripple(a, work, legacy=True)
    semantics(a, work)
    ticks = components(a, work)
    misuse(a, work)
    print(f'PASS: ripple system on 1,024 markers ({mean:.4f} ms per tick), the old callback as a system, order, refusal, waiting and call registers; '
          f'script components over {ticks} ticks, entities spawned and removed in a system, save and load, misuse')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
