#!/usr/bin/env python3
"""The mannequin bridge inside the engine: a dedicated server, no window.

Loads a stock map, starts `mannequin_bridge`, and drives the mannequin over
the same byte protocol the headless server speaks, through the engine's own
non-blocking listener. Requires a built engine and a directory of Quake PAK
files.

Run it by hand:

    python3 tests/smoke_mannequin_bridge.py --binary build/vkquake --basedir /path/to/quake
"""
import argparse
import random
import re
from pathlib import Path
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "Tools"))
from smoke_ecs_systems import ROOT, Server  # noqa: E402
from smp.client import MannequinClient  # noqa: E402


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--binary", type=Path, required=True)
    p.add_argument("--basedir", type=Path, required=True, help="a directory with Quake PAK files, or one with an id1 folder")
    a = p.parse_args()
    a.binary = a.binary.resolve()
    source = a.basedir.resolve()
    if (source / "id1").is_dir():
        source /= "id1"
    paks = sorted(f for f in source.iterdir() if re.fullmatch(r"pak\d+\.pak", f.name.lower()))
    if not paks:
        p.error(f"no Quake PAKs in {source}")

    work = Path(tempfile.mkdtemp(prefix="quiver-mannequin-"))
    (work / "id1").mkdir()
    for pak in paks:
        (work / "id1" / pak.name.lower()).symlink_to(pak)

    server = Server(a.binary, work, "id1")
    client = None
    try:
        server.wait_for(r"Quake Initialized")
        server.command("map e1m1", r".*")

        port = random.randint(20000, 50000)
        server.command(f"mannequin_bridge {port}", r".*")
        server.wait_for(r"mannequin_bridge listening")

        # Connect, with a few tries for the engine to get to its tick.
        for _ in range(400):
            try:
                client = MannequinClient("127.0.0.1", port, timeout=2.0)
                break
            except OSError:
                time.sleep(0.01)
        if client is None:
            raise RuntimeError("the engine never answered the bridge")

        assert client.joints == 17 and client.act_dim == 68 and client.obs_dim == 127

        client.reset()
        action = MannequinClient.identity_action()
        last_z = None
        for _ in range(60):
            obs, done = client.step(action)
            assert len(obs) == client.obs_dim and all(abs(v) < 1e9 for v in obs)
            last_z = obs[2]
        # It steps without blowing up; where it stands depends on the map.
        assert last_z is not None and abs(last_z) < 1e6
        client.close()
    finally:
        if client is not None:
            try:
                client.close()
            except OSError:
                pass
        server.close()

    print("PASS: the mannequin bridge inside the engine")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)
