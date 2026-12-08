/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
Animation clips on .mdx entities: phase 1 of Quiver's animation system (docs/animgraph.md).

An entity plays one clip as its base, over and over or once, crossfaded from
what it played before; and may play a second over it, a layer, under a bone
mask ("neck=0.5, head+") and at a weight. Each frame, before anything is drawn,
the clips are sampled at the entity's time in them into poses (anim_pose.c),
blended, and made into the joints the renderer skins the model with, in place
of the frames of an .md5anim. The face shapes a clip has curves for are added
to the model's morph weights, under the lip sync of a line the entity says:
where the line moves a shape, the line has it (r_alias.c).

Clips are read once and kept, by their path in the game (progs/gus_idle.mdxanim).
Their tracks are found for the model's joints by name, so one clip plays on any
model with those joints. Events in a clip are passed as it plays: sounds are
played from the entity; the rest are printed with anim_debug 1, for now.

An entity may play an animation graph instead of a base clip (animgraph_set):
a definition compiled from a .mdxgraph as it is read (or read from a
.mdxgraphc), and an instance of it on the entity's skeleton, moved on by its
parameters. Game code sets parameters by name; navigation sets speed, move_x,
move_y, move, move_dir and turn_rate from how the entity moves, unless game
code has set them. A layer (anim_layer) still goes over a graph. Root motion
goes where the state the graph is in says: dropped (ignore), kept for game
code to ask for (extract, animgraph_rootmotion), or moving the entity (drive).
A graph and the parameters game code set are kept in saved games; a load makes
the instance anew and snaps it to where its parameters put it.

This is the client's: what an entity plays is kept here, by entity number, and
is not sent over the network; clips (not graphs) are not kept in saved games. Game code that asks for
a clip (anim_play) reaches it when the game is played on this machine, as the
ragdolls' joints do.
*/
#include "quakedef.h"
#include "net_sys.h"
#include "net_defs.h"
#include "cl_anim.h"
#include "anim_pose.h"
#include "mdx.h"
#include "mdxanim.h"
#include "animgraph.h"
#include "world.h"

#define ANIM_CACHE 128
#define ANIM_SLOTS 64
#define ANIM_MOST_JOINTS 256
#define ANIM_MASK 128
#define GRAPH_CACHE 32
#define AG_DEGREES(r) ((r) * (180.0f / (float)M_PI))
#define AG_CLEAR(v) ((v)[0] = (v)[1] = (v)[2] = 0.0f)
#define GRAPH_SET 32 /* parameters game code sets, an entity */

static cvar_t r_anim = {"r_anim", "1", CVAR_NONE};			  /* 0 draws every animated entity in its model's own pose */
static cvar_t anim_debug = {"anim_debug", "0", CVAR_NONE}; /* 1 prints a clip's events as they are passed */
static cvar_t animgraph_debug = {"animgraph_debug", "0", CVAR_NONE}; /* 1 shows each graph's states and weights on screen */

static struct
{
	char			 path[MAX_QPATH];
	animgraph_def_t *def; /* NULL: looked for and not there, or refused */
} graphs[GRAPH_CACHE];
static int graph_count;

typedef struct
{
	char  name[ANIMGRAPH_NAME];
	float value[3];
} graph_param_t;

static struct
{
	char	   path[MAX_QPATH];
	mdxanim_t *clip; /* NULL: looked for and not there, or refused */
} cache[ANIM_CACHE];
static int cache_count;

typedef struct
{
	const mdxanim_t *clip;
	char			 path[MAX_QPATH];
	double			 start; /* cl.time its time 0 was */
	float			 rate;
	qboolean		 loop;
	float			 last; /* where in it the events were passed to */
	int				 map[ANIM_MOST_JOINTS];
	const void		*mapped_for; /* the model the map was made for */
} play_t;

typedef struct
{
	qboolean used;
	int		 entnum;
	play_t	 base, from;   /* from: what base is crossfaded from, while fade_time */
	double	 fade_start;   /* cl.time the crossfade (or the stop) began */
	float	 fade_time;	   /* seconds; 0: none */
	qboolean stopping;	   /* base goes back to the model's pose over fade_time, then the slot is let go */
	play_t	 layer;
	char	 mask_spec[ANIM_MASK];
	float	 layer_weight;
	double	 layer_start;
	float	 layer_fade;
	qboolean layer_stopping;
	/* what it is bound to */
	const mdx_model_t *mdx;
	int				   numjoints;
	int				   parents[ANIM_MOST_JOINTS];
	animxform_t		   bind[ANIM_MOST_JOINTS];
	float			   mask[ANIM_MOST_JOINTS];
	qboolean		   mask_made;
	/* this frame's */
	jointpose_t pose[ANIM_MOST_JOINTS];
	qboolean	has_pose;
	float	   *morphs; /* nummorphs of mdx */
	qboolean	has_morphs;
	/* a graph in place of the base */
	char				   graph_path[MAX_QPATH];
	const animgraph_def_t *graph_def;
	animgraph_t			  *graph;
	const mdx_model_t	  *graph_for;
	double				   graph_last;
	graph_param_t		   set[GRAPH_SET]; /* what game code set, by name: given to each instance, and saved */
	int					   numset;
	/* how it moves, for navigation's parameters */
	qboolean nav_have;
	vec3_t	 nav_origin, nav_velocity;
	float	 nav_yaw, nav_turn;
	/* root motion: what extract mode kept for game code, what drive mode has for the server to move it by */
	vec3_t extracted, drive;
	float  extracted_yaw, drive_yaw;
} slot_t;
static slot_t slots[ANIM_SLOTS];

static void Anim_FreeCache (void)
{
	for (int i = 0; i < cache_count; ++i)
		MDXAnim_Free (cache[i].clip);
	cache_count = 0;
}

static const mdxanim_t *Anim_Load (const char *path)
{
	for (int i = 0; i < cache_count; ++i)
		if (!strcmp (cache[i].path, path)) return cache[i].clip;
	mdxanim_t	*clip = NULL;
	unsigned int path_id;
	byte		*data = COM_LoadFile (path, &path_id);
	if (data)
	{
		char why[256];
		clip = MDXAnim_Read (data, (size_t)com_filesize, why, sizeof (why));
		if (!clip) Con_Warning ("%s: %s\n", path, why);
		Mem_Free (data);
	}
	else
		Con_Warning ("no animation clip %s\n", path);
	if (cache_count == ANIM_CACHE) return clip; /* full: not kept (and not freed: a slot may hold it; rare) */
	q_strlcpy (cache[cache_count].path, path, sizeof (cache[cache_count].path));
	cache[cache_count++].clip = clip;
	return clip;
}

static slot_t *Anim_Slot (int entnum, qboolean make)
{
	for (int i = 0; i < ANIM_SLOTS; ++i)
		if (slots[i].used && slots[i].entnum == entnum) return &slots[i];
	if (!make) return NULL;
	for (int i = 0; i < ANIM_SLOTS; ++i)
		if (!slots[i].used)
		{
			AnimGraph_Destroy (slots[i].graph);
			free (slots[i].morphs);
			memset (&slots[i], 0, sizeof (slots[i]));
			slots[i].used = true;
			slots[i].entnum = entnum;
			return &slots[i];
		}
	Con_Warning ("anim: more than %d entities playing clips\n", ANIM_SLOTS);
	return NULL;
}

static void Anim_Release (slot_t *s)
{
	AnimGraph_Destroy (s->graph);
	free (s->morphs);
	memset (s, 0, sizeof (*s));
}

static qboolean Anim_Playing (const slot_t *s)
{
	return s->base.clip || s->layer.clip || s->graph_path[0];
}

void CL_Anim_Clear (void)
{
	for (int i = 0; i < ANIM_SLOTS; ++i)
		Anim_Release (&slots[i]);
}

static void Anim_Begin (play_t *p, const mdxanim_t *clip, const char *path, float rate, qboolean loop)
{
	memset (p, 0, sizeof (*p));
	p->clip = clip;
	q_strlcpy (p->path, path, sizeof (p->path));
	p->start = cl.time;
	p->rate = rate;
	p->loop = loop;
	p->last = 0.0f;
}

/* Plays a clip as an entity's base, crossfaded over blend seconds from what it played. Its length, or 0 if none. */
static float Anim_Play (int entnum, const char *path, float blend, float rate, int loop)
{
	const mdxanim_t *clip = Anim_Load (path);
	if (!clip) return 0.0f;
	slot_t *s = Anim_Slot (entnum, true);
	if (!s) return 0.0f;
	if (loop < 0) loop = (clip->flags & MDXANIM_LOOPS) != 0;
	if (s->graph_path[0])
	{
		/* a clip in place of the graph: from the model's pose (what the graph showed is not kept) */
		AnimGraph_Destroy (s->graph);
		s->graph = NULL;
		s->graph_path[0] = 0;
		s->graph_def = NULL;
		s->numset = 0;
	}
	if (s->base.clip && blend > 0.0f && !s->stopping)
	{
		s->from = s->base;
		s->fade_start = cl.time;
		s->fade_time = blend;
	}
	else
	{
		s->from.clip = NULL;
		s->fade_time = s->base.clip ? 0.0f : blend; /* from the model's own pose, over blend */
		s->fade_start = cl.time;
	}
	s->stopping = false;
	Anim_Begin (&s->base, clip, path, rate > 0.0f ? rate : 1.0f, loop);
	return clip->duration;
}

static void Anim_Stop (int entnum, float blend)
{
	slot_t *s = Anim_Slot (entnum, false);
	if (!s) return;
	if (blend <= 0.0f || !s->base.clip)
	{
		Anim_Release (s);
		return;
	}
	s->from.clip = NULL;
	s->stopping = true;
	s->fade_start = cl.time;
	s->fade_time = blend;
}

static qboolean Anim_Layer (int entnum, const char *path, const char *mask, float weight, float blend)
{
	slot_t *s = Anim_Slot (entnum, path && *path);
	if (!s) return false;
	if (!path || !*path || !strcmp (path, "none"))
	{
		if (blend > 0.0f && s->layer.clip)
		{
			s->layer_stopping = true;
			s->layer_start = cl.time;
			s->layer_fade = blend;
		}
		else
			s->layer.clip = NULL;
		if (!Anim_Playing (s)) Anim_Release (s);
		return true;
	}
	const mdxanim_t *clip = Anim_Load (path);
	if (!clip) return false;
	Anim_Begin (&s->layer, clip, path, 1.0f, (clip->flags & MDXANIM_LOOPS) != 0);
	q_strlcpy (s->mask_spec, mask && *mask ? mask : "*", sizeof (s->mask_spec));
	s->mask_made = false;
	s->layer_weight = CLAMP (0.0f, weight, 1.0f);
	s->layer_start = cl.time;
	s->layer_fade = blend;
	s->layer_stopping = false;
	return true;
}

/* the model's skeleton, as the clips are sampled against: each joint from its parent, in its bind pose */
static qboolean Anim_Bind (slot_t *s, const mdx_model_t *mdx)
{
	if (s->mdx == mdx) return s->numjoints > 0;
	s->mdx = mdx;
	s->numjoints = 0;
	s->mask_made = false;
	s->base.mapped_for = s->from.mapped_for = s->layer.mapped_for = NULL;
	free (s->morphs);
	s->morphs = NULL;
	if (!mdx || mdx->numjoints < 1 || mdx->numjoints > ANIM_MOST_JOINTS) return false;
	animxform_t model[ANIM_MOST_JOINTS];
	for (int j = 0; j < mdx->numjoints; ++j)
	{
		const mdx_joint_t *in = &mdx->joints[j];
		memcpy (model[j].rotation, in->rotation, sizeof (model[j].rotation));
		memcpy (model[j].position, in->position, sizeof (model[j].position));
		model[j].scale = 1.0f;
		s->parents[j] = in->parent;
	}
	AnimPose_FromModel (model, s->parents, mdx->numjoints, s->bind);
	s->morphs = mdx->nummorphs > 0 ? (float *)calloc ((size_t)mdx->nummorphs, sizeof (float)) : NULL;
	s->numjoints = mdx->numjoints;
	return true;
}

static void Anim_Map (slot_t *s, play_t *p)
{
	if (p->mapped_for == s->mdx) return;
	char names[ANIM_MOST_JOINTS][MDX_NAME];
	for (int j = 0; j < s->numjoints; ++j)
		q_strlcpy (names[j], s->mdx->joints[j].name, sizeof (names[j]));
	const int found = AnimPose_BindNames (&names[0][0], MDX_NAME, s->numjoints, p->clip->tracks[0].name, sizeof (mdxanim_track_t),
		p->clip->numtracks, p->map);
	if (p->clip->numtracks && found < p->clip->numtracks)
		Con_DPrintf ("%s: %d of its %d tracks are joints of entity %d's model\n", p->path, found, p->clip->numtracks, s->entnum);
	p->mapped_for = s->mdx;
}

/* where a play is in its clip now */
static float Anim_Time (const play_t *p)
{
	return MDXAnim_Wrap (p->clip, (float)(cl.time - p->start) * p->rate, p->loop);
}

/* the events a clip passes from one time in it to another */
static void Anim_PassEvents (const slot_t *s, const mdxanim_t *clip, const char *path, float from, float now, qboolean loop, const entity_t *e)
{
	if (!clip->numevents || now == from) return;
	int indexes[32];
	const int count = MDXAnim_EventsBetween (clip, from, now, loop, indexes, 32);
	for (int i = 0; i < count && i < 32; ++i)
	{
		const mdxanim_event_t *ev = &clip->events[indexes[i]];
		if (ev->kind == MDXANIM_EVENT_SOUND)
		{
			sfx_t *sfx = S_PrecacheSound (ev->name);
			if (sfx) S_StartSound (s->entnum, 0 /* CHAN_AUTO */, sfx, (float *)e->origin, 1.0f, 1.0f);
		}
		if (anim_debug.value)
			Con_Printf ("anim: entity %d %s at %.2f s: %s %s\n", s->entnum, path, ev->time,
				ev->kind == MDXANIM_EVENT_FOOT ? "foot" : ev->kind == MDXANIM_EVENT_SOUND ? "sound" : ev->kind == MDXANIM_EVENT_SYNC ? "sync" :
				ev->kind == MDXANIM_EVENT_TAG ? "tag" : "id", ev->name);
	}
}

static void Anim_Events (slot_t *s, play_t *p, float now, const entity_t *e)
{
	Anim_PassEvents (s, p->clip, p->path, p->last, now, p->loop, e);
	p->last = now;
}

static void Anim_AddCurves (const mdx_model_t *mdx, const mdxanim_t *clip, float t, float weight, float *morphs, qboolean *any)
{
	if (!clip || weight <= 0.0f) return;
	for (int c = 0; c < clip->numcurves; ++c)
	{
		const float v = MDXAnim_SampleCurve (clip, c, t) * weight;
		const int	m = MDX_FindMorph (mdx, clip->curves[c].name);
		if (m >= 0)
			morphs[m] += v;
		else
		{
			const int viseme = MDX_FindViseme (mdx, clip->curves[c].name);
			if (viseme < 0) continue;
			MDX_AddViseme (mdx, viseme, v, morphs);
		}
		*any = true;
	}
}


/* ---- graphs ---- */

static void Graph_FreeCache (void)
{
	for (int i = 0; i < graph_count; ++i)
		AnimGraph_FreeDef (graphs[i].def);
	graph_count = 0;
}

static qboolean Graph_EndsWith (const char *s, const char *end)
{
	const size_t a = strlen (s), b = strlen (end);
	return a >= b && !q_strcasecmp (s + a - b, end);
}

/* a definition from a file: a .mdxgraph compiled as it is read, or a .mdxgraphc as it is; with neither ending, the
 * source if there is one (what is being worked on), else the compiled one (what is shipped) */
static animgraph_def_t *Graph_Read (const char *path, qboolean *found)
{
	unsigned int path_id;
	byte		*data = COM_LoadFile (path, &path_id);
	*found = data != NULL;
	if (!data) return NULL;
	char			 why[256];
	animgraph_def_t *def = NULL;
	if (Graph_EndsWith (path, ".mdxgraphc"))
		def = AnimGraph_Read (data, (size_t)com_filesize, why, sizeof (why));
	else
	{
		char *text = (char *)malloc ((size_t)com_filesize + 1);
		uint8_t *bytes = NULL;
		size_t	 size = 0;
		if (text)
		{
			memcpy (text, data, (size_t)com_filesize);
			text[com_filesize] = 0;
			if (AnimGraph_Compile (text, &bytes, &size, why, sizeof (why))) def = AnimGraph_Read (bytes, size, why, sizeof (why));
			free (bytes);
			free (text);
		}
		else
			q_strlcpy (why, "out of memory", sizeof (why));
	}
	if (!def) Con_Warning ("%s: %s\n", path, why);
	Mem_Free (data);
	return def;
}

static const animgraph_def_t *Graph_Load (const char *path)
{
	for (int i = 0; i < graph_count; ++i)
		if (!strcmp (graphs[i].path, path)) return graphs[i].def;
	animgraph_def_t *def = NULL;
	qboolean		 found = false;
	if (Graph_EndsWith (path, ".mdxgraph") || Graph_EndsWith (path, ".mdxgraphc"))
		def = Graph_Read (path, &found);
	else
	{
		char name[MAX_QPATH];
		q_snprintf (name, sizeof (name), "%s.mdxgraph", path);
		def = Graph_Read (name, &found);
		if (!found)
		{
			q_snprintf (name, sizeof (name), "%s.mdxgraphc", path);
			def = Graph_Read (name, &found);
		}
	}
	if (!found) Con_Warning ("no animation graph %s\n", path);
	if (graph_count == GRAPH_CACHE)
	{
		Con_Warning ("anim: more than %d animation graphs\n", GRAPH_CACHE);
		AnimGraph_FreeDef (def);
		return NULL;
	}
	q_strlcpy (graphs[graph_count].path, path, sizeof (graphs[graph_count].path));
	graphs[graph_count++].def = def;
	return def;
}

static const mdxanim_t *Graph_Clip (void *context, const char *path)
{
	(void)context;
	return Anim_Load (path);
}

/* Plays a graph on an entity in place of its base clip ("" or "none": no graph). Whether it could be read. */
static qboolean Graph_Set (int entnum, const char *path)
{
	slot_t *s = Anim_Slot (entnum, path && *path && strcmp (path, "none"));
	if (!s) return !path || !*path || !strcmp (path, "none");
	if (!path || !*path || !strcmp (path, "none"))
	{
		AnimGraph_Destroy (s->graph);
		s->graph = NULL;
		s->graph_def = NULL;
		s->graph_path[0] = 0;
		s->numset = 0;
		if (!Anim_Playing (s)) Anim_Release (s);
		return true;
	}
	const animgraph_def_t *def = Graph_Load (path);
	if (!def)
	{
		if (!Anim_Playing (s)) Anim_Release (s);
		return false;
	}
	if (s->graph_def == def && !strcmp (s->graph_path, path)) return true; /* already: it goes on as it is */
	AnimGraph_Destroy (s->graph);
	s->graph = NULL;
	s->graph_def = def;
	q_strlcpy (s->graph_path, path, sizeof (s->graph_path));
	s->numset = 0;
	s->nav_have = false;
	/* in place of the base clip; a layer stays over it */
	s->base.clip = s->from.clip = NULL;
	s->stopping = false;
	s->fade_time = 0.0f;
	return true;
}

static void Graph_Apply (slot_t *s, const graph_param_t *p)
{
	if (!s->graph) return;
	const int index = AnimGraph_FindParam (s->graph_def, p->name);
	if (index >= 0) AnimGraph_SetParam (s->graph, index, p->value);
}

/* A parameter game code sets: kept by name (given to the instance when there is one, and saved), and from then on
 * navigation leaves it alone. */
static qboolean Graph_Param (int entnum, const char *name, const float value[3])
{
	slot_t *s = Anim_Slot (entnum, false);
	if (!s || !s->graph_path[0]) return false;
	graph_param_t *p = NULL;
	for (int i = 0; i < s->numset; ++i)
		if (!strcmp (s->set[i].name, name)) p = &s->set[i];
	if (!p)
	{
		if (s->numset == GRAPH_SET)
		{
			Con_Warning ("anim: entity %d: more than %d graph parameters set\n", entnum, GRAPH_SET);
			return false;
		}
		p = &s->set[s->numset++];
		q_strlcpy (p->name, name, sizeof (p->name));
	}
	memcpy (p->value, value, sizeof (p->value));
	Graph_Apply (s, p);
	return s->graph_def && AnimGraph_FindParam (s->graph_def, name) >= 0;
}

/* the instance on the entity's skeleton, made when its model is known (and again for another model) */
static qboolean Graph_Instance (slot_t *s)
{
	if (s->graph && s->graph_for == s->mdx) return true;
	AnimGraph_Destroy (s->graph);
	s->graph = NULL;
	s->graph_for = s->mdx;
	if (!s->graph_def || !s->mdx) return false;
	animgraph_skeleton_t sk = {s->numjoints, s->mdx->joints[0].name, sizeof (mdx_joint_t), s->parents, s->bind};
	char				 why[256];
	s->graph = AnimGraph_Create (s->graph_def, &sk, Graph_Clip, NULL, why, sizeof (why));
	if (!s->graph)
	{
		Con_Warning ("%s on entity %d: %s\n", s->graph_path, s->entnum, why);
		s->graph_path[0] = 0; /* not tried again every frame */
		s->graph_def = NULL;
		return false;
	}
	if (why[0]) Con_DPrintf ("%s on entity %d: %s\n", s->graph_path, s->entnum, why);
	for (int i = 0; i < s->numset; ++i)
		Graph_Apply (s, &s->set[i]);
	/* a new instance snaps at its first update: a game loaded, or a character made, is where its parameters put it */
	s->graph_last = cl.time;
	return true;
}

static qboolean Graph_SetByGame (const slot_t *s, const char *name)
{
	for (int i = 0; i < s->numset; ++i)
		if (!strcmp (s->set[i].name, name)) return true;
	return false;
}

static void Graph_Auto (slot_t *s, const char *name, float x, float y, float z)
{
	const int index = AnimGraph_FindParam (s->graph_def, name);
	if (index < 0 || Graph_SetByGame (s, name)) return;
	const float v[3] = {x, y, z};
	AnimGraph_SetParam (s->graph, index, v);
}

/* Navigation's parameters, from how the entity moves as the client sees it (whatever moved it: navigation, game
 * code, root motion): speed (units a second over the ground), move_x and move_y (that velocity in the entity's
 * own frame: x ahead, y to its left), move (both, as a vector), move_dir (degrees from ahead, + to the left) and
 * turn_rate (degrees a second, + to the left). Smoothed over a tenth of a second or so. */
static void Graph_Navigation (slot_t *s, const entity_t *e, float dt)
{
	const float yaw = e->angles[1];
	if (!s->nav_have || dt <= 0.0f)
	{
		if (!s->nav_have)
		{
			AG_CLEAR (s->nav_velocity);
			s->nav_turn = 0.0f;
		}
		VectorCopy (e->origin, s->nav_origin);
		s->nav_yaw = yaw;
		s->nav_have = true;
	}
	else
	{
		vec3_t moved;
		VectorSubtract (e->origin, s->nav_origin, moved);
		if (VectorLength (moved) > 64.0f + 1000.0f * dt)
			AG_CLEAR (moved); /* a teleport, not a walk */
		const float k = 1.0f - expf (-dt / 0.12f);
		for (int i = 0; i < 3; ++i)
			s->nav_velocity[i] += (moved[i] / dt - s->nav_velocity[i]) * k;
		float turned = yaw - s->nav_yaw;
		turned -= 360.0f * floorf ((turned + 180.0f) / 360.0f);
		s->nav_turn += (turned / dt - s->nav_turn) * k;
		VectorCopy (e->origin, s->nav_origin);
		s->nav_yaw = yaw;
	}
	const float c = cosf (DEG2RAD (yaw)), sn = sinf (DEG2RAD (yaw));
	const float vx = s->nav_velocity[0], vy = s->nav_velocity[1];
	float		ahead = vx * c + vy * sn, left = -vx * sn + vy * c;
	if (fabsf (ahead) < 0.5f) ahead = 0.0f;
	if (fabsf (left) < 0.5f) left = 0.0f;
	const float speed = sqrtf (ahead * ahead + left * left);
	Graph_Auto (s, "speed", speed, 0, 0);
	Graph_Auto (s, "move_x", ahead, 0, 0);
	Graph_Auto (s, "move_y", left, 0, 0);
	Graph_Auto (s, "move", ahead, left, 0);
	Graph_Auto (s, "move_dir", speed > 0.0f ? AG_DEGREES (atan2f (left, ahead)) : 0.0f, 0, 0);
	Graph_Auto (s, "turn_rate", fabsf (s->nav_turn) < 1.0f ? 0.0f : s->nav_turn, 0, 0);
}

/* root motion over the update, in the world: the clip's (x ahead, y left, z up, in the model's units) turned by the
 * entity's yaw and sized by its scale */
static void Graph_RootMotion (slot_t *s, const entity_t *e)
{
	animxform_t	  delta;
	agroot_mode_t mode;
	AnimGraph_Root (s->graph, &delta, &mode);
	if (mode == AG_ROOT_IGNORE) return;
	const float scale = R_EntityModelScale (e);
	const float c = cosf (DEG2RAD (e->angles[1])), sn = sinf (DEG2RAD (e->angles[1]));
	const vec3_t world = {(delta.position[0] * c - delta.position[1] * sn) * scale, (delta.position[0] * sn + delta.position[1] * c) * scale,
		delta.position[2] * scale};
	const float turn = AG_DEGREES (2.0f * atan2f (delta.rotation[2], delta.rotation[3]));
	if (mode == AG_ROOT_DRIVE)
	{
		VectorAdd (s->drive, world, s->drive);
		s->drive_yaw += turn;
	}
	else
	{
		VectorAdd (s->extracted, world, s->extracted);
		s->extracted_yaw += turn;
	}
}

/* ---- the debugging overlay ---- */

static char		   overlay[2][4096];
static int		   overlay_shown; /* the one drawn; the other is written */
static volatile int overlay_index; /* written here, read where the screen is drawn: a whole buffer at a time */

static void Graph_Overlay (void)
{
	const int write = 1 - overlay_index;
	char	 *out = overlay[write];
	size_t	  at = 0;
	out[0] = 0;
	for (int i = 0; i < ANIM_SLOTS && at + 256 < sizeof (overlay[0]); ++i)
	{
		const slot_t *s = &slots[i];
		if (!s->used || !s->graph) continue;
		at += (size_t)q_snprintf (out + at, sizeof (overlay[0]) - at, "entity %d: %s\n", s->entnum, s->graph_path);
		if (at >= sizeof (overlay[0])) break;
		char text[1536];
		AnimGraph_Describe (s->graph, text, sizeof (text));
		at += (size_t)q_snprintf (out + at, sizeof (overlay[0]) - at, "%s", text);
		if (at >= sizeof (overlay[0])) break;
	}
	if (at >= sizeof (overlay[0])) out[sizeof (overlay[0]) - 1] = 0;
	overlay_index = write;
}

void CL_Anim_DrawDebug (cb_context_t *cbx)
{
	if (!animgraph_debug.value || cls.state != ca_connected) return;
	overlay_shown = overlay_index;
	const char *text = overlay[overlay_shown];
	if (!text[0]) return;
	GL_SetCanvas (cbx, CANVAS_DEFAULT); /* the window's pixels, below the notify lines */
	int	 y = 48;
	char line[160];
	while (*text && y < (int)glheight - 16)
	{
		const char *end = strchr (text, '\n');
		size_t		n = end ? (size_t)(end - text) : strlen (text);
		if (n >= sizeof (line)) n = sizeof (line) - 1;
		memcpy (line, text, n);
		line[n] = 0;
		Draw_String (cbx, 8, y, line);
		y += 8;
		text = end ? end + 1 : text + strlen (text);
	}
}

/* ---- saved games ---- */

static char **pending;
static int	  numpending;

void CL_Anim_WriteSave (void (*write) (void *context, const char *line), void *context)
{
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		const slot_t *s = &slots[i];
		if (!s->used || !s->graph_path[0] || strpbrk (s->graph_path, " \t\r\n\"")) continue;
		char line[MAX_QPATH + 64];
		q_snprintf (line, sizeof (line), "ag.g %d %s\n", s->entnum, s->graph_path);
		write (context, line);
		for (int k = 0; k < s->numset; ++k)
		{
			q_snprintf (line, sizeof (line), "ag.p %d %s %.9g %.9g %.9g\n", s->entnum, s->set[k].name, s->set[k].value[0], s->set[k].value[1],
				s->set[k].value[2]);
			write (context, line);
		}
	}
}

void CL_Anim_ReadSave (const char *token, const char *line)
{
	char **grown = (char **)realloc (pending, sizeof (*pending) * (size_t)(numpending + 1));
	if (!grown) return;
	pending = grown;
	const size_t n = strlen (token) + strlen (line) + 2;
	char		*copy = (char *)malloc (n);
	if (!copy) return;
	q_snprintf (copy, n, "%s %s", token, line);
	pending[numpending++] = copy;
}

/* once the level a game was loaded into is in: its graphs and their parameters back; each instance snaps */
static void Graph_ApplyPending (void)
{
	if (!numpending || cls.signon != SIGNONS) return;
	for (int i = 0; i < numpending; ++i)
	{
		const char *text = COM_Parse (pending[i]);
		char		kind[8];
		q_strlcpy (kind, com_token, sizeof (kind));
		text = text ? COM_Parse (text) : NULL;
		const int entnum = text ? atoi (com_token) : 0;
		text = text ? COM_Parse (text) : NULL;
		char name[MAX_QPATH];
		q_strlcpy (name, text ? com_token : "", sizeof (name));
		if (entnum > 0 && name[0])
		{
			if (!strcmp (kind, "ag.g"))
				Graph_Set (entnum, name);
			else
			{
				float v[3] = {0, 0, 0};
				for (int k = 0; k < 3 && text; ++k)
				{
					text = COM_Parse (text);
					if (text || com_token[0]) v[k] = (float)atof (com_token);
				}
				Graph_Param (entnum, name, v);
			}
		}
		free (pending[i]);
	}
	free (pending);
	pending = NULL;
	numpending = 0;
}

/* the root motion of graphs in drive mode moves their entities on the server, when the game is played here: once
 * a server frame, by what the client's frames have added up */
void CL_Anim_DriveServer (void)
{
	if (!sv.active || qcvm != &sv.qcvm || cls.state != ca_connected || !cls.netcon || !IS_LOOP_DRIVER (cls.netcon->driver)) return;
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		slot_t *s = &slots[i];
		if (!s->used || (VectorLength (s->drive) == 0.0f && s->drive_yaw == 0.0f)) continue;
		if (s->entnum > 0 && s->entnum < qcvm->num_edicts)
		{
			edict_t *ent = EDICT_NUM (s->entnum);
			if (!ent->free)
			{
				vec3_t end;
				VectorAdd (ent->v.origin, s->drive, end);
				const trace_t trace = SV_Move (ent->v.origin, ent->v.mins, ent->v.maxs, end, MOVE_NORMAL, ent);
				if (!trace.allsolid) VectorCopy (trace.endpos, ent->v.origin);
				ent->v.angles[1] = anglemod (ent->v.angles[1] + s->drive_yaw);
				SV_LinkEdict (ent, true);
			}
		}
		AG_CLEAR (s->drive);
		s->drive_yaw = 0.0f;
	}
}

/* a clip played on its own: a pose clip as it is, an additive one added over the bind pose */
static void Anim_SamplePose (const mdxanim_t *clip, const int *map, int n, float t, const animxform_t *bind, animxform_t *out)
{
	MDXAnim_SamplePose (clip, map, n, t, bind, out);
	if (clip->flags & MDXANIM_ADDITIVE) AnimPose_Add (out, bind, out, n, 1.0f, NULL);
}

void CL_Anim_Frame (void)
{
	Graph_ApplyPending ();
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		slot_t *s = &slots[i];
		if (!s->used) continue;
		s->has_pose = s->has_morphs = false;
		if (s->entnum <= 0 || s->entnum >= cl.num_entities || !Anim_Playing (s)) continue;
		entity_t *e = &cl.entities[s->entnum];
		if (!e->model || e->model->type != mod_alias || e->compiled_instance) continue;
		aliashdr_t *hdr = (aliashdr_t *)Mod_Extradata (e->model);
		if (!hdr || !hdr->mdx || !hdr->skeleton || hdr->skeleton->numjoints != hdr->mdx->numjoints) continue;
		if (!Anim_Bind (s, hdr->mdx)) continue;
		const int n = s->numjoints;

		/* how far the base is in, over what it fades from */
		float in = 1.0f;
		if (s->fade_time > 0.0f) in = CLAMP (0.0f, (float)((cl.time - s->fade_start) / s->fade_time), 1.0f);
		if (s->stopping)
		{
			if (in >= 1.0f)
			{
				Anim_Release (s);
				continue;
			}
			in = 1.0f - in;
		}
		else if (in >= 1.0f)
			s->from.clip = NULL;

		/* the base, or the bind pose when only a layer plays */
		animxform_t pose[ANIM_MOST_JOINTS], other[ANIM_MOST_JOINTS];
		float tb = 0.0f, tf = 0.0f;
		qboolean graphed = false;
		if (s->graph_path[0] && Graph_Instance (s))
		{
			/* the graph in place of the base: its decisions, then its tasks */
			float dt = (float)(cl.time - s->graph_last);
			dt = CLAMP (0.0f, dt, 0.25f);
			s->graph_last = cl.time;
			Graph_Navigation (s, e, dt);
			AnimGraph_Update (s->graph, dt, false);
			AnimGraph_Execute (s->graph, pose);
			Graph_RootMotion (s, e);
			/* events from the clips that weigh most: a foot is put down once, not by each walk in a blend */
			const agcontrib_t *c;
			const int		   n_c = AnimGraph_Contributions (s->graph, &c);
			for (int k = 0; k < n_c; ++k)
				if (c[k].weight >= 0.5f) Anim_PassEvents (s, c[k].clip, c[k].clip->name, c[k].from, c[k].to, c[k].loop, e);
			graphed = true;
			in = 1.0f;
		}
		else if (s->base.clip)
		{
			Anim_Map (s, &s->base);
			tb = Anim_Time (&s->base);
			Anim_SamplePose (s->base.clip, s->base.map, n, tb, s->bind, pose);
			Anim_Events (s, &s->base, tb, e);
		}
		else
		{
			memcpy (pose, s->bind, sizeof (animxform_t) * (size_t)n);
			in = 1.0f;
		}
		if (in < 1.0f)
		{
			if (s->from.clip)
			{
				Anim_Map (s, &s->from);
				tf = Anim_Time (&s->from);
				Anim_SamplePose (s->from.clip, s->from.map, n, tf, s->bind, other);
			}
			else
				memcpy (other, s->bind, sizeof (animxform_t) * (size_t)n);
			AnimPose_Blend (pose, other, pose, n, in, NULL);
		}

		/* the layer over it, under its mask */
		float layer = 0.0f, tl = 0.0f;
		if (s->layer.clip)
		{
			float w = s->layer_fade > 0.0f ? CLAMP (0.0f, (float)((cl.time - s->layer_start) / s->layer_fade), 1.0f) : 1.0f;
			if (s->layer_stopping)
			{
				if (w >= 1.0f) s->layer.clip = NULL;
				w = 1.0f - w;
			}
			if (!Anim_Playing (s))
			{
				Anim_Release (s);
				continue;
			}
			if (s->layer.clip && !s->mask_made)
			{
				char names[ANIM_MOST_JOINTS][MDX_NAME], why[128];
				for (int j = 0; j < n; ++j)
					q_strlcpy (names[j], s->mdx->joints[j].name, sizeof (names[j]));
				if (!AnimMask_Build (s->mask, &names[0][0], MDX_NAME, s->parents, n, s->mask_spec, why, sizeof (why)))
				{
					Con_Warning ("anim_layer: %s\n", why);
					s->layer.clip = NULL;
				}
				s->mask_made = true;
				if (!Anim_Playing (s))
				{
					Anim_Release (s);
					continue;
				}
			}
			if (s->layer.clip)
			{
				Anim_Map (s, &s->layer);
				tl = Anim_Time (&s->layer);
				MDXAnim_SamplePose (s->layer.clip, s->layer.map, n, tl, s->bind, other);
				Anim_Events (s, &s->layer, tl, e);
				layer = w * s->layer_weight;
				if (s->layer.clip->flags & MDXANIM_ADDITIVE)
					AnimPose_Add (pose, pose, other, n, layer, s->mask); /* a gesture over the base, by its weight */
				else
					AnimPose_Blend (pose, pose, other, n, layer, s->mask);
			}
		}

		if (r_anim.value)
		{
			float matrices[ANIM_MOST_JOINTS * 12];
			AnimPose_ToModel (pose, s->parents, n, matrices);
			memcpy (s->pose, matrices, sizeof (jointpose_t) * (size_t)n);
			s->has_pose = true;
		}

		/* the face */
		if (s->morphs && s->mdx->nummorphs > 0)
		{
			qboolean any = false;
			memset (s->morphs, 0, sizeof (float) * (size_t)s->mdx->nummorphs);
			if (graphed)
			{
				const agcontrib_t *c;
				const int		   n_c = AnimGraph_Contributions (s->graph, &c);
				for (int k = 0; k < n_c; ++k)
					Anim_AddCurves (s->mdx, c[k].clip, c[k].to, c[k].weight, s->morphs, &any);
			}
			else
				Anim_AddCurves (s->mdx, s->base.clip, tb, in, s->morphs, &any);
			if (in < 1.0f && s->from.clip) Anim_AddCurves (s->mdx, s->from.clip, tf, 1.0f - in, s->morphs, &any);
			if (layer > 0.0f && s->layer.clip)
			{
				/* a layer's curves are added over the base's, by its weight; its mask is for joints only */
				Anim_AddCurves (s->mdx, s->layer.clip, tl, layer, s->morphs, &any);
			}
			s->has_morphs = any && r_anim.value;
		}
	}
	if (animgraph_debug.value) Graph_Overlay ();
}

static const slot_t *Anim_SlotOf (const entity_t *e)
{
	if (!e || e < cl.entities || e >= cl.entities + cl.num_entities) return NULL;
	return Anim_Slot ((int)(e - cl.entities), false);
}

const struct jointpose_s *CL_AnimPose (const entity_t *e, int numjoints)
{
	const slot_t *s = Anim_SlotOf (e);
	if (!s || !s->has_pose || s->numjoints != numjoints) return NULL;
	return s->pose;
}

int CL_AnimMorphWeights (const entity_t *e, const mdx_model_t *mdx, float *weights)
{
	const slot_t *s = Anim_SlotOf (e);
	if (!s || !s->has_morphs || s->mdx != mdx) return false;
	for (int m = 0; m < mdx->nummorphs; ++m)
		weights[m] += s->morphs[m];
	return true;
}

/* ---- game code ---- */

static int Anim_EntnumOf (edict_t *ed, const char *what)
{
	const int entnum = NUM_FOR_EDICT (ed);
	if (!sv.active || cls.state != ca_connected || !cls.netcon || !IS_LOOP_DRIVER (cls.netcon->driver))
	{
		Con_DPrintf ("%s: clips play only where the game is played on this machine, for now\n", what);
		return -1;
	}
	return entnum;
}

/* float anim_play (entity e, string clip, float blend): its length in seconds, 0 if it could not be read */
void PF_anim_play (void)
{
	const int entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "anim_play");
	G_FLOAT (OFS_RETURN) = entnum > 0 ? Anim_Play (entnum, G_STRING (OFS_PARM1), G_FLOAT (OFS_PARM2), 1.0f, -1) : 0.0f;
}

/* void anim_stop (entity e, float blend) */
void PF_anim_stop (void)
{
	const int entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "anim_stop");
	if (entnum > 0) Anim_Stop (entnum, G_FLOAT (OFS_PARM1));
}

/* float anim_layer (entity e, string clip, string mask, float weight): "" for clip takes the layer off */
void PF_anim_layer (void)
{
	const int entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "anim_layer");
	G_FLOAT (OFS_RETURN) = entnum > 0 && Anim_Layer (entnum, G_STRING (OFS_PARM1), G_STRING (OFS_PARM2), G_FLOAT (OFS_PARM3), 0.3f);
}

/* float anim_length (string clip) */
void PF_anim_length (void)
{
	const mdxanim_t *clip = Anim_Load (G_STRING (OFS_PARM0));
	G_FLOAT (OFS_RETURN) = clip ? clip->duration : 0.0f;
}


/* float animgraph_set (entity e, string graph): "" takes it off; 1 if it plays */
void PF_animgraph_set (void)
{
	const int entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_set");
	G_FLOAT (OFS_RETURN) = entnum > 0 && Graph_Set (entnum, G_STRING (OFS_PARM1));
}

/* float animgraph_param (entity e, string name, float value): 1 if the graph has it */
void PF_animgraph_param (void)
{
	const int	entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_param");
	const float v[3] = {G_FLOAT (OFS_PARM2), 0, 0};
	G_FLOAT (OFS_RETURN) = entnum > 0 && Graph_Param (entnum, G_STRING (OFS_PARM1), v);
}

/* float animgraph_paramv (entity e, string name, vector value): for vector and target parameters */
void PF_animgraph_paramv (void)
{
	const int entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_paramv");
	const float *v = G_VECTOR (OFS_PARM2);
	G_FLOAT (OFS_RETURN) = entnum > 0 && Graph_Param (entnum, G_STRING (OFS_PARM1), v);
}

/* float animgraph_paramid (entity e, string name, string id): an ID parameter, by its name ("calm") */
void PF_animgraph_paramid (void)
{
	const int	entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_paramid");
	const float v[3] = {(float)AnimGraph_Id (G_STRING (OFS_PARM2)), 0, 0};
	G_FLOAT (OFS_RETURN) = entnum > 0 && Graph_Param (entnum, G_STRING (OFS_PARM1), v);
}

/* float animgraph_get (entity e, string name): a parameter's value now (navigation's too); 0 if none */
void PF_animgraph_get (void)
{
	const int	  entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_get");
	const slot_t *s = entnum > 0 ? Anim_Slot (entnum, false) : NULL;
	float		  v[3] = {0, 0, 0};
	if (s && s->graph) AnimGraph_GetParam (s->graph, AnimGraph_FindParam (s->graph_def, G_STRING (OFS_PARM1)), v);
	G_FLOAT (OFS_RETURN) = v[0];
}

/* string animgraph_state (entity e, string machine): the state a machine of its graph is in ("" for the first) */
void PF_animgraph_state (void)
{
	const int	  entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_state");
	const slot_t *s = entnum > 0 ? Anim_Slot (entnum, false) : NULL;
	const char	 *want = G_STRING (OFS_PARM1);
	G_INT (OFS_RETURN) = 0;
	if (!s || !s->graph) return;
	const animgraph_def_t *d = s->graph_def;
	for (int m = 0; m < d->nummachines; ++m)
		if (!*want || !strcmp (AnimGraph_String (d, d->machines[m].name), want))
		{
			agmachine_status_t st;
			AnimGraph_MachineStatus (s->graph, m, &st);
			if (st.state >= 0) G_INT (OFS_RETURN) = PR_SetEngineString (AnimGraph_String (d, d->states[d->machines[m].first_state + st.state].name));
			return;
		}
}

/* vector animgraph_rootmotion (entity e): the root motion states in extract mode have had since it was last asked,
 * in the world (x y moved, z turned in degrees, + to the left); for game code that moves the entity itself */
void PF_animgraph_rootmotion (void)
{
	const int entnum = Anim_EntnumOf (G_EDICT (OFS_PARM0), "animgraph_rootmotion");
	slot_t	 *s = entnum > 0 ? Anim_Slot (entnum, false) : NULL;
	float	 *out = G_VECTOR (OFS_RETURN);
	out[0] = out[1] = out[2] = 0.0f;
	if (!s) return;
	out[0] = s->extracted[0];
	out[1] = s->extracted[1];
	out[2] = s->extracted_yaw;
	AG_CLEAR (s->extracted);
	s->extracted_yaw = 0.0f;
}

/* ---- the console ---- */

static int Anim_Entity (const char *arg, const char *what)
{
	const int ent = atoi (arg);
	if (cls.state != ca_connected || ent <= 0 || ent >= cl.num_entities)
	{
		Con_Printf ("%s: no entity %s\n", what, arg);
		return -1;
	}
	return ent;
}

/* anim_play <entity> <clip> [blend] [rate] [loop|once] */
static void Anim_Play_f (void)
{
	if (Cmd_Argc () < 3)
	{
		Con_Printf ("anim_play <entity number> <clip> [blend seconds] [rate] [loop|once]\n");
		return;
	}
	const int ent = Anim_Entity (Cmd_Argv (1), "anim_play");
	if (ent < 0) return;
	const float blend = Cmd_Argc () > 3 ? (float)atof (Cmd_Argv (3)) : 0.25f;
	const float rate = Cmd_Argc () > 4 ? (float)atof (Cmd_Argv (4)) : 1.0f;
	const int	loop = Cmd_Argc () > 5 ? strcmp (Cmd_Argv (5), "once") != 0 : -1;
	const float length = Anim_Play (ent, Cmd_Argv (2), blend, rate, loop);
	if (length > 0.0f || Anim_Load (Cmd_Argv (2))) Con_Printf ("entity %d plays %s (%.2f s)\n", ent, Cmd_Argv (2), length);
}

/* anim_stop <entity> [blend] */
static void Anim_Stop_f (void)
{
	if (Cmd_Argc () < 2)
	{
		Con_Printf ("anim_stop <entity number> [blend seconds]\n");
		return;
	}
	const int ent = Anim_Entity (Cmd_Argv (1), "anim_stop");
	if (ent >= 0) Anim_Stop (ent, Cmd_Argc () > 2 ? (float)atof (Cmd_Argv (2)) : 0.25f);
}

/* anim_layer <entity> <clip|none> [mask] [weight] [blend] */
static void Anim_Layer_f (void)
{
	if (Cmd_Argc () < 3)
	{
		Con_Printf ("anim_layer <entity number> <clip|none> [\"mask\"] [weight] [blend seconds]\n  mask: joints, + for their children, =w for a weight: \"neck=0.5 head+\"\n");
		return;
	}
	const int ent = Anim_Entity (Cmd_Argv (1), "anim_layer");
	if (ent < 0) return;
	Anim_Layer (ent, Cmd_Argv (2), Cmd_Argc () > 3 ? Cmd_Argv (3) : "*", Cmd_Argc () > 4 ? (float)atof (Cmd_Argv (4)) : 1.0f,
		Cmd_Argc () > 5 ? (float)atof (Cmd_Argv (5)) : 0.25f);
}


/* animgraph_set <entity> <graph|none> */
static void Graph_Set_f (void)
{
	if (Cmd_Argc () < 3)
	{
		Con_Printf ("animgraph_set <entity number> <graph|none>\n  graph: progs/gus (a .mdxgraph, compiled as it is read, else a .mdxgraphc), or the file's name\n");
		return;
	}
	const int ent = Anim_Entity (Cmd_Argv (1), "animgraph_set");
	if (ent >= 0 && Graph_Set (ent, Cmd_Argv (2)) && strcmp (Cmd_Argv (2), "none")) Con_Printf ("entity %d plays the graph %s\n", ent, Cmd_Argv (2));
}

/* animgraph_param <entity> <name> <value> [y z] */
static void Graph_Param_f (void)
{
	if (Cmd_Argc () < 4)
	{
		Con_Printf ("animgraph_param <entity number> <name> <value> [y z]\n  a bool takes 1, 0, true or false; an ID a name; a vector three numbers\n");
		return;
	}
	const int ent = Anim_Entity (Cmd_Argv (1), "animgraph_param");
	if (ent < 0) return;
	const slot_t *s = Anim_Slot (ent, false);
	if (!s || !s->graph_def)
	{
		Con_Printf ("animgraph_param: entity %d plays no graph\n", ent);
		return;
	}
	const char *name = Cmd_Argv (2), *text = Cmd_Argv (3);
	const int	index = AnimGraph_FindParam (s->graph_def, name);
	if (index < 0)
	{
		Con_Printf ("animgraph_param: %s has no parameter %s\n", s->graph_path, name);
		return;
	}
	float		   v[3] = {0, 0, 0};
	const uint32_t type = s->graph_def->params[index].type;
	char		  *end;
	v[0] = (float)strtod (text, &end);
	if (*end || end == text)
	{
		if (type == AG_PARAM_ID)
			v[0] = (float)AnimGraph_Id (text);
		else if (!strcmp (text, "true") || !strcmp (text, "false"))
			v[0] = !strcmp (text, "true");
		else
		{
			Con_Printf ("animgraph_param: %s is not a number\n", text);
			return;
		}
	}
	for (int k = 1; k < 3 && Cmd_Argc () > 3 + k; ++k)
		v[k] = (float)atof (Cmd_Argv (3 + k));
	Graph_Param (ent, name, v);
}

static void Graph_Info_f (void)
{
	const int only = Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) : 0;
	int		  playing = 0;
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		const slot_t *s = &slots[i];
		if (!s->used || !s->graph_path[0] || (only && s->entnum != only)) continue;
		++playing;
		Con_Printf ("entity %d: graph %s%s\n", s->entnum, s->graph_path, s->graph ? "" : " (waiting for its model)");
		if (!s->graph) continue;
		const animgraph_def_t *d = s->graph_def;
		char				   text[4096];
		AnimGraph_Describe (s->graph, text, sizeof (text));
		Con_Printf ("%s", text);
		/* the values are in the description above; here, which of them game code set (the rest are defaults or navigation) */
		char set[512] = "";
		for (int p = 0; p < d->numparams; ++p)
		{
			const char *name = AnimGraph_String (d, d->params[p].name);
			if (!Graph_SetByGame (s, name)) continue;
			q_strlcat (set, " ", sizeof (set));
			q_strlcat (set, name, sizeof (set));
		}
		Con_Printf ("  set by game code:%s\n", set[0] ? set : " none");
		const agtask_t *tasks;
		const int		n = AnimGraph_Tasks (s->graph, &tasks);
		int				counts[AG_TASK_TYPES] = {0};
		for (int t = 0; t < n; ++t)
			++counts[tasks[t].type < AG_TASK_TYPES ? tasks[t].type : 0];
		Con_Printf ("  %d tasks: %d sample, %d blend, %d mask, %d add, %d root, %d cached\n", n, counts[AG_TASK_SAMPLE], counts[AG_TASK_BLEND],
			counts[AG_TASK_MASK], counts[AG_TASK_ADD], counts[AG_TASK_ROOT], counts[AG_TASK_CACHED]);
	}
	int found = 0;
	for (int i = 0; i < graph_count; ++i)
		found += graphs[i].def != NULL;
	Con_Printf ("%d entities playing graphs; %d graphs looked for, %d read\n", playing, graph_count, found);
}

/* graphs read (and compiled) again: each instance made anew from what game code set, and snapped */
static void Graph_Reload_f (void)
{
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		AnimGraph_Destroy (slots[i].graph);
		slots[i].graph = NULL;
		slots[i].graph_def = NULL;
	}
	Graph_FreeCache ();
	for (int i = 0; i < ANIM_SLOTS; ++i)
		if (slots[i].used && slots[i].graph_path[0])
		{
			slots[i].graph_def = Graph_Load (slots[i].graph_path);
			if (!slots[i].graph_def) slots[i].graph_path[0] = 0;
			if (!Anim_Playing (&slots[i])) Anim_Release (&slots[i]);
		}
	Con_Printf ("animation graphs read again\n");
}

static void Anim_Info_f (void)
{
	int playing = 0;
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		const slot_t *s = &slots[i];
		if (!s->used || (!s->base.clip && !s->layer.clip)) continue;
		++playing;
		const mdxanim_t *c = s->base.clip;
		if (!c)
			Con_Printf ("entity %d: bind pose\n", s->entnum);
		else
		Con_Printf ("entity %d: %s, %.2f of %.2f s%s, %d tracks, %d curves, %d events%s%s\n", s->entnum, s->base.path, Anim_Time (&s->base), c->duration,
			s->base.loop ? " looping" : "", c->numtracks, c->numcurves, c->numevents, c->root ? ", root motion" : "", s->stopping ? ", stopping" : "");
		if (c && c->root)
		{
			animxform_t end;
			MDXAnim_RootAt (c, c->duration, &end);
			Con_Printf ("  root motion over the clip: %.1f %.1f %.1f units\n", end.position[0], end.position[1], end.position[2]);
		}
		if (s->from.clip) Con_Printf ("  from %s\n", s->from.path);
		if (s->layer.clip) Con_Printf ("  layer %s, mask \"%s\", weight %.2f\n", s->layer.path, s->mask_spec, s->layer_weight);
		if (!s->has_pose) Con_Printf ("  not posed: its model is not an .mdx, or r_anim is 0\n");
	}
	int found = 0;
	for (int i = 0; i < cache_count; ++i)
		found += cache[i].clip != NULL;
	Con_Printf ("%d entities playing clips; %d clips looked for, %d read\n", playing, cache_count, found);
}

static void Anim_Reload_f (void)
{
	/* what is playing goes on with the clip read again */
	char paths[ANIM_SLOTS][3][MAX_QPATH];
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		play_t *p[3] = {&slots[i].base, &slots[i].from, &slots[i].layer};
		for (int k = 0; k < 3; ++k)
		{
			paths[i][k][0] = 0;
			if (slots[i].used && p[k]->clip) q_strlcpy (paths[i][k], p[k]->path, MAX_QPATH);
			p[k]->clip = NULL;
		}
	}
	/* graphs hold clips: their instances are made again, from the clips read again */
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		AnimGraph_Destroy (slots[i].graph);
		slots[i].graph = NULL;
	}
	Anim_FreeCache ();
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		play_t *p[3] = {&slots[i].base, &slots[i].from, &slots[i].layer};
		for (int k = 0; k < 3; ++k)
			if (paths[i][k][0])
			{
				p[k]->clip = Anim_Load (paths[i][k]);
				p[k]->mapped_for = NULL;
			}
		if (slots[i].used && !Anim_Playing (&slots[i])) Anim_Release (&slots[i]);
	}
	Con_Printf ("animation clips read again\n");
}

void CL_Anim_Init (void)
{
	Cvar_RegisterVariable (&r_anim);
	Cvar_RegisterVariable (&anim_debug);
	Cvar_RegisterVariable (&animgraph_debug);
	Cmd_AddCommand ("animgraph_set", Graph_Set_f);
	Cmd_AddCommand ("animgraph_param", Graph_Param_f);
	Cmd_AddCommand ("animgraph_info", Graph_Info_f);
	Cmd_AddCommand ("animgraph_reload", Graph_Reload_f);
	Cmd_AddCommand ("anim_play", Anim_Play_f);
	Cmd_AddCommand ("anim_stop", Anim_Stop_f);
	Cmd_AddCommand ("anim_layer", Anim_Layer_f);
	Cmd_AddCommand ("anim_info", Anim_Info_f);
	Cmd_AddCommand ("anim_reload", Anim_Reload_f);
}
