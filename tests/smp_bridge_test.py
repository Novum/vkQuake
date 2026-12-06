"""A trainer drives a mannequin over the bridge: INFO, RESET, then steps.

Runs the server as a subprocess on a loopback port and checks the protocol
round-trips: the sizes agree, a reset puts the mannequin on its feet, and a
hundred steps of the bind pose leave it standing.
"""
import random
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "Tools"))
from smp.client import MannequinClient  # noqa: E402


def main():
    server = Path(sys.argv[1]).resolve()
    port = random.randint(20000, 50000)
    proc = subprocess.Popen([str(server), str(port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    client = None
    try:
        for _ in range(400):
            try:
                client = MannequinClient("127.0.0.1", port, timeout=2.0)
                break
            except OSError:
                time.sleep(0.01)
        if client is None:
            raise RuntimeError("the server never listened")

        assert client.joints == 17 and client.obs_dim > 0 and client.act_dim == 68
        assert 0.01 < client.control_dt < 0.1

        client.reset()
        action = MannequinClient.identity_action()
        first_z = None
        last_z = None
        for _ in range(120):
            obs, done = client.step(action)
            assert len(obs) == client.obs_dim and all(abs(v) < 1e9 for v in obs)
            last_z = obs[2]
            if first_z is None:
                first_z = obs[2]
        # The pelvis is the first three observation floats; it stands, knees a
        # little bent under its own weight.
        assert first_z is not None and 15 < last_z < 30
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

    print("PASS: the mannequin bridge over TCP")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)
