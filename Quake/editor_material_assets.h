/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The editor's material library as the running game sees it: found in the
 * game's folders, packs and WAD files, with a small texture of each for the
 * browser. Main thread only. */
#ifndef QUIVER_EDITOR_MATERIAL_ASSETS_H
#define QUIVER_EDITOR_MATERIAL_ASSETS_H

#include "editor_materials.h"

struct gltexture_s;

/* Look through the game's search path again: image files under textures/,
 * highest priority first, then the WAD files in the game folder and the
 * editor's own. Thumbnails made so far are released. */
void EditorMaterialAssets_Rescan (void);
/* The library, sorted by name; scanned on first use. */
const editor_materials_t *EditorMaterialAssets_Library (void);
/* A material's thumbnail, at most 128 pixels a side. Making one reads a
 * file, so only a few are made each frame: NULL means not yet, or that the
 * picture cannot be read. Call EditorMaterialAssets_BeginFrame once a frame. */
struct gltexture_s *EditorMaterialAssets_Thumbnail (size_t index);
void EditorMaterialAssets_BeginFrame (void);
/* The size in world units of one repeat of a material whose thumbnail has
 * been made, as a playtest lays it; false until then. */
qboolean EditorMaterialAssets_Tile (size_t index, int *width, int *height);
/* The same, reading the picture at once if it has not been read: for a
 * command that cannot wait a frame. False if there is no picture to read. */
qboolean EditorMaterialAssets_TileNow (size_t index, int *width, int *height);
/* A number that changes whenever the library is scanned, after which an
 * index means another material. */
unsigned EditorMaterialAssets_Generation (void);
/* A material's picture at full size, as 8-bit RGBA rows from the top, from
 * malloc; NULL if it cannot be read. From its image file if it has one,
 * otherwise from its WAD. */
uint8_t *EditorMaterialAssets_Picture (const editor_material_t *material, int *width, int *height);
/* The game's palette as 256 RGB triples. */
void EditorMaterialAssets_Palette (uint8_t palette[768]);
void EditorMaterialAssets_Shutdown (void);

#endif
