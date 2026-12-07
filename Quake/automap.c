/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "automap.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A face facing up more steeply than this is a floor: the same slope a
 * player can stand on. One facing down more than CEILING is a ceiling. */
#define AUTOMAP_FLOOR	0.7f
#define AUTOMAP_CEILING -0.3f
/* How far behind a wall and how far above or below it its kind is asked. */
#define AUTOMAP_BEHIND 0.5f
#define AUTOMAP_OVER   1.0f

static int Automap_Grow (void **array, int *max, int need, size_t size)
{
	if (need <= *max)
		return 1;
	int next = *max ? *max * 2 : 256;
	while (next < need)
		next *= 2;
	void *grown = realloc (*array, (size_t)next * size);
	if (!grown)
		return 0;
	*array = grown;
	*max = next;
	return 1;
}

static int Automap_AddArea (automap_t *map, const float (*corners)[3], int count, float zmin, float zmax, int face)
{
	if (!Automap_Grow ((void **)&map->areas, &map->max_areas, map->num_areas + 1, sizeof (*map->areas)) ||
		!Automap_Grow ((void **)&map->points, &map->max_points, map->num_points + count, sizeof (*map->points)))
		return 0;
	automap_area_t *area = &map->areas[map->num_areas++];
	area->first = map->num_points;
	area->count = count;
	area->zmin = zmin;
	area->zmax = zmax;
	area->face = face;
	area->mins[0] = area->maxs[0] = corners[0][0];
	area->mins[1] = area->maxs[1] = corners[0][1];
	for (int i = 0; i < count; ++i)
	{
		for (int k = 0; k < 3; ++k)
			map->points[map->num_points][k] = corners[i][k];
		++map->num_points;
		for (int k = 0; k < 2; ++k)
		{
			area->mins[k] = fminf (area->mins[k], corners[i][k]);
			area->maxs[k] = fmaxf (area->maxs[k], corners[i][k]);
		}
	}
	return 1;
}

int Automap_AddFace (automap_t *map, const float (*corners)[3], int count, const float normal[3], int face, automap_solid_t solid, void *user)
{
	if (count < 3)
		return 1;
	int low = 0, high = 0;
	for (int i = 1; i < count; ++i)
	{
		if (corners[i][2] < corners[low][2])
			low = i;
		if (corners[i][2] > corners[high][2])
			high = i;
	}
	const float zmin = corners[low][2], zmax = corners[high][2];
	if (normal[2] > AUTOMAP_FLOOR)
		return Automap_AddArea (map, corners, count, zmin, zmax, face);
	if (normal[2] < AUTOMAP_CEILING)
		return 1;

	/* A wall seen from above is a line: across the face, where its bottom
	 * edge is. out is the way it faces, along the line. */
	const float flat = sqrtf (normal[0] * normal[0] + normal[1] * normal[1]);
	if (flat < 1e-4f)
		return 1;
	const float out[2] = {normal[0] / flat, normal[1] / flat}, along[2] = {-out[1], out[0]};
	float first = INFINITY, last = -INFINITY;
	for (int i = 0; i < count; ++i)
	{
		const float t = corners[i][0] * along[0] + corners[i][1] * along[1];
		first = fminf (first, t);
		last = fmaxf (last, t);
	}
	if (last - first < 0.5f)
		return 1;
	const float bottom = corners[low][0] * out[0] + corners[low][1] * out[1];
	const float top = corners[high][0] * out[0] + corners[high][1] * out[1];

	automap_kind_t kind = AUTOMAP_SOLID;
	if (solid)
	{
		int open_above = 0, open_below = 0;
		for (int s = 1; s <= 3; ++s)
		{
			const float t = first + (last - first) * (float)s / 4.0f;
			const float above[3] = {
				(top - AUTOMAP_BEHIND) * out[0] + t * along[0], (top - AUTOMAP_BEHIND) * out[1] + t * along[1], zmax + AUTOMAP_OVER};
			const float below[3] = {
				(bottom - AUTOMAP_BEHIND) * out[0] + t * along[0], (bottom - AUTOMAP_BEHIND) * out[1] + t * along[1], zmin - AUTOMAP_OVER};
			open_above |= !solid (user, above);
			open_below |= !solid (user, below);
		}
		if (open_above && zmax - zmin <= AUTOMAP_STEP_HEIGHT)
			kind = AUTOMAP_STAIR; /* until Automap_FindStairs finds it alone */
		else if (open_above)
			kind = AUTOMAP_DROP;
		else if (open_below)
			kind = AUTOMAP_LINTEL;
	}

	if (!Automap_Grow ((void **)&map->lines, &map->max_lines, map->num_lines + 1, sizeof (*map->lines)))
		return 0;
	automap_line_t *line = &map->lines[map->num_lines++];
	line->a[0] = bottom * out[0] + first * along[0];
	line->a[1] = bottom * out[1] + first * along[1];
	line->b[0] = bottom * out[0] + last * along[0];
	line->b[1] = bottom * out[1] + last * along[1];
	line->zmin = zmin;
	line->zmax = zmax;
	line->kind = kind;
	line->face = face;
	return 1;
}

/* Whether step j is the step above or below step i: facing the same way, a
 * tread's depth in front or behind, side by side with it, and its top
 * where i's bottom is or the other way round. */
static int Automap_NextStep (const automap_line_t *i, const automap_line_t *j)
{
	float along[2] = {i->b[0] - i->a[0], i->b[1] - i->a[1]}, other[2] = {j->b[0] - j->a[0], j->b[1] - j->a[1]};
	const float length = sqrtf (along[0] * along[0] + along[1] * along[1]), other_length = sqrtf (other[0] * other[0] + other[1] * other[1]);
	if (length < 1e-4f || other_length < 1e-4f)
		return 0;
	along[0] /= length;
	along[1] /= length;
	if ((along[0] * other[0] + along[1] * other[1]) / other_length < 0.95f)
		return 0;
	const float out[2] = {along[1], -along[0]};
	const float apart = (j->a[0] - i->a[0]) * out[0] + (j->a[1] - i->a[1]) * out[1];
	if (fabsf (apart) < 2.0f || fabsf (apart) > 80.0f)
		return 0;
	if (fabsf (j->zmin - i->zmax) > 2.0f && fabsf (j->zmax - i->zmin) > 2.0f)
		return 0;
	float from = (j->a[0] - i->a[0]) * along[0] + (j->a[1] - i->a[1]) * along[1];
	float to = (j->b[0] - i->a[0]) * along[0] + (j->b[1] - i->a[1]) * along[1];
	if (from > to)
	{
		const float swap = from;
		from = to;
		to = swap;
	}
	return fminf (to, length) - fmaxf (from, 0.0f) > 1.0f;
}

void Automap_FindStairs (automap_t *map)
{
	int *steps = malloc ((size_t)(map->num_lines ? map->num_lines : 1) * sizeof (*steps)), count = 0;
	char *paired = calloc ((size_t)(map->num_lines ? map->num_lines : 1), 1);
	if (!steps || !paired)
	{
		/* No room to look: every step is drawn as a drop. */
		for (int i = 0; i < map->num_lines; ++i)
			if (map->lines[i].kind == AUTOMAP_STAIR)
				map->lines[i].kind = AUTOMAP_DROP;
		free (steps);
		free (paired);
		return;
	}
	for (int i = 0; i < map->num_lines; ++i)
		if (map->lines[i].kind == AUTOMAP_STAIR)
			steps[count++] = i;
	for (int i = 0; i < count; ++i)
		for (int j = i + 1; j < count; ++j)
			if (Automap_NextStep (&map->lines[steps[i]], &map->lines[steps[j]]))
				paired[steps[i]] = paired[steps[j]] = 1;
	for (int i = 0; i < count; ++i)
		if (!paired[steps[i]])
			map->lines[steps[i]].kind = AUTOMAP_DROP;
	free (steps);
	free (paired);
}

void Automap_Free (automap_t *map)
{
	free (map->lines);
	free (map->areas);
	free (map->points);
	memset (map, 0, sizeof (*map));
}
