# SPDX-License-Identifier: GPL-2.0-or-later
"""MaterialX 1.39 documents for exported materials, for tools other than the engine.

Blender-independent. Each document is one OpenPBR Surface material made of the
same values as the .openpbr file beside it, reading the bundle's own textures
by their file names, so it works from the folder it is in. The mapping from
Blender follows Blender's own MaterialX export: Emission Strength is
emission_luminance, twice Specular IOR Level is specular_weight, the base
image's alpha is geometry_opacity.
"""

from dataclasses import dataclass
import math
import re
from xml.sax.saxutils import quoteattr

# OpenPBR parameters that are colours; every other one this writer is given is a float.
_COLORS = {'base_color', 'specular_color', 'transmission_color', 'transmission_scatter', 'subsurface_color',
           'subsurface_radius_scale', 'fuzz_color', 'coat_color', 'emission_color'}


@dataclass(frozen=True)
class Maps:
    """The images a material reads, by file name beside the document."""
    base: str | None = None  # The skin; None: base_color is constant.
    base_alpha: bool = False  # The skin's alpha is geometry_opacity.
    glow: str | None = None  # The fullbright, as emission_color at luminance 1.
    normal: str | None = None  # Tangent-space normal map.
    normal_scale: float = 1.0
    orm: str | None = None  # Green roughness, blue metalness.
    orm_parameters: frozenset = frozenset()  # Which of specular_roughness, base_metalness the ORM map gives.


def _number(value):
    if not math.isfinite(value):
        raise ValueError(f"MaterialX values must be finite, not {value}")
    return format(value, '.6g') if value else '0'


def _value(value):
    return ', '.join(_number(v) for v in value) if isinstance(value, tuple) else _number(value)


def element_name(text):
    """A valid MaterialX element name made from any text."""
    name = re.sub(r'[^A-Za-z0-9_]', '_', text) or 'material'
    return name if re.match(r'[A-Za-z_]', name) else f'M_{name}'


def _comment(text):
    # '--' may not appear inside an XML comment, nor may it end with '-'.
    return re.sub(r'-(?=-)', '- ', text).rstrip('-').replace('\n', ' ')


class _Builder:
    def __init__(self):
        self.lines = []

    def node(self, category, name, type_, inputs):
        self.lines.append(f'  <{category} name="{name}" type="{type_}">')
        for input_name, input_type, value, nodename, extra in inputs:
            source = f'nodename="{nodename}"' if nodename else f'value={quoteattr(value)}'
            self.lines.append(f'    <input name="{input_name}" type="{input_type}" {source}{extra} />')
        self.lines.append(f'  </{category}>')


def document(name, params, maps=Maps(), comment=None, base_color=(1.0, 1.0, 1.0), opacity=1.0):
    """The text of a .mtlx file holding one material.

    ``params`` are (OpenPBR name, value) pairs as the .openpbr file has them,
    maps left out. ``base_color`` and ``opacity`` are used where ``maps`` has no
    base image (a plain-coloured skin); colours are scene-linear Rec. 709.
    ``opacity`` is also used for a base image whose alpha is not coverage.
    """
    material = element_name(name)
    shader = f'{material}_shader'
    build = _Builder()
    inputs = []  # The shader's inputs, in order.

    def connect(input_name, input_type, nodename):
        inputs.append((input_name, input_type, None, nodename, ''))

    def constant(input_name, value):
        input_type = 'color3' if input_name in _COLORS else 'float'
        if input_type == 'color3' and not isinstance(value, tuple):
            value = (value,) * 3
        inputs.append((input_name, input_type, _value(value), None, ''))

    def image(node_name, type_, file, color=False):
        extra = ' colorspace="srgb_texture"' if color else ''
        build.node('image', node_name, type_, [('file', 'filename', file, None, extra)])

    if maps.base:
        if maps.base_alpha:
            image('base_image', 'color4', maps.base, color=True)
            build.node('convert', 'base_rgb', 'color3', [('in', 'color4', None, 'base_image', '')])
            build.node('extract', 'base_alpha', 'float', [('in', 'color4', None, 'base_image', ''),
                                                          ('index', 'integer', '3', None, '')])
            connect('base_color', 'color3', 'base_rgb')
        else:
            image('base_image', 'color3', maps.base, color=True)
            connect('base_color', 'color3', 'base_image')
    else:
        constant('base_color', tuple(base_color))

    mapped = set()
    if maps.orm:
        image('orm_image', 'vector3', maps.orm)
        for parameter, channel in (('specular_roughness', 1), ('base_metalness', 2)):
            if parameter in maps.orm_parameters:
                # The .openpbr number multiplies the channel; the exporter maps a channel only with it at 1.
                node_name = parameter.split('_')[-1]
                build.node('extract', node_name, 'float', [('in', 'vector3', None, 'orm_image', ''),
                                                           ('index', 'integer', str(channel), None, '')])
                connect(parameter, 'float', node_name)
                mapped.add(parameter)
    for parameter, value in params:
        if parameter not in mapped:
            constant(parameter, value)

    if maps.glow:
        image('glow_image', 'color3', maps.glow, color=True)
        connect('emission_color', 'color3', 'glow_image')
        constant('emission_luminance', 1.0)

    if maps.base and maps.base_alpha:
        connect('geometry_opacity', 'float', 'base_alpha')
    elif opacity < 1.0:
        constant('geometry_opacity', opacity)

    if maps.normal:
        image('normal_image', 'vector3', maps.normal)
        normal_inputs = [('in', 'vector3', None, 'normal_image', '')]
        if maps.normal_scale != 1.0:
            normal_inputs.append(('scale', 'float', _number(maps.normal_scale), None, ''))
        build.node('normalmap', 'normal_map', 'vector3', normal_inputs)
        connect('geometry_normal', 'vector3', 'normal_map')

    build.node('open_pbr_surface', shader, 'surfaceshader', inputs)
    build.node('surfacematerial', material, 'material', [('surfaceshader', 'surfaceshader', None, shader, '')])
    head = ['<?xml version="1.0" encoding="UTF-8"?>', '<materialx version="1.39" colorspace="lin_rec709">']
    if comment:
        head.append(f'  <!-- {_comment(comment)} -->')
    return '\n'.join(head + build.lines + ['</materialx>', ''])
