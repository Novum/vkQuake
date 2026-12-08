#!/usr/bin/env python3
"""Ragdolls on a dedicated server: no window, no GPU.

Builds tests/ragdoll_test.qs with QuiverScript and loads the 1,024-marker
level, where the script makes three soldiers. One is killed: the engine makes a
ragdoll of it without being asked, throws it away from what killed it, and it
comes to rest lying on the floor with its entity where its body is, its knees
and elbows hinges. Another is given a Ragdoll component while it lives, is
thrown, and is given back to its animation, standing, when the component is
taken away. The third dies where a floor of crates then comes up out of the
floor: the body at rest is woken and lifted by it, lies on it, goes down with it
without being thrown about, and falls when the crates are taken away.

It is run twice, as each server makes bodies: of rigid parts by Box3D
(sv_ragdoll_box3d 1, the default) and of the engine's own particles
(sv_ragdoll_box3d 0); --solver picks one. With Box3D, it is then turned off,
and the dead soldier's body is made again of particles where it lay. Requires a built engine,
quiverscript and fteqcc, the staged id1 QuakeC sources and local Quake PAK
files with the skeletal (.md5mesh) soldier in them.
"""
import argparse
from pathlib import Path
import re
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import ROOT, Server, build  # noqa: E402

STATS = re.compile(r'Ragdolls: (\d+) bodies, (\d+) moving last tick, (\d+) begun on this map; ([\d.]+) ms last tick, mean ([\d.]+) ms')
OWN_BODY = re.compile(r'Ragdoll (\d+): (resting|moving), (\d+) particles, (\d+) links, (\d+) hinges, (\d+) joints, middle (-?[\d.]+) (-?[\d.]+) (-?[\d.]+), reach ([\d.]+), '
                  r'worst link ([\d.]+), worst hinge ([\d.]+), fastest since last asked (\d+), went ([\d.]+) in the last tick and what it lies on ([\d.]+); (\d+) twist limits, its chest turned ([\d.]+) degrees')
BOX3D_BODY = re.compile(r'Ragdoll (\d+): Box3D, (resting|moving), (\d+) parts, (\d+) hinges, (\d+) other joints, (\d+) pairs apart, ([\d.]+) kg, (\d+) joints, '
                        r'root (-?[\d.]+) (-?[\d.]+) (-?[\d.]+), middle (-?[\d.]+) (-?[\d.]+) (-?[\d.]+), from (?:-?[\d.]+ ){3}to (?:-?[\d.]+ ?){3}, '
                        r'worst joint ([\d.]+) apart and ([\d.]+) degrees past its limit \(([^)]*)\), fastest since last asked (\d+), '
                        r'went ([\d.]+) in the last tick and what it lies on ([\d.]+)')

SOLVERS = {True: 'Box3D', False: 'the engine\'s own'}


def stats(server):
    found = STATS.search(server.command('ragdoll_stats', r'Ragdolls:.*'))
    if not found:
        raise RuntimeError('ragdoll_stats said nothing:\n' + server.text()[-1500:])
    return dict(bodies=int(found.group(1)), moving=int(found.group(2)), begun=int(found.group(3)), tick_ms=float(found.group(4)), mean_ms=float(found.group(5)))


def body(server, entity):
    """What ragdoll_stats says of an entity's body, as either solver has it: `worst` is how far its worst joint is out of place, in
    units, and `bent` how far its worst hinge is out, in units for the engine's own and in degrees past its limit for Box3D's."""
    text = server.command(f'ragdoll_stats {entity}', rf'Ragdoll {entity}:.*')
    found = BOX3D_BODY.search(text)
    if found:
        g = found.groups()
        return dict(box3d=True, resting=g[1] == 'resting', parts=int(g[2]), hinges=int(g[3]), balls=int(g[4]), apart=int(g[5]), mass=float(g[6]), joints=int(g[7]),
                    root=tuple(float(v) for v in g[8:11]), middle=tuple(float(v) for v in g[11:14]), worst=float(g[14]), bent=float(g[15]), bent_at=g[16],
                    fastest=float(g[17]), stepped=float(g[18]), carried=float(g[19]))
    found = OWN_BODY.search(text)
    if not found:
        return None
    keys = ('particles', 'links', 'hinges', 'joints')
    result = dict(zip(keys, (int(v) for v in found.groups()[2:6])))
    result.update(box3d=False, resting=found.group(2) == 'resting', middle=tuple(float(v) for v in found.groups()[6:9]), reach=float(found.group(10)), worst=float(found.group(11)),
                  bent=float(found.group(12)), fastest=float(found.group(13)), stepped=float(found.group(14)), carried=float(found.group(15)),
                  twists=int(found.group(16)), wrung=float(found.group(17)))
    return result


def field(text, name):
    found = re.search(rf"\n{name}\s+'?\s*(-?[\d.]+)(?:\s+(-?[\d.]+)\s+(-?[\d.]+))?", text)
    if not found:
        return None
    return tuple(float(v) for v in found.groups() if v is not None)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--binary', type=Path, required=True)
    p.add_argument('--basedir', type=Path, required=True, help='a directory with Quake PAK files, or one with an id1 folder')
    p.add_argument('--quiverscript', type=Path, required=True)
    p.add_argument('--qcc', type=Path, required=True)
    p.add_argument('--qc-source', type=Path, required=True)
    p.add_argument('--solver', choices=('box3d', 'own', 'both'), default='both', help='what makes the bodies: Box3D, the engine\'s own, or each in turn')
    a = p.parse_args()
    a.binary = a.binary.resolve()
    a.quiverscript = a.quiverscript.resolve()
    source = a.basedir.resolve()
    if (source / 'id1').is_dir():
        source /= 'id1'
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r'pak\d+\.pak', f.name.lower()))
    if not paks:
        p.error(f'no Quake PAKs in {source}')
    work = Path(tempfile.mkdtemp(prefix='quiver-ragdoll-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    build(a, work, ROOT / 'tests/ragdoll_test.qs', 'quiver_ragdoll')
    for box3d in {'box3d': (True,), 'own': (False,), 'both': (True, False)}[a.solver]:
        try:
            print(run(a, work, box3d))
        except RuntimeError as error:
            raise RuntimeError(f'({SOLVERS[box3d]}) {error}') from None


def run(a, work, box3d):
    solver = SOLVERS[box3d]
    server = Server(a.binary, work, 'quiver_ragdoll', ('+sv_ragdoll_box3d', '1' if box3d else '0', '+sv_box3d', '1'))
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command('map ecs1024', r'ECS stress: scripted local visuals active \(1024 markers\)')
        # One is killed and the other made a ragdoll alive: two bodies, which come to rest.
        deadline = time.time() + 20
        now = stats(server)
        while (now['begun'] < 3 or now['moving']) and time.time() < deadline:
            time.sleep(0.25)
            now = stats(server)
        soldiers = []
        for entity in range(1025, 1040):
            text = server.command(f'edict {entity}', r'EDICT|FREE|free|Bad edict')
            if 'army' in text:
                soldiers.append(entity)
        if len(soldiers) != 3:
            raise RuntimeError(f'expected three soldiers, found {soldiers}')
        victim, puppet, rider = soldiers
        # The script stands the one to be killed at the middle of the arena.
        stood = (0.0, 0.0)
        if now['begun'] != 3 or now['bodies'] != 3 or now['moving']:
            each = []
            for entity in soldiers:
                text = server.command(f'edict {entity}', r'EDICT|FREE|free|Bad edict')
                model, health = re.search(r'\nmodel\s+(\S+)', text), field(text, 'health')
                each.append((entity, model.group(1) if model else None, health, body(server, entity)))
            raise RuntimeError(f'three soldiers did not become three bodies at rest: {now}; {each}')
        dead, alive = body(server, victim), body(server, puppet)
        if not dead or not alive or not dead['resting'] or not alive['resting']:
            raise RuntimeError(f'bodies: {dead}, {alive}')
        if dead['box3d'] != box3d or alive['box3d'] != box3d:
            raise RuntimeError(f'the bodies were not made by {solver}: {dead}, {alive}')
        if box3d:
            # A soldier is 24 joints, with hinges for its knees and elbows, which its joints' names say they are,
            # and as heavy as a man; its joints are where they are to be and none is bent further than it bends.
            if dead['joints'] != 24 or dead['hinges'] != 4 or not 12 <= dead['parts'] <= 21 or not 50 <= dead['mass'] <= 100 or dead['worst'] > 1.0 or alive['worst'] > 1.0:
                raise RuntimeError(f'a soldier\'s body is not as expected: {dead}')
            if dead['bent'] > 10 or alive['bent'] > 10:
                raise RuntimeError(f'a joint is past its limit at rest: {dead}, {alive}')
        else:
            # A soldier is 24 joints, 21 of them simulated, with hinges for its knees and elbows, which its joints'
            # names say they are; its bones are as long as they were and no hinge is bent the wrong way.
            # Its chest turns only so far on its hips: the soldier's own skeleton, with a flame's joint hung on its spine
            # that carries some of the mesh, has that limit, and the body lies within it.
            if dead['twists'] != 1 or dead['wrung'] > 42:
                raise RuntimeError(f'the body\'s chest is not kept from turning on its hips: {dead}')
            if dead['joints'] != 24 or dead['particles'] != 21 or dead['links'] < 40 or dead['hinges'] != 4 or dead['worst'] > 1.0 or alive['worst'] > 1.0:
                raise RuntimeError(f'a soldier\'s body is not as expected: {dead}')
            if dead['bent'] > 0.5 or alive['bent'] > 0.5:
                raise RuntimeError(f'a hinge is out at rest: {dead}, {alive}')
        # It lies on the floor (z = 0), not in it, under it or standing: every part of it within a bone's thickness of the ground.
        # A body of rigid parts may lie on its side, as tall as it is across the shoulders, 16 units and the thickness of
        # its arm; one of particles lies flat.
        flat = 20 if box3d else 12
        text = server.command(f'edict {victim}', r'origin')
        origin, mins, maxs, health, movetype = (field(text, name) for name in ('origin', 'mins', 'maxs', 'health', 'movetype'))
        if not 1.5 <= dead['middle'][2] <= flat * 2 / 3 or not 1.5 <= origin[2] <= flat * 2 / 3:
            raise RuntimeError(f'the body is not lying on the floor: {dead}, origin {origin}')
        if origin[2] + mins[2] < -1 or maxs[2] - mins[2] > flat or maxs[0] - mins[0] < 12 and maxs[1] - mins[1] < 12:
            raise RuntimeError(f'the entity\'s box is not a lying body\'s: mins {mins}, maxs {maxs}')
        # The entity went with it, away from the marker that killed it, and nothing else moves it now.
        gone = ((origin[0] - stood[0]) ** 2 + (origin[1] - stood[1]) ** 2) ** 0.5
        if gone < 40 or health[0] > 0 or (movetype is not None and movetype[0] != 0 and 'MOVETYPE_NONE' not in text):
            raise RuntimeError(f'the entity did not go with its body: stood {stood}, lies {origin}, health {health}')
        # The third fell where it stood, and lies there at rest: flat, or with a knee left up, as one body in
        # a dozen that falls where it stands is. Standing, its top was at 40.
        def top(entity):
            text = server.command(f'edict {entity}', r'origin')
            return field(text, 'origin')[2] + field(text, 'maxs')[2], field(text, 'origin')
        height, fell = top(rider)
        if height > 20 or abs(fell[0] + 300) > 40 or abs(fell[1]) > 40 or not body(server, rider)['resting']:
            raise RuntimeError(f'the third soldier does not lie where it stood: top {height}, at {fell}')
        # Crates come up 96 units out of the floor under it: the body is woken and goes up on them, all of it.
        deadline = time.time() + 12
        highest = height
        while highest < 98 and time.time() < deadline:
            time.sleep(0.1)
            highest = max(highest, top(rider)[0])
        if highest < 98:
            raise RuntimeError(f'the body did not go up with what came up under it: its top got to {highest}')
        # It comes to rest up there, lying on them: its lowest part is on their tops and not in them.
        deadline = time.time() + 3
        lying = body(server, rider)
        while not lying['resting'] and time.time() < deadline:
            time.sleep(0.1)
            lying = body(server, rider)
        text = server.command(f'edict {rider}', r'origin')
        bottom = field(text, 'origin')[2] + field(text, 'mins')[2]
        if not lying['resting'] or bottom < 95.5 or lying['middle'][2] < 98 or lying['worst'] > 1.0:
            raise RuntimeError(f'the body does not lie on what came up under it: bottom {bottom}, {lying}')
        # A body at rest is where it was a tick ago: what draws it between the two ticks draws it still.
        time.sleep(0.2)
        lying = body(server, rider)
        if lying['stepped'] != 0:
            raise RuntimeError(f'a body at rest is not where it was the tick before: {lying}')
        # The crates go most of the way down again, 72 units at 150 a second, as fast as a lift goes. The body
        # goes down with them, all of it, the parts that lie on other parts as well as those on the crates: it is
        # not left in the air to fall after them, and no part of it moves to speak of against the rest.
        deadline = time.time() + 8
        tall = field(text, 'origin')[2] + field(text, 'maxs')[2] - bottom
        leapt = 0.0
        low = bottom
        fastest = 0.0
        strides = []
        while low > 26 and time.time() < deadline:
            text = server.command(f'edict {rider}', r'origin')
            low = field(text, 'origin')[2] + field(text, 'mins')[2]
            leapt = max(leapt, field(text, 'origin')[2] + field(text, 'maxs')[2] - low)
            riding = body(server, rider)
            fastest = max(fastest, riding['fastest'])
            strides.append((riding['stepped'], riding['carried']))
        time.sleep(0.5)
        text = server.command(f'edict {rider}', r'origin')
        low = field(text, 'origin')[2] + field(text, 'mins')[2]
        lying = body(server, rider)
        fastest = max(fastest, lying['fastest'])
        # The engine's own body is carried down without being given the crates' speed; Box3D's parts go at it.
        if not (23.5 <= low <= 26) or leapt > tall + 4 or lying['worst'] > 1.0 or fastest > (150 if box3d else 0) + 40:
            raise RuntimeError(f'the body did not go down with what it lay on: its bottom is at {low}, it lay {tall} tall and stood {leapt} at most, fastest {fastest}, {lying}')
        # On the way down the server keeps where the body was the tick before, for drawing it between the two as
        # the crates are drawn: each tick it has gone as far as they have, and no further.
        # Some of the ticks asked about were ones the crates went down in, and in each tick, whether they went
        # or had stopped, the body went as far as they did.
        if not any(lift > 1 for went, lift in strides) or any(abs(went - lift) > 0.25 + 0.1 * lift for went, lift in strides):
            raise RuntimeError(f'going down, the body was not a tick behind itself by as much as the crates went in that tick: {strides}')
        stride = max(went for went, lift in strides)
        # The crates are taken away, and what lay on them falls to the floor and rests there.
        deadline = time.time() + 12
        lying = body(server, rider)
        while (top(rider)[0] > 12 or not lying['resting']) and time.time() < deadline:
            time.sleep(0.25)
            lying = body(server, rider)
        if top(rider)[0] > 12 or not lying['resting'] or lying['worst'] > 1.0:
            raise RuntimeError(f'the body did not fall when what it lay on was taken away: top {top(rider)[0]}, {lying}')
        # The living one is given back to its animation when its component is taken away.
        deadline = time.time() + 15
        while body(server, puppet) and time.time() < deadline:
            time.sleep(0.5)
        last = stats(server)
        if body(server, puppet) or last['bodies'] != 2 or not body(server, victim):
            raise RuntimeError(f'the living soldier was not given back to its animation: {last}')
        # And stands again where its body lay, in the box it had: a soldier's is 56 tall, with its feet on the floor.
        text = server.command(f'edict {puppet}', r'origin')
        origin, mins, maxs = (field(text, name) for name in ('origin', 'mins', 'maxs'))
        if maxs[2] - mins[2] < 50 or abs(origin[2] + mins[2]) > 1.0 or 'MOVETYPE_STEP' not in text:
            raise RuntimeError(f'the living soldier does not stand as it did: origin {origin}, mins {mins}, maxs {maxs}')
        if box3d:
            # Box3D is turned off: the bodies it made are made again of particles where they lay, and the dead
            # soldier's is not thrown again as one that has just died.
            lay = body(server, victim)
            server.command('sv_box3d 0; ragdoll_stats', r'Ragdolls:.*')
            deadline = time.time() + 8
            again = body(server, victim)
            while (not again or again['box3d'] or not again['resting']) and time.time() < deadline:
                time.sleep(0.25)
                again = body(server, victim)
            if not again or again['box3d'] or not again['resting']:
                raise RuntimeError(f'with Box3D turned off, the dead soldier is not a body of particles at rest: {again}')
            moved = ((again['middle'][0] - lay['middle'][0]) ** 2 + (again['middle'][1] - lay['middle'][1]) ** 2) ** 0.5
            if moved > 32:
                raise RuntimeError(f'with Box3D turned off, the dead soldier\'s body went {moved:.0f} units from where it lay: {lay}, {again}')
    finally:
        server.close()
    made = f'{dead["parts"]} rigid parts of {dead["mass"]:.0f} kg' if box3d else f'{dead["particles"]} particles and {dead["links"]} links'
    return (f'PASS ({solver}): a killed soldier became a body of {made}, was thrown {gone:.0f} units and lies '
          f'{dead["middle"][2]:.1f} above the floor with its entity, {dead["hinges"]} hinges in it; a living one was a ragdoll while it had the component and stands again; '
          f'a body at rest went up to {highest:.0f} on crates that rose under it, lay on them, went down with them at 150 a second, {tall:.1f} tall lying and never more than {leapt:.1f} on the way, no part of it faster than {fastest:.0f} and {stride:.2f} units from where it was a tick before, and fell when they were taken; '
          f'{last["mean_ms"]:.3f} ms a tick')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
