# A mannequin and a training bridge

A step toward physics-based character control, following the SMP paper
(score-matching motion priors). The paper's training loop is PyTorch in
Isaac Gym; this is the part the engine can hold: a little humanoid that a
trainer drives, with a byte protocol between them.

What is here now is a **free mannequin**: the pelvis is a free particle,
gravity and the floor move it, and the legs hold it up. The controller only
sets the joints; the root goes where the physics and the feet take it, as in
the SMP paper. A gravity-aligned servo holds the bind pose, which is what
keeps it standing before anything has learnt to balance.

| File | What it is |
| --- | --- |
| `Quake/mannequin.c` | A 17-joint humanoid on the particle solver. No engine dependencies. |
| `Quake/articulated.c` | A true articulated rigid-body solver: revolute, spherical and fixed joints, contact, inertia-scaled PD. |
| `Quake/articulated_humanoid.c` | A humanoid on the articulated solver. No engine dependencies. |
| `Quake/mannequin_bridge.c` | One mannequin on a flat floor, stepped on command, over a byte protocol. |
| `Quake/humanoid_bridge.c` | One articulated humanoid on a flat floor, stepped on command, over the same protocol with its own sizes. |
| `Quake/sv_mannequin.c` | The mannequin in the engine: the world's floor, the bridge, and the joints for the renderer. |
| `Quake/sv_humanoid.c` | The articulated humanoid in the engine: placement, the bridge, and the links for the renderer. |
| `Quake/gl_rmain.c` (`R_ShowMannequin`, `R_ShowHumanoid`) | Draws either body as a stick figure. |
| `Tools/mannequin_server.c` | A headless TCP server for the mannequin, for a trainer with no engine. |
| `Tools/humanoid_server.c` | A headless TCP server for the articulated humanoid. |
| `Tools/smp/client.py` | Python clients for both (`MannequinClient`, `HumanoidClient`) and a small environment on top. |

## The mannequin

Seventeen joints, one particle each: a pelvis, a spine, a chest, a neck, a
head, two arms of shoulder, forearm and hand, and two legs of thigh, shin and
foot. The body is the ragdoll rig built from that skeleton, so it has a real
body's joints: knees and elbows that bend one way and no further, a spine
that turns only so far, and bones that do not pass through each other. The
pelvis is a free particle like the rest.

A **servo** turns each bone toward a target local rotation: a spring pulls the
joint toward its target place and a dashpot keeps it from ringing, the pull
and the push back on the parent equal so a leg can lift the body. The target
is one quaternion a joint, the identity being the bind pose. The servo aims
in a frame whose axes are the world's (up is straight up), so a target pose is
in world terms and holding it keeps the body upright and facing the way it
began. The solver then carries the body on with gravity, its joints and the
floor.

The servo is a spring on each bone's place, not a true joint torque, so under
its own weight the mannequin settles into a slight crouch rather than a ramrod
stance. That, and a pelvis that is a point mass rather than a rigid body, are
the next things to harden.

- The **action** is one quaternion (4) a joint: 68 floats.
- The **observation** is the root's place (3), orientation (4), linear and
  angular velocity (6), then each joint's place in the root's frame and its
  velocity (6 a joint), then the two hands and the two feet in the root's
  frame (12): 127 floats.

The root's orientation is read from the pelvis and the two hips, which form a
small rigid triangle: a pelvis-fixed frame that tilts as the body tilts,
without the spine in it. Quaternions are `(x, y, z, w)`, `v' = q v q^-1`.

## The articulated solver

The mannequin above is a point-particle rig with a place-based servo. Running
alongside it is a true articulated rigid-body solver, `Quake/articulated.c`,
which is the forward-dynamics core a real character needs: a tree of rigid
links, each a mass with a centre of mass and an inertia, joined by revolute
(one-axis), spherical (three-axis) or fixed (welded) joints on a free or
welded root. Dynamics are Featherstone's composite-rigid-body algorithm with
recursive Newton-Euler, integrated semi-implicitly.

- **Contact** — collision spheres on the links touch a ground plane with a
  penalty spring and damper and Coulomb friction; the force is carried up the
  chain to every joint it acts through (and to a free root), on all three
  freedoms of a spherical joint.
- **Control** — a proportional-derivative hold on each joint. A revolute joint
  targets an angle; a spherical joint targets an orientation quaternion. The
  torque is scaled by the link's inertia about its joint (parallel-axis
  theorem), so one stiffness and damping give a uniform natural frequency on a
  heavy thigh and a light head alike, without depending on the floating root.

`Quake/articulated_humanoid.c` builds a humanoid on it: a free pelvis and
thirteen links — spine, neck, two shoulders, two elbows, two hips, two knees,
two welded feet — with real segment masses and inertias, the feet on the
ground. It stands on its feet under gravity. It is an inverted pendulum with
no balancing policy, so it tips after several seconds; keeping it up is the
policy's job, which is where the trainer comes in.

`Quake/articulated.c` is engine-independent and has no dependencies beyond
libm.

## In the engine

The mannequin is stepped in the server's own tick, against the world it is
stood in, and drawn by the renderer as a stick figure. In the console:

| Command or cvar | What it does |
| --- | --- |
| `sv_mannequin 1` | Stands a mannequin by the player and carries it on each tick, so it can be watched. `0` takes it away. |
| `sv_mannequin_demo 1` | Waves an arm; `2` walks in place. A built-in gesture so it can be watched moving with no trainer. |
| `mannequin_bridge [port]` | Listens for a trainer on `127.0.0.1`, at `port` or `sv_mannequin_port` (default 7890), and steps the mannequin on the trainer's requests. |
| `sv_humanoid 1` | Stands the articulated humanoid by the player and carries it on each tick. `0` takes it away. |
| `sv_humanoid_demo 1` | Waves an arm; `2` walks in place, so it can be watched moving with no trainer. |
| `humanoid_bridge [port]` | Listens for a trainer at `port` or `sv_humanoid_port` (default 7891), and steps the humanoid on the trainer's requests. |

The articulated humanoid stands and is drawn; it is a free body on a flat floor
at the spot it was placed, and it tips after several seconds without a balancing
policy, which is what the trainer supplies.

On a listen server the mannequin is drawn where the server has it; a client
of a remote server sees nothing, since the joints are not on the wire yet.

## The bridge

Little-endian, one request and one response. The reward is the trainer's;
the bridge only says when the mannequin has fallen (its pelvis below the
fall height).

| Request | Bytes | Response |
| --- | --- | --- |
| `INFO` | `0x00` | three `u32` (obs, act, joints) and two floats (dt, floor) |
| `RESET` | `0x01` | `0x01` |
| `STEP` | `0x02` + 68 floats | 127 floats, then a byte, 1 if fallen |
| `CLOSE` | `0x03` | `0x01` |

Run the server and drive it:

```sh
build/mannequin_server 7890 &
python3 - <<'PY'
import sys
sys.path.insert(0, "Tools")
from smp.client import MannequinClient
c = MannequinClient(port=7890)
c.reset()
a = MannequinClient.identity_action()
for _ in range(120):
    obs, done = c.step(a)
c.close()
PY
```

## Roadmap

1. ~~Let the root go.~~ The pelvis is a free body; the world-frame servo holds
   the bind pose and keeps it standing. The proper articulated-body solver
   this asked for now exists (`Quake/articulated.c`): a free root with real
   rotational inertia, spherical/revolute/fixed joints, contact and an
   inertia-scaled PD. The humanoid on it stands, and is the body the policy
   will control.
2. ~~Run the bridge in the engine.~~ The mannequin is stepped in the server
   tick against the world and drawn as a stick figure; `mannequin_bridge`
   drives it. A character model or capsules, and joints on the wire, are
   still to come.
3. **The trainer.** In Python: a motion diffusion prior, the ensemble
   score-matching reward, and PPO, with generative state initialization. The
   paper's code is MimicKit; the mannequin here must match whatever humanoid
   the trainer simulates.
4. **Policy at runtime.** Load the small policy and drive the mannequin in
   the engine. The policy balances the articulated humanoid; the solver gives
   it the real dynamics to control.

## Tests

- `tests/mannequin_test.c` — the mannequin stands free and can be shoved.
- `tests/mannequin_bridge_test.c` — the protocol and the environment.
- `tests/smp_bridge_test.py` — the headless server and a Python client, end to end.
- `tests/smoke_mannequin_bridge.py` — the bridge inside the engine, by hand:
  `python3 tests/smoke_mannequin_bridge.py --binary build/vkquake --basedir /path/to/quake`.
- `tests/articulated_test.c` — the articulated solver: free fall, a pendulum
  and a double pendulum that keep their energy, a ball joint in 3D, a welded
  link, a PD hold, and a sphere that settles on the ground.
- `tests/articulated_humanoid_test.c` — the humanoid stands on its feet under
  gravity without falling through the ground or tipping over.
- `tests/humanoid_bridge_test.c` — the humanoid bridge protocol and environment.
- `tests/smp_humanoid_bridge_test.py` — the headless humanoid server and its
  Python client, end to end.
