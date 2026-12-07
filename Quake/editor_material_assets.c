/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "editor_material_assets.h"
#include "materialx.h"
#include "usd_material.h"
#include "openpbr.h"

#define THUMBNAIL_SIZE		 128
#define THUMBNAILS_PER_FRAME 4
#define WAD_BYTES_MAX		 (256u * 1024u * 1024u)
#define FOLDER_DEPTH_MAX	 16

typedef enum { THUMBNAIL_WANTED, THUMBNAIL_READY, THUMBNAIL_FAILED } thumbnail_state_t;
static struct
{
	editor_materials_t library;
	qboolean		   scanned;
	/* Parallel to the library's items. The pixels stay with the texture,
	 * which the texture manager may ask to read again. */
	gltexture_t		 **textures;
	byte			 **pixels;
	thumbnail_state_t *states;
	int				 (*tiles)[2]; /* the size of one repeat in the world, known once the picture has been read */
	int				   budget;
	unsigned		   serial, generation;
	/* A few BSPs kept while their embedded textures make thumbnails. Most
	 * original Quake materials point at the same first map. */
	byte			  *bsp_data[4];
	size_t			   bsp_length[4];
	char			   bsp_path[4][EDITOR_MATERIAL_PATH_MAX];
	int				   bsp_next;
	/* While scanning: the pictures material files use, to be left out of the list. */
	char			 **parts;
	size_t			   num_parts, parts_capacity;
} assets;

static void EditorMaterialAssets_AddPart (const char *path)
{
	if (!path || !*path) return;
	if (assets.num_parts == assets.parts_capacity)
	{
		const size_t capacity = assets.parts_capacity ? assets.parts_capacity * 2 : 64;
		char	   **grown = realloc (assets.parts, capacity * sizeof (*grown));
		if (!grown) return;
		assets.parts = grown; assets.parts_capacity = capacity;
	}
	char *copy = strdup (path);
	if (copy) assets.parts[assets.num_parts++] = copy;
}
static void EditorMaterialAssets_FreeParts (void)
{
	for (size_t i = 0; i < assets.num_parts; ++i) free (assets.parts[i]);
	free (assets.parts);
	assets.parts = NULL; assets.num_parts = assets.parts_capacity = 0;
}

static void EditorMaterialAssets_ReleaseBspCache (void)
{
	for (int i = 0; i < 4; ++i) { free (assets.bsp_data[i]); assets.bsp_data[i] = NULL; assets.bsp_length[i] = 0; assets.bsp_path[i][0] = 0; }
	assets.bsp_next = 0;
}

static void EditorMaterialAssets_ReleaseThumbnails (void)
{
	for (size_t i = 0; assets.textures && i < assets.library.count; ++i)
	{
		if (assets.textures[i]) TexMgr_FreeTexture (assets.textures[i]);
		free (assets.pixels[i]);
	}
	free (assets.textures); free (assets.pixels); free (assets.states); free (assets.tiles);
	assets.textures = NULL; assets.pixels = NULL; assets.states = NULL; assets.tiles = NULL;
}

static byte *EditorMaterialAssets_ReadFile (const char *path, size_t *length);
/* A MaterialX document or a USD layer. */
static qboolean EditorMaterialAssets_IsMtlx (const char *name)
{
	const size_t length = strlen (name);
	return (length > 5 && !q_strcasecmp (name + length - 5, ".mtlx")) || UsdMaterial_IsFile (name);
}
/* A material file becomes one material: its name is the file's and its
 * picture the base-colour image the shader names. Other maps are read by the
 * renderer from the same file when the material is used. */
static void EditorMaterialAssets_AddMtlx (const char *path, const char *data, size_t length)
{
	if (!data || !length) return;
	openpbr_params_t params;
	materialx_maps_t maps;
	const qboolean read = UsdMaterial_IsFile (path) ? UsdMaterial_Parse (data, length, path, &params, &maps, NULL, 0) :
		MaterialX_Parse (data, length, path, &params, &maps, NULL, NULL);
	if (!read || !maps.base_color[0]) return;
	EditorMaterials_AddMtlx (&assets.library, path, maps.base_color, maps.opacity);
	const char *const parts[] = {maps.base_color, maps.normal, maps.roughness, maps.metalness, maps.occlusion, maps.emission, maps.opacity, maps.displacement};
	for (size_t i = 0; i < sizeof (parts) / sizeof (parts[0]); ++i) EditorMaterialAssets_AddPart (parts[i]);
}
static void EditorMaterialAssets_ScanFolder (const char *root, const char *folder, int depth)
{
	char path[MAX_OSPATH];
	if (depth > FOLDER_DEPTH_MAX || q_snprintf (path, sizeof (path), "%s/%s", root, folder) >= (int)sizeof (path)) return;
	for (findfile_t *find = Sys_FindFirst (path, NULL); find; find = Sys_FindNext (find))
	{
		char child[EDITOR_MATERIAL_PATH_MAX]; byte *data = NULL;
		if (find->name[0] == '.' || q_snprintf (child, sizeof (child), "%s/%s", folder, find->name) >= (int)sizeof (child)) continue;
		if (find->attribs & FA_DIRECTORY) EditorMaterialAssets_ScanFolder (root, child, depth + 1);
		else if (EditorMaterialAssets_IsMtlx (child))
		{
			char full[MAX_OSPATH]; size_t length = 0;
			if (q_snprintf (full, sizeof (full), "%s/%s", root, child) < (int)sizeof (full) &&
				(data = EditorMaterialAssets_ReadFile (full, &length)) != NULL)
			{ EditorMaterialAssets_AddMtlx (child, (const char *)data, length); free (data); }
		}
		else EditorMaterials_AddImage (&assets.library, child);
	}
}

static byte *EditorMaterialAssets_ReadFile (const char *path, size_t *length)
{
	FILE *file = fopen (path, "rb");
	byte *data = NULL;
	long  size;
	if (!file) return NULL;
	if (!fseek (file, 0, SEEK_END) && (size = ftell (file)) > 0 && (unsigned long)size <= WAD_BYTES_MAX && !fseek (file, 0, SEEK_SET) &&
		(data = malloc ((size_t)size)) != NULL)
	{
		if (fread (data, 1, (size_t)size, file) == (size_t)size) *length = (size_t)size;
		else { free (data); data = NULL; }
	}
	fclose (file);
	return data;
}
static void EditorMaterialAssets_AddWad (const char *path)
{
	size_t length = 0;
	byte  *data = strlen (path) < EDITOR_MATERIAL_PATH_MAX ? EditorMaterialAssets_ReadFile (path, &length) : NULL;
	if (!data) { Con_DPrintf ("Editor materials: could not read %s\n", path); return; }
	EditorMaterials_AddWad (&assets.library, path, data, length);
	free (data);
}

/* A file through the game's search path, so it is also found inside a pack. */
static byte *EditorMaterialAssets_ReadGameFile (const char *path, size_t *length)
{
	int			 handle;
	unsigned int path_id = 0;
	qfilesize_t	 size = COM_OpenFile (path, &handle, &path_id);
	if (handle == -1 || size <= 0 || (uint64_t)size > WAD_BYTES_MAX) { if (handle != -1) COM_CloseFile (handle); return NULL; }
	byte *data = malloc ((size_t)size);
	if (!data) { COM_CloseFile (handle); return NULL; }
	if (Sys_FileRead (handle, data, (int)size) != (int)size) { free (data); data = NULL; }
	else *length = (size_t)size;
	COM_CloseFile (handle);
	return data;
}
/* A BSP through the game's search path, kept for a few maps at a time. */
static const byte *EditorMaterialAssets_BspData (const char *path, size_t *length)
{
	for (int i = 0; i < 4; ++i)
		if (assets.bsp_path[i][0] && !strcmp (assets.bsp_path[i], path)) { *length = assets.bsp_length[i]; return assets.bsp_data[i]; }
	size_t size = 0;
	byte *data = EditorMaterialAssets_ReadGameFile (path, &size);
	if (!data) return NULL;
	const int slot = assets.bsp_next;
	assets.bsp_next = (assets.bsp_next + 1) % 4;
	free (assets.bsp_data[slot]);
	assets.bsp_data[slot] = data; assets.bsp_length[slot] = size;
	q_strlcpy (assets.bsp_path[slot], path, sizeof (assets.bsp_path[slot]));
	*length = size;
	return data;
}
/* A BSP map's embedded textures: the original Quake textures, and its skies,
 * live here rather than in a WAD or an image file. */
static void EditorMaterialAssets_AddBsp (const char *path)
{
	size_t length = 0;
	byte  *data = strlen (path) < EDITOR_MATERIAL_PATH_MAX ? EditorMaterialAssets_ReadGameFile (path, &length) : NULL;
	if (!data) return;
	EditorMaterials_AddBsp (&assets.library, path, data, length);
	free (data);
}
static qboolean EditorMaterialAssets_IsBsp (const char *name)
{
	const size_t length = strlen (name);
	return length > 4 && !q_strcasecmp (name + length - 4, ".bsp") && !q_strncasecmp (name, "maps/", 5);
}
/* Every map a search path offers under its maps folder, loose or packed. */
static void EditorMaterialAssets_ScanBsps (const char *root)
{
	char folder[MAX_OSPATH];
	if (q_snprintf (folder, sizeof (folder), "%s/maps", root) >= (int)sizeof (folder)) return;
	for (findfile_t *find = Sys_FindFirst (folder, "bsp"); find; find = Sys_FindNext (find))
	{
		if (find->attribs & FA_DIRECTORY) continue;
		char name[EDITOR_MATERIAL_PATH_MAX];
		if (find->name[0] != '.' && q_snprintf (name, sizeof (name), "maps/%s", find->name) < (int)sizeof (name))
			EditorMaterialAssets_AddBsp (name);
	}
}

void EditorMaterialAssets_Rescan (void)
{
	char path[MAX_OSPATH];
	EditorMaterialAssets_ReleaseThumbnails ();
	EditorMaterialAssets_ReleaseBspCache ();
	EditorMaterials_Free (&assets.library);
	for (searchpath_t *search = com_searchpaths; search; search = search->next)
	{
		if (!search->pack) { EditorMaterialAssets_ScanFolder (search->filename, "textures", 0); EditorMaterialAssets_ScanBsps (search->filename); continue; }
		for (int i = 0; i < search->pack->numfiles; ++i)
		{
			const char *name = search->pack->files[i].name;
			if (EditorMaterialAssets_IsMtlx (name))
			{
				size_t length = 0; byte *data = EditorMaterialAssets_ReadGameFile (name, &length);
				if (data) { EditorMaterialAssets_AddMtlx (name, (const char *)data, length); free (data); }
			}
			else EditorMaterials_AddImage (&assets.library, name);
			if (EditorMaterialAssets_IsBsp (name)) EditorMaterialAssets_AddBsp (name);
		}
	}
	/* WAD files beside the maps of the active game, then the editor's own,
	 * which has the texture new maps start with. */
	for (findfile_t *find = Sys_FindFirst (com_gamedir, "wad"); find; find = Sys_FindNext (find))
		if (!(find->attribs & FA_DIRECTORY) && q_snprintf (path, sizeof (path), "%s/%s", com_gamedir, find->name) < (int)sizeof (path))
			EditorMaterialAssets_AddWad (path);
#ifdef USE_SDL3
	const char *base = SDL_GetBasePath ();
#else
	char *base = SDL_GetBasePath ();
#endif
	if (base && q_snprintf (path, sizeof (path), "%seditor_defaults.wad", base) < (int)sizeof (path))
	{
		for (char *p = path; *p; ++p) if (*p == '\\') *p = '/';
		if (Sys_FileType (path) == FS_ENT_FILE) EditorMaterialAssets_AddWad (path);
	}
#ifndef USE_SDL3
	SDL_free (base);
#endif
	/* After the files, so that a picture file of the same name gives its look. */
	EditorMaterials_AddTools (&assets.library);
	EditorMaterials_HideParts (&assets.library, (const char *const *)assets.parts, assets.num_parts);
	EditorMaterialAssets_FreeParts ();
	EditorMaterials_Sort (&assets.library);
	const size_t count = assets.library.count ? assets.library.count : 1;
	assets.textures = calloc (count, sizeof (*assets.textures));
	assets.pixels = calloc (count, sizeof (*assets.pixels));
	assets.states = calloc (count, sizeof (*assets.states));
	assets.tiles = calloc (count, sizeof (*assets.tiles));
	if (!assets.textures || !assets.pixels || !assets.states || !assets.tiles) { EditorMaterialAssets_ReleaseThumbnails (); EditorMaterials_Free (&assets.library); }
	assets.scanned = true;
	++assets.generation;
}
const editor_materials_t *EditorMaterialAssets_Library (void)
{
	if (!assets.scanned) EditorMaterialAssets_Rescan ();
	return &assets.library;
}
void EditorMaterialAssets_BeginFrame (void) { assets.budget = THUMBNAILS_PER_FRAME; }

void EditorMaterialAssets_Palette (uint8_t palette[768])
{
	for (int i = 0; i < 256; ++i)
	{
		const byte *color = (const byte *)&d_8to24table[i];
		palette[i * 3] = color[0]; palette[i * 3 + 1] = color[1]; palette[i * 3 + 2] = color[2];
	}
}
/* A cutout material's picture with its opacity in the alpha, so the editor
 * shows the holes the game cuts. */
static void EditorMaterialAssets_CutOut (const editor_material_t *material, byte *pixels, int width, int height)
{
	char path[EDITOR_MATERIAL_PATH_MAX], colour[MAX_OSPATH], opacity[MAX_OSPATH];
	int	 channel = 0;
	q_strlcpy (path, material->mtlx, sizeof (path));
	char *dot = strrchr (path, '.'), *slash = strrchr (path, '/');
	if (dot && (!slash || dot > slash)) *dot = 0;
	if (OpenPBR_MaterialPictures (path, colour, sizeof (colour), opacity, sizeof (opacity), &channel) && opacity[0])
		OpenPBR_ApplyOpacity (pixels, width, height, opacity, channel, 0, NULL);
}
uint8_t *EditorMaterialAssets_Picture (const editor_material_t *material, int *width, int *height)
{
	if ((material->sources & EDITOR_MATERIAL_TOOL) && !(material->sources & EDITOR_MATERIAL_IMAGE) && EditorMaterials_IsNodraw (material->name))
		return EditorMaterials_NodrawPicture (width, height);
	if (material->sources & EDITOR_MATERIAL_IMAGE)
	{
		/* The image loader takes the name without its extension. */
		char			name[EDITOR_MATERIAL_PATH_MAX];
		enum srcformat	format = SRC_RGBA;
		q_strlcpy (name, material->image, sizeof (name));
		char *dot = strrchr (name, '.'), *slash = strrchr (name, '/');
		if (dot && (!slash || dot > slash)) *dot = 0;
		byte *loaded = Image_LoadImage (name, width, height, &format, 0), *copy = NULL;
		if (loaded && format == SRC_RGBA && *width > 0 && *height > 0 && (copy = malloc ((size_t)*width * (size_t)*height * 4)) != NULL)
			memcpy (copy, loaded, (size_t)*width * (size_t)*height * 4);
		Mem_Free (loaded);
		if (copy && (material->sources & EDITOR_MATERIAL_CUTOUT)) EditorMaterialAssets_CutOut (material, copy, *width, *height);
		if (copy) return copy;
	}
	if (material->sources & EDITOR_MATERIAL_WAD)
	{
		size_t	length = 0;
		byte   *wad = EditorMaterialAssets_ReadFile (material->wad, &length), palette[768];
		uint8_t *picture = NULL;
		EditorMaterialAssets_Palette (palette);
		const qboolean found = wad && EditorMaterials_WadImage (wad, length, material->name, palette, &picture, width, height);
		free (wad);
		if (found) return picture;
	}
	if (material->sources & EDITOR_MATERIAL_BSP)
	{
		size_t	length = 0;
		const byte *bsp = EditorMaterialAssets_BspData (material->bsp, &length);
		uint8_t palette[768], *picture = NULL;
		EditorMaterialAssets_Palette (palette);
		const char *embedded = material->bsp_texture[0] ? material->bsp_texture : material->name;
		const qboolean found = bsp && EditorMaterials_BspImage (bsp, length, embedded, palette, &picture, width, height);
		if (found) return picture;
	}
	return NULL;
}

gltexture_t *EditorMaterialAssets_Thumbnail (size_t index)
{
	if (!assets.scanned || !assets.states || index >= assets.library.count) return NULL;
	if (assets.states[index] != THUMBNAIL_WANTED) return assets.textures[index];
	if (assets.budget <= 0) return NULL;
	--assets.budget;
	int		 width = 0, height = 0, small_width = 0, small_height = 0;
	uint8_t *small = NULL;
	byte	*picture = EditorMaterialAssets_Picture (&assets.library.items[index], &width, &height);
	assets.states[index] = THUMBNAIL_FAILED;
	if (picture && EditorMaterials_ShrinkImage (picture, width, height, THUMBNAIL_SIZE, &small, &small_width, &small_height))
	{
		/* Shrinking averages a cutout's thin wires away under the editor's
		 * alpha test; keep as much of the thumbnail opaque as of the picture. */
		if (assets.library.items[index].sources & EDITOR_MATERIAL_CUTOUT)
			TexMgr_KeepAlphaCoverage (small, small_width, small_height, TexMgr_AlphaCoverage (picture, width * height, 1.0f));
		char name[64];
		q_snprintf (name, sizeof (name), "editor_thumbnail_%u", ++assets.serial);
		assets.textures[index] = TexMgr_LoadImage (NULL, name, small_width, small_height, SRC_RGBA, small, "", (src_offset_t)small,
			TEXPREF_ALPHA | TEXPREF_NOPICMIP | TEXPREF_LINEAR);
		if (assets.textures[index])
		{
			const editor_material_t *material = &assets.library.items[index];
			assets.pixels[index] = small; assets.states[index] = THUMBNAIL_READY;
			/* As a playtest lays it: an image file by the size its picture is
			 * compiled at, a WAD texture by its own. */
			if (material->sources & EDITOR_MATERIAL_IMAGE) EditorMaterials_TileSize (width, height, &assets.tiles[index][0], &assets.tiles[index][1]);
			else { assets.tiles[index][0] = width; assets.tiles[index][1] = height; }
		}
		else free (small);
	}
	free (picture);
	return assets.textures[index];
}

qboolean EditorMaterialAssets_Tile (size_t index, int *width, int *height)
{
	if (!assets.scanned || !assets.states || index >= assets.library.count || assets.states[index] != THUMBNAIL_READY) return false;
	*width = assets.tiles[index][0]; *height = assets.tiles[index][1];
	return true;
}
qboolean EditorMaterialAssets_TileNow (size_t index, int *width, int *height)
{
	if (!assets.scanned) EditorMaterialAssets_Rescan ();
	if (!assets.states || index >= assets.library.count) return false;
	if (assets.states[index] == THUMBNAIL_WANTED)
	{
		if (assets.budget < 1) assets.budget = 1;
		EditorMaterialAssets_Thumbnail (index);
	}
	return EditorMaterialAssets_Tile (index, width, height);
}
unsigned EditorMaterialAssets_Generation (void) { return assets.generation; }

void EditorMaterialAssets_Shutdown (void)
{
	EditorMaterialAssets_ReleaseThumbnails ();
	EditorMaterialAssets_ReleaseBspCache ();
	EditorMaterials_Free (&assets.library);
	assets.scanned = false;
}
