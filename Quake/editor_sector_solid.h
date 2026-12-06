/* Solid world compilation from the sector boundaries, without a wall box for
 * every face. Included by editor_sector.c after editor_sector_prop.h, which
 * supplies the convex clipping pieces.
 *
 * A box enclosing the map is split only by sector face triangles that actually
 * meet the current convex cell. A cell that no boundary reaches is wholly air
 * (dropped) or wholly solid (one brush). A solid brush face that lies on a
 * sector face gets that face's material; every internal face is skip, so QBSP
 * removes it. The visible room surfaces are therefore the authored sector
 * faces at their real positions, with no generated back or side faces.
 *
 * Two rooms that share a non-portal wall have air on both sides of one plane,
 * so the complement alone leaves no solid between them. Those shared faces get
 * a thin solid backing on each air side; its visible face is offset inward by
 * SECTOR_WALL_INSET and carries the authored material. Other walls need no
 * backing because the solid side already fills them up to the authored plane. */
#ifndef QUIVER_EDITOR_SECTOR_SOLID_H
#define QUIVER_EDITOR_SECTOR_SOLID_H

#define SECTOR_SOLID_MARGIN 512.0
#define SECTOR_SOLID_MAX_FACES 256
#define SECTOR_SOLID_WORK_LIMIT (SECTOR_CLIP_WORK_LIMIT * 10)
#define SECTOR_WALL_INSET 0.5

static double sector_solid_segment_distance (const double a[3], const double b[3], const double p[3])
{
	double ab[3], ap[3];
	sub3 (b, a, ab);
	sub3 (p, a, ap);
	const double length = dot3 (ab, ab);
	double t = length > 1e-20 ? dot3 (ap, ab) / length : 0;
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	double q[3];
	for (int k = 0; k < 3; ++k) q[k] = a[k] + t * ab[k];
	sub3 (p, q, ap);
	return sqrt (dot3 (ap, ap));
}

static double sector_solid_triangle_distance (const editor_sector_map_t *map,
	const shell_triangle_t *triangle, const double p[3])
{
	const double *a = map->vertices[triangle->vertex[0]].position;
	const double *b = map->vertices[triangle->vertex[1]].position;
	const double *c = map->vertices[triangle->vertex[2]].position;
	double ab[3], ac[3], ap[3];
	sub3 (b, a, ab);
	sub3 (c, a, ac);
	sub3 (p, a, ap);
	const double d00 = dot3 (ab, ab), d01 = dot3 (ab, ac), d11 = dot3 (ac, ac);
	const double den = d00 * d11 - d01 * d01;
	const double plane = dot3 (ap, triangle->normal);
	if (den > 1e-20)
	{
		const double d20 = dot3 (ap, ab), d21 = dot3 (ap, ac);
		const double v = (d11 * d20 - d01 * d21) / den, w = (d00 * d21 - d01 * d20) / den;
		if (v >= 0 && w >= 0 && v + w <= 1) return fabs (plane);
	}
	double best = sector_solid_segment_distance (a, b, p);
	best = fmin (best, sector_solid_segment_distance (b, c, p));
	return fmin (best, sector_solid_segment_distance (c, a, p));
}

/* Faces of two world sectors that occupy the same plane with opposite
 * normals are a wall with air on both sides. Mark both triangles so the
 * partition can give the wall a thin backing. */
static void sector_solid_mark_shared (const editor_sector_map_t *map, shell_mesh_t *meshes)
{
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		if (map->sectors[s].prop_type != EDITOR_SECTOR_WORLD) continue;
		for (size_t t = 0; t < meshes[s].count; ++t)
			meshes[s].triangles[t].shared = false;
	}
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		if (map->sectors[s].prop_type != EDITOR_SECTOR_WORLD) continue;
		for (size_t t = 0; t < meshes[s].count; ++t)
		{
			shell_triangle_t *one = &meshes[s].triangles[t];
			if (map->sectors[s].faces[one->face].portal_sector != EDITOR_SECTOR_NO_PORTAL) continue;
			if (one->shared) continue;
			const double *first = map->vertices[one->vertex[0]].position;
			const double distance = dot3 (one->normal, first);
			for (size_t s2 = 0; s2 < map->num_sectors && !one->shared; ++s2)
			{
				if (s2 == s || map->sectors[s2].prop_type != EDITOR_SECTOR_WORLD) continue;
				for (size_t u = 0; u < meshes[s2].count && !one->shared; ++u)
				{
					const shell_triangle_t *other = &meshes[s2].triangles[u];
					if (map->sectors[s2].faces[other->face].portal_sector != EDITOR_SECTOR_NO_PORTAL) continue;
					if (dot3 (one->normal, other->normal) > -0.999999) continue;
					if (fabs (dot3 (one->normal, map->vertices[other->vertex[0]].position) - distance) > 1e-6) continue;
					double samples[7][3];
					for (int k = 0; k < 3; ++k) samples[0][k] = 0;
					for (int v = 0; v < 3; ++v)
					{
						const double *point = map->vertices[one->vertex[v]].position;
						for (int k = 0; k < 3; ++k) samples[0][k] += point[k] / 3;
						memcpy (samples[1 + v], point, 3 * sizeof (double));
						const double *next = map->vertices[one->vertex[(v + 1) % 3]].position;
						for (int k = 0; k < 3; ++k) samples[4 + v][k] = (point[k] + next[k]) * 0.5;
					}
					bool overlap = false;
					for (size_t i = 0; i < 7 && !overlap; ++i)
						overlap = point_on_triangle (map, other, samples[i], false);
					if (overlap)
					{
						one->shared = true;
						meshes[s2].triangles[u].shared = true;
					}
				}
			}
		}
	}
}

/* The authored triangle under a brush face, including the inset face of a
 * shared-wall backing one inset step toward the air. */
static bool sector_solid_face (const editor_sector_map_t *map, const shell_mesh_t *meshes,
	const double normal[3], const double center[3], const editor_sector_face_t **out)
{
	*out = NULL;
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		if (map->sectors[s].prop_type != EDITOR_SECTOR_WORLD) continue;
		for (size_t t = 0; t < meshes[s].count; ++t)
		{
			const shell_triangle_t *triangle = &meshes[s].triangles[t];
			const editor_sector_face_t *face = &map->sectors[s].faces[triangle->face];
			if (face->portal_sector != EDITOR_SECTOR_NO_PORTAL) continue;
			if (fabs (dot3 (triangle->normal, normal)) < 0.999999) continue;
			if (point_on_triangle (map, triangle, center, false))
			{
				*out = face;
				return true;
			}
			if (triangle->shared)
			{
				double projected[3];
				for (int k = 0; k < 3; ++k) projected[k] = center[k] + normal[k] * SECTOR_WALL_INSET;
				if (point_on_triangle (map, triangle, projected, false))
				{
					*out = face;
					return true;
				}
			}
		}
	}
	/* A clipped cell face can sit a fraction of a unit off the authored
	 * plane, or span a coplanar seam whose triangle does not own its centre.
	 * Match the nearest nearly-coplanar authored face and project onto it;
	 * without this, a wall cut by a neighbouring slope loses its material
	 * and becomes skip. */
	const editor_sector_face_t *best = NULL;
	double best_score = INFINITY;
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		if (map->sectors[s].prop_type != EDITOR_SECTOR_WORLD) continue;
		for (size_t t = 0; t < meshes[s].count; ++t)
		{
			const shell_triangle_t *triangle = &meshes[s].triangles[t];
			const editor_sector_face_t *face = &map->sectors[s].faces[triangle->face];
			if (face->portal_sector != EDITOR_SECTOR_NO_PORTAL) continue;
			const double alignment = fabs (dot3 (triangle->normal, normal));
			if (alignment < 0.9995) continue;
			const double plane = dot3 (triangle->normal, center) -
				dot3 (triangle->normal, map->vertices[triangle->vertex[0]].position);
			const double tolerance = triangle->shared ? SECTOR_WALL_INSET + 0.05 : 0.05;
			if (fabs (plane) > tolerance) continue;
			double projected[3];
			for (int k = 0; k < 3; ++k) projected[k] = center[k] - triangle->normal[k] * plane;
			if (!point_on_triangle (map, triangle, projected, false)) continue;
			const double score = fabs (plane) + (1.0 - alignment) * 10.0;
			if (score < best_score) { best = face; best_score = score; }
		}
	}
	*out = best;
	return best != NULL;
}

static bool sector_solid_export_cell (editor_map_entity_t *world, const editor_sector_map_t *map,
	const shell_mesh_t *meshes, const sector_clip_poly_t *cell)
{
	if (cell->n < 4 || cell->n > SECTOR_SOLID_MAX_FACES) return false;
	editor_map_brush_t brush = {0};
	brush.faces = calloc (cell->n, sizeof (*brush.faces));
	if (!brush.faces) return false;
	brush.num_faces = cell->n;
	double welded_points[SECTOR_CLIP_LIMIT][3];
	static const char skip_mapping[] = "skip 0 0 0 1 1";
	for (size_t f = 0; f < cell->n; ++f)
	{
		const sector_clip_face_t *src = &cell->faces[f];
		editor_map_face_t *dst = &brush.faces[f];
		sector_clip_face_t welded;
		size_t i, j;
		if (!sector_clip_weld_face (src, welded_points, &welded) ||
			!sector_clip_best_triangle (&welded, &i, &j))
		{
			free_brush (&brush);
			return true;
		}
		memcpy (dst->points[0], welded.p[0], sizeof (dst->points[0]));
		memcpy (dst->points[1], welded.p[i], sizeof (dst->points[1]));
		memcpy (dst->points[2], welded.p[j], sizeof (dst->points[2]));
		double a[3], b[3], normal[3], center[3] = {0};
		sub3 (dst->points[1], dst->points[0], a);
		sub3 (dst->points[2], dst->points[0], b);
		cross3 (a, b, normal);
		double length = sqrt (dot3 (normal, normal));
		for (size_t v = 0; v < welded.n; ++v)
			for (int k = 0; k < 3; ++k)
				center[k] += welded.p[v][k] / welded.n;
		const editor_sector_face_t *source = NULL;
		if (length > 1e-10)
		{
			for (int k = 0; k < 3; ++k) normal[k] /= length;
			sector_solid_face (map, meshes, normal, center, &source);
		}
		char mapping[SECTOR_MAPPING_MAX];
		if (source) face_mapping (source, mapping);
		else snprintf (mapping, sizeof (mapping), "%s", skip_mapping);
		dst->mapping = copy_text (mapping);
		if (!dst->mapping) { free_brush (&brush); return false; }
	}
	double mins[3], maxs[3];
	if (!EditorMap_BrushBounds (&brush, mins, maxs)) { free_brush (&brush); return true; }
	if (world->num_brushes == SIZE_MAX / sizeof (*world->brushes)) { free_brush (&brush); return false; }
	void *grown = realloc (world->brushes, (world->num_brushes + 1) * sizeof (*world->brushes));
	if (!grown) { free_brush (&brush); return false; }
	world->brushes = grown;
	world->brushes[world->num_brushes++] = brush;
	return true;
}

static bool sector_solid_triangle_box_at (const shell_triangle_t *triangle, const editor_sector_map_t *map,
	const double lo[3], const double hi[3])
{
	for (int k = 0; k < 3; ++k)
	{
		double tlo = INFINITY, thi = -INFINITY;
		for (int v = 0; v < 3; ++v)
		{
			/* shell_triangle_t stores indices into the map's vertices. */
			const double p = map->vertices[triangle->vertex[v]].position[k];
			tlo = fmin (tlo, p);
			thi = fmax (thi, p);
		}
		if (thi < lo[k] - SECTOR_CLIP_EPS || tlo > hi[k] + SECTOR_CLIP_EPS) return false;
	}
	return true;
}

/* Every sector, prop and world, is an air volume the compiler leaves open.
 * A world point within the backing thickness of a shared wall is solid, so
 * two rooms that meet at a non-portal face stay separated. */
static bool sector_solid_air (const editor_sector_map_t *map, const shell_mesh_t *meshes, const double p[3])
{
	bool air = false;
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		const int where = point_in_shell (map, &meshes[s], p);
		if (where == 0) return true; /* a zero-volume cell on a boundary */
		if (where < 0) continue;
		if (map->sectors[s].prop_type != EDITOR_SECTOR_WORLD) { air = true; continue; }
		bool backed = false;
		for (size_t t = 0; t < meshes[s].count && !backed; ++t)
			if (meshes[s].triangles[t].shared &&
				sector_solid_triangle_distance (map, &meshes[s].triangles[t], p) < SECTOR_WALL_INSET - SECTOR_CLIP_EPS)
				backed = true;
		if (backed) return false; /* the wall's backing wins over a nearby prop */
		air = true;
	}
	return air;
}

static bool sector_solid_cell (editor_map_entity_t *world, const editor_sector_map_t *map,
	const shell_mesh_t *meshes, sector_clip_poly_t *cell, size_t *work, char *error, size_t error_size);

/* Split cell by a plane if it crosses, recursing into both halves. */
static bool sector_solid_split_cell (editor_map_entity_t *world, const editor_sector_map_t *map,
	const shell_mesh_t *meshes, sector_clip_poly_t *cell, const sector_clip_plane_t *plane,
	size_t *work, char *error, size_t error_size, bool *split)
{
	double min = INFINITY, max = -INFINITY;
	for (size_t f = 0; f < cell->n; ++f)
		for (size_t v = 0; v < cell->faces[f].n; ++v)
		{
			const double d = dot3 (plane->n, cell->faces[f].p[v]) - plane->d;
			min = fmin (min, d);
			max = fmax (max, d);
		}
	*split = min < -SECTOR_CLIP_EPS && max > SECTOR_CLIP_EPS;
	if (!*split) return true;
	sector_clip_poly_t plus = {0}, minus = {0};
	if (!sector_clip_split (cell, plane, &plus, &minus))
	{
		sector_clip_free (&plus); sector_clip_free (&minus);
		return fail (error, error_size, "Could not split a world cell");
	}
	sector_clip_free (cell);
	if (!sector_solid_cell (world, map, meshes, &plus, work, error, error_size))
	{ sector_clip_free (&minus); return false; }
	if (!sector_solid_cell (world, map, meshes, &minus, work, error, error_size))
		return false;
	return true;
}

static bool sector_solid_cell (editor_map_entity_t *world, const editor_sector_map_t *map,
	const shell_mesh_t *meshes, sector_clip_poly_t *cell, size_t *work, char *error, size_t error_size)
{
	if (++*work > SECTOR_SOLID_WORK_LIMIT)
		return fail (error, error_size, "The world partition exceeded its work limit");
	double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
	bool any = false;
	for (size_t f = 0; f < cell->n; ++f)
		for (size_t v = 0; v < cell->faces[f].n; ++v)
		{
			any = true;
			for (int k = 0; k < 3; ++k)
			{
				lo[k] = fmin (lo[k], cell->faces[f].p[v][k]);
				hi[k] = fmax (hi[k], cell->faces[f].p[v][k]);
			}
		}
	if (!any) return true;
	for (size_t s = 0; s < map->num_sectors; ++s)
	{
		if (map->sectors[s].prop_type != EDITOR_SECTOR_WORLD) continue;
		for (size_t t = 0; t < meshes[s].count; ++t)
		{
			const shell_triangle_t *triangle = &meshes[s].triangles[t];
			if (!sector_solid_triangle_box_at (triangle, map, lo, hi)) continue;
			const double *first = map->vertices[triangle->vertex[0]].position;
			sector_clip_plane_t plane;
			memcpy (plane.n, triangle->normal, sizeof (plane.n));
			plane.d = dot3 (plane.n, first);
			bool split = false;
			/* The authored face always partitions the solid from the air. */
			if (!sector_solid_split_cell (world, map, meshes, cell, &plane, work, error, error_size, &split))
				return false;
			if (split) return true;
			if (!triangle->shared) continue;
			/* A shared wall also gets an inset plane on its air side. */
			plane.d -= SECTOR_WALL_INSET;
			if (!sector_solid_split_cell (world, map, meshes, cell, &plane, work, error, error_size, &split))
				return false;
			if (split) return true;
			/* Only the thin backing is bounded by the triangle's edges; the
			 * room behind it does not need those extra cuts. */
			double min = INFINITY, max = -INFINITY;
			for (size_t f = 0; f < cell->n; ++f)
				for (size_t v = 0; v < cell->faces[f].n; ++v)
				{
					const double d = dot3 (triangle->normal, cell->faces[f].p[v]) - plane.d - SECTOR_WALL_INSET;
					min = fmin (min, d);
					max = fmax (max, d);
				}
			if (max <= -SECTOR_WALL_INSET + SECTOR_CLIP_EPS || min >= -SECTOR_CLIP_EPS) continue;
			for (int e = 0; e < 3; ++e)
			{
				const double *a = map->vertices[triangle->vertex[e]].position;
				const double *b = map->vertices[triangle->vertex[(e + 1) % 3]].position;
				double edge[3];
				sub3 (b, a, edge);
				sector_clip_plane_t edge_plane;
				cross3 (triangle->normal, edge, edge_plane.n);
				const double edge_length = sqrt (dot3 (edge_plane.n, edge_plane.n));
				if (edge_length < 1e-12) continue;
				for (int k = 0; k < 3; ++k) edge_plane.n[k] /= edge_length;
				edge_plane.d = dot3 (edge_plane.n, a);
				if (!sector_solid_split_cell (world, map, meshes, cell, &edge_plane, work, error, error_size, &split))
					return false;
				if (split) return true;
			}
		}
	}
	double center[3] = {0};
	size_t points = 0;
	for (size_t f = 0; f < cell->n; ++f)
		for (size_t v = 0; v < cell->faces[f].n; ++v)
		{
			for (int k = 0; k < 3; ++k) center[k] += cell->faces[f].p[v][k];
			++points;
		}
	if (!points) return true;
	for (int k = 0; k < 3; ++k) center[k] /= points;
	if (sector_solid_air (map, meshes, center)) return true;
	return sector_solid_export_cell (world, map, meshes, cell);
}

static bool sector_solid_compile (const editor_sector_map_t *map, shell_mesh_t *meshes,
	editor_map_entity_t *world, char *error, size_t error_size)
{
	world->num_brushes = 0;
	world->brushes = NULL;
	bool any_world = false;
	for (size_t s = 0; s < map->num_sectors; ++s)
		if (map->sectors[s].prop_type == EDITOR_SECTOR_WORLD) { any_world = true; break; }
	if (!any_world) return fail (error, error_size, "No world sectors to compile");
	sector_solid_mark_shared (map, meshes);
	double lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
	for (size_t i = 0; i < map->num_vertices; ++i)
		for (int k = 0; k < 3; ++k)
		{
			lo[k] = fmin (lo[k], map->vertices[i].position[k]);
			hi[k] = fmax (hi[k], map->vertices[i].position[k]);
		}
	for (int k = 0; k < 3; ++k) { lo[k] -= SECTOR_SOLID_MARGIN; hi[k] += SECTOR_SOLID_MARGIN; }
	sector_clip_poly_t box = {0};
	if (!sector_prop_box (&box, lo, hi))
		return fail (error, error_size, "Could not make the world bounds");
	size_t work = 0;
	const bool ok = sector_solid_cell (world, map, meshes, &box, &work, error, error_size);
	sector_clip_free (&box);
	if (!ok || !world->num_brushes)
	{
		for (size_t i = 0; i < world->num_brushes; ++i) free_brush (&world->brushes[i]);
		free (world->brushes);
		world->brushes = NULL;
		world->num_brushes = 0;
		if (!ok) return false;
		return fail (error, error_size, "The world has no solid geometry");
	}
	return true;
}

#endif
