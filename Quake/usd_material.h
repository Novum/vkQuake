/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A USD layer's material (.usda, .usdc, .usd) to OpenPBR parameters, as
 * materialx.h reads a MaterialX document. Both shading networks USD files
 * carry are read: UsdPreviewSurface with UsdUVTexture readers (ambientCG and
 * most exporters), and MaterialX nodes (ND_open_pbr_surface_surfaceshader,
 * ND_image_color4 and the like, as Blender writes them beside the preview
 * network). The MaterialX one is preferred when a material has both. It has
 * no engine dependency. */
#ifndef QUIVER_USD_MATERIAL_H
#define QUIVER_USD_MATERIAL_H

#include "materialx.h"
#include <stdbool.h>
#include <stddef.h>

/* True when the path ends in .usda, .usdc or .usd, in any case. */
bool UsdMaterial_IsFile (const char *path);

/* Read one layer's material: the layer's default prim when it is a material,
 * else the material named as the file is, else the first one under the
 * default prim, else the first. source_path is the file as the game finds
 * it, with or without its extension; texture asset paths are relative to its
 * folder. False, with error saying why, when no material has a surface this
 * can read. */
bool UsdMaterial_Parse (const void *data, size_t length, const char *source_path,
	openpbr_params_t *params, materialx_maps_t *maps, char *error, size_t error_size);

#endif
