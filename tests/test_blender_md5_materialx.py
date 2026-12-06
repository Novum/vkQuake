#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""MaterialX writer tests; no Blender installation is needed. The Blender export
test also checks the written files against MaterialX's own library.

Run with: python3 -m unittest discover -s tests -p test_blender_md5_materialx.py
"""

import importlib.util
from pathlib import Path
import sys
import types
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
PACKAGE_PATH = ROOT / "Tools/blender/io_export_quiver_md5"
PACKAGE_NAME = "quiver_md5_materialx_test"
package = types.ModuleType(PACKAGE_NAME)
package.__path__ = [str(PACKAGE_PATH)]
sys.modules[PACKAGE_NAME] = package
spec = importlib.util.spec_from_file_location(f"{PACKAGE_NAME}.materialx", PACKAGE_PATH / "materialx.py")
materialx = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = materialx
spec.loader.exec_module(materialx)


def parsed(text):
    root = ET.fromstring(text.encode("utf-8"))
    nodes = {element.get("name"): element for element in root}
    return root, nodes


def inputs(element):
    return {item.get("name"): item for item in element.findall("input")}


class MaterialXWriterTest(unittest.TestCase):
    def test_textured_material(self):
        maps = materialx.Maps(base="crate_00_00_00.png", base_alpha=True, glow="crate_00_00_00_glow.png",
                              normal="crate_00_00_normal.png", normal_scale=0.5, orm="crate_00_00_orm.png",
                              orm_parameters=frozenset({"specular_roughness"}))
        params = (("base_metalness", 0.25), ("specular_roughness", 1.0), ("specular_ior", 1.45),
                  ("specular_weight", 1.0), ("coat_weight", 0.5), ("coat_color", (1.0, 0.5, 0.25)))
        root, nodes = parsed(materialx.document("Old crate -- painted", params, maps, comment="a -- b-"))
        self.assertEqual((root.tag, root.get("version"), root.get("colorspace")), ("materialx", "1.39", "lin_rec709"))
        material = nodes["Old_crate____painted"]
        self.assertEqual((material.tag, material.get("type")), ("surfacematerial", "material"))
        shader = nodes[inputs(material)["surfaceshader"].get("nodename")]
        self.assertEqual((shader.tag, shader.get("type")), ("open_pbr_surface", "surfaceshader"))
        given = inputs(shader)
        # The skin: colour through convert, coverage from its alpha.
        self.assertEqual(nodes[given["base_color"].get("nodename")].tag, "convert")
        alpha = nodes[given["geometry_opacity"].get("nodename")]
        self.assertEqual((alpha.tag, inputs(alpha)["index"].get("value")), ("extract", "3"))
        image = nodes[inputs(alpha)["in"].get("nodename")]
        self.assertEqual(inputs(image)["file"].get("value"), "crate_00_00_00.png")
        self.assertEqual(inputs(image)["file"].get("colorspace"), "srgb_texture")
        # Roughness from the ORM map's green; metalness stays a number.
        roughness = nodes[given["specular_roughness"].get("nodename")]
        self.assertEqual(inputs(roughness)["index"].get("value"), "1")
        self.assertIsNone(inputs(nodes["orm_image"])["file"].get("colorspace"))  # data, not colour
        self.assertEqual(given["base_metalness"].get("value"), "0.25")
        self.assertEqual(given["coat_color"].get("type"), "color3")
        self.assertEqual(given["coat_color"].get("value"), "1, 0.5, 0.25")
        # The fullbright glows at luminance 1, as Blender's Emission Strength 1.
        self.assertEqual(inputs(nodes[given["emission_color"].get("nodename")])["file"].get("value"),
                         "crate_00_00_00_glow.png")
        self.assertEqual(given["emission_luminance"].get("value"), "1")
        normal = nodes[given["geometry_normal"].get("nodename")]
        self.assertEqual((normal.tag, inputs(normal)["scale"].get("value")), ("normalmap", "0.5"))
        self.assertNotIn("metalness", nodes)  # no extract for an unmapped channel
        comment = materialx.document("x", (), comment="a -- b-")
        self.assertIn("<!-- a - - b -->", comment)

    def test_plain_colour_and_constant_opacity(self):
        _, nodes = parsed(materialx.document("9 lives", (("specular_roughness", 0.3),),
                                             base_color=(0.5, 0.25, 1.0), opacity=0.5))
        shader = inputs(nodes["M_9_lives_shader"])
        self.assertEqual(shader["base_color"].get("value"), "0.5, 0.25, 1")
        self.assertEqual(shader["geometry_opacity"].get("value"), "0.5")
        self.assertEqual(sorted(element.tag for element in nodes.values()), ["open_pbr_surface", "surfacematerial"])
        # An image skin whose alpha the exporter set to a constant keeps that constant.
        _, nodes = parsed(materialx.document("m", (), materialx.Maps(base="m_00_00_00.png"), opacity=0.25))
        self.assertEqual(inputs(nodes["m_shader"])["geometry_opacity"].get("value"), "0.25")
        self.assertEqual(nodes["base_image"].get("type"), "color3")


if __name__ == "__main__":
    unittest.main()
