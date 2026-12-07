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
	/* The channel of each one-value picture that holds the value, 0 (red) to
	 * 3 (alpha), from an extract or separate node or a USD texture's r, g, b
	 * or a output. */
	int roughness_channel, metalness_channel, occlusion_channel, opacity_channel, displacement_channel;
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

/* A shading graph built by another reader (USD shading networks) and read as
 * a MaterialX document is. Node names are unique; an input either holds a
 * value or names the node, and that node's output, it comes from. */
typedef struct materialx_graph_s materialx_graph_t;

/* layer_relative: file values are relative to the source file's folder even
 * when they start with a game folder such as "textures/", as USD asset paths
 * are. NULL when memory ran out. */
materialx_graph_t *MaterialX_GraphCreate (bool layer_relative);
void			   MaterialX_GraphFree (materialx_graph_t *graph);
/* type is a MaterialX node type: open_pbr_surface, standard_surface, image,
 * tiledimage, normalmap, convert, extract, separate2 to separate4, dot,
 * displacement; another type only stops a map passing through. */
bool MaterialX_GraphNode (materialx_graph_t *graph, const char *name, const char *type);
bool MaterialX_GraphHas (const materialx_graph_t *graph, const char *name);
bool MaterialX_GraphInput (materialx_graph_t *graph, const char *node, const char *name, const char *value,
	const char *nodename, const char *output);
/* Read the named surface shader node as MaterialX_Parse reads a document's.
 * Every displacement node of the graph applies too. */
bool MaterialX_GraphApply (materialx_graph_t *graph, const char *surface, const char *source_path,
	openpbr_params_t *params, materialx_maps_t *maps);

#endif
