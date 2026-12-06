# SPDX-License-Identifier: GPL-2.0-or-later
"""MD5 import checks: the importer as the exporter's inverse. A model exported,
imported and exported again must come out as it went in; animation is checked
against skinning done here, independently. The reader alone is checked without
Blender in test_blender_md5_read.py.

Run from the repository root:
    blender --background --factory-startup --python-exit-code 1 \
        --python tests/blender_md5_import_test.py
"""

import math
from pathlib import Path
import sys
import tempfile
import unittest

import bpy
from mathutils import Matrix, Quaternion, Vector

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "Tools" / "blender"))
from blender_md5_export_test import (create_mesh, image, isolate_bake_cache, parse_mesh, quaternion,  # noqa: E402
                                     reconstruct, select_only)
from test_blender_md5_read import DOOM3_STYLE  # noqa: E402
import io_export_quiver_md5 as addon  # noqa: E402


def corners(joints, surfaces):
    """Every triangle as (shader, corners): each corner's position, UV and normal."""
    result = []
    for surface in surfaces:
        points = reconstruct(joints, surface)
        for triangle in surface["triangles"]:
            result.append((surface["shader"], [
                (points[i], Vector(surface["vertices"][i][0]),
                 Vector(surface["normals"][i]) if surface["normals"] else None) for i in triangle]))
    return result


def same_corner(a, b, normal_tolerance):
    if (a[0] - b[0]).length > 2e-4 or (a[1] - b[1]).length > 1e-5:
        return False
    if (a[2] is None) != (b[2] is None):
        return False
    return a[2] is None or (a[2] - b[2]).length <= normal_tolerance


def assert_same_triangles(test, first, second, normal_tolerance=2e-3):
    """The same triangles, wound the same way, though maybe in another order."""
    test.assertEqual(len(first), len(second))
    unmatched = list(second)
    for shader, triangle in first:
        for candidate in unmatched:
            if candidate[0] == shader and any(
                    all(same_corner(triangle[k], candidate[1][(k + turn) % 3], normal_tolerance) for k in range(3))
                    for turn in range(3)):
                unmatched.remove(candidate)
                break
        else:
            test.fail(f"No match for a triangle of {shader}: {[tuple(c[0]) for c in triangle]}")


def weights_by_position(joints, surfaces):
    """Each vertex's position and its weights by joint name."""
    result = []
    for surface in surfaces:
        for point, (_, first, count) in zip(reconstruct(joints, surface), surface["vertices"]):
            result.append((point, {joints[joint][0]: bias for joint, bias, _ in surface["weights"][first:first + count]}))
    return result


def pixels(path):
    loaded = bpy.data.images.load(str(path), check_existing=False)
    try:
        return list(loaded.size), list(loaded.pixels)
    finally:
        bpy.data.images.remove(loaded)


def close(a, b, tolerance=1e-4):
    return all(abs(a[row][column] - b[row][column]) <= tolerance for row in range(4) for column in range(4))


def game_matrix(position, xyz):
    matrix = quaternion(xyz).to_matrix().to_4x4()
    matrix.translation = position
    return matrix


def vector_text(values):
    return "( " + " ".join(format(value, ".9g") for value in values) + " )"


def md5_orientation(rotation):
    rotation = rotation.normalized()
    if rotation.w > 0:
        rotation.negate()
    return tuple(rotation)[1:]


class ImportIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        addon.register()

    @classmethod
    def tearDownClass(cls):
        addon.unregister()

    def setUp(self):
        if bpy.context.object and bpy.context.object.mode != "OBJECT":
            bpy.ops.object.mode_set(mode="OBJECT")
        self.clear()
        bpy.context.scene.frame_start, bpy.context.scene.frame_end, bpy.context.scene.render.fps = 1, 250, 24
        self.temp = tempfile.TemporaryDirectory(prefix="quiver-md5-import-test-")
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        isolate_bake_cache(self)

    def clear(self):
        """An empty file: imported names then come back without .001 endings."""
        for collection in (bpy.data.objects, bpy.data.meshes, bpy.data.armatures, bpy.data.materials,
                           bpy.data.images, bpy.data.actions):
            for item in list(collection):
                collection.remove(item)

    def export(self, folder, name, objects, **kwargs):
        directory = self.directory / folder
        directory.mkdir(exist_ok=True)
        path = directory / f"{name}.md5mesh"
        select_only(*objects)
        options = dict(filepath=str(path), selected_only=True, texture_prefix="progs", copy_textures=True)
        options.update(kwargs)
        self.assertEqual(bpy.ops.export_scene.quiver_md5(**options), {"FINISHED"})
        return path, parse_mesh(path)

    def import_md5(self, path, **kwargs):
        self.assertEqual(bpy.ops.import_scene.quiver_md5(filepath=str(path), **kwargs), {"FINISHED"})
        return {obj.name: obj for obj in bpy.context.scene.objects}

    def test_hand_written_file(self):
        path = self.directory / "x.md5mesh"
        path.write_text(DOOM3_STYLE)
        objects = self.import_md5(path)
        self.assertEqual(sorted(objects), ["x", "x_mesh"])  # the armature and the mesh are named for the file
        rig = next(obj for obj in objects.values() if obj.type == "ARMATURE")
        obj = next(obj for obj in objects.values() if obj.type == "MESH")
        self.assertEqual([bone.name for bone in rig.data.bones], ["origin", "Bone 1"])
        self.assertEqual(obj.parent, rig)
        self.assertEqual([modifier.object for modifier in obj.modifiers], [rig])
        # Quake +X is Blender -Y, Quake +Y is Blender +X with the default forward axis.
        expected = [(0, -1, 0), (1, 0, 0), (0, 0, 0)]
        self.assertEqual(len(obj.data.vertices), 3)
        for vertex, target in zip(obj.data.vertices, expected):
            self.assertLess((vertex.co - Vector(target)).length, 1e-6)
        polygon, = obj.data.polygons
        self.assertEqual(tuple(polygon.vertices), (0, 1, 2))
        self.assertGreater(polygon.normal.z, 0.99)
        uvs = [tuple(obj.data.uv_layers.active.data[i].uv) for i in polygon.loop_indices]
        self.assertEqual(uvs, [(0.0, 0.0), (1.0, 0.0), (0.0, 1.0)])
        groups = {group.index: group.name for group in obj.vertex_groups}
        weights = {groups[g.group]: round(g.weight, 6) for g in obj.data.vertices[0].groups}
        self.assertEqual(weights, {"origin": 0.5, "Bone 1": 0.5})  # five weights, two joints
        material = obj.material_slots[0].material
        self.assertEqual(material.name, "models/monsters/x/body")
        self.assertEqual(material.quiver_md5.shader_name, "body")
        self.assertIsNone(rig.animation_data)

    def test_shader_naming_its_own_image(self):
        """Other tools often give the image file as the shader; the engine's
        _00_00 names come first, and that is the fallback."""
        picture = bpy.data.images.new("body", width=2, height=2)
        picture.pixels = [0, 1, 0, 1] * 4
        picture.filepath_raw, picture.file_format = str(self.directory / "body.tga"), "TARGA"
        picture.save()
        bpy.data.images.remove(picture)
        path = self.directory / "x.md5mesh"
        path.write_text(DOOM3_STYLE.replace('"models/monsters/x/body"', '"body.tga"'))
        objects = self.import_md5(path, skeleton="NEVER")
        self.assertEqual(sorted(objects), ["x"])
        material = objects["x"].material_slots[0].material
        self.assertEqual(material.quiver_md5.shader_name, "")  # not a name the exporter could write
        base = material.node_tree.nodes["Principled BSDF"].inputs["Base Color"]
        self.assertEqual(Path(base.links[0].from_node.image.filepath).name, "body.tga")
        self.assertFalse(objects["x"].vertex_groups)

    def test_static_model_round_trip(self):
        paint = bpy.data.materials.new("Paint")
        paint.use_nodes = True
        base = paint.node_tree.nodes.new("ShaderNodeTexImage")
        base.image = image("Paint image", (1, .5, 0, 1))
        paint.node_tree.links.new(base.outputs["Color"], paint.node_tree.nodes["Principled BSDF"].inputs["Base Color"])
        glow = bpy.data.materials.new("Glow")
        glow.use_nodes = True
        shader = glow.node_tree.nodes["Principled BSDF"]
        lamp = glow.node_tree.nodes.new("ShaderNodeTexImage")
        lamp.image = image("Glow image", (0, 0, 1, 1))
        glow.node_tree.links.new(lamp.outputs["Color"], shader.inputs["Emission Color"])
        shader.inputs["Emission Strength"].default_value = 1
        # Two flat faces folded at a hard edge, a UV seam between them, a material each.
        fold = create_mesh("Crate", [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (1, 0, 1), (0, 0, 1)],
                           [(0, 1, 2, 3), (0, 5, 4, 1)], paint,
                           [(0, 0), (.5, 0), (.5, .5), (0, .5), (.6, .6), (1, .6), (1, 1), (.6, 1)])
        fold.data.materials.append(glow)
        fold.data.polygons[1].material_index = 1
        lid = create_mesh("Lid", [(0, 0, 2), (1, 0, 2), (1, 1, 2)], [(0, 1, 2)], paint)
        _, (joints, surfaces) = self.export("first", "crate", [fold, lid])
        first_files = sorted(p.name for p in (self.directory / "first").iterdir())

        self.clear()
        objects = self.import_md5(self.directory / "first" / "crate.md5mesh")
        self.assertEqual(sorted(objects), ["Crate", "Lid"])  # static: no armature
        crate, lid = objects["Crate"], objects["Lid"]
        self.assertEqual(len(crate.data.vertices), 6)  # the seam's split corners are joined again
        self.assertEqual(len(crate.data.polygons), 4)
        self.assertEqual([slot.material.name for slot in crate.material_slots], ["Paint", "Glow"])
        self.assertEqual(lid.material_slots[0].material, crate.material_slots[0].material)
        self.assertFalse(crate.modifiers)
        tree = bpy.data.materials["Glow"].node_tree
        emission = tree.nodes["Principled BSDF"].inputs["Emission Color"]
        self.assertTrue(emission.is_linked)
        self.assertEqual(Path(emission.links[0].from_node.image.filepath).name, "crate_01_00_00_glow.png")
        # The fold stays a hard edge: each face's corners keep its own normal.
        for polygon in crate.data.polygons:
            for loop in polygon.loop_indices:
                self.assertGreater(crate.data.corner_normals[loop].vector.dot(polygon.normal), 0.999)

        _, (again_joints, again) = self.export("second", "crate", [crate, lid])
        self.assertEqual(sorted(p.name for p in (self.directory / "second").iterdir()), first_files)
        assert_same_triangles(self, corners(joints, surfaces), corners(again_joints, again))
        for name in first_files:
            if name.endswith(".png"):
                size, before = pixels(self.directory / "first" / name)
                self.assertEqual(pixels(self.directory / "second" / name)[0], size)
                after = pixels(self.directory / "second" / name)[1]
                self.assertLess(max(abs(a - b) for a, b in zip(before, after)), 1 / 255 + 1e-6, name)

    def rigged_scene(self):
        rig_data = bpy.data.armatures.new("Rig")
        rig = bpy.data.objects.new("Rig", rig_data)
        bpy.context.collection.objects.link(rig)
        select_only(rig)
        bpy.ops.object.mode_set(mode="EDIT")
        root = rig_data.edit_bones.new("root")
        root.head, root.tail = (0, 0, 0), (0, 0, 1)
        child = rig_data.edit_bones.new("child")
        child.head, child.tail, child.roll = (0, 0, 1), (1, .2, 1.5), .6
        child.parent = root
        bpy.ops.object.mode_set(mode="OBJECT")
        transform = Matrix.Translation((3, -2, 5)) @ Matrix.Rotation(.4, 4, "Z")
        rig.matrix_world = transform
        material = bpy.data.materials.new("Rig skin")
        obj = create_mesh("Weighted", [(0, 0, .25), (.5, 0, 1), (.2, .4, .8), (.9, .1, 1.4)],
                          [(0, 1, 2), (1, 3, 2)], material)
        obj.matrix_world = transform
        obj.modifiers.new("Skin", "ARMATURE").object = rig
        obj.vertex_groups.new(name="root").add([0, 2], .75, "REPLACE")
        obj.vertex_groups["root"].add([1], .4, "REPLACE")
        obj.vertex_groups.new(name="child").add([1, 2, 3], .25, "REPLACE")
        obj.vertex_groups["child"].add([3], 1, "REPLACE")
        return rig, obj

    def test_rigged_model_round_trip(self):
        rig, obj = self.rigged_scene()
        rest = {bone.name: rig.matrix_world @ bone.matrix_local for bone in rig.data.bones}
        options = dict(export_rig=True, scale=2.0, forward_axis="POS_Y")
        path, (joints, surfaces) = self.export("first", "rigged", [obj], **options)

        self.clear()
        objects = self.import_md5(path, scale=2.0, forward_axis="POS_Y")
        self.assertEqual(sorted(objects), ["Weighted", "rigged"])
        imported_rig, imported = objects["rigged"], objects["Weighted"]
        for bone in imported_rig.data.bones:
            self.assertTrue(close(bone.matrix_local, rest[bone.name]), bone.name)
        self.assertEqual(imported_rig.data.bones["child"].parent.name, "root")
        self.assertIsNone(imported_rig.animation_data)  # the exporter's one bind frame is no animation
        self.assertEqual(bpy.context.view_layer.objects.active, imported_rig)
        self.assertEqual(set(bpy.context.selected_objects), {imported_rig, imported})

        _, (again_joints, again) = self.export("second", "rigged", [imported], **options)
        self.assertEqual([(j[0], j[1]) for j in again_joints], [(j[0], j[1]) for j in joints])
        for before, after in zip(joints, again_joints):
            self.assertLess((Vector(before[2]) - Vector(after[2])).length, 1e-4)
            self.assertAlmostEqual(abs(quaternion(before[3]).dot(quaternion(after[3]))), 1.0, places=5)
        assert_same_triangles(self, corners(joints, surfaces), corners(again_joints, again))
        for point, weights in weights_by_position(again_joints, again):
            original = next(w for p, w in weights_by_position(joints, surfaces) if (p - point).length < 1e-4)
            self.assertEqual(set(weights), set(original))
            for name, bias in weights.items():
                self.assertAlmostEqual(bias, original[name], places=5)

        # The armature drives the mesh: bending the child moves the vertex it holds alone.
        child = imported.vertex_groups["child"].index
        held = next(v for v in imported.data.vertices if [(g.group, g.weight) for g in v.groups] == [(child, 1.0)])
        before = held.co.copy()
        bone = imported_rig.pose.bones["child"]
        bone.rotation_quaternion = Quaternion((1, 0, 0), 1.0)
        bpy.context.view_layer.update()
        evaluated = imported.evaluated_get(bpy.context.evaluated_depsgraph_get())
        self.assertGreater((evaluated.data.vertices[held.index].co - before).length, 0.05)

    def test_animation_matches_engine_skinning(self):
        rig, obj = self.rigged_scene()
        options = dict(export_rig=True, scale=2.0, forward_axis="POS_Y")
        path, (joints, surfaces) = self.export("animated", "rigged", [obj], **options)
        # Three frames: the root rises, the child turns about its own X axis.
        bind = [game_matrix(joint[2], joint[3]) for joint in joints]
        local_bind = [bind[0], bind[0].inverted() @ bind[1]]
        lines = ['MD5Version 10', 'commandline ""', 'numFrames 3', 'numJoints 2', 'frameRate 15',
                 'numAnimatedComponents 6', 'hierarchy {', '\t"root" -1 7 0', '\t"child" 0 56 3', '}',
                 'bounds {', '\t( -9 -9 -9 ) ( 9 9 9 )', '}', 'baseframe {']
        for matrix in local_bind:
            lines.append(f"\t{vector_text(matrix.translation)} {vector_text(md5_orientation(matrix.to_quaternion()))}")
        lines.append("}")
        expected_frames = []
        for frame in range(3):
            root = Matrix.Translation((0, 0, 10 * frame)) @ local_bind[0]
            child = local_bind[1] @ Matrix.Rotation(math.radians(40 * frame), 4, "X")
            expected_frames.append([root, root @ child])
            lines.append(f"frame {frame} {{ {' '.join(format(v, '.9g') for v in root.translation)} "
                         f"{' '.join(format(v, '.9g') for v in md5_orientation(child.to_quaternion()))} }}")
        path.with_suffix(".md5anim").write_text("\n".join(lines) + "\n")

        self.clear()
        objects = self.import_md5(path, scale=2.0, forward_axis="POS_Y")
        rig, mesh = objects["rigged"], objects["Weighted"]
        scene = bpy.context.scene
        self.assertEqual((scene.frame_start, scene.frame_end, scene.render.fps), (0, 2, 15))
        self.assertEqual(rig.animation_data.action.name, "rigged")
        # Game space to Blender: +Y forward is Quake +X, so turn a quarter back, and halve.
        to_blender = Matrix.Scale(.5, 4) @ Matrix.Rotation(math.pi / 2, 4, "Z")
        weights = [(surface["weights"][first:first + count]) for surface in surfaces
                   for _, first, count in surface["vertices"]]
        for frame, poses in enumerate(expected_frames):
            scene.frame_set(frame)
            expected = []
            for influences in weights:
                point = Vector()
                for joint, bias, local in influences:
                    point += bias * (poses[joint] @ Vector(local))
                expected.append(to_blender @ point)
            evaluated = mesh.evaluated_get(bpy.context.evaluated_depsgraph_get())
            found = [vertex.co.copy() for vertex in evaluated.data.vertices]
            self.assertEqual(len(found), 4)
            for point in found:
                self.assertLess(min((point - target).length for target in expected), 1e-4, f"frame {frame}")
            for point in expected:
                self.assertLess(min((point - target).length for target in found), 1e-4, f"frame {frame}")
            for name, pose in zip(("root", "child"), poses):
                bone = rig.pose.bones[name]
                head = to_blender @ pose.translation
                self.assertLess(((rig.matrix_world @ bone.matrix).translation - head).length, 1e-4)

    def test_skins_and_openpbr_round_trip(self):
        material = bpy.data.materials.new("Armour")
        material.use_nodes = True
        material.quiver_md5.casts_shadow = False
        tree, links = material.node_tree, material.node_tree.links
        shader = tree.nodes["Principled BSDF"]

        def texture(name, values, data=False):
            node = tree.nodes.new("ShaderNodeTexImage")
            node.image = bpy.data.images.new(name, width=2, height=2, alpha=True)
            if data:
                node.image.colorspace_settings.name = "Non-Color"
            node.image.pixels = values
            node.image.pack()
            return node

        orm = texture("Armour orm", [0, .25, 1, 1, 0, .5, 1, 1, 0, .75, 1, 1, 0, 1, 1, 1], data=True)
        normal = texture("Armour normal", [.5, .5, 1, 1, .6, .5, .9, 1] * 2, data=True)
        separate = tree.nodes.new("ShaderNodeSeparateColor")
        links.new(orm.outputs["Color"], separate.inputs[0])
        links.new(separate.outputs["Green"], shader.inputs["Roughness"])
        shader.inputs["Metallic"].default_value = .25
        normal_map = tree.nodes.new("ShaderNodeNormalMap")
        normal_map.inputs["Strength"].default_value = .5
        links.new(normal.outputs["Color"], normal_map.inputs["Color"])
        links.new(normal_map.outputs["Normal"], shader.inputs["Normal"])
        shader.inputs["Coat Weight"].default_value = .5
        shader.inputs["Coat Roughness"].default_value = .2
        skins = material.quiver_md5.skins
        first = skins.add()
        first.diffuse, first.fullbright = image("Armour red", (1, 0, 0, .5)), image("Armour lamp", (0, 0, 1, 1))
        skins.add().diffuse = image("Armour green", (0, 1, 0, 1))
        obj = create_mesh("Armour", [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [(0, 1, 2)], material)
        _, (joints, surfaces) = self.export("first", "armour", [obj])
        first_files = sorted(p.name for p in (self.directory / "first").iterdir())
        self.assertIn("armour_00_00_00.openpbr", first_files)

        self.clear()
        objects = self.import_md5(self.directory / "first" / "armour.md5mesh")
        imported = objects["Armour"].material_slots[0].material
        self.assertFalse(imported.quiver_md5.casts_shadow)
        self.assertEqual(imported.quiver_md5.shader_name, "")  # the exporter makes armour_00 itself
        self.assertEqual([(Path(s.diffuse.filepath).name, s.fullbright and Path(s.fullbright.filepath).name)
                          for s in imported.quiver_md5.skins],
                         [("armour_00_00_00.png", "armour_00_00_00_glow.png"), ("armour_00_01_00.png", None)])
        principled = imported.node_tree.nodes["Principled BSDF"]
        self.assertTrue(principled.inputs["Alpha"].is_linked)  # skin 0 is half clear
        self.assertEqual(principled.inputs["Roughness"].links[0].from_socket.name, "Green")
        self.assertFalse(principled.inputs["Metallic"].is_linked)  # the map's blue is all ones: the number alone
        self.assertAlmostEqual(principled.inputs["Metallic"].default_value, .25, places=5)
        self.assertAlmostEqual(principled.inputs["Coat Weight"].default_value, .5, places=5)
        self.assertEqual(principled.inputs["Normal"].links[0].from_node.inputs["Strength"].default_value, .5)

        _, (again_joints, again) = self.export("second", "armour", [objects["Armour"]])
        self.assertEqual(sorted(p.name for p in (self.directory / "second").iterdir()), first_files)
        assert_same_triangles(self, corners(joints, surfaces), corners(again_joints, again))
        for name in first_files:
            before, after = self.directory / "first" / name, self.directory / "second" / name
            if name.endswith(".openpbr"):
                self.assertEqual(after.read_text(), before.read_text())
            elif name.endswith(".png"):
                size, values = pixels(before)
                again_size, again_values = pixels(after)
                self.assertEqual(again_size, size)
                self.assertLess(max(abs(a - b) for a, b in zip(values, again_values)), 1 / 255 + 1e-6, name)

    def test_two_sided_card_skins_under_the_game_folder_and_bad_files(self):
        game = self.directory / "game"
        (game / "progs").mkdir(parents=True)
        (game / "models").mkdir()
        picture = bpy.data.images.new("card", width=2, height=2)
        picture.pixels = [1, 1, 0, 1] * 4
        picture.filepath_raw, picture.file_format = str(game / "models" / "card_00_00.png"), "PNG"
        picture.save()
        bpy.data.images.remove(picture)
        # The same triangle twice, facing both ways, and one that repeats a vertex.
        verts = "\n".join(f"vert {i} ( {i % 3 * .5} 0 ) {i % 3} 1" for i in range(6))
        path = game / "progs" / "card.md5mesh"
        path.write_text(f"""MD5Version 10
numJoints 1
numMeshes 1
joints {{ "origin" -1 ( 0 0 0 ) ( 0 0 0 ) }}
mesh {{
shader "models/card"
numverts 6
{verts}
numtris 3
tri 0 0 1 2
tri 1 3 5 4
tri 2 0 0 1
numweights 3
weight 0 0 1 ( 0 0 0 )
weight 1 0 1 ( 1 0 0 )
weight 2 0 1 ( 0 1 0 )
}}
""")
        objects = self.import_md5(path)
        self.assertEqual(sorted(objects), ["card"])
        card = objects["card"]
        self.assertEqual(len(card.data.polygons), 2)
        self.assertEqual(len(card.data.vertices), 6)  # the back keeps vertices of its own
        normals = sorted(round(polygon.normal.z) for polygon in card.data.polygons)
        self.assertEqual(normals, [-1, 1])
        base = card.material_slots[0].material.node_tree.nodes["Principled BSDF"].inputs["Base Color"]
        self.assertEqual(Path(base.links[0].from_node.image.filepath).name, "card_00_00.png")
        self.assertFalse(card.material_slots[0].material.node_tree.nodes["Principled BSDF"].inputs["Alpha"].is_linked)

        broken = self.directory / "broken.md5mesh"
        broken.write_text("MD5Version 10\nnumJoints 1\nnumMeshes 1\njoints { \"a\" -1 ( 0 0 ) }\n")
        count = len(bpy.data.objects)
        try:
            status = bpy.ops.import_scene.quiver_md5(filepath=str(broken))
        except RuntimeError as exc:  # Blender raises on an ERROR report even when the operator cancels
            self.assertIn("broken.md5mesh, line 4", str(exc))
            status = {"CANCELLED"}
        self.assertEqual(status, {"CANCELLED"})
        self.assertEqual(len(bpy.data.objects), count)


if __name__ == "__main__":
    suite = unittest.TestSuite()
    suite.addTests(unittest.defaultTestLoader.loadTestsFromTestCase(ImportIntegrationTests))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if not result.wasSuccessful():
        raise SystemExit(1)
