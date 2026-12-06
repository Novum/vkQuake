#include "materialx.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_polyhaven (void)
{
	static const char text[] =
		"<?xml version=\"1.0\"?>\n"
		"<materialx version=\"1.38\" fileprefix=\"./\">\n"
		"  <standard_surface name=\"Office_StandardSurface\" type=\"surfaceshader\">\n"
		"    <input name=\"specular\" type=\"float\" value=\"0\" />\n"
		"    <input name=\"coat\" type=\"float\" value=\"1\" />\n"
		"    <input name=\"coat_color\" type=\"color3\" value=\"1, 1, 1\" />\n"
		"    <input name=\"base\" type=\"float\" value=\"1\" />\n"
		"    <input name=\"base_color\" type=\"color3\" nodename=\"Office_Color\" />\n"
		"    <input name=\"emission\" type=\"float\" value=\"1\" />\n"
		"    <input name=\"emission_color\" type=\"color3\" nodename=\"Office_Emission\" />\n"
		"    <input name=\"metalness\" type=\"float\" nodename=\"Office_Metalness\" value=\"1\" />\n"
		"    <input name=\"normal\" type=\"vector3\" nodename=\"normalmap\" />\n"
		"    <input name=\"coat_normal\" type=\"vector3\" nodename=\"normalmap\" />\n"
		"    <input name=\"specular_roughness\" type=\"float\" nodename=\"Office_Roughness\" />\n"
		"    <input name=\"coat_roughness\" type=\"float\" nodename=\"Office_Roughness\" />\n"
		"  </standard_surface>\n"
		"  <tiledimage name=\"Office_Color\" type=\"color3\"><input name=\"file\" type=\"filename\" value=\"Office_Color.png\" colorspace=\"srgb_texture\" /></tiledimage>\n"
		"  <tiledimage name=\"Office_Emission\" type=\"color3\"><input name=\"file\" type=\"filename\" value=\"Office_Emission.png\" /></tiledimage>\n"
		"  <tiledimage name=\"Office_Metalness\" type=\"float\"><input name=\"file\" type=\"filename\" value=\"Office_Metalness.png\" /></tiledimage>\n"
		"  <tiledimage name=\"Office_Roughness\" type=\"float\"><input name=\"file\" type=\"filename\" value=\"Office_Roughness.png\" /></tiledimage>\n"
		"  <tiledimage name=\"Office_NormalGL\" type=\"vector3\"><input name=\"file\" type=\"filename\" value=\"Office_NormalGL.png\" /></tiledimage>\n"
		"  <tiledimage name=\"Office_Displacement\" type=\"float\"><input name=\"file\" type=\"filename\" value=\"Office_Displacement.png\" /></tiledimage>\n"
		"  <displacement name=\"displacement\" type=\"displacementshader\"><input name=\"displacement\" type=\"float\" nodename=\"Office_Displacement\" /><input name=\"scale\" type=\"float\" value=\"1.0\" /></displacement>\n"
		"  <normalmap name=\"normalmap\" type=\"vector3\"><input name=\"in\" type=\"vector3\" nodename=\"Office_NormalGL\" /><input name=\"scale\" type=\"float\" value=\"1.0\" /></normalmap>\n"
		"  <surfacematerial name=\"Office\" type=\"material\"><input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"Office_StandardSurface\" /></surfacematerial>\n"
		"</materialx>\n";
	openpbr_params_t params; materialx_maps_t maps;
	assert (MaterialX_Parse (text, sizeof (text) - 1, "textures/Office.mtlx", &params, &maps, NULL, NULL));
	assert (!strcmp (maps.base_color, "textures/Office_Color"));
	assert (!strcmp (maps.normal, "textures/Office_NormalGL"));
	assert (!strcmp (maps.roughness, "textures/Office_Roughness"));
	assert (!strcmp (maps.metalness, "textures/Office_Metalness"));
	assert (!strcmp (maps.emission, "textures/Office_Emission"));
	assert (!strcmp (maps.displacement, "textures/Office_Displacement"));
	assert (!strcmp (params.height_map, "textures/Office_Displacement") && params.height_scale == 0.05f);
	assert (!strcmp (params.normal_map, "textures/Office_NormalGL"));
	/* A map is the multiplier; the image supplies the value. */
	assert (params.base_metalness == 1 && params.specular_roughness == 1);
	assert (params.specular_weight == 0 && params.coat_weight == 1 && params.coat_color[0] == 1);
	/* Coat roughness has no map of its own in this renderer. */
	assert (params.coat_roughness == 0.3f);
	/* An emission colour map is not sampled, so it must not become a flat glow. */
	assert (params.emission_luminance == 0);
}

static void test_nodegraph (void)
{
	static const char text[] =
		"<materialx version=\"1.38\">\n"
		"  <nodegraph name=\"NG\">\n"
		"    <image name=\"diff\" type=\"color3\"><input name=\"file\" type=\"filename\" value=\"textures/gravel_diff.png\" /></image>\n"
		"    <image name=\"rough\" type=\"float\"><input name=\"file\" type=\"filename\" value=\"textures/gravel_rough.png\" /></image>\n"
		"    <output name=\"diff_out\" type=\"color3\" nodename=\"diff\" />\n"
		"    <output name=\"rough_out\" type=\"float\" nodename=\"rough\" />\n"
		"  </nodegraph>\n"
		"  <standard_surface name=\"SR\" type=\"surfaceshader\">\n"
		"    <input name=\"base_color\" type=\"color3\" nodegraph=\"NG\" output=\"diff_out\" />\n"
		"    <input name=\"specular_roughness\" type=\"float\" nodegraph=\"NG\" output=\"rough_out\" />\n"
		"    <input name=\"metalness\" type=\"float\" value=\"0\" />\n"
		"    <input name=\"specular\" type=\"float\" value=\"1\" />\n"
		"  </standard_surface>\n"
		"</materialx>\n";
	openpbr_params_t params; materialx_maps_t maps;
	assert (MaterialX_Parse (text, sizeof (text) - 1, "textures/gravel.mtlx", &params, &maps, NULL, NULL));
	assert (!strcmp (maps.base_color, "textures/gravel_diff") && !strcmp (maps.roughness, "textures/gravel_rough"));
	assert (params.base_metalness == 0 && params.specular_roughness == 1);
}

static void test_no_surface (void)
{
	static const char text[] = "<materialx version=\"1.38\"><tiledimage name=\"x\"><input name=\"file\" value=\"x.png\" /></tiledimage></materialx>";
	openpbr_params_t params; materialx_maps_t maps;
	assert (!MaterialX_Parse (text, sizeof (text) - 1, "textures/x.mtlx", &params, &maps, NULL, NULL));
	assert (!MaterialX_Parse (NULL, 0, "textures/x.mtlx", &params, &maps, NULL, NULL));
}

int main (void)
{
	test_polyhaven ();
	test_nodegraph ();
	test_no_surface ();
	puts ("MaterialX tests passed");
	return 0;
}
