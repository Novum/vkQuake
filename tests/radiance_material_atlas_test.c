#include "radiance_material_atlas.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t *pixel (const radiance_material_atlas_t *atlas, uint32_t layer, const uint32_t rect[4], unsigned x, unsigned y)
{
	assert (x < rect[2] && y < rect[3] && layer < atlas->layers);
	assert (!atlas->compressed);
	return atlas->rgba + (((size_t)layer * atlas->height + rect[1] + y) * atlas->width + rect[0] + x) * 4;
}

static void close4 (const uint8_t got[4], const uint8_t want[4], int tol)
{
	for (int i = 0; i < 4; ++i)
	{
		const int d = (int)got[i] - (int)want[i];
		assert ((d < 0 ? -d : d) <= tol);
	}
}

int main (void)
{
	const uint8_t albedo[] = {255,0,0,0, 0,255,0,255, 0,0,255,128, 255,255,255,255};
	const uint8_t emission[] = {255,128,0,255, 0,0,0,0};
	const uint8_t other[] = {1,2,3,255, 4,5,6,255, 7,8,9,255};
	radiance_material_source_t sources[3] = {0};
	sources[0].albedo = (radiance_material_image_t){albedo, 2, 2};
	sources[0].emission = (radiance_material_image_t){emission, 1, 2};
	sources[1].albedo = (radiance_material_image_t){other, 3, 1};
	sources[2].sky = true;
	radiance_material_atlas_t atlas = {0};
	assert (RadianceMaterialAtlas_Build (&atlas, sources, 3, 64, (uint32_t[RC_ATLAS_PAGES]){1}, false, 4096));
	assert (atlas.width == 8 && atlas.height == 8 && atlas.layers == 1 && atlas.bytes == 256);
	assert (atlas.material_count == 3 && atlas.materials[0].layers_flags[0] == 0 && atlas.materials[0].layers_flags[1] == 0);
	assert (atlas.materials[0].layers_flags[2] == (RADIANCE_MATERIAL_ALBEDO_TEXTURE | RADIANCE_MATERIAL_EMISSION_TEXTURE));
	assert (atlas.materials[2].layers_flags[2] == 0);
	for (unsigned y = 0; y < 2; ++y) for (unsigned x = 0; x < 2; ++x)
		assert (!memcmp (pixel (&atlas, 0, atlas.materials[0].albedo_rect, x, y), albedo + (y * 2 + x) * 4, 4));
	for (unsigned y = 0; y < 2; ++y)
		assert (!memcmp (pixel (&atlas, 0, atlas.materials[0].emission_rect, 0, y), emission + y * 4, 4));
	for (unsigned x = 0; x < 3; ++x)
		assert (!memcmp (pixel (&atlas, 0, atlas.materials[1].albedo_rect, x, 0), other + x * 4, 4));
	/* Failed repacks preserve the last complete snapshot. */
	uint8_t *old = atlas.rgba;
	assert (!RadianceMaterialAtlas_Build (&atlas, sources, 3, 2, (uint32_t[RC_ATLAS_PAGES]){8}, false, 4096));
	assert (atlas.rgba == old && atlas.width == 8);
	assert (!RadianceMaterialAtlas_Build (&atlas, sources, 3, 64, (uint32_t[RC_ATLAS_PAGES]){1}, false, 255));
	sources[1].albedo.rgba = NULL;
	assert (!RadianceMaterialAtlas_Build (&atlas, sources, 3, 64, (uint32_t[RC_ATLAS_PAGES]){8}, false, 4096));
	/* Multiple packed pages preserve complete source bytes and respect the
	 * device layer limit even when every rectangle fills its own page. */
	uint8_t full[4 * 4 * 4]; memset (full, 77, sizeof (full));
	radiance_material_source_t pages[3] = {0};
	for (int i = 0; i < 3; ++i) pages[i].albedo = (radiance_material_image_t){full, 4, 4};
	assert (!RadianceMaterialAtlas_Build (&atlas, pages, 3, 4, (uint32_t[RC_ATLAS_PAGES]){2}, false, 1024) && atlas.rgba == old);
	assert (RadianceMaterialAtlas_Build (&atlas, pages, 3, 4, (uint32_t[RC_ATLAS_PAGES]){3}, false, 1024));
	assert (atlas.layers == 3 && atlas.bytes == 192);
	for (int i = 0; i < 3; ++i) assert (!memcmp (pixel (&atlas, i, atlas.materials[i].albedo_rect, 0, 0), full, 4));
	/* A multi-page budget spills across pages when one fills, and each
	 * material records its own (page, page-local layer). */
	radiance_material_source_t many[5] = {0};
	for (int i = 0; i < 5; ++i) many[i].albedo = (radiance_material_image_t){full, 4, 4};
	assert (RadianceMaterialAtlas_Build (&atlas, many, 5, 4, (uint32_t[RC_ATLAS_PAGES]){2, 2, 2, 0, 0}, false, 4096));
	assert (atlas.layers == 5 && atlas.page_count == 3);
	assert (atlas.page_layers[0] == 2 && atlas.page_layers[1] == 2 && atlas.page_layers[2] == 1);
	assert (Radiance_AtlasPage (atlas.materials[0].layers_flags[0]) == 0 && Radiance_AtlasLayer (atlas.materials[0].layers_flags[0]) == 0);
	assert (Radiance_AtlasPage (atlas.materials[1].layers_flags[0]) == 0 && Radiance_AtlasLayer (atlas.materials[1].layers_flags[0]) == 1);
	assert (Radiance_AtlasPage (atlas.materials[2].layers_flags[0]) == 1 && Radiance_AtlasLayer (atlas.materials[2].layers_flags[0]) == 0);
	assert (Radiance_AtlasPage (atlas.materials[3].layers_flags[0]) == 1 && Radiance_AtlasLayer (atlas.materials[3].layers_flags[0]) == 1);
	assert (Radiance_AtlasPage (atlas.materials[4].layers_flags[0]) == 2 && Radiance_AtlasLayer (atlas.materials[4].layers_flags[0]) == 0);
	for (int i = 0; i < 5; ++i) assert (!memcmp (pixel (&atlas, i, atlas.materials[i].albedo_rect, 0, 0), full, 4));
	/* A budget of zero across every page cannot hold anything. */
	old = atlas.rgba;
	assert (!RadianceMaterialAtlas_Build (&atlas, many, 5, 4, (uint32_t[RC_ATLAS_PAGES]){0, 0, 0, 0, 0}, false, 4096) && atlas.rgba == old);
	/* A sky-only map still needs a valid descriptor image, even though sky
	 * tracing uses the sky flag and never samples an atlas rectangle. */
	radiance_material_source_t skies[2] = {{.sky = true}, {.sky = true}};
	old = atlas.rgba;
	assert (!RadianceMaterialAtlas_Build (&atlas, skies, 2, 64, (uint32_t[RC_ATLAS_PAGES]){1}, false, 3) && atlas.rgba == old);
	assert (RadianceMaterialAtlas_Build (&atlas, skies, 2, 64, (uint32_t[RC_ATLAS_PAGES]){1}, false, 4));
	assert (atlas.width == 1 && atlas.height == 1 && atlas.layers == 1 && atlas.bytes == 4 && atlas.material_count == 2);
	for (unsigned i = 0; i < 4; ++i) assert (atlas.rgba[i] == 0);
	for (unsigned i = 0; i < 2; ++i) assert (atlas.materials[i].layers_flags[2] == 0);
	/* BC3 pages: compress, decode back, and confirm the layer layout. */
	{
		uint8_t red[4 * 4 * 4], blue_alpha[4 * 4 * 4];
		for (unsigned i = 0; i < 16; ++i)
		{
			red[i * 4 + 0] = 250; red[i * 4 + 1] = 8; red[i * 4 + 2] = 4; red[i * 4 + 3] = 255;
			blue_alpha[i * 4 + 0] = 6; blue_alpha[i * 4 + 1] = 20; blue_alpha[i * 4 + 2] = 240; blue_alpha[i * 4 + 3] = 96;
		}
		radiance_material_source_t compressed[2] = {0};
		compressed[0].albedo = (radiance_material_image_t){red, 4, 4};
		compressed[1].albedo = (radiance_material_image_t){blue_alpha, 4, 4};
		radiance_material_atlas_t packed = {0};
		assert (RadianceMaterialAtlas_Build (&packed, compressed, 2, 4, (uint32_t[RC_ATLAS_PAGES]){2}, true, 4096));
		assert (packed.compressed && packed.layers == 2 && packed.page_count == 1);
		assert (packed.width == 4 && packed.height == 4 && packed.bytes == 32);
		assert (packed.materials[0].layers_flags[0] == Radiance_AtlasPack (0, 0));
		assert (packed.materials[1].layers_flags[0] == Radiance_AtlasPack (0, 1));
		uint8_t texel[4];
		assert (RadianceMaterialAtlas_Texel (&packed, 0, packed.materials[0].albedo_rect[0], packed.materials[0].albedo_rect[1], texel));
		close4 (texel, red, 12);
		assert (RadianceMaterialAtlas_Texel (&packed, 1, packed.materials[1].albedo_rect[0], packed.materials[1].albedo_rect[1], texel));
		close4 (texel, blue_alpha, 16);
		/* ReadRect returns the whole padded texture. */
		uint8_t whole[4 * 4 * 4];
		assert (RadianceMaterialAtlas_ReadRect (&packed, 1, 0, 0, 4, 4, whole));
		close4 (whole + 15 * 4, blue_alpha + 15 * 4, 16);
		RadianceMaterialAtlas_Clear (&packed);
	}
	RadianceMaterialAtlas_Clear (&atlas);
	assert (!atlas.rgba && !atlas.materials && !atlas.bytes);
	puts ("PASS: packed texture pixels and alpha; bounded failures are transactional");
	return 0;
}
