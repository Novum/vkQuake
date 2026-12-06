#!/usr/bin/env python3
"""The navigation showcase on a dedicated server: no window, no GPU.

Builds the chase game code with QuiverScript, loads the ecschase level with
its 8,192 markers, and reads the navigation system's own figures back from
the console: every marker becomes an agent, all of them come to stand on a
floor, none is left without a route, some arrive and the rest come to wait
behind them, none of them ends up standing in another, and each has a box
of its own size. Requires a built
engine, quiverscript and fteqcc, the staged id1 QuakeC sources and local
Quake PAK files.
"""
import argparse
from pathlib import Path
import re
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from smoke_ecs_systems import ROOT, Server, build  # noqa: E402

AGENTS = 8192
STATS = re.compile(r'Navigation: (\d+) agents last tick \((\d+) moving, (\d+) waiting, (\d+) arrived, (\d+) without a route, (\d+) off the floors\) '
                   r'in ([\d.]+) ms; mean ([\d.]+) ms over (\d+) ticks')
CROWD = re.compile(r'Navigation: the crowd changed the step of (\d+) agents last tick, in ([\d.]+) ms of that; the deepest any stood in another was ([\d.]+)')
BUILT = re.compile(r'Navigation: (\d+) triangles \((\d+) of faces, (\d+) of static models\) made (\d+) polygons on (\d+) tiles in ([\d.]+) ms')


def stats(server):
    text = server.command('nav_stats', r'Navigation: the crowd changed|Navigation: no floors')
    found, crowd = STATS.search(text), CROWD.search(text)
    if not found or not crowd:
        raise RuntimeError('nav_stats reported no agents:\n' + server.text()[-2000:])
    keys = ('agents', 'moving', 'waiting', 'arrived', 'no_route', 'off_mesh')
    result = dict(zip(keys, (int(v) for v in found.groups()[:6])))
    result.update(tick_ms=float(found.group(7)), mean_ms=float(found.group(8)), ticks=int(found.group(9)))
    result.update(aside=int(crowd.group(1)), crowd_ms=float(crowd.group(2)), overlap=float(crowd.group(3)))
    return result


def main():
    p = argparse.ArgumentParser()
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
    work = Path(tempfile.mkdtemp(prefix='quiver-ecs-chase-'))
    (work / 'id1').mkdir()
    for pak in paks:
        (work / 'id1' / pak.name.lower()).symlink_to(pak)
    build(a, work, ROOT / 'Misc/scripts/ecs_chase.qs', 'quiver_chase')
    server = Server(a.binary, work, 'quiver_chase')
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command(f'max_edicts {AGENTS + 1000}', r'max_edicts')
        # Four times the clock, so that the crowd crosses the hall while the test waits.
        server.command('host_timescale 4', r'host_timescale|^$')
        start = server.mark()
        server.command('map ecschase', r'ECS stress: scripted local visuals active \(%d markers\)' % AGENTS)
        built = BUILT.search(server.wait_for(r'Navigation: \d+ triangles.*', start, timeout=30).group(0))
        if not built:
            raise RuntimeError('the floors were not built:\n' + server.text(start)[-2000:])
        triangles, faces, statics, polygons, tiles, build_ms = (float(v) for v in built.groups())
        if faces != triangles or statics or polygons < 40 or polygons > 4000 or tiles < 100:
            raise RuntimeError(f'unexpected floors: {built.group(0)}')
        # Markers put down inside pillars, walls or the deck's sides are put
        # down again by the game code until every one stands on a floor.
        deadline = time.time() + 20
        first = stats(server)
        while first['off_mesh'] and time.time() < deadline:
            time.sleep(0.2)
            first = stats(server)
        if first['agents'] != AGENTS or first['off_mesh'] or first['no_route']:
            raise RuntimeError(f'not every marker became an agent on a floor with a route: {first}')
        # They walk. The corner they are sent to has room for few: those
        # arrive, and the rest close up behind them and wait. Markers are
        # put down at random, many of them in each other, and the crowd
        # takes that out: in the end none stands further in another than
        # the narrowest is wide (16), which a heap of 8,192 on one spot,
        # some of them 64 wide, would by several times that.
        deadline = time.time() + 90
        last, turned = first, first['aside']
        while time.time() < deadline:
            time.sleep(1)
            last = stats(server)
            turned = max(turned, last['aside'])
            if last['agents'] != AGENTS or last['off_mesh'] or last['no_route']:
                raise RuntimeError(f'agents were lost on the way: {last}')
            if last['arrived'] >= 3 and last['arrived'] + last['waiting'] >= AGENTS * 9 // 10 and last['overlap'] < 16:
                break
        if last['arrived'] < 3 or last['arrived'] + last['waiting'] < AGENTS * 9 // 10 or last['arrived'] + last['waiting'] + last['moving'] != AGENTS:
            raise RuntimeError(f'the agents did not gather at the corner: first {first}, last {last}')
        if last['overlap'] >= 16 or not turned:
            raise RuntimeError(f'the agents did not keep out of each other: {turned} steps changed at most, last {last}')
        # Standing agents are where they were sent: within reach of the far corner, on the floor.
        text = server.command('edict 500', r'origin')
        origin = re.search(r"origin\s+'?\s*(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)", text)
        if not origin or not 0 <= float(origin.group(3)) <= 96 or abs(float(origin.group(1))) > 1536 or abs(float(origin.group(2))) > 1152:
            raise RuntimeError(f'a marker is not on a floor of the hall:\n{text[-600:]}')
        # Each has the box the game code gave it: square, 16 to 64 wide, and
        # as tall as it is wide to twice that.
        size = re.search(r"\bsize\s+'?\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)", text)
        if not size:
            raise RuntimeError(f'a marker has no box:\n{text[-600:]}')
        wide, deep, tall = (float(v) for v in size.groups())
        if wide != deep or not 16 <= wide <= 64 or not wide * 0.999 <= tall <= wide * 2.001:
            raise RuntimeError(f'a marker has a box of {wide} by {deep} by {tall}')
    finally:
        server.close()
    # A target that is not standing on a floor: in the air as at the top of
    # a jump, then against a wall, then far above everything. The agents are
    # never left without a route: they go to where it last was over a floor.
    build(a, work, ROOT / 'tests/nav_target_test.qs', 'quiver_target')
    server = Server(a.binary, work, 'quiver_target')
    try:
        server.wait_for(r'Quake Initialized')
        time.sleep(0.3)
        server.command(f'max_edicts {AGENTS + 1000}', r'max_edicts')
        server.command('host_timescale 4', r'host_timescale|^$')
        server.command('map ecschase', r'ECS stress: scripted local visuals active \(%d markers\)' % AGENTS)
        deadline, target = time.time() + 20, stats(server)
        while target['off_mesh'] and time.time() < deadline:
            time.sleep(0.2)
            target = stats(server)
        began, most = time.time(), 0
        while time.time() - began < 14:
            target = stats(server)
            most = max(most, target['arrived'])
            if target['agents'] != AGENTS or target['off_mesh'] or target['no_route']:
                raise RuntimeError(f'agents lost their way to a target that is off the floors, {time.time() - began:.1f} s in: {target}')
            time.sleep(0.5)
        if most < AGENTS // 4:
            raise RuntimeError(f'few agents reached a target that is off the floors: {most}, last {target}')
    finally:
        server.close()
    print(f'PASS: {AGENTS} agents on ecschase: {int(triangles)} triangles made floors of {int(polygons)} polygons on {int(tiles)} tiles in {build_ms:.1f} ms; '
          f'none off the floors or without a route; {last["arrived"]} arrived and {last["waiting"]} waiting behind them, none more than '
          f'{last["overlap"]:.2f} into another; navigation {last["mean_ms"]:.3f} ms a tick over {last["ticks"]} ticks; '
          f'{most} reached a target in the air, at a wall and far above the floors, none ever without a route')


if __name__ == '__main__':
    try:
        main()
    except RuntimeError as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
