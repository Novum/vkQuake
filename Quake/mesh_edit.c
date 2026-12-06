/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A model's shape as something that can be changed. See mesh_edit.h. */
#include "mesh_edit.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool Fail (char *error, size_t size, const char *format, ...)
{
	if (error && size)
	{
		va_list arguments;
		va_start (arguments, format);
		vsnprintf (error, size, format, arguments);
		va_end (arguments);
	}
	return false;
}

/* A name kept in the room there is for it, cut short if it is longer. */
static void Keep (char *to, size_t size, const char *from)
{
	size_t length = strlen (from);
	if (length >= size) length = size - 1;
	memcpy (to, from, length);
	to[length] = 0;
}

/* ---- turning ---- */

/* A vector turned as a joint is turned, or back again. */
static void Turned (const float q[4], const float v[3], bool back, float out[3])
{
	const float x = back ? -q[0] : q[0], y = back ? -q[1] : q[1], z = back ? -q[2] : q[2], w = q[3];
	/* v + 2w(q x v) + 2 q x (q x v) */
	const float cx = y * v[2] - z * v[1], cy = z * v[0] - x * v[2], cz = x * v[1] - y * v[0];
	const float dx = y * cz - z * cy, dy = z * cx - x * cz, dz = x * cy - y * cx;
	out[0] = v[0] + 2 * (w * cx + dx);
	out[1] = v[1] + 2 * (w * cy + dy);
	out[2] = v[2] + 2 * (w * cz + dz);
}

/* MD5 keeps three parts of a turn and takes the fourth to be the negative root of what is left. */
static void WholeTurn (float q[4])
{
	const float rest = 1 - q[0] * q[0] - q[1] * q[1] - q[2] * q[2];
	q[3] = rest > 0 ? -sqrtf (rest) : 0;
}

/* ---- memory ---- */

void Mesh_Init (mesh_t *mesh)
{
	memset (mesh, 0, sizeof (*mesh));
}

void Mesh_Free (mesh_t *mesh)
{
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		free (mesh->surfaces[i].points);
		free (mesh->surfaces[i].triangles);
	}
	free (mesh->surfaces);
	free (mesh->joints);
	Mesh_Init (mesh);
}

bool Mesh_New (mesh_t *mesh)
{
	Mesh_Init (mesh);
	mesh->joints = calloc (1, sizeof (*mesh->joints));
	if (!mesh->joints) return false;
	mesh->joint_count = 1;
	snprintf (mesh->joints[0].name, MESH_NAME, "origin");
	mesh->joints[0].parent = -1;
	mesh->joints[0].turn[3] = -1;
	return true;
}

bool Mesh_Copy (mesh_t *to, const mesh_t *from)
{
	Mesh_Init (to);
	to->joints = malloc ((size_t)(from->joint_count ? from->joint_count : 1) * sizeof (*to->joints));
	to->surfaces = calloc ((size_t)(from->surface_count ? from->surface_count : 1), sizeof (*to->surfaces));
	if (!to->joints || !to->surfaces)
	{
		Mesh_Free (to);
		return false;
	}
	memcpy (to->joints, from->joints, (size_t)from->joint_count * sizeof (*to->joints));
	to->joint_count = from->joint_count;
	for (int i = 0; i < from->surface_count; ++i)
	{
		const mesh_surface_t *source = &from->surfaces[i];
		mesh_surface_t		 *surface = &to->surfaces[i];
		*surface = *source;
		surface->point_room = source->point_count ? source->point_count : 1;
		surface->triangle_room = source->triangle_count ? source->triangle_count : 1;
		surface->points = malloc ((size_t)surface->point_room * sizeof (*surface->points));
		surface->triangles = malloc ((size_t)surface->triangle_room * sizeof (*surface->triangles));
		to->surface_count = i + 1;
		if (!surface->points || !surface->triangles)
		{
			Mesh_Free (to);
			return false;
		}
		memcpy (surface->points, source->points, (size_t)source->point_count * sizeof (*surface->points));
		memcpy (surface->triangles, source->triangles, (size_t)source->triangle_count * sizeof (*surface->triangles));
	}
	return true;
}

static bool Room (void **items, int *room, int wanted, size_t each)
{
	if (wanted <= *room) return true;
	int grown = *room ? *room : 64;
	while (grown < wanted)
		grown *= 2;
	void *moved = realloc (*items, (size_t)grown * each);
	if (!moved) return false;
	*items = moved;
	*room = grown;
	return true;
}

int Mesh_AddSurface (mesh_t *mesh, const char *shader)
{
	mesh_surface_t *grown = realloc (mesh->surfaces, (size_t)(mesh->surface_count + 1) * sizeof (*grown));
	if (!grown) return -1;
	mesh->surfaces = grown;
	memset (&grown[mesh->surface_count], 0, sizeof (*grown));
	Keep (grown[mesh->surface_count].shader, MESH_PATH, shader ? shader : "");
	return mesh->surface_count++;
}

static mesh_surface_t *Surface (mesh_t *mesh, int surface)
{
	return surface >= 0 && surface < mesh->surface_count ? &mesh->surfaces[surface] : NULL;
}

int Mesh_AddPoint (mesh_t *mesh, int surface, const float at[3], int joint)
{
	mesh_surface_t *s = Surface (mesh, surface);
	if (!s || joint < 0 || joint >= mesh->joint_count || !Room ((void **)&s->points, &s->point_room, s->point_count + 1, sizeof (*s->points))) return -1;
	mesh_point_t *point = &s->points[s->point_count];
	memset (point, 0, sizeof (*point));
	memcpy (point->at, at, sizeof (point->at));
	point->joints[0] = joint;
	point->shares[0] = 1;
	point->holds = 1;
	return s->point_count++;
}

int Mesh_AddTriangle (mesh_t *mesh, int surface, int a, int b, int c)
{
	mesh_surface_t *s = Surface (mesh, surface);
	if (!s || a < 0 || b < 0 || c < 0 || a >= s->point_count || b >= s->point_count || c >= s->point_count || a == b || b == c || a == c ||
		!Room ((void **)&s->triangles, &s->triangle_room, s->triangle_count + 1, sizeof (*s->triangles)))
		return -1;
	mesh_triangle_t *triangle = &s->triangles[s->triangle_count];
	memset (triangle, 0, sizeof (*triangle));
	triangle->points[0] = a, triangle->points[1] = b, triangle->points[2] = c;
	return s->triangle_count++;
}

/* ---- sums ---- */

int Mesh_TriangleCount (const mesh_t *mesh)
{
	int count = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
		count += mesh->surfaces[i].triangle_count;
	return count;
}

int Mesh_PointCount (const mesh_t *mesh)
{
	int count = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
		count += mesh->surfaces[i].point_count;
	return count;
}

bool Mesh_Bounds (const mesh_t *mesh, float low[3], float high[3])
{
	bool any = false;
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].point_count; ++k)
		{
			const float *at = mesh->surfaces[i].points[k].at;
			for (int a = 0; a < 3; ++a)
			{
				if (!any || at[a] < low[a]) low[a] = at[a];
				if (!any || at[a] > high[a]) high[a] = at[a];
			}
			any = true;
		}
	return any;
}

/* The way a triangle faces, as long as twice its size. The engine's models are wound so that this is outward. */
static void Facing (const mesh_surface_t *s, const mesh_triangle_t *t, float n[3])
{
	const float *a = s->points[t->points[0]].at, *b = s->points[t->points[1]].at, *c = s->points[t->points[2]].at;
	const float	 u[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]}, v[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
	n[0] = u[1] * v[2] - u[2] * v[1];
	n[1] = u[2] * v[0] - u[0] * v[2];
	n[2] = u[0] * v[1] - u[1] * v[0];
}

/* ---- what is chosen ---- */

void Mesh_ChooseNone (mesh_t *mesh)
{
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		for (int k = 0; k < mesh->surfaces[i].point_count; ++k)
			mesh->surfaces[i].points[k].chosen = false;
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
			mesh->surfaces[i].triangles[k].chosen = false;
	}
}

void Mesh_ChooseAll (mesh_t *mesh, bool triangles)
{
	Mesh_ChooseNone (mesh);
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		for (int k = 0; !triangles && k < mesh->surfaces[i].point_count; ++k)
			mesh->surfaces[i].points[k].chosen = true;
		for (int k = 0; triangles && k < mesh->surfaces[i].triangle_count; ++k)
			mesh->surfaces[i].triangles[k].chosen = true;
	}
}

/* For each point of a surface, whether it is chosen or a corner of a chosen triangle: to be freed. */
static bool *Moving (const mesh_surface_t *s)
{
	bool *moving = calloc ((size_t)(s->point_count ? s->point_count : 1), sizeof (*moving));
	if (!moving) return NULL;
	for (int k = 0; k < s->point_count; ++k)
		moving[k] = s->points[k].chosen;
	for (int k = 0; k < s->triangle_count; ++k)
		if (s->triangles[k].chosen)
			for (int c = 0; c < 3; ++c)
				moving[s->triangles[k].points[c]] = true;
	return moving;
}

int Mesh_ChosenTriangles (const mesh_t *mesh)
{
	int count = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
			count += mesh->surfaces[i].triangles[k].chosen;
	return count;
}

int Mesh_ChosenPoints (const mesh_t *mesh)
{
	int count = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
			count += moving[k];
		free (moving);
	}
	return count;
}

bool Mesh_ChosenMiddle (const mesh_t *mesh, float middle[3])
{
	double sum[3] = {0, 0, 0};
	int	   count = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
			if (moving[k])
			{
				for (int a = 0; a < 3; ++a)
					sum[a] += mesh->surfaces[i].points[k].at[a];
				++count;
			}
		free (moving);
	}
	for (int a = 0; count && a < 3; ++a)
		middle[a] = (float)(sum[a] / count);
	return count > 0;
}

/* ---- changing it ---- */

void Mesh_Move (mesh_t *mesh, const float by[3])
{
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
			if (moving[k])
				for (int a = 0; a < 3; ++a)
					mesh->surfaces[i].points[k].at[a] += by[a];
		free (moving);
	}
}

void Mesh_Scale (mesh_t *mesh, const float about[3], const float by[3])
{
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
			if (moving[k])
				for (int a = 0; a < 3; ++a)
					mesh->surfaces[i].points[k].at[a] = about[a] + (mesh->surfaces[i].points[k].at[a] - about[a]) * by[a];
		free (moving);
	}
}

void Mesh_Turn (mesh_t *mesh, const float about[3], int axis, float degrees)
{
	if (axis < 0 || axis > 2) return;
	const float turn = degrees * 3.14159265358979f / 180.0f, c = cosf (turn), s = sinf (turn);
	const int	u = (axis + 1) % 3, v = (axis + 2) % 3;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
			if (moving[k])
			{
				float	   *at = mesh->surfaces[i].points[k].at;
				const float x = at[u] - about[u], y = at[v] - about[v];
				at[u] = about[u] + x * c - y * s;
				at[v] = about[v] + x * s + y * c;
			}
		free (moving);
	}
}

void Mesh_Flip (mesh_t *mesh)
{
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
		{
			mesh_triangle_t *t = &mesh->surfaces[i].triangles[k];
			if (!t->chosen) continue;
			const int	point = t->points[1];
			const float u = t->uv[1][0], v = t->uv[1][1];
			t->points[1] = t->points[2], t->uv[1][0] = t->uv[2][0], t->uv[1][1] = t->uv[2][1];
			t->points[2] = point, t->uv[2][0] = u, t->uv[2][1] = v;
		}
}

/* Points no triangle uses go, and the triangles are told the new numbers of those that stay. */
static void DropUnused (mesh_surface_t *s)
{
	int *moved = malloc ((size_t)(s->point_count ? s->point_count : 1) * sizeof (*moved));
	if (!moved) return;
	for (int k = 0; k < s->point_count; ++k)
		moved[k] = -1;
	for (int k = 0; k < s->triangle_count; ++k)
		for (int c = 0; c < 3; ++c)
			moved[s->triangles[k].points[c]] = 0;
	int kept = 0;
	for (int k = 0; k < s->point_count; ++k)
		if (moved[k] == 0)
		{
			s->points[kept] = s->points[k];
			moved[k] = kept++;
		}
	s->point_count = kept;
	for (int k = 0; k < s->triangle_count; ++k)
		for (int c = 0; c < 3; ++c)
			s->triangles[k].points[c] = moved[s->triangles[k].points[c]];
	free (moved);
}

void Mesh_Delete (mesh_t *mesh)
{
	const bool by_triangle = Mesh_ChosenTriangles (mesh) > 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		int				kept = 0;
		for (int k = 0; k < s->triangle_count; ++k)
		{
			const mesh_triangle_t *t = &s->triangles[k];
			const bool			   goes = by_triangle ? t->chosen : s->points[t->points[0]].chosen || s->points[t->points[1]].chosen || s->points[t->points[2]].chosen;
			if (!goes) s->triangles[kept++] = *t;
		}
		const bool changed = kept != s->triangle_count;
		s->triangle_count = kept;
		if (changed || !by_triangle) DropUnused (s);
		for (int k = 0; k < s->point_count; ++k)
			s->points[k].chosen = false;
	}
}

int Mesh_Weld (mesh_t *mesh, float within)
{
	int gone = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		bool		   *moving = Moving (s);
		int			   *to = malloc ((size_t)(s->point_count ? s->point_count : 1) * sizeof (*to));
		if (!moving || !to)
		{
			free (moving);
			free (to);
			continue;
		}
		for (int k = 0; k < s->point_count; ++k)
		{
			to[k] = k;
			if (!moving[k]) continue;
			for (int j = 0; j < k; ++j)
			{
				if (!moving[j] || to[j] != j) continue;
				const float dx = s->points[k].at[0] - s->points[j].at[0], dy = s->points[k].at[1] - s->points[j].at[1], dz = s->points[k].at[2] - s->points[j].at[2];
				if (dx * dx + dy * dy + dz * dz <= within * within)
				{
					to[k] = j;
					++gone;
					break;
				}
			}
		}
		/* Triangles go to the points that are left; one that has lost a side is gone. */
		int kept = 0;
		for (int k = 0; k < s->triangle_count; ++k)
		{
			mesh_triangle_t t = s->triangles[k];
			for (int c = 0; c < 3; ++c)
				t.points[c] = to[t.points[c]];
			if (t.points[0] != t.points[1] && t.points[1] != t.points[2] && t.points[0] != t.points[2]) s->triangles[kept++] = t;
		}
		s->triangle_count = kept;
		DropUnused (s);
		free (moving);
		free (to);
	}
	return gone;
}

bool Mesh_Extrude (mesh_t *mesh, float distance)
{
	bool any = false;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		const int		points = s->point_count, triangles = s->triangle_count;
		float			out[3] = {0, 0, 0};
		int				chosen = 0;
		for (int k = 0; k < triangles; ++k)
			if (s->triangles[k].chosen)
			{
				float n[3];
				Facing (s, &s->triangles[k], n);
				out[0] += n[0], out[1] += n[1], out[2] += n[2];
				++chosen;
			}
		if (!chosen) continue;
		const float length = sqrtf (out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
		if (length > 1e-12f)
			for (int a = 0; a < 3; ++a)
				out[a] *= distance / length;
		else
			out[0] = out[1] = out[2] = 0;
		/* Each point of what is chosen has a twin that is pushed out. */
		int *twin = malloc ((size_t)points * sizeof (*twin));
		if (!twin) return false;
		for (int k = 0; k < points; ++k)
			twin[k] = -1;
		bool ok = true;
		for (int k = 0; ok && k < triangles; ++k)
			for (int c = 0; ok && s->triangles[k].chosen && c < 3; ++c)
			{
				const int point = s->triangles[k].points[c];
				if (twin[point] >= 0) continue;
				ok = Room ((void **)&s->points, &s->point_room, s->point_count + 1, sizeof (*s->points));
				if (!ok) break;
				s->points[s->point_count] = s->points[point];
				s->points[s->point_count].chosen = false;
				for (int a = 0; a < 3; ++a)
					s->points[s->point_count].at[a] += out[a];
				twin[point] = s->point_count++;
			}
		/* A side of a chosen triangle that no other chosen triangle has the other way round is on the rim: a wall
		 * goes up from it. */
		for (int k = 0; ok && k < triangles; ++k)
			for (int c = 0; ok && s->triangles[k].chosen && c < 3; ++c)
			{
				const int a = s->triangles[k].points[c], b = s->triangles[k].points[(c + 1) % 3];
				bool	  inner = false;
				for (int j = 0; !inner && j < triangles; ++j)
					for (int d = 0; s->triangles[j].chosen && d < 3; ++d)
						if (s->triangles[j].points[d] == b && s->triangles[j].points[(d + 1) % 3] == a) inner = true;
				if (inner) continue;
				ok = Room ((void **)&s->triangles, &s->triangle_room, s->triangle_count + 2, sizeof (*s->triangles));
				if (!ok) break;
				const float		*ua = s->triangles[k].uv[c], *ub = s->triangles[k].uv[(c + 1) % 3];
				mesh_triangle_t *wall = &s->triangles[s->triangle_count];
				memset (wall, 0, 2 * sizeof (*wall));
				wall[0].points[0] = b, wall[0].points[1] = twin[a], wall[0].points[2] = a;
				wall[1].points[0] = b, wall[1].points[1] = twin[b], wall[1].points[2] = twin[a];
				memcpy (wall[0].uv[0], ub, 2 * sizeof (float)), memcpy (wall[0].uv[1], ua, 2 * sizeof (float)), memcpy (wall[0].uv[2], ua, 2 * sizeof (float));
				memcpy (wall[1].uv[0], ub, 2 * sizeof (float)), memcpy (wall[1].uv[1], ub, 2 * sizeof (float)), memcpy (wall[1].uv[2], ua, 2 * sizeof (float));
				s->triangle_count += 2;
			}
		/* What was chosen is now the cap, out on the twins. */
		for (int k = 0; ok && k < triangles; ++k)
			for (int c = 0; s->triangles[k].chosen && c < 3; ++c)
				s->triangles[k].points[c] = twin[s->triangles[k].points[c]];
		free (twin);
		if (!ok) return false;
		DropUnused (s); /* a point every triangle of which was pushed out is left behind by none */
		any = true;
	}
	return any;
}

/* The picture laid on one triangle from the side it most faces. */
static void Lay (const mesh_surface_t *s, mesh_triangle_t *t, float units_across)
{
	float n[3];
	Facing (s, t, n);
	const float ax = fabsf (n[0]), ay = fabsf (n[1]), az = fabsf (n[2]);
	const int	axis = az >= ax && az >= ay ? 2 : ax >= ay ? 0 : 1;
	for (int c = 0; c < 3; ++c)
	{
		const float *at = s->points[t->points[c]].at;
		/* Looked at from the side it faces, with up the model's up; from above, with up the model's front. */
		if (axis == 2)
			t->uv[c][0] = (n[2] >= 0 ? -at[1] : at[1]) / units_across, t->uv[c][1] = -at[0] / units_across;
		else if (axis == 0)
			t->uv[c][0] = (n[0] >= 0 ? at[1] : -at[1]) / units_across, t->uv[c][1] = -at[2] / units_across;
		else
			t->uv[c][0] = (n[1] >= 0 ? -at[0] : at[0]) / units_across, t->uv[c][1] = -at[2] / units_across;
	}
}

void Mesh_ProjectUV (mesh_t *mesh, float units_across)
{
	if (!(units_across > 0)) units_across = 64;
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
			if (mesh->surfaces[i].triangles[k].chosen) Lay (&mesh->surfaces[i], &mesh->surfaces[i].triangles[k], units_across);
}

/* Whether a corner of a triangle is one the picture is moved at: every corner of a chosen triangle, or, with no
 * triangle chosen, every corner at a chosen point. */
static bool PictureCorner (const mesh_t *mesh, int surface, int triangle, int corner, bool by_points)
{
	const mesh_surface_t *s = &mesh->surfaces[surface];
	return by_points ? s->points[s->triangles[triangle].points[corner]].chosen : s->triangles[triangle].chosen;
}

void Mesh_SlidePicture (mesh_t *mesh, const float by[2])
{
	const bool by_points = Mesh_ChosenTriangles (mesh) == 0;
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
			for (int c = 0; c < 3; ++c)
				if (PictureCorner (mesh, i, k, c, by_points))
				{
					mesh->surfaces[i].triangles[k].uv[c][0] += by[0];
					mesh->surfaces[i].triangles[k].uv[c][1] += by[1];
				}
}

void Mesh_ScalePicture (mesh_t *mesh, const float by[2])
{
	const bool by_points = Mesh_ChosenTriangles (mesh) == 0;
	double	   sum[2] = {0, 0};
	int		   count = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
			for (int c = 0; c < 3; ++c)
				if (PictureCorner (mesh, i, k, c, by_points))
				{
					sum[0] += mesh->surfaces[i].triangles[k].uv[c][0], sum[1] += mesh->surfaces[i].triangles[k].uv[c][1];
					++count;
				}
	if (!count) return;
	const float middle[2] = {(float)(sum[0] / count), (float)(sum[1] / count)};
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
			for (int c = 0; c < 3; ++c)
				if (PictureCorner (mesh, i, k, c, by_points))
					for (int a = 0; a < 2; ++a)
						mesh->surfaces[i].triangles[k].uv[c][a] = middle[a] + (mesh->surfaces[i].triangles[k].uv[c][a] - middle[a]) * by[a];
}

void Mesh_Smooth (mesh_t *mesh, float amount, int times)
{
	if (!(amount > 0)) return;
	if (amount > 1) amount = 1;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		bool		   *moving = Moving (s);
		float (*sum)[3] = calloc ((size_t)(s->point_count ? s->point_count : 1), sizeof (*sum));
		int	 *count = calloc ((size_t)(s->point_count ? s->point_count : 1), sizeof (*count));
		bool *rim = calloc ((size_t)(s->point_count ? s->point_count : 1), sizeof (*rim));
		if (!moving || !sum || !count || !rim)
		{
			free (moving), free (sum), free (count), free (rim);
			continue;
		}
		/* A side no other triangle has the other way round is on the rim: its ends stay, or an open edge would shrink. */
		for (int k = 0; k < s->triangle_count; ++k)
			for (int c = 0; c < 3; ++c)
			{
				const int a = s->triangles[k].points[c], b = s->triangles[k].points[(c + 1) % 3];
				bool	  twin = false;
				for (int j = 0; j < s->triangle_count && !twin; ++j)
					for (int d = 0; d < 3; ++d)
						if (s->triangles[j].points[d] == b && s->triangles[j].points[(d + 1) % 3] == a) twin = true;
				if (!twin) rim[a] = rim[b] = true;
			}
		for (int pass = 0; pass < times; ++pass)
		{
			memset (sum, 0, (size_t)s->point_count * sizeof (*sum));
			memset (count, 0, (size_t)s->point_count * sizeof (*count));
			/* Each side is met twice, once from each triangle, so each neighbour counts twice: the middle is the same. */
			for (int k = 0; k < s->triangle_count; ++k)
				for (int c = 0; c < 3; ++c)
				{
					const int a = s->triangles[k].points[c], b = s->triangles[k].points[(c + 1) % 3];
					for (int axis = 0; axis < 3; ++axis)
						sum[a][axis] += s->points[b].at[axis], sum[b][axis] += s->points[a].at[axis];
					++count[a], ++count[b];
				}
			for (int k = 0; k < s->point_count; ++k)
				if (moving[k] && !rim[k] && count[k])
					for (int axis = 0; axis < 3; ++axis)
						s->points[k].at[axis] += (sum[k][axis] / (float)count[k] - s->points[k].at[axis]) * amount;
		}
		free (moving), free (sum), free (count), free (rim);
	}
}

void Mesh_Snap (mesh_t *mesh, float grid)
{
	if (!(grid > 0)) return;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
			if (moving[k])
				for (int a = 0; a < 3; ++a)
					mesh->surfaces[i].points[k].at[a] = roundf (mesh->surfaces[i].points[k].at[a] / grid) * grid + 0.0f;
		free (moving);
	}
}

int Mesh_Collapse (mesh_t *mesh)
{
	int gone = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		bool		   *moving = Moving (s);
		double			sum[3] = {0, 0, 0};
		int				count = 0;
		for (int k = 0; moving && k < s->point_count; ++k)
			if (moving[k])
			{
				sum[0] += s->points[k].at[0], sum[1] += s->points[k].at[1], sum[2] += s->points[k].at[2];
				++count;
			}
		for (int k = 0; moving && count > 1 && k < s->point_count; ++k)
			if (moving[k])
			{
				for (int a = 0; a < 3; ++a)
					s->points[k].at[a] = (float)(sum[a] / count);
				s->points[k].chosen = true;
			}
		free (moving);
		if (count > 1)
			for (int k = 0; k < s->triangle_count; ++k)
				s->triangles[k].chosen = false;
	}
	gone = Mesh_Weld (mesh, 1e-6f);
	return gone;
}

/* ---- joints ---- */

void Mesh_Hold (mesh_t *mesh, int joint)
{
	Mesh_HoldShare (mesh, joint, 1);
}

void Mesh_HoldShare (mesh_t *mesh, int joint, float share)
{
	if (joint < 0 || joint >= mesh->joint_count || !(share > 0)) return;
	if (share > 1) share = 1;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		bool *moving = Moving (&mesh->surfaces[i]);
		for (int k = 0; moving && k < mesh->surfaces[i].point_count; ++k)
		{
			mesh_point_t *point = &mesh->surfaces[i].points[k];
			if (!moving[k]) continue;
			/* What held it holds it for the rest; this joint, among them or added, for its share. */
			int at = -1;
			for (int h = 0; h < point->holds; ++h)
			{
				point->shares[h] *= 1 - share;
				if (point->joints[h] == joint) at = h;
			}
			if (at < 0)
			{
				if (point->holds < MESH_MOST_HOLDS)
					at = point->holds++;
				else
				{
					/* No room: the one that held it least lets go. */
					at = 0;
					for (int h = 1; h < MESH_MOST_HOLDS; ++h)
						if (point->shares[h] < point->shares[at]) at = h;
				}
				point->joints[at] = joint;
				point->shares[at] = 0;
			}
			point->shares[at] += share;
			/* Those that hold it for nothing are let go, and the shares come to one. */
			int	  kept = 0;
			float total = 0;
			for (int h = 0; h < point->holds; ++h)
				if (point->shares[h] > 1e-5f)
				{
					point->joints[kept] = point->joints[h];
					point->shares[kept] = point->shares[h];
					total += point->shares[kept++];
				}
			for (int h = kept; h < MESH_MOST_HOLDS; ++h)
				point->joints[h] = 0, point->shares[h] = 0;
			point->holds = kept;
			for (int h = 0; h < kept; ++h)
				point->shares[h] /= total;
		}
		free (moving);
	}
}

void Mesh_ChooseHeld (mesh_t *mesh, int joint, bool triangles)
{
	Mesh_ChooseNone (mesh);
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		for (int k = 0; k < s->point_count; ++k)
		{
			int most = 0;
			for (int h = 1; h < s->points[k].holds; ++h)
				if (s->points[k].shares[h] > s->points[k].shares[most]) most = h;
			s->points[k].chosen = s->points[k].holds > 0 && s->points[k].joints[most] == joint;
		}
		for (int k = 0; triangles && k < s->triangle_count; ++k)
			s->triangles[k].chosen = s->points[s->triangles[k].points[0]].chosen || s->points[s->triangles[k].points[1]].chosen || s->points[s->triangles[k].points[2]].chosen;
		for (int k = 0; triangles && k < s->point_count; ++k)
			s->points[k].chosen = false;
	}
}

int Mesh_FindJoint (const mesh_t *mesh, const char *name)
{
	for (int i = 0; name && i < mesh->joint_count; ++i)
		if (!strcmp (mesh->joints[i].name, name)) return i;
	return -1;
}

/* A name a joint can have: letters, digits and underscores, fewer than MESH_NAME, and no other joint's. */
static bool JointName (const mesh_t *mesh, const char *name, int except)
{
	const size_t length = strlen (name);
	if (!length || length >= MESH_NAME) return false;
	for (size_t i = 0; i < length; ++i)
		if (!isalnum ((unsigned char)name[i]) && name[i] != '_') return false;
	const int other = Mesh_FindJoint (mesh, name);
	return other < 0 || other == except;
}

int Mesh_AddJoint (mesh_t *mesh, const char *name, int parent, const float at[3])
{
	char made[MESH_NAME];
	if (parent < -1 || parent >= mesh->joint_count) return -1;
	if (!name)
	{
		for (int n = mesh->joint_count; n < mesh->joint_count + 1000; ++n)
		{
			snprintf (made, sizeof (made), "joint_%d", n);
			if (Mesh_FindJoint (mesh, made) < 0) break;
		}
		name = made;
	}
	if (!JointName (mesh, name, -1)) return -1;
	mesh_joint_t *grown = realloc (mesh->joints, (size_t)(mesh->joint_count + 1) * sizeof (*grown));
	if (!grown) return -1;
	mesh->joints = grown;
	mesh_joint_t *joint = &grown[mesh->joint_count];
	memset (joint, 0, sizeof (*joint));
	Keep (joint->name, MESH_NAME, name);
	joint->parent = parent;
	memcpy (joint->at, at, sizeof (joint->at));
	joint->turn[3] = -1;
	return mesh->joint_count++;
}

bool Mesh_MoveJoint (mesh_t *mesh, int joint, const float by[3], bool children)
{
	if (joint < 0 || joint >= mesh->joint_count) return false;
	/* A joint comes after the one it hangs from, so going on from it in order finds every joint below it. */
	bool *moving = calloc ((size_t)mesh->joint_count, sizeof (*moving));
	if (!moving) return false;
	moving[joint] = true;
	for (int i = joint + 1; children && i < mesh->joint_count; ++i)
		moving[i] = mesh->joints[i].parent >= 0 && moving[mesh->joints[i].parent];
	for (int i = 0; i < mesh->joint_count; ++i)
		for (int a = 0; moving[i] && a < 3; ++a)
			mesh->joints[i].at[a] += by[a];
	free (moving);
	return true;
}

bool Mesh_RemoveJoint (mesh_t *mesh, int joint)
{
	if (joint < 0 || joint >= mesh->joint_count || mesh->joint_count < 2) return false;
	const int parent = mesh->joints[joint].parent;
	if (parent < 0) return false;
	/* What it held, its parent holds; and then every number after it is one less. */
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].point_count; ++k)
		{
			mesh_point_t *point = &mesh->surfaces[i].points[k];
			int			  kept = 0;
			for (int h = 0; h < point->holds; ++h)
			{
				int held = point->joints[h] == joint ? parent : point->joints[h];
				if (held > joint) --held;
				/* The parent may hold it already: the two shares are one. */
				int same = -1;
				for (int j = 0; j < kept; ++j)
					if (point->joints[j] == held) same = j;
				if (same >= 0)
					point->shares[same] += point->shares[h];
				else
				{
					point->joints[kept] = held;
					point->shares[kept++] = point->shares[h];
				}
			}
			for (int h = kept; h < MESH_MOST_HOLDS; ++h)
				point->joints[h] = 0, point->shares[h] = 0;
			point->holds = kept;
		}
	for (int i = 0; i < mesh->joint_count; ++i)
	{
		if (mesh->joints[i].parent == joint) mesh->joints[i].parent = parent;
		if (mesh->joints[i].parent > joint) --mesh->joints[i].parent;
	}
	memmove (&mesh->joints[joint], &mesh->joints[joint + 1], (size_t)(mesh->joint_count - joint - 1) * sizeof (*mesh->joints));
	--mesh->joint_count;
	return true;
}

bool Mesh_RenameJoint (mesh_t *mesh, int joint, const char *name)
{
	if (joint < 0 || joint >= mesh->joint_count || !name || !JointName (mesh, name, joint)) return false;
	Keep (mesh->joints[joint].name, MESH_NAME, name);
	return true;
}

/* ---- making more of it ---- */

int Mesh_Duplicate (mesh_t *mesh)
{
	return Mesh_Mirror (mesh, -1);
}

/* The joint on the other side: the one whose name is the same but for ending in _r where this ends in _l, or the other way. */
static int OtherSide (const mesh_t *mesh, int joint)
{
	const char	*name = mesh->joints[joint].name;
	const size_t length = strlen (name);
	if (length < 2 || name[length - 2] != '_' || (name[length - 1] != 'l' && name[length - 1] != 'r')) return joint;
	for (int i = 0; i < mesh->joint_count; ++i)
	{
		const char *other = mesh->joints[i].name;
		if (strlen (other) == length && !strncmp (other, name, length - 1) && other[length - 1] != name[length - 1] && (other[length - 1] == 'l' || other[length - 1] == 'r')) return i;
	}
	return joint;
}

int Mesh_Mirror (mesh_t *mesh, int axis)
{
	int made = 0;
	if (axis > 2) return 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		const int		points = s->point_count, triangles = s->triangle_count;
		int			   *twin = malloc ((size_t)(points ? points : 1) * sizeof (*twin));
		if (!twin) return made;
		for (int k = 0; k < points; ++k)
			twin[k] = -1;
		bool ok = true;
		for (int k = 0; ok && k < triangles; ++k)
		{
			if (!s->triangles[k].chosen) continue;
			ok = Room ((void **)&s->triangles, &s->triangle_room, s->triangle_count + 1, sizeof (*s->triangles));
			for (int c = 0; ok && c < 3; ++c)
			{
				const int point = s->triangles[k].points[c];
				if (twin[point] >= 0) continue;
				ok = Room ((void **)&s->points, &s->point_room, s->point_count + 1, sizeof (*s->points));
				if (!ok) break;
				mesh_point_t *copy = &s->points[s->point_count];
				*copy = s->points[point];
				copy->chosen = false;
				if (axis >= 0)
				{
					copy->at[axis] = -copy->at[axis] + 0.0f;
					for (int h = 0; h < copy->holds; ++h)
						copy->joints[h] = OtherSide (mesh, copy->joints[h]);
				}
				twin[point] = s->point_count++;
			}
			if (!ok) break;
			mesh_triangle_t copy = s->triangles[k];
			for (int c = 0; c < 3; ++c)
				copy.points[c] = twin[copy.points[c]];
			if (axis >= 0)
			{
				/* Seen in a mirror it goes round the other way: turned over, it faces outward again. */
				const int	point = copy.points[1];
				const float u = copy.uv[1][0], v = copy.uv[1][1];
				copy.points[1] = copy.points[2], copy.uv[1][0] = copy.uv[2][0], copy.uv[1][1] = copy.uv[2][1];
				copy.points[2] = point, copy.uv[2][0] = u, copy.uv[2][1] = v;
			}
			s->triangles[k].chosen = false;
			s->triangles[s->triangle_count++] = copy;
			++made;
		}
		free (twin);
		if (!ok) return made;
	}
	return made;
}

int Mesh_Detach (mesh_t *mesh)
{
	int made = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		const int		points = s->point_count;
		bool		   *shared = calloc ((size_t)(points ? points : 1), sizeof (*shared));
		int			   *twin = malloc ((size_t)(points ? points : 1) * sizeof (*twin));
		if (!shared || !twin)
		{
			free (shared), free (twin);
			return made;
		}
		for (int k = 0; k < s->triangle_count; ++k)
			for (int c = 0; !s->triangles[k].chosen && c < 3; ++c)
				shared[s->triangles[k].points[c]] = true;
		for (int k = 0; k < points; ++k)
			twin[k] = -1;
		for (int k = 0; k < s->triangle_count; ++k)
			for (int c = 0; s->triangles[k].chosen && c < 3; ++c)
			{
				const int point = s->triangles[k].points[c];
				if (!shared[point]) continue;
				if (twin[point] < 0)
				{
					if (!Room ((void **)&s->points, &s->point_room, s->point_count + 1, sizeof (*s->points))) break;
					s->points[s->point_count] = s->points[point];
					s->points[s->point_count].chosen = false;
					twin[point] = s->point_count++;
					++made;
				}
				s->triangles[k].points[c] = twin[point];
			}
		free (shared), free (twin);
	}
	return made;
}

void Mesh_ChooseLinked (mesh_t *mesh, bool triangles)
{
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		bool		   *reached = Moving (s);
		if (!reached) continue;
		/* A triangle with a point that is reached is reached, and so are its other points: until nothing more is. */
		for (bool more = true; more;)
		{
			more = false;
			for (int k = 0; k < s->triangle_count; ++k)
			{
				const int *p = s->triangles[k].points;
				if ((reached[p[0]] || reached[p[1]] || reached[p[2]]) && !(reached[p[0]] && reached[p[1]] && reached[p[2]]))
				{
					reached[p[0]] = reached[p[1]] = reached[p[2]] = true;
					more = true;
				}
			}
		}
		for (int k = 0; k < s->triangle_count; ++k)
			s->triangles[k].chosen = triangles && reached[s->triangles[k].points[0]];
		for (int k = 0; k < s->point_count; ++k)
			s->points[k].chosen = !triangles && reached[k];
		free (reached);
	}
}

int Mesh_Fill (mesh_t *mesh, const float eye[3])
{
	int made = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		int				chosen[64], count = 0;
		float			middle[3] = {0, 0, 0};
		for (int k = 0; k < s->point_count && count < 64; ++k)
			if (s->points[k].chosen)
			{
				chosen[count++] = k;
				for (int a = 0; a < 3; ++a)
					middle[a] += s->points[k].at[a];
			}
		if (count < 3) continue;
		for (int a = 0; a < 3; ++a)
			middle[a] /= (float)count;
		/* They lie round their middle as seen from the eye: put in that order, they are the rim of what is made. */
		float toward[3] = {eye[0] - middle[0], eye[1] - middle[1], eye[2] - middle[2]}, across[3], upward[3];
		float length = sqrtf (toward[0] * toward[0] + toward[1] * toward[1] + toward[2] * toward[2]);
		if (length < 1e-6f) toward[0] = 0, toward[1] = 0, toward[2] = 1, length = 1;
		for (int a = 0; a < 3; ++a)
			toward[a] /= length;
		const float seed[3] = {fabsf (toward[2]) < 0.9f ? 0.0f : 1.0f, 0, fabsf (toward[2]) < 0.9f ? 1.0f : 0.0f};
		across[0] = seed[1] * toward[2] - seed[2] * toward[1], across[1] = seed[2] * toward[0] - seed[0] * toward[2], across[2] = seed[0] * toward[1] - seed[1] * toward[0];
		upward[0] = toward[1] * across[2] - toward[2] * across[1], upward[1] = toward[2] * across[0] - toward[0] * across[2], upward[2] = toward[0] * across[1] - toward[1] * across[0];
		float angle[64];
		for (int k = 0; k < count; ++k)
		{
			const float *at = s->points[chosen[k]].at;
			const float	 from[3] = {at[0] - middle[0], at[1] - middle[1], at[2] - middle[2]};
			angle[k] = atan2f (from[0] * upward[0] + from[1] * upward[1] + from[2] * upward[2], from[0] * across[0] + from[1] * across[1] + from[2] * across[2]);
		}
		for (int k = 1; k < count; ++k)
			for (int j = k; j > 0 && angle[j] < angle[j - 1]; --j)
			{
				const float a = angle[j];
				const int	c = chosen[j];
				angle[j] = angle[j - 1], chosen[j] = chosen[j - 1];
				angle[j - 1] = a, chosen[j - 1] = c;
			}
		for (int k = 1; k + 1 < count; ++k)
		{
			int made_here = Mesh_AddTriangle (mesh, i, chosen[0], chosen[k], chosen[k + 1]);
			if (made_here < 0) continue;
			s = &mesh->surfaces[i];
			float n[3];
			Facing (s, &s->triangles[made_here], n);
			if (n[0] * toward[0] + n[1] * toward[1] + n[2] * toward[2] < 0)
			{
				const int point = s->triangles[made_here].points[1];
				s->triangles[made_here].points[1] = s->triangles[made_here].points[2];
				s->triangles[made_here].points[2] = point;
			}
			Lay (s, &s->triangles[made_here], 64);
			++made;
		}
	}
	return made;
}

typedef struct
{
	int low, high, middle;
} cut_t;

/* The point at the middle of a side that is to be cut: made the first time it is asked for. -1 for a side that is not. */
static int CutMiddle (mesh_surface_t *s, cut_t *cuts, int cut_count, int a, int b)
{
	const int low = a < b ? a : b, high = a < b ? b : a;
	for (int i = 0; i < cut_count; ++i)
	{
		if (cuts[i].low != low || cuts[i].high != high) continue;
		if (cuts[i].middle >= 0) return cuts[i].middle;
		if (!Room ((void **)&s->points, &s->point_room, s->point_count + 1, sizeof (*s->points))) return -1;
		mesh_point_t *point = &s->points[s->point_count];
		const mesh_point_t one = s->points[low], other = s->points[high];
		memset (point, 0, sizeof (*point));
		for (int k = 0; k < 3; ++k)
			point->at[k] = (one.at[k] + other.at[k]) * 0.5f;
		/* Held by what holds either end, each for half as much; the least let go if there are too many. */
		float shares[MESH_MOST_HOLDS * 2];
		int	  joints[MESH_MOST_HOLDS * 2], holds = 0;
		for (int end = 0; end < 2; ++end)
		{
			const mesh_point_t *from = end ? &other : &one;
			for (int h = 0; h < from->holds; ++h)
			{
				int at = -1;
				for (int j = 0; j < holds; ++j)
					if (joints[j] == from->joints[h]) at = j;
				if (at < 0) at = holds++, joints[at] = from->joints[h], shares[at] = 0;
				shares[at] += from->shares[h] * 0.5f;
			}
		}
		while (holds > MESH_MOST_HOLDS)
		{
			int least = 0;
			for (int j = 1; j < holds; ++j)
				if (shares[j] < shares[least]) least = j;
			joints[least] = joints[holds - 1], shares[least] = shares[holds - 1];
			--holds;
		}
		float total = 0;
		for (int j = 0; j < holds; ++j)
			total += shares[j];
		for (int j = 0; j < holds; ++j)
			point->joints[j] = joints[j], point->shares[j] = total > 0 ? shares[j] / total : 0;
		point->holds = holds;
		return cuts[i].middle = s->point_count++;
	}
	return -1;
}

int Mesh_Cut (mesh_t *mesh)
{
	int cut_sides = 0;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		mesh_surface_t *s = &mesh->surfaces[i];
		const int		triangles = s->triangle_count;
		int				chosen = 0;
		for (int k = 0; k < triangles; ++k)
			chosen += s->triangles[k].chosen;
		/* With no triangle chosen, the sides whose two ends are chosen points are what is cut. */
		const bool by_points = chosen == 0;
		if (by_points)
			for (int k = 0; k < triangles; ++k)
				for (int c = 0; c < 3; ++c)
					chosen += s->points[s->triangles[k].points[c]].chosen && s->points[s->triangles[k].points[(c + 1) % 3]].chosen;
		if (!chosen) continue;
		cut_t *cuts = malloc ((size_t)chosen * 3 * sizeof (*cuts));
		if (!cuts) return cut_sides;
		int cut_count = 0;
		for (int k = 0; k < triangles; ++k)
			for (int c = 0; (by_points || s->triangles[k].chosen) && c < 3; ++c)
			{
				if (by_points && !(s->points[s->triangles[k].points[c]].chosen && s->points[s->triangles[k].points[(c + 1) % 3]].chosen)) continue;
				const int a = s->triangles[k].points[c], b = s->triangles[k].points[(c + 1) % 3], low = a < b ? a : b, high = a < b ? b : a;
				bool	  known = false;
				for (int j = 0; j < cut_count && !known; ++j)
					known = cuts[j].low == low && cuts[j].high == high;
				if (!known) cuts[cut_count++] = (cut_t){low, high, -1};
			}
		cut_sides += cut_count;
		/* Each triangle that has a cut side is made into as many as it needs. */
		for (int k = 0; k < triangles; ++k)
		{
			const mesh_triangle_t t = s->triangles[k];
			int					  middle[3], cut = 0;
			float				  uv[3][2];
			for (int c = 0; c < 3; ++c)
			{
				middle[c] = CutMiddle (s, cuts, cut_count, t.points[c], t.points[(c + 1) % 3]);
				cut += middle[c] >= 0;
				for (int a = 0; a < 2; ++a)
					uv[c][a] = (t.uv[c][a] + t.uv[(c + 1) % 3][a]) * 0.5f;
			}
			if (!cut) continue;
			/* Up to four pieces, each three corners: a corner is one of the triangle's own (0 to 2) or the middle of the side after it (3 to 5). */
			int pieces[4][3], piece_count = 0;
			if (cut == 3)
			{
				const int all[4][3] = {{0, 3, 5}, {3, 1, 4}, {5, 4, 2}, {3, 4, 5}};
				memcpy (pieces, all, sizeof (all));
				piece_count = 4;
			}
			else if (cut == 1)
			{
				const int c = middle[0] >= 0 ? 0 : middle[1] >= 0 ? 1 : 2;
				const int two[2][3] = {{c, 3 + c, (c + 2) % 3}, {3 + c, (c + 1) % 3, (c + 2) % 3}};
				memcpy (pieces, two, sizeof (two));
				piece_count = 2;
			}
			else
			{
				/* The corner between the two cut sides: the side before it and the side after it are the cut ones. */
				const int j = middle[0] >= 0 && middle[1] >= 0 ? 1 : middle[1] >= 0 && middle[2] >= 0 ? 2 : 0;
				const int before = (j + 2) % 3, after = (j + 1) % 3;
				const int three[3][3] = {{3 + before, j, 3 + j}, {before, 3 + before, 3 + j}, {before, 3 + j, after}};
				memcpy (pieces, three, sizeof (three));
				piece_count = 3;
			}
			if (!Room ((void **)&s->triangles, &s->triangle_room, s->triangle_count + piece_count, sizeof (*s->triangles))) break;
			for (int n = 0; n < piece_count; ++n)
			{
				mesh_triangle_t piece = t;
				for (int c = 0; c < 3; ++c)
				{
					const int corner = pieces[n][c];
					piece.points[c] = corner < 3 ? t.points[corner] : middle[corner - 3];
					memcpy (piece.uv[c], corner < 3 ? t.uv[corner] : uv[corner - 3], sizeof (piece.uv[c]));
				}
				/* The first piece takes the triangle's own place; the rest are added. */
				if (n == 0)
					s->triangles[k] = piece;
				else
					s->triangles[s->triangle_count++] = piece;
			}
		}
		free (cuts);
	}
	return cut_sides;
}

/* ---- things to begin with ---- */

/* A flat side of four points, facing the way its points go round as seen from in front: counter-clockwise. */
static bool Side (mesh_t *mesh, int surface, int a, int b, int c, int d)
{
	/* The engine's models face the way that has their points go round clockwise. */
	const int first = Mesh_AddTriangle (mesh, surface, a, c, b), second = Mesh_AddTriangle (mesh, surface, a, d, c);
	if (first < 0 || second < 0) return false;
	mesh->surfaces[surface].triangles[first].chosen = mesh->surfaces[surface].triangles[second].chosen = true;
	return true;
}

bool Mesh_AddBox (mesh_t *mesh, int surface, const float low[3], const float high[3])
{
	if (!Surface (mesh, surface) || !mesh->joint_count) return false;
	Mesh_ChooseNone (mesh);
	int corner[8];
	for (int i = 0; i < 8; ++i)
	{
		const float at[3] = {i & 1 ? high[0] : low[0], i & 2 ? high[1] : low[1], i & 4 ? high[2] : low[2]};
		if ((corner[i] = Mesh_AddPoint (mesh, surface, at, 0)) < 0) return false;
	}
	/* Each side with its points counter-clockwise as seen from outside. */
	const bool made = Side (mesh, surface, corner[4], corner[5], corner[7], corner[6]) && Side (mesh, surface, corner[0], corner[2], corner[3], corner[1]) &&
					  Side (mesh, surface, corner[1], corner[3], corner[7], corner[5]) && Side (mesh, surface, corner[0], corner[4], corner[6], corner[2]) &&
					  Side (mesh, surface, corner[2], corner[6], corner[7], corner[3]) && Side (mesh, surface, corner[0], corner[1], corner[5], corner[4]);
	if (made) Mesh_ProjectUV (mesh, 64);
	return made;
}

bool Mesh_AddCylinder (mesh_t *mesh, int surface, const float base[3], float radius, float height, int sides)
{
	if (!Surface (mesh, surface) || !mesh->joint_count || sides < 3 || sides > 256) return false;
	Mesh_ChooseNone (mesh);
	const float top[3] = {base[0], base[1], base[2] + height};
	const int	low = Mesh_AddPoint (mesh, surface, base, 0), high = Mesh_AddPoint (mesh, surface, top, 0);
	if (low < 0 || high < 0) return false;
	const int first = mesh->surfaces[surface].point_count;
	for (int i = 0; i < sides; ++i)
	{
		const float turn = 2 * 3.14159265358979f * (float)i / (float)sides;
		const float a[3] = {base[0] + radius * cosf (turn), base[1] + radius * sinf (turn), base[2]}, b[3] = {a[0], a[1], top[2]};
		if (Mesh_AddPoint (mesh, surface, a, 0) < 0 || Mesh_AddPoint (mesh, surface, b, 0) < 0) return false;
	}
	for (int i = 0; i < sides; ++i)
	{
		const int a = first + i * 2, b = first + ((i + 1) % sides) * 2;
		/* The wall, counter-clockwise from outside; then the top and the bottom. */
		if (!Side (mesh, surface, a, b, b + 1, a + 1)) return false;
		const int up = Mesh_AddTriangle (mesh, surface, high, b + 1, a + 1), down = Mesh_AddTriangle (mesh, surface, low, a, b);
		if (up < 0 || down < 0) return false;
		mesh->surfaces[surface].triangles[up].chosen = mesh->surfaces[surface].triangles[down].chosen = true;
	}
	Mesh_ProjectUV (mesh, 64);
	return true;
}

bool Mesh_AddPlane (mesh_t *mesh, int surface, const float middle[3], float size)
{
	if (!Surface (mesh, surface) || !mesh->joint_count || !(size > 0)) return false;
	Mesh_ChooseNone (mesh);
	int corner[4];
	for (int i = 0; i < 4; ++i)
	{
		const float at[3] = {middle[0] + (i & 1 ? size : -size) * 0.5f, middle[1] + (i & 2 ? size : -size) * 0.5f, middle[2]};
		if ((corner[i] = Mesh_AddPoint (mesh, surface, at, 0)) < 0) return false;
	}
	/* Counter-clockwise as seen from above. */
	if (!Side (mesh, surface, corner[0], corner[1], corner[3], corner[2])) return false;
	Mesh_ProjectUV (mesh, 64);
	return true;
}

bool Mesh_AddBall (mesh_t *mesh, int surface, const float middle[3], float radius, int rings, int sides)
{
	if (!Surface (mesh, surface) || !mesh->joint_count || rings < 2 || rings > 64 || sides < 3 || sides > 128 || !(radius > 0)) return false;
	Mesh_ChooseNone (mesh);
	const float pi = 3.14159265358979f, top_at[3] = {middle[0], middle[1], middle[2] + radius}, bottom_at[3] = {middle[0], middle[1], middle[2] - radius};
	const int	top = Mesh_AddPoint (mesh, surface, top_at, 0), bottom = Mesh_AddPoint (mesh, surface, bottom_at, 0);
	if (top < 0 || bottom < 0) return false;
	const int first = mesh->surfaces[surface].point_count;
	/* Rings between the two ends, from the top down. */
	for (int ring = 1; ring < rings; ++ring)
		for (int side = 0; side < sides; ++side)
		{
			const float down = pi * (float)ring / (float)rings, round = 2 * pi * (float)side / (float)sides;
			const float at[3] = {middle[0] + radius * sinf (down) * cosf (round), middle[1] + radius * sinf (down) * sinf (round), middle[2] + radius * cosf (down)};
			if (Mesh_AddPoint (mesh, surface, at, 0) < 0) return false;
		}
	for (int side = 0; side < sides; ++side)
	{
		const int next = (side + 1) % sides, last = first + (rings - 2) * sides;
		/* Counter-clockwise from outside: round the top, round the bottom, and each band between. */
		const int cap = Mesh_AddTriangle (mesh, surface, top, first + next, first + side), base = Mesh_AddTriangle (mesh, surface, bottom, last + side, last + next);
		if (cap < 0 || base < 0) return false;
		mesh->surfaces[surface].triangles[cap].chosen = mesh->surfaces[surface].triangles[base].chosen = true;
		for (int ring = 0; ring + 2 < rings; ++ring)
		{
			const int upper = first + ring * sides, lower = upper + sides;
			if (!Side (mesh, surface, lower + side, lower + next, upper + next, upper + side)) return false;
		}
	}
	Mesh_ProjectUV (mesh, 64);
	return true;
}

/* ---- finding ---- */

bool Mesh_PickTriangle (const mesh_t *mesh, const float from[3], const float direction[3], int *surface, int *triangle, float *distance)
{
	float nearest = 0;
	bool  found = false;
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		const mesh_surface_t *s = &mesh->surfaces[i];
		for (int k = 0; k < s->triangle_count; ++k)
		{
			const float *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
			const float	 e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			const float	 p[3] = {direction[1] * e2[2] - direction[2] * e2[1], direction[2] * e2[0] - direction[0] * e2[2], direction[0] * e2[1] - direction[1] * e2[0]};
			const float	 det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
			if (fabsf (det) < 1e-12f) continue;
			const float t[3] = {from[0] - a[0], from[1] - a[1], from[2] - a[2]};
			const float u = (t[0] * p[0] + t[1] * p[1] + t[2] * p[2]) / det;
			if (u < 0 || u > 1) continue;
			const float q[3] = {t[1] * e1[2] - t[2] * e1[1], t[2] * e1[0] - t[0] * e1[2], t[0] * e1[1] - t[1] * e1[0]};
			const float v = (direction[0] * q[0] + direction[1] * q[1] + direction[2] * q[2]) / det;
			if (v < 0 || u + v > 1) continue;
			const float along = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det;
			if (along <= 0 || (found && along >= nearest)) continue;
			nearest = along;
			found = true;
			if (surface) *surface = i;
			if (triangle) *triangle = k;
		}
	}
	if (found && distance) *distance = nearest;
	return found;
}

/* ---- MD5 ---- */

typedef struct
{
	const char *at;
	char		word[256];
	bool		quoted, failed;
} reader_t;

/* The next word: a name or a number, a thing in quotes, or one bracket. False at the end. */
static bool Next (reader_t *r)
{
	const char *p = r->at;
	for (;;)
	{
		while (*p && isspace ((unsigned char)*p))
			++p;
		if (p[0] == '/' && p[1] == '/')
			while (*p && *p != '\n')
				++p;
		else
			break;
	}
	r->quoted = false;
	size_t length = 0;
	if (!*p)
	{
		r->at = p;
		r->word[0] = 0;
		return false;
	}
	if (*p == '"')
	{
		for (++p; *p && *p != '"'; ++p)
			if (length < sizeof (r->word) - 1) r->word[length++] = *p;
		if (*p) ++p;
		r->quoted = true;
	}
	else if (strchr ("(){}", *p))
		r->word[length++] = *p++;
	else
		while (*p && !isspace ((unsigned char)*p) && !strchr ("(){}\"", *p))
		{
			if (length < sizeof (r->word) - 1) r->word[length++] = *p;
			++p;
		}
	r->word[length] = 0;
	r->at = p;
	return true;
}

static bool Expect (reader_t *r, const char *word)
{
	if (!Next (r) || strcmp (r->word, word)) r->failed = true;
	return !r->failed;
}
static float Number (reader_t *r)
{
	char *end;
	if (!Next (r))
	{
		r->failed = true;
		return 0;
	}
	const float value = strtof (r->word, &end);
	if (end == r->word || *end) r->failed = true;
	return value;
}
static void Three (reader_t *r, float out[3])
{
	Expect (r, "(");
	for (int i = 0; i < 3; ++i)
		out[i] = Number (r);
	Expect (r, ")");
}

typedef struct
{
	float uv[2];
	int	  first, count;
} md5_vertex_t;
typedef struct
{
	int	  joint;
	float share, at[3];
} md5_weight_t;

static uint32_t Hash (const void *data, size_t size)
{
	uint32_t			 hash = 2166136261u;
	const unsigned char *bytes = data;
	for (size_t i = 0; i < size; ++i)
		hash = (hash ^ bytes[i]) * 16777619u;
	return hash;
}

/* One mesh of an MD5, after its opening brace, into a surface. */
static bool ReadSurface (mesh_t *mesh, reader_t *r, char *error, size_t size)
{
	const int index = Mesh_AddSurface (mesh, "");
	if (index < 0) return Fail (error, size, "out of memory");
	mesh_surface_t *s = &mesh->surfaces[index];
	md5_vertex_t   *vertices = NULL;
	md5_weight_t   *weights = NULL;
	int (*corners)[3] = NULL;
	int vertex_count = 0, triangle_count = 0, weight_count = 0;
	bool ok = true;
	while (ok && Next (r) && strcmp (r->word, "}"))
	{
		if (!strcmp (r->word, "shader"))
		{
			ok = Next (r);
			Keep (s->shader, MESH_PATH, r->word);
		}
		else if (!strcmp (r->word, "numverts"))
		{
			vertex_count = (int)Number (r);
			ok = !r->failed && vertex_count >= 0 && vertex_count < 1 << 24 && !vertices;
			if (ok) vertices = calloc ((size_t)vertex_count + 1, sizeof (*vertices));
			ok = ok && vertices;
		}
		else if (!strcmp (r->word, "numtris"))
		{
			triangle_count = (int)Number (r);
			ok = !r->failed && triangle_count >= 0 && triangle_count < 1 << 24 && !corners;
			if (ok) corners = calloc ((size_t)triangle_count + 1, sizeof (*corners));
			ok = ok && corners;
		}
		else if (!strcmp (r->word, "numweights"))
		{
			weight_count = (int)Number (r);
			ok = !r->failed && weight_count >= 0 && weight_count < 1 << 26 && !weights;
			if (ok) weights = calloc ((size_t)weight_count + 1, sizeof (*weights));
			ok = ok && weights;
		}
		else if (!strcmp (r->word, "vert"))
		{
			const int i = (int)Number (r);
			ok = vertices && i >= 0 && i < vertex_count;
			if (!ok) break;
			Expect (r, "(");
			vertices[i].uv[0] = Number (r), vertices[i].uv[1] = Number (r);
			Expect (r, ")");
			vertices[i].first = (int)Number (r), vertices[i].count = (int)Number (r);
		}
		else if (!strcmp (r->word, "tri"))
		{
			const int i = (int)Number (r);
			ok = corners && i >= 0 && i < triangle_count;
			if (!ok) break;
			for (int c = 0; c < 3; ++c)
				corners[i][c] = (int)Number (r);
		}
		else if (!strcmp (r->word, "weight"))
		{
			const int i = (int)Number (r);
			ok = weights && i >= 0 && i < weight_count;
			if (!ok) break;
			weights[i].joint = (int)Number (r), weights[i].share = Number (r);
			Three (r, weights[i].at);
			ok = weights[i].joint >= 0 && weights[i].joint < mesh->joint_count;
		}
		else if (!strcmp (r->word, "numnormals"))
			Number (r); /* the normals a tool gave: a shape that is edited here makes its own */
		else if (!strcmp (r->word, "normal"))
		{
			float unused[3];
			Number (r);
			Three (r, unused);
		}
		else
			ok = false;
		ok = ok && !r->failed;
	}
	ok = ok && !strcmp (r->word, "}");
	/* Each vertex is a place, held by its weights; vertices at one place held the same way are one point. */
	int	 *point_of = ok ? malloc ((size_t)(vertex_count + 1) * sizeof (*point_of)) : NULL;
	int	  table_size = 16;
	while (table_size < vertex_count * 2)
		table_size *= 2;
	int *table = ok ? malloc ((size_t)table_size * sizeof (*table)) : NULL;
	ok = ok && point_of && table;
	for (int i = 0; ok && i < table_size; ++i)
		table[i] = -1;
	for (int i = 0; ok && i < vertex_count; ++i)
	{
		const md5_vertex_t *v = &vertices[i];
		mesh_point_t		point;
		memset (&point, 0, sizeof (point));
		if (v->first < 0 || v->count < 1 || v->first + v->count > weight_count)
		{
			ok = false;
			break;
		}
		float total = 0;
		for (int k = 0; k < v->count; ++k)
		{
			const md5_weight_t *w = &weights[v->first + k];
			float				there[3];
			Turned (mesh->joints[w->joint].turn, w->at, false, there);
			for (int a = 0; a < 3; ++a)
				point.at[a] += w->share * (mesh->joints[w->joint].at[a] + there[a]);
			/* The joints that hold it most are kept, if there are more than a point has room for. */
			int slot = point.holds;
			if (slot == MESH_MOST_HOLDS)
			{
				slot = 0;
				for (int h = 1; h < MESH_MOST_HOLDS; ++h)
					if (point.shares[h] < point.shares[slot]) slot = h;
				if (point.shares[slot] >= w->share) continue;
			}
			else
				++point.holds;
			point.joints[slot] = w->joint;
			point.shares[slot] = w->share;
		}
		for (int h = 0; h < point.holds; ++h)
			total += point.shares[h];
		for (int h = 0; total > 0 && h < point.holds; ++h)
			point.shares[h] /= total;
		uint32_t at = Hash (point.at, sizeof (point.at)) & (uint32_t)(table_size - 1);
		int		 same = -1;
		for (; table[at] >= 0; at = (at + 1) & (uint32_t)(table_size - 1))
		{
			const mesh_point_t *other = &s->points[table[at]];
			if (!memcmp (other->at, point.at, sizeof (point.at)) && other->holds == point.holds && !memcmp (other->joints, point.joints, sizeof (point.joints)) &&
				!memcmp (other->shares, point.shares, sizeof (point.shares)))
			{
				same = table[at];
				break;
			}
		}
		if (same < 0)
		{
			ok = Room ((void **)&s->points, &s->point_room, s->point_count + 1, sizeof (*s->points));
			if (!ok) break;
			s->points[s->point_count] = point;
			table[at] = same = s->point_count++;
		}
		point_of[i] = same;
	}
	for (int i = 0; ok && i < triangle_count; ++i)
	{
		int points[3];
		ok = true;
		for (int c = 0; c < 3; ++c)
		{
			if (corners[i][c] < 0 || corners[i][c] >= vertex_count)
			{
				ok = false;
				break;
			}
			points[c] = point_of[corners[i][c]];
		}
		if (!ok) break;
		/* A triangle with two corners at one place has no size: it is left out. */
		const int made = Mesh_AddTriangle (mesh, index, points[0], points[1], points[2]);
		if (made < 0) continue;
		s = &mesh->surfaces[index];
		for (int c = 0; c < 3; ++c)
			memcpy (s->triangles[made].uv[c], vertices[corners[i][c]].uv, sizeof (s->triangles[made].uv[c]));
	}
	free (vertices);
	free (weights);
	free (corners);
	free (point_of);
	free (table);
	return ok ? true : Fail (error, size, "mesh %d is not as an MD5 mesh should be", index);
}

bool Mesh_ReadMD5 (mesh_t *mesh, const char *text, char *error, size_t error_size)
{
	reader_t r = {text, "", false, false};
	Mesh_Init (mesh);
	if (!text || !Expect (&r, "MD5Version") || (int)Number (&r) != 10) return Fail (error, error_size, "not an MD5 mesh of version 10");
	int	 joints = -1;
	bool ok = true;
	while (ok && Next (&r))
	{
		if (!strcmp (r.word, "commandline"))
			ok = Next (&r);
		else if (!strcmp (r.word, "numJoints"))
		{
			joints = (int)Number (&r);
			ok = !r.failed && joints > 0 && joints < 4096;
		}
		else if (!strcmp (r.word, "numMeshes"))
			Number (&r);
		else if (!strcmp (r.word, "joints"))
		{
			ok = joints > 0 && !mesh->joints && Expect (&r, "{");
			if (ok) mesh->joints = calloc ((size_t)joints, sizeof (*mesh->joints));
			ok = ok && mesh->joints;
			for (int i = 0; ok && i < joints; ++i)
			{
				mesh_joint_t *joint = &mesh->joints[i];
				ok = Next (&r) && r.quoted;
				if (!ok) break;
				Keep (joint->name, MESH_NAME, r.word);
				joint->parent = (int)Number (&r);
				Three (&r, joint->at);
				Three (&r, joint->turn);
				WholeTurn (joint->turn);
				ok = !r.failed && joint->parent >= -1 && joint->parent < joints;
				mesh->joint_count = i + 1;
			}
			ok = ok && Expect (&r, "}");
			if (!ok) Fail (error, error_size, "the joints are not as an MD5 mesh's should be");
		}
		else if (!strcmp (r.word, "mesh"))
		{
			ok = mesh->joint_count > 0 && Expect (&r, "{");
			if (!ok)
				Fail (error, error_size, "a mesh comes before the joints");
			else
				ok = ReadSurface (mesh, &r, error, error_size);
		}
		else
			ok = Fail (error, error_size, "not understood: %s", r.word);
		if (ok && r.failed) ok = Fail (error, error_size, "it ends in the middle of something, or has a word where a number should be");
	}
	if (ok && !mesh->joint_count) ok = Fail (error, error_size, "it has no joints");
	if (!ok) Mesh_Free (mesh);
	return ok;
}

typedef struct
{
	char  *text;
	size_t used, room;
	bool   failed;
} writer_t;

/* A number in as few figures as read back the same: 7.6 and not 7.5999999. Several may be asked for in one line. */
static const char *Figures (float value)
{
	static char kept[16][24];
	static int	next;
	char	   *text = kept[next++ & 15];
	if (value == 0) value = 0; /* not -0 */
	for (int figures = 1; figures <= 9; ++figures)
	{
		snprintf (text, sizeof (kept[0]), "%.*g", figures, (double)value);
		/* And written out plainly where that is as short: 10, not 1e+01. */
		if (strtof (text, NULL) == value && (figures == 9 || !strchr (text, 'e'))) break;
	}
	return text;
}

static void Write (writer_t *w, const char *format, ...)
{
	char	line[512];
	va_list arguments;
	va_start (arguments, format);
	const int length = vsnprintf (line, sizeof (line), format, arguments);
	va_end (arguments);
	if (length < 0 || w->failed) return;
	if (w->used + (size_t)length + 1 > w->room)
	{
		size_t room = w->room ? w->room : 65536;
		while (room < w->used + (size_t)length + 1)
			room *= 2;
		char *grown = realloc (w->text, room);
		if (!grown)
		{
			w->failed = true;
			return;
		}
		w->text = grown;
		w->room = room;
	}
	memcpy (w->text + w->used, line, (size_t)length + 1);
	w->used += (size_t)length;
}

static char *Written (writer_t *w, size_t *length)
{
	if (w->failed)
	{
		free (w->text);
		return NULL;
	}
	if (length) *length = w->used;
	return w->text;
}

/* A turn as MD5 keeps it: three parts, of the turn whose fourth is not positive. */
static void KeptTurn (const float q[4], float kept[3])
{
	const float sign = q[3] > 0 ? -1.0f : 1.0f;
	for (int i = 0; i < 3; ++i)
		kept[i] = q[i] * sign + 0.0f;
}

char *Mesh_WriteMD5 (const mesh_t *mesh, size_t *length)
{
	writer_t w = {0};
	Write (&w, "MD5Version 10\ncommandline \"the model editor\"\n\nnumJoints %d\nnumMeshes %d\n\njoints {\n", mesh->joint_count, mesh->surface_count);
	for (int i = 0; i < mesh->joint_count; ++i)
	{
		const mesh_joint_t *joint = &mesh->joints[i];
		float				turn[3];
		KeptTurn (joint->turn, turn);
		Write (&w, "\t\"%s\" %d ( %s %s %s ) ( %s %s %s )\n", joint->name, joint->parent, Figures (joint->at[0]), Figures (joint->at[1]), Figures (joint->at[2]), Figures (turn[0]),
			   Figures (turn[1]), Figures (turn[2]));
	}
	Write (&w, "}\n");
	for (int i = 0; i < mesh->surface_count && !w.failed; ++i)
	{
		const mesh_surface_t *s = &mesh->surfaces[i];
		/* A vertex of the file is a point and a place on the picture: one for each pair there is among the corners. */
		typedef struct
		{
			int	  point;
			float uv[2];
		} corner_t;
		const int corners = s->triangle_count * 3;
		int		  table_size = 16;
		while (table_size < corners * 2)
			table_size *= 2;
		corner_t *made = malloc ((size_t)(corners + 1) * sizeof (*made));
		int		 *table = malloc ((size_t)table_size * sizeof (*table)), *vertex_of = malloc ((size_t)(corners + 1) * sizeof (*vertex_of));
		int		 *first_weight = malloc ((size_t)(s->point_count + 1) * sizeof (*first_weight));
		if (!made || !table || !vertex_of || !first_weight)
		{
			w.failed = true;
			free (made), free (table), free (vertex_of), free (first_weight);
			break;
		}
		for (int k = 0; k < table_size; ++k)
			table[k] = -1;
		for (int k = 0; k < s->point_count; ++k)
			first_weight[k] = -1;
		int count = 0, weights = 0;
		for (int k = 0; k < corners; ++k)
		{
			corner_t corner;
			memset (&corner, 0, sizeof (corner));
			corner.point = s->triangles[k / 3].points[k % 3];
			corner.uv[0] = s->triangles[k / 3].uv[k % 3][0] + 0.0f, corner.uv[1] = s->triangles[k / 3].uv[k % 3][1] + 0.0f;
			uint32_t at = Hash (&corner, sizeof (corner)) & (uint32_t)(table_size - 1);
			for (; table[at] >= 0 && memcmp (&made[table[at]], &corner, sizeof (corner)); at = (at + 1) & (uint32_t)(table_size - 1))
				;
			if (table[at] < 0)
			{
				made[count] = corner;
				table[at] = count++;
				if (first_weight[corner.point] < 0)
				{
					first_weight[corner.point] = weights;
					weights += s->points[corner.point].holds;
				}
			}
			vertex_of[k] = table[at];
		}
		Write (&w, "\nmesh {\n\tshader \"%s\"\n\tnumverts %d\n", s->shader, count);
		for (int k = 0; k < count; ++k)
			Write (&w, "\tvert %d ( %s %s ) %d %d\n", k, Figures (made[k].uv[0]), Figures (made[k].uv[1]), first_weight[made[k].point], s->points[made[k].point].holds);
		Write (&w, "\tnumtris %d\n", s->triangle_count);
		for (int k = 0; k < s->triangle_count; ++k)
			Write (&w, "\ttri %d %d %d %d\n", k, vertex_of[k * 3], vertex_of[k * 3 + 1], vertex_of[k * 3 + 2]);
		Write (&w, "\tnumweights %d\n", weights);
		/* The weights of the points in the order the points were first met, which is the order they were numbered in. */
		int written = 0;
		for (int k = 0; k < count; ++k)
		{
			const mesh_point_t *point = &s->points[made[k].point];
			if (first_weight[made[k].point] != written) continue;
			for (int h = 0; h < point->holds; ++h, ++written)
			{
				const mesh_joint_t *joint = &mesh->joints[point->joints[h]];
				const float			from[3] = {point->at[0] - joint->at[0], point->at[1] - joint->at[1], point->at[2] - joint->at[2]};
				float				there[3];
				Turned (joint->turn, from, true, there);
				Write (&w, "\tweight %d %d %s ( %s %s %s )\n", written, point->joints[h], Figures (point->shares[h]), Figures (there[0]), Figures (there[1]), Figures (there[2]));
			}
		}
		Write (&w, "}\n");
		free (made), free (table), free (vertex_of), free (first_weight);
	}
	return Written (&w, length);
}

/* ---- OBJ ---- */

/* An .obj's index, counted from 1, or from the end if it is less than nothing; -1 for one that is not there. */
static int ObjIndex (const char *text, int count)
{
	char	  *end;
	const long n = strtol (text, &end, 10);
	if (end == text) return -2; /* not given */
	const long at = n > 0 ? n - 1 : count + n;
	return at >= 0 && at < count ? (int)at : -1;
}

bool Mesh_ReadOBJ (mesh_t *mesh, const char *text, const char *shader, char *error, size_t error_size)
{
	float (*places)[3] = NULL, (*uvs)[2] = NULL;
	int	   place_count = 0, place_room = 0, uv_count = 0, uv_room = 0, line_number = 0;
	int	   surface = -1, *point_of = NULL, faces = 0;
	char   material[MESH_NAME] = "";
	bool   ok = Mesh_New (mesh);
	if (!ok) return Fail (error, error_size, "out of memory");
	for (const char *line = text; ok && line && *line;)
	{
		const char *end = strchr (line, '\n');
		char		buffer[1024];
		size_t		size = end ? (size_t)(end - line) : strlen (line);
		++line_number;
		if (size >= sizeof (buffer)) size = sizeof (buffer) - 1;
		memcpy (buffer, line, size);
		buffer[size] = 0;
		line = end ? end + 1 : NULL;
		char *hash = strchr (buffer, '#');
		if (hash) *hash = 0;
		char *word = buffer;
		while (*word == ' ' || *word == '\t')
			++word;
		float v[3];
		if (word[0] == 'v' && (word[1] == ' ' || word[1] == '\t'))
		{
			if (sscanf (word + 2, "%f %f %f", &v[0], &v[1], &v[2]) != 3 || !Room ((void **)&places, &place_room, place_count + 1, sizeof (*places)))
				ok = Fail (error, error_size, "line %d: a point is three numbers", line_number);
			else
			{
				/* Up Y and front -Z, to up Z and front X: x, -z, y, a turn and not a mirror. */
				places[place_count][0] = v[0], places[place_count][1] = -v[2], places[place_count][2] = v[1];
				/* Each point is the shape's own as soon as it is read, so that faces of every surface can share it. */
				++place_count;
			}
		}
		else if (word[0] == 'v' && word[1] == 't' && (word[2] == ' ' || word[2] == '\t'))
		{
			v[1] = 0;
			if (sscanf (word + 3, "%f %f", &v[0], &v[1]) < 1 || !Room ((void **)&uvs, &uv_room, uv_count + 1, sizeof (*uvs)))
				ok = Fail (error, error_size, "line %d: a place on the picture is one number or two", line_number);
			else
				uvs[uv_count][0] = v[0], uvs[uv_count][1] = 1 - v[1], ++uv_count; /* an .obj counts up the picture, MD5 down */
		}
		else if (!strncmp (word, "usemtl", 6) && (word[6] == ' ' || word[6] == '\t'))
		{
			char *name = word + 7;
			while (*name == ' ' || *name == '\t')
				++name;
			for (char *c = name + strlen (name); c > name && (c[-1] == ' ' || c[-1] == '\t' || c[-1] == '\r');)
				*--c = 0;
			Keep (material, MESH_NAME, name);
			surface = -1; /* found or made at its first face */
		}
		else if (word[0] == 'f' && (word[1] == ' ' || word[1] == '\t'))
		{
			/* Its surface: the one for its material, made the first time. Each surface has its own points: an .obj's point
			 * used by two surfaces is two points, one in each. */
			if (surface < 0)
			{
				char name[MESH_PATH * 2];
				if (material[0])
					snprintf (name, sizeof (name), "%s_%s", shader ? shader : "", material);
				else
					snprintf (name, sizeof (name), "%s", shader ? shader : "");
				for (char *c = name; *c; ++c)
					if (*c == ' ' || *c == '"' || *c == '.') *c = '_';
				for (int i = 0; i < mesh->surface_count && surface < 0; ++i)
					if (!strncmp (mesh->surfaces[i].shader, name, MESH_PATH - 1)) surface = i;
				if (surface < 0 && (surface = Mesh_AddSurface (mesh, name)) < 0)
				{
					ok = Fail (error, error_size, "out of memory");
					break;
				}
				free (point_of);
				point_of = malloc ((size_t)(place_count + 1) * sizeof (*point_of) * 2);
				if (!point_of)
				{
					ok = Fail (error, error_size, "out of memory");
					break;
				}
				/* Which of the surface's points each place is: those the surface has already are found again. */
				for (int i = 0; i < place_count; ++i)
					point_of[i] = -1;
				const mesh_surface_t *s = &mesh->surfaces[surface];
				for (int k = 0; k < s->point_count; ++k)
					for (int i = 0; i < place_count; ++i)
						if (point_of[i] < 0 && !memcmp (places[i], s->points[k].at, sizeof (places[i]))) point_of[i] = k;
			}
			int	  corners[64], corner_uv[64], count = 0;
			char *at = word + 2;
			while (ok && *at && count < 64)
			{
				while (*at == ' ' || *at == '\t' || *at == '\r')
					++at;
				if (!*at) break;
				corners[count] = ObjIndex (at, place_count);
				corner_uv[count] = -2;
				while (*at && *at != '/' && *at != ' ' && *at != '\t')
					++at;
				if (*at == '/')
				{
					++at;
					corner_uv[count] = *at == '/' ? -2 : ObjIndex (at, uv_count);
				}
				while (*at && *at != ' ' && *at != '\t')
					++at;
				if (corners[count] < 0 || corner_uv[count] == -1) ok = Fail (error, error_size, "line %d: a face has a corner that is not there", line_number);
				++count;
			}
			if (ok && count < 3) ok = Fail (error, error_size, "line %d: a face has fewer than three corners", line_number);
			for (int c = 0; ok && c < count; ++c)
				if (point_of[corners[c]] < 0 && (point_of[corners[c]] = Mesh_AddPoint (mesh, surface, places[corners[c]], 0)) < 0)
					ok = Fail (error, error_size, "out of memory");
			/* A fan from its first corner; each triangle turned about, as the engine's models face the other way round. */
			for (int c = 1; ok && c + 1 < count; ++c)
			{
				const int made = Mesh_AddTriangle (mesh, surface, point_of[corners[0]], point_of[corners[c + 1]], point_of[corners[c]]);
				if (made < 0) continue; /* two corners at one point: nothing to see */
				const int which[3] = {0, c + 1, c};
				for (int k = 0; k < 3; ++k)
					if (corner_uv[which[k]] >= 0) memcpy (mesh->surfaces[surface].triangles[made].uv[k], uvs[corner_uv[which[k]]], sizeof (uvs[0]));
				++faces;
			}
		}
	}
	free (places), free (uvs), free (point_of);
	if (ok && !faces) ok = Fail (error, error_size, "it has no faces");
	if (!ok) Mesh_Free (mesh);
	return ok;
}

char *Mesh_WriteOBJ (const mesh_t *mesh, size_t *length)
{
	writer_t w = {0};
	int		 first_point = 1, first_uv = 1;
	Write (&w, "# written by Quiver's model editor: up is Y, the front -Z\n");
	for (int i = 0; i < mesh->surface_count; ++i)
	{
		const mesh_surface_t *s = &mesh->surfaces[i];
		const char			 *name = strrchr (s->shader, '/');
		Write (&w, "o %s\nusemtl %s\n", name ? name + 1 : s->shader[0] ? s->shader : "surface", name ? name + 1 : s->shader[0] ? s->shader : "surface");
		for (int k = 0; k < s->point_count; ++k)
			Write (&w, "v %s %s %s\n", Figures (s->points[k].at[0]), Figures (s->points[k].at[2]), Figures (-s->points[k].at[1]));
		for (int k = 0; k < s->triangle_count; ++k)
			for (int c = 0; c < 3; ++c)
				Write (&w, "vt %s %s\n", Figures (s->triangles[k].uv[c][0]), Figures (1 - s->triangles[k].uv[c][1]));
		for (int k = 0; k < s->triangle_count; ++k)
		{
			const int *p = s->triangles[k].points, uv = first_uv + k * 3;
			/* Turned about again: the engine's way round to the way most programs have it. */
			Write (&w, "f %d/%d %d/%d %d/%d\n", first_point + p[0], uv, first_point + p[2], uv + 2, first_point + p[1], uv + 1);
		}
		first_point += s->point_count;
		first_uv += s->triangle_count * 3;
	}
	return Written (&w, length);
}

char *Mesh_WriteMD5Anim (const mesh_t *mesh, size_t *length)
{
	writer_t w = {0};
	float	 low[3] = {-1, -1, -1}, high[3] = {1, 1, 1};
	Mesh_Bounds (mesh, low, high);
	Write (&w, "MD5Version 10\ncommandline \"the model editor\"\n\nnumFrames 1\nnumJoints %d\nframeRate 10\nnumAnimatedComponents 0\n\nhierarchy {\n", mesh->joint_count);
	for (int i = 0; i < mesh->joint_count; ++i)
		Write (&w, "\t\"%s\" %d 0 0\n", mesh->joints[i].name, mesh->joints[i].parent);
	Write (&w, "}\n\nbounds {\n\t( %s %s %s ) ( %s %s %s )\n}\n\nbaseframe {\n", Figures (low[0]), Figures (low[1]), Figures (low[2]), Figures (high[0]), Figures (high[1]), Figures (high[2]));
	for (int i = 0; i < mesh->joint_count; ++i)
	{
		/* Each joint as its parent sees it. */
		const mesh_joint_t *joint = &mesh->joints[i];
		float				at[3] = {joint->at[0], joint->at[1], joint->at[2]}, turn[4] = {joint->turn[0], joint->turn[1], joint->turn[2], joint->turn[3]}, kept[3];
		if (joint->parent >= 0 && joint->parent < mesh->joint_count)
		{
			const mesh_joint_t *parent = &mesh->joints[joint->parent];
			const float			from[3] = {joint->at[0] - parent->at[0], joint->at[1] - parent->at[1], joint->at[2] - parent->at[2]};
			Turned (parent->turn, from, true, at);
			/* The parent's turn undone, then the joint's own. */
			const float *p = parent->turn, *q = joint->turn;
			const float	 px = -p[0], py = -p[1], pz = -p[2], pw = p[3];
			turn[0] = pw * q[0] + px * q[3] + py * q[2] - pz * q[1];
			turn[1] = pw * q[1] - px * q[2] + py * q[3] + pz * q[0];
			turn[2] = pw * q[2] + px * q[1] - py * q[0] + pz * q[3];
			turn[3] = pw * q[3] - px * q[0] - py * q[1] - pz * q[2];
		}
		KeptTurn (turn, kept);
		Write (&w, "\t( %s %s %s ) ( %s %s %s )\n", Figures (at[0]), Figures (at[1]), Figures (at[2]), Figures (kept[0]), Figures (kept[1]), Figures (kept[2]));
	}
	Write (&w, "}\n\nframe 0 {\n}\n");
	return Written (&w, length);
}
