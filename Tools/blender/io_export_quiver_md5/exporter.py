# SPDX-License-Identifier: GPL-2.0-or-later
"""Extract Blender data into the format-neutral model, then publish an MD5 bundle.

Static meshes bake the evaluated scene. Rigged meshes use rest geometry and
joint-local weights. Neither path changes selection, poses, or source images.
"""

from array import array
from dataclasses import dataclass, replace
from contextlib import ExitStack
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import struct
import tempfile
import zlib

import bpy
from mathutils import Matrix

from .model import ExportError, Joint, Model, Surface, Vertex, Weight, split_surface
from .geometry import clean_degenerate_faces, triangle_has_area
from . import bake_cache, materialx, md5
from .sizing import DEFAULT_DENSITY, SizePolicy


@dataclass(frozen=True)
class ExportResult:
    filepath: str
    surfaces: int
    vertices: int
    triangles: int
    textures: int
    warnings: tuple
    bakes: tuple = ()  # One bake_manager.BakeRecord per baked surface.


@dataclass(frozen=True)
class _Texture:
    image: object = None
    color: tuple = None
    alpha: float | None = None
    path: Path = None  # A finished PNG, published byte for byte.
    tint: tuple = None  # Linear RGB factor multiplied into the image's pixels.
    cutoff: float | None = None  # Alpha becomes 0 below this and 1 from it up.
    channels: tuple = None  # A data map: (image, channel) or a constant for R, G and B.
    mask: tuple = None  # (image, channel): the colour is multiplied by this channel, texel by texel.
    fill: tuple = None  # Scene-linear RGB put in place of the image's colours; its alpha is kept.
    alpha_from: object = None  # Another image whose alpha is used as this texture's (before the cutoff).
    text: str = None  # A text file instead of an image.


@dataclass(frozen=True)
class _UVSource:
    """Where a surface's textures read their coordinates."""
    uv_map: str | None = None  # None: the render UV map.
    matrix: tuple = None  # Rows of a 2x3 affine applied to (u, v); None: identity.

    def apply(self, uv):
        if self.matrix is None:
            return uv[0], uv[1]
        (a, b, c), (d, e, f) = self.matrix
        return a * uv[0] + b * uv[1] + c, d * uv[0] + e * uv[1] + f


@dataclass(frozen=True)
class _Resolved:
    skins: tuple
    uv: _UVSource = _UVSource()


@dataclass(frozen=True)
class _PBR:
    """A material's OpenPBR settings: the .openpbr text, its maps, and its values for MaterialX."""
    text: str
    normal: _Texture = None
    orm: _Texture = None
    params: tuple = ()  # (OpenPBR name, value) as the .openpbr file has them, maps left out.
    normal_scale: float = 1.0
    orm_parameters: frozenset = frozenset()  # Parameters read from the ORM map's channels.


class NeedsBaking(ExportError):
    """A material channel needs evaluation instead of direct image copying."""


def _prefix(value):
    value = value.strip().replace('\\', '/')
    if not value:
        return ''
    if (value.startswith('/') or value.endswith('/') or
            any(p in ('', '.', '..') for p in value.split('/')) or
            not re.fullmatch(r'[A-Za-z0-9_/-]+', value)):
        raise ExportError("Game Model Directory must be a relative game path, for example progs/props")
    return str(PurePosixPath(value))


def _slug(value):
    return re.sub(r'[^a-z0-9_-]+', '_', value.lower()).strip('_') or 'model'


def _conversion(scale, forward_axis):
    if not math.isfinite(scale) or scale <= 0:
        raise ExportError("Scale must be finite and greater than zero")
    angles = {'POS_X': 0, 'NEG_X': math.pi, 'POS_Y': -math.pi / 2, 'NEG_Y': math.pi / 2}
    if forward_axis not in angles:
        raise ExportError("Unsupported forward axis")
    return Matrix.Rotation(angles[forward_axis], 4, 'Z') @ Matrix.Scale(scale, 4)


def _rig_for(objects):
    rigs = []
    for obj in objects:
        if obj.parent_type == 'BONE':
            raise ExportError(f"{obj.name}: use an Armature modifier instead of bone parenting for bind export")
        modifiers = [m for m in obj.modifiers if m.type == 'ARMATURE' and m.show_viewport and m.object]
        if len(modifiers) != 1:
            raise ExportError(f"{obj.name}: bind export needs exactly one enabled Armature modifier")
        mod = modifiers[0]
        if not mod.use_vertex_groups or mod.use_bone_envelopes or mod.use_deform_preserve_volume:
            raise ExportError(f"{obj.name}: use vertex groups with envelopes and Preserve Volume disabled for MD5")
        if mod.vertex_group or mod.use_multi_modifier:
            raise ExportError(f"{obj.name}: masked and multi-modifier armatures are not supported by MD5 bind export")
        rigs.append(mod.object)
    if any(rig != rigs[0] for rig in rigs):
        raise ExportError("All exported meshes must share one armature")
    return rigs[0]


def _joint_matrix(matrix, name):
    basis = matrix.to_3x3()
    columns = [basis.col[i].copy() for i in range(3)]
    lengths = [c.length for c in columns]
    if (min(lengths) < 1e-8 or basis.determinant() <= 0 or
            max(lengths) - min(lengths) > max(lengths) * 1e-5 or
            any(abs(columns[a].dot(columns[b])) > lengths[a] * lengths[b] * 1e-5
                for a, b in ((0, 1), (0, 2), (1, 2)))):
        raise ExportError(f"Joint {name}: MD5 requires rotation and uniform positive scale; apply armature scale/shear first")
    rotation = basis.to_quaternion().normalized()
    if rotation.w > 0:
        rotation.negate()
    rigid = rotation.to_matrix().to_4x4()
    rigid.translation = matrix.translation
    return rigid, tuple(rotation)[1:]


def _skeleton(rig, conversion):
    bones = []

    def visit(bone):
        bones.append(bone)
        for child in sorted(bone.children, key=lambda b: b.name):
            visit(child)

    for bone in sorted((b for b in rig.data.bones if b.parent is None), key=lambda b: b.name):
        visit(bone)
    if not bones or len(bones) > 256:
        raise ExportError("An MD5 armature must have between 1 and 256 bones")
    indices = {bone.name: i for i, bone in enumerate(bones)}
    joints, inverses = [], []
    for bone in bones:
        rigid, orientation = _joint_matrix(conversion @ rig.matrix_world @ bone.matrix_local, bone.name)
        parent = indices[bone.parent.name] if bone.parent else -1
        joints.append(Joint(bone.name, parent, tuple(rigid.translation), orientation))
        inverses.append(rigid.inverted())
    deform = {b.name: indices[b.name] for b in bones if b.use_deform}
    return tuple(joints), inverses, deform


def _weights(obj, vertex, position, inverses, groups, warnings):
    influences = [(groups[g.group], float(g.weight)) for g in vertex.groups
                  if g.group in groups and g.weight > 0]
    if any(not math.isfinite(w) for _, w in influences):
        raise ExportError(f"{obj.name}: vertex {vertex.index} has non-finite weights")
    influences.sort(key=lambda pair: (-pair[1], pair[0]))
    if len(influences) > 4:
        warnings.add(f"{obj.name}: reduced vertex influences to the strongest four and normalized weights")
        influences = influences[:4]
    total = sum(w for _, w in influences)
    if total <= 1e-12:
        raise ExportError(f"{obj.name}: vertex {vertex.index} has no deform-bone weights")
    return tuple(Weight(joint, weight / total, tuple(inverses[joint] @ position))
                 for joint, weight in influences)


def _source_node(socket):
    seen = set()
    while socket.is_linked:
        link = socket.links[0]
        node = link.from_node
        if node.type != 'REROUTE':
            return node, link.from_socket
        if node.as_pointer() in seen:
            raise ExportError("Material has a cyclic node connection")
        seen.add(node.as_pointer())
        socket = node.inputs[0]
    return None, None


def _uv_source(node, material, uv_name):
    """Coordinates of an Image Texture node: a UV map, optionally through a
    Mapping node that stays in the UV plane. Such a Mapping is applied to the
    exported UVs, which may then leave the 0-1 tile like any repeating texture."""
    vector, output = _source_node(node.inputs['Vector'])
    matrix = None
    if vector is not None and vector.type == 'MAPPING':
        location, rotation, scale = (vector.inputs[name] for name in ('Location', 'Rotation', 'Scale'))
        if vector.vector_type != 'POINT' or location.is_linked or rotation.is_linked or scale.is_linked:
            raise NeedsBaking(f"{material.name}: this Mapping node needs material baking")
        angle = tuple(rotation.default_value)
        if abs(angle[0]) > 1e-6 or abs(angle[1]) > 1e-6:
            raise NeedsBaking(f"{material.name}: a Mapping rotation out of the UV plane needs material baking")
        (sx, sy), (lx, ly) = tuple(scale.default_value)[:2], tuple(location.default_value)[:2]
        c, sn = math.cos(angle[2]), math.sin(angle[2])
        # Point mapping scales, then rotates, then translates.
        matrix = ((c * sx, -sn * sy, lx), (sn * sx, c * sy, ly))
        vector, output = _source_node(vector.inputs['Vector'])
        if vector is None:
            raise NeedsBaking(f"{material.name}: a Mapping node without UV input needs material baking")
    name = None
    if vector is not None:
        if vector.type == 'UVMAP':
            name = vector.uv_map or None
        elif not (vector.type == 'TEX_COORD' and output.name == 'UV'):
            raise NeedsBaking(f"{material.name}: texture coordinates other than UVs need material baking")
    return _UVSource(None if name == uv_name else name, matrix)


def _image_node(socket, material, uv_name, outputs=('Color',)):
    """(node, output name, _UVSource) of a directly usable Image Texture, or Nones."""
    node, output = _source_node(socket)
    if node is None:
        return None, None, None
    if node.type != 'TEX_IMAGE' or output.name not in outputs or node.image is None:
        raise NeedsBaking(f"{material.name}: {socket.name} needs material baking; enable Automatic baking")
    if node.projection != 'FLAT' or node.extension != 'REPEAT':
        raise NeedsBaking(f"{material.name}: image projection or extension needs material baking")
    return node, output.name, _uv_source(node, material, uv_name)


def _image_from_socket(socket, material, uv_name):
    node, _, uv = _image_node(socket, material, uv_name)
    if node is not None and uv != _UVSource():
        raise NeedsBaking(f"{material.name}: alternate UV maps or Mapping nodes need material baking")
    return node.image if node else None


def _input(node, identifier):
    return next(socket for socket in node.inputs if socket.identifier == identifier)


def _tinted_image(socket, material, uv_name):
    """An image, optionally multiplied by a constant colour (glTF's base colour
    factor). Returns (node, _UVSource, linear tint or None)."""
    node, _ = _source_node(socket)
    tint = None
    if node is not None and node.type in {'MIX', 'MIX_RGB'} and node.blend_type == 'MULTIPLY':
        if node.type == 'MIX':
            if node.data_type != 'RGBA':
                raise NeedsBaking(f"{material.name}: {socket.name} needs material baking; enable Automatic baking")
            factor, a, b = _input(node, 'Factor_Float'), _input(node, 'A_Color'), _input(node, 'B_Color')
        else:
            factor, a, b = node.inputs['Fac'], node.inputs['Color1'], node.inputs['Color2']
        amount = min(1.0, max(0.0, float(factor.default_value)))
        # Multiply gives A * (1 - factor) + A * B * factor: a pure tint of A
        # by a constant B, and of B by a constant A only at full strength.
        if factor.is_linked or a.is_linked == b.is_linked or (b.is_linked and amount != 1.0):
            raise NeedsBaking(f"{material.name}: {socket.name} needs material baking; enable Automatic baking")
        constant = tuple((a if b.is_linked else b).default_value)[:3]
        tint = tuple(1.0 + (value - 1.0) * amount for value in constant)
        if all(abs(value - 1.0) < 1e-6 for value in tint):
            tint = None
        socket = a if a.is_linked else b
    image, _, uv = _image_node(socket, material, uv_name)
    return image, uv, tint


def _alpha_cutoff(alpha, base_node, material):
    """None when Alpha is the base image's own alpha; a threshold when it is
    that alpha through glTF's mask nodes. Anything else needs baking."""
    def is_base_alpha(socket):
        node, output = _source_node(socket)
        return base_node is not None and node == base_node and output.name == 'Alpha'

    if is_base_alpha(alpha):
        return None
    node, _ = _source_node(alpha)
    if node is not None and node.type == 'MATH':
        first, second = node.inputs[0], node.inputs[1]
        if node.operation == 'ROUND' and is_base_alpha(first):
            return 0.5
        if node.operation == 'GREATER_THAN' and is_base_alpha(first) and not second.is_linked:
            return float(second.default_value)
        if node.operation == 'SUBTRACT' and not first.is_linked and first.default_value == 1 and second.is_linked:
            inner, _ = _source_node(second)  # 1 - (alpha < cutoff)
            if (inner.type == 'MATH' and inner.operation == 'LESS_THAN' and is_base_alpha(inner.inputs[0]) and
                    not inner.inputs[1].is_linked):
                return float(inner.inputs[1].default_value)
    raise NeedsBaking(f"{material.name}: linked opacity needs material baking")


def _validate_image(image):
    if image.source not in {'FILE', 'GENERATED'} or (image.source == 'FILE' and image.type != 'IMAGE'):
        raise NeedsBaking(f"{image.name}: this image source needs material baking or a single PNG skin")
    if min(image.size) <= 0 or len(image.pixels) == 0:
        raise ExportError(f"{image.name}: image pixels are unavailable; reload or pack the image")


def _principled(material):
    """The Principled BSDF feeding the active output, or None."""
    if not material or not material.use_nodes:
        return None
    outputs = [n for n in material.node_tree.nodes if n.type == 'OUTPUT_MATERIAL' and n.is_active_output]
    shader, _ = _source_node(outputs[0].inputs['Surface']) if outputs else (None, None)
    return shader if shader is not None and shader.type == 'BSDF_PRINCIPLED' else None


def _resolve_material(material, uv_name):
    """Skins of a material whose textures can be used as authored: source images
    with the mesh's own UVs. Raises NeedsBaking when a channel needs evaluation."""
    uv = _UVSource()
    if material and material.quiver_md5.skins:
        skins = []
        for i, skin in enumerate(material.quiver_md5.skins):
            if skin.diffuse is None:
                raise ExportError(f"{material.name}: skin {i} needs a diffuse image")
            skins.append((_Texture(image=skin.diffuse), _Texture(image=skin.fullbright) if skin.fullbright else None))
    else:
        color = tuple(material.diffuse_color) if material else (0.8, 0.8, 0.8, 1.0)
        diffuse, fullbright, alpha_override, tint, cutoff = None, None, None, None, None
        alpha_node = None
        if material and material.use_nodes:
            shader = _principled(material)
            if shader is None:
                raise NeedsBaking(f"{material.name}: this surface shader needs material baking or explicit MD5 skins")
            base = shader.inputs['Base Color']
            base_node, base_uv, tint = _tinted_image(base, material, uv_name)
            diffuse = base_node.image if base_node else None
            if base_node:
                uv = base_uv
            color = tuple(base.default_value)
            alpha = shader.inputs['Alpha']
            emission = shader.inputs.get('Emission Color') or shader.inputs.get('Emission')
            alpha_node = base_node
            if alpha.is_linked and base_node is None and emission is not None:
                # A plain base colour can take its coverage from the emission image: a lit sign or screen.
                alpha_node = _tinted_image(emission, material, uv_name)[0]
            if alpha.is_linked:
                cutoff = _alpha_cutoff(alpha, alpha_node, material)
            else:
                alpha_override = float(alpha.default_value)
                color = (*color[:3], alpha_override)
            strength = shader.inputs.get('Emission Strength')
            if emission and (strength is None or strength.is_linked or strength.default_value != 0):
                glow_node, glow_uv, glow_tint = _tinted_image(emission, material, uv_name)
                if glow_node:
                    if base_node and glow_uv != uv:
                        raise NeedsBaking(f"{material.name}: emission and base colour use different UVs")
                    uv = glow_uv
                mask = None
                if strength and strength.is_linked:
                    # A strength read from one channel of an image on the surface's own UVs
                    # (an emission mask) scales the glow texel by texel; anything else is baked.
                    mask = _data_image(strength, material, uv_name, uv)
                    if mask is None:
                        raise NeedsBaking(f"{material.name}: linked emission strength needs material baking")
                # A constant strength is part of the glow's colour. The glow is an 8-bit image,
                # so light brighter than white is cut off there, as it is in a bake.
                intensity = float(strength.default_value) if strength and not mask else 1.0
                # The glow's alpha is how much of the surface is there to glow: the engine's lighting
                # weighs emission by it, so a mostly clear card must not shine from all of its area.
                covered_by = alpha_node.image if alpha_override is None and alpha_node is not None else None
                glow_color = tuple(v * intensity for v in emission.default_value[:3])
                if glow_node:
                    if intensity != 1.0:
                        glow_tint = tuple(v * intensity for v in (glow_tint or (1.0, 1.0, 1.0)))
                    fullbright = _Texture(
                        image=glow_node.image, mask=mask, tint=glow_tint, cutoff=cutoff if covered_by else None,
                        alpha=None if covered_by else (1.0 if alpha_override is None else alpha_override),
                        alpha_from=covered_by if covered_by not in (None, glow_node.image) else None)
                elif any(v > 0 for v in glow_color) and covered_by and mask is None:
                    fullbright = _Texture(image=covered_by, fill=glow_color, cutoff=cutoff)
                elif any(v > 0 for v in glow_color):
                    fullbright = _Texture(color=glow_color + (1.0,), mask=mask)
        if diffuse:
            skin = _Texture(image=diffuse, alpha=alpha_override, tint=tint, cutoff=cutoff)
        elif alpha_override is None and alpha_node is not None:
            skin = _Texture(image=alpha_node.image, fill=tuple(color[:3]), cutoff=cutoff)
        else:
            skin = _Texture(color=color)
        skins = [(skin, fullbright)]
    if not 1 <= len(skins) <= 32:
        raise ExportError("vkQuake supports 1 to 32 contiguous skins per surface")
    for pair in skins:
        for texture in pair:
            if texture and texture.image:
                _validate_image(texture.image)
    return _Resolved(tuple(skins), uv)


def _material_skins(material, uv_name):
    return _resolve_material(material, uv_name).skins


# OpenPBR Surface defaults, for leaving unchanged parameters out of the file.
_OPENPBR_DEFAULTS = {
    'base_diffuse_roughness': 0.0, 'specular_color': (1.0, 1.0, 1.0), 'specular_roughness_anisotropy': 0.0,
    'coat_weight': 0.0, 'coat_roughness': 0.0, 'coat_ior': 1.6, 'coat_color': (1.0, 1.0, 1.0),
    'fuzz_weight': 0.0, 'fuzz_roughness': 0.5, 'fuzz_color': (1.0, 1.0, 1.0),
    'subsurface_weight': 0.0, 'transmission_weight': 0.0, 'normal_scale': 1.0,
    'subsurface_radius': 1.0, 'subsurface_radius_scale': (1.0, 0.5, 0.25), 'subsurface_scatter_anisotropy': 0.0,
}


def _data_image(socket, material, uv_name, uv):
    """(image, channel) when a scalar input reads one channel of an image that
    shares the surface's UVs; None otherwise."""
    node, output = _source_node(socket)
    channel = 0
    if node is not None and node.type in {'SEPARATE_COLOR', 'SEPRGB', 'SEPARATE_RGB'}:
        if getattr(node, 'mode', 'RGB') != 'RGB':
            return None
        channel = {'Red': 0, 'Green': 1, 'Blue': 2, 'R': 0, 'G': 1, 'B': 2}.get(output.name)
        socket = node.inputs[0]
    try:
        image, name, image_uv = _image_node(socket, material, uv_name, outputs=('Color', 'Alpha'))
        if image is None or channel is None or image_uv != uv:
            return None
        _validate_image(image.image)
    except ExportError:
        return None
    return image.image, 3 if name == 'Alpha' else channel


def _material_openpbr(material, uv_name, uv, shader_stem, warnings, maps=True):
    """Principled BSDF as an OpenPBR Surface material for vkQuake's r_openpbr.
    Returns a _PBR, or None for a material without a Principled BSDF, which
    keeps the engine's plain shading.

    Base Color is the skin itself and emission the fullbright skin; neither is
    repeated here. With maps False (a baked surface, whose UVs are not the
    source images') linked inputs fall back to their unlinked values."""
    shader = _principled(material)
    if shader is None:
        return None
    lines, ignored, params = [f'// {material.name}: exported from its Principled BSDF'], [], []

    def scalar(name, fallback=None):
        socket = shader.inputs.get(name)
        if socket is None:
            return fallback
        if socket.is_linked:
            ignored.append(name)
        return float(socket.default_value)

    def color(name):
        socket = shader.inputs.get(name)
        if socket is None or not hasattr(socket.default_value, '__len__'):
            return None
        if socket.is_linked:
            ignored.append(name)
        return tuple(float(v) for v in socket.default_value[:3])

    def vector(name):
        socket = shader.inputs.get(name)
        if socket is None or not hasattr(socket.default_value, '__len__'):
            return None
        if socket.is_linked:
            ignored.append(name)
        return tuple(float(v) for v in socket.default_value[:3])

    def emit(name, value):
        default = _OPENPBR_DEFAULTS.get(name)
        if value is None:
            return
        if isinstance(value, tuple):
            if default is None or any(abs(a - b) > 1e-6 for a, b in zip(value, default)):
                lines.append(f'{name} ' + ' '.join(f'{v:.6g}' for v in value))
                params.append((name, value))
        elif default is None or abs(value - default) > 1e-6:
            lines.append(f'{name} {value:.6g}')
            if name != 'normal_scale':  # A map setting, not a surface parameter.
                params.append((name, value))

    channels, multipliers = [1.0, 1.0, 1.0], {}
    for name, parameter, index in (('Roughness', 'specular_roughness', 1), ('Metallic', 'base_metalness', 2)):
        socket = shader.inputs[name]
        source = _data_image(socket, material, uv_name, uv) if maps and socket.is_linked else None
        if source:
            channels[index], multipliers[parameter] = source, 1.0
        else:
            if socket.is_linked:
                ignored.append(name)
            multipliers[parameter] = float(socket.default_value)
    emit('base_metalness', multipliers['base_metalness'])
    emit('specular_roughness', multipliers['specular_roughness'])
    emit('specular_ior', scalar('IOR', 1.5))
    # Blender's level 0.5 is the reflectance of the IOR; OpenPBR's weight 1 is.
    emit('specular_weight', 2.0 * scalar('Specular IOR Level', 0.5))
    emit('specular_color', color('Specular Tint'))
    emit('specular_roughness_anisotropy', scalar('Anisotropic'))
    emit('base_diffuse_roughness', scalar('Diffuse Roughness'))
    emit('coat_weight', scalar('Coat Weight'))
    if scalar('Coat Weight', 0.0) > 0:
        emit('coat_roughness', scalar('Coat Roughness'))
        emit('coat_ior', scalar('Coat IOR'))
        emit('coat_color', color('Coat Tint'))
    emit('fuzz_weight', scalar('Sheen Weight'))
    if scalar('Sheen Weight', 0.0) > 0:
        emit('fuzz_roughness', scalar('Sheen Roughness'))
        emit('fuzz_color', color('Sheen Tint'))
    thickness = scalar('Thin Film Thickness', 0.0)  # nanometres
    if thickness > 0:
        lines += ['thin_film_weight 1', f'thin_film_thickness {thickness / 1000.0:.6g}']
        params += [('thin_film_weight', 1.0), ('thin_film_thickness', thickness / 1000.0)]
        emit('thin_film_ior', scalar('Thin Film IOR'))
    emit('subsurface_weight', scalar('Subsurface Weight'))
    if scalar('Subsurface Weight', 0.0) > 0:
        # Light scattered below the surface takes the base colour and travels
        # the radius its scale gives it. Blender's radius is a distance per
        # colour in metres; the longest is the radius and the rest are its
        # share of it, so red comes out furthest when the artist says so.
        emit('subsurface_color', color('Base Color'))
        radius, scale = vector('Subsurface Radius'), scalar('Subsurface Scale', 0.1)
        if radius and scale is not None:
            lengths = [max(v * scale, 0.0) for v in radius]
            longest = max(lengths)
            if longest > 0:
                emit('subsurface_radius', longest)
                emit('subsurface_radius_scale', tuple(v / longest for v in lengths))
        emit('subsurface_scatter_anisotropy', scalar('Subsurface Anisotropy'))
    emit('transmission_weight', scalar('Transmission Weight'))
    if not material.quiver_md5.casts_shadow:
        lines.append('casts_shadow 0')

    normal, orm, normal_scale = None, None, 1.0
    socket = shader.inputs['Normal']
    if socket.is_linked:
        node, _ = _source_node(socket)
        strength = node.inputs.get('Strength') if node is not None else None
        source = None
        if (maps and node is not None and node.type == 'NORMAL_MAP' and node.space == 'TANGENT' and
                strength is not None and not strength.is_linked):
            source = _data_image(node.inputs['Color'], material, uv_name, uv)
        if source and source[1] == 0:
            normal = _Texture(image=source[0])
            lines.append(f'normal_map {shader_stem}_normal')
            normal_scale = float(strength.default_value)
            emit('normal_scale', normal_scale)
        else:
            ignored.append('Normal')
    if any(not isinstance(channel, float) for channel in channels):
        orm = _Texture(channels=tuple(channels))
        lines.append(f'orm_map {shader_stem}_orm')
    if ignored:
        warnings.add(f"{material.name}: OpenPBR material uses the unlinked value of " + ', '.join(sorted(set(ignored))))
    mapped = frozenset(name for name, index in (('specular_roughness', 1), ('base_metalness', 2))
                       if orm is not None and not isinstance(channels[index], float))
    return _PBR('\n'.join(lines) + '\n', normal, orm, tuple(params), normal_scale, mapped)


def _materialx_text(material, pbr, basename, skin_index, diffuse, glow):
    """The .mtlx document for one skin of a material: its OpenPBR values and the bundle's textures."""
    stem = f'{basename}_{skin_index:02d}_00'
    plain = diffuse.image is None and diffuse.path is None and diffuse.mask is None and diffuse.channels is None
    maps = materialx.Maps(
        base=None if plain else f'{stem}.png',
        # The skin's alpha is coverage unless the exporter wrote a constant into it; baked skins are opaque.
        base_alpha=not plain and diffuse.path is None and diffuse.alpha is None,
        glow=f'{stem}_glow.png' if glow is not None else None,
        normal=f'{basename}_00_00_normal.png' if pbr.normal is not None else None,
        normal_scale=pbr.normal_scale,
        orm=f'{basename}_00_00_orm.png' if pbr.orm is not None else None,
        orm_parameters=pbr.orm_parameters)
    color = diffuse.color if plain and diffuse.color is not None else (1.0, 1.0, 1.0, 1.0)
    opacity = diffuse.alpha if diffuse.alpha is not None else (color[3] if len(color) > 3 else 1.0)
    return materialx.document(material.name, pbr.params, maps,
                              comment=f'{material.name}: exported from its Principled BSDF',
                              base_color=tuple(color[:3]), opacity=opacity)


def _skin_stem(filepath, material, index, prefix):
    override = material.quiver_md5.shader_name.strip() if material else ''
    if override:
        if not re.fullmatch(r'[A-Za-z0-9_-]+', override):
            raise ExportError(f"{material.name}: Texture Stem must contain only letters, digits, underscores, or hyphens")
        basename = override
    else:
        available = 48 - len(prefix) - (1 if prefix else 0)
        suffix = f'_{index:02d}'
        if available <= len(suffix):
            raise ExportError("Game Model Directory is too long for Quake texture paths")
        basename = _slug(filepath.stem)[:available - len(suffix)] + suffix
    shader = f'{prefix}/{basename}' if prefix else basename
    return shader, basename


def _extract(context, objects, filepath, conversion, rig, apply_modifiers, prefix, warnings, material_skins,
             export_materials=True, export_normals=True, export_materialx=True):
    if rig:
        joints, inverses, deform = _skeleton(rig, conversion)
    else:
        joints, inverses, deform = (Joint('origin', -1, (0, 0, 0), (0, 0, 0)),), [], {}
    surfaces, texture_files, skin_counts = [], {}, []
    depsgraph = context.evaluated_depsgraph_get()
    for obj in objects:
        groups = {g.index: deform[g.name] for g in obj.vertex_groups if g.name in deform}
        matrix = conversion @ obj.matrix_world
        determinant = matrix.to_3x3().determinant()
        if abs(determinant) < 1e-12:
            raise ExportError(f"{obj.name}: object has a singular transform")
        evaluated = obj.evaluated_get(depsgraph) if apply_modifiers else None
        mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=depsgraph) if evaluated else obj.data.copy()
        try:
            removed = clean_degenerate_faces(mesh)
            if removed:
                warnings.add(f"{obj.name}: removed {removed} degenerate face(s) from the export copy")
            if not mesh.polygons:
                raise ExportError(f"{obj.name}: mesh has no non-degenerate faces to export")
            mesh.calc_loop_triangles()
            # Corner normals carry custom normals, sharp edges and flat faces as authored.
            corner_normals = mesh.corner_normals if export_normals else None
            normal_matrix = matrix.to_3x3().inverted().transposed()
            # Unconnected image Vector inputs and Texture Coordinate UV nodes
            # use the render UV map, which can differ from the editing map.
            uv_layer = next((layer for layer in mesh.uv_layers if layer.active_render), mesh.uv_layers.active)
            by_material = {}
            for triangle in mesh.loop_triangles:
                if triangle_has_area(mesh, triangle):
                    by_material.setdefault(triangle.material_index, []).append(triangle)
            for material_index, triangles in sorted(by_material.items()):
                material_object = evaluated if evaluated else obj
                material = (material_object.material_slots[material_index].material if material_index < len(material_object.material_slots)
                            else mesh.materials[material_index] if material_index < len(mesh.materials) else None)
                # Evaluated slots include modifier-assigned materials, but their
                # copied custom skin properties may lag edits made since the
                # last dependency-graph update. Read live settings from the ID.
                material = material.original if material else None
                if material is not None and material.quiver_md5.exclude:
                    continue
                uv_name = uv_layer.name if uv_layer else None
                skins, baked_uvs, uv_source = material_skins(obj, mesh, material_index, material, uv_name)
                if baked_uvs is not None and len(baked_uvs) != len(mesh.loops):
                    raise ExportError(f"{obj.name}: generated bake UVs do not match exported mesh topology")
                # Textures are used with the UVs they were authored for: the
                # coordinates are exported as they are, repeats included.
                surface_uv = uv_layer
                if baked_uvs is None and uv_source.uv_map is not None:
                    surface_uv = mesh.uv_layers.get(uv_source.uv_map)
                    if surface_uv is None:
                        raise ExportError(f"{obj.name}: material {material.name} reads missing UV map {uv_source.uv_map}")
                skin_counts.append(len(skins))
                shader, basename = _skin_stem(filepath, material, len(surfaces), prefix)
                extras = {}
                if export_materials and material is not None:
                    pbr = _material_openpbr(material, uv_name, uv_source, f'{shader}_00_00', warnings, maps=baked_uvs is None)
                    if pbr is not None:
                        # The engine looks for the material beside each skin texture.
                        for skin_index, (diffuse, glow) in enumerate(skins):
                            extras[f'{basename}_{skin_index:02d}_00.openpbr'] = _Texture(text=pbr.text)
                            if export_materialx:
                                extras[f'{basename}_{skin_index:02d}_00.mtlx'] = _Texture(
                                    text=_materialx_text(material, pbr, basename, skin_index, diffuse, glow))
                        if pbr.normal:
                            extras[f'{basename}_00_00_normal.png'] = pbr.normal
                        if pbr.orm:
                            extras[f'{basename}_00_00_orm.png'] = pbr.orm
                for name, texture in extras.items():
                    previous = texture_files.get(name)
                    if previous and previous != texture:
                        raise ExportError(f"Texture Stem collision: {basename}; choose a unique stem for each material")
                    texture_files[name] = texture
                for skin_index, (diffuse, glow) in enumerate(skins):
                    for suffix, texture in (('', diffuse), ('_glow', glow)):
                        if texture is None:
                            continue
                        name = f'{basename}_{skin_index:02d}_00{suffix}.png'
                        previous = texture_files.get(name)
                        if previous and previous != texture:
                            raise ExportError(f"Texture Stem collision: {basename}; choose a unique stem for each material")
                        texture_files[name] = texture
                vertices, output_triangles, lookup = [], [], {}
                for triangle in triangles:
                    indices = []
                    points = [matrix @ mesh.vertices[i].co for i in triangle.vertices]
                    if (points[1] - points[0]).cross(points[2] - points[0]).length_squared == 0:
                        continue
                    for loop_index in triangle.loops:
                        vertex_index = mesh.loops[loop_index].vertex_index
                        uv = (tuple(baked_uvs[loop_index]) if baked_uvs is not None else
                              uv_source.apply(surface_uv.data[loop_index].uv))
                        normal = None
                        if corner_normals is not None:
                            direction = normal_matrix @ corner_normals[loop_index].vector
                            if direction.length_squared > 0:
                                direction.normalize()
                            else:
                                direction = (matrix.to_3x3() @ mesh.polygons[triangle.polygon_index].normal).normalized()
                            normal = tuple(round(value, 6) for value in direction)
                        key = (vertex_index, uv, normal)
                        if key not in lookup:
                            vertex = mesh.vertices[vertex_index]
                            position = matrix @ vertex.co
                            weights = (_weights(obj, vertex, position, inverses, groups, warnings) if rig else
                                       (Weight(0, 1.0, tuple(position)),))
                            lookup[key] = len(vertices)
                            vertices.append(Vertex((uv[0], 1.0 - uv[1]), weights, normal))
                        indices.append(lookup[key])
                    if determinant > 0:
                        indices[1], indices[2] = indices[2], indices[1]
                    output_triangles.append(tuple(indices))
                name = f'{obj.name}:{material.name if material else material_index}'
                surfaces.extend(split_surface(Surface(name, shader, tuple(vertices), tuple(output_triangles))))
        finally:
            if evaluated:
                evaluated.to_mesh_clear()
            else:
                bpy.data.meshes.remove(mesh)
    if len(set(skin_counts)) > 1:
        raise ExportError("All surfaces must define the same number of skins; add matching variants to each material")
    if not surfaces:
        raise ExportError("Every face uses a material that is left out of the export")
    return Model(joints, tuple(surfaces)), texture_files


def _solid_png(path, color):
    def srgb(value):
        value = min(1.0, max(0.0, value))
        return value * 12.92 if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055

    if len(color) != 4 or not all(math.isfinite(v) for v in color):
        raise ExportError("Material color must contain four finite values")
    rgba = bytes(round(srgb(v) * 255) for v in color[:3]) + bytes([round(min(1, max(0, color[3])) * 255)])

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>2I5B', 1, 1, 8, 6, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(b'\x00' + rgba)) + chunk(b'IEND', b''))


def _image_pixels(image):
    """Rows of RGBA floats, bottom row first, in the image's own encoding."""
    import numpy
    pixels = numpy.empty(len(image.pixels), dtype=numpy.float32)
    image.pixels.foreach_get(pixels)
    return pixels.reshape(image.size[1], image.size[0], 4)


def _resized(pixels, width, height):
    """Rows of pixels at another size, by nearest texel."""
    import numpy
    if pixels.shape[:2] == (height, width):
        return pixels
    rows = (numpy.arange(height) * pixels.shape[0] // height).clip(0, pixels.shape[0] - 1)
    columns = (numpy.arange(width) * pixels.shape[1] // width).clip(0, pixels.shape[1] - 1)
    return pixels[rows][:, columns]


def _save_data_map(path, channels):
    """Pack image channels and constants into the R, G and B of one data PNG."""
    import numpy
    images = [entry[0] for entry in channels if not isinstance(entry, float)]
    width, height = images[0].size
    packed = numpy.ones((height, width, 4), dtype=numpy.float32)
    for index, entry in enumerate(channels):
        if isinstance(entry, float):
            packed[..., index] = min(1.0, max(0.0, entry))
            continue
        image, channel = entry
        _validate_image(image)
        packed[..., index] = _resized(_image_pixels(image), width, height)[..., channel]
    temporary = bpy.data.images.new('__quiver_md5_export', width=width, height=height, alpha=True)
    try:
        temporary.colorspace_settings.name = 'Non-Color'
        temporary.alpha_mode = 'STRAIGHT'
        temporary.pixels.foreach_set(packed.ravel())
        temporary.file_format = 'PNG'
        temporary.filepath_raw = str(path)
        temporary.save()
    finally:
        bpy.data.images.remove(temporary)
    if not path.is_file():
        raise ExportError(f"Failed to save data map {path.name}")


def _tint_pixels(pixels, tint, encoded):
    """Multiply colours by a scene-linear factor: one number for each of R, G and B,
    or one array of them with a value per pixel. Byte images hold sRGB values."""
    import numpy
    rgb = pixels[0::4], pixels[1::4], pixels[2::4]
    for channel, value in zip(rgb, tint):
        value = numpy.asarray(value, dtype=numpy.float32)
        if not encoded:
            channel *= value
            continue
        linear = numpy.where(channel <= 0.04045, channel / 12.92, ((channel + 0.055) / 1.055) ** 2.4) * value
        channel[:] = numpy.where(linear <= 0.0031308, linear * 12.92, 1.055 * numpy.clip(linear, 0, None) ** (1 / 2.4) - 0.055)


def _mask_values(mask, width, height):
    """One value per pixel of a width x height image, from a channel of the mask image."""
    import numpy
    image, channel = mask
    _validate_image(image)
    values = _resized(_image_pixels(image), width, height)[..., channel]
    return numpy.clip(numpy.nan_to_num(values), 0, None).ravel()


def _save_masked_color(path, color, mask):
    """A constant scene-linear colour times a mask channel, as an sRGB PNG the size of the mask."""
    import numpy
    if len(color) != 4 or not all(math.isfinite(v) for v in color):
        raise ExportError("Material color must contain four finite values")
    width, height = mask[0].size
    pixels = numpy.ones(width * height * 4, dtype=numpy.float32)
    values = _mask_values(mask, width, height)
    for index in range(3):
        linear = max(0.0, color[index]) * values
        pixels[index::4] = numpy.where(linear <= 0.0031308, linear * 12.92, 1.055 * linear ** (1 / 2.4) - 0.055)
    temporary = bpy.data.images.new('__quiver_md5_export', width=width, height=height, alpha=True)
    try:
        temporary.alpha_mode = 'STRAIGHT'
        temporary.pixels.foreach_set(pixels)
        temporary.file_format = 'PNG'
        temporary.filepath_raw = str(path)
        temporary.save()
    finally:
        bpy.data.images.remove(temporary)
    if not path.is_file():
        raise ExportError(f"Failed to save emission texture {path.name}")


def _save_texture(path, texture):
    if texture.text is not None:
        path.write_text(texture.text, encoding='utf-8', newline='\n')
        return
    if texture.channels is not None:
        _save_data_map(path, texture.channels)
        return
    if texture.path is not None:
        shutil.copyfile(texture.path, path)
        return
    if texture.image is None and texture.mask is None:
        _solid_png(path, texture.color)
        return
    if texture.image is None:
        _save_masked_color(path, texture.color, texture.mask)
        return
    source = texture.image
    # Copy pixels explicitly: Image.copy() can omit unsaved edits to the buffer.
    # Keeping the source image untouched also preserves packed/filepath state.
    import numpy
    pixels = numpy.empty(len(source.pixels), dtype=numpy.float32)
    source.pixels.foreach_get(pixels)
    encoded = not source.is_float and source.colorspace_settings.name == 'sRGB'
    if texture.fill is not None:
        if len(texture.fill) != 3 or not all(math.isfinite(v) for v in texture.fill):
            raise ExportError(f"{source.name}: fill colour must be three finite values")
        for index, value in enumerate(texture.fill):
            value = max(0.0, value)
            if encoded:
                value = value * 12.92 if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055
            pixels[index::4] = min(1.0, value)
    if texture.tint is not None:
        if len(texture.tint) != 3 or not all(math.isfinite(v) and v >= 0 for v in texture.tint):
            raise ExportError(f"{source.name}: colour factor must be three finite, non-negative values")
        _tint_pixels(pixels, texture.tint, encoded)
    if texture.mask is not None:
        _tint_pixels(pixels, (_mask_values(texture.mask, source.size[0], source.size[1]),) * 3, encoded)
    if texture.alpha_from is not None:
        pixels[3::4] = _mask_values((texture.alpha_from, 3), source.size[0], source.size[1])
    if texture.cutoff is not None:
        if not math.isfinite(texture.cutoff):
            raise ExportError(f"{source.name}: alpha cutoff must be finite")
        pixels[3::4] = (pixels[3::4] >= texture.cutoff).astype(numpy.float32)
    if texture.alpha is not None:
        if not math.isfinite(texture.alpha) or not 0 <= texture.alpha <= 1:
            raise ExportError(f"{source.name}: opacity must be finite and between zero and one")
        pixels[3::4] = texture.alpha
    temporary = bpy.data.images.new('__quiver_md5_export', width=source.size[0], height=source.size[1],
                                    alpha=True, float_buffer=source.is_float)
    try:
        temporary.colorspace_settings.name = source.colorspace_settings.name
        temporary.alpha_mode = source.alpha_mode
        temporary.pixels.foreach_set(pixels)
        temporary.file_format = 'PNG'
        temporary.filepath_raw = str(path)
        temporary.save()
    finally:
        bpy.data.images.remove(temporary)
    if not path.is_file():
        raise ExportError(f"Failed to save image {source.name}")


def _previous_textures(filepath, manifest_name):
    manifest = filepath.parent / manifest_name
    if not manifest.exists():
        return set()
    try:
        if manifest.stat().st_size > 1024 * 1024:
            raise ValueError('oversized manifest')
        data = json.loads(manifest.read_text(encoding='utf-8'))
        names = data['textures']
        if (data['version'] != 1 or data['mesh'] != filepath.name or not isinstance(names, list) or
                not all(isinstance(name, str) and
                        re.fullmatch(r'[A-Za-z0-9_-]+_[0-9]{2}_00(?:(?:_glow|_normal|_orm)?\.png|\.openpbr|\.mtlx)', name)
                        for name in names)):
            raise ValueError('invalid manifest')
        return set(names)
    except (KeyError, TypeError, ValueError) as exc:
        raise ExportError(f"Invalid export ownership file {manifest}; move it aside before exporting") from exc


def _check_texture_ownership(filepath, manifest_name, names):
    for other in filepath.parent.glob('.*.md5mesh.quiver.json'):
        if other.name == manifest_name:
            continue
        other_mesh = other.name[1:-len('.quiver.json')]
        overlap = names & _previous_textures(filepath.parent / other_mesh, other.name)
        if overlap:
            raise ExportError(f"Texture {min(overlap)} belongs to {other_mesh}; choose unique Texture Stems for this model")


def _publish(staging, target, names, obsolete=()):
    backups, installed = [], []
    try:
        for name in [*sorted(obsolete), *names]:
            destination = target / name
            if destination.exists():
                if not destination.is_file() or destination.is_symlink():
                    raise ExportError(f"Cannot replace non-regular file: {destination}")
                backup = staging / ('backup_' + str(len(backups)))
                os.replace(destination, backup)
                backups.append((backup, destination))
            if name not in obsolete:
                os.replace(staging / name, destination)
                installed.append(destination)
    except Exception:
        for path in reversed(installed):
            path.unlink(missing_ok=True)
        for backup, destination in reversed(backups):
            os.replace(backup, destination)
        raise


def export(context, filepath, *, selected_only=True, scale=1.0, forward_axis='NEG_Y',
           export_rig=False, apply_modifiers=True, texture_prefix='progs', copy_textures=True,
           bake_mode='OFF', bake_size=2048, bake_margin=8, bake_samples=16,
           bake_uv_mode='AUTO', bake_size_mode='AUTO', bake_texel_density=DEFAULT_DENSITY,
           bake_min_size=64, bake_max_size=2048, force_rebake=False, bake_cache_dir='',
           export_materials=True, export_normals=True, export_materialx=True):
    """Write .md5mesh, one-frame .md5anim, and adjacent Quake-named PNG skins.

    ``texture_prefix`` describes the eventual directory inside the game/mod;
    it never changes the disk destination selected in the file browser.

    Materials export as authored by default: source images with the mesh's own
    UVs, which may repeat outside the 0-1 tile. ``export_materials`` also writes
    each Principled BSDF as an OpenPBR material (.openpbr) with its normal and
    roughness/metalness maps, and ``export_materialx`` the same material as a
    MaterialX 1.39 document (.mtlx) for other tools. Baking is the legacy path
    for materials that have no source image: AUTO bakes those onto generated
    UVs, ALWAYS bakes all.
    Explicit per-material skin lists always take precedence over baking.

    ``bake_size_mode`` AUTO sizes each bake from its surface area at
    ``bake_texel_density`` pixels per game unit, between the min and max sizes;
    FIXED uses ``bake_size``. A material's Bake Size override beats both.
    Finished bakes are reused from ``bake_cache_dir`` (default: the user cache)
    unless their inputs changed or ``force_rebake`` is set.
    """
    if bake_mode not in {'AUTO', 'ALWAYS', 'OFF'}:
        raise ExportError("Material Baking must be AUTO, ALWAYS, or OFF")
    if bake_uv_mode not in {'AUTO', 'EXISTING'}:
        raise ExportError("Bake UVs must be AUTO or EXISTING")
    policy = SizePolicy(bake_size_mode, bake_size, bake_texel_density, bake_min_size, bake_max_size)
    for value, low, high, label in ((bake_margin, 0, 64, 'Bake Margin'),
                                    (bake_samples, 1, 256, 'Bake Samples')):
        if isinstance(value, bool) or not isinstance(value, int) or not low <= value <= high:
            raise ExportError(f"{label} must be an integer between {low} and {high}")
    warnings = set()
    with ExitStack() as resources:
        baker = None

        def open_session():
            from .baking import BakeSession
            return resources.enter_context(BakeSession(context, size=bake_size, samples=bake_samples,
                                                       margin=min(bake_margin, bake_size // 2)))

        def save_png(path, image, alpha):
            _save_texture(path, _Texture(image=image, alpha=alpha))

        def material_skins(obj, mesh, material_index, material, uv_name):
            nonlocal baker
            if material and material.quiver_md5.skins:
                if uv_name is None:
                    raise ExportError(f"{obj.name}: explicit skin images require an existing UV map")
                return _material_skins(material, uv_name), None, _UVSource()
            if uv_name is None and (bake_mode == 'OFF' or bake_uv_mode == 'EXISTING'):
                raise ExportError(f"{obj.name}: add and unwrap a UV map or enable Automatic Bake UVs")
            if uv_name is not None and (bake_mode != 'ALWAYS' or not material or not material.use_nodes):
                try:
                    resolved = _resolve_material(material, uv_name)
                    return resolved.skins, None, resolved.uv
                except NeedsBaking:
                    if bake_mode == 'OFF':
                        raise
            if not copy_textures:
                raise ExportError("Enable Export PNG Skins to bake materials")
            if baker is None:
                from .bake_manager import SurfaceBaker
                root = (Path(bpy.path.abspath(bake_cache_dir)).expanduser() if bake_cache_dir
                        else bake_cache.default_directory())
                scratch = resources.enter_context(tempfile.TemporaryDirectory(prefix='quiver-md5-bake-'))
                baker = SurfaceBaker(context, open_session, bake_cache.BakeCache(root), policy, Path(scratch), save_png,
                                     margin=bake_margin, samples=bake_samples, uv_mode=bake_uv_mode,
                                     apply_modifiers=apply_modifiers, scale=scale, force=force_rebake)
            baked = baker.bake(obj, mesh, material_index, material, uv_name)
            return (((_Texture(path=baked.diffuse), _Texture(path=baked.glow) if baked.glow else None),), baked.uvs,
                    _UVSource())

        result = _export_bundle(context, filepath, selected_only, scale, forward_axis, export_rig,
                                apply_modifiers, texture_prefix, copy_textures, material_skins, warnings,
                                export_materials and copy_textures, export_normals, export_materialx)
        if baker is None:
            return result
        return replace(result, warnings=tuple(sorted({*result.warnings, *baker.finish()})), bakes=tuple(baker.records))


def _export_bundle(context, filepath, selected_only, scale, forward_axis, export_rig,
                   apply_modifiers, texture_prefix, copy_textures, material_skins, warnings, export_materials=True,
                   export_normals=True, export_materialx=True):
    if context.mode != 'OBJECT':
        raise ExportError("Switch to Object Mode before exporting")
    if not filepath:
        raise ExportError("Choose an MD5 export filename")
    filepath = Path(bpy.path.abspath(str(filepath))).expanduser().absolute().with_suffix('.md5mesh')
    if len(filepath.name.encode('utf-8')) + len(_prefix(texture_prefix).encode('ascii')) + 1 > 63:
        raise ExportError("Model game path exceeds Quake's 63-byte limit; shorten the filename or game directory")
    candidates = context.selected_objects if selected_only else context.view_layer.objects
    objects = sorted((obj for obj in candidates if obj.type == 'MESH'), key=lambda obj: obj.name_full)
    if not objects:
        raise ExportError("Select at least one mesh to export" if selected_only else "No meshes in the current view layer")
    prefix, conversion = _prefix(texture_prefix), _conversion(scale, forward_axis)
    rig = _rig_for(objects) if export_rig else None
    states = []
    try:
        if rig:
            for obj in objects:
                for modifier in obj.modifiers:
                    if modifier.type == 'ARMATURE':
                        states.append((modifier, modifier.show_viewport))
                        modifier.show_viewport = False
            context.view_layer.update()
        model, texture_files = _extract(context, objects, filepath, conversion, rig, apply_modifiers,
                                        prefix, warnings, material_skins, export_materials, export_normals,
                                        export_materialx)
        mesh_text = md5.mesh_text(model)
        anim_text = md5.bind_animation_text(model)
    finally:
        for modifier, enabled in states:
            modifier.show_viewport = enabled
        if states:
            context.view_layer.update()
    # Validate and serialize before touching existing output. Stage all image
    # conversions as well; publishing restores old files if a replacement fails.
    filepath.parent.mkdir(parents=True, exist_ok=True)
    manifest_name = f'.{filepath.name}.quiver.json'
    obsolete = _previous_textures(filepath, manifest_name) - texture_files.keys() if copy_textures else set()
    if copy_textures:
        _check_texture_ownership(filepath, manifest_name, set(texture_files) | obsolete)
    with tempfile.TemporaryDirectory(prefix='.quiver-md5-', dir=filepath.parent) as directory:
        staging = Path(directory)
        names = []
        if copy_textures:
            for name, texture in sorted(texture_files.items()):
                _save_texture(staging / name, texture)
                names.append(name)
            manifest = {'version': 1, 'mesh': filepath.name, 'textures': sorted(texture_files)}
            (staging / manifest_name).write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
            names.append(manifest_name)
        else:
            warnings.add("PNG export disabled; install matching diffuse/fullbright files for the shader paths")
        animation_name = filepath.with_suffix('.md5anim').name
        (staging / animation_name).write_text(anim_text, encoding='utf-8', newline='\n')
        (staging / filepath.name).write_text(mesh_text, encoding='utf-8', newline='\n')
        names.extend((animation_name, filepath.name))
        _publish(staging, filepath.parent, names, obsolete)
    return ExportResult(str(filepath), len(model.surfaces), sum(len(s.vertices) for s in model.surfaces),
                        sum(len(s.triangles) for s in model.surfaces), len(texture_files) if copy_textures else 0,
                        tuple(sorted(warnings)))
