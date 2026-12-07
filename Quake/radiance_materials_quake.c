#include "quakedef.h"
#include "radiance_materials_quake.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern cvar_t gl_fullbrights, gl_nocolors;
extern gltexture_t *playertextures[MAX_SCOREBOARD];

typedef struct
{
	radiance_quake_material_t source;
	uint64_t signature;
	radiance_material_t packed;
} radiance_quake_atlas_record_t;

struct radiance_quake_atlas_cache_s
{
	radiance_quake_atlas_record_t *records;
	size_t count, max_bytes;
	uint32_t max_dimension, max_layers[RC_ATLAS_PAGES];
	bool compressed;
	const uint8_t *pixels;
	uint32_t width, height, layers;
	size_t bytes;
};

uint32_t (*radiance_quake_material_transmission) (const gltexture_t *texture);

static uint32_t RadianceQuakeMaterials_Transmission (const gltexture_t *texture)
{
	return texture && radiance_quake_material_transmission ? radiance_quake_material_transmission (texture) : 0;
}

qboolean (*radiance_quake_material_emission) (const gltexture_t *texture, float emission[3]);

/* The light a material gives of itself, linear RGB; false and all zero for none. */
static bool RadianceQuakeMaterials_Emission (const gltexture_t *texture, float emission[3])
{
	emission[0] = emission[1] = emission[2] = 0;
	if (!texture || !radiance_quake_material_emission || !radiance_quake_material_emission (texture, emission))
	{
		emission[0] = emission[1] = emission[2] = 0;
		return false;
	}
	for (int c = 0; c < 3; ++c)
		if (!isfinite (emission[c]) || emission[c] < 0) emission[c] = 0;
	return emission[0] > 0 || emission[1] > 0 || emission[2] > 0;
}

/* The multiple of its material's light an entry gives: 1 where the map gives none. */
static float RadianceQuakeMaterials_Scale (const radiance_quake_material_t *entry)
{
	return entry->emission_scale > 0 && isfinite (entry->emission_scale) ? entry->emission_scale : 1.0f;
}

/* A material with no emission picture still gives light when its material
 * says it does: the record carries that light as a constant, which the
 * shaders (RC_MaterialEmission) and the emissive lights read where there is
 * no picture. `color`, when given, receives the same light for the emissive
 * lights. A picture keeps its colour. Either way the light is `scale` times
 * the material's, for the faces a map gives a multiple of it. */
static void RadianceQuakeMaterials_ApplyEmission (radiance_material_t *record, const gltexture_t *albedo, bool sky, float scale, double color[3])
{
	if (sky) return;
	float emission[3];
	if (!(record->layers_flags[2] & RADIANCE_MATERIAL_EMISSION_TEXTURE) && RadianceQuakeMaterials_Emission (albedo, emission))
	{
		for (int c = 0; c < 3; ++c)
		{
			record->emission[c] = emission[c];
			if (color) color[c] = emission[c];
		}
		record->emission[3] = 1;
	}
	if (scale == 1.0f) return;
	record->emission[3] *= scale;
	if (color)
		for (int c = 0; c < 3; ++c) color[c] *= scale;
}

static void RadianceQuakeMaterials_ClearAtlasCache (struct radiance_quake_atlas_cache_s *cache)
{
	if (cache) { free (cache->records); free (cache); }
}

void RadianceQuakeMaterials_Init (radiance_quake_materials_t *materials)
{
	if (materials) memset (materials, 0, sizeof (*materials));
}

void RadianceQuakeMaterials_Clear (radiance_quake_materials_t *materials)
{
	if (!materials) return;
	RadianceQuakeMaterials_ClearAtlasCache (materials->atlas_cache);
	free (materials->entries);
	memset (materials, 0, sizeof (*materials));
}

void RadianceQuakeMaterials_SetBrushFrame (radiance_quake_materials_t *materials, int frame)
{
	/* R_TextureAnimation treats frame as a boolean alternate-sequence flag. */
	if (materials) materials->brush_frame = frame != 0;
}

static uint32_t RadianceQuakeMaterials_Add (radiance_quake_materials_t *materials, radiance_quake_material_t value)
{
	if (!materials) return UINT32_MAX;
	for (size_t i = 0; i < materials->count; ++i)
	{
		const radiance_quake_material_t *old = &materials->entries[i];
		/* Dedup by texture identity (albedo + emission + sky + animation
		 * frame), not by the brush pointer. Many brushes in a large world can
		 * reference different texture_t wrappers around the same gltexture;
		 * they should share one atlas slot. */
		if (old->albedo == value.albedo && old->emission == value.emission &&
			old->brush_frame == value.brush_frame && old->sky == value.sky &&
			RadianceQuakeMaterials_Scale (old) == RadianceQuakeMaterials_Scale (&value))
			return (uint32_t)i;
	}
	if (materials->count >= UINT32_MAX) return UINT32_MAX;
	if (materials->count == materials->capacity)
	{
		size_t capacity = materials->capacity ? materials->capacity * 2 : 64;
		if (capacity < materials->capacity || capacity > SIZE_MAX / sizeof (*materials->entries)) return UINT32_MAX;
		void *entries = realloc (materials->entries, capacity * sizeof (*materials->entries));
		if (!entries) return UINT32_MAX;
		materials->entries = entries; materials->capacity = capacity;
	}
	materials->entries[materials->count] = value;
	return (uint32_t)materials->count++;
}

bool RadianceQuakeMaterials_Pin (radiance_quake_materials_t *materials, const gltexture_t *albedo, const gltexture_t *emission)
{
	radiance_quake_material_t value = {.albedo = albedo, .emission = emission, .pinned = true};
	uint32_t index = RadianceQuakeMaterials_Add (materials, value);
	if (index == UINT32_MAX) return false;
	materials->entries[index].pinned = true;
	return true;
}

bool RadianceQuakeMaterials_ClearPins (radiance_quake_materials_t *materials)
{
	bool released = false;
	if (materials)
		for (size_t i = 0; i < materials->count; ++i)
		{
			released |= materials->entries[i].pinned;
			materials->entries[i].pinned = false;
		}
	return released;
}

uint32_t RadianceQuakeMaterials_Brush (const texture_t *texture, void *user)
{
	radiance_quake_materials_t *materials = user;
	if (!materials || !texture) return UINT32_MAX;
	/* Resolve the texture_t wrapper to its underlying gltexture so that
	 * brushes sharing the same image dedup to one material entry. */
	radiance_quake_material_t value = {.brush = texture, .albedo = texture->gltexture,
		.emission = texture->fullbright, .brush_frame = materials->brush_frame,
		.sky = texture->type == TEXTYPE_SKY, .emission_scale = Mod_TextureEmissionScale (texture)};
	return RadianceQuakeMaterials_Add (materials, value);
}

uint32_t RadianceQuakeMaterials_Alias (const entity_t *entity, uint32_t surface,
	const gltexture_t *texture, const gltexture_t *fullbright, void *user)
{
	(void)surface;
	if (!entity || !texture || !user) return UINT32_MAX;
	/* Match the normal alias renderer's player-color substitution. */
	if (entity->colormap != vid.colormap && !gl_nocolors.value && cl.entities && cl.maxclients > 0)
	{
		uintptr_t address = (uintptr_t)entity, first = (uintptr_t)&cl.entities[1], last = (uintptr_t)&cl.entities[cl.maxclients];
		if (address >= first && address <= last && (address - first) % sizeof (*entity) == 0)
		{
			size_t player = (address - first) / sizeof (*entity);
			if (player < MAX_SCOREBOARD && playertextures[player]) texture = playertextures[player];
		}
	}
	radiance_quake_material_t value = {.albedo = texture, .emission = fullbright};
	return RadianceQuakeMaterials_Add (user, value);
}

static const texture_t *RadianceQuakeMaterials_Animated (const radiance_quake_material_t *entry)
{
	return entry->brush && !entry->sky ? R_TextureAnimation ((texture_t *)entry->brush, entry->brush_frame) : entry->brush;
}

/* The current albedo and emission images of a material, for bindless sampling.
 * Either may be NULL (sky, no fullbright, or not loaded yet). */
void RadianceQuakeMaterials_Views (const radiance_quake_material_t *entry,
	const gltexture_t **albedo, const gltexture_t **emission)
{
	if (!entry) { if (albedo) *albedo = NULL; if (emission) *emission = NULL; return; }
	const texture_t *animated = RadianceQuakeMaterials_Animated (entry);
	if (albedo) *albedo = animated && !entry->sky ? animated->gltexture : entry->albedo;
	if (emission) *emission = animated && !entry->sky ? animated->fullbright : entry->emission;
}

static uint64_t RadianceQuakeMaterials_Hash (uint64_t hash, const void *data, size_t size)
{
	const uint8_t *bytes = data;
	while (size--) { hash ^= *bytes++; hash *= UINT64_C (1099511628211); }
	return hash;
}

static uint64_t RadianceQuakeMaterials_TextureHash (uint64_t hash, const gltexture_t *texture)
{
	hash = RadianceQuakeMaterials_Hash (hash, &texture, sizeof (texture));
	if (!texture) return hash;
	/* Not the image: a streamed texture gets another image whenever its mips come or go, with the same pixels. */
	hash = RadianceQuakeMaterials_Hash (hash, &texture->content_id, sizeof (texture->content_id));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->source_crc, sizeof (texture->source_crc));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->source_width, sizeof (texture->source_width));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->source_height, sizeof (texture->source_height));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->source_format, sizeof (texture->source_format));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->source_offset, sizeof (texture->source_offset));
	hash = RadianceQuakeMaterials_Hash (hash, texture->source_file, strlen (texture->source_file));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->path_id, sizeof (texture->path_id));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->shirt, sizeof (texture->shirt));
	hash = RadianceQuakeMaterials_Hash (hash, &texture->pants, sizeof (texture->pants));
	return RadianceQuakeMaterials_Hash (hash, &texture->flags, sizeof (texture->flags));
}

uint64_t RadianceQuakeMaterials_Revision (const radiance_quake_materials_t *materials)
{
	if (!materials) return 0;
	uint64_t hash = UINT64_C (1469598103934665603);
	hash = RadianceQuakeMaterials_Hash (hash, &materials->count, sizeof (materials->count));
	bool fullbright_enabled = gl_fullbrights.value != 0;
	hash = RadianceQuakeMaterials_Hash (hash, &fullbright_enabled, sizeof (fullbright_enabled));
	for (size_t i = 0; i < materials->count; ++i)
	{
		const radiance_quake_material_t *entry = &materials->entries[i];
		const texture_t *animated = RadianceQuakeMaterials_Animated (entry);
		const gltexture_t *base = animated && !entry->sky ? animated->gltexture : entry->albedo;
		const gltexture_t *emission = animated && !entry->sky ? animated->fullbright : entry->emission;
		hash = RadianceQuakeMaterials_TextureHash (hash, base);
		hash = RadianceQuakeMaterials_TextureHash (hash, fullbright_enabled ? emission : NULL);
		const uint32_t transmission = RadianceQuakeMaterials_Transmission (base);
		hash = RadianceQuakeMaterials_Hash (hash, &transmission, sizeof (transmission));
		float light[3];
		RadianceQuakeMaterials_Emission (entry->sky ? NULL : base, light);
		hash = RadianceQuakeMaterials_Hash (hash, light, sizeof (light));
		const float scale = RadianceQuakeMaterials_Scale (entry);
		hash = RadianceQuakeMaterials_Hash (hash, &scale, sizeof (scale));
		if (fullbright_enabled && !emission && animated && TEXTYPE_ISLIQUID (animated->type) &&
			base && base->source_format != SRC_INDEXED && !animated->palette)
		{
			hash = RadianceQuakeMaterials_Hash (hash, &animated->width, sizeof (animated->width));
			hash = RadianceQuakeMaterials_Hash (hash, &animated->height, sizeof (animated->height));
			hash = RadianceQuakeMaterials_Hash (hash, &animated->source_offset, sizeof (animated->source_offset));
			hash = RadianceQuakeMaterials_Hash (hash, animated->source_file, strlen (animated->source_file));
		}
		hash = RadianceQuakeMaterials_Hash (hash, &entry->sky, sizeof (entry->sky));
	}
	return hash;
}

static uint8_t RadianceQuakeMaterials_Translate (const gltexture_t *texture, uint8_t index)
{
	if (texture->shirt < 0 || texture->pants < 0) return index;
	int color = -1, offset = -1;
	if (index >= TOP_RANGE && index < TOP_RANGE + 16) { color = texture->shirt * 16; offset = index - TOP_RANGE; }
	else if (index >= BOTTOM_RANGE && index < BOTTOM_RANGE + 16) { color = texture->pants * 16; offset = index - BOTTOM_RANGE; }
	if (color < 0 || color > 240) return index;
	return (uint8_t)(color + (color < 128 ? offset : 15 - offset));
}

static bool RadianceQuakeMaterials_ReadFile (int handle, uint8_t *data, size_t size)
{
	while (size)
	{
		int chunk = size > INT_MAX ? INT_MAX : (int)size;
		if (Sys_FileRead (handle, data, chunk) != chunk) return false;
		data += chunk;
		size -= (size_t)chunk;
	}
	return true;
}

/* An inventory whose images do not fit the atlas's bytes at their own size is not refused: its images are made
 * smaller. Every image is halved until its longer side is within `cap`, which is the same for all of them and the
 * largest of 64, 128, 256... at which they fit; 0 is no cap, and what fits without is untouched. What the atlas is
 * read for is the colour of a patch that light bounces off, which a small image gives as well as a large one. */
#define RADIANCE_MATERIAL_SMALLEST_CAP 64u

static void RadianceQuakeMaterials_Fit (uint32_t *width, uint32_t *height, uint32_t cap)
{
	while (cap && (*width > cap || *height > cap))
	{
		*width = *width > 1 ? *width / 2 : 1;
		*height = *height > 1 ? *height / 2 : 1;
	}
}

/* The next cap down, or 0 when there is none: from no cap, the largest that makes the largest image smaller. */
static uint32_t RadianceQuakeMaterials_NextCap (uint32_t cap, uint32_t largest)
{
	if (cap) return cap / 2 >= RADIANCE_MATERIAL_SMALLEST_CAP ? cap / 2 : 0;
	if (largest <= RADIANCE_MATERIAL_SMALLEST_CAP) return 0;
	uint32_t next = RADIANCE_MATERIAL_SMALLEST_CAP;
	while (next * 2 < largest) next *= 2;
	return next;
}

/* A new image of to_width x to_height, each pixel the average of the block of the source it stands for. */
static uint8_t *RadianceQuakeMaterials_Shrink (const uint8_t *rgba, uint32_t width, uint32_t height, uint32_t to_width, uint32_t to_height)
{
	if (!rgba || !to_width || !to_height || to_width > width || to_height > height || (size_t)to_width > SIZE_MAX / 4 / to_height) return NULL;
	uint8_t *out = malloc ((size_t)to_width * to_height * 4);
	if (!out) return NULL;
	const uint32_t across = width / to_width, down = height / to_height;
	for (uint32_t y = 0; y < to_height; ++y)
		for (uint32_t x = 0; x < to_width; ++x)
		{
			uint64_t sum[4] = {0, 0, 0, 0};
			for (uint32_t v = 0; v < down; ++v)
			{
				const uint8_t *row = rgba + ((size_t)(y * down + v) * width + (size_t)x * across) * 4;
				for (uint32_t u = 0; u < across; ++u, row += 4)
					for (int c = 0; c < 4; ++c) sum[c] += row[c];
			}
			const uint64_t pixels = (uint64_t)across * down;
			for (int c = 0; c < 4; ++c) out[((size_t)y * to_width + x) * 4 + c] = (uint8_t)((sum[c] + pixels / 2) / pixels);
		}
	return out;
}

/* Images decoded in one building of the atlas, by the texture manager's content number: a model written out with a
 * file for every surface has the same picture under many names, and it is read once. */
typedef struct
{
	unsigned int content_id;
	radiance_material_image_t image;
} radiance_quake_decoded_t;
typedef struct
{
	radiance_quake_decoded_t *items;
	size_t count, capacity;
} radiance_quake_decodes_t;

static void RadianceQuakeMaterials_ForgetDecodes (radiance_quake_decodes_t *decodes)
{
	for (size_t i = 0; i < decodes->count; ++i) free ((void *)decodes->items[i].image.rgba);
	free (decodes->items);
	memset (decodes, 0, sizeof (*decodes));
}

/* Re-read the exact source, following TexMgr_ReloadImage's path/offset rules.
 * The caller owns the malloc-backed converted RGBA pixels. */
static bool RadianceQuakeMaterials_Load (const gltexture_t *texture, bool emissive,
	uint32_t max_dimension, uint32_t cap, radiance_quake_decodes_t *decodes, radiance_material_image_t *result)
{
	if (!texture || !result || !texture->source_width || !texture->source_height ||
		texture->source_width > max_dimension || texture->source_height > max_dimension ||
		texture->source_width > SIZE_MAX / texture->source_height) return false;
	size_t count = (size_t)texture->source_width * texture->source_height;
	if (count > SIZE_MAX / 4 || count > INT_MAX) return false;
	uint8_t *data = NULL, *allocated = NULL;
	bool engine_allocated = false;
	enum srcformat format = texture->source_format;
	uint32_t width = texture->source_width, height = texture->source_height;
	size_t palette_offset = 0, palette_count = 0;
	/* A whole image file has nothing of the texture in its pixels but its contents: one decode serves every texture of them. */
	const bool shareable = decodes && texture->content_id && format == SRC_RGBA && texture->source_file[0] && !texture->source_offset;
	for (size_t i = 0; shareable && i < decodes->count; ++i)
		if (decodes->items[i].content_id == texture->content_id)
		{
			const radiance_material_image_t *made = &decodes->items[i].image;
			uint8_t *copy = malloc ((size_t)made->width * made->height * 4);
			if (!copy) return false;
			memcpy (copy, made->rgba, (size_t)made->width * made->height * 4);
			*result = (radiance_material_image_t){copy, made->width, made->height};
			return true;
		}
	if (texture->source_file[0] && texture->source_offset)
	{
		/* COM_OpenFile supports both disk-backed and memory-backed packs. The
		 * returned handle is positioned at the beginning of this pack member,
		 * so source_offset must be relative to that position, not the PAK. */
		int handle = -1;
		qfilesize_t file_size = COM_OpenFile (texture->source_file, &handle, NULL);
		if (handle < 0 || file_size < 0 || texture->source_offset > (src_offset_t)file_size)
		{ if (handle >= 0) Sys_FileClose (handle); return false; }
		qfileofs_t file_start = Sys_FilePos (handle);
		if (file_start < 0 || (uint64_t)texture->source_offset > (uint64_t)(LLONG_MAX - file_start))
		{ Sys_FileClose (handle); return false; }
		size_t bytes = format == SRC_RGBA ? count * 4 : count;
		if (format == SRC_INDEXED_PALETTE)
		{
			if (count % 64 || count / 64 > (SIZE_MAX - 2) / 85) { Sys_FileClose (handle); return false; }
			palette_offset = count / 64 * 85;
			bytes = palette_offset + 2;
		}
		else if (format != SRC_INDEXED && format != SRC_RGBA) { Sys_FileClose (handle); return false; }
		if (bytes > (uint64_t)file_size - texture->source_offset ||
			Sys_FileSeek (handle, file_start + (qfileofs_t)texture->source_offset))
		{ Sys_FileClose (handle); return false; }
		allocated = malloc (bytes);
		if (!allocated || !RadianceQuakeMaterials_ReadFile (handle, allocated, bytes))
		{ free (allocated); Sys_FileClose (handle); return false; }
		if (format == SRC_INDEXED_PALETTE)
		{
			palette_count = allocated[palette_offset] | ((size_t)allocated[palette_offset + 1] << 8);
			if (!palette_count || palette_count > 256 || palette_count > (SIZE_MAX - bytes) / 3 ||
				bytes + palette_count * 3 > (uint64_t)file_size - texture->source_offset)
			{ free (allocated); Sys_FileClose (handle); return false; }
			void *grown = realloc (allocated, bytes + palette_count * 3);
			if (!grown) { free (allocated); Sys_FileClose (handle); return false; }
			allocated = grown;
			if (!RadianceQuakeMaterials_ReadFile (handle, allocated + bytes, palette_count * 3))
			{ free (allocated); Sys_FileClose (handle); return false; }
		}
		Sys_FileClose (handle); data = allocated;
	}
	else if (texture->source_file[0])
	{
		int w = (int)width, h = (int)height;
		data = Image_LoadImage (texture->source_file, &w, &h, &format, texture->path_id);
		allocated = data; engine_allocated = true;
		if (!data || w <= 0 || h <= 0 || (uint32_t)w != width || (uint32_t)h != height ||
			(format != SRC_INDEXED && format != SRC_RGBA))
		{
			Con_Printf ("Radiance: material image read failed: %s file=%s expected=%ux%u read=%dx%d format=%d loaded=%d\n",
				texture->name, texture->source_file, width, height, w, h, (int)format, data != NULL);
			goto failed;
		}
	}
	else if (texture->source_offset)
	{
		data = (uint8_t *)(uintptr_t)texture->source_offset;
		if (format == SRC_INDEXED_PALETTE)
		{
			if (count % 64 || count / 64 > (SIZE_MAX - 2) / 85) goto failed;
			palette_offset = count / 64 * 85;
			palette_count = data[palette_offset] | ((size_t)data[palette_offset + 1] << 8);
			if (!palette_count || palette_count > 256) goto failed;
		}
		else if (format != SRC_INDEXED && format != SRC_RGBA) goto failed;
	}
	if (!data) goto failed;
	uint8_t *rgba = malloc (count * 4);
	if (!rgba) goto failed;
	if (format == SRC_RGBA)
		memcpy (rgba, data, count * 4);
	else for (size_t i = 0; i < count; ++i)
	{
		uint8_t index = RadianceQuakeMaterials_Translate (texture, data[i]);
		uint8_t *pixel = rgba + i * 4;
		if (format == SRC_INDEXED_PALETTE)
		{
			if (index >= palette_count) { free (rgba); goto failed; }
			memcpy (pixel, data + palette_offset + 2 + (size_t)index * 3, 3);
		}
		else memcpy (pixel, (const uint8_t *)&d_8to24table[index], 3);
		if ((emissive && index < 224) || (!emissive && (texture->flags & TEXPREF_NOBRIGHT) && gl_fullbrights.value && index >= 224))
			pixel[0] = pixel[1] = pixel[2] = 0;
		pixel[3] = (texture->flags & TEXPREF_ALPHA) && index == 255 ? 0 : 255;
	}
	if (engine_allocated) Mem_Free (allocated); else free (allocated);
	uint32_t fit_width = width, fit_height = height;
	RadianceQuakeMaterials_Fit (&fit_width, &fit_height, cap);
	if (fit_width != width || fit_height != height)
	{
		uint8_t *smaller = RadianceQuakeMaterials_Shrink (rgba, width, height, fit_width, fit_height);
		free (rgba);
		if (!smaller) return false;
		rgba = smaller; width = fit_width; height = fit_height;
	}
	*result = (radiance_material_image_t){rgba, width, height};
	if (shareable)
	{
		if (decodes->count == decodes->capacity)
		{
			const size_t grown = decodes->capacity ? decodes->capacity * 2 : 64;
			void *memory = grown > decodes->capacity && grown <= SIZE_MAX / sizeof (*decodes->items) ? realloc (decodes->items, grown * sizeof (*decodes->items)) : NULL;
			if (memory) { decodes->items = memory; decodes->capacity = grown; }
		}
		uint8_t *kept = decodes->count < decodes->capacity ? malloc ((size_t)width * height * 4) : NULL;
		if (kept)
		{
			memcpy (kept, rgba, (size_t)width * height * 4);
			decodes->items[decodes->count++] = (radiance_quake_decoded_t){texture->content_id, {kept, width, height}};
		}
	}
	return true;
failed:
	if (engine_allocated) Mem_Free (allocated); else free (allocated);
	return false;
}

static bool RadianceQuakeMaterials_Charge (const gltexture_t *texture, uint32_t max_dimension,
	size_t max_bytes, uint32_t cap, size_t *bytes)
{
	if (!texture || !texture->source_width || !texture->source_height || texture->source_width > max_dimension ||
		texture->source_height > max_dimension || texture->source_width > SIZE_MAX / texture->source_height) return false;
	uint32_t width = texture->source_width, height = texture->source_height;
	RadianceQuakeMaterials_Fit (&width, &height, cap);
	size_t pixels = (size_t)width * height;
	if (pixels > SIZE_MAX / 4 || pixels * 4 > max_bytes || *bytes > max_bytes - pixels * 4) return false;
	*bytes += pixels * 4;
	return true;
}

/* `over_budget` is set when what stopped it is the room there is, which a smaller cap may still make; `final` says
 * no smaller cap will be tried, and only then is that worth a line on the console. */
static bool RadianceQuakeMaterials_LoadSource (const radiance_quake_material_t *entry,
	const texture_t *animated, uint32_t max_dimension, size_t max_bytes, uint32_t cap, bool final,
	radiance_quake_decodes_t *decodes, bool *over_budget, size_t *source_bytes, radiance_material_source_t *source)
{
	const gltexture_t *base = animated && !entry->sky ? animated->gltexture : entry->albedo;
	const gltexture_t *emission = animated && !entry->sky ? animated->fullbright : entry->emission;
	/* An external replacement can hide the original indexed liquid texture
	 * from gltexture. Its BSP source still determines the fullbright mask. */
	gltexture_t original_liquid = {0};
	bool original_mask = false;
	/* Warp textures do not get the separate fullbright image that ordinary
	 * brush textures receive. Quake indexed liquids still contain the same
	 * 224..255 fullbright palette indices (e.g. *lava1). Recover only those
	 * pixels; an ordinary water texture must not become a light. Valve's
	 * per-texture palettes do not have that general convention. */
	bool liquid_mask = !emission && animated && TEXTYPE_ISLIQUID (animated->type) &&
		base && base->source_format == SRC_INDEXED;
	if (liquid_mask) emission = base;
	else if (!emission && animated && TEXTYPE_ISLIQUID (animated->type) && base &&
		!animated->palette && animated->source_offset && animated->width && animated->height)
	{
		original_liquid.source_width = animated->width;
		original_liquid.source_height = animated->height;
		original_liquid.source_format = SRC_INDEXED;
		original_liquid.source_offset = animated->source_offset;
		memcpy (original_liquid.source_file, animated->source_file, sizeof (original_liquid.source_file));
		original_liquid.shirt = original_liquid.pants = -1;
		emission = &original_liquid;
		liquid_mask = original_mask = true;
	}
	(*source).sky = entry->sky;
	if (!entry->sky && !RadianceQuakeMaterials_Charge (base, max_dimension, max_bytes, cap, source_bytes))
	{
		*over_budget = true;
		if (final)
			Con_Printf ("Radiance: material over budget: %s %ux%u used=%zu limit=%zu\n", base ? base->name : "(none)",
				base ? base->source_width : 0, base ? base->source_height : 0, *source_bytes, max_bytes);
		return false;
	}
	if (!entry->sky && !RadianceQuakeMaterials_Load (base, false, max_dimension, cap, decodes, &(*source).albedo))
	{
		Con_Printf ("Radiance: material albedo failed: %s file=%s offset=%llu format=%d\n", base->name, base->source_file,
			(unsigned long long)base->source_offset, (int)base->source_format);
		return false;
	}
	if (gl_fullbrights.value && emission)
	{
		size_t before = *source_bytes;
		const bool charged = RadianceQuakeMaterials_Charge (emission, max_dimension, max_bytes, cap, source_bytes);
		if (!charged && !original_mask) *over_budget = true;
		if (!charged || !RadianceQuakeMaterials_Load (emission, true, max_dimension, cap, decodes, &(*source).emission))
		{
			/* An optional original source can be absent for external WADs or
			 * exceed the atlas budget; keep the replacement material usable. */
			if (!original_mask)
			{
				if (charged || final) Con_Printf ("Radiance: material emission failed: %s file=%s %ux%u format=%d\n", emission->name, emission->source_file,
					emission->source_width, emission->source_height, (int)emission->source_format);
				return false;
			}
			*source_bytes = before;
			return true;
		}
		if (liquid_mask)
		{
			const uint8_t *rgba = (*source).emission.rgba;
			size_t pixels = (size_t)(*source).emission.width * (*source).emission.height;
			bool emits = false;
			for (size_t p = 0; p < pixels && !emits; ++p)
				emits = rgba[p * 4 + 3] && (rgba[p * 4] || rgba[p * 4 + 1] || rgba[p * 4 + 2]);
			if (!emits)
			{
				free ((void *)(*source).emission.rgba);
				(*source).emission = (radiance_material_image_t){0};
				*source_bytes = before;
			}
		}
	}
	return true;
}

/* What RadianceQuakeMaterials_LoadAll loads: a material's source, or with `cached` what an earlier atlas holds of it. */
typedef struct
{
	const radiance_quake_material_t *entry;
	const texture_t *animated;
	const radiance_quake_atlas_record_t *cached;
} radiance_quake_input_t;

static bool RadianceQuakeMaterials_UnpackRecord (const radiance_material_atlas_t *atlas,
	const radiance_quake_atlas_record_t *record, uint32_t max_dimension,
	size_t max_bytes, uint32_t cap, bool *over_budget, size_t *source_bytes, radiance_material_source_t *source, uint8_t *borrowed);
static void RadianceQuakeMaterials_RecordSizes (const radiance_quake_atlas_record_t *record, uint32_t sizes[2][2]);

static void RadianceQuakeMaterials_FreeSources (radiance_material_source_t *sources, uint8_t *borrowed, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		if (!borrowed || !(borrowed[i] & 1u)) free ((void *)sources[i].albedo.rgba);
		if (!borrowed || !(borrowed[i] & 2u)) free ((void *)sources[i].emission.rgba);
	}
	memset (sources, 0, count * sizeof (*sources));
	if (borrowed) memset (borrowed, 0, count);
}

/* The sizes of an input's albedo and emission images before any cap, 0 x 0 for one it has not got. An estimate for
 * choosing a cap: the charge made while loading is what holds. */
static void RadianceQuakeMaterials_InputSizes (const radiance_quake_input_t *input, uint32_t sizes[2][2])
{
	memset (sizes, 0, 2 * sizeof (sizes[0]));
	if (input->cached) { RadianceQuakeMaterials_RecordSizes (input->cached, sizes); return; }
	if (input->entry->sky) return;
	const gltexture_t *textures[2] = {input->animated ? input->animated->gltexture : input->entry->albedo,
		gl_fullbrights.value ? (input->animated ? input->animated->fullbright : input->entry->emission) : NULL};
	for (int kind = 0; kind < 2; ++kind)
		if (textures[kind]) { sizes[kind][0] = textures[kind]->source_width; sizes[kind][1] = textures[kind]->source_height; }
}

/* Loads every input and packs them into `built`, with the images made smaller if that is what it takes to fit
 * max_bytes. On failure nothing is loaded and `built` is as it was. */
static bool RadianceQuakeMaterials_LoadAll (const radiance_quake_input_t *inputs, size_t count,
	const radiance_material_atlas_t *old_atlas, uint32_t max_dimension,
	const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes,
	radiance_material_source_t *sources, uint8_t *borrowed, radiance_material_atlas_t *built)
{
	/* The largest cap at which the images fit with two pages to spare for what packing leaves empty; none if they fit as they are. */
	uint32_t largest = 0, cap = 0;
	uint64_t capacity = 0;
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p) capacity += max_layers[p];
	for (size_t i = 0; i < count; ++i)
	{
		uint32_t sizes[2][2];
		RadianceQuakeMaterials_InputSizes (&inputs[i], sizes);
		for (int kind = 0; kind < 2; ++kind)
			for (int side = 0; side < 2; ++side)
				if (sizes[kind][side] > largest && sizes[kind][side] <= max_dimension) largest = sizes[kind][side];
	}
	for (uint32_t trial = 0;; )
	{
		uint64_t total = trial ? (uint64_t)trial * trial * 8 : 0;
		for (size_t i = 0; i < count; ++i)
		{
			uint32_t sizes[2][2];
			RadianceQuakeMaterials_InputSizes (&inputs[i], sizes);
			for (int kind = 0; kind < 2; ++kind)
			{
				RadianceQuakeMaterials_Fit (&sizes[kind][0], &sizes[kind][1], trial);
				total += (uint64_t)sizes[kind][0] * sizes[kind][1] * 4;
			}
		}
		cap = trial;
		if (total <= max_bytes) break;
		trial = RadianceQuakeMaterials_NextCap (trial, largest);
		if (!trial) break;
	}
	static uint32_t told_cap;
	for (;;)
	{
		const uint32_t next = RadianceQuakeMaterials_NextCap (cap, largest);
		radiance_quake_decodes_t decodes = {0};
		size_t source_bytes = 0;
		bool loaded = true, over_budget = false;
		for (size_t i = 0; i < count && loaded; ++i)
			loaded = inputs[i].cached ?
				RadianceQuakeMaterials_UnpackRecord (old_atlas, inputs[i].cached, max_dimension, max_bytes, cap, &over_budget, &source_bytes, &sources[i], &borrowed[i]) :
				RadianceQuakeMaterials_LoadSource (inputs[i].entry, inputs[i].animated, max_dimension, max_bytes, cap, !next, &decodes, &over_budget, &source_bytes, &sources[i]);
		RadianceQuakeMaterials_ForgetDecodes (&decodes);
		const bool packed = loaded && RadianceMaterialAtlas_Build (built, sources, count, max_dimension, max_layers, compress, max_bytes);
		if (packed)
		{
			if (cap != told_cap)
			{
				if (cap)
					Con_Printf ("Radiance: %zu material images exceed the %zu MB atlas budget at full size; packed at %u across. Raise r_radiance_atlas_mb for more detail.\n",
						count, max_bytes >> 20, cap);
				told_cap = cap;
			}
			return true;
		}
		/* Smaller images are worth trying only if it was room that was short: a file that cannot be read stays so. */
		const bool room = loaded || over_budget;
		if (loaded && !next)
			Con_Printf ("Radiance: material atlas pack failed: %zu sources %zu bytes, limit %zu bytes %llu layers\n", count, source_bytes, max_bytes, (unsigned long long)capacity);
		RadianceQuakeMaterials_FreeSources (sources, borrowed, count);
		if (!room || !next) return false;
		cap = next;
	}
}

bool RadianceQuakeMaterials_BuildAtlas (const radiance_quake_materials_t *materials,
	radiance_material_atlas_t *atlas, uint32_t max_dimension,
	const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes)
{
	if (!materials || !atlas || !materials->count ||
		materials->count > SIZE_MAX / sizeof (radiance_material_source_t)) return false;
	radiance_material_source_t *sources = calloc (materials->count, sizeof (*sources));
	radiance_quake_input_t *inputs = calloc (materials->count, sizeof (*inputs));
	bool success = false;
	if (sources && inputs)
	{
		for (size_t i = 0; i < materials->count; ++i)
			inputs[i] = (radiance_quake_input_t){&materials->entries[i], RadianceQuakeMaterials_Animated (&materials->entries[i]), NULL};
		success = RadianceQuakeMaterials_LoadAll (inputs, materials->count, NULL, max_dimension, max_layers, compress, max_bytes, sources, NULL, atlas);
		if (success) RadianceQuakeMaterials_FreeSources (sources, NULL, materials->count);
		for (size_t i = 0; success && i < materials->count && i < atlas->material_count; ++i)
		{
			const radiance_quake_material_t *entry = &materials->entries[i];
			const gltexture_t *base = inputs[i].animated && !entry->sky ? inputs[i].animated->gltexture : entry->albedo;
			RadianceQuakeMaterials_ApplyEmission (&atlas->materials[i], base, entry->sky, RadianceQuakeMaterials_Scale (entry), NULL);
		}
	}
	free (sources); free (inputs);
	return success;
}

/* A source is an explicit frame, never a clock-dependent animation root.
 * Cached records keep pointer values only for identity comparisons; old source
 * pointers are not dereferenced after registry compaction or model removal. */
static radiance_quake_atlas_record_t RadianceQuakeMaterials_Record (
	const radiance_quake_material_t *entry, const texture_t *frame)
{
	radiance_quake_atlas_record_t record = {0};
	record.source = *entry; record.source.brush = frame; record.source.brush_frame = 0;
	if (frame && !entry->sky)
	{
		record.source.albedo = frame->gltexture;
		record.source.emission = frame->fullbright;
	}
	uint64_t hash = UINT64_C (1469598103934665603);
	bool fullbright = gl_fullbrights.value != 0;
	hash = RadianceQuakeMaterials_Hash (hash, &fullbright, sizeof (fullbright));
	hash = RadianceQuakeMaterials_Hash (hash, &entry->sky, sizeof (entry->sky));
	hash = RadianceQuakeMaterials_TextureHash (hash, record.source.albedo);
	hash = RadianceQuakeMaterials_TextureHash (hash, fullbright ? record.source.emission : NULL);
	if (frame && !entry->sky)
	{
		hash = RadianceQuakeMaterials_Hash (hash, &frame->type, sizeof (frame->type));
		if (TEXTYPE_ISLIQUID (frame->type))
		{
			hash = RadianceQuakeMaterials_Hash (hash, &frame->width, sizeof (frame->width));
			hash = RadianceQuakeMaterials_Hash (hash, &frame->height, sizeof (frame->height));
			hash = RadianceQuakeMaterials_Hash (hash, &frame->palette, sizeof (frame->palette));
			hash = RadianceQuakeMaterials_Hash (hash, &frame->source_offset, sizeof (frame->source_offset));
			hash = RadianceQuakeMaterials_Hash (hash, frame->source_file, strlen (frame->source_file));
		}
	}
	record.signature = hash;
	return record;
}

static bool RadianceQuakeMaterials_SameRecord (const radiance_quake_atlas_record_t *a,
	const radiance_quake_atlas_record_t *b)
{
	/* Dedup by texture identity (albedo, emission, sky) and content
	 * signature, not by the texture_t wrapper pointer. */
	return a->source.albedo == b->source.albedo && a->source.emission == b->source.emission &&
		a->source.sky == b->source.sky && a->signature == b->signature;
}

static size_t RadianceQuakeMaterials_FindRecord (const radiance_quake_atlas_record_t *records,
	size_t count, const radiance_quake_atlas_record_t *wanted)
{
	for (size_t i = 0; i < count; ++i) if (RadianceQuakeMaterials_SameRecord (&records[i], wanted)) return i;
	return SIZE_MAX;
}

static bool RadianceQuakeMaterials_AddRecord (radiance_quake_atlas_record_t **records,
	size_t *count, size_t *capacity, const radiance_quake_material_t *entry, const texture_t *frame)
{
	radiance_quake_atlas_record_t record = RadianceQuakeMaterials_Record (entry, frame);
	if (RadianceQuakeMaterials_FindRecord (*records, *count, &record) != SIZE_MAX) return true;
	if (*count == *capacity)
	{
		size_t grown = *capacity ? *capacity * 2 : 64;
		if (grown < *capacity || grown > SIZE_MAX / sizeof (**records)) return false;
		void *memory = realloc (*records, grown * sizeof (**records));
		if (!memory) return false;
		*records = memory; *capacity = grown;
	}
	(*records)[(*count)++] = record;
	return true;
}

static bool RadianceQuakeMaterials_AddSequence (radiance_quake_atlas_record_t **records,
	size_t *count, size_t *capacity, const radiance_quake_material_t *entry, const texture_t *first)
{
	const texture_t *frame = first;
	/* Match the renderer's bounded animation-chain traversal. A broken chain
 * cannot leave a partial new atlas published. */
	for (unsigned i = 0; frame && i < 100; ++i)
	{
		if (!RadianceQuakeMaterials_AddRecord (records, count, capacity, entry, frame)) return false;
		frame = frame->anim_next;
		if (frame == first) return true;
	}
	return frame == NULL;
}

static radiance_material_t *RadianceQuakeMaterials_SelectRecords (const radiance_quake_materials_t *materials,
	const radiance_quake_atlas_record_t *records, size_t count)
{
	if (materials->count > SIZE_MAX / sizeof (radiance_material_t)) return NULL;
	radiance_material_t *selected = malloc (materials->count * sizeof (*selected));
	if (!selected) return NULL;
	for (size_t i = 0; i < materials->count; ++i)
	{
		radiance_quake_atlas_record_t wanted = RadianceQuakeMaterials_Record (&materials->entries[i],
			RadianceQuakeMaterials_Animated (&materials->entries[i]));
		size_t at = RadianceQuakeMaterials_FindRecord (records, count, &wanted);
		if (at == SIZE_MAX) { free (selected); return NULL; }
		selected[i] = records[at].packed;
		/* A material's parameters are no part of its pixels: read them anew. */
		selected[i].layers_flags[3] = RadianceQuakeMaterials_Transmission (wanted.source.albedo);
		RadianceQuakeMaterials_ApplyEmission (&selected[i], wanted.source.albedo, wanted.source.sky,
			RadianceQuakeMaterials_Scale (&wanted.source), NULL);
	}
	return selected;
}

/* Inventory growth must not reopen every immutable image in a large model.
 * A matching record owns exact decoded texels in the old atlas; recover those
 * before the transactional pack replaces it. Never dereference retired source
 * handles kept only as cache identities. */
static void RadianceQuakeMaterials_RecordSizes (const radiance_quake_atlas_record_t *record, uint32_t sizes[2][2])
{
	for (unsigned kind = 0; kind < 2; ++kind)
		if (record->packed.layers_flags[2] & (kind ? RADIANCE_MATERIAL_EMISSION_TEXTURE : RADIANCE_MATERIAL_ALBEDO_TEXTURE))
		{
			const uint32_t *rect = kind ? record->packed.emission_rect : record->packed.albedo_rect;
			sizes[kind][0] = rect[2]; sizes[kind][1] = rect[3];
		}
}

/* With a cap the old atlas's texels are made smaller as a source's are; they are not read from their file again,
 * so an image once made smaller stays so for as long as its record is kept. */
static bool RadianceQuakeMaterials_UnpackRecord (const radiance_material_atlas_t *atlas,
	const radiance_quake_atlas_record_t *record, uint32_t max_dimension,
	size_t max_bytes, uint32_t cap, bool *over_budget, size_t *source_bytes, radiance_material_source_t *source, uint8_t *borrowed)
{
	source->sky = record->source.sky;
	for (unsigned kind = 0; kind < 2; ++kind)
	{
		const radiance_material_t *material = &record->packed;
		uint32_t flag = kind ? RADIANCE_MATERIAL_EMISSION_TEXTURE : RADIANCE_MATERIAL_ALBEDO_TEXTURE;
		if (!(material->layers_flags[2] & flag))
		{
			if (!kind && !source->sky) return false;
			continue;
		}
		const uint32_t *rect = kind ? material->emission_rect : material->albedo_rect;
		const uint32_t packed_layer = material->layers_flags[kind];
		const uint32_t page = Radiance_AtlasPage (packed_layer), local = Radiance_AtlasLayer (packed_layer);
		uint32_t width = rect[2], height = rect[3];
		uint32_t layer = 0;
		if (page >= RC_ATLAS_PAGES || local >= atlas->page_layers[page]) return false;
		for (uint32_t p = 0; p < page; ++p) layer += atlas->page_layers[p];
		layer += local;
		if (!atlas->rgba || !width || !height || width > max_dimension || height > max_dimension ||
			layer >= atlas->layers || rect[0] > atlas->width || width > atlas->width - rect[0] ||
			rect[1] > atlas->height || height > atlas->height - rect[1] ||
			(size_t)width > SIZE_MAX / height || (size_t)width * height > SIZE_MAX / 4) return false;
		uint32_t fit_width = width, fit_height = height;
		RadianceQuakeMaterials_Fit (&fit_width, &fit_height, cap);
		const bool smaller = fit_width != width || fit_height != height;
		size_t bytes = (size_t)fit_width * fit_height * 4;
		if (bytes > max_bytes || *source_bytes > max_bytes - bytes) { *over_budget = true; return false; }
		uint8_t *decoded = NULL;
		const uint8_t *packed;
		if (atlas->compressed)
		{
			decoded = malloc ((size_t)width * height * 4);
			if (!decoded) return false;
			if (!RadianceMaterialAtlas_ReadRect (atlas, layer, rect[0], rect[1], width, height, decoded))
			{ free (decoded); return false; }
			packed = decoded;
		}
		else
		{
			uint64_t layer_pixels = (uint64_t)atlas->width * atlas->height;
			if (layer_pixels > UINT64_MAX / (layer + UINT64_C (1)) / 4 ||
				layer_pixels * (layer + UINT64_C (1)) * 4 > atlas->bytes) return false;
			packed = atlas->rgba + ((size_t)layer * atlas->height + rect[1]) * atlas->width * 4 + (size_t)rect[0] * 4;
		}
		const uint8_t *pixels = packed;
		if (!decoded && width == atlas->width && !smaller)
			*borrowed |= (uint8_t)(1u << kind); /* Full-width rows are already tightly packed. */
		else if (!decoded && width == atlas->width)
		{
			pixels = RadianceQuakeMaterials_Shrink (packed, width, height, fit_width, fit_height);
			if (!pixels) return false;
		}
		else if (decoded)
		{
			if (smaller)
			{
				pixels = RadianceQuakeMaterials_Shrink (decoded, width, height, fit_width, fit_height);
				free (decoded);
				decoded = NULL;
				if (!pixels) return false;
			}
		}
		else
		{
			uint8_t *copy = malloc ((size_t)width * height * 4);
			if (!copy) return false;
			for (uint32_t row = 0; row < height; ++row)
				memcpy (copy + (size_t)row * width * 4, packed + (size_t)row * atlas->width * 4, (size_t)width * 4);
			pixels = copy;
			if (smaller)
			{
				pixels = RadianceQuakeMaterials_Shrink (copy, width, height, fit_width, fit_height);
				free (copy);
				if (!pixels) return false;
			}
		}
		width = fit_width; height = fit_height;
		*(kind ? &source->emission : &source->albedo) = (radiance_material_image_t){pixels, width, height};
		*source_bytes += bytes;
	}
	return true;
}

bool RadianceQuakeMaterials_UpdateAtlas (radiance_quake_materials_t *materials,
	radiance_material_atlas_t *atlas, uint32_t max_dimension,
	const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes, bool *pixels_changed)
{
	if (pixels_changed) *pixels_changed = false;
	if (!materials || !atlas || !materials->count || !materials->entries || !max_dimension || !max_layers || !max_bytes) return false;
	uint64_t max_capacity = 0;
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p) max_capacity += max_layers[p];
	if (!max_capacity) return false;
	radiance_quake_atlas_record_t *inventory = NULL;
	size_t count = 0, capacity = 0;
	radiance_material_source_t *sources = NULL;
	radiance_quake_input_t *inputs = NULL;
	uint8_t *borrowed = NULL;
	radiance_material_atlas_t pending = {0};
	struct radiance_quake_atlas_cache_s *replacement = NULL;
	radiance_material_t *selected = NULL;
	bool success = false;
	for (size_t i = 0; i < materials->count; ++i)
	{
		const radiance_quake_material_t *entry = &materials->entries[i];
		if (entry->brush && !entry->sky)
		{
			if (!RadianceQuakeMaterials_AddSequence (&inventory, &count, &capacity, entry, entry->brush) ||
				!RadianceQuakeMaterials_AddSequence (&inventory, &count, &capacity, entry, entry->brush->alternate_anims)) goto done;
		}
		else if (!RadianceQuakeMaterials_AddRecord (&inventory, &count, &capacity, entry, entry->brush)) goto done;
	}
	struct radiance_quake_atlas_cache_s *cache = materials->atlas_cache;
	bool cached_pixels = cache && cache->pixels == atlas->rgba && cache->width == atlas->width &&
		cache->height == atlas->height && cache->layers == atlas->layers && cache->bytes == atlas->bytes;
	bool reusable = cached_pixels &&
		cache->max_dimension == max_dimension && cache->max_bytes == max_bytes && cache->compressed == compress;
	for (uint32_t c = 0; reusable && c < RC_ATLAS_PAGES; ++c)
		if (cache->max_layers[c] != max_layers[c]) reusable = false;
	for (size_t i = 0; reusable && i < count; ++i)
		if (RadianceQuakeMaterials_FindRecord (cache->records, cache->count, &inventory[i]) == SIZE_MAX) reusable = false;
	if (reusable)
	{
		selected = RadianceQuakeMaterials_SelectRecords (materials, cache->records, cache->count);
		if (!selected) goto done;
		/* A compacted registry changes IDs and material count, but no pixels. */
		free (atlas->materials); atlas->materials = selected; selected = NULL;
		atlas->material_count = materials->count;
		success = true; goto done;
	}
	if (count > SIZE_MAX / sizeof (*sources)) goto done;
	sources = calloc (count, sizeof (*sources)); borrowed = calloc (count, sizeof (*borrowed));
	replacement = calloc (1, sizeof (*replacement));
	inputs = calloc (count, sizeof (*inputs));
	if (!sources || !borrowed || !replacement || !inputs) goto done;
	for (size_t i = 0; i < count; ++i)
	{
		size_t old = cached_pixels ? RadianceQuakeMaterials_FindRecord (cache->records, cache->count, &inventory[i]) : SIZE_MAX;
		inputs[i] = (radiance_quake_input_t){&inventory[i].source, inventory[i].source.brush, old != SIZE_MAX ? &cache->records[old] : NULL};
	}
	if (!RadianceQuakeMaterials_LoadAll (inputs, count, atlas, max_dimension, max_layers, compress, max_bytes, sources, borrowed, &pending)) goto done;
	for (size_t i = 0; i < count; ++i) inventory[i].packed = pending.materials[i];
	selected = RadianceQuakeMaterials_SelectRecords (materials, inventory, count);
	if (!selected) goto done;
	free (pending.materials); pending.materials = selected; selected = NULL; pending.material_count = materials->count;
	replacement->records = inventory; inventory = NULL; replacement->count = count;
	replacement->max_dimension = max_dimension; replacement->max_bytes = max_bytes; replacement->compressed = compress;
	for (uint32_t c = 0; c < RC_ATLAS_PAGES; ++c) replacement->max_layers[c] = max_layers[c];
	replacement->pixels = pending.rgba; replacement->width = pending.width; replacement->height = pending.height;
	replacement->layers = pending.layers; replacement->bytes = pending.bytes;
	RadianceMaterialAtlas_Clear (atlas); *atlas = pending; memset (&pending, 0, sizeof (pending));
	RadianceQuakeMaterials_ClearAtlasCache (materials->atlas_cache); materials->atlas_cache = replacement; replacement = NULL;
	if (pixels_changed) *pixels_changed = true;
	success = true;
done:
	if (sources) for (size_t i = 0; i < count; ++i)
	{
		if (!borrowed || !(borrowed[i] & 1u)) free ((void *)sources[i].albedo.rgba);
		if (!borrowed || !(borrowed[i] & 2u)) free ((void *)sources[i].emission.rgba);
	}
	free (sources); free (inputs); free (borrowed); free (inventory); free (selected);
	RadianceQuakeMaterials_ClearAtlasCache (replacement); RadianceMaterialAtlas_Clear (&pending);
	return success;
}

/* Bindless material records and per-material average emission, without
 * packing an atlas. The GPU samples the streamed gltexture views directly, so
 * only metadata and emission averages are needed here. */
bool RadianceQuakeMaterials_PrepareBindless (const radiance_quake_materials_t *materials,
	radiance_material_t *records, size_t record_capacity, double (*colors)[3], size_t color_capacity,
	uint32_t max_dimension, size_t max_bytes, size_t *count_out)
{
	if (!materials || !records || !colors || !count_out) return false;
	(void)max_bytes;
	const size_t count = materials->count;
	if (count > record_capacity || count > color_capacity) return false;
	for (size_t i = 0; i < count; ++i)
	{
		const radiance_quake_material_t *entry = &materials->entries[i];
		radiance_material_t *record = &records[i];
		memset (record, 0, sizeof (*record));
		colors[i][0] = colors[i][1] = colors[i][2] = 0;
		const gltexture_t *albedo = NULL, *emission = NULL;
		RadianceQuakeMaterials_Views (entry, &albedo, &emission);
		const bool sky = entry->sky;
		const bool has_albedo = !sky && albedo;
		const bool has_emission = !sky && gl_fullbrights.value && emission;
		if (!sky)
			record->albedo_alpha[0] = record->albedo_alpha[1] = record->albedo_alpha[2] = record->albedo_alpha[3] = 1;
		if (has_albedo) record->layers_flags[2] |= RADIANCE_MATERIAL_ALBEDO_TEXTURE;
		if (has_emission)
		{
			record->layers_flags[2] |= RADIANCE_MATERIAL_EMISSION_TEXTURE;
			record->emission[0] = record->emission[1] = record->emission[2] = record->emission[3] = 1;
			radiance_quake_decodes_t decodes = {0};
			radiance_material_image_t image = {0};
			if (RadianceQuakeMaterials_Load (emission, true, max_dimension, 0, &decodes, &image))
			{
				/* Average linear emission over the whole mask, weighted by
				 * alpha, as the atlas-based emissive pass did. */
				if (image.rgba && image.width && image.height)
				{
					const size_t pixels = (size_t)image.width * image.height;
					double sum[3] = {0};
					for (size_t p = 0; p < pixels; ++p)
					{
						const uint8_t *texel = image.rgba + p * 4;
						const double alpha = texel[3] / 255.0;
						if (alpha <= 0) continue;
						for (int c = 0; c < 3; ++c)
						{
							double s = texel[c] / 255.0;
							s = s <= 0.04045 ? s / 12.92 : pow ((s + 0.055) / 1.055, 2.4);
							sum[c] += s * alpha;
						}
					}
					for (int c = 0; c < 3; ++c) colors[i][c] = sum[c] / (double)pixels;
				}
				free ((void *)image.rgba);
			}
			RadianceQuakeMaterials_ForgetDecodes (&decodes);
		}
		record->layers_flags[3] = RadianceQuakeMaterials_Transmission (albedo);
		RadianceQuakeMaterials_ApplyEmission (record, albedo, sky, RadianceQuakeMaterials_Scale (entry), colors[i]);
	}
	*count_out = count;
	return true;
}
