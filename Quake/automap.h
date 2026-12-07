/* The automap's level, made from the faces of a map: the floors become
 * areas and the walls become lines with a height. The map draws them in 3D
 * (cl_automap.c), which keeps floors stacked one over another apart. No
 * engine dependencies.
 *
 * A wall line is solid when there is nothing behind the face, above it or
 * below it: an outer wall or the side of a pillar. It is a drop when there
 * is room behind it above its top: its top is the edge of a floor, from
 * which one can drop to the floor in front of it. It is a lintel when there
 * is room behind it below its bottom only: the wall over a doorway, a lower
 * ceiling. A drop no taller than a step that has another such step behind
 * it is a stair, so a flight of stairs is drawn as a run of close lines.
 */
#ifndef QUIVER_AUTOMAP_H
#define QUIVER_AUTOMAP_H

typedef enum
{
	AUTOMAP_SOLID,
	AUTOMAP_DROP,
	AUTOMAP_LINTEL,
	AUTOMAP_STAIR
} automap_kind_t;

/* A wall: a line from a to b where its bottom edge is, and how high the
 * face was. Seen from the side it faces, a is on the left. */
typedef struct
{
	float		   a[2], b[2];
	float		   zmin, zmax;
	automap_kind_t kind;
	int			   face; /* the caller's number for the face it came from */
	/* The parts of its top and of its bottom edge that no other piece of the
	 * same wall stands on or hangs from, as count spans from first in the
	 * map's spans: fractions of the way from a to b. A compiler cuts a tall
	 * wall into pieces, and the edges where they meet are not drawn. first
	 * is -1 until Automap_FindEdges: the whole edge. */
	int top_first, top_count, bottom_first, bottom_count;
} automap_line_t;

/* A floor: a convex polygon of count corners from first in the map's
 * points, and how high it was. */
typedef struct
{
	int	  first, count;
	float zmin, zmax;
	float mins[2], maxs[2];
	int	  face;
} automap_area_t;

typedef struct
{
	automap_line_t *lines;
	int				num_lines, max_lines;
	automap_area_t *areas;
	int				num_areas, max_areas;
	float (*points)[3];
	int num_points, max_points;
	float (*spans)[2];
	int num_spans, max_spans;
} automap_t;

/* Whether a point of the map is inside something solid. */
typedef int (*automap_solid_t) (void *user, const float point[3]);

#define AUTOMAP_STEP_HEIGHT 20.0f /* a player steps up 18 units */

/* One face of the map: its corners in order and the way it faces. A face
 * facing up is a floor, one facing sideways a wall and one facing down a
 * ceiling, which is left out. solid tells a wall's kind; with no solid
 * every wall is solid. Returns 0 if out of memory. */
int Automap_AddFace (automap_t *map, const float (*corners)[3], int count, const float normal[3], int face, automap_solid_t solid, void *user);

/* After the last face: the steps that are not part of a flight of stairs
 * become drops. */
void Automap_FindStairs (automap_t *map);

/* After the last face: which parts of each wall's top and bottom edges are
 * edges at all, and not where two pieces of one wall meet. Returns 0 if out
 * of memory, when every edge is left whole. */
int Automap_FindEdges (automap_t *map);

void Automap_Free (automap_t *map);

/* A model drawn on the map is outlined as a wall is: along the edges of its
 * mesh that are its border, a crease sharper than AUTOMAP_CREASE degrees,
 * or, from where it is seen, its silhouette. An edge of the mesh: where it
 * runs and the triangles it is a side of, the second -1 on the border. */
typedef struct
{
	float a[3], b[3];
	int	  faces[2];
	int	  sharp; /* a border, a crease, or an edge of three faces or more: drawn from anywhere */
} automap_edge_t;

typedef struct
{
	automap_edge_t *edges;
	int				num_edges;
	float (*normals)[3]; /* each triangle's, of unit length, or nothing for one with no area */
	int num_faces;
} automap_mesh_t;

#define AUTOMAP_CREASE 50.0f

/* The edges of count triangles, each three corners. Corners closer than a
 * sixteenth of a unit are one corner, so a mesh cut along its texture's
 * seams is still whole. Returns 0 if out of memory. */
int Automap_MeshEdges (automap_mesh_t *mesh, const float (*triangles)[3][3], int count);

void Automap_FreeMesh (automap_mesh_t *mesh);

#endif
