# SPDX-License-Identifier: GPL-2.0-or-later
"""Read an MD5 bundle into Blender: the exporter's work in reverse.

The mesh's joints become an armature in its rest pose, its surfaces material
slots, and the .md5anim beside it an action. Axes, scale, winding and UVs are
converted with the exporter's own settings, so a model imported and exported
again with the same settings comes out as it went in.
"""

from dataclasses import dataclass
import math
from pathlib import Path, PurePosixPath
import re

import bpy
from mathutils import Matrix, Quaternion, Vector

from . import md5_read
from .exporter import _conversion, _slug

_IMAGE_EXTENSIONS = ('.png', '.tga', '.jpg', '.jpeg', '.exr')
# Images this many pixels or smaller are looked at to see whether they need their alpha;
# larger ones are taken to.
_SCAN_LIMIT = 2048 * 2048
_MAX_SKINS = 32


class ImportFailure(ValueError):
    """The file was read but cannot be made into Blender data."""


@dataclass(frozen=True)
class ImportResult:
    objects: tuple
    armature: object
    vertices: int
    triangles: int
    frames: int
    images: int
    warnings: tuple


def _read_text(path):
    data = path.read_bytes()
    try:
        return data.decode('utf-8')
    except UnicodeDecodeError:
        return data.decode('latin-1')


def _game_matrix(position, orientation):
    """A joint's transform in game space, from its MD5 position and quaternion XYZ."""
    x, y, z, w = md5_read.quaternion(orientation)
    rotation = Quaternion((w, x, y, z))
    if rotation.magnitude < 1e-12:
        rotation = Quaternion()
    rotation.normalize()
    matrix = rotation.to_matrix().to_4x4()
    matrix.translation = position
    return matrix


def _close(a, b, tolerance=1e-4):
    return all(abs(a[row][column] - b[row][column]) <= tolerance * max(1.0, abs(b[row][column]))
               for row in range(4) for column in range(4))


def _animation_poses(joints, rest, animation, warnings):
    """Each frame's absolute game-space matrix for every mesh joint the animation
    moves, None for joints it leaves to follow their parent; None if the
    animation does not fit the mesh. Joints are matched by name, as the engine does."""
    by_name = {}
    for index, joint in enumerate(joints):
        by_name.setdefault(joint.name, index)
    mesh_to_anim = [-1] * len(joints)
    anim_to_mesh = []
    for index, joint in enumerate(animation.joints):
        mesh = by_name.get(joint.name, -1)
        if mesh >= 0 and mesh_to_anim[mesh] >= 0:
            warnings.add(f"Animation not imported: it names joint {joint.name} twice")
            return None
        if mesh >= 0:
            mesh_to_anim[mesh] = index
        anim_to_mesh.append(mesh)
    if all(index < 0 for index in mesh_to_anim):
        warnings.add("Animation not imported: none of its joints are in the mesh")
        return None
    for index, joint in enumerate(animation.joints):
        mesh = anim_to_mesh[index]
        if mesh < 0:
            continue
        parent = joints[mesh].parent
        while parent >= 0 and mesh_to_anim[parent] < 0:
            parent = joints[parent].parent
        anim_parent = anim_to_mesh[joint.parent] if joint.parent >= 0 else -1
        if parent != anim_parent:
            warnings.add(f"Animation not imported: joint {joint.name} has another parent than in the mesh")
            return None
    frames = []
    for frame in range(len(animation.frames)):
        absolute = []
        for joint, (position, orientation) in zip(animation.joints, animation.pose(frame)):
            local = _game_matrix(position, orientation)
            absolute.append(absolute[joint.parent] @ local if joint.parent >= 0 else local)
        frames.append([absolute[index] if index >= 0 else None for index in mesh_to_anim])
    if len(frames) == 1 and all(pose is None or _close(pose, rest[i]) for i, pose in enumerate(frames[0])):
        return None  # The bind pose alone, as the exporter writes for every model.
    return frames


def _surface_names(name, stem):
    """(object name, material name or None) from the exporter's 'Object:Material' surface name."""
    name = re.sub(r' part \d+$', '', name)
    if not name:
        return stem, None
    if ':' not in name:
        return name, None
    obj, material = name.split(':', 1)
    # A surface without a material is named by its slot number.
    return obj or stem, None if not material or material.isdigit() else material


def _find(md5_path, stem, extensions):
    """A file for a game-relative path stem, where the engine would look for it:
    beside the model, or under any folder the model is in, directly or in progs/
    or textures/."""
    stem = stem.replace('\\', '/').strip('/')
    parts = stem.split('/')
    if not stem or any(part in ('', '.', '..') for part in parts):
        return None
    directory = md5_path.parent
    bases = [directory / parts[-1]]
    for root in (directory, *directory.parents):
        bases.extend((root / stem, root / 'progs' / stem, root / 'textures' / stem))
    for base in bases:
        for extension in extensions:
            path = base.with_name(base.name + extension)
            if path.is_file():
                return path
    return None


class _Images:
    def __init__(self, warnings):
        self.loaded = {}
        self.warnings = warnings

    def __call__(self, path, data=False):
        key = (str(path), data)
        if key not in self.loaded:
            try:
                image = bpy.data.images.load(str(path), check_existing=not data)
            except RuntimeError as exc:
                self.warnings.add(f"Could not load {path}: {exc}")
                image = None
            if image is not None and data:
                image.colorspace_settings.name = 'Non-Color'
            self.loaded[key] = image
        return self.loaded[key]


def _pixels(image):
    """Rows of RGBA floats, or None for an image too large to look at."""
    import numpy
    if image is None or min(image.size) <= 0 or image.size[0] * image.size[1] > _SCAN_LIMIT:
        return None
    pixels = numpy.empty(len(image.pixels), dtype=numpy.float32)
    image.pixels.foreach_get(pixels)
    return pixels.reshape(-1, 4)


def _uses_alpha(image):
    if image is None or image.depth in (8, 24, 48, 96):
        return False
    pixels = _pixels(image)
    return pixels is None or bool((pixels[:, 3] < 0.999).any())


def _channel_is_one(image, channel):
    pixels = _pixels(image)
    return pixels is not None and bool((pixels[:, channel] >= 0.999).all())


def _numbers(text, count):
    values = [float(value) for value in re.split(r'[\s,]+', text.strip()) if value]
    if count == 3 and len(values) == 1:
        values *= 3  # A colour accepts one number as a grey.
    if len(values) != count or not all(math.isfinite(value) for value in values):
        raise ValueError(text)
    return values[0] if count == 1 else tuple(values)


def _read_openpbr(text):
    """name -> value text, as the engine reads an .openpbr file."""
    values = {}
    for line in text.splitlines():
        line = line.split('//', 1)[0].strip()
        if not line or line.startswith('#'):
            continue
        match = re.match(r'([^\s=]+)\s*=?\s*(.*)$', line)
        values[match.group(1)] = match.group(2).strip().strip('"')
    return values


# OpenPBR parameter: (Principled input, OpenPBR value -> Blender value, engine default).
_OPENPBR_SCALARS = {
    'base_metalness': ('Metallic', None, 0.0),
    'specular_roughness': ('Roughness', None, 0.3),
    'specular_ior': ('IOR', None, 1.5),
    # Blender's level 0.5 is the reflectance of the IOR; OpenPBR's weight 1 is.
    'specular_weight': ('Specular IOR Level', lambda value: value / 2.0, 1.0),
    'specular_roughness_anisotropy': ('Anisotropic', None, 0.0),
    'base_diffuse_roughness': ('Diffuse Roughness', None, 0.0),
    'coat_weight': ('Coat Weight', None, 0.0),
    'coat_roughness': ('Coat Roughness', None, 0.0),
    'coat_ior': ('Coat IOR', None, 1.6),
    'fuzz_weight': ('Sheen Weight', None, 0.0),
    'fuzz_roughness': ('Sheen Roughness', None, 0.5),
    'thin_film_ior': ('Thin Film IOR', None, 1.4),
    'subsurface_weight': ('Subsurface Weight', None, 0.0),
    'transmission_weight': ('Transmission Weight', None, 0.0),
}
_OPENPBR_COLOURS = {'specular_color': 'Specular Tint', 'coat_color': 'Coat Tint', 'fuzz_color': 'Sheen Tint'}
_OPENPBR_HANDLED = {*_OPENPBR_SCALARS, *_OPENPBR_COLOURS, 'thin_film_weight', 'thin_film_thickness',
                    'casts_shadow', 'normal_map', 'normal_scale', 'orm_map'}


def _apply_openpbr(material, shader, path, md5_path, images, warnings):
    """Set the Principled BSDF from the .openpbr file the exporter writes for it."""
    tree = material.node_tree
    nodes, links = tree.nodes, tree.links
    try:
        values = _read_openpbr(_read_text(path))
    except OSError as exc:
        warnings.add(f"{material.name}: could not read {path.name}: {exc}")
        return

    def number(name, count=1, default=None):
        if name not in values:
            return default
        try:
            return _numbers(values[name], count)
        except ValueError:
            warnings.add(f"{material.name}: {path.name} has an unreadable {name}")
            return default

    def set_input(name, value):
        socket = shader.inputs.get(name)
        if socket is not None and value is not None:
            socket.default_value = value if not isinstance(value, tuple) else (*value, 1.0)[:len(socket.default_value)]

    for key, (socket, convert, default) in _OPENPBR_SCALARS.items():
        value = number(key, default=default)
        set_input(socket, convert(value) if convert else value)
    for key, socket in _OPENPBR_COLOURS.items():
        set_input(socket, number(key, 3, (1.0, 1.0, 1.0)))
    weight = number('thin_film_weight', default=0.0)
    if weight > 0:
        # The file gives micrometres; Blender takes nanometres, and has no film weight.
        set_input('Thin Film Thickness', number('thin_film_thickness', default=0.5) * 1000.0)
        if weight < 1:
            warnings.add(f"{material.name}: thin_film_weight {weight:g} is taken as 1; Blender has no film weight")
    if number('casts_shadow', default=1.0) < 0.5:
        material.quiver_md5.casts_shadow = False

    normal_stem = values.get('normal_map')
    if normal_stem:
        normal_path = _find(md5_path, re.sub(r'\.[A-Za-z]{2,4}$', '', normal_stem), _IMAGE_EXTENSIONS)
        image = images(normal_path, data=True) if normal_path else None
        if image is None:
            warnings.add(f"{material.name}: normal map {normal_stem} was not found")
        else:
            texture = nodes.new('ShaderNodeTexImage')
            texture.image, texture.location = image, (-700, -300)
            normal = nodes.new('ShaderNodeNormalMap')
            normal.location = (-300, -300)
            normal.inputs['Strength'].default_value = number('normal_scale', default=1.0)
            links.new(texture.outputs['Color'], normal.inputs['Color'])
            links.new(normal.outputs['Normal'], shader.inputs['Normal'])
            if number('normal_directx', default=0.0) >= 0.5:
                warnings.add(f"{material.name}: the DirectX normal map's green is used as it is")

    orm_stem = values.get('orm_map')
    if orm_stem:
        orm_path = _find(md5_path, re.sub(r'\.[A-Za-z]{2,4}$', '', orm_stem), _IMAGE_EXTENSIONS)
        image = images(orm_path, data=True) if orm_path else None
        if image is None:
            warnings.add(f"{material.name}: roughness/metalness map {orm_stem} was not found")
        else:
            texture = nodes.new('ShaderNodeTexImage')
            texture.image, texture.location = image, (-700, 0)
            separate = nodes.new('ShaderNodeSeparateColor')
            separate.location = (-450, 0)
            links.new(texture.outputs['Color'], separate.inputs['Color'])
            # The engine multiplies each number by its channel: green roughness, blue metalness.
            for channel, output, key in ((1, 'Green', 'specular_roughness'), (2, 'Blue', 'base_metalness')):
                socket = shader.inputs[_OPENPBR_SCALARS[key][0]]
                factor = number(key, default=_OPENPBR_SCALARS[key][2])
                if _channel_is_one(image, channel):
                    continue  # An unmapped channel: the number alone, already set.
                if abs(factor - 1.0) < 1e-6:
                    links.new(separate.outputs[output], socket)
                    continue
                multiply = nodes.new('ShaderNodeMath')
                multiply.operation, multiply.location = 'MULTIPLY', (-250, 150 - 150 * channel)
                multiply.inputs[1].default_value = factor
                links.new(separate.outputs[output], multiply.inputs[0])
                links.new(multiply.outputs['Value'], socket)

    unused = sorted(set(values) - _OPENPBR_HANDLED - {'normal_directx'})
    if unused:
        warnings.add(f"{material.name}: {path.name} settings not carried into Blender: " + ', '.join(unused))


def _automatic_stem(basename, md5_stem):
    """Whether the exporter makes this texture stem itself for a model of this name."""
    match = re.fullmatch(r'(.+)_[0-9]{2}', basename)
    return match is not None and _slug(md5_stem).startswith(match.group(1))


def _material(name, shader, md5_path, images, warnings, load_textures):
    material = bpy.data.materials.new(name)
    basename = PurePosixPath(shader.replace('\\', '/')).name
    if (re.fullmatch(r'[A-Za-z0-9_-]+', basename) and len(basename) <= 48 and
            not _automatic_stem(basename, md5_path.stem)):
        # The exporter then writes the same texture names again.
        material.quiver_md5.shader_name = basename
    if not load_textures:
        return material, 0
    skins = []
    for index in range(_MAX_SKINS):
        diffuse = _find(md5_path, f'{shader}_{index:02d}_00', _IMAGE_EXTENSIONS)
        if diffuse is None:
            break
        glow = (_find(md5_path, f'{shader}_{index:02d}_00_glow', _IMAGE_EXTENSIONS) or
                _find(md5_path, f'{shader}_{index:02d}_00_luma', _IMAGE_EXTENSIONS))
        skins.append((images(diffuse), images(glow) if glow else None))
    if not skins:
        # Other tools' MD5 files often name the image itself as the shader.
        named = PurePosixPath(shader.replace('\\', '/'))
        direct = _find(md5_path, shader, ('',) if named.suffix.lower() in _IMAGE_EXTENSIONS else _IMAGE_EXTENSIONS)
        if direct is not None:
            skins.append((images(direct), None))
    pbr = _find(md5_path, f'{shader}_00_00', ('.openpbr',))
    if not skins:
        warnings.add(f"No skin was found for {shader}; looked for {basename}_00_00.png beside the model and "
                     f"{shader}_00_00.png in the folders above it")
        if pbr is None:
            return material, 0
    if not material.use_nodes:
        material.use_nodes = True
    tree = material.node_tree
    shader_node = next((node for node in tree.nodes if node.type == 'BSDF_PRINCIPLED'), None)
    if shader_node is None:
        shader_node = tree.nodes.new('ShaderNodeBsdfPrincipled')
        output = next((node for node in tree.nodes if node.type == 'OUTPUT_MATERIAL'), None) or \
            tree.nodes.new('ShaderNodeOutputMaterial')
        tree.links.new(shader_node.outputs['BSDF'], output.inputs['Surface'])
    if skins:
        diffuse, glow = skins[0]
        if diffuse is not None:
            texture = tree.nodes.new('ShaderNodeTexImage')
            texture.image, texture.location = diffuse, (-700, 400)
            tree.links.new(texture.outputs['Color'], shader_node.inputs['Base Color'])
            if _uses_alpha(diffuse):
                tree.links.new(texture.outputs['Alpha'], shader_node.inputs['Alpha'])
        if glow is not None:
            texture = tree.nodes.new('ShaderNodeTexImage')
            texture.image, texture.location = glow, (-700, -600)
            emission = shader_node.inputs.get('Emission Color') or shader_node.inputs.get('Emission')
            tree.links.new(texture.outputs['Color'], emission)
            strength = shader_node.inputs.get('Emission Strength')
            if strength is not None:
                strength.default_value = 1.0
        if len(skins) > 1:
            # More skins than one: the material's MD5 skin list, which the exporter writes in this order.
            for diffuse, glow in skins:
                entry = material.quiver_md5.skins.add()
                entry.diffuse, entry.fullbright = diffuse, glow
    if pbr is not None:
        _apply_openpbr(material, shader_node, pbr, md5_path, images, warnings)
    return material, len(skins)


def _bone_lengths(joints, heads, size):
    children = [[] for _ in joints]
    for index, joint in enumerate(joints):
        if joint.parent >= 0:
            children[joint.parent].append(index)
    shortest = max(size * 0.01, 1e-4)
    lengths = []
    for index, joint in enumerate(joints):
        distances = [(heads[child] - heads[index]).length for child in children[index]]
        distances = [distance for distance in distances if distance > shortest]
        if distances:
            length = sum(distances) / len(distances)
        elif joint.parent >= 0:
            length = lengths[joint.parent] * 0.5
        else:
            length = size * 0.1
        lengths.append(max(length, shortest))
    return lengths


def _new_fcurve(action, obj, path, index, group):
    if hasattr(action, 'fcurve_ensure_for_datablock'):  # Blender 4.4 and later: slotted actions
        return action.fcurve_ensure_for_datablock(obj, path, index=index, group_name=group)
    return action.fcurves.new(path, index=index, action_group=group)


def _animate(rig, names, joints, rest, frames, blender_matrix, name):
    """Key every animated bone at every frame; frame N of the file is Blender frame N."""
    relative = [rest[i] if joint.parent < 0 else rest[joint.parent].inverted() @ rest[i]
                for i, joint in enumerate(joints)]
    relative_inverse = [matrix.inverted() for matrix in relative]
    keyed = [i for i in range(len(joints)) if frames[0][i] is not None]
    is_parent = [False] * len(joints)
    for joint in joints:
        if joint.parent >= 0:
            is_parent[joint.parent] = True
    channels = {i: ([], []) for i in keyed}
    for frame in frames:
        # Armature-space pose of every bone; joints come after their parents.
        pose, inverse = [None] * len(joints), [None] * len(joints)
        for i, joint in enumerate(joints):
            parent = pose[joint.parent] if joint.parent >= 0 else None
            if frame[i] is None:
                # Not in the animation: it follows its parent, as in the engine.
                pose[i] = parent @ relative[i] if parent is not None else relative[i]
            else:
                pose[i] = blender_matrix(frame[i])
                basis = relative_inverse[i] @ (inverse[joint.parent] @ pose[i] if parent is not None else pose[i])
                location, rotation, _ = basis.decompose()
                rotations = channels[i][1]
                if rotations and rotations[-1].dot(rotation) < 0:
                    rotation.negate()  # The shorter way round from the previous frame.
                channels[i][0].append(location)
                rotations.append(rotation)
            if is_parent[i]:
                inverse[i] = pose[i].inverted()

    rig.animation_data_create()
    action = bpy.data.actions.new(name)
    rig.animation_data.action = action
    for i in keyed:
        bone = rig.pose.bones[names[i]]
        bone.rotation_mode = 'QUATERNION'
        base = bone.path_from_id()
        locations, rotations = channels[i]
        for prop, values, size in (('location', locations, 3), ('rotation_quaternion', rotations, 4)):
            for axis in range(size):
                curve = _new_fcurve(action, rig, f'{base}.{prop}', axis, bone.name)
                points = curve.keyframe_points
                points.add(len(values))
                points.foreach_set('co', [component for frame, value in enumerate(values)
                                          for component in (float(frame), value[axis])])
                for point in points:
                    point.interpolation = 'LINEAR'
                curve.update()
    return action


def import_md5(context, filepath, *, scale=1.0, forward_axis='NEG_Y', skeleton='AUTO', merge_vertices=True,
               import_normals=True, import_textures=True, import_animation=True, update_scene=True):
    """Make Blender objects from an .md5mesh and the .md5anim and skins beside it.

    ``scale`` and ``forward_axis`` mean what they mean to the exporter (game units
    per Blender unit; the Blender axis that faces Quake's +X), so the same values
    undo each other. ``skeleton`` AUTO leaves out the armature of a static model:
    one joint and no animation. ``merge_vertices`` joins the corners the format
    splits at UV and normal seams back into shared vertices; their UVs and normals
    are kept per corner.
    """
    if skeleton not in {'AUTO', 'ALWAYS', 'NEVER'}:
        raise ImportFailure("Skeleton must be AUTO, ALWAYS, or NEVER")
    path = Path(bpy.path.abspath(str(filepath))).expanduser()
    if not path.is_file():
        raise ImportFailure(f"No such file: {path}")
    conversion = _conversion(scale, forward_axis)
    to_blender = conversion.inverted()
    keep_size = Matrix.Scale(scale, 4)
    direction = to_blender.to_3x3() * scale  # Rotation only, for normals.

    def blender_matrix(game):
        # Rigid in game space stays rigid: the scale moves positions only.
        return to_blender @ game @ keep_size

    warnings = set()
    model = md5_read.read_mesh(_read_text(path), path.name)
    joints = model.joints
    game_rest = [_game_matrix(joint.position, joint.orientation) for joint in joints]
    frames, frame_rate = None, None
    anim_path = path.with_suffix('.md5anim')
    if import_animation and anim_path.is_file():
        try:
            animation = md5_read.read_animation(_read_text(anim_path), anim_path.name)
        except (md5_read.MD5ReadError, OSError) as exc:
            warnings.add(f"Animation not imported: {exc}")
        else:
            frames, frame_rate = _animation_poses(joints, game_rest, animation, warnings), animation.frame_rate
    use_skeleton = skeleton == 'ALWAYS' or (skeleton == 'AUTO' and (len(joints) > 1 or frames is not None))
    if frames is not None and not use_skeleton:
        warnings.add("Animation not imported: it needs the skeleton")
        frames = None

    if context.mode != 'OBJECT' and context.view_layer.objects.active is not None:
        bpy.ops.object.mode_set(mode='OBJECT')
    collection = context.view_layer.active_layer_collection.collection
    stem = path.stem

    # Vertices in Blender space, each surface's at once.
    bind = [[to_blender @ Vector(md5_read.bind_position(joints, vertex.weights)) for vertex in surface.vertices]
            for surface in model.surfaces]
    points = [point for surface in bind for point in surface]
    if points:
        low = Vector(tuple(min(point[axis] for point in points) for axis in range(3)))
        high = Vector(tuple(max(point[axis] for point in points) for axis in range(3)))
        size = (high - low).length
    else:
        size = 0.0
    rest = [blender_matrix(matrix) for matrix in game_rest]
    size = size or max((matrix.translation.length for matrix in rest), default=0.0) or 1.0

    rig, names = None, [joint.name for joint in joints]
    if use_skeleton:
        data = bpy.data.armatures.new(stem)
        rig = bpy.data.objects.new(stem, data)
        rig.show_in_front = True
        collection.objects.link(rig)
        context.view_layer.objects.active = rig
        lengths = _bone_lengths(joints, [matrix.translation for matrix in rest], size)
        try:
            bpy.ops.object.mode_set(mode='EDIT')
        except RuntimeError as exc:
            bpy.data.objects.remove(rig)
            bpy.data.armatures.remove(data)
            raise ImportFailure(f"Could not make the armature's bones; is the active collection hidden? {exc}") from exc
        try:
            bones = []
            for index, joint in enumerate(joints):
                bone = data.edit_bones.new(joint.name)
                bone.head, bone.tail = (0.0, 0.0, 0.0), (0.0, lengths[index], 0.0)
                bone.matrix = rest[index]
                if joint.parent >= 0:
                    bone.parent = bones[joint.parent]
                bones.append(bone)
            names = [bone.name for bone in bones]
        finally:
            bpy.ops.object.mode_set(mode='OBJECT')
        if names != [joint.name for joint in joints]:
            warnings.add("Some joints were renamed: Blender bone names are unique and at most 63 bytes")

    # One object for each object named in the exporter's surface comments, else one for the file.
    groups = {}
    for index, surface in enumerate(model.surfaces):
        obj_name, material_name = _surface_names(surface.name, f'{stem}_mesh' if rig is not None else stem)
        groups.setdefault(obj_name, []).append((index, material_name))
    images = _Images(warnings)
    materials, image_count = {}, 0
    objects, total_vertices, total_triangles, skipped = [], 0, 0, 0
    for obj_name, surfaces in groups.items():
        positions, influences, corners, uvs, normals, face_slots = [], [], [], [], [], []
        merged, separate, seen, slots = {}, {}, set(), []

        def key(surface_index, index, merge):
            if merge:
                weights = model.surfaces[surface_index].vertices[index].weights
                return merged, tuple(sorted((w.joint, w.bias, w.position) for w in weights))
            return separate, (surface_index, index)

        def lays_on_another(surface_index, order, merge):
            """Whether these corners would make a triangle already made; new vertices never do."""
            found = [table.get(k) for table, k in (key(surface_index, index, merge) for index in order)]
            return None not in found and frozenset(found) in seen

        def vertex(surface_index, index, merge):
            source = model.surfaces[surface_index].vertices[index]
            table, k = key(surface_index, index, merge)
            found = table.get(k)
            if found is None:
                found = table[k] = len(positions)
                positions.append(bind[surface_index][index])
                weights = {}
                for weight in source.weights:
                    weights[weight.joint] = weights.get(weight.joint, 0.0) + weight.bias
                influences.append(weights)
            return found

        has_normals = False
        for surface_index, material_name in surfaces:
            surface = model.surfaces[surface_index]
            # The exporter names a material in each surface's comment; one material may have
            # several surfaces, each with a shader of its own.
            material_key = material_name or surface.shader
            if material_key not in materials:
                material, count = _material(material_key, surface.shader, path, images, warnings, import_textures)
                materials[material_key] = material
                image_count += count
            if materials[material_key] not in slots:
                slots.append(materials[material_key])
            slot = slots.index(materials[material_key])
            for triangle in surface.triangles:
                order = (triangle[0], triangle[2], triangle[1])  # MD5 winds the other way round
                merge = merge_vertices
                if merge and (len({key(surface_index, index, True)[1] for index in order}) < 3 or
                              lays_on_another(surface_index, order, True)):
                    # Joining would close up this triangle or lay it on another (a two-sided card):
                    # it keeps vertices of its own.
                    merge = False
                if len(set(order)) < 3 or (not merge and lays_on_another(surface_index, order, False)):
                    skipped += 1
                    continue
                ids = [vertex(surface_index, index, merge) for index in order]
                seen.add(frozenset(ids))
                corners.extend(ids)
                face_slots.append(slot)
                for index in order:
                    source = surface.vertices[index]
                    uvs.extend((source.uv[0], 1.0 - source.uv[1]))
                    if import_normals and source.normal is not None:
                        has_normals = True
                        normals.append((direction @ Vector(source.normal)).normalized())
                    else:
                        normals.append(Vector((0.0, 0.0, 0.0)))  # Zero keeps Blender's own normal.
        if not corners:
            continue

        mesh = bpy.data.meshes.new(obj_name)
        mesh.vertices.add(len(positions))
        mesh.vertices.foreach_set('co', [component for point in positions for component in point])
        mesh.loops.add(len(corners))
        mesh.loops.foreach_set('vertex_index', corners)
        mesh.polygons.add(len(face_slots))
        mesh.polygons.foreach_set('loop_start', list(range(0, len(corners), 3)))
        mesh.polygons.foreach_set('material_index', face_slots)
        mesh.update(calc_edges=True)
        for material in slots:
            mesh.materials.append(material)
        mesh.uv_layers.new(name='UVMap').data.foreach_set('uv', uvs)
        mesh.shade_smooth()
        if has_normals:
            mesh.normals_split_custom_set([tuple(normal) for normal in normals])

        obj = bpy.data.objects.new(obj_name, mesh)
        collection.objects.link(obj)
        if rig is not None:
            by_weight = {}
            for index, weights in enumerate(influences):
                for joint, weight in weights.items():
                    by_weight.setdefault((joint, weight), []).append(index)
            groups_by_joint = {}
            for joint in sorted({joint for joint, _ in by_weight}):
                groups_by_joint[joint] = obj.vertex_groups.new(name=names[joint])
            for (joint, weight), indices in by_weight.items():
                groups_by_joint[joint].add(indices, min(1.0, max(0.0, weight)), 'REPLACE')
            obj.parent = rig
            modifier = obj.modifiers.new('Armature', 'ARMATURE')
            modifier.object = rig
        objects.append(obj)
        total_vertices += len(positions)
        total_triangles += len(face_slots)
    if skipped:
        warnings.add(f"Left out {skipped} triangle(s) that repeat a vertex or another triangle")
    if not objects:
        raise ImportFailure(f"{path.name} has no triangles")

    frame_count = 0
    if rig is not None and frames is not None:
        _animate(rig, names, joints, rest, frames, blender_matrix, stem)
        frame_count = len(frames)
        if update_scene:
            scene = context.scene
            scene.frame_start, scene.frame_end = 0, frame_count - 1
            scene.render.fps, scene.render.fps_base = max(1, round(frame_rate)), 1.0
            scene.frame_set(0)

    for obj in context.view_layer.objects:
        obj.select_set(False)
    for obj in (rig, *objects) if rig is not None else objects:
        obj.select_set(True)
    context.view_layer.objects.active = rig if rig is not None else objects[0]
    return ImportResult(tuple(objects), rig, total_vertices, total_triangles, frame_count, image_count,
                        tuple(sorted(warnings)))
