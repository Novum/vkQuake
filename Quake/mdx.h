/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver's own model format, MDX: reading it and moving its morph targets. No engine dependencies.
 *
 * An .mdx is a skeleton in its bind pose, skinned meshes with their own
 * normals and tangents, and morph targets: for a face, the shapes its
 * muscles make (jawOpen, mouthSmileLeft, eyeBlinkRight...) and the mouth
 * shapes of speech made from them. It is binary, little-endian, and made of
 * chunks, so that what is added later (animations) does not break what
 * reads it now. docs/mdx.md describes the layout.
 *
 * MDX_Read checks everything the engine relies on before anything uses it:
 * the parents of joints before them, every index in range, weights that are
 * numbers, morphs on the surfaces they name. A file that fails is refused
 * whole, with the reason.
 *
 * Unrelated to Warcraft III's .mdx, and to the MD3/MD5 skin loader in
 * gl_model.c that is also called MDX after the two formats.
 */
#ifndef QUIVER_MDX_H
#define QUIVER_MDX_H

#include <stddef.h>
#include <stdint.h>

#define MDX_MAGIC	 "QMDX"
#define MDX_VERSION	 1
#define MDX_NAME	 32 /* joint and morph names, with their NUL, as the engine keeps joint names */
#define MDX_SHADER	 64 /* MAX_QPATH */
#define MDX_MOST_VERTICES 65535 /* a surface is drawn with 16-bit indexes */
#define MDX_SURF_TANGENTS 1

/* ('Q' << 0) + ('M' << 8) + ('D' << 16) + ('X' << 24): the first four bytes as gl_model.c reads a model's kind */
#define IDMDXHEADER (('Q' << 0) + ('M' << 8) + ('D' << 16) + ('X' << 24))

typedef struct
{
	char  name[MDX_NAME];
	int	  parent;	   /* an earlier joint, or -1 */
	float position[3]; /* model space, bind pose */
	float rotation[4]; /* x y z w, model space, bind pose; w <= 0 as MD5 has it */
} mdx_joint_t;

typedef struct
{
	char	  name[MDX_SHADER]; /* "Object:Material" as the exporter names it */
	char	  shader[MDX_SHADER];
	uint32_t  numverts, numtris, influences, flags;
	float	 *positions; /* 3 per vertex */
	float	 *normals;	 /* 3 per vertex */
	float	 *tangents;	 /* 4 per vertex (xyz, sign of the bitangent), or NULL */
	float	 *uvs;		 /* 2 per vertex, t down */
	uint16_t *joints;	 /* influences per vertex */
	float	 *weights;	 /* influences per vertex, summing to one */
	uint32_t *indexes;	 /* 3 per triangle */
} mdx_surface_t;

/* One morph target's movement on one surface. A morph that moves several surfaces has a delta for each. */
typedef struct
{
	int		  morph; /* index into morph_names */
	uint32_t  surface, count;
	uint32_t *vertices; /* rising */
	float	 *positions, *normals; /* 3 per moved vertex: what is added at full weight */
} mdx_delta_t;

typedef struct
{
	int	  morph;
	float weight;
} mdx_term_t;

typedef struct
{
	char		name[MDX_NAME];
	int			numterms;
	mdx_term_t *terms;
} mdx_viseme_t;

typedef struct mdx_model_s
{
	int			   numjoints, numsurfaces, numdeltas, nummorphs, numvisemes;
	mdx_joint_t	  *joints;
	mdx_surface_t *surfaces;
	mdx_delta_t	  *deltas;
	char (*morph_names)[MDX_NAME];
	mdx_viseme_t *visemes;
} mdx_model_t;

/* A model from a file's bytes, or NULL with the reason in error. Free it with MDX_Free. */
mdx_model_t *MDX_Read (const void *data, size_t size, char *error, size_t error_size);
void		 MDX_Free (mdx_model_t *model);

int MDX_FindMorph (const mdx_model_t *model, const char *name);	/* -1 if it has none called that */
int MDX_FindViseme (const mdx_model_t *model, const char *name); /* -1 if it has none called that */

/* A surface's triangles as the engine draws them, 3 * numtris indexes into out. The file's go round counter-clockwise
 * seen from the side their normals point to; the engine's front faces go round clockwise, as an .md5mesh's do, and it
 * does not draw the backs. Drawn as the file has them a model is inside out. */
void MDX_ClockwiseIndexes (const mdx_surface_t *surface, uint16_t *out);

/* Adds weight times each of a viseme's terms to morph_weights (nummorphs of them). */
void MDX_AddViseme (const mdx_model_t *model, int viseme, float weight, float *morph_weights);

/* A surface's bind-pose positions and normals with the morphs at the given weights (nummorphs of them; NULL is all
 * zero). positions and normals take 3 floats per vertex; normals come out of unit length. */
void MDX_MorphSurface (const mdx_model_t *model, int surface, const float *morph_weights, float *positions, float *normals);

#endif
