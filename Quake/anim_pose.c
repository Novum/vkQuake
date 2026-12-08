/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver animation poses. See anim_pose.h. */
#include "anim_pose.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void AnimXform_Identity (animxform_t *x)
{
	x->rotation[0] = x->rotation[1] = x->rotation[2] = 0.0f;
	x->rotation[3] = 1.0f;
	x->position[0] = x->position[1] = x->position[2] = 0.0f;
	x->scale = 1.0f;
}

/* a then b: the turn b, made in a's frame */
static void QuatMul (const float a[4], const float b[4], float out[4])
{
	const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	out[0] = x;
	out[1] = y;
	out[2] = z;
	out[3] = w;
}

static void QuatRotate (const float q[4], const float v[3], float out[3])
{
	/* t = 2 q.xyz x v; v' = v + w t + q.xyz x t */
	const float tx = 2.0f * (q[1] * v[2] - q[2] * v[1]);
	const float ty = 2.0f * (q[2] * v[0] - q[0] * v[2]);
	const float tz = 2.0f * (q[0] * v[1] - q[1] * v[0]);
	const float x = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
	const float y = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
	const float z = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
	out[0] = x;
	out[1] = y;
	out[2] = z;
}

static void QuatNormalize (float q[4])
{
	const float length = sqrtf (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (!(length > 1e-12f))
	{
		q[0] = q[1] = q[2] = 0.0f;
		q[3] = 1.0f;
		return;
	}
	for (int k = 0; k < 4; ++k)
		q[k] /= length;
}

void AnimXform_Concat (const animxform_t *parent, const animxform_t *local, animxform_t *out)
{
	float place[3] = {local->position[0] * parent->scale, local->position[1] * parent->scale, local->position[2] * parent->scale};
	float turn[4];
	QuatRotate (parent->rotation, place, place);
	QuatMul (parent->rotation, local->rotation, turn);
	out->position[0] = parent->position[0] + place[0];
	out->position[1] = parent->position[1] + place[1];
	out->position[2] = parent->position[2] + place[2];
	memcpy (out->rotation, turn, sizeof (turn));
	out->scale = parent->scale * local->scale;
}

void AnimXform_Relative (const animxform_t *parent, const animxform_t *joint, animxform_t *local)
{
	const float back[4] = {-parent->rotation[0], -parent->rotation[1], -parent->rotation[2], parent->rotation[3]};
	const float inverse_scale = parent->scale != 0.0f ? 1.0f / parent->scale : 1.0f;
	float		place[3] = {joint->position[0] - parent->position[0], joint->position[1] - parent->position[1], joint->position[2] - parent->position[2]};
	float		turn[4];
	QuatRotate (back, place, place);
	QuatMul (back, joint->rotation, turn);
	QuatNormalize (turn);
	local->position[0] = place[0] * inverse_scale;
	local->position[1] = place[1] * inverse_scale;
	local->position[2] = place[2] * inverse_scale;
	memcpy (local->rotation, turn, sizeof (turn));
	local->scale = joint->scale * inverse_scale;
}

void AnimXform_ToMatrix (const animxform_t *x, float out[12])
{
	const float *q = x->rotation, s = x->scale;
	const float	 xx = q[0] * q[0], yy = q[1] * q[1], zz = q[2] * q[2];
	const float	 xy = q[0] * q[1], xz = q[0] * q[2], yz = q[1] * q[2];
	const float	 wx = q[3] * q[0], wy = q[3] * q[1], wz = q[3] * q[2];
	out[0] = s * (1.0f - 2.0f * (yy + zz));
	out[1] = s * 2.0f * (xy - wz);
	out[2] = s * 2.0f * (xz + wy);
	out[3] = x->position[0];
	out[4] = s * 2.0f * (xy + wz);
	out[5] = s * (1.0f - 2.0f * (xx + zz));
	out[6] = s * 2.0f * (yz - wx);
	out[7] = x->position[1];
	out[8] = s * 2.0f * (xz - wy);
	out[9] = s * 2.0f * (yz + wx);
	out[10] = s * (1.0f - 2.0f * (xx + yy));
	out[11] = x->position[2];
}

void AnimQuat_Blend (const float a[4], const float b[4], float w, float out[4])
{
	float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
	float sign = dot < 0.0f ? -1.0f : 1.0f;
	dot *= sign;
	float ka = 1.0f - w, kb = w * sign;
	/* slerp where the two are far apart; between frames and close turns a straight line, made unit, is as good */
	if (dot < 0.95f)
	{
		const float angle = acosf (dot > 1.0f ? 1.0f : dot), s = sinf (angle);
		if (s > 1e-6f)
		{
			ka = sinf ((1.0f - w) * angle) / s;
			kb = sinf (w * angle) / s * sign;
		}
	}
	for (int k = 0; k < 4; ++k)
		out[k] = a[k] * ka + b[k] * kb;
	QuatNormalize (out);
}

void AnimPose_Blend (animxform_t *out, const animxform_t *a, const animxform_t *b, int numjoints, float weight, const float *mask)
{
	for (int j = 0; j < numjoints; ++j)
	{
		const float w = mask ? weight * mask[j] : weight;
		if (w <= 0.0f)
		{
			if (out != a) out[j] = a[j];
			continue;
		}
		if (w >= 1.0f)
		{
			if (out != b) out[j] = b[j];
			continue;
		}
		animxform_t x;
		AnimQuat_Blend (a[j].rotation, b[j].rotation, w, x.rotation);
		for (int k = 0; k < 3; ++k)
			x.position[k] = a[j].position[k] + (b[j].position[k] - a[j].position[k]) * w;
		x.scale = a[j].scale + (b[j].scale - a[j].scale) * w;
		out[j] = x;
	}
}

void AnimPose_MakeAdditive (animxform_t *out, const animxform_t *pose, const animxform_t *reference, int numjoints)
{
	for (int j = 0; j < numjoints; ++j)
	{
		const float back[4] = {-reference[j].rotation[0], -reference[j].rotation[1], -reference[j].rotation[2], reference[j].rotation[3]};
		animxform_t d;
		QuatMul (back, pose[j].rotation, d.rotation);
		QuatNormalize (d.rotation);
		for (int k = 0; k < 3; ++k)
			d.position[k] = pose[j].position[k] - reference[j].position[k];
		d.scale = reference[j].scale != 0.0f ? pose[j].scale / reference[j].scale : 1.0f;
		out[j] = d;
	}
}

void AnimPose_Add (animxform_t *out, const animxform_t *base, const animxform_t *additive, int numjoints, float weight, const float *mask)
{
	static const float none[4] = {0, 0, 0, 1};
	for (int j = 0; j < numjoints; ++j)
	{
		const float w = mask ? weight * mask[j] : weight;
		if (w <= 0.0f)
		{
			if (out != base) out[j] = base[j];
			continue;
		}
		animxform_t x;
		float		turn[4];
		AnimQuat_Blend (none, additive[j].rotation, w, turn);
		QuatMul (base[j].rotation, turn, x.rotation);
		QuatNormalize (x.rotation);
		for (int k = 0; k < 3; ++k)
			x.position[k] = base[j].position[k] + additive[j].position[k] * w;
		x.scale = base[j].scale * (1.0f + (additive[j].scale - 1.0f) * w);
		out[j] = x;
	}
}

void AnimPose_ToModel (const animxform_t *local, const int *parents, int numjoints, float *matrices)
{
	/* each joint in the model, kept as a transform while its children are made: few joints, so on the stack */
	animxform_t	 stack[256];
	animxform_t *model = numjoints <= 256 ? stack : (animxform_t *)malloc (sizeof (animxform_t) * (size_t)numjoints);
	if (!model) return;
	for (int j = 0; j < numjoints; ++j)
	{
		const int p = parents[j];
		if (p >= 0 && p < j)
			AnimXform_Concat (&model[p], &local[j], &model[j]);
		else
			model[j] = local[j];
		AnimXform_ToMatrix (&model[j], matrices + (size_t)j * 12);
	}
	if (model != stack) free (model);
}

void AnimPose_FromModel (const animxform_t *model, const int *parents, int numjoints, animxform_t *local)
{
	for (int j = 0; j < numjoints; ++j)
	{
		const int p = parents[j];
		if (p >= 0 && p < j)
			AnimXform_Relative (&model[p], &model[j], &local[j]);
		else
		{
			local[j] = model[j];
			QuatNormalize (local[j].rotation);
		}
	}
}

int AnimPose_BindNames (const char *names, size_t stride, int numjoints, const char *names_of, size_t stride_of, int count, int *index_for)
{
	int found = 0;
	for (int j = 0; j < numjoints; ++j)
	{
		index_for[j] = -1;
		for (int i = 0; i < count; ++i)
			if (!strcmp (names + (size_t)j * stride, names_of + (size_t)i * stride_of))
			{
				index_for[j] = i;
				++found;
				break;
			}
	}
	return found;
}

int AnimMask_Build (float *mask, const char *names, size_t stride, const int *parents, int numjoints, const char *spec, char *error, size_t error_size)
{
	const char *s = spec ? spec : "";
	while (*s && (isspace ((unsigned char)*s) || *s == ',')) ++s;
	float rest = 0.0f;
	if (*s == '*')
	{
		rest = 1.0f;
		++s;
	}
	for (int j = 0; j < numjoints; ++j)
		mask[j] = rest;
	for (;;)
	{
		while (*s && (isspace ((unsigned char)*s) || *s == ',')) ++s;
		if (!*s) break;
		char name[64];
		int	 n = 0;
		while (*s && !isspace ((unsigned char)*s) && *s != ',' && *s != '+' && *s != '=')
		{
			if (n < (int)sizeof (name) - 1) name[n++] = *s;
			++s;
		}
		name[n] = 0;
		int children = 0;
		if (*s == '+')
		{
			children = 1;
			++s;
		}
		float weight = 1.0f;
		if (*s == '=')
		{
			char *end;
			weight = strtof (s + 1, &end);
			if (end == s + 1 || !isfinite (weight))
			{
				snprintf (error, error_size, "a weight after %s that is not a number", name);
				return 0;
			}
			weight = weight < 0.0f ? 0.0f : weight > 1.0f ? 1.0f : weight;
			s = end;
		}
		int joint = -1;
		for (int j = 0; j < numjoints; ++j)
			if (!strcmp (names + (size_t)j * stride, name))
			{
				joint = j;
				break;
			}
		if (joint < 0)
		{
			snprintf (error, error_size, "no joint called %s", name);
			return 0;
		}
		mask[joint] = weight;
		if (children)
		{
			/* parents come before children: a joint is under the named one if its parent is */
			unsigned char under[1024] = {0};
			if (numjoints > 1024)
			{
				snprintf (error, error_size, "too many joints for a mask");
				return 0;
			}
			under[joint] = 1;
			for (int j = joint + 1; j < numjoints; ++j)
				if (parents[j] >= 0 && under[parents[j]])
				{
					under[j] = 1;
					mask[j] = weight;
				}
		}
	}
	return 1;
}
