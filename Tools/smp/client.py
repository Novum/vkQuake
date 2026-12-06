"""A client for the mannequin bridge, and a small environment on top.

The server keeps one mannequin on a flat floor and answers three requests:
INFO, RESET and STEP, over little-endian bytes as mannequin_bridge.h has them.
The reward is the trainer's; the environment here only reports the
observation and whether the mannequin has fallen.
"""
import struct
import socket

INFO, RESET, STEP, CLOSE = 0x00, 0x01, 0x02, 0x03

# The action is one quaternion (4) a joint, the identity being the bind pose.
# The observation is the root's place (3), orientation (4), linear velocity
# (3) and angular velocity (3), then each joint's place in the root's frame
# and velocity (6 a joint), then the two hands and two feet in the root's
# frame (12).
ROOT = 0
ROOTQ = 3
ROOTVEL = 7
ROOTANGVEL = 10


def _joint_pose(j):
    return 13 + j * 3


def _joint_vel(j, joints):
    return 13 + joints * 3 + j * 3


def _ee(joints):
    return 13 + joints * 6


class MannequinClient:
    """A socket to one mannequin server."""

    def __init__(self, host="127.0.0.1", port=7890, timeout=10.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._info()

    def _recvn(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("server closed")
            buf += chunk
        return buf

    def _info(self):
        self.sock.sendall(bytes([INFO]))
        rsp = self._recvn(20)
        obs_dim, act_dim, joints, control_dt, floor = struct.unpack("<IIIff", rsp)
        self.obs_dim = obs_dim
        self.act_dim = act_dim
        self.joints = joints
        self.control_dt = control_dt
        self.floor = floor

    def reset(self):
        self.sock.sendall(bytes([RESET]))
        if self._recvn(1) != b"\x01":
            raise ConnectionError("reset failed")

    def step(self, action):
        assert len(action) == self.act_dim
        self.sock.sendall(bytes([STEP]) + struct.pack("<%df" % self.act_dim, *action))
        rsp = self._recvn(self.obs_dim * 4 + 1)
        obs = struct.unpack("<%df" % self.obs_dim, rsp[: self.obs_dim * 4])
        done = rsp[-1] == 1
        return obs, done

    def close(self):
        try:
            self.sock.sendall(bytes([CLOSE]))
            self._recvn(1)
        finally:
            self.sock.close()

    @staticmethod
    def identity_action():
        """The bind pose: every joint the identity quaternion (w = 1)."""
        action = [0.0] * 68
        for j in range(17):
            action[j * 4 + 3] = 1.0
        return action


# The articulated humanoid's sizes and observation layout, as
# Quake/articulated_humanoid.h has them. The action is one target a controllable
# joint in link order: a rotation vector (3) for a spherical joint, an angle (1)
# for a revolute one. The observation is the root's place (3), orientation (4),
# linear and angular velocity (6), each joint's position and velocity (22 each),
# then the two feet, two hands and head relative to the root (15).
HUMAN_ACT_DIM = 22
HUMAN_OBS_DIM = 72
HUMAN_LINKS = 13
HUMAN_ROOT = 0
HUMAN_ROOTQ = 3
HUMAN_ROOTVEL = 7
HUMAN_ROOTANGVEL = 10
HUMAN_JOINTPOS = 13
HUMAN_JOINTVEL = 13 + HUMAN_ACT_DIM
HUMAN_EE = 13 + 2 * HUMAN_ACT_DIM


class HumanoidClient:
    """A socket to one articulated-humanoid server."""

    def __init__(self, host="127.0.0.1", port=7891, timeout=10.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self._info()

    def _recvn(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("server closed")
            buf += chunk
        return buf

    def _info(self):
        self.sock.sendall(bytes([INFO]))
        rsp = self._recvn(20)
        obs_dim, act_dim, links, control_dt, floor = struct.unpack("<IIIff", rsp)
        self.obs_dim = obs_dim
        self.act_dim = act_dim
        self.links = links
        self.control_dt = control_dt
        self.floor = floor

    def reset(self):
        self.sock.sendall(bytes([RESET]))
        if self._recvn(1) != b"\x01":
            raise ConnectionError("reset failed")

    def step(self, action):
        assert len(action) == self.act_dim
        self.sock.sendall(bytes([STEP]) + struct.pack("<%df" % self.act_dim, *action))
        rsp = self._recvn(self.obs_dim * 4 + 1)
        obs = struct.unpack("<%df" % self.obs_dim, rsp[: self.obs_dim * 4])
        done = rsp[-1] == 1
        return obs, done

    def close(self):
        try:
            self.sock.sendall(bytes([CLOSE]))
            self._recvn(1)
        finally:
            self.sock.close()

    @staticmethod
    def identity_action():
        """The bind pose: every rotation vector and angle zero."""
        return [0.0] * HUMAN_ACT_DIM

