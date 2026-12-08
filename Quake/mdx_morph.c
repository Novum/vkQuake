/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver MDX: morph targets on skinned vertices. See mdx_morph.h. */
#include "mdx_morph.h"

#include <math.h>
#include <string.h>

#define MDX_MORPH_EPSILON 1e-4f

int MDX_SurfaceMoves (const mdx_model_t *m, int surface, const float *w)
{
	for (int i = 0; m && w && i < m->numdeltas; ++i)
		if (m->deltas[i].surface == (uint32_t)surface && fabsf (w[m->deltas[i].morph]) > MDX_MORPH_EPSILON) return 1;
	return 0;
}

void MDX_MorphSkinned (
	const mdx_model_t *m, int surface, const float *weights, const mdx_vertex_layout_t *l, void *vertices, int numverts,
	const float (*inverse_bind)[12], int numjoints)
{
	uint8_t *base = (uint8_t *)vertices;
	for (int i = 0; i < m->numdeltas; ++i)
	{
		const mdx_delta_t *d = &m->deltas[i];
		const float		   w = weights[d->morph];
		if (d->surface != (uint32_t)surface || fabsf (w) <= MDX_MORPH_EPSILON) continue;
		for (uint32_t k = 0; k < d->count; ++k)
		{
			if (d->vertices[k] >= (uint32_t)numverts) continue;
			uint8_t		  *v = base + (size_t)d->vertices[k] * l->stride;
			float		  *xyz = (float *)(v + l->xyz), *norm = (float *)(v + l->norm);
			const uint8_t *jw = v + l->joint_weights, *ji = v + l->joint_indices;
			float		  *jx = (float *)(v + l->joint_x), *jy = (float *)(v + l->joint_y), *jz = (float *)(v + l->joint_z);
			const float	   move[3] = {w * d->positions[k * 3 + 0], w * d->positions[k * 3 + 1], w * d->positions[k * 3 + 2]};
			for (int c = 0; c < 3; ++c)
			{
				xyz[c] += move[c];
				norm[c] += w * d->normals[k * 3 + c];
			}
			/* the weights as the shader takes them: bytes, made to add to one */
			float sum = 0;
			for (int j = 0; j < l->influences; ++j)
				sum += jw[j];
			if (sum <= 0) continue;
			for (int j = 0; j < l->influences; ++j)
			{
				if (!jw[j] || ji[j] >= numjoints) continue;
				const float *r = inverse_bind[ji[j]];
				const float	 share = jw[j] / sum;
				jx[j] += share * (r[0] * move[0] + r[1] * move[1] + r[2] * move[2]);
				jy[j] += share * (r[4] * move[0] + r[5] * move[1] + r[6] * move[2]);
				jz[j] += share * (r[8] * move[0] + r[9] * move[1] + r[10] * move[2]);
			}
		}
	}
	for (int i = 0; i < numverts; ++i)
	{
		float		*n = (float *)(base + (size_t)i * l->stride + l->norm);
		const float	 length = sqrtf (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (length > 1e-6f && fabsf (length - 1.0f) > 1e-6f)
			for (int c = 0; c < 3; ++c)
				n[c] /= length;
	}
}
