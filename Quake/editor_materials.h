/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's material library: the textures a face can be given, gathered
 * from image files and from WAD files into one list. Independent of the
 * engine: the caller finds the files and hands their names and contents in. */
#ifndef QUIVER_EDITOR_MATERIALS_H
#define QUIVER_EDITOR_MATERIALS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A material's name is its path under textures/ without the extension, such
 * as "walls/brick_red", in lower case and at most 255 characters. A texture
 * from a WAD has no folder and at most 15 characters, the WAD format's limit. */
#define EDITOR_MATERIAL_NAME_MAX 256
#define EDITOR_MATERIAL_WAD_NAME_MAX 16
#define EDITOR_MATERIAL_PATH_MAX 288

typedef enum
{
	EDITOR_MATERIAL_IMAGE = 1, /* an image file, such as textures/brick.png */
	EDITOR_MATERIAL_WAD = 2,   /* a texture inside a WAD file */
	EDITOR_MATERIAL_BSP = 4,   /* a texture embedded in a BSP map */
	EDITOR_MATERIAL_MTLX = 8,  /* a MaterialX file or USD layer, drawn by its base-colour image */
	EDITOR_MATERIAL_CUTOUT = 16, /* its material file has an opacity image: the game cuts holes where that is dark */
	EDITOR_MATERIAL_TOOL = 32,   /* one of the editor's own, such as nodraw, which needs no file */
	EDITOR_MATERIAL_PART = 64    /* a picture a material file uses, such as its colour or normal map: not listed */
} editor_material_source_t;

typedef struct
{
	char	 name[EDITOR_MATERIAL_NAME_MAX];
	unsigned sources;						/* editor_material_source_t bits */
	char	 image[EDITOR_MATERIAL_PATH_MAX]; /* the image file as the game finds it, or empty */
	char	 wad[EDITOR_MATERIAL_PATH_MAX];	  /* the WAD file that holds it, or empty */
	char	 bsp[EDITOR_MATERIAL_PATH_MAX];	  /* the BSP map that holds it, or empty */
	char	 mtlx[EDITOR_MATERIAL_PATH_MAX];  /* the MaterialX file or USD layer that describes it, or empty */
	/* For an embedded texture: the compiled short name inside the map, and,
	 * when the map carries a Q_TEXTURE_NAMES entry for it, the original full
	 * name (which may have folders and mixed case). */
	char	 bsp_texture[EDITOR_MATERIAL_WAD_NAME_MAX];
	char	 full[EDITOR_MATERIAL_NAME_MAX];
	/* The size in texels of the WAD or BSP texture, which is also the size of
	 * one tile in world units. Zero when only an image is known. */
	int width, height;
} editor_material_t;

typedef struct
{
	editor_material_t *items;
	size_t			   count, capacity;
} editor_materials_t;

/* A library starts zeroed. */
void EditorMaterials_Free (editor_materials_t *library);

/* The material an image file stands for: "textures/Walls/Brick_01.PNG" is
 * "walls/brick_01". False for a file that is not a material: one that is
 * another material's companion map (a name ending _normal, _orm, _glow,
 * _luma or _gloss), one whose name is too long or has characters a map file
 * cannot hold, one with an empty or dot-only folder in its path, and one
 * that is not a PNG, TGA or JPEG. A '#' at the start of the file's own name
 * stands for the '*' of a liquid, which file names cannot contain. */
bool EditorMaterials_NameFromImage (const char *path, char name[EDITOR_MATERIAL_NAME_MAX]);

/* Add an image file. Files are offered most important first: a later file
 * with the same material name is ignored, as the game would ignore it.
 * False if the file is not a material or memory ran out. */
bool EditorMaterials_AddImage (editor_materials_t *library, const char *path);

/* Add the textures of a WAD file, given its whole contents. A WAD offered
 * earlier keeps a texture that a later one also has. Returns how many
 * textures were taken; a damaged file gives up to the damage and no more. */
size_t EditorMaterials_AddWad (editor_materials_t *library, const char *wad_name, const void *data, size_t length);

/* Add a material described by a file: a MaterialX document (.mtlx) or a USD
 * layer (.usda, .usdc, .usd). path is that file as the game finds it and
 * image its base-colour image, both under textures/. The material is named
 * after the file; the game is told the file's own spelling, and finds
 * whichever of those files there is. opacity is the opacity image the file
 * names, or NULL or empty for none; with one the material is a cutout
 * (EDITOR_MATERIAL_CUTOUT). The file offered last describes the material. */
bool EditorMaterials_AddMtlx (editor_materials_t *library, const char *path, const char *image, const char *opacity);
/* The editor's own materials, which need no file. nodraw is for faces that
 * are never seen: they are not drawn or lit and take no texture, but the
 * volume they bound still blocks movement and seals the map. The compiler
 * knows it as "skip", whose faces it deletes. A picture file of the same
 * name gives nodraw its look in the editor; it is still not drawn. */
#define EDITOR_MATERIAL_NODRAW "nodraw"
#define EDITOR_MATERIAL_NODRAW_COMPILED "skip"
bool EditorMaterials_AddTools (editor_materials_t *library);
bool EditorMaterials_IsNodraw (const char *name);
/* nodraw's own picture, as the editor shows it: yellow and black stripes,
 * RGBA, freed with free (). NULL when memory ran out. */
uint8_t *EditorMaterials_NodrawPicture (int *width, int *height);
/* The material name a material file stands for, lower case and without
 * "textures/" or its extension. False for a path that is not one. */
bool EditorMaterials_NameFromMtlx (const char *path, char name[EDITOR_MATERIAL_NAME_MAX]);

/* Add the textures embedded in a BSP map, given its whole contents. This is
 * where the original Quake textures live, including its sky textures. A name
 * already offered by an image, a WAD or an earlier BSP keeps that source.
 * Returns how many textures were taken; a damaged file gives up to the damage
 * and no more. Only the Quake BSP29 format has them. */
size_t EditorMaterials_AddBsp (editor_materials_t *library, const char *bsp_name, const void *data, size_t length);

/* Order the list by name. Indices change. */
/* The name the game looks for a material's files under: its image file as
 * it is spelled, without "textures/" and the extension, and with '*' for the
 * '#' of a liquid; a material's name is lower case, but a file is only found
 * under its own spelling where file names are case sensitive. A material
 * without an image file is looked for under its own name. */
void EditorMaterials_GameName (const editor_material_t *material, char name[EDITOR_MATERIAL_NAME_MAX]);

/* Where a point of a face is on its material, in repeats of the picture
 * across and down, as the compiler lays a texture: flat against whichever
 * of the world's axes the face most nearly faces (the vertical one, then
 * east-west, when two are as near), one texel to the unit, with the
 * picture's top left at the world's origin; and then as the face's
 * alignment says. alignment is a shift across and down in texels, the
 * length of a texel across and down in units, and a turn in degrees (the
 * five numbers of a Quake map face, scales before the turn), or NULL for
 * none; a zero scale is 1. normal need not be of unit length; a tile is the
 * size EditorMaterials_TileSize gives. */
void EditorMaterials_WorldUV (const float normal[3], const float point[3], const double *alignment, int tile_width, int tile_height, float uv[2]);
/* The alignment that lays one whole picture over a face, edge to edge of
 * the face's extent along the picture's two directions, unturned. A face
 * with no extent one way keeps a scale of 1 that way. */
void EditorMaterials_FitAlignment (const float normal[3], const float (*points)[3], size_t count, int tile_width, int tile_height, double alignment[5]);

/* Whether a name is a liquid's: the last part of its path begins with '*'.
 * The compiler makes a liquid of the whole of any solid that has such a
 * texture on one of its sides. */
bool EditorMaterials_IsLiquid (const char *name);

void EditorMaterials_Sort (editor_materials_t *library);
const editor_material_t *EditorMaterials_Find (const editor_materials_t *library, const char *name);

/* Pictures a material file uses (its colour, normal, roughness and other
 * maps) are part of that material, not materials of their own. An entry that
 * is only an image file, whose file is one of paths (each with or without
 * its extension; case does not matter), is marked EDITOR_MATERIAL_PART and
 * left out of the list. So is another map of the same set that the file does
 * not use: in the same folder, named the same once words that say which map
 * a picture is (AO, ARM, Normal_DX, Diff...) are left out, so Rock_AO_2k goes
 * with Rock_Diff_2k but Rock_Mossy stays. A part is still found by name, so
 * faces that already use it keep it. Returns how many were marked. */
size_t EditorMaterials_HideParts (editor_materials_t *library, const char *const *paths, size_t count);
/* How many materials the list shows: all but the parts of material files. */
size_t EditorMaterials_Listed (const editor_materials_t *library);

/* The materials whose names contain every word of the query, in list order;
 * an empty query matches all. Case does not matter. Parts of a material file
 * (EDITOR_MATERIAL_PART) are never listed. Returns how many match, writing at
 * most capacity indices. */
size_t EditorMaterials_Filter (const editor_materials_t *library, const char *query, size_t *indices, size_t capacity);

/* Pictures for the browser. Both return memory from malloc for the caller
 * to free, as 8-bit RGBA rows from the top, and false if the input is
 * unusable or memory runs out.
 *
 * Shrink an RGBA image, averaging its pixels, so that neither side is
 * longer than limit and its proportions are kept. An image already small
 * enough is copied. */
bool EditorMaterials_ShrinkImage (const uint8_t *rgba, int width, int height, int limit, uint8_t **out, int *out_width, int *out_height);
/* The picture of one texture in a WAD file's contents, coloured with a
 * 256-entry RGB palette. Names are compared without regard to case. */
bool EditorMaterials_WadImage (const void *wad, size_t length, const char *name, const uint8_t palette[768], uint8_t **out, int *out_width, int *out_height);
/* The picture of one texture embedded in a BSP map, coloured with a
 * 256-entry RGB palette. Names are compared without regard to case. */
bool EditorMaterials_BspImage (const void *bsp, size_t length, const char *name, const uint8_t palette[768], uint8_t **out, int *out_width, int *out_height);

/* A WAD for the map compiler, which reads textures from nowhere else.
 *
 * The size of one tile of an image material in world units, which is also
 * the size of the texture the compiler is given: the image's own size,
 * halved until neither side is over 128, then each side rounded to a
 * multiple of 16, as the compiled format requires, and at least 16. */
void EditorMaterials_TileSize (int width, int height, int *tile_width, int *tile_height);
typedef struct
{
	char		   name[EDITOR_MATERIAL_WAD_NAME_MAX]; /* the name the compiler will ask for */
	const uint8_t *rgba;							   /* the picture, 8-bit RGBA rows from the top */
	int			   width, height;
	int			   tile_width, tile_height; /* multiples of 16 */
} editor_wad_texture_t;
/* The contents of a WAD file holding these textures, from malloc. Each
 * picture is scaled to its tile size and matched to a 256-entry RGB palette,
 * leaving out the last 32 colours, which the game draws at full brightness
 * or as transparent; three smaller copies follow, as the format requires.
 * False for an unusable texture, a repeated name, or lack of memory. */
bool EditorMaterials_BuildWad (const editor_wad_texture_t *textures, size_t count, const uint8_t palette[768], uint8_t **out, size_t *length);
/* The same, merged into an existing WAD2 file: every other lump is kept as
 * it was, and a lump with the same name as one of the textures is replaced.
 * base may be NULL with base_length 0 to make a new WAD. */
bool EditorMaterials_MergeWad (const void *base, size_t base_length, const editor_wad_texture_t *textures, size_t count,
	const uint8_t palette[768], uint8_t **out, size_t *length);

#endif
