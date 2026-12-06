"""A trainer drives an articulated humanoid over the bridge: INFO, RESET, steps.

Runs the humanoid server as a subprocess on a loopback port and checks the
protocol round-trips: the sizes agree, a reset puts the humanoid on its feet,
and a hundred and twenty steps of the bind pose leave it standing on the floor.
"""
import random
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "Tools"))
from smp.client import HumanoidClient, HUMAN_ROOT, HUMAN_LINKS, HUMAN_ACT_DIM, HUMAN_OBS_DIM  # noqa: E402


def main():
    server = Path(sys.argv[1]).resolve()
    port = random.randint(20000, 50000)
    proc = subprocess.Popen([str(server), str(port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    client = None
    try:
        for _ in range(400):
            try:
                client = HumanoidClient("127.0.0.1", port, timeout=2.0)
                break
            except OSError:
                time.sleep(0.01)
        if client is None:
            raise RuntimeError("the server never listened")

        assert client.links == HUMAN_LINKS
        assert client.act_dim == HUMAN_ACT_DIM and client.obs_dim == HUMAN_OBS_DIM
        assert 0.01 < client.control_dt < 0.1

        client.reset()
        action = HumanoidClient.identity_action()
        first_z = None
        last_z = None
        for _ in range(120):
            obs, done = client.step(action)
            assert len(obs) == client.obs_dim and all(abs(v) < 1e9 for v in obs)
            last_z = obs[HUMAN_ROOT + 2]
            if first_z is None:
                first_z = obs[HUMAN_ROOT + 2]
        # It stands on the floor: the pelvis about thirty units up, sinking only
        # a little under its own weight over the two seconds.
        assert first_z is not None and 20 < last_z < 32
        assert abs(last_z - first_z) < 3.0
        client.close()
    finally:
        if client is not None:
            try:
                client.close()
            except OSError:
                pass
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()

    print("PASS: the humanoid bridge over TCP")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)
