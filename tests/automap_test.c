/* The automap's level: which faces become floors and which walls are solid,
 * drops, lintels or stairs, in a small level made of boxes. */
#include "automap.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* The level: solid everywhere except these rooms of air, and these boxes
 * stand in them. Room one has a pillar, a lone step, a high platform, a
 * shelf and a flight of three stairs; a doorway lower than the rooms leads
 * to room two. */
typedef struct
{
	float mins[3], maxs[3];
} box_t;
static const box_t air[] = {
	{{0, 0, 0}, {512, 512, 256}},	  /* room one */
	{{512, 200, 0}, {528, 264, 112}}, /* the doorway through a wall 16 thick */
	{{528, 0, 0}, {800, 512, 256}},	  /* room two */
};
static const box_t blocks[] = {
	{{200, 200, 0}, {232, 232, 256}}, /* a pillar */
	{{300, 100, 0}, {400, 200, 16}},  /* a lone step */
	{{300, 300, 0}, {400, 400, 64}},  /* a platform too high to step on */
	{{450, 450, 64}, {500, 500, 96}}, /* a shelf with room under it */
	{{100, 300, 0}, {164, 512, 16}},  /* the stairs, from the front */
	{{100, 332, 0}, {164, 512, 32}},
	{{100, 364, 0}, {164, 512, 48}},
};

static int Inside (const box_t *box, const float p[3])
{
	for (int k = 0; k < 3; ++k)
		if (p[k] < box->mins[k] || p[k] > box->maxs[k])
			return 0;
	return 1;
}

static int asked;
static int Solid (void *user, const float p[3])
{
	(void)user;
	++asked;
	for (size_t i = 0; i < sizeof (blocks) / sizeof (*blocks); ++i)
		if (Inside (&blocks[i], p))
			return 1;
	for (size_t i = 0; i < sizeof (air) / sizeof (*air); ++i)
		if (Inside (&air[i], p))
			return 0;
	return 1;
}

/* A wall at x = at facing +x (facing > 0) or -x, from y0 to y1 and z0 to z1;
 * or the same at y = at when across is set. */
static automap_kind_t Wall (automap_t *map, int across, float at, float facing, float from, float to, float z0, float z1, int face)
{
	float corners[4][3];
	const float spans[4][2] = {{from, z0}, {to, z0}, {to, z1}, {from, z1}};
	for (int i = 0; i < 4; ++i)
	{
		corners[i][across ? 1 : 0] = at;
		corners[i][across ? 0 : 1] = spans[i][0];
		corners[i][2] = spans[i][1];
	}
	float normal[3] = {0, 0, 0};
	normal[across ? 1 : 0] = facing;
	const int before = map->num_lines;
	assert (Automap_AddFace (map, (const float (*)[3])corners, 4, normal, face, Solid, NULL));
	assert (map->num_lines == before + 1 && map->lines[before].face == face);
	return map->lines[before].kind;
}

static automap_kind_t KindOf (const automap_t *map, int face)
{
	for (int i = 0; i < map->num_lines; ++i)
		if (map->lines[i].face == face)
			return map->lines[i].kind;
	assert (!"no line for the face");
	return AUTOMAP_SOLID;
}

int main (void)
{
	automap_t map;
	memset (&map, 0, sizeof (map));

	/* The floor of room one is an area; its ceiling is nothing. */
	const float floor[4][3] = {{0, 0, 0}, {512, 0, 0}, {512, 512, 0}, {0, 512, 0}}, up[3] = {0, 0, 1}, down[3] = {0, 0, -1};
	assert (Automap_AddFace (&map, floor, 4, up, 1, Solid, NULL));
	const float ceiling[4][3] = {{0, 0, 256}, {0, 512, 256}, {512, 512, 256}, {512, 0, 256}};
	assert (Automap_AddFace (&map, ceiling, 4, down, 2, Solid, NULL));
	assert (map.num_areas == 1 && map.num_lines == 0 && map.areas[0].count == 4 && map.areas[0].face == 1);
	assert (map.areas[0].mins[0] == 0 && map.areas[0].maxs[0] == 512 && map.areas[0].maxs[1] == 512 && map.areas[0].zmax == 0);
	assert (map.num_points == 4 && map.points[2][0] == 512 && map.points[2][1] == 512 && map.points[2][2] == 0);
	/* A floor sloped as a player can stand on is still an area. */
	const float ramp[4][3] = {{0, 0, 0}, {64, 0, 32}, {64, 64, 32}, {0, 64, 0}}, ramp_up[3] = {-0.447f, 0, 0.894f};
	assert (Automap_AddFace (&map, ramp, 4, ramp_up, 3, Solid, NULL) && map.num_areas == 2 && map.areas[1].zmax == 32);

	/* The outer wall is solid, and lies where the face is. */
	assert (Wall (&map, 0, 0, 1, 0, 512, 0, 256, 10) == AUTOMAP_SOLID);
	const automap_line_t *outer = &map.lines[map.num_lines - 1];
	assert (outer->a[0] == 0 && outer->b[0] == 0 && fminf (outer->a[1], outer->b[1]) == 0 && fmaxf (outer->a[1], outer->b[1]) == 512);
	/* It faces +x: from a to b turned a quarter clockwise, which the map
	 * uses to see whether a wall faces it. */
	assert (outer->b[1] - outer->a[1] > 0);
	assert (outer->zmin == 0 && outer->zmax == 256);
	/* So are the pillar's sides, and the wall beside the doorway. */
	assert (Wall (&map, 0, 200, -1, 200, 232, 0, 256, 11) == AUTOMAP_SOLID);
	assert (Wall (&map, 1, 232, 1, 200, 232, 0, 256, 12) == AUTOMAP_SOLID);
	assert (Wall (&map, 0, 512, -1, 0, 200, 0, 256, 13) == AUTOMAP_SOLID);
	/* The wall over the doorway has the doorway under it and nothing over
	 * it: a lintel. */
	assert (Wall (&map, 0, 512, -1, 200, 264, 112, 256, 14) == AUTOMAP_LINTEL);
	/* The high platform's sides have its top above them. */
	assert (Wall (&map, 1, 300, -1, 300, 400, 0, 64, 15) == AUTOMAP_DROP);
	assert (Wall (&map, 0, 400, 1, 300, 400, 0, 64, 16) == AUTOMAP_DROP);
	/* The shelf has room over it and under it: its top is an edge all the
	 * same. */
	assert (Wall (&map, 0, 450, -1, 450, 500, 64, 96, 17) == AUTOMAP_DROP);
	/* The lone step and the three stairs could each be a stair until the
	 * stairs are looked for. */
	assert (Wall (&map, 1, 100, -1, 300, 400, 0, 16, 20) == AUTOMAP_STAIR);
	assert (Wall (&map, 0, 300, -1, 100, 200, 0, 16, 21) == AUTOMAP_STAIR);
	assert (Wall (&map, 1, 300, -1, 100, 164, 0, 16, 30) == AUTOMAP_STAIR);
	assert (Wall (&map, 1, 332, -1, 100, 164, 16, 32, 31) == AUTOMAP_STAIR);
	assert (Wall (&map, 1, 364, -1, 100, 164, 32, 48, 32) == AUTOMAP_STAIR);
	/* The stairs' side at the first step is a step's height too, but it is
	 * beside no other step facing its way. */
	assert (Wall (&map, 0, 100, -1, 300, 332, 0, 16, 33) == AUTOMAP_STAIR);
	/* With nothing to ask, every wall is solid. */
	const float lone[4][3] = {{300, 100, 0}, {400, 100, 0}, {400, 100, 16}, {300, 100, 16}}, south[3] = {0, -1, 0};
	assert (Automap_AddFace (&map, lone, 4, south, 40, NULL, NULL) && map.lines[map.num_lines - 1].kind == AUTOMAP_SOLID);
	assert (asked > 0);

	Automap_FindStairs (&map);
	assert (KindOf (&map, 30) == AUTOMAP_STAIR && KindOf (&map, 31) == AUTOMAP_STAIR && KindOf (&map, 32) == AUTOMAP_STAIR);
	assert (KindOf (&map, 20) == AUTOMAP_DROP && KindOf (&map, 21) == AUTOMAP_DROP && KindOf (&map, 33) == AUTOMAP_DROP);
	assert (KindOf (&map, 14) == AUTOMAP_LINTEL && KindOf (&map, 10) == AUTOMAP_SOLID && KindOf (&map, 40) == AUTOMAP_SOLID);
	assert (KindOf (&map, 15) == AUTOMAP_DROP);

	/* A face seen edge on from above and a sliver are left out. */
	const float sliver[3][3] = {{0, 0, 0}, {0.1f, 0, 0}, {0.1f, 0, 50}}, side[3] = {0, -1, 0};
	const int lines = map.num_lines;
	assert (Automap_AddFace (&map, sliver, 3, side, 50, Solid, NULL) && map.num_lines == lines);

	Automap_Free (&map);
	assert (!map.lines && !map.num_lines && !map.areas && !map.points && !map.spans);

	/* A compiler cuts a tall wall into pieces. The edges where they meet are
	 * no edges: an outer wall cut in two at 128 units high, its top half cut
	 * again across, has a bottom and a top and nothing between them. */
	automap_t pieces;
	memset (&pieces, 0, sizeof (pieces));
	Wall (&pieces, 0, 0, 1, 0, 512, 0, 128, 1);
	Wall (&pieces, 0, 0, 1, 0, 256, 128, 256, 2);
	Wall (&pieces, 0, 0, 1, 256, 512, 128, 256, 3);
	/* A wall with a piece over half of it has the rest of its top edge. */
	Wall (&pieces, 0, 100, 1, 0, 512, 0, 128, 4);
	Wall (&pieces, 0, 100, 1, 0, 256, 128, 256, 5);
	/* The back of the outer wall faces the other way: it is a wall of its own. */
	Wall (&pieces, 0, 0, -1, 0, 512, 128, 256, 6);
	assert (pieces.lines[0].top_first == -1); /* whole, until the edges are looked for */
	assert (Automap_FindEdges (&pieces));
	const automap_line_t *bottom = &pieces.lines[0], *half = &pieces.lines[3];
	assert (bottom->top_count == 0 && bottom->bottom_count == 1);
	assert (pieces.spans[bottom->bottom_first][0] == 0 && pieces.spans[bottom->bottom_first][1] == 1);
	for (int i = 1; i <= 2; ++i)
		assert (pieces.lines[i].bottom_count == 0 && pieces.lines[i].top_count == 1);
	assert (half->top_count == 1 && fabsf (pieces.spans[half->top_first][0] - 0.5f) < 1e-4f && pieces.spans[half->top_first][1] == 1);
	assert (pieces.lines[4].bottom_count == 0 && pieces.lines[4].top_count == 1);
	assert (pieces.lines[5].bottom_count == 1 && pieces.lines[5].top_count == 1);
	Automap_Free (&pieces);

	/* A model's outline: a cube, wound outwards, two triangles a side. Its
	 * twelve edges are creases; the diagonals across its sides are not. One
	 * side's corners are a hundredth of a unit off, as a mesh cut along its
	 * texture's seams can be, and still meet the others. */
	static const float cube[8][3] = {{0, 0, 0}, {64, 0, 0}, {64, 64, 0}, {0, 64, 0}, {0, 0, 64}, {64, 0, 64}, {64, 64, 64}, {0, 64, 64}};
	static const int   quads[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
	float			   tris[14][3][3];
	for (int q = 0; q < 6; ++q)
		for (int h = 0; h < 2; ++h)
			for (int c = 0; c < 3; ++c)
				for (int k = 0; k < 3; ++k)
				{
					const int corner = quads[q][h ? (c == 0 ? 0 : c + 1) : c];
					tris[q * 2 + h][c][k] = cube[corner][k] + (q == 1 ? 0.01f : 0.0f);
				}
	/* And a lone flat square beside it: its four sides are its border. */
	const float square[2][3][3] = {{{100, 0, 0}, {132, 0, 0}, {132, 32, 0}}, {{100, 0, 0}, {132, 32, 0}, {100, 32, 0}}};
	memcpy (tris[12], square, sizeof (square));
	automap_mesh_t mesh;
	assert (Automap_MeshEdges (&mesh, (const float (*)[3][3])tris, 14));
	assert (mesh.num_faces == 14 && mesh.num_edges == 18 + 5);
	int creases = 0, borders = 0, flat = 0;
	for (int i = 0; i < mesh.num_edges; ++i)
	{
		const automap_edge_t *edge = &mesh.edges[i];
		if (edge->faces[1] < 0)
			++borders, assert (edge->sharp && edge->a[0] >= 100);
		else if (edge->sharp)
			++creases, assert (edge->a[0] < 100);
		else
			++flat;
	}
	assert (creases == 12 && borders == 4 && flat == 6 + 1);
	assert (fabsf (mesh.normals[0][2] + 1.0f) < 1e-5f && fabsf (mesh.normals[2][2] - 1.0f) < 1e-5f); /* the bottom faces down, the top up */
	Automap_FreeMesh (&mesh);
	printf ("automap: ok\n");
	return 0;
}
