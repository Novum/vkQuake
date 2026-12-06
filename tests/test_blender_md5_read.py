#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""MD5 reader tests; no Blender installation is needed.

Run with: python3 -m unittest discover -s tests -p test_blender_md5_read.py
"""

import importlib.util
import math
from pathlib import Path
import sys
import types
import unittest


# Load the reader without executing the Blender add-on's bpy-dependent init.
ROOT = Path(__file__).resolve().parents[1]
PACKAGE_PATH = ROOT / "Tools/blender/io_export_quiver_md5"
PACKAGE_NAME = "quiver_md5_read_test"
package = types.ModuleType(PACKAGE_NAME)
package.__path__ = [str(PACKAGE_PATH)]
sys.modules[PACKAGE_NAME] = package


def _module(name):
    spec = importlib.util.spec_from_file_location(f"{PACKAGE_NAME}.{name}", PACKAGE_PATH / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


model = _module("model")
md5 = _module("md5")
md5_read = _module("md5_read")


# Written the way Doom 3's tools write them: comments, a block comment, a
# command line, a shader path and more than four weights on a vertex.
DOOM3_STYLE = """MD5Version 10
commandline "mesh models/x.ma -dest models/x.md5mesh"
// a comment before the counts
numJoints 2
numMeshes 1
/* a block
   comment */
joints {
\t"origin"\t-1 ( 0 0 0 ) ( -0.5 -0.5 -0.5 )\t\t//
\t"Bone 1"\t0 ( 0 0 10 ) ( 0 0 0 )\t\t// origin
}

mesh {
\t// meshes: body
\tshader "models/monsters/x/body"

\tnumverts 3
\tvert 0 ( 0 1 ) 0 5
\tvert 1 ( 1 1 ) 5 1
\tvert 2 ( 0 0 ) 6 1

\tnumtris 1
\ttri 0 0 2 1

\tnumweights 7
\tweight 0 0 0.25 ( 0 0 1 )
\tweight 1 1 0.25 ( 1 0 -10 )
\tweight 2 0 0.25 ( 0 0 1 )
\tweight 3 1 0.125 ( 1 0 -10 )
\tweight 4 1 0.125 ( 1 0 -10 )
\tweight 5 1 1 ( 0 1 -10 )
\tweight 6 0 1 ( 0 0 0 )
}
"""


def fixture():
    # Absolute skeleton: parent rotates +90 degrees about Z, child +180.
    half = math.sqrt(0.5)
    joints = (model.Joint("root", -1, (2.0, 3.0, 4.0), (0.0, 0.0, -half)),
              model.Joint("child", 0, (2.0, 5.0, 4.0), (0.0, 0.0, -1.0)))
    vertices = (model.Vertex((0.0, 0.0), (model.Weight(1, 1.0, (1.0, 0.0, 0.0)),), (0.0, 0.0, 1.0)),
                model.Vertex((1.0, 0.0), (model.Weight(0, 1.0, (0.0, 0.0, 1.0)),), (0.0, 1.0, 0.0)),
                model.Vertex((0.5, 1.0), (model.Weight(0, 0.25, (0.0, 0.0, 0.0)),
                                          model.Weight(1, 0.75, (0.0, 0.0, 0.0))), (1.0, 0.0, 0.0)))
    return model.Model(joints, (model.Surface("Crate:Wood", "progs/test_body", vertices, ((0, 2, 1),)),))


class MD5ReadTest(unittest.TestCase):
    def assertVector(self, found, expected, places=7):
        self.assertEqual(len(found), len(expected))
        for a, b in zip(found, expected):
            self.assertAlmostEqual(a, b, places=places)

    def test_reads_what_the_writer_writes(self):
        written = fixture()
        found = md5_read.read_mesh(md5.mesh_text(written), "fixture.md5mesh")
        self.assertEqual([(j.name, j.parent) for j in found.joints], [(j.name, j.parent) for j in written.joints])
        for a, b in zip(found.joints, written.joints):
            self.assertVector(a.position, b.position)
            self.assertVector(a.orientation, b.orientation)
        surface, original = found.surfaces[0], written.surfaces[0]
        self.assertEqual(surface.name, "Crate:Wood")  # from the writer's '// Surface:' comment
        self.assertEqual(surface.shader, original.shader)
        self.assertEqual(surface.triangles, original.triangles)
        for a, b in zip(surface.vertices, original.vertices):
            self.assertVector(a.uv, b.uv)
            self.assertVector(a.normal, b.normal)
            self.assertEqual([w.joint for w in a.weights], [w.joint for w in b.weights])
            for c, d in zip(a.weights, b.weights):
                self.assertAlmostEqual(c.bias, d.bias)
                self.assertVector(c.position, d.position)

    def test_bind_animation_rebuilds_the_mesh_joints(self):
        written = fixture()
        animation = md5_read.read_animation(md5.bind_animation_text(written), "fixture.md5anim")
        self.assertEqual(len(animation.frames), 1)
        self.assertEqual([(j.name, j.parent, j.flags) for j in animation.joints],
                         [("root", -1, 0), ("child", 0, 0)])
        (root_position, root_orientation), (child_position, child_orientation) = animation.pose(0)
        self.assertVector(root_position, written.joints[0].position)
        # The child is local to the root, which turns +90 degrees about Z: the 2 units up Y are 2 along X.
        self.assertVector(child_position, (2.0, 0.0, 0.0), places=6)
        x, y, z, w = md5_read.quaternion(child_orientation)
        self.assertAlmostEqual(abs(z), math.sqrt(0.5), places=6)  # the remaining 90 degrees

    def test_doom3_style_text(self):
        found = md5_read.read_mesh(DOOM3_STYLE, "x.md5mesh")
        self.assertEqual([joint.name for joint in found.joints], ["origin", "Bone 1"])
        self.assertEqual([joint.parent for joint in found.joints], [-1, 0])
        surface, = found.surfaces
        self.assertEqual(surface.name, "")  # Doom 3's '// meshes:' is not the exporter's surface name
        self.assertEqual(surface.shader, "models/monsters/x/body")
        self.assertEqual(surface.triangles, ((0, 2, 1),))
        self.assertEqual([len(vertex.weights) for vertex in surface.vertices], [5, 1, 1])
        self.assertEqual(surface.vertices[0].uv, (0.0, 1.0))
        self.assertIsNone(surface.vertices[0].normal)
        for vertex, target in zip(surface.vertices, [(1, 0, 0), (0, 1, 0), (0, 0, 0)]):
            self.assertVector(md5_read.bind_position(found.joints, vertex.weights), target, places=6)

    def test_faults_name_their_line(self):
        cases = {
            "vert 2 of 3 is missing": DOOM3_STYLE.replace("\tvert 2 ( 0 0 ) 6 1\n", ""),
            "line 23: vertex 7 is out of range": DOOM3_STYLE.replace("tri 0 0 2 1", "tri 0 0 2 7"),
            "MD5 version 6 is not supported": DOOM3_STYLE.replace("MD5Version 10", "MD5Version 6"),
            "outside the 7 the mesh has": DOOM3_STYLE.replace("vert 2 ( 0 0 ) 6 1", "vert 2 ( 0 0 ) 6 2"),
            "must come after its parent": DOOM3_STYLE.replace('"origin"\t-1', '"origin"\t1'),
            "found the end of the file": DOOM3_STYLE[:DOOM3_STYLE.index("numweights")],
            "gives one for each vertex": DOOM3_STYLE.replace("( 0 0 0 )\n}", "( 0 0 0 )\nnumnormals 2\n}"),
        }
        for message, text in cases.items():
            with self.subTest(message), self.assertRaises(md5_read.MD5ReadError) as caught:
                md5_read.read_mesh(text, "x.md5mesh")
            self.assertIn(message, str(caught.exception))

    def test_animation_components(self):
        text = """MD5Version 10
commandline ""
numFrames 2
numJoints 2
frameRate 24
numAnimatedComponents 4
hierarchy {
\t"root" -1 4 0  // z only
\t"arm" 0 56 1   // the quaternion
}
bounds {
\t( 0 0 0 ) ( 1 1 1 )
\t( 0 0 0 ) ( 1 1 1 )
}
baseframe {
\t( 1 2 3 ) ( 0 0 0 )
\t( 0 0 4 ) ( 0.5 0 0 )
}
frame 1 { 7 0 0.5 0 }
frame 0 { 5 0.1 0.2 0.3 }
"""
        animation = md5_read.read_animation(text, "x.md5anim")
        self.assertEqual(animation.frame_rate, 24)
        self.assertEqual(animation.pose(0), [((1, 2, 5), (0, 0, 0)), ((0, 0, 4), (0.1, 0.2, 0.3))])
        self.assertEqual(animation.pose(1), [((1, 2, 7), (0, 0, 0)), ((0, 0, 4), (0, 0.5, 0))])
        for broken, message in ((text.replace('"arm" 0 56 1', '"arm" 0 56 2'), "reads past the 4"),
                                (text.replace("frame 1 { 7 0 0.5 0 }", ""), "frame 1 of 2 is missing"),
                                (text.replace('"arm" 0 56', '"arm" 0 64'), "unknown flags")):
            with self.subTest(message), self.assertRaises(md5_read.MD5ReadError) as caught:
                md5_read.read_animation(broken, "x.md5anim")
            self.assertIn(message, str(caught.exception))


if __name__ == "__main__":
    unittest.main()
