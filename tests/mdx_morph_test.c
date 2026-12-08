/* Quiver MDX: morph targets added to vertices made for GPU skinning, checked against skinning done here as
 * Shaders/md5.vert does it: at the bind pose a morph moves a vertex by its delta, in any other pose the delta turns with
 * the joints the vertex hangs from. No engine. */
#undef NDEBUG
#include "mdx_morph.h"

#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef struct
{
	float	xyz[3];
	float	norm[3];
	float	st[2];
	uint8_t joint_weights[4];
	uint8_t joint_indices[4];
	float	joint_position_x[4], joint_position_y[4], joint_position_z[4];
} vert_t; /* md5vert_t's layout */

static const mdx_vertex_layout_t layout = {sizeof (vert_t), offsetof (vert_t, xyz), offsetof (vert_t, norm), offsetof (vert_t, joint_weights),
										   offsetof (vert_t, joint_indices), offsetof (vert_t, joint_position_x), offsetof (vert_t, joint_position_y),
										   offsetof (vert_t, joint_position_z), 4};

/* 3x4 row-major matrices, as jointpose_t */
static void rot_x (float m[12], float degrees, const float t[3])
{
	const float a = degrees * 3.14159265f / 180.0f, c = cosf (a), s = sinf (a);
	const float r[12] = {1, 0, 0, t[0], 0, c, -s, t[1], 0, s, c, t[2]};
	memcpy (m, r, sizeof (r));
}
static void transform (const float m[12], const float p[3], float w, float out[3])
{
	for (int r = 0; r < 3; ++r)
		out[r] = m[r * 4 + 0] * p[0] + m[r * 4 + 1] * p[1] + m[r * 4 + 2] * p[2] + m[r * 4 + 3] * w;
}
static void invert (const float m[12], float out[12])
{
	/* rotation and translation only: transpose, and the translation turned back */
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
			out[r * 4 + c] = m[c * 4 + r];
	for (int r = 0; r < 3; ++r)
		out[r * 4 + 3] = -(out[r * 4 + 0] * m[3] + out[r * 4 + 1] * m[7] + out[r * 4 + 2] * m[11]);
}
static void concat (const float a[12], const float b[12], float out[12])
{
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 4; ++c)
			out[r * 4 + c] = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] + a[r * 4 + 2] * b[2 * 4 + c] + (c == 3 ? a[r * 4 + 3] : 0);
}

/* What the vertex shader makes of a vertex in a pose (each joint's absolute matrix). */
static void skin (const vert_t *v, const float (*pose)[12], float out[3])
{
	float sum = 0;
	for (int j = 0; j < 4; ++j)
		sum += v->joint_weights[j];
	out[0] = out[1] = out[2] = 0;
	for (int j = 0; j < 4; ++j)
	{
		const float local[3] = {v->joint_position_x[j], v->joint_position_y[j], v->joint_position_z[j]};
		float		p[3];
		transform (pose[v->joint_indices[j]], local, v->joint_weights[j] / sum, p);
		for (int c = 0; c < 3; ++c)
			out[c] += p[c];
	}
}

/* A vertex as MD5_BakeInfluences writes it: hung from the joints given, at the weights given. */
static vert_t bake (const float p[3], const float n[3], const int *joints, const float *weights, int count, const float (*inverse_bind)[12])
{
	vert_t v;
	memset (&v, 0, sizeof (v));
	memcpy (v.xyz, p, sizeof (v.xyz));
	memcpy (v.norm, n, sizeof (v.norm));
	for (int j = 0; j < count; ++j)
	{
		float local[3];
		transform (inverse_bind[joints[j]], p, 1, local);
		v.joint_weights[j] = (uint8_t)(weights[j] * 255.0f);
		v.joint_indices[j] = (uint8_t)joints[j];
		v.joint_position_x[j] = local[0] * weights[j];
		v.joint_position_y[j] = local[1] * weights[j];
		v.joint_position_z[j] = local[2] * weights[j];
	}
	return v;
}

static int near3 (const float a[3], const float b[3], float tolerance)
{
	return fabsf (a[0] - b[0]) < tolerance && fabsf (a[1] - b[1]) < tolerance && fabsf (a[2] - b[2]) < tolerance;
}

int main (void)
{
	/* a head joint at the origin and a jaw joint, turned and moved, under it */
	float bind[2][12], inverse_bind[2][12];
	rot_x (bind[0], 0, (const float[3]){0, 0, 0});
	rot_x (bind[1], 25, (const float[3]){0, 2, 60});
	for (int j = 0; j < 2; ++j)
		invert (bind[j], inverse_bind[j]);

	/* three vertices: on the head, half and half, on the jaw alone; and a fourth no morph moves */
	vert_t		v[4];
	const float p[4][3] = {{0, 5, 66}, {1, 6, 58}, {0, 7, 52}, {9, 9, 9}};
	const float n[3] = {0, 1, 0};
	v[0] = bake (p[0], n, (const int[]){0}, (const float[]){1}, 1, (const float (*)[12])inverse_bind);
	v[1] = bake (p[1], n, (const int[]){0, 1}, (const float[]){0.5f, 0.5f}, 2, (const float (*)[12])inverse_bind);
	v[2] = bake (p[2], n, (const int[]){1}, (const float[]){1}, 1, (const float (*)[12])inverse_bind);
	v[3] = bake (p[3], n, (const int[]){0}, (const float[]){1}, 1, (const float (*)[12])inverse_bind);

	/* jawOpen moves the three down and forward; a second morph is on another surface */
	uint32_t	vertices[3] = {0, 1, 2};
	float		positions[9] = {0, 0.2f, -0.1f, 0, 1, -2, 0, 2, -4};
	float		normals[9] = {0, 0, 0, 0, 0, -1, 0, 0, -2};
	uint32_t	other_vertices[1] = {3};
	float		other_positions[3] = {100, 100, 100}, other_normals[3] = {0};
	mdx_delta_t deltas[2] = {{0, 0, 3, vertices, positions, normals}, {1, 1, 1, other_vertices, other_positions, other_normals}};
	char		names[2][MDX_NAME] = {"jawOpen", "cheekPuff"};
	mdx_model_t model;
	memset (&model, 0, sizeof (model));
	model.numdeltas = 2;
	model.deltas = deltas;
	model.nummorphs = 2;
	model.morph_names = names;

	float weights[2] = {0, 1};
	assert (!MDX_SurfaceMoves (&model, 0, weights));
	assert (MDX_SurfaceMoves (&model, 1, weights));
	weights[0] = 0.5f;
	assert (MDX_SurfaceMoves (&model, 0, weights));

	vert_t moved[4];
	memcpy (moved, v, sizeof (v));
	MDX_MorphSkinned (&model, 0, weights, &layout, moved, 4, (const float (*)[12])inverse_bind, 2);

	/* the bind pose: each vertex moved by half its delta, the fourth not at all, normals unit length */
	for (int i = 0; i < 4; ++i)
	{
		float skinned[3], expect[3];
		skin (&moved[i], (const float (*)[12])bind, skinned);
		for (int c = 0; c < 3; ++c)
			expect[c] = p[i][c] + (i < 3 ? 0.5f * positions[i * 3 + c] : 0);
		if (!near3 (skinned, expect, 1e-3f))
			printf ("vertex %d at bind: %g %g %g, not %g %g %g\n", i, skinned[0], skinned[1], skinned[2], expect[0], expect[1], expect[2]);
		assert (near3 (skinned, expect, 1e-3f));
		assert (near3 (moved[i].xyz, expect, 1e-4f));
		const float length = sqrtf (moved[i].norm[0] * moved[i].norm[0] + moved[i].norm[1] * moved[i].norm[1] + moved[i].norm[2] * moved[i].norm[2]);
		assert (fabsf (length - 1.0f) < 1e-4f);
	}
	assert (moved[2].norm[2] < -0.5f); /* turned toward -z by its normal delta */

	/* another pose: the jaw turned a further 20 degrees about its own joint. Skinning is linear, so the morphed vertex
	 * is where the skin would put the bind-pose vertex moved by the delta: each joint's pose times its inverse bind
	 * pose, at the vertex's weights. */
	float pose[2][12], turn[12], skin_matrix[2][12];
	memcpy (pose[0], bind[0], sizeof (pose[0]));
	rot_x (turn, 20, (const float[3]){0, 0, 0});
	concat (bind[1], turn, pose[1]);
	for (int j = 0; j < 2; ++j)
		concat (pose[j], inverse_bind[j], skin_matrix[j]);
	const float shares[3][2] = {{1, 0}, {0.5f, 0.5f}, {0, 1}};
	for (int i = 0; i < 3; ++i)
	{
		float skinned[3], target[3], expect[3] = {0, 0, 0};
		skin (&moved[i], (const float (*)[12])pose, skinned);
		for (int c = 0; c < 3; ++c)
			target[c] = p[i][c] + 0.5f * positions[i * 3 + c];
		for (int j = 0; j < 2; ++j)
		{
			float q[3];
			transform (skin_matrix[j], target, 1, q);
			for (int c = 0; c < 3; ++c)
				expect[c] += shares[i][j] * q[c];
		}
		if (!near3 (skinned, expect, 1e-3f))
			printf ("vertex %d posed: %g %g %g, not %g %g %g\n", i, skinned[0], skinned[1], skinned[2], expect[0], expect[1], expect[2]);
		assert (near3 (skinned, expect, 1e-3f));
	}

	/* no weight, no change; a joint index past the skeleton is passed over, not read */
	memcpy (moved, v, sizeof (v));
	weights[0] = 0;
	MDX_MorphSkinned (&model, 0, weights, &layout, moved, 4, (const float (*)[12])inverse_bind, 2);
	assert (!memcmp (moved, v, sizeof (v)));
	memcpy (moved, v, sizeof (v));
	moved[2].joint_indices[0] = 200;
	weights[0] = 1;
	MDX_MorphSkinned (&model, 0, weights, &layout, moved, 4, (const float (*)[12])inverse_bind, 2);
	assert (moved[2].joint_position_x[0] == v[2].joint_position_x[0] && moved[2].joint_position_y[0] == v[2].joint_position_y[0]);
	/* and a morph that names a vertex past the surface's is passed over */
	vertices[2] = 99;
	memcpy (moved, v, sizeof (v));
	MDX_MorphSkinned (&model, 0, weights, &layout, moved, 3, (const float (*)[12])inverse_bind, 2);
	assert (!memcmp (&moved[2], &v[2], sizeof (vert_t)));

	printf ("mdx_morph_test: all passed\n");
	return 0;
}
