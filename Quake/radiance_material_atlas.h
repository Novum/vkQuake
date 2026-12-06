/* Bounded texture-array packing for real radiance materials. */
#ifndef QUIVER_RADIANCE_MATERIAL_ATLAS_H
#define QUIVER_RADIANCE_MATERIAL_ATLAS_H
#include "radiance_lights.h"
#include "radiance_cascades.h"

typedef struct
{
	const uint8_t *rgba;
	uint32_t width, height;
} radiance_material_image_t;

typedef struct
{
	radiance_material_image_t albedo, emission;
	/* Sky is terminal and requires no texture read; other materials must
	 * provide actual albedo pixels. */
	bool sky;
} radiance_material_source_t;

typedef struct
{
	radiance_material_t *materials;
	uint8_t *rgba;
	size_t material_count, bytes;
	uint32_t width, height;
	/* Total layers across every page. */
	uint32_t layers;
	/* Layers actually used in each page; pages beyond page_count are empty. */
	uint32_t page_layers[RC_ATLAS_PAGES];
	uint32_t page_count;
	/* True when rgba holds BC3 (DXT5) blocks rather than RGBA8 texels. */
	bool compressed;
} radiance_material_atlas_t;

/* Compressed size of one page layer (an array image of width x height). */
size_t RadianceMaterialAtlas_LayerBytes (uint32_t width, uint32_t height);
/* Decode one texel of a page layer into sRGB RGBA8. Handles both the
 * compressed and uncompressed layouts. */
bool RadianceMaterialAtlas_Texel (const radiance_material_atlas_t *atlas, uint32_t layer,
	uint32_t x, uint32_t y, uint8_t rgba[4]);
/* Decode a rectangle of a page layer into tightly packed RGBA8 (w*h*4). */
bool RadianceMaterialAtlas_ReadRect (const radiance_material_atlas_t *atlas, uint32_t layer,
	uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint8_t *rgba);

/* Builds a texture array. With `compress`, pages are BC3 (DXT5) blocks and
 * textures are padded to 4x4 blocks; otherwise pages are exact RGBA8 with no
 * padding. Either way textures occupy bounded rectangles in array layers and
 * original pixels are preserved (to block-compression accuracy when
 * compressed). Each page p has its own layer budget max_layers[p], bounded by
 * VkPhysicalDeviceLimits::maxImageArrayLayers; materials spill into the next
 * page when one fills. On overflow, missing inputs, or a caller-supplied
 * resource limit, return false without replacing the previous atlas; the
 * renderer must fall back. */
bool RadianceMaterialAtlas_Build (radiance_material_atlas_t *atlas, const radiance_material_source_t *sources,
	size_t count, uint32_t max_dimension, const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes);
void RadianceMaterialAtlas_Clear (radiance_material_atlas_t *atlas);

#endif
