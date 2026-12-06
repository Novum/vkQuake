/* SPDX-License-Identifier: GPL-2.0-or-later */
/* MaterialX (standard_surface and open_pbr_surface) to OpenPBR parameters.
 * This reads the subset Poly Haven and similar exporters write: a surface
 * shader whose inputs are constants or image nodes, with optional nodegraphs.
 * It has no engine dependency. */
#ifndef QUIVER_MATERIALX_H
#define QUIVER_MATERIALX_H

#include "openpbr_material.h"
#include <stdbool.h>
#include <stddef.h>

/* Image paths are game-relative and have no extension, as openpbr_params_t's
 * normal_map and orm_map are spelled. Empty means the shader uses a constant. */
typedef struct
{
	char base_color[OPENPBR_PATH_LENGTH];
	char normal[OPENPBR_PATH_LENGTH];
	char roughness[OPENPBR_PATH_LENGTH];
	char metalness[OPENPBR_PATH_LENGTH];
	char occlusion[OPENPBR_PATH_LENGTH];
	char emission[OPENPBR_PATH_LENGTH];
	char opacity[OPENPBR_PATH_LENGTH];
	char displacement[OPENPBR_PATH_LENGTH];
} materialx_maps_t;

/* Parse one MaterialX document. source_path is the .mtlx file as the game
 * finds it, used to resolve relative file values. params receives the
 * constants; maps receives the images. A roughness or metalness image sets
 * the matching multiplier to one, because the renderer samples the packed
 * map. False when no surface shader was found. Lines that cannot be used are
 * reported through warn and skipped. */
bool MaterialX_Parse (const char *text, size_t length, const char *source_path,
	openpbr_params_t *params, materialx_maps_t *maps,
	void (*warn) (int line, const char *text, void *user), void *user);

#endif
