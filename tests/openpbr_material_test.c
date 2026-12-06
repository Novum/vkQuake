#include "openpbr_material.h"
#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static int warnings, last_line;
static void warn (int line, const char *text, void *user) { (void)text; (void)user; ++warnings; last_line = line; }

int main (void)
{
	openpbr_params_t p;
	OpenPBR_Defaults (&p);
	/* OpenPBR's defaults, except that base_color multiplies the texture. */
	assert (p.base_weight == 1 && p.base_color[0] == 1 && p.base_color[2] == 1 && p.base_metalness == 0);
	assert (p.specular_weight == 1 && p.specular_roughness == 0.3f && p.specular_ior == 1.5f);
	assert (p.coat_weight == 0 && p.coat_ior == 1.6f && p.coat_darkening == 1 && p.fuzz_roughness == 0.5f);
	assert (p.thin_film_thickness == 0.5f && p.thin_film_ior == 1.4f && p.subsurface_radius_scale[1] == 0.5f);
	assert (p.geometry_opacity == 1 && p.normal_scale == 1 && !p.normal_map[0] && !p.orm_map[0]);

	const char *text =
		"// brushed copper\n"
		"# another comment\n"
		"base_metalness 1\n"
		"base_color = 0.95, 0.64 0.54   // tint\n"
		"\tspecular_roughness\t0.35\r\n"
		"specular_color 0.5\n"
		"coat_weight 7\n"
		"specular_ior 0.5\n"
		"normal_map \"textures/copper_normal.png\"\n"
		"orm_map textures/#copper_orm\n"
		"height_map textures/copper_height\n"
		"height_scale 0.1\n"
		"no_such_parameter 1\n"
		"base_weight\n"
		"fuzz_color 1 2\n"
		"fuzz_weight 0.25";
	assert (OpenPBR_Parse (&p, text, warn, NULL) == 3 && warnings == 3 && last_line == 15);
	assert (p.base_metalness == 1 && p.base_color[0] == 0.95f && p.base_color[1] == 0.64f && p.base_color[2] == 0.54f);
	assert (p.specular_roughness == 0.35f && p.fuzz_weight == 0.25f);
	/* One number is a grey; values clamp to the parameter's range. */
	assert (p.specular_color[0] == 0.5f && p.specular_color[2] == 0.5f && p.coat_weight == 1 && p.specular_ior == 1);
	/* A rejected line changes nothing. */
	assert (p.base_weight == 1 && p.fuzz_color[1] == 1);
	assert (!strcmp (p.normal_map, "textures/copper_normal") && !strcmp (p.orm_map, "textures/#copper_orm"));
	assert (!strcmp (p.height_map, "textures/copper_height") && p.height_scale == 0.1f);
	assert (!OpenPBR_SetParam (&p, "base_color", "1 nan 1") && !OpenPBR_SetParam (&p, "base_color", "1 1 1 1") && !OpenPBR_SetParam (&p, "", "1"));
	assert (OpenPBR_SetParam (&p, "normal_map", "\"\"") && !p.normal_map[0]);

	/* The formatted text reads back to the same parameters. */
	char formatted[4096];
	assert (OpenPBR_Format (&p, formatted, sizeof (formatted)) > 0 && strstr (formatted, "base_metalness 1\n") && !strstr (formatted, "base_weight"));
	openpbr_params_t again;
	OpenPBR_Defaults (&again);
	assert (OpenPBR_Parse (&again, formatted, warn, NULL) == 0 && !memcmp (&again, &p, sizeof (p)));

	openpbr_gpu_t gpu;
	p.normal_directx = 1;
	OpenPBR_Pack (&p, OPENPBR_FLAG_ENABLED | OPENPBR_FLAG_ORM_MAP, 0.5f, 16, 0.5f, &gpu);
	assert (gpu.base_color_weight[1] == 0.64f && gpu.base_color_weight[3] == 1 && gpu.base_specular[1] == 1 && gpu.base_specular[3] == 0.35f);
	assert (gpu.specular_color_ior[3] == 1 && gpu.coat[0] == 1 && gpu.coat[2] == 1.6f && gpu.fuzz_color_weight[3] == 0.25f);
	assert (gpu.fuzz_film[2] == 0.5f && gpu.shading[1] == 1 && gpu.shading[3] == 0.5f);
	assert (gpu.reserved[0][0] == p.height_scale && gpu.reserved[0][1] == 16 && gpu.reserved[0][3] == 0.5f);
	assert (gpu.flags[0] == (OPENPBR_FLAG_ENABLED | OPENPBR_FLAG_ORM_MAP | OPENPBR_FLAG_NORMAL_DIRECTX));
	assert (offsetof (openpbr_gpu_t, flags) == 160);
	OpenPBR_Pack (&p, 0, NAN, 0, 0, &gpu);
	assert (gpu.shading[3] == 0);

	/* Transmission: the record carries colour and weight, and the ray-traced
	 * scene gets one word: what crosses the surface and what it stops reflecting. */
	{
		openpbr_params_t t;
		OpenPBR_Defaults (&t);
		assert (OpenPBR_TransmissionWord (&t, false) == 0 && !OpenPBR_WordTransmits (0));
		assert (OpenPBR_TransmissionWord (NULL, false) == 0);
		assert (OpenPBR_SetParam (&t, "transmission_weight", "0.5") && OpenPBR_SetParam (&t, "transmission_color", "1 0.5 0"));
		OpenPBR_Pack (&t, OPENPBR_FLAG_ENABLED, 1, 16, 0.5f, &gpu);
		assert (gpu.transmission[0] == 1 && gpu.transmission[1] == 0.5f && gpu.transmission[2] == 0 && gpu.transmission[3] == 0.5f);
		assert (offsetof (openpbr_gpu_t, transmission) == 176);
		assert (gpu.transmission_scatter[0] == 0 && offsetof (openpbr_gpu_t, transmission_scatter) == 192);
		/* The default specular lobe keeps 4% at normal incidence, and of what a sheet scatters half crosses and
		 * half comes back in its colour: 0.96 * 0.5 * 0.5 crosses, and the diffuse share given up is the half
		 * that crosses and what the colour, a half on the whole, stops of the other. */
		uint32_t word = OpenPBR_TransmissionWord (&t, false);
		assert ((word & 255u) == 61 && ((word >> 8) & 255u) == 31 && ((word >> 16) & 255u) == 0 && (word >> 24) == 96);
		assert (OpenPBR_WordTransmits (word));
		/* All of it across, as glass has it: 0.96 * 0.5 crosses and none of the share is reflected. */
		assert (OpenPBR_SetParam (&t, "transmission_scatter_anisotropy", "1"));
		OpenPBR_Pack (&t, OPENPBR_FLAG_ENABLED, 1, 16, 0.5f, &gpu);
		assert (gpu.transmission_scatter[0] == 1);
		word = OpenPBR_TransmissionWord (&t, false);
		assert ((word & 255u) == 122 && ((word >> 8) & 255u) == 61 && ((word >> 16) & 255u) == 0 && (word >> 24) == 128);
		/* All of it back: nothing crosses, and the surface is opaque to a ray. */
		assert (OpenPBR_SetParam (&t, "transmission_scatter_anisotropy", "-1"));
		word = OpenPBR_TransmissionWord (&t, false);
		assert ((word & 0xffffffu) == 0 && (word >> 24) == 64 && !OpenPBR_WordTransmits (word));
		assert (OpenPBR_SetParam (&t, "transmission_scatter_anisotropy", "0"));
		/* Black transmission crosses nothing, but the diffuse share is still given up. */
		assert (OpenPBR_SetParam (&t, "transmission_color", "0"));
		word = OpenPBR_TransmissionWord (&t, false);
		assert (word == 128u << 24 && !OpenPBR_WordTransmits (word));
		/* A metal lets nothing through, unless a map decides where it is metal. */
		assert (OpenPBR_SetParam (&t, "transmission_color", "1") && OpenPBR_SetParam (&t, "base_metalness", "1") && OpenPBR_SetParam (&t, "transmission_weight", "1"));
		assert (OpenPBR_TransmissionWord (&t, false) == 128u << 24);
		word = OpenPBR_TransmissionWord (&t, true);
		assert ((word & 0xffffffu) == 0x7a7a7au && (word >> 24) == 128);
		/* No specular lobe: half crosses, and with all of it sent across, everything does. */
		assert (OpenPBR_SetParam (&t, "specular_weight", "0") && OpenPBR_TransmissionWord (&t, true) == 0x80808080u);
		assert (OpenPBR_SetParam (&t, "transmission_scatter_anisotropy", "1") && OpenPBR_TransmissionWord (&t, true) == 0xffffffffu);
	}

	/* What a surface is made of for sound is a word in the file, kept as it is written and written back. */
	{
		openpbr_params_t a;
		OpenPBR_Defaults (&a);
		assert (a.acoustic[0] == 0);
		assert (OpenPBR_Parse (&a, "base_color 1 0 0\nacoustic cloth // a curtain\n", NULL, NULL) == 0 && !strcmp (a.acoustic, "cloth"));
		char written[256];
		assert (OpenPBR_Format (&a, written, sizeof (written)) > 0 && strstr (written, "acoustic cloth\n"));
		assert (OpenPBR_SetParam (&a, "acoustic", "\"\"") && a.acoustic[0] == 0);
	}

	char names[2][2 * OPENPBR_PATH_LENGTH];
	assert (OpenPBR_TextureCandidates ("maps/e1m1.bsp:wall14_5", names) == 2 && !strcmp (names[0], "textures/e1m1/wall14_5") && !strcmp (names[1], "textures/wall14_5"));
	assert (OpenPBR_TextureCandidates ("maps/start.bsp:*water0", names) == 2 && !strcmp (names[0], "textures/start/#water0"));
	assert (OpenPBR_TextureCandidates ("textures/e1m1/wall14_5", names) == 2 && !strcmp (names[0], "textures/e1m1/wall14_5") && !strcmp (names[1], "textures/wall14_5"));
	assert (OpenPBR_TextureCandidates ("textures/wall14_5", names) == 1 && !strcmp (names[0], "textures/wall14_5"));
	assert (OpenPBR_TextureCandidates ("progs/ogre.mdl:frame2", names) == 1 && !strcmp (names[0], "progs/ogre.mdl_2"));
	assert (OpenPBR_TextureCandidates ("progs/sponza_00_00", names) == 1 && !strcmp (names[0], "progs/sponza_00_00"));
	assert (OpenPBR_TextureCandidates ("", names) == 0 && OpenPBR_TextureCandidates ("maps/a.bsp:", names) == 0);
	/* A map's texture with a full name (texture_names.h) is known as "<model>:<full name>": the material keeps its folders under either root. */
	assert (OpenPBR_TextureCandidates ("maps/yard.bsp:walls/brick_red", names) == 2 && !strcmp (names[0], "textures/yard/walls/brick_red") && !strcmp (names[1], "textures/walls/brick_red"));
	assert (OpenPBR_TextureCandidates ("maps/yard.bsp:liquids/*slime", names) == 2 && !strcmp (names[0], "textures/yard/liquids/#slime") && !strcmp (names[1], "textures/liquids/#slime"));
	{
		/* The longest of each part: a 63-character model path and a 255-character material. */
		char model[64], material[256], texture[352], expected[352];
		memset (model, 'm', sizeof (model)); memcpy (model, "maps/", 5); memcpy (model + 59, ".bsp", 5);
		memset (material, 'x', sizeof (material)); material[100] = '/'; material[255] = 0;
		snprintf (texture, sizeof (texture), "%s:%s", model, material);
		assert (OpenPBR_TextureCandidates (texture, names) == 2);
		snprintf (expected, sizeof (expected), "textures/%.54s/%s", model + 5, material);
		assert (!strcmp (names[0], expected));
		snprintf (expected, sizeof (expected), "textures/%s", material);
		assert (!strcmp (names[1], expected));
		/* A material's file names its maps by the same long paths. */
		char line[1024];
		openpbr_params_t longp;
		OpenPBR_Defaults (&longp);
		snprintf (line, sizeof (line), "normal_map %s_normal.png\northogonal 1\norm_map \"%s_orm\"\n", expected, expected);
		assert (OpenPBR_Parse (&longp, line, warn, NULL) == 1); /* only the unknown name is refused */
		assert (strlen (longp.normal_map) == strlen (expected) + 7 && !strncmp (longp.normal_map, expected, strlen (expected)) && !strcmp (longp.normal_map + strlen (expected), "_normal"));
		assert (strlen (longp.orm_map) == strlen (expected) + 4 && !strcmp (longp.orm_map + strlen (expected), "_orm"));
		char text[2048];
		openpbr_params_t back;
		OpenPBR_Defaults (&back);
		assert (OpenPBR_Format (&longp, text, sizeof (text)) > 0 && OpenPBR_Parse (&back, text, warn, NULL) == 0 && !memcmp (&back, &longp, sizeof (back)));
	}
	assert (OpenPBR_IsAuxiliaryTexture ("textures/wall_glow") && OpenPBR_IsAuxiliaryTexture ("progs/a_00_00_normal") && !OpenPBR_IsAuxiliaryTexture ("textures/wall"));
	puts ("PASS: OpenPBR material text, record layout and texture lookup");
	return 0;
}
