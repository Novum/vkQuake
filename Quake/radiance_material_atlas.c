#include "radiance_material_atlas.h"
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_DXT_STATIC
#define STB_DXT_IMPLEMENTATION
#include "stb_dxt.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* BC3 block: 8 alpha bytes + 8 colour bytes, covering a 4x4 texel block. */
#define RC_ATLAS_BLOCK 4u
#define RC_ATLAS_BLOCK_BYTES 16u

typedef struct { uint32_t page, layer, x, y; } radiance_placement_t;

void RadianceMaterialAtlas_Clear (radiance_material_atlas_t *atlas)
{
	if (!atlas) return;
	free (atlas->materials);
	free (atlas->rgba);
	memset (atlas, 0, sizeof (*atlas));
}

typedef struct { uint32_t height, width, slot; } radiance_pack_order_t;

static int RadianceMaterialAtlas_CompareOrder (const void *left, const void *right)
{
	const radiance_pack_order_t *a = left, *b = right;
	if (a->height != b->height) return a->height > b->height ? -1 : 1;
	if (a->width != b->width) return a->width > b->width ? -1 : 1;
	return a->slot < b->slot ? -1 : a->slot > b->slot;
}

static uint32_t RadianceMaterialAtlas_Pad4 (uint32_t value)
{
	const uint32_t padded = (value + 3u) & ~3u;
	return padded < RC_ATLAS_BLOCK ? RC_ATLAS_BLOCK : padded;
}

size_t RadianceMaterialAtlas_LayerBytes (uint32_t width, uint32_t height)
{
	if (!width || !height || width > SIZE_MAX / 4 || height > SIZE_MAX / 4) return 0;
	return (size_t)((width + 3u) / 4u) * ((height + 3u) / 4u) * RC_ATLAS_BLOCK_BYTES;
}

static void RadianceMaterialAtlas_RGB565 (uint16_t color, uint8_t out[3])
{
	const uint32_t r = (color >> 11) & 31u, g = (color >> 5) & 63u, b = color & 31u;
	out[0] = (uint8_t)((r << 3) | (r >> 2));
	out[1] = (uint8_t)((g << 2) | (g >> 4));
	out[2] = (uint8_t)((b << 3) | (b >> 2));
}

/* Decode one 16-byte BC3 block into 16 RGBA8 texels in row-major order. */
static void RadianceMaterialAtlas_DecodeBlock (const uint8_t *src, uint8_t texels[16 * 4])
{
	uint8_t alpha[8];
	alpha[0] = src[0]; alpha[1] = src[1];
	uint64_t alpha_bits = 0;
	for (unsigned i = 0; i < 6; ++i) alpha_bits |= (uint64_t)src[2 + i] << (8 * i);
	if (alpha[0] > alpha[1])
		for (unsigned i = 2; i < 8; ++i)
			alpha[i] = (uint8_t)(((8 - i) * alpha[0] + (i - 1) * alpha[1]) / 7);
	else
	{
		for (unsigned i = 2; i < 6; ++i)
			alpha[i] = (uint8_t)(((6 - i) * alpha[0] + (i - 1) * alpha[1]) / 5);
		alpha[6] = 0; alpha[7] = 255;
	}
	const uint16_t c0 = (uint16_t)(src[8] | (src[9] << 8));
	const uint16_t c1 = (uint16_t)(src[10] | (src[11] << 8));
	uint8_t color[4][3];
	RadianceMaterialAtlas_RGB565 (c0, color[0]);
	RadianceMaterialAtlas_RGB565 (c1, color[1]);
	bool transparent = c0 <= c1;
	if (!transparent)
		for (unsigned k = 0; k < 3; ++k)
		{
			color[2][k] = (uint8_t)((2 * color[0][k] + color[1][k]) / 3);
			color[3][k] = (uint8_t)((color[0][k] + 2 * color[1][k]) / 3);
		}
	else
	{
		for (unsigned k = 0; k < 3; ++k) color[2][k] = (uint8_t)((color[0][k] + color[1][k]) / 2);
		color[3][0] = color[3][1] = color[3][2] = 0;
	}
	uint32_t color_bits = (uint32_t)src[12] | ((uint32_t)src[13] << 8) | ((uint32_t)src[14] << 16) | ((uint32_t)src[15] << 24);
	for (unsigned i = 0; i < 16; ++i)
	{
		uint8_t *out = texels + i * 4;
		const unsigned ci = (color_bits >> (2 * i)) & 3u;
		const bool clear = transparent && ci == 3u;
		out[0] = clear ? 0 : color[ci][0];
		out[1] = clear ? 0 : color[ci][1];
		out[2] = clear ? 0 : color[ci][2];
		out[3] = alpha[(alpha_bits >> (3 * i)) & 7u];
	}
}

bool RadianceMaterialAtlas_Texel (const radiance_material_atlas_t *atlas, uint32_t layer,
	uint32_t x, uint32_t y, uint8_t rgba[4])
{
	return RadianceMaterialAtlas_ReadRect (atlas, layer, x, y, 1, 1, rgba);
}

bool RadianceMaterialAtlas_ReadRect (const radiance_material_atlas_t *atlas, uint32_t layer,
	uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint8_t *rgba)
{
	if (!atlas || !atlas->rgba || !rgba || !width || !height || !atlas->width || !atlas->height) return false;
	if (layer >= atlas->layers || x > atlas->width || width > atlas->width - x ||
		y > atlas->height || height > atlas->height - y) return false;
	if (!atlas->compressed)
	{
		for (uint32_t row = 0; row < height; ++row)
			memcpy (rgba + (size_t)row * width * 4,
				atlas->rgba + (((size_t)layer * atlas->height + y + row) * atlas->width + x) * 4,
				(size_t)width * 4);
		return true;
	}
	const uint32_t across = (atlas->width + 3u) / 4u, down = (atlas->height + 3u) / 4u;
	const size_t layer_bytes = (size_t)across * down * RC_ATLAS_BLOCK_BYTES;
	if ((size_t)layer > SIZE_MAX / (layer_bytes ? layer_bytes : 1)) return false;
	const uint8_t *base = atlas->rgba + (size_t)layer * layer_bytes;
	const uint32_t block_x0 = x / 4u, block_y0 = y / 4u;
	const uint32_t block_x1 = (x + width - 1u) / 4u, block_y1 = (y + height - 1u) / 4u;
	for (uint32_t by = block_y0; by <= block_y1; ++by)
		for (uint32_t bx = block_x0; bx <= block_x1; ++bx)
		{
			if (by >= down || bx >= across) return false;
			uint8_t texels[16 * 4];
			RadianceMaterialAtlas_DecodeBlock (base + ((size_t)by * across + bx) * RC_ATLAS_BLOCK_BYTES, texels);
			for (uint32_t ty = 0; ty < 4; ++ty)
				for (uint32_t tx = 0; tx < 4; ++tx)
				{
					const uint32_t gx = bx * 4u + tx, gy = by * 4u + ty;
					if (gx < x || gx >= x + width || gy < y || gy >= y + height) continue;
					memcpy (rgba + ((size_t)(gy - y) * width + (gx - x)) * 4, texels + (ty * 4u + tx) * 4, 4);
				}
		}
	return true;
}

/* Copy one image into a layer, padded to whole 4x4 blocks by replicating its
 * last column and row so block compression does not draw from empty texels. */
static void RadianceMaterialAtlas_CopyPadded (const radiance_material_image_t *image, uint8_t *layer,
	uint32_t layer_width, uint32_t x, uint32_t y, uint32_t padded_width, uint32_t padded_height)
{
	const uint32_t width = image->width, height = image->height;
	for (uint32_t row = 0; row < height; ++row)
	{
		uint8_t *dest = layer + ((size_t)(y + row) * layer_width + x) * 4;
		memcpy (dest, image->rgba + (size_t)row * width * 4, (size_t)width * 4);
		for (uint32_t px = width; px < padded_width; ++px)
			memcpy (dest + (size_t)px * 4, dest + (size_t)(width - 1) * 4, 4);
	}
	for (uint32_t row = height; row < padded_height; ++row)
		memcpy (layer + ((size_t)(y + row) * layer_width + x) * 4,
			layer + ((size_t)(y + height - 1) * layer_width + x) * 4, (size_t)padded_width * 4);
}

static void RadianceMaterialAtlas_EncodeLayer (const uint8_t *layer, uint32_t width, uint32_t height,
	uint8_t *dest)
{
	const uint32_t across = (width + 3u) / 4u, down = (height + 3u) / 4u;
	for (uint32_t by = 0; by < down; ++by)
		for (uint32_t bx = 0; bx < across; ++bx)
		{
			uint8_t texels[16 * 4];
			for (uint32_t ty = 0; ty < 4; ++ty)
				for (uint32_t tx = 0; tx < 4; ++tx)
				{
					const uint32_t sx = bx * 4u + tx < width ? bx * 4u + tx : width - 1u;
					const uint32_t sy = by * 4u + ty < height ? by * 4u + ty : height - 1u;
					memcpy (texels + (ty * 4u + tx) * 4, layer + ((size_t)sy * width + sx) * 4, 4);
				}
			stb_compress_dxt_block (dest, texels, 1, STB_DXT_NORMAL);
			dest += RC_ATLAS_BLOCK_BYTES;
		}
}

bool RadianceMaterialAtlas_Build (radiance_material_atlas_t *atlas, const radiance_material_source_t *sources,
	size_t count, uint32_t max_dimension, const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes)
{
	radiance_material_atlas_t pending = {0};
	radiance_placement_t *placements = NULL;
	radiance_pack_order_t *order = NULL;
	uint32_t page_offset[RC_ATLAS_PAGES];
	uint32_t page_cap[RC_ATLAS_PAGES];
	uint64_t capacity = 0;
	if (!atlas || (!sources && count) || !count || max_dimension < RC_ATLAS_BLOCK || !max_layers ||
		count > SIZE_MAX / sizeof (*pending.materials) || count > SIZE_MAX / (2 * sizeof (*placements))) return false;
	const uint32_t max_aligned = max_dimension & ~(RC_ATLAS_BLOCK - 1u);
	if (max_aligned < RC_ATLAS_BLOCK) return false;
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
	{
		page_cap[p] = max_layers[p] > RADIANCE_ATLAS_LAYER_MASK ? RADIANCE_ATLAS_LAYER_MASK : max_layers[p];
		capacity += page_cap[p];
	}
	if (!capacity) return false;
	/* Choose page dimensions from the largest 4x4-padded source. */
	pending.width = pending.height = RC_ATLAS_BLOCK;
	pending.material_count = count;
	bool any_image = false;
	for (size_t i = 0; i < count; ++i)
	{
		const radiance_material_image_t *images[2] = {&sources[i].albedo, &sources[i].emission};
		if (!sources[i].sky && !images[0]->rgba) return false;
		for (int j = 0; j < 2; ++j)
		{
			const radiance_material_image_t *image = images[j];
			if (!image->rgba) { if (image->width || image->height) return false; continue; }
			if (!image->width || !image->height || image->width > max_aligned || image->height > max_aligned) return false;
			const uint32_t padded_width = RadianceMaterialAtlas_Pad4 (image->width);
			const uint32_t padded_height = RadianceMaterialAtlas_Pad4 (image->height);
			if (padded_width > max_aligned || padded_height > max_aligned) return false;
			if (padded_width > pending.width) pending.width = padded_width;
			if (padded_height > pending.height) pending.height = padded_height;
			any_image = true;
		}
	}
	if (any_image)
	{
		/* A power-of-two page (at least 8 texels when permitted) allows smaller
		 * images to share space without exploding dimensions to their LCM. */
		const uint32_t page_floor = max_dimension >= 8u ? 8u : max_aligned;
		uint32_t dimensions[2] = {pending.width, pending.height};
		for (int axis = 0; axis < 2; ++axis)
		{
			uint32_t rounded = page_floor;
			while (rounded < dimensions[axis])
			{
				if (rounded > max_aligned / 2u) { rounded = max_aligned; break; }
				rounded *= 2u;
			}
			dimensions[axis] = rounded;
		}
		pending.width = dimensions[0]; pending.height = dimensions[1];
	}
	placements = calloc (count * 2, sizeof (*placements));
	order = malloc (count * 2 * sizeof (*order));
	if (!placements || !order) goto fail;
	size_t order_count = 0;
	for (size_t i = 0; i < count; ++i)
	{
		const radiance_material_image_t *images[2] = {&sources[i].albedo, &sources[i].emission};
		for (uint32_t j = 0; j < 2; ++j)
			if (images[j]->rgba)
				order[order_count++] = (radiance_pack_order_t){
					RadianceMaterialAtlas_Pad4 (images[j]->height), RadianceMaterialAtlas_Pad4 (images[j]->width),
					(uint32_t)(2 * i + j)};
	}
	qsort (order, order_count, sizeof (*order), RadianceMaterialAtlas_CompareOrder);
	uint32_t page = 0, local = 0, x = 0, y = 0, row_height = 0;
	bool started = false;
	for (size_t i = 0; i < order_count; ++i)
	{
		const uint32_t width = order[i].width, height = order[i].height;
		if (!started)
		{
			while (page < RC_ATLAS_PAGES && !page_cap[page]) ++page;
			if (page >= RC_ATLAS_PAGES) goto fail;
			pending.page_layers[page] = 1; local = 0; started = true;
		}
		if (width > pending.width - x) { x = 0; y += row_height; row_height = 0; }
		if (height > pending.height - y)
		{
			if (local + 1u < page_cap[page])
			{
				++local;
				if (pending.page_layers[page] < local + 1u) pending.page_layers[page] = local + 1u;
			}
			else
			{
				uint32_t next = page + 1u;
				while (next < RC_ATLAS_PAGES && !page_cap[next]) ++next;
				if (next >= RC_ATLAS_PAGES) goto fail;
				page = next; local = 0; pending.page_layers[page] = 1;
			}
			x = y = row_height = 0;
		}
		placements[order[i].slot] = (radiance_placement_t){page, local, x, y};
		x += width;
		if (height > row_height) row_height = height;
	}
	/* A sky-only world has no texels to pack, but the descriptor still needs a
	 * valid compressed image. One transparent block is enough. */
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p) page_offset[p] = 0;
	uint32_t total_layers = 0;
	if (!started) { pending.width = pending.height = compress ? RC_ATLAS_BLOCK : 1; pending.page_layers[0] = 1; }
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p)
	{
		page_offset[p] = total_layers;
		total_layers += pending.page_layers[p];
		if (pending.page_layers[p]) pending.page_count = p + 1u;
	}
	pending.layers = total_layers;
	const size_t layer_bytes = compress ? RadianceMaterialAtlas_LayerBytes (pending.width, pending.height)
		: (size_t)pending.width * pending.height * 4;
	if (!layer_bytes || total_layers > SIZE_MAX / layer_bytes) goto fail;
	pending.bytes = layer_bytes * total_layers;
	if (pending.bytes > max_bytes) goto fail;
	pending.materials = calloc (count, sizeof (*pending.materials));
	pending.rgba = calloc (1, pending.bytes);
	if (!pending.materials || !pending.rgba) goto fail;
	for (size_t i = 0; i < count; ++i)
	{
		radiance_material_t *material = &pending.materials[i];
		const radiance_material_image_t *images[2] = {&sources[i].albedo, &sources[i].emission};
		if (!sources[i].sky) material->albedo_alpha[0] = material->albedo_alpha[1] = material->albedo_alpha[2] = material->albedo_alpha[3] = 1;
		for (int j = 0; j < 2; ++j)
		{
			const radiance_material_image_t *image = images[j];
			if (!image->rgba) continue;
			radiance_placement_t placement = placements[2 * i + j];
			uint32_t *rect = j ? material->emission_rect : material->albedo_rect;
			/* Keep the original size for UV addressing; the page holds it padded. */
			rect[0] = placement.x; rect[1] = placement.y; rect[2] = image->width; rect[3] = image->height;
			material->layers_flags[j] = Radiance_AtlasPack (placement.page, placement.layer);
			material->layers_flags[2] |= j ? RADIANCE_MATERIAL_EMISSION_TEXTURE : RADIANCE_MATERIAL_ALBEDO_TEXTURE;
			if (j) material->emission[0] = material->emission[1] = material->emission[2] = material->emission[3] = 1;
		}
	}
	if (compress)
	{
		/* Encode one page layer at a time so the uncompressed picture never has
		 * to exist for more than a single layer. */
		uint8_t *layer = malloc ((size_t)pending.width * pending.height * 4);
		if (!layer) goto fail;
		for (uint32_t L = 0; L < total_layers; ++L)
		{
			memset (layer, 0, (size_t)pending.width * pending.height * 4);
			for (size_t i = 0; i < count; ++i)
				for (int j = 0; j < 2; ++j)
				{
					const radiance_material_image_t *image = j ? &sources[i].emission : &sources[i].albedo;
					if (!image->rgba) continue;
					const radiance_placement_t placement = placements[2 * i + j];
					if (page_offset[placement.page] + placement.layer != L) continue;
					RadianceMaterialAtlas_CopyPadded (image, layer, pending.width, placement.x, placement.y,
						RadianceMaterialAtlas_Pad4 (image->width), RadianceMaterialAtlas_Pad4 (image->height));
				}
			RadianceMaterialAtlas_EncodeLayer (layer, pending.width, pending.height,
				pending.rgba + (size_t)L * layer_bytes);
		}
		free (layer);
	}
	else
	{
		for (size_t i = 0; i < count; ++i)
			for (int j = 0; j < 2; ++j)
			{
				const radiance_material_image_t *image = j ? &sources[i].emission : &sources[i].albedo;
				if (!image->rgba) continue;
				const radiance_placement_t placement = placements[2 * i + j];
				const size_t global_layer = (size_t)page_offset[placement.page] + placement.layer;
				RadianceMaterialAtlas_CopyPadded (image, pending.rgba + global_layer * layer_bytes, pending.width,
					placement.x, placement.y, RadianceMaterialAtlas_Pad4 (image->width), RadianceMaterialAtlas_Pad4 (image->height));
			}
	}
	pending.compressed = compress;
	free (placements);
	free (order);
	RadianceMaterialAtlas_Clear (atlas);
	*atlas = pending;
	return true;
fail:
	free (placements);
	free (order);
	RadianceMaterialAtlas_Clear (&pending);
	return false;
}
