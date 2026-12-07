/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_materials.h"
#include "texture_names.h"

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void EditorMaterials_Free (editor_materials_t *library)
{
	if (!library) return;
	free (library->items);
	memset (library, 0, sizeof (*library));
}

/* A name that a sector document and a map file can hold: printable, no
 * spaces, and none of the characters those files use as punctuation.
 * Folders are separated by single forward slashes, and a folder is never
 * empty, "." or "..". Callers have already limited its length. */
static bool valid_name (const char *name, bool folders)
{
	for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
		if (*p < 33 || *p > 126 || *p == '"' || *p == '{' || *p == '}' || *p == '(' || *p == ')' || *p == '\\' || (*p == '/' && !folders)) return false;
	for (const char *part = name;;)
	{
		const char *slash = strchr (part, '/');
		const size_t length = slash ? (size_t)(slash - part) : strlen (part);
		if (!length || (length == 1 && part[0] == '.') || (length == 2 && part[0] == '.' && part[1] == '.')) return false;
		if (!slash) return true;
		part = slash + 1;
	}
}
static bool has_suffix (const char *name, const char *suffix)
{
	const size_t length = strlen (name), tail = strlen (suffix);
	return length > tail && !strcmp (name + length - tail, suffix);
}

bool EditorMaterials_NameFromImage (const char *path, char name[EDITOR_MATERIAL_NAME_MAX])
{
	static const char *const extensions[] = {"png", "tga", "jpg", "jpeg"};
	static const char *const companions[] = {"_normal", "_orm", "_glow", "_luma", "_gloss"};
	static const char folder[] = "textures/";
	if (!path || !name || strncmp (path, folder, sizeof (folder) - 1)) return false;
	const char *file = path + sizeof (folder) - 1, *dot = strrchr (file, '.');
	const char *slash = strrchr (file, '/'), *leaf = slash ? slash + 1 : file;
	if (!dot) return false; /* a dot in a folder's name leaves a slash in the extension, which matches none */
	bool image = false;
	for (size_t i = 0; i < sizeof (extensions) / sizeof (extensions[0]) && !image; ++i)
	{
		const char *a = dot + 1, *b = extensions[i];
		while (*a && *b && tolower ((unsigned char)*a) == *b) { ++a; ++b; }
		image = !*a && !*b;
	}
	const size_t length = (size_t)(dot - file);
	if (!image || length >= EDITOR_MATERIAL_NAME_MAX) return false;
	char lowered[EDITOR_MATERIAL_NAME_MAX];
	for (size_t i = 0; i < length; ++i) lowered[i] = (char)tolower ((unsigned char)file[i]);
	lowered[length] = 0;
	if (lowered[leaf - file] == '#') lowered[leaf - file] = '*';
	if (!valid_name (lowered, true)) return false;
	for (size_t i = 0; i < sizeof (companions) / sizeof (companions[0]); ++i)
		if (has_suffix (lowered, companions[i])) return false;
	memcpy (name, lowered, length + 1);
	return true;
}

static editor_material_t *find (const editor_materials_t *library, const char *name)
{
	for (size_t i = 0; i < library->count; ++i)
		if (!strcmp (library->items[i].name, name)) return &library->items[i];
	return NULL;
}
/* The entry for a name, made if there is none. */
static editor_material_t *entry (editor_materials_t *library, const char *name)
{
	editor_material_t *found = find (library, name);
	if (found) return found;
	if (library->count == library->capacity)
	{
		const size_t capacity = library->capacity ? library->capacity * 2 : 64;
		editor_material_t *grown = realloc (library->items, capacity * sizeof (*grown));
		if (!grown) return NULL;
		library->items = grown; library->capacity = capacity;
	}
	found = &library->items[library->count++];
	memset (found, 0, sizeof (*found));
	memcpy (found->name, name, strlen (name) + 1);
	return found;
}

bool EditorMaterials_AddImage (editor_materials_t *library, const char *path)
{
	char name[EDITOR_MATERIAL_NAME_MAX];
	if (!library || !EditorMaterials_NameFromImage (path, name) || strlen (path) >= EDITOR_MATERIAL_PATH_MAX) return false;
	editor_material_t *material = entry (library, name);
	if (!material) return false;
	if (material->sources & EDITOR_MATERIAL_IMAGE) return true; /* an earlier file has the name */
	material->sources |= EDITOR_MATERIAL_IMAGE;
	memcpy (material->image, path, strlen (path) + 1);
	return true;
}

bool EditorMaterials_AddTools (editor_materials_t *library)
{
	editor_material_t *material = library ? entry (library, EDITOR_MATERIAL_NODRAW) : NULL;
	if (!material) return false;
	material->sources |= EDITOR_MATERIAL_TOOL;
	return true;
}
bool EditorMaterials_IsNodraw (const char *name) { return name && !strcmp (name, EDITOR_MATERIAL_NODRAW); }
uint8_t *EditorMaterials_NodrawPicture (int *width, int *height)
{
	enum { SIZE = 64, STRIPE = 16 };
	uint8_t *picture = malloc (SIZE * SIZE * 4);
	if (!picture) return NULL;
	for (int y = 0; y < SIZE; ++y)
		for (int x = 0; x < SIZE; ++x)
		{
			/* Diagonal stripes that meet across the repeat: 64 is a whole
			 * number of stripe pairs. */
			const bool yellow = ((x + y) / STRIPE) % 2 == 0;
			uint8_t *p = &picture[(y * SIZE + x) * 4];
			p[0] = yellow ? 230 : 40; p[1] = yellow ? 190 : 36; p[2] = yellow ? 30 : 30; p[3] = 255;
		}
	*width = *height = SIZE;
	return picture;
}

void EditorMaterials_GameName (const editor_material_t *material, char name[EDITOR_MATERIAL_NAME_MAX])
{
	if (material->full[0]) { memcpy (name, material->full, strlen (material->full) + 1); return; }
	const size_t length = strlen (material->name);
	memcpy (name, material->name, length + 1);
	/* The name is the file's, lowered, with one character changed, so the
	 * two are the same length and differ only in spelling. */
	if (!(material->sources & EDITOR_MATERIAL_IMAGE) || strlen (material->image) < 9 + length) return;
	for (size_t i = 0; i < length; ++i)
		if (name[i] != '*') name[i] = material->image[9 + i];
}

/* The two directions a picture runs in on a face, before any turning: the
 * compiler's table (TextureAxisFromPlane), by which axis the face is flat
 * against. turn_s and turn_t are the two world axes a rotation turns
 * between. */
static void texture_axes (const float normal[3], double across[3], double down[3], int *turn_s, int *turn_t)
{
	const float x = fabsf (normal[0]), y = fabsf (normal[1]), z = fabsf (normal[2]);
	across[0] = across[1] = across[2] = down[0] = down[1] = down[2] = 0;
	if (z >= x && z >= y) { across[0] = 1; down[1] = -1; *turn_s = 0; *turn_t = 1; } /* a floor or ceiling */
	else if (x >= y) { across[1] = 1; down[2] = -1; *turn_s = 1; *turn_t = 2; }	  /* a wall facing east or west */
	else { across[0] = 1; down[2] = -1; *turn_s = 0; *turn_t = 2; }				  /* a wall facing north or south */
}
void EditorMaterials_WorldUV (const float normal[3], const float point[3], const double *alignment, int tile_width, int tile_height, float uv[2])
{
	double axes[2][3], st[2];
	int	   turn_s, turn_t;
	texture_axes (normal, axes[0], axes[1], &turn_s, &turn_t);
	if (alignment && alignment[4] != 0)
	{
		const double angle = alignment[4] / 180.0 * 3.14159265358979323846, sine = sin (angle), cosine = cos (angle);
		for (int i = 0; i < 2; ++i)
		{
			const double s = cosine * axes[i][turn_s] - sine * axes[i][turn_t], t = sine * axes[i][turn_s] + cosine * axes[i][turn_t];
			axes[i][turn_s] = s; axes[i][turn_t] = t;
		}
	}
	for (int i = 0; i < 2; ++i)
	{
		const double scale = alignment && alignment[2 + i] != 0 ? alignment[2 + i] : 1;
		st[i] = (point[0] * axes[i][0] + point[1] * axes[i][1] + point[2] * axes[i][2]) / scale + (alignment ? alignment[i] : 0);
	}
	uv[0] = (float)(st[0] / (tile_width > 0 ? tile_width : 1));
	uv[1] = (float)(st[1] / (tile_height > 0 ? tile_height : 1));
}
void EditorMaterials_FitAlignment (const float normal[3], const float (*points)[3], size_t count, int tile_width, int tile_height, double alignment[5])
{
	double axes[2][3];
	int	   turn_s, turn_t;
	const int tile[2] = {tile_width > 0 ? tile_width : 1, tile_height > 0 ? tile_height : 1};
	texture_axes (normal, axes[0], axes[1], &turn_s, &turn_t);
	alignment[4] = 0;
	for (int i = 0; i < 2; ++i)
	{
		double low = 0, high = 0;
		for (size_t p = 0; p < count; ++p)
		{
			const double along = points[p][0] * axes[i][0] + points[p][1] * axes[i][1] + points[p][2] * axes[i][2];
			if (!p || along < low) low = along;
			if (!p || along > high) high = along;
		}
		alignment[2 + i] = high > low ? (high - low) / tile[i] : 1;
		/* The picture repeats, so the shift need never be more than one of it. */
		alignment[i] = fmod (-low / alignment[2 + i], tile[i]);
		if (alignment[i] == 0) alignment[i] = 0; /* not a negative nothing */
	}
}

bool EditorMaterials_IsLiquid (const char *name)
{
	if (!name) return false;
	const char *slash = strrchr (name, '/');
	return (slash ? slash[1] : name[0]) == '*';
}

static uint32_t read_u32 (const unsigned char *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* The length of a material file's extension, ".mtlx" or a USD layer's; 0 for another file. */
static size_t material_file_suffix (const char *path)
{
	static const char *const suffixes[] = {".mtlx", ".usda", ".usdc", ".usd"};
	const size_t length = strlen (path);
	for (size_t s = 0; s < sizeof (suffixes) / sizeof (suffixes[0]); ++s)
	{
		const size_t n = strlen (suffixes[s]);
		bool same = length > n;
		for (size_t i = 0; same && i < n; ++i) same = tolower ((unsigned char)path[length - n + i]) == suffixes[s][i];
		if (same) return n;
	}
	return 0;
}
bool EditorMaterials_NameFromMtlx (const char *path, char name[EDITOR_MATERIAL_NAME_MAX])
{
	static const char folder[] = "textures/";
	if (!path || !name || strncmp (path, folder, sizeof (folder) - 1)) return false;
	const size_t length = strlen (path), folder_length = sizeof (folder) - 1, suffix_length = material_file_suffix (path);
	if (!suffix_length || length <= folder_length + suffix_length) return false;
	const size_t end = length - suffix_length;
	if (end - folder_length >= EDITOR_MATERIAL_NAME_MAX) return false;
	char candidate[EDITOR_MATERIAL_NAME_MAX];
	for (size_t i = folder_length; i < end; ++i) candidate[i - folder_length] = (char)tolower ((unsigned char)path[i]);
	candidate[end - folder_length] = 0;
	if (!valid_name (candidate, true)) return false;
	memcpy (name, candidate, end - folder_length + 1);
	return true;
}
bool EditorMaterials_AddMtlx (editor_materials_t *library, const char *path, const char *image, const char *opacity)
{
	char name[EDITOR_MATERIAL_NAME_MAX];
	if (!library || !path || !image || !*image || !EditorMaterials_NameFromMtlx (path, name)) return false;
	editor_material_t *material = entry (library, name);
	if (!material) return false;
	static const char folder[] = "textures/";
	const size_t length = strlen (path), suffix_length = material_file_suffix (path);
	material->sources |= EDITOR_MATERIAL_IMAGE | EDITOR_MATERIAL_MTLX;
	if (opacity && *opacity) material->sources |= EDITOR_MATERIAL_CUTOUT;
	else material->sources &= ~(unsigned)EDITOR_MATERIAL_CUTOUT;
	if (strlen (image) >= sizeof (material->image) || strlen (path) >= sizeof (material->mtlx)) return false;
	strcpy (material->image, image);
	strcpy (material->mtlx, path);
	/* The map names the material in lower case; the file on disk keeps its
	 * spelling, which is what the engine must ask for. */
	if (length > sizeof (folder) - 1 + suffix_length && length - suffix_length - (sizeof (folder) - 1) < sizeof (material->full))
	{
		memcpy (material->full, path + sizeof (folder) - 1, length - suffix_length - (sizeof (folder) - 1));
		material->full[length - suffix_length - (sizeof (folder) - 1)] = 0;
	}
	return true;
}
size_t EditorMaterials_AddWad (editor_materials_t *library, const char *wad_name, const void *data, size_t length)
{
	/* A WAD2 file: a 12-byte header, then lumps, and a directory of 32-byte
	 * entries. A texture lump (type 'D') starts with its 16-byte name and
	 * its width and height. */
	const unsigned char *bytes = data;
	if (!library || !wad_name || !bytes || length < 12 || memcmp (bytes, "WAD2", 4) || strlen (wad_name) >= EDITOR_MATERIAL_PATH_MAX) return 0;
	const uint32_t lumps = read_u32 (bytes + 4), directory = read_u32 (bytes + 8);
	size_t taken = 0;
	for (uint32_t i = 0; i < lumps; ++i)
	{
		if (directory > length || (size_t)i * 32 + 32 > length - directory) break;
		const unsigned char *lump = bytes + directory + (size_t)i * 32;
		const uint32_t position = read_u32 (lump), size = read_u32 (lump + 4);
		if (lump[12] != 'D' || lump[13] != 0) continue; /* not a texture, or compressed */
		if (position > length || size < 24 || size > length - position) continue;
		char name[EDITOR_MATERIAL_WAD_NAME_MAX];
		size_t n = 0;
		while (n < EDITOR_MATERIAL_WAD_NAME_MAX - 1 && lump[16 + n]) { name[n] = (char)tolower (lump[16 + n]); ++n; }
		name[n] = 0;
		const uint32_t width = read_u32 (bytes + position + 16), height = read_u32 (bytes + position + 20);
		if (lump[16 + n] || !valid_name (name, false) || !width || !height || width > 4096 || height > 4096) continue;
		editor_material_t *material = entry (library, name);
		if (!material) break;
		if (material->sources & EDITOR_MATERIAL_WAD) continue; /* an earlier WAD has the name */
		material->sources |= EDITOR_MATERIAL_WAD;
		memcpy (material->wad, wad_name, strlen (wad_name) + 1);
		material->width = (int)width; material->height = (int)height;
		++taken;
	}
	return taken;
}

/* The texture lump of a Quake BSP map, or NULL. The header is a version then
 * fifteen (offset, length) pairs; the texture lump is the third. BSP29 and the
 * two BSP2 encodings keep the same texture lump layout. */
static const unsigned char *bsp_texture_lump (const unsigned char *bytes, size_t length, size_t *lump_length)
{
	if (!bytes || length < 4 + 15 * 8) return NULL;
	const uint32_t version = read_u32 (bytes);
	/* 29, or the little-endian words "BSP2" and "2PSB". */
	if (version != 29 && version != 0x32505342u && version != 0x42535032u) return NULL;
	const uint32_t offset = read_u32 (bytes + 4 + 2 * 8), size = read_u32 (bytes + 4 + 2 * 8 + 4);
	if (offset > length || size < 4 || size > length - offset) return NULL;
	*lump_length = size;
	return bytes + offset;
}

/* One miptex inside a texture lump, found by name without regard to case. */
static const unsigned char *bsp_find_texture (const unsigned char *lump, size_t lump_length, const char *name)
{
	if (!lump || !name || lump_length < 4) return NULL;
	const uint32_t count = read_u32 (lump);
	if (count > (lump_length - 4) / 4) return NULL;
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint32_t offset = read_u32 (lump + 4 + (size_t)i * 4);
		if (offset > lump_length || lump_length - offset < 40) continue;
		const unsigned char *texture = lump + offset;
		size_t n = 0;
		while (n < 16 && texture[n] && name[n] && tolower (texture[n]) == tolower ((unsigned char)name[n])) ++n;
		if (n == 16 || texture[n] || name[n]) continue;
		return texture;
	}
	return NULL;
}

/* A named BSPX extension lump, appended after the standard lumps. */
static const unsigned char *bspx_lump (const unsigned char *bytes, size_t length, const char *wanted, size_t *lump_length)
{
	if (!bytes || !wanted || length < 4 + 15 * 8) return NULL;
	size_t end = 4 + 15 * 8;
	for (int i = 0; i < 15; ++i)
	{
		const uint32_t offset = read_u32 (bytes + 4 + i * 8), size = read_u32 (bytes + 8 + i * 8);
		if (offset > length || size > length - offset) return NULL;
		if ((size_t)offset + size > end) end = (size_t)offset + size;
	}
	const size_t base = (end + 3) & ~(size_t)3;
	if (base > length || length - base < 8 || memcmp (bytes + base, "BSPX", 4)) return NULL;
	const uint32_t count = read_u32 (bytes + base + 4);
	if (count > 1024 || (uint64_t)count * 32 > length - base - 8) return NULL;
	for (uint32_t i = 0; i < count; ++i)
	{
		const unsigned char *entry = bytes + base + 8 + (size_t)i * 32;
		const uint32_t offset = read_u32 (entry + 24), size = read_u32 (entry + 28);
		if (offset > length || size > length - offset) continue;
		if (!strncmp ((const char *)entry, wanted, 24)) { *lump_length = size; return bytes + offset; }
	}
	return NULL;
}

/* The textures embedded in a Quake BSP map. This is where the original Quake
 * textures live, including its four sky textures. A map with stand-in names
 * (BSPX Q_TEXTURE_NAMES) gives each texture its original full name. */
size_t EditorMaterials_AddBsp (editor_materials_t *library, const char *bsp_name, const void *data, size_t length)
{
	const unsigned char *bytes = data;
	if (!library || !bsp_name || !bytes || strlen (bsp_name) >= EDITOR_MATERIAL_PATH_MAX) return 0;
	size_t lump_length = 0;
	const unsigned char *lump = bsp_texture_lump (bytes, length, &lump_length);
	if (!lump) return 0;
	size_t names_length = 0;
	const unsigned char *names = bspx_lump (bytes, length, QTN_LUMP_NAME, &names_length);
	const uint32_t count = read_u32 (lump);
	if (count > (lump_length - 4) / 4) return 0;
	size_t taken = 0;
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint32_t offset = read_u32 (lump + 4 + (size_t)i * 4);
		if (offset > lump_length || lump_length - offset < 40) continue;
		const unsigned char *texture = lump + offset;
		char raw[EDITOR_MATERIAL_WAD_NAME_MAX], short_name[EDITOR_MATERIAL_WAD_NAME_MAX];
		size_t n = 0;
		while (n < EDITOR_MATERIAL_WAD_NAME_MAX - 1 && texture[n]) { raw[n] = (char)texture[n]; short_name[n] = (char)tolower (texture[n]); ++n; }
		raw[n] = short_name[n] = 0;
		const uint32_t width = read_u32 (texture + 16), height = read_u32 (texture + 20);
		if (!short_name[0] || !valid_name (short_name, false) || !width || !height || width > 4096 || height > 4096) continue;
		char full[QTN_FULL_MAX], name[EDITOR_MATERIAL_NAME_MAX];
		bool has_full = false;
		if (names && QTN_Lookup (names, names_length, raw, full, sizeof (full)) && QTN_SafePath (full) && strlen (full) < sizeof (name))
		{
			size_t m = 0;
			for (; full[m]; ++m) name[m] = (char)tolower ((unsigned char)full[m]);
			name[m] = 0;
			has_full = valid_name (name, true);
		}
		if (!has_full) memcpy (name, short_name, n + 1);
		editor_material_t *material = entry (library, name);
		if (!material) break;
		if (material->sources & EDITOR_MATERIAL_BSP) continue; /* an earlier BSP has the name */
		material->sources |= EDITOR_MATERIAL_BSP;
		if (!material->bsp[0]) memcpy (material->bsp, bsp_name, strlen (bsp_name) + 1);
		memcpy (material->bsp_texture, short_name, n + 1);
		if (has_full) memcpy (material->full, full, strlen (full) + 1);
		/* A WAD's own size describes its texture; keep it. */
		if (!(material->sources & EDITOR_MATERIAL_WAD)) { material->width = (int)width; material->height = (int)height; }
		++taken;
	}
	return taken;
}

/* An RGBA image at another size: each new pixel is the average of the part
 * of the old image it covers, or the nearest old pixel when it covers less
 * than one. From malloc. */
static uint8_t *resample (const uint8_t *rgba, int width, int height, int w, int h)
{
	uint8_t *pixels = malloc ((size_t)w * (size_t)h * 4);
	if (!pixels) return NULL;
	for (int y = 0; y < h; ++y)
	{
		/* Each output pixel is the average of the block of input it covers. */
		const int y0 = (int)((int64_t)y * height / h), y1 = (int)((int64_t)(y + 1) * height / h);
		for (int x = 0; x < w; ++x)
		{
			const int x0 = (int)((int64_t)x * width / w), x1 = (int)((int64_t)(x + 1) * width / w);
			uint64_t sum[4] = {0, 0, 0, 0}; uint32_t count = 0;
			for (int sy = y0; sy < (y1 > y0 ? y1 : y0 + 1); ++sy)
				for (int sx = x0; sx < (x1 > x0 ? x1 : x0 + 1); ++sx)
				{
					const uint8_t *p = rgba + ((size_t)sy * (size_t)width + (size_t)sx) * 4;
					for (int k = 0; k < 4; ++k) sum[k] += p[k];
					++count;
				}
			for (int k = 0; k < 4; ++k) pixels[((size_t)y * (size_t)w + (size_t)x) * 4 + (size_t)k] = (uint8_t)((sum[k] + count / 2) / count);
		}
	}
	return pixels;
}
bool EditorMaterials_ShrinkImage (const uint8_t *rgba, int width, int height, int limit, uint8_t **out, int *out_width, int *out_height)
{
	if (!rgba || !out || !out_width || !out_height || width < 1 || height < 1 || width > 16384 || height > 16384 || limit < 1) return false;
	/* The longer side becomes limit; the shorter keeps the proportion, and at least one pixel. */
	const int longer = width > height ? width : height;
	int w = width, h = height;
	if (longer > limit)
	{
		w = (int)(((int64_t)width * limit + longer / 2) / longer); h = (int)(((int64_t)height * limit + longer / 2) / longer);
		if (w < 1) w = 1;
		if (h < 1) h = 1;
	}
	uint8_t *pixels = resample (rgba, width, height, w, h);
	if (!pixels) return false;
	*out = pixels; *out_width = w; *out_height = h;
	return true;
}

void EditorMaterials_TileSize (int width, int height, int *tile_width, int *tile_height)
{
	while (width > 128 || height > 128) { width = (width + 1) / 2; height = (height + 1) / 2; }
	*tile_width = (width + 8) / 16 * 16; *tile_height = (height + 8) / 16 * 16;
	if (*tile_width < 16) *tile_width = 16;
	if (*tile_height < 16) *tile_height = 16;
}

#define WAD_COLORS 224 /* the palette before the full-bright and transparent entries */
static uint8_t nearest_color (const uint8_t *pixel, const uint8_t palette[768])
{
	int best = 0; long nearest = LONG_MAX;
	for (int i = 0; i < WAD_COLORS; ++i)
	{
		const long r = (long)pixel[0] - palette[i * 3], g = (long)pixel[1] - palette[i * 3 + 1], b = (long)pixel[2] - palette[i * 3 + 2];
		const long distance = r * r + g * g + b * b;
		if (distance < nearest) { nearest = distance; best = i; }
	}
	return (uint8_t)best;
}
static void write_u32 (uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
bool EditorMaterials_BuildWad (const editor_wad_texture_t *textures, size_t count, const uint8_t palette[768], uint8_t **out, size_t *length)
{
	if (!out || !length || !palette || (count && !textures) || count > 65536) return false;
	/* A texture lump: a 40-byte header, then the picture at full, half,
	 * quarter and eighth size, one byte a pixel. */
	size_t total = 12 + count * 32;
	for (size_t i = 0; i < count; ++i)
	{
		const editor_wad_texture_t *t = &textures[i];
		const size_t name = strnlen (t->name, sizeof (t->name));
		if (!name || name >= sizeof (t->name) || !t->rgba || t->width < 1 || t->height < 1 || t->width > 16384 || t->height > 16384 ||
			t->tile_width < 16 || t->tile_height < 16 || t->tile_width > 4096 || t->tile_height > 4096 || t->tile_width % 16 || t->tile_height % 16) return false;
		for (size_t j = 0; j < i; ++j) if (!strcmp (t->name, textures[j].name)) return false;
		total += 40 + (size_t)t->tile_width * (size_t)t->tile_height * 85 / 64;
	}
	uint8_t *wad = calloc (1, total), *lump = wad + 12;
	if (!wad) return false;
	memcpy (wad, "WAD2", 4); write_u32 (wad + 4, (uint32_t)count);
	for (size_t i = 0; i < count; ++i)
	{
		const editor_wad_texture_t *t = &textures[i];
		const size_t size = 40 + (size_t)t->tile_width * (size_t)t->tile_height * 85 / 64;
		uint8_t *level = resample (t->rgba, t->width, t->height, t->tile_width, t->tile_height), *pixels = lump + 40;
		if (!level) { free (wad); return false; }
		memcpy (lump, t->name, strlen (t->name)); write_u32 (lump + 16, (uint32_t)t->tile_width); write_u32 (lump + 20, (uint32_t)t->tile_height);
		for (int mip = 0, w = t->tile_width, h = t->tile_height; mip < 4; ++mip, w /= 2, h /= 2)
		{
			write_u32 (lump + 24 + (size_t)mip * 4, (uint32_t)(pixels - lump));
			for (size_t p = 0; p < (size_t)w * (size_t)h; ++p) pixels[p] = nearest_color (level + p * 4, palette);
			pixels += (size_t)w * (size_t)h;
			if (mip == 3) break;
			/* The next size down, averaged from this one before it was matched to the palette. */
			uint8_t *smaller = resample (level, w, h, w / 2, h / 2);
			free (level); level = smaller;
			if (!level) { free (wad); return false; }
		}
		free (level);
		/* Its entry in the directory, which follows the last lump. */
		uint8_t *entry = wad + total - (count - i) * 32;
		write_u32 (entry, (uint32_t)(lump - wad)); write_u32 (entry + 4, (uint32_t)size); write_u32 (entry + 8, (uint32_t)size);
		entry[12] = 'D'; memcpy (entry + 16, t->name, strlen (t->name));
		lump += size;
	}
	write_u32 (wad + 8, (uint32_t)(total - count * 32));
	*out = wad; *length = total;
	return true;
}

/* The on-disk name of a WAD directory entry, for comparing it with another. */
static bool wad_name_equal (const unsigned char a[16], const unsigned char b[16])
{
	size_t na = 0, nb = 0;
	while (na < 16 && a[na]) ++na;
	while (nb < 16 && b[nb]) ++nb;
	if (na != nb) return false;
	for (size_t i = 0; i < na; ++i) if (tolower (a[i]) != tolower (b[i])) return false;
	return true;
}
static bool wad_directory (const void *data, size_t length, size_t *count, size_t *directory)
{
	const unsigned char *bytes = data;
	if (!bytes || length < 12 || memcmp (bytes, "WAD2", 4)) return false;
	const uint32_t lumps = read_u32 (bytes + 4), at = read_u32 (bytes + 8);
	if (at > length || (size_t)lumps * 32 > length - at) return false;
	*count = lumps; *directory = at; return true;
}
/* A directory entry's on-disk bytes: the compressed size when it has one. */
static bool wad_lump_bytes (const void *data, size_t length, const unsigned char *entry, size_t *position, size_t *bytes)
{
	*position = read_u32 (entry); *bytes = read_u32 (entry + 4);
	if (!*bytes) *bytes = read_u32 (entry + 8);
	return *position <= length && *bytes <= length - *position;
}
bool EditorMaterials_MergeWad (const void *base, size_t base_length, const editor_wad_texture_t *textures, size_t count,
	const uint8_t palette[768], uint8_t **out, size_t *length)
{
	if (!out || !length || !palette || (count && !textures)) return false;
	*out = NULL; *length = 0;
	uint8_t *extra = NULL; size_t extra_length = 0;
	if (!EditorMaterials_BuildWad (textures, count, palette, &extra, &extra_length)) return false;
	if (!base || !base_length) { *out = extra; *length = extra_length; return true; }
	size_t base_lumps, base_directory, extra_lumps, extra_directory;
	if (!wad_directory (base, base_length, &base_lumps, &base_directory) ||
		!wad_directory (extra, extra_length, &extra_lumps, &extra_directory)) { free (extra); return false; }
	const unsigned char *base_bytes = base, *extra_bytes = extra;
	/* Keep every base lump whose name is not replaced, and every new one. */
	size_t kept = 0, data_bytes = 0;
	for (size_t i = 0; i < base_lumps; ++i)
	{
		const unsigned char *entry = base_bytes + base_directory + i * 32;
		size_t position, bytes;
		if (!wad_lump_bytes (base, base_length, entry, &position, &bytes)) { free (extra); return false; }
		bool replaced = false;
		for (size_t j = 0; j < extra_lumps && !replaced; ++j)
			replaced = wad_name_equal (entry + 16, extra_bytes + extra_directory + j * 32 + 16);
		if (replaced) continue;
		++kept; data_bytes += bytes;
	}
	for (size_t i = 0; i < extra_lumps; ++i)
	{
		size_t position, bytes;
		if (!wad_lump_bytes (extra, extra_length, extra_bytes + extra_directory + i * 32, &position, &bytes)) { free (extra); return false; }
		data_bytes += bytes;
	}
	const size_t entries = kept + extra_lumps;
	if (entries > UINT32_MAX || data_bytes > UINT32_MAX || data_bytes > SIZE_MAX - 12 - entries * 32) { free (extra); return false; }
	const size_t total = 12 + data_bytes + entries * 32;
	uint8_t *wad = calloc (1, total);
	if (!wad) { free (extra); return false; }
	memcpy (wad, "WAD2", 4); write_u32 (wad + 4, (uint32_t)entries);
	size_t at = 12, written = 0;
	for (int pass = 0; pass < 2; ++pass)
	{
		const unsigned char *bytes = pass ? extra_bytes : base_bytes;
		const size_t length_here = pass ? extra_length : base_length, lumps = pass ? extra_lumps : base_lumps,
			directory = pass ? extra_directory : base_directory;
		for (size_t i = 0; i < lumps; ++i)
		{
			const unsigned char *entry = bytes + directory + i * 32;
			size_t position, size;
			if (!wad_lump_bytes (pass ? (const void *)extra : base, length_here, entry, &position, &size)) { free (extra); free (wad); return false; }
			if (!pass)
			{
				bool replaced = false;
				for (size_t j = 0; j < extra_lumps && !replaced; ++j)
					replaced = wad_name_equal (entry + 16, extra_bytes + extra_directory + j * 32 + 16);
				if (replaced) continue;
			}
			memcpy (wad + at, bytes + position, size);
			uint8_t *destination = wad + 12 + data_bytes + written * 32;
			write_u32 (destination, (uint32_t)at); write_u32 (destination + 4, read_u32 (entry + 4));
			write_u32 (destination + 8, read_u32 (entry + 8));
			destination[12] = entry[12]; destination[13] = entry[13];
			memcpy (destination + 16, entry + 16, 16);
			at += size; ++written;
		}
	}
	free (extra);
	if (written != entries) { free (wad); return false; }
	write_u32 (wad + 8, (uint32_t)(12 + data_bytes));
	*out = wad; *length = total; return true;
}

bool EditorMaterials_WadImage (const void *wad, size_t length, const char *name, const uint8_t palette[768], uint8_t **out, int *out_width, int *out_height)
{
	const unsigned char *bytes = wad;
	if (!bytes || !name || !palette || !out || !out_width || !out_height || length < 12 || memcmp (bytes, "WAD2", 4)) return false;
	const uint32_t lumps = read_u32 (bytes + 4), directory = read_u32 (bytes + 8);
	for (uint32_t i = 0; i < lumps; ++i)
	{
		if (directory > length || (size_t)i * 32 + 32 > length - directory) break;
		const unsigned char *lump = bytes + directory + (size_t)i * 32;
		const uint32_t position = read_u32 (lump), size = read_u32 (lump + 4);
		if (lump[12] != 'D' || lump[13] != 0 || position > length || size < 40 || size > length - position) continue;
		size_t n = 0;
		while (n < 16 && lump[16 + n] && name[n] && tolower (lump[16 + n]) == tolower ((unsigned char)name[n])) ++n;
		if (n == 16 || lump[16 + n] || name[n]) continue;
		/* The texture: name, width, height, then where each of four sizes
		 * of its picture starts. The first is the full size, one byte a pixel. */
		const unsigned char *texture = bytes + position;
		const uint32_t width = read_u32 (texture + 16), height = read_u32 (texture + 20), start = read_u32 (texture + 24);
		if (!width || !height || width > 4096 || height > 4096 || start > size || (size_t)width * height > size - start) return false;
		uint8_t *pixels = malloc ((size_t)width * height * 4);
		if (!pixels) return false;
		for (size_t p = 0; p < (size_t)width * height; ++p)
		{
			const uint8_t *color = palette + (size_t)texture[start + p] * 3;
			pixels[p * 4] = color[0]; pixels[p * 4 + 1] = color[1]; pixels[p * 4 + 2] = color[2]; pixels[p * 4 + 3] = 255;
		}
		*out = pixels; *out_width = (int)width; *out_height = (int)height;
		return true;
	}
	return false;
}

bool EditorMaterials_BspImage (const void *bsp, size_t length, const char *name, const uint8_t palette[768], uint8_t **out, int *out_width, int *out_height)
{
	const unsigned char *bytes = bsp;
	if (!bytes || !name || !palette || !out || !out_width || !out_height) return false;
	size_t lump_length = 0;
	const unsigned char *lump = bsp_texture_lump (bytes, length, &lump_length);
	const unsigned char *texture = lump ? bsp_find_texture (lump, lump_length, name) : NULL;
	if (!texture) return false;
	const uint32_t width = read_u32 (texture + 16), height = read_u32 (texture + 20);
	const size_t offset = (size_t)(texture - lump);
	const uint32_t start = read_u32 (texture + 24);
	if (!width || !height || width > 4096 || height > 4096 || offset > lump_length) return false;
	if (start > lump_length - offset || (size_t)width * height > lump_length - offset - start) return false;
	const unsigned char *texels = texture + start;
	uint8_t *pixels = malloc ((size_t)width * height * 4);
	if (!pixels) return false;
	for (size_t p = 0; p < (size_t)width * height; ++p)
	{
		const uint8_t *color = palette + (size_t)texels[p] * 3;
		pixels[p * 4] = color[0]; pixels[p * 4 + 1] = color[1]; pixels[p * 4 + 2] = color[2]; pixels[p * 4 + 3] = 255;
	}
	*out = pixels; *out_width = (int)width; *out_height = (int)height;
	return true;
}

static int by_name (const void *a, const void *b)
{
	return strcmp (((const editor_material_t *)a)->name, ((const editor_material_t *)b)->name);
}
void EditorMaterials_Sort (editor_materials_t *library)
{
	if (library && library->count > 1) qsort (library->items, library->count, sizeof (*library->items), by_name);
}
const editor_material_t *EditorMaterials_Find (const editor_materials_t *library, const char *name)
{
	return library && name ? find (library, name) : NULL;
}

/* The length of a path without its extension, if the last part has one. */
static size_t path_stem (const char *path)
{
	const char *dot = strrchr (path, '.'), *slash = strrchr (path, '/');
	return dot && (!slash || dot > slash) ? (size_t)(dot - path) : strlen (path);
}
static bool word_is (const char *word, size_t length, const char *const *list, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		size_t k = 0;
		while (k < length && list[i][k] && tolower ((unsigned char)word[k]) == list[i][k]) ++k;
		if (k == length && !list[i][k]) return true;
	}
	return false;
}
/* A picture's set: its folder and the words of its name that do not say
 * which map it is, so "Rock_Normal_2k" and "Rock_AO_2k" are both "rock_2k"
 * and "Rock_Mossy" is a picture of its own. named_map tells whether a word
 * was left out. False when nothing is left or the name is too long. */
static bool picture_set (const char *path, char key[EDITOR_MATERIAL_PATH_MAX], bool *named_map)
{
	static const char *const maps[] = {"color", "colour", "col", "albedo", "basecolor", "diffuse", "diff", "normal", "normaldx", "normalgl",
		"nor", "nrm", "rough", "roughness", "metallic", "metalness", "ao", "ambientocclusion", "occlusion", "arm", "orm", "rma", "mra", "disp",
		"displacement", "height", "bump", "opacity", "alpha", "mask", "emission", "emissive", "specular", "spec", "gloss", "glossiness",
		"transmission", "subsurface", "sss"};
	static const char *const normals[] = {"nor", "normal", "nrm"}, *const conventions[] = {"gl", "dx"}, *const colors[] = {"color", "colour"};
	enum { MAX_WORDS = 32 };
	const char *slash = strrchr (path, '/');
	const size_t stem = path_stem (path), folder = slash ? (size_t)(slash - path) + 1 : 0;
	const char *words[MAX_WORDS]; size_t lengths[MAX_WORDS], num_words = 0;
	for (size_t i = folder; i < stem;)
	{
		while (i < stem && strchr ("_- .", path[i])) ++i;
		const size_t start = i;
		while (i < stem && !strchr ("_- .", path[i])) ++i;
		if (i == start) continue;
		if (num_words == MAX_WORDS) return false;
		words[num_words] = path + start; lengths[num_words++] = i - start;
	}
	size_t at = 0;
	*named_map = false;
	if (folder >= EDITOR_MATERIAL_PATH_MAX) return false;
	for (; at < folder; ++at) key[at] = (char)tolower ((unsigned char)path[at]);
	bool kept = false;
	for (size_t w = 0; w < num_words; ++w)
	{
		const bool map = word_is (words[w], lengths[w], maps, sizeof (maps) / sizeof (maps[0])) ||
			/* "Nor_GL", "Normal_DX" and "Base_Color" are one word each. */
			(w > 0 && word_is (words[w], lengths[w], conventions, 2) && word_is (words[w - 1], lengths[w - 1], normals, 3)) ||
			(w + 1 < num_words && word_is (words[w], lengths[w], (const char *const[]){"base"}, 1) && word_is (words[w + 1], lengths[w + 1], colors, 2));
		if (map) { *named_map = true; continue; }
		if (at + lengths[w] + 1 >= EDITOR_MATERIAL_PATH_MAX) return false;
		if (kept) key[at++] = '_';
		for (size_t k = 0; k < lengths[w]; ++k) key[at++] = (char)tolower ((unsigned char)words[w][k]);
		kept = true;
	}
	key[at] = 0;
	return kept;
}
size_t EditorMaterials_HideParts (editor_materials_t *library, const char *const *paths, size_t count)
{
	if (!library || (count && !paths)) return 0;
	char (*sets)[EDITOR_MATERIAL_PATH_MAX] = count ? malloc (count * sizeof (*sets)) : NULL;
	size_t num_sets = 0;
	bool named_map;
	for (size_t p = 0; sets && p < count; ++p)
		if (paths[p] && picture_set (paths[p], sets[num_sets], &named_map)) ++num_sets;
	size_t hidden = 0;
	for (size_t i = 0; i < library->count; ++i)
	{
		editor_material_t *material = &library->items[i];
		if (material->sources != EDITOR_MATERIAL_IMAGE) continue;
		bool part = false;
		const size_t stem = path_stem (material->image);
		for (size_t p = 0; p < count && !part; ++p)
		{
			if (!paths[p] || path_stem (paths[p]) != stem) continue;
			size_t k = 0;
			while (k < stem && tolower ((unsigned char)paths[p][k]) == tolower ((unsigned char)material->image[k])) ++k;
			part = k == stem;
		}
		/* A map of the same set that the file does not use, such as the
		 * DirectX normal map beside the OpenGL one, or an AO picture. */
		char set[EDITOR_MATERIAL_PATH_MAX];
		if (!part && num_sets && picture_set (material->image, set, &named_map) && named_map)
			for (size_t s = 0; s < num_sets && !part; ++s) part = !strcmp (set, sets[s]);
		if (!part) continue;
		material->sources |= EDITOR_MATERIAL_PART;
		++hidden;
	}
	free (sets);
	return hidden;
}
size_t EditorMaterials_Listed (const editor_materials_t *library)
{
	size_t listed = 0;
	for (size_t i = 0; library && i < library->count; ++i) listed += !(library->items[i].sources & EDITOR_MATERIAL_PART);
	return listed;
}
size_t EditorMaterials_Filter (const editor_materials_t *library, const char *query, size_t *indices, size_t capacity)
{
	if (!library) return 0;
	size_t matched = 0;
	for (size_t i = 0; i < library->count; ++i)
	{
		if (library->items[i].sources & EDITOR_MATERIAL_PART) continue;
		bool every = true;
		for (const char *word = query ? query : ""; *word && every;)
		{
			char needle[EDITOR_MATERIAL_NAME_MAX];
			size_t n = 0;
			while (*word && isspace ((unsigned char)*word)) ++word;
			while (*word && !isspace ((unsigned char)*word))
			{
				if (n < sizeof (needle) - 1) needle[n++] = (char)tolower ((unsigned char)*word);
				else every = false; /* longer than any name */
				++word;
			}
			needle[n] = 0;
			if (n && !strstr (library->items[i].name, needle)) every = false;
		}
		if (!every) continue;
		if (indices && matched < capacity) indices[matched] = i;
		++matched;
	}
	return matched;
}
