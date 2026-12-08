#include "box_world.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The most corners a face of a piece may have, and planes a piece. */
#define BOXW_CORNERS 64
#define BOXW_PLANES	 128
/* How near a plane a corner is on it, and how far a box is kept off what it
 * meets. */
#define BOXW_ON	  0.01f
#define BOXW_SKIN 0.03125f

typedef struct
{
	float normal[3], dist; /* facing out of the piece */
	int	  count;
	float corners[BOXW_CORNERS][3];
} boxw_face_t;

/* A convex part of space on the way down the tree: its faces. */
typedef struct
{
	boxw_face_t *faces;
	int			 count, room;
} boxw_part_t;

struct boxw_s
{
	boxw_node_t	 *nodes;
	boxw_plane_t *planes;
	int32_t		  node_count, plane_count, head;
	uint32_t	  solid;
	float		  extent;
	int32_t		 *piece_of; /* for each cut and side: the piece there, or -1 */
	uint8_t		 *reached;
	/* The pieces: where each one's planes begin in the pool, and how many. */
	uint32_t	 *first, *planes_in;
	uint32_t	  pieces, pieces_room;
	boxw_plane_t *pool;
	uint32_t	  pool_count, pool_room;
	bool		  failed;
};

static float Dot (const float a[3], const float b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void Cross (const float a[3], const float b[3], float out[3])
{
	const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
	out[0] = x;
	out[1] = y;
	out[2] = z;
}

/* A square on a plane, larger than the world. */
static void BoxW_Sheet (boxw_face_t *face, const float normal[3], float dist, float extent)
{
	int axis = 0;
	for (int k = 1; k < 3; ++k)
		if (fabsf (normal[k]) > fabsf (normal[axis])) axis = k;
	float up[3] = {0, 0, 0}, right[3], middle[3];
	up[axis == 2 ? 0 : 2] = 1;
	const float along = Dot (up, normal);
	for (int k = 0; k < 3; ++k)
		up[k] -= normal[k] * along;
	const float length = sqrtf (Dot (up, up));
	for (int k = 0; k < 3; ++k)
	{
		up[k] *= extent * 4 / length;
		middle[k] = normal[k] * dist;
	}
	Cross (up, normal, right);
	memcpy (face->normal, normal, sizeof (face->normal));
	face->dist = dist;
	face->count = 4;
	for (int k = 0; k < 3; ++k)
	{
		face->corners[0][k] = middle[k] - right[k] + up[k];
		face->corners[1][k] = middle[k] + right[k] + up[k];
		face->corners[2][k] = middle[k] + right[k] - up[k];
		face->corners[3][k] = middle[k] - right[k] - up[k];
	}
}

/* Keeps what of a face is behind a plane. False if nothing is left. */
static bool BoxW_Cut (boxw_face_t *face, const float normal[3], float dist)
{
	float	 side[BOXW_CORNERS];
	bool	 front = false, back = false;
	const int n = face->count;
	for (int i = 0; i < n; ++i)
	{
		side[i] = Dot (face->corners[i], normal) - dist;
		if (side[i] > BOXW_ON) front = true;
		if (side[i] < -BOXW_ON) back = true;
	}
	if (!back) return false; /* all of it on the plane or in front: gone */
	if (!front) return true;
	float out[BOXW_CORNERS][3];
	int	  count = 0;
	for (int i = 0; i < n && count < BOXW_CORNERS - 1; ++i)
	{
		const int	 next = (i + 1) % n;
		const float *a = face->corners[i], *b = face->corners[next];
		if (side[i] <= BOXW_ON) memcpy (out[count++], a, sizeof (out[0]));
		if ((side[i] > BOXW_ON && side[next] < -BOXW_ON) || (side[i] < -BOXW_ON && side[next] > BOXW_ON))
		{
			const float t = side[i] / (side[i] - side[next]);
			for (int k = 0; k < 3; ++k)
				out[count][k] = a[k] + (b[k] - a[k]) * t;
			++count;
		}
	}
	if (count < 3) return false;
	face->count = count;
	memcpy (face->corners, out, sizeof (out[0]) * (size_t)count);
	return true;
}

static bool BoxW_PartAdd (boxw_part_t *part, const boxw_face_t *face)
{
	if (part->count == part->room)
	{
		const int	 room = part->room ? part->room * 2 : 16;
		boxw_face_t *grown = realloc (part->faces, (size_t)room * sizeof (*grown));
		if (!grown) return false;
		part->faces = grown;
		part->room = room;
	}
	part->faces[part->count++] = *face;
	return true;
}

static bool BoxW_AddPlane (boxw_t *w, const float normal[3], float dist)
{
	if (w->pool_count == w->pool_room)
	{
		const uint32_t room = w->pool_room ? w->pool_room * 2 : 1024;
		boxw_plane_t  *grown = realloc (w->pool, (size_t)room * sizeof (*grown));
		if (!grown) return false;
		w->pool = grown;
		w->pool_room = room;
	}
	memcpy (w->pool[w->pool_count].normal, normal, sizeof (w->pool[0].normal));
	w->pool[w->pool_count++].dist = dist;
	return true;
}

/* Whether a piece being made has a plane already, near enough. */
static bool BoxW_HasPlane (const boxw_t *w, uint32_t first, const float normal[3], float dist)
{
	for (uint32_t i = first; i < w->pool_count; ++i)
		if (Dot (w->pool[i].normal, normal) > 0.9999f && fabsf (w->pool[i].dist - dist) < 0.02f) return true;
	return false;
}

/* A solid part of space is a piece: its faces' planes, and the planes a
 * box needs besides. */
static int32_t BoxW_MakePiece (boxw_t *w, const boxw_part_t *part)
{
	if (w->pieces == w->pieces_room)
	{
		const uint32_t room = w->pieces_room ? w->pieces_room * 2 : 256;
		uint32_t	  *first = realloc (w->first, (size_t)room * sizeof (*first));
		if (first) w->first = first;
		uint32_t *planes_in = realloc (w->planes_in, (size_t)room * sizeof (*planes_in));
		if (planes_in) w->planes_in = planes_in;
		if (!first || !planes_in) return -1;
		w->pieces_room = room;
	}
	const uint32_t first = w->pool_count;
	float		   mins[3] = {1e30f, 1e30f, 1e30f}, maxs[3] = {-1e30f, -1e30f, -1e30f};
	for (int f = 0; f < part->count; ++f)
	{
		const boxw_face_t *face = &part->faces[f];
		if (!BoxW_HasPlane (w, first, face->normal, face->dist) && !BoxW_AddPlane (w, face->normal, face->dist)) return -1;
		for (int i = 0; i < face->count; ++i)
			for (int k = 0; k < 3; ++k)
			{
				if (face->corners[i][k] < mins[k]) mins[k] = face->corners[i][k];
				if (face->corners[i][k] > maxs[k]) maxs[k] = face->corners[i][k];
			}
	}
	/* Square to each axis. */
	for (int k = 0; k < 3; ++k)
		for (int sign = -1; sign <= 1; sign += 2)
		{
			float normal[3] = {0, 0, 0};
			normal[k] = (float)sign;
			const float dist = sign > 0 ? maxs[k] : -mins[k];
			if (w->pool_count - first < BOXW_PLANES && !BoxW_HasPlane (w, first, normal, dist) && !BoxW_AddPlane (w, normal, dist)) return -1;
		}
	/* Along each edge and square to an axis, where that bounds the piece. */
	for (int f = 0; f < part->count; ++f)
	{
		const boxw_face_t *face = &part->faces[f];
		for (int i = 0; i < face->count; ++i)
		{
			const float *a = face->corners[i], *b = face->corners[(i + 1) % face->count];
			float		 edge[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			const float	 length = sqrtf (Dot (edge, edge));
			if (length < 0.5f) continue;
			for (int k = 0; k < 3; ++k)
				edge[k] /= length;
			for (int k = 0; k < 3; ++k)
				for (int sign = -1; sign <= 1; sign += 2)
				{
					float axis[3] = {0, 0, 0}, normal[3];
					axis[k] = (float)sign;
					Cross (edge, axis, normal);
					const float across = sqrtf (Dot (normal, normal));
					if (across < 0.5f) continue;
					for (int j = 0; j < 3; ++j)
						normal[j] /= across;
					const float dist = Dot (a, normal);
					bool		bounds = true;
					for (int g = 0; g < part->count && bounds; ++g)
						for (int c = 0; c < part->faces[g].count && bounds; ++c)
							if (Dot (part->faces[g].corners[c], normal) - dist > 0.1f) bounds = false;
					if (!bounds || w->pool_count - first >= BOXW_PLANES || BoxW_HasPlane (w, first, normal, dist)) continue;
					if (!BoxW_AddPlane (w, normal, dist)) return -1;
				}
		}
	}
	w->first[w->pieces] = first;
	w->planes_in[w->pieces] = w->pool_count - first;
	return (int32_t)w->pieces++;
}

/* Goes down the tree with the part of space each cut leaves. */
static void BoxW_Descend (boxw_t *w, int32_t node, const boxw_part_t *part)
{
	if (w->failed) return;
	if (node < 0 || node >= w->node_count || w->reached[node] || w->nodes[node].plane < 0 || w->nodes[node].plane >= w->plane_count)
	{
		w->failed = true;
		return;
	}
	w->reached[node] = 1;
	const boxw_plane_t *plane = &w->planes[w->nodes[node].plane];
	for (int side = 0; side < 2 && !w->failed; ++side)
	{
		const int32_t child = w->nodes[node].children[side];
		const bool	  solid = child < 0 && child > -32 && ((w->solid >> -child) & 1);
		if (child < 0 && !solid) continue;
		/* In front of the plane is behind the plane turned round. */
		const float sign = side ? 1.0f : -1.0f, normal[3] = {plane->normal[0] * sign, plane->normal[1] * sign, plane->normal[2] * sign}, dist = plane->dist * sign;
		boxw_part_t half = {NULL, 0, 0};
		boxw_face_t face;
		bool		whole = true;
		for (int f = 0; f < part->count && whole; ++f)
		{
			face = part->faces[f];
			if (BoxW_Cut (&face, normal, dist)) whole = BoxW_PartAdd (&half, &face);
		}
		/* And the cut itself, as much of it as lies in the part. */
		BoxW_Sheet (&face, normal, dist, w->extent);
		bool lies = true;
		for (int f = 0; f < part->count && lies; ++f)
			lies = BoxW_Cut (&face, part->faces[f].normal, part->faces[f].dist);
		if (lies && whole) whole = BoxW_PartAdd (&half, &face);
		if (!whole) w->failed = true;
		/* Fewer than four faces enclose nothing: a part with no room in it. */
		else if (half.count >= 4)
		{
			if (child >= 0) BoxW_Descend (w, child, &half);
			else if ((w->piece_of[node * 2 + side] = BoxW_MakePiece (w, &half)) < 0)
				w->failed = true;
		}
		else if (child >= 0)
			/* Nothing can be there, but the cuts below are still part of the tree. */
			BoxW_Descend (w, child, &half);
		free (half.faces);
	}
}

void BoxWorld_Free (boxw_t *w)
{
	if (!w) return;
	free (w->nodes);
	free (w->planes);
	free (w->piece_of);
	free (w->reached);
	free (w->first);
	free (w->planes_in);
	free (w->pool);
	free (w);
}

boxw_t *BoxWorld_Build (const boxw_node_t *nodes, int32_t node_count, const boxw_plane_t *planes, int32_t plane_count, int32_t head, uint32_t solid, float extent)
{
	if (node_count < 0 || plane_count < 0 || (node_count && (!nodes || !planes)) || !(extent > 0) || !isfinite (extent)) return NULL;
	if (head >= node_count) return NULL;
	for (int32_t i = 0; i < plane_count; ++i)
	{
		const float length = Dot (planes[i].normal, planes[i].normal);
		if (!isfinite (length + planes[i].dist) || length < 0.98f || length > 1.02f) return NULL;
	}
	boxw_t *w = calloc (1, sizeof (*w));
	if (!w) return NULL;
	w->node_count = node_count;
	w->plane_count = plane_count;
	w->head = head;
	w->solid = solid;
	w->extent = extent;
	if (node_count)
	{
		w->nodes = malloc ((size_t)node_count * sizeof (*nodes));
		w->planes = malloc ((size_t)(plane_count ? plane_count : 1) * sizeof (*planes));
		w->piece_of = malloc ((size_t)node_count * 2 * sizeof (*w->piece_of));
		w->reached = calloc ((size_t)node_count, 1);
		if (!w->nodes || !w->planes || !w->piece_of || !w->reached)
		{
			BoxWorld_Free (w);
			return NULL;
		}
		memcpy (w->nodes, nodes, (size_t)node_count * sizeof (*nodes));
		memcpy (w->planes, planes, (size_t)plane_count * sizeof (*planes));
		for (int32_t i = 0; i < node_count * 2; ++i)
			w->piece_of[i] = -1;
	}
	if (head >= 0)
	{
		/* All of space, to begin with: a box as large as the world. */
		boxw_part_t all = {NULL, 0, 0};
		bool		whole = true;
		for (int k = 0; k < 3 && whole; ++k)
			for (int sign = -1; sign <= 1 && whole; sign += 2)
			{
				float normal[3] = {0, 0, 0};
				normal[k] = (float)sign;
				boxw_face_t face;
				BoxW_Sheet (&face, normal, extent, extent);
				whole = BoxW_PartAdd (&all, &face);
			}
		/* Each side of the box is cut down by the others. */
		for (int f = 0; f < all.count && whole; ++f)
			for (int g = 0; g < all.count && whole; ++g)
				if (f != g) whole = BoxW_Cut (&all.faces[f], all.faces[g].normal, all.faces[g].dist);
		if (!whole) w->failed = true;
		else
			BoxW_Descend (w, head, &all);
		free (all.faces);
	}
	if (w->failed)
	{
		BoxWorld_Free (w);
		return NULL;
	}
	return w;
}

uint32_t BoxWorld_Pieces (const boxw_t *w)
{
	return w ? w->pieces : 0;
}

uint32_t BoxWorld_Planes (const boxw_t *w)
{
	return w ? w->pool_count : 0;
}

int BoxWorld_PieceCorners (const boxw_t *w, uint32_t piece, const float mins[3], const float maxs[3], float (*corners)[3], int room)
{
	if (!w || piece >= w->pieces || room < 1) return 0;
	for (int k = 0; k < 3; ++k)
		if (!(mins[k] < maxs[k])) return 0;
	/* The piece's own planes, and the six of the box it is cut down to. A
	 * piece is where it is behind all of its planes, so each plane's face of
	 * it is the plane cut down by all the others; its corners are the faces'. */
	boxw_plane_t planes[BOXW_PLANES + 6];
	int			 count = 0;
	for (uint32_t i = 0; i < w->planes_in[piece] && count < BOXW_PLANES; ++i)
		planes[count++] = w->pool[w->first[piece] + i];
	float reach = 1;
	for (int k = 0; k < 3; ++k)
	{
		reach = fmaxf (reach, fmaxf (fabsf (mins[k]), fabsf (maxs[k])));
		/* Not where the piece has a plane already: a face on two planes that
		 * are one is cut away by each, and lost. */
		for (int sign = -1; sign <= 1; sign += 2)
		{
			boxw_plane_t side = {{0, 0, 0}, sign > 0 ? maxs[k] : -mins[k]};
			side.normal[k] = (float)sign;
			bool known = false;
			for (int i = 0; i < count && !known; ++i)
				known = Dot (planes[i].normal, side.normal) > 0.9999f && fabsf (planes[i].dist - side.dist) < 0.02f;
			if (!known) planes[count++] = side;
		}
	}
	int found = 0;
	for (int i = 0; i < count; ++i)
	{
		boxw_face_t face;
		BoxW_Sheet (&face, planes[i].normal, planes[i].dist, reach);
		bool left = true;
		for (int j = 0; j < count && left; ++j)
			if (j != i) left = BoxW_Cut (&face, planes[j].normal, planes[j].dist);
		if (!left) continue;
		for (int c = 0; c < face.count; ++c)
		{
			bool known = false;
			for (int f = 0; f < found && !known; ++f)
			{
				const float d[3] = {corners[f][0] - face.corners[c][0], corners[f][1] - face.corners[c][1], corners[f][2] - face.corners[c][2]};
				known = Dot (d, d) < BOXW_ON * BOXW_ON;
			}
			if (known) continue;
			if (found == room) return found;
			memcpy (corners[found++], face.corners[c], sizeof (corners[0]));
		}
	}
	return found;
}

int32_t BoxWorld_PieceOf (const boxw_t *w, int32_t node, int side)
{
	if (!w || node < 0 || node >= w->node_count || side < 0 || side > 1) return -1;
	return w->piece_of[node * 2 + side];
}

typedef struct
{
	const boxw_t		*world;
	const float			*start, *end, *mins, *maxs;
	float				 reach[3]; /* how far the box goes from its place along each axis, at most */
	boxw_trace_t		*trace;
	const boxw_filter_t *filter;
} boxw_sweep_t;

/* A stop the filter put on the way, at `at`, held from `normal`: the
 * plane is where the box's face that way is then. */
static void BoxW_HeldAt (const boxw_sweep_t *s, float at, const float normal[3])
{
	float length = sqrtf (Dot (normal, normal)), n[3], place[3], corner[3];
	if (!(length > 1e-6f))
	{
		/* Held from no way given: from the way it came. */
		for (int k = 0; k < 3; ++k)
			n[k] = s->start[k] - s->end[k];
		length = sqrtf (Dot (n, n));
		if (!(length > 1e-6f))
		{
			n[0] = n[1] = 0;
			n[2] = length = 1;
		}
	}
	else
		memcpy (n, normal, sizeof (n));
	for (int k = 0; k < 3; ++k)
	{
		n[k] /= length;
		place[k] = s->start[k] + (s->end[k] - s->start[k]) * at;
		corner[k] = n[k] < 0 ? s->maxs[k] : s->mins[k];
	}
	s->trace->fraction = at;
	memcpy (s->trace->normal, n, sizeof (n));
	s->trace->dist = Dot (n, place) + Dot (n, corner);
}

/* The filter's say over a piece the box begins in or meets at `from`:
 * where on to `until` it holds the box, or more than `until`. */
static float BoxW_Held (const boxw_sweep_t *s, uint32_t piece, float from, float until, float normal[3])
{
	normal[0] = normal[1] = normal[2] = 0;
	return s->filter->held (s->filter->user, piece, s->start, s->end, s->mins, s->maxs, from, until, normal);
}

static bool BoxW_Asked (const boxw_sweep_t *s, uint32_t piece)
{
	return s->filter && s->filter->held && piece < s->filter->count && (!s->filter->asked || s->filter->asked[piece]);
}

/* The box against one piece: where on its way it first is inside all of
 * the piece's planes, each moved out by as far as the box reaches. */
static void BoxW_Meet (const boxw_sweep_t *s, uint32_t piece)
{
	const boxw_t	   *w = s->world;
	const boxw_plane_t *planes = w->pool + w->first[piece], *met = NULL;
	float				enter = -INFINITY, leave = 1;
	bool				starts_out = false, ends_out = false;
	for (uint32_t i = 0; i < w->planes_in[piece]; ++i)
	{
		const boxw_plane_t *plane = &planes[i];
		/* The corner of the box that is furthest into the plane. */
		float corner[3];
		for (int k = 0; k < 3; ++k)
			corner[k] = plane->normal[k] < 0 ? s->maxs[k] : s->mins[k];
		const float dist = plane->dist - Dot (corner, plane->normal);
		const float before = Dot (s->start, plane->normal) - dist, after = Dot (s->end, plane->normal) - dist;
		if (after > 0) ends_out = true;
		if (before > 0) starts_out = true;
		/* Outside this plane all the way and not coming nearer: it is missed. */
		if (before > 0 && after >= before) return;
		/* Already within the skin of it and still outside it at the end: the
		 * box only slides along it, and never reaches the piece behind it. A
		 * box sliding down a wall a little into the skin was otherwise met by
		 * the piece below a cut inside the wall, as a floor in the air. */
		if (before > 0 && before <= BOXW_SKIN && after > 0) return;
		if (before <= 0 && after <= 0) continue;
		if (before > after)
		{
			const float f = (before - BOXW_SKIN) / (before - after);
			if (f > enter)
			{
				enter = f;
				met = plane;
			}
		}
		else
		{
			const float f = (before + BOXW_SKIN) / (before - after);
			if (f < leave) leave = f;
		}
	}
	if (!starts_out)
	{
		if (BoxW_Asked (s, piece))
		{
			/* In a piece the filter has a say over: stuck only if held where it begins. */
			const float until = leave < 1 ? leave : 1;
			float		normal[3];
			const float held = BoxW_Held (s, piece, 0, until, normal);
			if (held > until) return;
			if (held > 0)
			{
				if (held < s->trace->fraction) BoxW_HeldAt (s, held, normal);
				return;
			}
		}
		s->trace->startsolid = true;
		if (!ends_out) s->trace->allsolid = true;
		return;
	}
	/* A box that starts within the skin of a plane and goes across it is met
	 * where it is, however slowly it goes: its way in is from before the move
	 * began, so `enter` may be far below 0. Holding that to -1 or more let a
	 * box slide 0.004 off one face of a creased wall through the other, into
	 * the wall, where the next tick found it stuck and put it back: a player
	 * hung in the air against the wall. */
	if (met && enter < leave && enter < s->trace->fraction)
	{
		const float from = enter < 0 ? 0 : enter;
		if (BoxW_Asked (s, piece))
		{
			const float until = leave < 1 ? leave : 1;
			float		normal[3];
			const float held = BoxW_Held (s, piece, from, until, normal);
			if (held > until) return; /* through it */
			if (held > from)
			{
				if (held < s->trace->fraction) BoxW_HeldAt (s, held, normal);
				return;
			}
		}
		s->trace->fraction = from;
		memcpy (s->trace->normal, met->normal, sizeof (s->trace->normal));
		s->trace->dist = met->dist;
	}
}

/* Down the tree with a stretch of the way: into both sides of a cut the
 * box may reach across. */
static void BoxW_Sweep (const boxw_sweep_t *s, int32_t node, float from, float to, const float a[3], const float b[3])
{
	const boxw_t *w = s->world;
	while (node >= 0)
	{
		if (s->trace->fraction <= from) return; /* something nearer has been met already */
		const boxw_node_t  *cut = &w->nodes[node];
		const boxw_plane_t *plane = &w->planes[cut->plane];
		const float before = Dot (a, plane->normal) - plane->dist, after = Dot (b, plane->normal) - plane->dist;
		const float reach = fabsf (s->reach[0] * plane->normal[0]) + fabsf (s->reach[1] * plane->normal[1]) + fabsf (s->reach[2] * plane->normal[2]);
		int			side;
		if (before >= reach && after >= reach) side = 0;
		else if (before < -reach && after < -reach)
			side = 1;
		else
		{
			/* It may be on both sides: the near side first, as far as it can
			 * be there, and then the far side from where it can be there. */
			float near_until, far_from;
			if (before < after)
			{
				const float span = 1 / (before - after);
				side = 1;
				far_from = (before + reach + BOXW_SKIN) * span;
				near_until = (before - reach + BOXW_SKIN) * span;
			}
			else if (before > after)
			{
				const float span = 1 / (before - after);
				side = 0;
				far_from = (before - reach - BOXW_SKIN) * span;
				near_until = (before + reach + BOXW_SKIN) * span;
			}
			else
			{
				side = 0;
				near_until = 1;
				far_from = 0;
			}
			near_until = near_until < 0 ? 0 : near_until > 1 ? 1 : near_until;
			far_from = far_from < 0 ? 0 : far_from > 1 ? 1 : far_from;
			float middle[3];
			for (int k = 0; k < 3; ++k)
				middle[k] = a[k] + (b[k] - a[k]) * near_until;
			const int32_t near_child = cut->children[side], far_child = cut->children[side ^ 1];
			if (near_child >= 0) BoxW_Sweep (s, near_child, from, from + (to - from) * near_until, a, middle);
			else if (w->piece_of[node * 2 + side] >= 0)
				BoxW_Meet (s, (uint32_t)w->piece_of[node * 2 + side]);
			float rest[3];
			for (int k = 0; k < 3; ++k)
				rest[k] = a[k] + (b[k] - a[k]) * far_from;
			if (far_child >= 0) BoxW_Sweep (s, far_child, from + (to - from) * far_from, to, rest, b);
			else if (w->piece_of[node * 2 + (side ^ 1)] >= 0)
				BoxW_Meet (s, (uint32_t)w->piece_of[node * 2 + (side ^ 1)]);
			return;
		}
		if (cut->children[side] < 0)
		{
			if (w->piece_of[node * 2 + side] >= 0) BoxW_Meet (s, (uint32_t)w->piece_of[node * 2 + side]);
			return;
		}
		node = cut->children[side];
	}
}

void BoxWorld_Sweep (const boxw_t *w, const float start[3], const float end[3], const float mins[3], const float maxs[3], boxw_trace_t *trace)
{
	BoxWorld_SweepFiltered (w, start, end, mins, maxs, NULL, trace);
}

void BoxWorld_SweepFiltered (
	const boxw_t *w, const float start[3], const float end[3], const float mins[3], const float maxs[3], const boxw_filter_t *filter, boxw_trace_t *trace)
{
	if (!trace) return;
	memset (trace, 0, sizeof (*trace));
	trace->fraction = 1;
	if (!w || !start || !end || !mins || !maxs || w->head < 0) return;
	for (int k = 0; k < 3; ++k)
		if (!isfinite (start[k] + end[k] + mins[k] + maxs[k]) || mins[k] > maxs[k]) return;
	boxw_sweep_t s = {w, start, end, mins, maxs, {0, 0, 0}, trace, filter};
	for (int k = 0; k < 3; ++k)
		s.reach[k] = fabsf (mins[k]) > fabsf (maxs[k]) ? fabsf (mins[k]) : fabsf (maxs[k]);
	BoxW_Sweep (&s, w->head, 0, 1, start, end);
}
