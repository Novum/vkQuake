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
	line->top_first = line->bottom_first = -1;
	line->top_count = line->bottom_count = 0;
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

/* A wall's plane: the way it faces, rounded so that the pieces of one plane
 * agree, and how far along that way it is. */
typedef struct
{
	int	  line;
	long  nx, ny;
	float offset;
} automap_plane_t;

static int Automap_PlaneOrder (const void *x, const void *y)
{
	const automap_plane_t *a = x, *b = y;
	if (a->nx != b->nx)
		return a->nx < b->nx ? -1 : 1;
	if (a->ny != b->ny)
		return a->ny < b->ny ? -1 : 1;
	return (a->offset > b->offset) - (a->offset < b->offset);
}

static int Automap_SpanOrder (const void *x, const void *y)
{
	const float *a = x, *b = y;
	return (a[0] > b[0]) - (a[0] < b[0]);
}

/* Two pieces of a wall meet at an edge when one's top is the other's bottom. */
#define AUTOMAP_MEET  0.5f
#define AUTOMAP_PLANE 0.25f

/* Adds the parts of [0, 1] that the covered spans leave, gaps smaller than
 * gap ignored, as the line's top or bottom spans. */
static int Automap_Uncovered (automap_t *map, float (*covered)[2], int count, float gap, int *first, int *added)
{
	qsort (covered, (size_t)count, sizeof (*covered), Automap_SpanOrder);
	*first = map->num_spans;
	*added = 0;
	float cursor = 0.0f;
	for (int i = 0; i <= count; ++i)
	{
		const float start = i < count ? covered[i][0] : 1.0f;
		if (start > cursor + gap)
		{
			if (!Automap_Grow ((void **)&map->spans, &map->max_spans, map->num_spans + 1, sizeof (*map->spans)))
				return 0;
			map->spans[map->num_spans][0] = cursor;
			map->spans[map->num_spans][1] = start;
			++map->num_spans;
			++*added;
		}
		if (i < count)
			cursor = fmaxf (cursor, covered[i][1]);
	}
	return 1;
}

int Automap_FindEdges (automap_t *map)
{
	automap_plane_t *planes = malloc ((size_t)(map->num_lines ? map->num_lines : 1) * sizeof (*planes));
	float (*covered)[2] = NULL;
	int max_covered = 0, ok = planes != NULL;
	map->num_spans = 0;
	for (int i = 0; ok && i < map->num_lines; ++i)
	{
		const automap_line_t *line = &map->lines[i];
		const float			  along[2] = {line->b[0] - line->a[0], line->b[1] - line->a[1]};
		const float			  length = fmaxf (sqrtf (along[0] * along[0] + along[1] * along[1]), 1e-6f);
		const float			  out[2] = {along[1] / length, -along[0] / length};
		planes[i].line = i;
		planes[i].nx = lroundf (out[0] * 4096.0f);
		planes[i].ny = lroundf (out[1] * 4096.0f);
		planes[i].offset = line->a[0] * out[0] + line->a[1] * out[1];
	}
	if (ok)
		qsort (planes, (size_t)map->num_lines, sizeof (*planes), Automap_PlaneOrder);
	for (int p = 0; ok && p < map->num_lines; ++p)
	{
		automap_line_t *line = &map->lines[planes[p].line];
		const float		along[2] = {line->b[0] - line->a[0], line->b[1] - line->a[1]};
		const float		length2 = along[0] * along[0] + along[1] * along[1];
		if (length2 < 1e-6f)
			continue;
		/* The pieces of the same plane are beside this one in the order. */
		int from = p, to = p;
		while (from > 0 && planes[from - 1].nx == planes[p].nx && planes[from - 1].ny == planes[p].ny &&
			   planes[p].offset - planes[from - 1].offset <= AUTOMAP_PLANE)
			--from;
		while (to + 1 < map->num_lines && planes[to + 1].nx == planes[p].nx && planes[to + 1].ny == planes[p].ny &&
			   planes[to + 1].offset - planes[p].offset <= AUTOMAP_PLANE)
			++to;
		for (int edge = 0; ok && edge < 2; ++edge)
		{
			const float at = edge ? line->zmin : line->zmax;
			int			count = 0;
			for (int q = from; q <= to; ++q)
			{
				const automap_line_t *other = &map->lines[planes[q].line];
				if (q == p || fabsf ((edge ? other->zmax : other->zmin) - at) > AUTOMAP_MEET)
					continue;
				float t[2] = {
					((other->a[0] - line->a[0]) * along[0] + (other->a[1] - line->a[1]) * along[1]) / length2,
					((other->b[0] - line->a[0]) * along[0] + (other->b[1] - line->a[1]) * along[1]) / length2};
				if (t[0] > t[1])
				{
					const float swap = t[0];
					t[0] = t[1];
					t[1] = swap;
				}
				if (t[1] <= 0.0f || t[0] >= 1.0f)
					continue;
				if (!Automap_Grow ((void **)&covered, &max_covered, count + 1, sizeof (*covered)))
				{
					ok = 0;
					break;
				}
				covered[count][0] = fmaxf (t[0], 0.0f);
				covered[count][1] = fminf (t[1], 1.0f);
				++count;
			}
			if (ok)
				ok = edge ? Automap_Uncovered (map, covered, count, AUTOMAP_MEET / sqrtf (length2), &line->bottom_first, &line->bottom_count)
						  : Automap_Uncovered (map, covered, count, AUTOMAP_MEET / sqrtf (length2), &line->top_first, &line->top_count);
		}
	}
	if (!ok)
	{
		for (int i = 0; i < map->num_lines; ++i)
			map->lines[i].top_first = map->lines[i].bottom_first = -1;
		map->num_spans = 0;
	}
	free (planes);
	free (covered);
	return ok;
}

void Automap_Free (automap_t *map)
{
	free (map->lines);
	free (map->areas);
	free (map->points);
	free (map->spans);
	memset (map, 0, sizeof (*map));
}

/* One side of one triangle, by its ends rounded to a sixteenth of a unit,
 * the lesser end first, so that the two triangles a side is shared by give
 * the same key. */
typedef struct
{
	long long key[6];
	int		  face, corner;
} automap_side_t;

static int Automap_SideOrder (const void *x, const void *y)
{
	const automap_side_t *a = x, *b = y;
	for (int k = 0; k < 6; ++k)
		if (a->key[k] != b->key[k])
			return a->key[k] < b->key[k] ? -1 : 1;
	return a->face - b->face;
}

static int Automap_EndOrder (const long long *a, const long long *b)
{
	for (int k = 0; k < 3; ++k)
		if (a[k] != b[k])
			return a[k] < b[k] ? -1 : 1;
	return 0;
}

int Automap_MeshEdges (automap_mesh_t *mesh, const float (*triangles)[3][3], int count)
{
	memset (mesh, 0, sizeof (*mesh));
	if (count <= 0)
		return 1;
	automap_side_t *sides = malloc ((size_t)count * 3 * sizeof (*sides));
	mesh->normals = malloc ((size_t)count * sizeof (*mesh->normals));
	mesh->edges = malloc ((size_t)count * 3 * sizeof (*mesh->edges));
	if (!sides || !mesh->normals || !mesh->edges)
	{
		free (sides);
		Automap_FreeMesh (mesh);
		return 0;
	}
	mesh->num_faces = count;
	int num_sides = 0;
	for (int t = 0; t < count; ++t)
	{
		const float(*p)[3] = triangles[t];
		const float e1[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
		const float e2[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
		float		n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
		const float length = sqrtf (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		for (int k = 0; k < 3; ++k)
			mesh->normals[t][k] = length > 0 ? n[k] / length : 0;
		if (!(length > 0))
			continue; /* a triangle with no area has no sides to draw */
		for (int c = 0; c < 3; ++c)
		{
			long long ends[2][3];
			for (int k = 0; k < 3; ++k)
			{
				ends[0][k] = llroundf (p[c][k] * 16.0f);
				ends[1][k] = llroundf (p[(c + 1) % 3][k] * 16.0f);
			}
			const int order = Automap_EndOrder (ends[0], ends[1]);
			if (!order)
				continue;
			automap_side_t *side = &sides[num_sides++];
			memcpy (side->key, ends[order < 0 ? 0 : 1], sizeof (ends[0]));
			memcpy (side->key + 3, ends[order < 0 ? 1 : 0], sizeof (ends[0]));
			side->face = t;
			side->corner = c;
		}
	}
	qsort (sides, (size_t)num_sides, sizeof (*sides), Automap_SideOrder);
	const float crease = cosf (AUTOMAP_CREASE * 3.14159265f / 180.0f);
	for (int i = 0; i < num_sides;)
	{
		int j = i + 1;
		while (j < num_sides && !memcmp (sides[j].key, sides[i].key, sizeof (sides[i].key)))
			++j;
		automap_edge_t *edge = &mesh->edges[mesh->num_edges++];
		const float(*p)[3] = triangles[sides[i].face];
		memcpy (edge->a, p[sides[i].corner], sizeof (edge->a));
		memcpy (edge->b, p[(sides[i].corner + 1) % 3], sizeof (edge->b));
		edge->faces[0] = sides[i].face;
		edge->faces[1] = j - i == 2 ? sides[i + 1].face : -1;
		if (j - i != 2)
			edge->sharp = 1;
		else
		{
			const float *n0 = mesh->normals[edge->faces[0]], *n1 = mesh->normals[edge->faces[1]];
			edge->sharp = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2] < crease;
		}
		i = j;
	}
	free (sides);
	return 1;
}

void Automap_FreeMesh (automap_mesh_t *mesh)
{
	free (mesh->edges);
	free (mesh->normals);
	memset (mesh, 0, sizeof (*mesh));
}
