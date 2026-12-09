/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QUIVER_EDITOR_SECTOR_H
#define QUIVER_EDITOR_SECTOR_H

#include "editor_map.h"
#include <stdint.h>

/* A sector is a closed, oriented polyhedral region. Face loops wind outward;
 * portals pair geometrically identical faces with opposite winding. Faces may
 * have any orientation, so sectors may be stacked or have sloped surfaces.
 * Subdivide a face into coplanar polygons for an opening smaller than it. */
#define EDITOR_SECTOR_NO_PORTAL SIZE_MAX
/* A material name with its terminator: up to 255 characters, folders included. */
#define EDITOR_SECTOR_MATERIAL_MAX 256
/* The viewport stores positions in floats; this preserves unit precision.
 * Embedded QBSP uses a bounded winding range; leave room for walls and hulls. */
#define EDITOR_SECTOR_COORD_LIMIT 16777216.0
#define EDITOR_SECTOR_QBSP_COORD_LIMIT 1047552.0
typedef struct { double position[3]; } editor_sector_vertex_t;
/* Room sectors bound empty world space; prop sectors describe solid objects. */
typedef enum
{
	EDITOR_SECTOR_WORLD = 0,
	EDITOR_SECTOR_PROP_STATIC = 1,
	EDITOR_SECTOR_PROP_DYNAMIC = 2,
	EDITOR_SECTOR_PROP_MOVABLE = 3
} editor_sector_prop_type_t;
/* How a face's material is laid on it, in the terms of a Quake map file.
 * Without any, the picture lies flat against whichever of the world's axes
 * the face most nearly faces, one texel to the unit, from the origin. shift
 * moves it by that many texels across and down; scale makes each texel that
 * many units long, and a negative one mirrors it; rotation turns it by that
 * many degrees about the axis. A scale of zero means 1, so that a zeroed
 * face is one that has not been aligned. emission multiplies the light the
 * face's material gives of itself (its emission_luminance) on this face, and
 * likewise zero means 1. */
typedef struct { double shift[2], scale[2], rotation, emission; } editor_sector_alignment_t;
#define EDITOR_SECTOR_SHIFT_LIMIT 65536.0
#define EDITOR_SECTOR_SCALE_MIN	  (1.0 / 256.0)
#define EDITOR_SECTOR_SCALE_MAX	  256.0
#define EDITOR_SECTOR_EMISSION_MIN (1.0 / 256.0)
#define EDITOR_SECTOR_EMISSION_MAX 256.0
typedef struct
{
	size_t *vertices;
	size_t num_vertices;
	/* One of the owning map's material names (EditorSector_Material): each
	 * distinct name is stored once in a map, however many faces use it. */
	const char *material;
	size_t portal_sector, portal_face;
	/* Nonzero identifiers associate fragments of one authored face, scoped to
	 * the owning sector. Zero denotes a standalone face. */
	size_t source_group;
	editor_sector_alignment_t alignment;
} editor_sector_face_t;
typedef struct
{
	editor_sector_face_t *faces;
	size_t num_faces;
	editor_sector_prop_type_t prop_type;
	/* Inverted so zero-initialized and legacy static props remain solid. */
	bool prop_no_collision;
	/* A movable prop. Off by default: walking into it pushes it. On, it stops
	 * the player. A brush a node drives uses the node's option as well. */
	bool prop_stop_player;
	double prop_velocity[3];
	/* A name a node's Geometry can point at. Empty unless this prop was made
	 * referencable. Several props may share one name; they compile as one
	 * brush model. A world room has none: it is air, not a brush. */
	char ref[EDITOR_MAP_REF_NAME];
} editor_sector_t;
typedef struct { size_t a, b; } editor_sector_edge_t;
typedef struct
{
	editor_sector_vertex_t *vertices;
	size_t num_vertices;
	editor_sector_t *sectors;
	size_t num_sectors;
	/* Edges whose two faces do not share a normal, whatever their angle. */
	editor_sector_edge_t *sharp_edges;
	size_t num_sharp_edges;
	/* The names its faces point to. A copy of the map carries over only the
	 * names still in use. */
	char **materials;
	size_t num_materials;
	/* Worldspawn properties and entities, preserved in the source document. */
	editor_map_t entities;
} editor_sector_map_t;

/* All destinations must initially be zeroed. Parse/clone/compile leave the
 * destination untouched on failure. Serialize allocates a NUL-terminated
 * result owned by the caller, with length excluding its terminator. */
bool EditorSector_Init (editor_sector_map_t *map);
/* The map's own copy of a material name, for a face of that map to point to;
 * added to the map's names if it is new. NULL for a name a document cannot
 * hold (empty, 256 characters or more, or with spaces, quotes, braces or
 * parentheses) or when memory runs out. */
const char *EditorSector_Material (editor_sector_map_t *map, const char *name);
/* Give one face a material. The document is unchanged on failure. */
/* A face's alignment with its zero scales and emission read as 1, and
 * whether the picture is laid other than as it is with none at all (the
 * emission is not part of that). */
bool EditorSector_FaceAlignment (const editor_sector_face_t *face, editor_sector_alignment_t *out);
/* The multiple of its material's light a face gives: 1 unless it was given another. */
double EditorSector_FaceEmission (const editor_sector_face_t *face);
/* Align one face. The values must be finite, a shift within
 * EDITOR_SECTOR_SHIFT_LIMIT either way, a scale between
 * EDITOR_SECTOR_SCALE_MIN and EDITOR_SECTOR_SCALE_MAX in size and an
 * emission between EDITOR_SECTOR_EMISSION_MIN and EDITOR_SECTOR_EMISSION_MAX
 * (either, or zero, for 1); the rotation is kept as the same turn within a
 * whole one. The document is unchanged on failure. */
bool EditorSector_SetFaceAlignment (editor_sector_map_t *map, size_t sector, size_t face, const editor_sector_alignment_t *alignment,
	char *error, size_t error_size);
/* Whether a material may go on this sector. A liquid's name (its last path
 * part begins with '*') makes the compiler fill the whole solid with it, so a
 * world sector, which is a room's shell, would leak. A prop is a closed solid
 * and may be a liquid. */
bool EditorSector_LiquidAllowed (const editor_sector_map_t *map, size_t sector, const char *material);
bool EditorSector_SetFaceMaterial (editor_sector_map_t *map, size_t sector, size_t face, const char *material,
	char *error, size_t error_size);
/* A sector edge is a pair of vertices that share a face side. Marking it
 * sharp keeps the two sides from smoothing together. */
bool EditorSector_EdgeSharp (const editor_sector_map_t *map, size_t a, size_t b);
bool EditorSector_SetEdgeSharp (editor_sector_map_t *map, size_t a, size_t b, bool sharp,
	char *error, size_t error_size);
void EditorSector_Free (editor_sector_map_t *map);
bool EditorSector_Clone (editor_sector_map_t *dest, const editor_sector_map_t *src);
bool EditorSector_Parse (editor_sector_map_t *map, const char *text, size_t length, char *error, size_t error_size);
/* Sector sources start with the exact ASCII magic "QSECTOR 1\n". */
bool EditorSector_IsFormat (const char *text, size_t length);
bool EditorSector_Serialize (const editor_sector_map_t *map, char **out, size_t *length);
bool EditorSector_Validate (const editor_sector_map_t *map, char *error, size_t error_size);
/* Classify a point for light placement. A successful query reports whether
 * at least one world room exists and whether the point is strictly inside a
 * room and outside (including the boundary of) every solid prop. Invalid
 * documents, nonfinite/out-of-range points, and allocation failures return
 * false and report an error. */
bool EditorSector_QueryPointInOpenWorld (const editor_sector_map_t *map, const double point[3],
	bool *is_open, bool *has_world, char *error, size_t error_size);
/* Batch version: validates and builds sector shells once; up to 1024 points. */
bool EditorSector_QueryPointsInOpenWorld (const editor_sector_map_t *map, const double (*points)[3],
	size_t count, bool *is_open, bool *has_world, char *error, size_t error_size);
/* Triangles contain global vertex indices for a specified source face. Pass
 * NULL with capacity zero to query the count; invalid faces or insufficient
 * output capacity return zero. */
size_t EditorSector_TriangulateFace (const editor_sector_map_t *map, size_t sector, size_t face,
	size_t (*triangles)[3], size_t capacity);

/* Add a closed box sector, sharing existing exact-position vertices. */
bool EditorSector_AddBox (editor_sector_map_t *map, const double mins[3], const double maxs[3],
	const char *material, size_t *out_sector, char *error, size_t error_size);
bool EditorSector_AddBoxOfType (editor_sector_map_t *map, const double mins[3], const double maxs[3],
	const char *material, editor_sector_prop_type_t type, size_t *out_sector, char *error, size_t error_size);
bool EditorSector_SetPropType (editor_sector_map_t *map, size_t sector, editor_sector_prop_type_t type,
	char *error, size_t error_size);
bool EditorSector_SetPropCollisionEnabled (editor_sector_map_t *map, size_t sector, bool enabled,
	char *error, size_t error_size);
/* Stop Player on a movable prop. The document is unchanged on failure. */
bool EditorSector_SetPropStopPlayer (editor_sector_map_t *map, size_t sector, bool enabled,
	char *error, size_t error_size);
bool EditorSector_SetPropVelocity (editor_sector_map_t *map, size_t sector, const double velocity[3],
	char *error, size_t error_size);
/* The selected props share one name a node's Geometry can point at, the way
 * a brush map's Make Referencable names brushes. A world room is refused: it
 * is air. One prop is "brush" (or "brush2" and so on); several are "group".
 * A name they already share is kept. The document is unchanged on failure.
 * `name` receives the name. */
bool EditorSector_MakeReferencable (editor_sector_map_t *map, const size_t *sectors, size_t count,
	char *name, size_t name_size, char *error, size_t error_size);
/* "worldspawn", then each distinct prop ref, in sector order. */
size_t EditorSector_BrushRefs (const editor_sector_map_t *map, char names[][EDITOR_MAP_REF_NAME], size_t max);
/* Duplicate a prop as an independent sector with an offset and all its face
 * materials and entity settings. World rooms and linked portals are excluded. */
bool EditorSector_DuplicateProp (editor_sector_map_t *map, size_t sector, const double offset[3],
	size_t *out_sector, char *error, size_t error_size);
/* Vertex handles in different props (or a prop and a room) remain independent,
 * even when they occupy the same position. */
bool EditorSector_VerticesEditTogether (const editor_sector_map_t *map, size_t sector_a, size_t vertex_a,
	size_t sector_b, size_t vertex_b);
bool EditorSector_Remove (editor_sector_map_t *map, size_t sector, char *error, size_t error_size);
/* Linking is symmetric and requires identical, oppositely wound face loops. */
bool EditorSector_LinkPortal (editor_sector_map_t *map, size_t sector, size_t face, size_t other_sector, size_t other_face,
	char *error, size_t error_size);
bool EditorSector_UnlinkPortal (editor_sector_map_t *map, size_t sector, size_t face, char *error, size_t error_size);
/* These operations affect coincident vertices and reject invalid resulting solids.
 * Moving a vertex triangulates incident faces, including both sides of any
 * portal, when needed to preserve planarity; face indices may then change. */
bool EditorSector_SetVertex (editor_sector_map_t *map, size_t vertex, const double position[3], char *error, size_t error_size);
bool EditorSector_MergeVertices (editor_sector_map_t *map, size_t source, size_t target, char *error, size_t error_size);
/* Weld several chosen vertices into one at position. */
bool EditorSector_MergeVerticesAt (editor_sector_map_t *map, const size_t *vertices, size_t count, const double position[3],
	char *error, size_t error_size);
/* The same at the selected vertices' centre, falling back to the nearest
 * selected vertex's position when the centre cannot close the shells. */
bool EditorSector_MergeVerticesBest (editor_sector_map_t *map, const size_t *vertices, size_t count, char *error, size_t error_size);
/* Cleanup-only variant: merge source and linked portal aliases, without
 * changing the topology of unlinked sectors at the same position. */
bool EditorSector_MergePortalVertices (editor_sector_map_t *map, size_t source, size_t target, char *error, size_t error_size);
/* Split one planar face along a segment joining two boundary points. Any
 * affected shell edges and the opposite side of a portal are split too.
 * The two resulting faces are independent authored faces. */
bool EditorSector_CutFace (editor_sector_map_t *map, size_t sector, size_t face, const double start[3], const double end[3], char *error, size_t error_size);
/* Cut every coplanar face of the sector the segment crosses, one chord each. */
bool EditorSector_CutFaces (editor_sector_map_t *map, size_t sector, size_t face, const double start[3], const double end[3],
	char *error, size_t error_size);
/* Move one source face edge's two endpoints together. */
bool EditorSector_MoveEdge (editor_sector_map_t *map, size_t sector, size_t face, size_t edge, const double delta[3],
	char *error, size_t error_size);
/* Move a set of global vertices together; shared vertices move once. */
bool EditorSector_MoveVertices (editor_sector_map_t *map, const size_t *vertices, size_t count, const double delta[3],
	bool triangulate, char *error, size_t error_size);
bool EditorSector_MoveFace (editor_sector_map_t *map, size_t sector, size_t face, const double delta[3], char *error, size_t error_size);
bool EditorSector_Translate (editor_sector_map_t *map, size_t sector, const double delta[3], char *error, size_t error_size);
/* Move several sectors as one rigid group, validating once. Rooms joined by
 * a portal can only keep their shape when they move together like this: a
 * room moved alone drags the shared opening and shears its neighbour. The
 * list may repeat a sector. The document is unchanged on failure. */
bool EditorSector_TranslateMany (editor_sector_map_t *map, const size_t *sectors, size_t count, const double delta[3],
	char *error, size_t error_size);
/* Remove several sectors at once; the indices are those before the call and
 * may repeat. The document is unchanged if any is invalid. */
bool EditorSector_RemoveMany (editor_sector_map_t *map, const size_t *sectors, size_t count, char *error, size_t error_size);

/* Join rooms into one. Every room listed must be connected to the others
 * through portals between rooms in the list; those openings disappear, and
 * the remaining faces, with their materials and their portals to other
 * rooms, form the shell of the lowest-numbered room, which out_sector
 * reports. The other rooms are removed, so higher sector numbers shift down.
 * Props cannot be merged. The list may repeat a sector. The document is
 * unchanged on failure. */
bool EditorSector_MergeRooms (editor_sector_map_t *map, const size_t *sectors, size_t count, size_t *out_sector,
	char *error, size_t error_size);

/* Lower sector boundary surfaces to ordinary MAP brushes. Source sectors are
 * not flattened on save. On success, out owns a complete Quake MAP document. */
bool EditorSector_Compile (const editor_sector_map_t *map, editor_map_t *out, char *error, size_t error_size);
/* The same, where fences, when not NULL, holds one flag for each sector. A
 * solid static prop flagged so, one with a see-through material such as a
 * chain-link fence, becomes a func_detail_fence: it still blocks movement,
 * but cuts nothing out of the world around it, so the floor it stands on
 * stays whole behind its holes, and visibility looks through it. */
bool EditorSector_CompileFences (const editor_sector_map_t *map, const bool *fences, editor_map_t *out, char *error, size_t error_size);

#endif
