/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver MDX: morph targets on vertices already made for GPU skinning. No engine dependencies.
 *
 * The MD5 path skins joint-local positions (each influence's position in its
 * joint's bind space, times its weight), not the model-space position. A
 * morph moves a vertex in model space at the bind pose, so to move a vertex
 * of a drawn surface it is taken into the space of each joint the vertex
 * hangs from, at that joint's share of the vertex: at the bind pose that adds
 * up to the morph's movement, and in any other pose it turns with the joints,
 * as the skin around it does. The renderer uses this to give one entity a
 * face of its own (lip sync); the layout describes md5vert_t or md5vert8_t.
 */
#ifndef QUIVER_MDX_MORPH_H
#define QUIVER_MDX_MORPH_H

#include "mdx.h"

typedef struct
{
	size_t stride;							  /* bytes from one vertex to the next */
	size_t xyz, norm;						  /* offsets of float[3]: bind position and normal, model space */
	size_t joint_weights, joint_indices;	  /* offsets of uint8_t[influences] */
	size_t joint_x, joint_y, joint_z;		  /* offsets of float[influences]: weighted joint-local positions */
	int	   influences;						  /* 4 or 8 */
} mdx_vertex_layout_t;

/* Whether any morph on the surface has a weight (nummorphs of them) that moves it. */
int MDX_SurfaceMoves (const mdx_model_t *model, int surface, const float *morph_weights);

/* Adds the morphs at their weights to a surface's vertices (numverts of them, laid out as said), positions, normals
 * (made unit length again) and joint-local positions. inverse_bind is each joint's inverse bind pose, 3x4, rows. */
void MDX_MorphSkinned (
	const mdx_model_t *model, int surface, const float *morph_weights, const mdx_vertex_layout_t *layout, void *vertices, int numverts,
	const float (*inverse_bind)[12], int numjoints);

#endif
