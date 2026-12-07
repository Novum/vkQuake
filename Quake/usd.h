/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Universal Scene Description layers, text (.usda) and binary (.usdc, the
 * "crate" format), read as far as materials need: each prim's path and type,
 * and each attribute's default value and first connection. Composition
 * (references, payloads, sublayers, variants) is not followed, and time
 * samples are skipped. It has no engine dependency. */
#ifndef QUIVER_USD_H
#define QUIVER_USD_H

#include <stdbool.h>
#include <stddef.h>

typedef struct
{
	char *path; /* "/Material/Shader" */
	char *type; /* "Shader"; empty when the spec names none, as an "over" may not */
} usd_prim_t;

typedef struct
{
	char *prim;	  /* the owning prim's path */
	char *name;	  /* "inputs:file" */
	/* The default value as text, or NULL. Numbers of a tuple or an array are
	 * separated by ", " as MaterialX writes them; tokens, strings and asset
	 * paths have no quotes or @ signs. */
	char *value;
	char *target; /* the first connection's target, "/Material/Shader.outputs:rgb", or NULL */
	bool  asset;  /* value is an asset path, relative to the layer */
} usd_property_t;

typedef struct
{
	usd_prim_t	   *prims;
	size_t			prim_count;
	usd_property_t *properties;
	size_t			property_count;
	char		   *default_prim; /* the layer's defaultPrim, "" when it has none */
} usd_stage_t;

/* True when the data starts like a layer of either kind. */
bool USD_Recognise (const void *data, size_t length);

/* Read one layer. On failure the stage is empty and error says why. */
bool USD_Read (const void *data, size_t length, usd_stage_t *stage, char *error, size_t error_size);
void USD_Free (usd_stage_t *stage);

/* The first prim spec with that path that names a type, else the first one; NULL when none. */
const usd_prim_t	 *USD_FindPrim (const usd_stage_t *stage, const char *path);
const usd_property_t *USD_FindProperty (const usd_stage_t *stage, const char *prim, const char *name);

#endif
