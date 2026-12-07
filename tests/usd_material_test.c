/* USD layers (text and binary) read as OpenPBR materials. The fixtures in
 * tests/fixtures/usd are ambientCG's Fence008A layers (CC0), as published,
 * and a Blender 5.4 export with "MaterialX network" on, in both formats. */
#include "usd.h"
#include "usd_material.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *fixtures;

static char *read_fixture (const char *name, size_t *length)
{
	char path[1024];
	snprintf (path, sizeof (path), "%s/%s", fixtures, name);
	FILE *file = fopen (path, "rb");
	if (!file) { fprintf (stderr, "missing fixture %s\n", path); exit (1); }
	fseek (file, 0, SEEK_END);
	const long size = ftell (file);
	fseek (file, 0, SEEK_SET);
	char *data = malloc ((size_t)size + 1);
	assert (data && fread (data, 1, (size_t)size, file) == (size_t)size);
	fclose (file);
	data[size] = 0;
	*length = (size_t)size;
	return data;
}

static bool near (float a, float b)
{
	return fabsf (a - b) < 1e-4f;
}

static void parse_fixture (const char *name, const char *source_path, openpbr_params_t *params, materialx_maps_t *maps)
{
	size_t length;
	char *data = read_fixture (name, &length);
	char error[256] = "";
	if (!UsdMaterial_Parse (data, length, source_path, params, maps, error, sizeof (error)))
	{
		fprintf (stderr, "%s: %s\n", name, error);
		assert (!"the fixture should read");
	}
	free (data);
}

/* ambientCG: a UsdPreviewSurface whose inputs come from UsdUVTexture
 * readers, single values from their r output. Both formats give the same. */
static void test_fence (void)
{
	openpbr_params_t text_params, binary_params;
	materialx_maps_t text_maps, binary_maps;
	parse_fixture ("Fence008A_4K-JPG.usda", "textures/Fence008A_4K-JPG.usda", &text_params, &text_maps);
	parse_fixture ("Fence008A_4K-JPG.usdc", "textures/Fence008A_4K-JPG.usdc", &binary_params, &binary_maps);
	assert (!strcmp (text_maps.base_color, "textures/Fence008A_4K_Color"));
	assert (!strcmp (text_maps.normal, "textures/Fence008A_4K_NormalGL"));
	assert (!strcmp (text_maps.roughness, "textures/Fence008A_4K_Roughness") && text_maps.roughness_channel == 0);
	assert (!strcmp (text_maps.metalness, "textures/Fence008A_4K_Metalness") && text_maps.metalness_channel == 0);
	assert (!strcmp (text_maps.opacity, "textures/Fence008A_4K_Opacity"));
	assert (!strcmp (text_maps.displacement, "textures/Fence008A_4K_Displacement"));
	assert (!text_maps.occlusion[0] && !text_maps.emission[0]);
	assert (!strcmp (text_params.normal_map, "textures/Fence008A_4K_NormalGL"));
	assert (!strcmp (text_params.height_map, "textures/Fence008A_4K_Displacement"));
	/* A mapped value's multiplier is one: the packed map holds it. */
	assert (text_params.specular_roughness == 1 && text_params.base_metalness == 1);
	assert (text_params.emission_luminance == 0);
	assert (!memcmp (&text_maps, &binary_maps, sizeof (text_maps)));
	assert (!memcmp (&text_params, &binary_params, sizeof (text_params)));
}

/* Blender writes a MaterialX network (OpenPBR, a node graph, image nodes and
 * extract nodes) beside a preview one; the MaterialX one is read. Its
 * textures are in a folder beside the layer. */
static void test_blender (void)
{
	static const char *const files[] = {"brick.usda", "brick.usdc"};
	openpbr_params_t first_params;
	materialx_maps_t first_maps;
	for (int i = 0; i < 2; ++i)
	{
		openpbr_params_t params;
		materialx_maps_t maps;
		parse_fixture (files[i], "textures/props/brick", &params, &maps);
		assert (!strcmp (maps.base_color, "textures/props/textures/brick_color"));
		assert (!strcmp (maps.normal, "textures/props/textures/brick_normal"));
		assert (!strcmp (maps.roughness, "textures/props/textures/brick_rough") && maps.roughness_channel == 0);
		assert (!strcmp (maps.metalness, "textures/props/textures/brick_metal") && maps.metalness_channel == 0);
		assert (near (params.emission_color[0], 1) && near (params.emission_color[1], 0.5f) && near (params.emission_color[2], 0.25f));
		assert (near (params.emission_luminance, 3));
		assert (near (params.specular_ior, 1.45f));
		if (!i) { first_params = params; first_maps = maps; continue; }
		assert (!memcmp (&maps, &first_maps, sizeof (maps)));
		assert (!memcmp (&params, &first_params, sizeof (params)));
	}
}

static bool parse_text (const char *text, const char *source_path, openpbr_params_t *params, materialx_maps_t *maps, char *error)
{
	return UsdMaterial_Parse (text, strlen (text), source_path, params, maps, error, 256);
}

/* A preview network written by hand: the material named as the file is
 * chosen, channels come from a texture's r, g and b outputs, a NodeGraph's
 * output and interface input are followed, asset paths are relative to the
 * layer, and the emission colour is split into colour and strength. */
static void test_preview (void)
{
	static const char text[] =
		"#usda 1.0\n"
		"(\n  defaultPrim = \"Root\"\n  metersPerUnit = 1\n)\n"
		"def Xform \"Root\" {\n"
		"  def Material \"Other\" {\n"
		"    token outputs:surface.connect = </Root/Other/Surface.outputs:surface>\n"
		"    def Shader \"Surface\" { uniform token info:id = \"UsdPreviewSurface\"\n"
		"      color3f inputs:diffuseColor = (1, 0, 0)\n      token outputs:surface } }\n"
		"  def Material \"Wood\" (\n    doc = \"\"\"a material, (with) [brackets] in its doc\"\"\"\n  ) {\n"
		"    token outputs:surface.connect = </Root/Wood/Surface.outputs:surface>\n"
		"    def Shader \"Surface\" {\n"
		"      uniform token info:id = \"UsdPreviewSurface\"\n"
		"      color3f inputs:emissiveColor = (2, 1, 0)\n"
		"      float inputs:roughness.connect = </Root/Wood/Orm.outputs:g>\n"
		"      float inputs:metallic.connect = </Root/Wood/Graph.outputs:metal>\n"
		"      float inputs:occlusion.connect = </Root/Wood/Orm.outputs:r>\n"
		"      normal3f inputs:normal.connect = </Root/Wood/Normal.outputs:rgb>\n"
		"      float inputs:opacity.connect = </Root/Wood/Graph.outputs:opaque>\n"
		"      token outputs:surface\n"
		"    }\n"
		"    def Shader \"Orm\" {\n"
		"      uniform token info:id = \"UsdUVTexture\"\n"
		"      asset inputs:file = @../shared/wood_orm.png@\n"
		"      float2 inputs:st.connect = </Root/Wood/Uv.outputs:result>\n"
		"      float outputs:r\n      float outputs:g\n      float outputs:b\n"
		"    }\n"
		"    def Shader \"Normal\" { uniform token info:id = \"UsdUVTexture\"\n"
		"      asset inputs:file = @./wood_normal.tga@ ( colorSpace = \"raw\" )\n      float3 outputs:rgb }\n"
		"    def Shader \"Uv\" { uniform token info:id = \"UsdPrimvarReader_float2\"\n"
		"      string inputs:varname = \"st\"\n      float2 outputs:result }\n"
		"    def NodeGraph \"Graph\" {\n"
		"      float outputs:metal.connect = </Root/Wood/Orm.outputs:b>\n"
		"      float outputs:opaque.connect = </Root/Wood/Graph.inputs:opaque>\n"
		"      float inputs:opaque = 0.75\n"
		"    }\n"
		"  }\n"
		"}\n";
	openpbr_params_t params;
	materialx_maps_t maps;
	char error[256];
	assert (parse_text (text, "textures/wood/Wood.usda", &params, &maps, error));
	assert (!strcmp (maps.roughness, "textures/shared/wood_orm") && maps.roughness_channel == 1);
	assert (!strcmp (maps.metalness, "textures/shared/wood_orm") && maps.metalness_channel == 2);
	assert (!strcmp (maps.occlusion, "textures/shared/wood_orm") && maps.occlusion_channel == 0);
	assert (!strcmp (maps.normal, "textures/wood/wood_normal"));
	assert (!maps.base_color[0] && !maps.opacity[0]);
	/* UsdPreviewSurface's own defaults for what the file leaves out. */
	assert (near (params.base_color[0], 0.18f) && near (params.base_color[2], 0.18f));
	assert (near (params.specular_ior, 1.5f));
	assert (near (params.geometry_opacity, 0.75f));
	assert (near (params.emission_color[0], 1) && near (params.emission_color[1], 0.5f) && near (params.emission_color[2], 0));
	assert (near (params.emission_luminance, 2));
	/* Without a material named as the file, the first under the default prim. */
	assert (parse_text (text, "textures/wood/Planks.usda", &params, &maps, error));
	assert (near (params.base_color[0], 1) && near (params.base_color[1], 0) && !maps.roughness[0]);
}

/* MaterialX nodes in USD: an extract node and a separate node's output pick
 * channels, and the material's MaterialX displacement output gives the height
 * map and its scale. The preview surface beside it is not read. */
static void test_materialx_nodes (void)
{
	static const char text[] =
		"#usda 1.0\n"
		"def Material \"Metal\" {\n"
		"  token outputs:mtlx:surface.connect = </Metal/Open.outputs:surface>\n"
		"  token outputs:mtlx:displacement.connect = </Metal/Lift.outputs:out>\n"
		"  token outputs:surface.connect = </Metal/Preview.outputs:surface>\n"
		"  def Shader \"Preview\" { uniform token info:id = \"UsdPreviewSurface\"\n"
		"    color3f inputs:diffuseColor = (0, 1, 0) }\n"
		"  def Shader \"Open\" {\n"
		"    uniform token info:id = \"ND_open_pbr_surface_surfaceshader\"\n"
		"    color3f inputs:base_color = (0.5, 0.25, 0.125)\n"
		"    float inputs:base_metalness.connect = </Metal/Graph.outputs:metal>\n"
		"    float inputs:specular_roughness.connect = </Metal/Graph.outputs:rough>\n"
		"  }\n"
		"  def NodeGraph \"Graph\" {\n"
		"    float outputs:metal.connect = </Metal/Graph/Pick.outputs:out>\n"
		"    float outputs:rough.connect = </Metal/Graph/Split.outputs:outg>\n"
		"    def Shader \"Packed\" { uniform token info:id = \"ND_image_vector4\"\n"
		"      asset inputs:file = @textures/metal_packed.png@ }\n"
		"    def Shader \"Pick\" { uniform token info:id = \"ND_extract_vector4\"\n"
		"      float4 inputs:in.connect = </Metal/Graph/Packed.outputs:out>\n"
		"      int inputs:index = 2 }\n"
		"    def Shader \"Colour\" { uniform token info:id = \"ND_image_color3\"\n"
		"      asset inputs:file = @textures/metal_rough.png@ }\n"
		"    def Shader \"Split\" { uniform token info:id = \"ND_separate3_color3\"\n"
		"      color3f inputs:in.connect = </Metal/Graph/Colour.outputs:out> }\n"
		"    def Shader \"Height\" { uniform token info:id = \"ND_image_float\"\n"
		"      asset inputs:file = @textures/metal_height.png@ }\n"
		"  }\n"
		"  def Shader \"Lift\" { uniform token info:id = \"ND_displacement_float\"\n"
		"    float inputs:displacement.connect = </Metal/Graph/Height.outputs:out>\n"
		"    float inputs:scale = 0.1 }\n"
		"}\n";
	openpbr_params_t params;
	materialx_maps_t maps;
	char error[256];
	/* Asset paths stay relative to the layer even when they start with a
	 * game folder's name. */
	assert (parse_text (text, "textures/metal.usda", &params, &maps, error));
	assert (!strcmp (maps.metalness, "textures/textures/metal_packed") && maps.metalness_channel == 2);
	assert (!strcmp (maps.roughness, "textures/textures/metal_rough") && maps.roughness_channel == 1);
	assert (!strcmp (maps.displacement, "textures/textures/metal_height") && !strcmp (params.height_map, maps.displacement));
	assert (near (params.height_scale, 0.1f));
	assert (near (params.base_color[0], 0.5f) && near (params.base_color[1], 0.25f) && near (params.base_color[2], 0.125f));
}

/* The specular workflow takes specularColor and leaves metallic out. */
static void test_specular_workflow (void)
{
	static const char text[] =
		"#usda 1.0\n"
		"def Material \"Shiny\" {\n"
		"  token outputs:surface.connect = </Shiny/Surface.outputs:surface>\n"
		"  def Shader \"Surface\" { uniform token info:id = \"UsdPreviewSurface\"\n"
		"    int inputs:useSpecularWorkflow = 1\n"
		"    color3f inputs:specularColor = (0.5, 0.5, 0.5)\n"
		"    float inputs:metallic = 1\n"
		"    float inputs:roughness = 0.2 }\n"
		"}\n";
	openpbr_params_t params;
	materialx_maps_t maps;
	char error[256];
	assert (parse_text (text, "textures/shiny.usda", &params, &maps, error));
	assert (params.base_metalness == 0 && near (params.specular_color[0], 0.5f) && near (params.specular_roughness, 0.2f));
}

static void test_failures (void)
{
	openpbr_params_t params;
	materialx_maps_t maps;
	char error[256];
	assert (!parse_text ("#usda 1.0\ndef Xform \"Nothing\" {\n  double3 xformOp:translate = (1, 2, 3)\n}\n", "textures/x.usda", &params, &maps, error));
	assert (strstr (error, "no material"));
	assert (!parse_text ("#usda 1.0\ndef Material \"Broken\" {\n  token outputs:surface.connect = </Broken/S.outputs:surface\n}\n", "textures/x.usda", &params, &maps, error));
	assert (strstr (error, "line 3"));
	assert (!UsdMaterial_Parse ("PK\3\4", 4, "textures/x.usdz", &params, &maps, error, sizeof (error)));
	assert (strstr (error, "usdz"));
	assert (!UsdMaterial_Parse (NULL, 0, "textures/x.usda", &params, &maps, error, sizeof (error)));
	assert (UsdMaterial_IsFile ("textures/a.USDC") && UsdMaterial_IsFile ("a.usd") && !UsdMaterial_IsFile ("a.usdz") && !UsdMaterial_IsFile (".usd"));
}

/* Every shortened copy of each fixture, and copies with one byte changed,
 * read or fail without reading outside the data. */
static void test_damaged (void)
{
	static const char *const files[] = {"Fence008A_4K-JPG.usdc", "brick.usdc", "Fence008A_4K-JPG.usda"};
	for (size_t f = 0; f < sizeof (files) / sizeof (files[0]); ++f)
	{
		size_t length;
		char *data = read_fixture (files[f], &length);
		for (size_t cut = 0; cut < length; ++cut)
		{
			char *copy = malloc (cut ? cut : 1);
			memcpy (copy, data, cut);
			usd_stage_t stage;
			if (USD_Read (copy, cut, &stage, NULL, 0)) USD_Free (&stage);
			free (copy);
		}
		for (size_t at = 0; at < length; ++at)
			for (int value = 0; value < 2; ++value)
			{
				const char kept = data[at];
				data[at] = value ? (char)0xff : (char)(kept ^ 0x55);
				usd_stage_t stage;
				if (USD_Read (data, length, &stage, NULL, 0)) USD_Free (&stage);
				data[at] = kept;
			}
		free (data);
	}
}

/* The binary layer holds what the text one does. */
static void test_same_stage (void)
{
	size_t text_length, binary_length;
	char *text = read_fixture ("Fence008A_4K-JPG.usda", &text_length), *binary = read_fixture ("Fence008A_4K-JPG.usdc", &binary_length);
	usd_stage_t a, b;
	assert (USD_Read (text, text_length, &a, NULL, 0) && USD_Read (binary, binary_length, &b, NULL, 0));
	assert (!strcmp (a.default_prim, "ambientCG_Material_Fence008A_4K_JPG") && !strcmp (b.default_prim, a.default_prim));
	assert (a.prim_count == b.prim_count && a.property_count == b.property_count);
	for (size_t i = 0; i < a.property_count; ++i)
	{
		const usd_property_t *p = &a.properties[i], *q = USD_FindProperty (&b, p->prim, p->name);
		assert (q && !p->value == !q->value && !p->target == !q->target && p->asset == q->asset);
		assert (!p->value || !strcmp (p->value, q->value));
		assert (!p->target || !strcmp (p->target, q->target));
	}
	const usd_property_t *bias = USD_FindProperty (&b, "/ambientCG_Material_Fence008A_4K_JPG/normal", "inputs:bias");
	assert (bias && !strcmp (bias->value, "-1, -1, -1, 0"));
	USD_Free (&a);
	USD_Free (&b);
	free (text);
	free (binary);
}

int main (int argc, char **argv)
{
	fixtures = argc > 1 ? argv[1] : "tests/fixtures/usd";
	test_fence ();
	test_blender ();
	test_preview ();
	test_materialx_nodes ();
	test_specular_workflow ();
	test_failures ();
	test_same_stage ();
	test_damaged ();
	puts ("USD material tests passed");
	return 0;
}
