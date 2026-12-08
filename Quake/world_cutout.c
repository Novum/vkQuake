/*
Collision with cutouts: the holes the renderer cuts in a '{' texture, or a
material with an opacity picture, are holes for traces too.

A map's own trees do not know which solid is a fence: hull 0 says solid or
not, and hulls 1 and 2 are cut for boxes and have no faces at all. So each
trace is done as before, and then asked whether what stopped it was a
cutout's solid. Only then is it done again here, from the faces:

- A point is stopped by a cutout only where it meets the front of one of the
  cutout's drawn faces at a texel the alpha test keeps (or a drawn face of it
  that is not a cutout). Faces are drawn from the front only, so seen from
  behind a cutout face is not there, and a trace that goes in through a hole
  goes through the solid behind it until it is in the open again. Other
  solid it comes to on the way stops it: a fence standing on a floor does not
  let a shot through the floor.
- A box is stopped by a cutout wherever a texel the test keeps lies inside
  the box's outline seen square on to one of the cutout's faces: on either
  side of the brush, and however thick it is. So a player cannot squeeze
  through a mesh whose holes are smaller than they are, but walks through a
  hole they fit through. A drawn face of the cutout that is not a cutout (a
  fence's frame) stops a box that goes across it.

Which solid is a cutout's is worked out once for a brush model: each drawn
face is pushed a little way into the solid behind it, down the tree, to the
leaves it bounds. A leaf with a cutout face is a cutout's; one with only other
faces is not; one with none at all is inside something, and a point going
through a cutout may go on through it while it stays near the cutout's faces.
*/

#include "quakedef.h"
#include "box_world.h"
#include "cutout_mask.h"
#include "phys_box3d.h"
#include "world_cutout.h"

/* How far into the solid behind it a face is pushed to find the leaves it
 * bounds, and how far past a cut a point is looked for. */
#define CW_BEHIND 0.05f
#define CW_PAST	  0.01f
/* How near a face's edge a point is on it. */
#define CW_ON_EDGE 0.05f
/* The most corners a face being pushed can have. */
#define CW_CORNERS 128
/* A box is kept this far off what it meets, as box_world.c keeps it. */
#define CW_SKIN 0.03125f
/* For a Box3D body, which Box3D holds off before it touches: a face that is
 * not a cutout's holds a shape this near it, on either side. */
#define CW_BODY_SKIN (-1.0f)
/* How often, at most, a box going through a cutout is asked whether it is
 * held, along the stretch it is in the cutout's solid; then the place it is
 * first held is halved down to this many times. */
#define CW_SAMPLES 32
#define CW_HALVINGS 12

typedef struct cutout_world_s cutout_world_t;

static void CW_Negate (const vec3_t in, vec3_t out)
{
	out[0] = -in[0];
	out[1] = -in[1];
	out[2] = -in[2];
}

static void CW_ClearBounds (float mins[3], float maxs[3])
{
	mins[0] = mins[1] = mins[2] = 1e30f;
	maxs[0] = maxs[1] = maxs[2] = -1e30f;
}

static void CW_AddToBounds (const float p[3], float mins[3], float maxs[3])
{
	for (int k = 0; k < 3; ++k)
	{
		mins[k] = q_min (mins[k], p[k]);
		maxs[k] = q_max (maxs[k], p[k]);
	}
}

typedef struct
{
	int			   surface;	 /* in the model's surfaces */
	cutout_mask_t *mask;	 /* NULL for a face that is not a cutout */
	vec3_t		   normal;	 /* facing out of the solid */
	float		   dist;
	float		   mins[3], maxs[3];
	float		   uv_min[2], uv_max[2]; /* the face's texture coordinates, as the shader has them */
} cw_face_t;

/* A leaf of hull 0 a drawn face bounds, by the cut it hangs from: slot =
 * cut * 2 + side. */
typedef struct
{
	int32_t	 slot;
	uint32_t first, count; /* in faces_of */
	qboolean cutout;	   /* a cutout's face bounds it */
	float	 mins[3], maxs[3];
} cw_leaf_t;

struct cutout_world_s
{
	cw_face_t *faces;
	int		   face_count;
	uint32_t  *faces_of;
	cw_leaf_t *leaves; /* by slot, in order */
	int		   leaf_count;
	float	   mins[3], maxs[3]; /* of the cutout faces */
	/* For boxes, once the model's pieces are made: which pieces are a
	 * cutout's, and the leaf of each. */
	qmodel_t *model;
	qboolean  pieces_tried;
	uint32_t  piece_count;
	uint8_t *piece_asked;
	int32_t *piece_leaf;
	float	 piece_mins[3], piece_maxs[3]; /* of those pieces: a box that goes nowhere near them is not asked about */
};

/*
===============================================================================

WHAT A CUTOUT TEXTURE KEEPS

===============================================================================
*/

static qboolean CW_TextureIsCutout (const texture_t *tx)
{
	return tx && (tx->type == TEXTYPE_CUTOUT || (tx->gltexture && (tx->gltexture->flags & TEXPREF_ALPHACUTOUT)));
}

/* The alpha the renderer draws a cutout texture with, from the picture it
 * loaded for it: the material file's picture, kept; or an image file of the
 * texture's name, read again; or the map's own texels, whose last colour is
 * the one that is not drawn. */
static cutout_mask_t *CW_MaskFor (texture_t *tx, const qmodel_t *owner)
{
	if (tx->cutout_mask_tried) return tx->cutout_mask;
	tx->cutout_mask_tried = true;
	if (tx->material_pixels && tx->material_width > 0 && tx->material_height > 0)
		return tx->cutout_mask = CutoutMask_Build (tx->material_pixels + 3, 4, tx->material_width, tx->material_height);

	char	 mapname[MAX_OSPATH], path[MAX_OSPATH], material[sizeof (tx->material)];
	unsigned min_path_id = 0;
	q_strlcpy (material, tx->material[0] ? tx->material : tx->name, sizeof (material));
	if (owner)
	{
		COM_StripExtension (owner->name + (strncmp (owner->name, "maps/", 5) ? 0 : 5), mapname, sizeof (mapname));
		min_path_id = owner->is_worldmodel ? 0 : owner->path_id;
	}
	else
		mapname[0] = 0;
	for (int place = 0; place < 2; ++place)
	{
		if (place == 0 && !mapname[0]) continue;
		if (place == 0)
			q_snprintf (path, sizeof (path), "textures/%s/%s", mapname, material);
		else
			q_snprintf (path, sizeof (path), "textures/%s", material);
		int			   width, height;
		enum srcformat format = SRC_RGBA;
		byte		  *pixels = Image_LoadImage (path, &width, &height, &format, min_path_id);
		if (!pixels) continue;
		if (format == SRC_RGBA)
			tx->cutout_mask = CutoutMask_Build (pixels + 3, 4, width, height);
		else if (format == SRC_INDEXED && width > 0 && height > 0)
		{
			byte *alpha = (byte *)malloc ((size_t)width * height);
			if (alpha)
			{
				for (size_t i = 0; i < (size_t)width * height; ++i)
					alpha[i] = pixels[i] == 255 ? 0 : 255;
				tx->cutout_mask = CutoutMask_Build (alpha, 1, width, height);
				free (alpha);
			}
		}
		Mem_Free (pixels);
		return tx->cutout_mask;
	}

	/* The map's own texels: a '{' texture's index 255 is a hole. */
	if (tx->type == TEXTYPE_CUTOUT && tx->width > 0 && tx->height > 0 && tx->offsets[0] >= sizeof (texture_t))
	{
		const byte *texels = (const byte *)tx + tx->offsets[0];
		byte	   *alpha = (byte *)malloc ((size_t)tx->width * tx->height);
		if (alpha)
		{
			for (size_t i = 0; i < (size_t)tx->width * tx->height; ++i)
				alpha[i] = texels[i] == 255 ? 0 : 255;
			tx->cutout_mask = CutoutMask_Build (alpha, 1, (int)tx->width, (int)tx->height);
			free (alpha);
		}
	}
	return tx->cutout_mask;
}

void SV_CutoutMaskFree (texture_t *tx)
{
	if (!tx) return;
	CutoutMask_Free (tx->cutout_mask);
	tx->cutout_mask = NULL;
	tx->cutout_mask_tried = false;
}

/* The mask a face is drawn with: NULL for a face that is not a cutout, or
 * one whose texture has no holes. */
static cutout_mask_t *CW_FaceMask (const msurface_t *s, const qmodel_t *owner)
{
	if (!s->texinfo || (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_NOTEXTURE))) return NULL;
	texture_t *tx = s->texinfo->texture;
	if (!CW_TextureIsCutout (tx)) return NULL;
	cutout_mask_t *mask = CW_MaskFor (tx, owner);
	return CutoutMask_HasHoles (mask) ? mask : NULL;
}

static void CW_FaceUV (const msurface_t *s, const float p[3], float uv[2])
{
	const mtexinfo_t *ti = s->texinfo;
	const float		  w = ti->texture && ti->texture->width ? (float)ti->texture->width : 64.0f;
	const float		  h = ti->texture && ti->texture->height ? (float)ti->texture->height : 64.0f;
	uv[0] = (float)(((double)p[0] * ti->vecs[0][0] + (double)p[1] * ti->vecs[0][1] + (double)p[2] * ti->vecs[0][2] + ti->vecs[0][3]) / w);
	uv[1] = (float)(((double)p[0] * ti->vecs[1][0] + (double)p[1] * ti->vecs[1][1] + (double)p[2] * ti->vecs[1][2] + ti->vecs[1][3]) / h);
}

/* A face's corners, in order. */
static int CW_FaceCorners (const qmodel_t *model, const msurface_t *s, float (*corners)[3], int room)
{
	int count = 0;
	for (int i = 0; i < s->numedges && count < room; ++i)
	{
		const int		 e = model->surfedges[s->firstedge + i];
		const mvertex_t *v = e >= 0 ? &model->vertexes[model->edges[e].v[0]] : &model->vertexes[model->edges[-e].v[1]];
		VectorCopy (v->position, corners[count]);
		++count;
	}
	return count;
}

static void CW_FaceNormal (const msurface_t *s, vec3_t normal, float *dist)
{
	if (s->flags & SURF_PLANEBACK)
	{
		CW_Negate (s->plane->normal, normal);
		*dist = -s->plane->dist;
	}
	else
	{
		VectorCopy (s->plane->normal, normal);
		*dist = s->plane->dist;
	}
}

/* Whether p, on a face's plane, is on the face. */
static qboolean CW_OnFace (const qmodel_t *model, const msurface_t *s, const float p[3])
{
	float corners[CW_CORNERS][3];
	vec3_t normal;
	float dist;
	const int n = CW_FaceCorners (model, s, corners, CW_CORNERS);
	if (n < 3) return false;
	CW_FaceNormal (s, normal, &dist);
	int inside = 0, outside = 0;
	for (int i = 0; i < n; ++i)
	{
		const float *a = corners[i], *b = corners[(i + 1) % n];
		vec3_t		 edge, to, across;
		VectorSubtract (b, a, edge);
		VectorSubtract (p, a, to);
		CrossProduct (edge, to, across);
		const float length = VectorLength (edge);
		if (length < 1e-4f) continue;
		/* How far p is from the edge's line, on the plane, and which side. */
		const float side = DotProduct (across, normal) / length;
		if (side > CW_ON_EDGE) ++inside;
		else if (side < -CW_ON_EDGE)
			++outside;
	}
	/* Corners go round one way or the other: on the face, p is on one side
	 * of every edge, or near it. */
	return !(inside && outside);
}

/*
===============================================================================

WHICH LEAVES ARE A CUTOUT'S

===============================================================================
*/

typedef struct
{
	const qmodel_t *model;
	const hull_t   *hull;
	int				face;
	/* The leaves found: slot and face, and room for more. */
	int32_t (*pairs)[2];
	int count, room;
	qboolean failed;
} cw_build_t;

static void CW_AddPair (cw_build_t *b, int32_t slot)
{
	for (int i = b->count - 1; i >= 0 && b->pairs[i][1] == b->face; --i)
		if (b->pairs[i][0] == slot) return;
	if (b->count == b->room)
	{
		const int room = b->room ? b->room * 2 : 256;
		int32_t (*grown)[2] = realloc (b->pairs, (size_t)room * sizeof (*grown));
		if (!grown)
		{
			b->failed = true;
			return;
		}
		b->pairs = grown;
		b->room = room;
	}
	b->pairs[b->count][0] = slot;
	b->pairs[b->count][1] = b->face;
	++b->count;
}

/* Down the tree from side `side` of cut `node`, with what of a face lies there. */
static void CW_Push (cw_build_t *b, int node, int side, float (*corners)[3], int n, int depth)
{
	if (b->failed || n < 3 || depth > 256) return;
	const int child = b->hull->clipnodes[node].children[side];
	if (child < 0)
	{
		if (child == CONTENTS_SOLID) CW_AddPair (b, node * 2 + side);
		return;
	}
	if (child < b->hull->firstclipnode || child > b->hull->lastclipnode) return;
	const mplane_t *plane = b->hull->planes + b->hull->clipnodes[child].planenum;
	float			d[CW_CORNERS];
	qboolean		front = false, back = false;
	for (int i = 0; i < n; ++i)
	{
		d[i] = DotProduct (corners[i], plane->normal) - plane->dist;
		if (d[i] >= 0) front = true;
		else back = true;
	}
	if (!back)
	{
		CW_Push (b, child, 0, corners, n, depth + 1);
		return;
	}
	if (!front)
	{
		CW_Push (b, child, 1, corners, n, depth + 1);
		return;
	}
	float (*parts)[CW_CORNERS][3] = malloc (2 * sizeof (*parts));
	if (!parts)
	{
		b->failed = true;
		return;
	}
	int count[2] = {0, 0};
	for (int i = 0; i < n; ++i)
	{
		const int	 next = (i + 1) % n;
		const float *a = corners[i], *c = corners[next];
		const int	 sa = d[i] >= 0 ? 0 : 1, sc = d[next] >= 0 ? 0 : 1;
		/* VectorCopy names its target three times: count once, after it. */
		if (count[sa] < CW_CORNERS)
		{
			VectorCopy (a, parts[sa][count[sa]]);
			++count[sa];
		}
		if (sa != sc)
		{
			const float t = d[i] / (d[i] - d[next]);
			vec3_t		mid;
			for (int k = 0; k < 3; ++k)
				mid[k] = a[k] + (c[k] - a[k]) * t;
			for (int s = 0; s < 2; ++s)
				if (count[s] < CW_CORNERS)
				{
					VectorCopy (mid, parts[s][count[s]]);
					++count[s];
				}
		}
	}
	CW_Push (b, child, 0, parts[0], count[0], depth + 1);
	CW_Push (b, child, 1, parts[1], count[1], depth + 1);
	free (parts);
}

static int CW_ComparePairs (const void *a, const void *b)
{
	const int32_t *x = a, *y = b;
	if (x[0] != y[0]) return x[0] < y[0] ? -1 : 1;
	return (x[1] > y[1]) - (x[1] < y[1]);
}

static qboolean CW_BoundsMeet (const float amins[3], const float amaxs[3], const float bmins[3], const float bmaxs[3], float margin)
{
	for (int k = 0; k < 3; ++k)
		if (amins[k] > bmaxs[k] + margin || amaxs[k] < bmins[k] - margin) return false;
	return true;
}

/* The cuts of a model's tree, from its head, each once. */
static void CW_Cuts (const hull_t *hull, int node, uint8_t *seen, int *list, int *count, int depth)
{
	if (node < hull->firstclipnode || node > hull->lastclipnode || seen[node] || depth > 512) return;
	seen[node] = 1;
	list[(*count)++] = node;
	for (int side = 0; side < 2; ++side)
		if (hull->clipnodes[node].children[side] >= 0) CW_Cuts (hull, hull->clipnodes[node].children[side], seen, list, count, depth + 1);
}

static cutout_world_t *CW_Build (qmodel_t *model)
{
	const hull_t *hull = &model->hulls[0];
	if (!hull->clipnodes || hull->firstclipnode < 0 || !model->nodes || !model->surfaces || model->numnodes < 1) return NULL;
	const qmodel_t *owner = (model->name[0] == '*' && qcvm && qcvm->worldmodel) ? qcvm->worldmodel : model;

	/* This model's cuts, and the faces on them. */
	const int nodes = hull->lastclipnode + 1;
	uint8_t	 *seen = calloc ((size_t)nodes, 1);
	int		 *cuts = malloc ((size_t)nodes * sizeof (*cuts));
	int		  cut_count = 0;
	if (!seen || !cuts)
	{
		free (seen);
		free (cuts);
		return NULL;
	}
	CW_Cuts (hull, hull->firstclipnode, seen, cuts, &cut_count, 0);
	free (seen);

	/* The cutout faces first: a model with none needs nothing. */
	cutout_world_t *cw = calloc (1, sizeof (*cw));
	if (!cw)
	{
		free (cuts);
		return NULL;
	}
	cw->model = model;
	int room = 0;
	for (int c = 0; c < cut_count; ++c)
		room += model->nodes[cuts[c]].numsurfaces;
	cw->faces = calloc ((size_t)(room ? room : 1), sizeof (*cw->faces));
	int *face_cut = malloc ((size_t)(room ? room : 1) * sizeof (*face_cut));
	if (!cw->faces || !face_cut)
	{
		free (face_cut);
		free (cuts);
		SV_CutoutWorldFree (cw);
		return NULL;
	}
	CW_ClearBounds (cw->mins, cw->maxs);
	for (int pass = 0; pass < 2; ++pass)
		for (int c = 0; c < cut_count; ++c)
		{
			const mnode_t *node = &model->nodes[cuts[c]];
			if (pass == 1 && !CW_BoundsMeet (node->minmaxs, node->minmaxs + 3, cw->mins, cw->maxs, 8)) continue;
			for (unsigned i = 0; i < node->numsurfaces; ++i)
			{
				const int		  index = (int)(node->firstsurface + i);
				const msurface_t *s = &model->surfaces[index];
				cutout_mask_t	 *mask = CW_FaceMask (s, owner);
				/* Cutouts in the first pass; in the second, other faces near them. */
				if ((pass == 0) != (mask != NULL)) continue;
				float	  corners[CW_CORNERS][3];
				const int n = CW_FaceCorners (model, s, corners, CW_CORNERS);
				if (n < 3) continue;
				cw_face_t *f = &cw->faces[cw->face_count];
				CW_ClearBounds (f->mins, f->maxs);
				for (int k = 0; k < n; ++k)
					CW_AddToBounds (corners[k], f->mins, f->maxs);
				if (pass == 1 && !CW_BoundsMeet (f->mins, f->maxs, cw->mins, cw->maxs, 8)) continue;
				f->surface = index;
				f->mask = mask;
				CW_FaceNormal (s, f->normal, &f->dist);
				f->uv_min[0] = f->uv_min[1] = 1e30f;
				f->uv_max[0] = f->uv_max[1] = -1e30f;
				for (int k = 0; k < n; ++k)
				{
					float uv[2];
					CW_FaceUV (s, corners[k], uv);
					for (int j = 0; j < 2; ++j)
					{
						f->uv_min[j] = q_min (f->uv_min[j], uv[j]);
						f->uv_max[j] = q_max (f->uv_max[j], uv[j]);
					}
				}
				if (mask)
				{
					CW_AddToBounds (f->mins, cw->mins, cw->maxs);
					CW_AddToBounds (f->maxs, cw->mins, cw->maxs);
				}
				face_cut[cw->face_count++] = cuts[c];
			}
			if (pass == 0 && c == cut_count - 1 && !cw->face_count) break;
		}
	free (cuts);
	if (!cw->face_count)
	{
		free (face_cut);
		SV_CutoutWorldFree (cw);
		return NULL;
	}

	/* Each face pushed a little into the solid behind it, to the leaves it bounds. */
	cw_build_t b = {model, hull, 0, NULL, 0, 0, false};
	for (int i = 0; i < cw->face_count && !b.failed; ++i)
	{
		const cw_face_t	 *f = &cw->faces[i];
		const msurface_t *s = &model->surfaces[f->surface];
		float			  corners[CW_CORNERS][3];
		const int		  n = CW_FaceCorners (model, s, corners, CW_CORNERS);
		for (int k = 0; k < n; ++k)
			VectorMA (corners[k], -CW_BEHIND, f->normal, corners[k]);
		b.face = i;
		/* Behind a face that looks out of the front of its cut is the cut's back. */
		CW_Push (&b, face_cut[i], (s->flags & SURF_PLANEBACK) ? 0 : 1, corners, n, 0);
	}
	free (face_cut);
	if (b.failed || !b.count)
	{
		free (b.pairs);
		SV_CutoutWorldFree (cw);
		return NULL;
	}
	qsort (b.pairs, (size_t)b.count, sizeof (*b.pairs), CW_ComparePairs);
	cw->faces_of = malloc ((size_t)b.count * sizeof (*cw->faces_of));
	cw->leaves = malloc ((size_t)b.count * sizeof (*cw->leaves));
	if (!cw->faces_of || !cw->leaves)
	{
		free (b.pairs);
		SV_CutoutWorldFree (cw);
		return NULL;
	}
	for (int i = 0; i < b.count; ++i)
	{
		cw->faces_of[i] = (uint32_t)b.pairs[i][1];
		if (!cw->leaf_count || cw->leaves[cw->leaf_count - 1].slot != b.pairs[i][0])
		{
			cw_leaf_t *leaf = &cw->leaves[cw->leaf_count++];
			leaf->slot = b.pairs[i][0];
			leaf->first = (uint32_t)i;
			leaf->count = 0;
			leaf->cutout = false;
			CW_ClearBounds (leaf->mins, leaf->maxs);
		}
		cw_leaf_t		*leaf = &cw->leaves[cw->leaf_count - 1];
		const cw_face_t *f = &cw->faces[b.pairs[i][1]];
		++leaf->count;
		if (f->mask)
		{
			leaf->cutout = true;
			CW_AddToBounds (f->mins, leaf->mins, leaf->maxs);
			CW_AddToBounds (f->maxs, leaf->mins, leaf->maxs);
		}
	}
	free (b.pairs);
	return cw;
}

void SV_CutoutWorldFree (cutout_world_t *cw)
{
	if (!cw) return;
	free (cw->faces);
	free (cw->faces_of);
	free (cw->leaves);
	free (cw->piece_asked);
	free (cw->piece_leaf);
	free (cw);
}

static cutout_world_t *CW_For (qmodel_t *model)
{
	if (!model || model->type != mod_brush) return NULL;
	if (model->cutout_world || model->cutout_world_tried) return model->cutout_world;
	model->cutout_world_tried = true;
	const double began = Sys_DoubleTime ();
	model->cutout_world = CW_Build (model);
	if (model->cutout_world)
	{
		int cutouts = 0, leaves = 0;
		for (int i = 0; i < model->cutout_world->face_count; ++i)
			cutouts += model->cutout_world->faces[i].mask != NULL;
		for (int i = 0; i < model->cutout_world->leaf_count; ++i)
			leaves += model->cutout_world->leaves[i].cutout;
		Con_DPrintf ("%s: %d cutout faces in %d leaves, for collision, in %.1f ms\n", model->name, cutouts, leaves, (Sys_DoubleTime () - began) * 1000.0);
	}
	return model->cutout_world;
}

static const cw_leaf_t *CW_Leaf (const cutout_world_t *cw, int32_t slot)
{
	int lo = 0, hi = cw->leaf_count - 1;
	while (lo <= hi)
	{
		const int mid = (lo + hi) / 2;
		if (cw->leaves[mid].slot == slot) return &cw->leaves[mid];
		if (cw->leaves[mid].slot < slot) lo = mid + 1;
		else hi = mid - 1;
	}
	return NULL;
}

/*
===============================================================================

POINTS

===============================================================================
*/

typedef struct
{
	qmodel_t	   *model;
	hull_t		   *hull;
	cutout_world_t *cw;
	vec3_t			start, end;
	float			length;
	unsigned int	hitcontents;
} cw_ray_t;

static void CW_RayPoint (const cw_ray_t *r, float f, vec3_t p)
{
	for (int k = 0; k < 3; ++k)
		p[k] = r->start[k] + (r->end[k] - r->start[k]) * f;
}

static double CW_PlaneDist (const mplane_t *plane, const float p[3])
{
	return plane->type < 3 ? (double)p[plane->type] - plane->dist : DoublePrecisionDotProduct (plane->normal, p) - plane->dist;
}

/* The leaf the way is in at f: its contents and slot; and where on the way
 * it leaves the leaf, past f, by which cut and from which side of it (2 if
 * not before the end). */
static int CW_RayLeaf (const cw_ray_t *r, float f, int32_t *slot, float *leave, int *leave_cut, int *leave_side)
{
	vec3_t p;
	CW_RayPoint (r, f, p);
	int num = r->hull->firstclipnode, parent = -1, side = 0;
	*leave = 2;
	*leave_cut = -1;
	*leave_side = 0;
	*slot = -1;
	while (num >= 0)
	{
		if (num < r->hull->firstclipnode || num > r->hull->lastclipnode) return CONTENTS_SOLID;
		const mclipnode_t *node = r->hull->clipnodes + num;
		const mplane_t	  *plane = r->hull->planes + node->planenum;
		side = CW_PlaneDist (plane, p) < 0;
		const double t1 = CW_PlaneDist (plane, r->start), t2 = CW_PlaneDist (plane, r->end);
		if (side ? t2 >= 0 : t2 < 0)
		{
			/* The way ends on the other side: it crosses, at or past f. */
			float cross = t1 != t2 ? (float)(t1 / (t1 - t2)) : f;
			if (cross < f) cross = f;
			if (cross < *leave)
			{
				*leave = cross;
				*leave_cut = num;
				*leave_side = side;
			}
		}
		parent = num;
		num = node->children[side];
	}
	if (parent >= 0) *slot = parent * 2 + side;
	return num;
}

enum
{
	CW_NO_FACE,
	CW_HOLE,
	CW_KEPT,
};

/* What is drawn on cut `cut` at p, facing side `side` of it: a cutout's hole
 * or kept texel, or a face that is not a cutout (kept everywhere). */
static int CW_FaceAt (const cw_ray_t *r, int cut, int side, const float p[3])
{
	if (cut < 0 || cut >= r->model->numnodes) return CW_NO_FACE;
	const mnode_t *node = &r->model->nodes[cut];
	const qmodel_t *owner = (r->model->name[0] == '*' && qcvm && qcvm->worldmodel) ? qcvm->worldmodel : r->model;
	int found = CW_NO_FACE;
	for (unsigned i = 0; i < node->numsurfaces && found != CW_KEPT; ++i)
	{
		const msurface_t *s = &r->model->surfaces[node->firstsurface + i];
		if (((s->flags & SURF_PLANEBACK) ? 1 : 0) != side || !CW_OnFace (r->model, s, p)) continue;
		cutout_mask_t *mask = CW_FaceMask (s, owner);
		float		   uv[2];
		if (mask) CW_FaceUV (s, p, uv);
		found = (!mask || CutoutMask_Keeps (mask, uv[0], uv[1])) ? CW_KEPT : CW_HOLE;
	}
	return found;
}

/* Stops the way at fraction `at` of it, on cut `cut`, which it comes to from
 * side `side`: kept off it as Quake keeps a trace off what it hits. */
static void CW_StopAt (const cw_ray_t *r, int cut, int side, trace_t *trace)
{
	const mplane_t *plane = r->hull->planes + r->hull->clipnodes[cut].planenum;
	if (side)
	{
		CW_Negate (plane->normal, trace->plane.normal);
		trace->plane.dist = -plane->dist;
	}
	else
	{
		VectorCopy (plane->normal, trace->plane.normal);
		trace->plane.dist = plane->dist;
	}
	const double t1 = DoublePrecisionDotProduct (trace->plane.normal, r->start) - trace->plane.dist;
	const double t2 = DoublePrecisionDotProduct (trace->plane.normal, r->end) - trace->plane.dist;
	float		 at = t1 != t2 ? (float)((t1 - DIST_EPSILON) / (t1 - t2)) : 0;
	at = CLAMP (0.0f, at, 1.0f);
	trace->fraction = at;
	CW_RayPoint (r, at, trace->endpos);
	trace->contents = CONTENTS_SOLID;
	trace->allsolid = false;
	trace->inopen = true;
}

enum
{
	CW_WALK_OPEN, /* came out into the open at `out` */
	CW_WALK_STOP, /* stopped: trace has where */
	CW_WALK_END,  /* still inside at the end of the way */
};

/* Along the way from `from`, in a cutout's solid, which the way came into
 * across `cut` from `side` (-1 for a way that began in it). */
static int CW_Walk (const cw_ray_t *r, float from, int cut, int side, trace_t *trace, float *out)
{
	const float step = r->length > 0 ? CW_PAST / r->length : 1;
	float		f = from, near_mins[3], near_maxs[3];
	CW_ClearBounds (near_mins, near_maxs);
	for (int count = 0; count < 4096; ++count)
	{
		int32_t		slot;
		float		leave;
		int			leave_cut, leave_side;
		const float probe = q_min (f + step, 1.0f);
		const int	contents = CW_RayLeaf (r, probe, &slot, &leave, &leave_cut, &leave_side);
		if (!(r->hitcontents & CONTENTMASK_FROMQ1 (contents)))
		{
			*out = f;
			return CW_WALK_OPEN;
		}
		const cw_leaf_t *leaf = contents == CONTENTS_SOLID ? CW_Leaf (r->cw, slot) : NULL;
		qboolean		 through;
		if (leaf && leaf->cutout)
		{
			through = true;
			for (int k = 0; k < 3; ++k)
			{
				near_mins[k] = q_min (near_mins[k], leaf->mins[k] - 1);
				near_maxs[k] = q_max (near_maxs[k], leaf->maxs[k] + 1);
			}
		}
		else if (leaf || contents != CONTENTS_SOLID)
			through = false; /* solid with faces that are not a cutout's, or something else that stops it */
		else
		{
			/* Solid no face bounds: inside something. A cutout's, while it is near the cutout's faces. */
			vec3_t p;
			CW_RayPoint (r, probe, p);
			through = true;
			for (int k = 0; k < 3; ++k)
				if (p[k] < near_mins[k] || p[k] > near_maxs[k]) through = false;
		}
		if (!through)
		{
			if (cut < 0) return CW_WALK_END; /* began in it: leave the hull's say */
			CW_StopAt (r, cut, side, trace);
			return CW_WALK_STOP;
		}
		if (leave > 1) return CW_WALK_END;
		/* Leaving this leaf across a cut: is something drawn there, facing the way? */
		vec3_t p;
		CW_RayPoint (r, leave, p);
		if (CW_FaceAt (r, leave_cut, leave_side, p) == CW_KEPT)
		{
			CW_StopAt (r, leave_cut, leave_side, trace);
			return CW_WALK_STOP;
		}
		cut = leave_cut;
		side = leave_side;
		f = leave;
	}
	return CW_WALK_END;
}

qboolean SV_CutoutPointTrace (qmodel_t *model, hull_t *hull, const vec3_t start, const vec3_t end, unsigned int hitcontents, trace_t *trace)
{
	if (!(hitcontents & CONTENTMASK_FROMQ1 (CONTENTS_SOLID)) || (trace->fraction >= 1 && !trace->startsolid)) return false;
	if (!model || hull != &model->hulls[0]) return false;
	cutout_world_t *cw = CW_For (model);
	if (!cw) return false;
	cw_ray_t r = {model, hull, cw, {start[0], start[1], start[2]}, {end[0], end[1], end[2]}, 0, hitcontents};
	vec3_t	 way;
	VectorSubtract (r.end, r.start, way);
	r.length = VectorLength (way);
	const float step = r.length > 0 ? CW_PAST / r.length : 1;

	trace_t	 t = *trace;
	float	 begun = 0; /* t is of the way from here on */
	qboolean taken = false;
	for (int round = 0; round < 16; ++round)
	{
		float from;
		int	  cut, side;
		if (t.startsolid)
		{
			int32_t slot;
			float	leave;
			int		leave_cut, leave_side;
			const int contents = CW_RayLeaf (&r, begun, &slot, &leave, &leave_cut, &leave_side);
			const cw_leaf_t *leaf = contents == CONTENTS_SOLID ? CW_Leaf (cw, slot) : NULL;
			if (!leaf || !leaf->cutout) break; /* stuck in something else */
			if (r.length <= 0)
			{
				/* A point that does not move, in a cutout's solid: in the open. */
				t.startsolid = t.allsolid = false;
				t.fraction = 1;
				VectorCopy (r.end, t.endpos);
				t.contents = CONTENTS_EMPTY;
				t.inopen = true;
				taken = true;
				break;
			}
			from = begun;
			cut = -1;
			side = 0;
		}
		else if (t.fraction < 1)
		{
			/* Where the way meets the plane it was stopped by, and what is past it. */
			const double t1 = DoublePrecisionDotProduct (t.plane.normal, r.start) - t.plane.dist;
			const double t2 = DoublePrecisionDotProduct (t.plane.normal, r.end) - t.plane.dist;
			if (!(t1 > t2)) break;
			const float meet = (float)(t1 / (t1 - t2));
			int32_t		slot;
			float		leave;
			int			leave_cut, leave_side;
			const int	contents = CW_RayLeaf (&r, q_min (meet + step, 1.0f), &slot, &leave, &leave_cut, &leave_side);
			const cw_leaf_t *leaf = contents == CONTENTS_SOLID ? CW_Leaf (cw, slot) : NULL;
			if (!leaf || !leaf->cutout) break; /* not a cutout's: as it was */
			/* The cut it came in across: the one the leaf before it is left by. */
			CW_RayLeaf (&r, q_max (meet - step, begun), &slot, &leave, &leave_cut, &leave_side);
			if (leave_cut < 0) break;
			const mplane_t *plane = hull->planes + hull->clipnodes[leave_cut].planenum;
			if (fabsf (DotProduct (plane->normal, t.plane.normal)) < 0.999f) break;
			vec3_t p;
			CW_RayPoint (&r, meet, p);
			if (CW_FaceAt (&r, leave_cut, leave_side, p) == CW_KEPT) break; /* a texel that is drawn: hit, as it was */
			from = meet;
			cut = leave_cut;
			side = leave_side;
		}
		else
			break;

		trace_t stop = t;
		float	out = 1;
		const int walked = CW_Walk (&r, from, cut, side, &stop, &out);
		if (walked == CW_WALK_STOP)
		{
			stop.startsolid = false;
			t = stop;
			taken = true;
			break;
		}
		if (walked == CW_WALK_END)
		{
			if (cut < 0 && !taken) break;
			t.startsolid = t.allsolid = false;
			t.fraction = 1;
			VectorCopy (r.end, t.endpos);
			t.contents = CONTENTS_EMPTY;
			t.inopen = true;
			taken = true;
			break;
		}
		/* Out in the open: the rest of the way as the hull has it. */
		begun = q_min (out + step, 1.0f);
		vec3_t again;
		CW_RayPoint (&r, begun, again);
		trace_t rest;
		memset (&rest, 0, sizeof (rest));
		rest.fraction = 1;
		rest.allsolid = true;
		VectorCopy (r.end, rest.endpos);
		SV_RecursiveHullCheck (hull, again, r.end, &rest, hitcontents);
		t = rest;
		t.fraction = begun + (1 - begun) * rest.fraction;
		if (rest.fraction >= 1) VectorCopy (r.end, t.endpos);
		t.inopen = true;
		taken = true;
		if (rest.startsolid && !rest.allsolid)
			continue; /* came out of the open into something at once: ask about it as a start */
		if (rest.startsolid)
		{
			/* Numbers: the open was not there for the hull. Stop where it came out. */
			t.startsolid = t.allsolid = false;
			t.fraction = out;
			CW_RayPoint (&r, out, t.endpos);
			t.contents = CONTENTS_SOLID;
			break;
		}
		if (t.fraction >= 1) break;
	}
	if (!taken) return false;
	t.startsolid = t.startsolid && trace->startsolid;
	*trace = t;
	return true;
}

/*
===============================================================================

BOXES

===============================================================================
*/

/* Which of the model's pieces (box_world.c) are a cutout's, once. */
static qboolean CW_PiecesReady (cutout_world_t *cw, const qmodel_t *model, const boxw_t *pieces)
{
	if (cw->pieces_tried) return cw->piece_asked != NULL;
	cw->pieces_tried = true;
	const uint32_t count = BoxWorld_Pieces (pieces);
	if (!count) return false;
	cw->piece_asked = calloc (count, 1);
	cw->piece_leaf = malloc (count * sizeof (*cw->piece_leaf));
	if (!cw->piece_asked || !cw->piece_leaf)
	{
		free (cw->piece_asked);
		free (cw->piece_leaf);
		cw->piece_asked = NULL;
		cw->piece_leaf = NULL;
		return false;
	}
	for (uint32_t i = 0; i < count; ++i)
		cw->piece_leaf[i] = -1;
	/* A piece is as thick as the solid behind its faces, which can be
	 * further out than they are: as far as the model goes, and a little. */
	float within_mins[3], within_maxs[3];
	for (int k = 0; k < 3; ++k)
	{
		within_mins[k] = q_min (model->mins[k], cw->mins[k]) - 64;
		within_maxs[k] = q_max (model->maxs[k], cw->maxs[k]) + 64;
	}
	CW_ClearBounds (cw->piece_mins, cw->piece_maxs);
	for (int l = 0; l < cw->leaf_count; ++l)
		if (cw->leaves[l].cutout)
		{
			const int32_t piece = BoxWorld_PieceOf (pieces, cw->leaves[l].slot / 2, cw->leaves[l].slot % 2);
			if (piece < 0 || (uint32_t)piece >= count) continue;
			cw->piece_asked[piece] = 1;
			cw->piece_leaf[piece] = l;
			float	  corners[256][3];
			const int n = BoxWorld_PieceCorners (pieces, (uint32_t)piece, within_mins, within_maxs, corners, 256);
			for (int c = 0; c < n; ++c)
				CW_AddToBounds (corners[c], cw->piece_mins, cw->piece_maxs);
			if (n == 256)
				for (int k = 0; k < 3; ++k)
				{
					/* More corners than there is room for: as far as it could go. */
					cw->piece_mins[k] = q_min (cw->piece_mins[k], within_mins[k]);
					cw->piece_maxs[k] = q_max (cw->piece_maxs[k], within_maxs[k]);
				}
		}
	cw->piece_count = count;
	return true;
}

typedef struct
{
	qmodel_t	   *model;
	cutout_world_t *cw;
} cw_box_t;

/* The face of the leaf's that holds a box from `mins` to `maxs` (in the
 * model's frame), or -1 if none does. A cutout's face holds it where a texel
 * it keeps is in the box's outline seen square on to it; another face, where
 * the box goes across it. */
static int CW_BoxHeldBy (const cw_box_t *u, const cw_leaf_t *leaf, const float mins[3], const float maxs[3], float skin)
{
	for (uint32_t i = 0; i < leaf->count; ++i)
	{
		const int		 index = (int)u->cw->faces_of[leaf->first + i];
		const cw_face_t *f = &u->cw->faces[index];
		if (!f->mask)
		{
			float nearest = -f->dist, furthest = -f->dist;
			for (int k = 0; k < 3; ++k)
			{
				nearest += f->normal[k] * (f->normal[k] > 0 ? mins[k] : maxs[k]);
				furthest += f->normal[k] * (f->normal[k] > 0 ? maxs[k] : mins[k]);
			}
			if (nearest < -skin && furthest > skin && CW_BoundsMeet (mins, maxs, f->mins, f->maxs, fabsf (skin))) return index;
			continue;
		}
		const msurface_t *s = &u->model->surfaces[f->surface];
		float			  uv_min[2] = {1e30f, 1e30f}, uv_max[2] = {-1e30f, -1e30f};
		for (int c = 0; c < 8; ++c)
		{
			float corner[3], uv[2];
			for (int k = 0; k < 3; ++k)
				corner[k] = (c >> k) & 1 ? maxs[k] : mins[k];
			const float d = DotProduct (corner, f->normal) - f->dist;
			VectorMA (corner, -d, f->normal, corner);
			CW_FaceUV (s, corner, uv);
			for (int j = 0; j < 2; ++j)
			{
				uv_min[j] = q_min (uv_min[j], uv[j]);
				uv_max[j] = q_max (uv_max[j], uv[j]);
			}
		}
		qboolean over = true;
		for (int j = 0; j < 2; ++j)
		{
			uv_min[j] = q_max (uv_min[j], f->uv_min[j]);
			uv_max[j] = q_min (uv_max[j], f->uv_max[j]);
			if (uv_min[j] > uv_max[j]) over = false;
		}
		if (over && CutoutMask_KeepsAny (f->mask, uv_min[0], uv_min[1], uv_max[0], uv_max[1])) return index;
	}
	return -1;
}

static int CW_BoxHeldAt (const cw_box_t *u, const cw_leaf_t *leaf, const float start[3], const float end[3], const float mins[3], const float maxs[3], float at)
{
	float lo[3], hi[3];
	for (int k = 0; k < 3; ++k)
	{
		const float place = start[k] + (end[k] - start[k]) * at;
		lo[k] = place + mins[k];
		hi[k] = place + maxs[k];
	}
	return CW_BoxHeldBy (u, leaf, lo, hi, CW_SKIN);
}

/* The way a box going from start to end is held from by a face. */
static void CW_HeldFrom (const cw_face_t *f, const float start[3], const float end[3], float normal[3])
{
	vec3_t way;
	VectorSubtract (end, start, way);
	const float into = DotProduct (way, f->normal);
	if (!f->mask)
	{
		/* Across a face: by its plane, facing the side the box came from. */
		VectorScale (f->normal, into > 0 ? -1.0f : 1.0f, normal);
		return;
	}
	/* Along a cutout's face, into what it keeps: held from the way it went on the face. */
	vec3_t along;
	VectorMA (way, -into, f->normal, along);
	if (VectorLength (along) > 1e-3f * VectorLength (way)) VectorScale (along, -1.0f, normal);
	else
		VectorScale (way, -1.0f, normal);
}

static float CW_Held (void *user, uint32_t piece, const float start[3], const float end[3], const float mins[3], const float maxs[3], float from, float until, float normal[3])
{
	const cw_box_t *u = user;
	if (piece >= u->cw->piece_count || u->cw->piece_leaf[piece] < 0) return from;
	const cw_leaf_t *leaf = &u->cw->leaves[u->cw->piece_leaf[piece]];
	if (CW_BoxHeldAt (u, leaf, start, end, mins, maxs, from) >= 0) return from;
	vec3_t way;
	VectorSubtract (end, start, way);
	const float travel = VectorLength (way) * (until - from);
	const int	samples = (int)CLAMP (1.0f, ceilf (travel), (float)CW_SAMPLES);
	float		clear = from;
	for (int i = 1; i <= samples; ++i)
	{
		float	  blocked = from + (until - from) * (float)i / (float)samples;
		int		  face = CW_BoxHeldAt (u, leaf, start, end, mins, maxs, blocked);
		if (face < 0)
		{
			clear = blocked;
			continue;
		}
		for (int h = 0; h < CW_HALVINGS; ++h)
		{
			const float middle = (clear + blocked) * 0.5f;
			const int	held = CW_BoxHeldAt (u, leaf, start, end, mins, maxs, middle);
			if (held < 0) clear = middle;
			else
			{
				blocked = middle;
				face = held;
			}
		}
		CW_HeldFrom (&u->cw->faces[face], start, end, normal);
		/* Clear where it began, held at once past it: stopped there, not stuck. */
		return clear > from ? clear : from + 1e-6f;
	}
	return until + 1;
}

void SV_CutoutBoxTrace (edict_t *ent, qmodel_t *model, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, unsigned int hitcontents, trace_t *trace)
{
	if (!(hitcontents & CONTENTMASK_FROMQ1 (CONTENTS_SOLID)) || (trace->fraction >= 1 && !trace->startsolid)) return;
	cutout_world_t *cw = CW_For (model);
	if (!cw) return;
	vec3_t from, to, way;
	VectorSubtract (start, ent->v.origin, from);
	VectorSubtract (end, ent->v.origin, to);
	float lo[3], hi[3];
	for (int k = 0; k < 3; ++k)
	{
		lo[k] = q_min (from[k], to[k]) + mins[k];
		hi[k] = q_max (from[k], to[k]) + maxs[k];
	}
	/* Near the solid behind a cutout's faces, which goes as deep as the
	 * brush does: its pieces are made the first time a box is stopped by the
	 * model. */
	const boxw_t *pieces = SV_BoxWorldFor (model);
	if (!pieces || !CW_PiecesReady (cw, model, pieces)) return;
	if (!CW_BoundsMeet (lo, hi, cw->piece_mins, cw->piece_maxs, 1)) return;
	/* As the drawn solid stops it, and as it does with the cutouts' holes. */
	boxw_trace_t		blind, aware;
	cw_box_t			user = {model, cw};
	const boxw_filter_t filter = {cw->piece_asked, cw->piece_count, CW_Held, &user};
	BoxWorld_Sweep (pieces, from, to, mins, maxs, &blind);
	BoxWorld_SweepFiltered (pieces, from, to, mins, maxs, &filter, &aware);
	if (aware.startsolid == blind.startsolid && !(aware.fraction > blind.fraction)) return; /* the holes change nothing */
	VectorSubtract (end, start, way);
	const float length = VectorLength (way);
	if (trace->startsolid)
	{
		if (!blind.startsolid) return; /* in what is not drawn: a clip brush, or room the compiler filled */
	}
	else if (blind.startsolid || blind.fraction * length > trace->fraction * length + 2.0f)
		return; /* stopped short of what is drawn, by what is not: a clip brush */
	trace->startsolid = aware.startsolid;
	trace->allsolid = aware.allsolid;
	trace->inopen = true;
	trace->fraction = aware.fraction;
	if (aware.fraction < 1)
	{
		VectorMA (start, aware.fraction, way, trace->endpos);
		VectorCopy (aware.normal, trace->plane.normal);
		trace->plane.dist = aware.dist + DotProduct (aware.normal, ent->v.origin);
		trace->contents = CONTENTS_SOLID;
	}
	else
	{
		VectorCopy (end, trace->endpos);
		trace->contents = CONTENTS_EMPTY;
	}
}

/*
===============================================================================

BODIES BOX3D MOVES

===============================================================================
*/

/* Whether a cutout's piece holds a Box3D shape in the box from `mins` to
 * `maxs`, in the model's frame: as it holds a box. Asked while Box3D steps,
 * perhaps from several threads: it only reads what was made before. */
static bool CW_Box3DHolds (void *user, uint32_t piece, const float mins[3], const float maxs[3])
{
	const cutout_world_t *cw = user;
	if (piece >= cw->piece_count || cw->piece_leaf[piece] < 0) return true;
	const cw_box_t u = {cw->model, (cutout_world_t *)cw};
	return CW_BoxHeldBy (&u, &cw->leaves[cw->piece_leaf[piece]], mins, maxs, CW_BODY_SKIN) >= 0;
}

const physb3_holes_t *SV_CutoutHoles (qmodel_t *model, const struct boxw_s *pieces, physb3_holes_t *holes)
{
	if (!model || !pieces || model->type != mod_brush || pieces != SV_BoxWorldFor (model)) return NULL;
	cutout_world_t *cw = CW_For (model);
	if (!cw || !CW_PiecesReady (cw, model, pieces)) return NULL;
	holes->asked = cw->piece_asked;
	holes->count = cw->piece_count;
	holes->holds = CW_Box3DHolds;
	holes->user = cw;
	return holes;
}

qboolean SV_CutoutHas (qmodel_t *model)
{
	return model && model->type == mod_brush && CW_For (model) != NULL;
}
