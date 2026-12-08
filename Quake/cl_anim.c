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

This is the client's: what an entity plays is kept here, by entity number, and
is not sent over the network or kept in saved games yet. Game code that asks for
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

#define ANIM_CACHE 128
#define ANIM_SLOTS 64
#define ANIM_MOST_JOINTS 256
#define ANIM_MASK 128

static cvar_t r_anim = {"r_anim", "1", CVAR_NONE};			  /* 0 draws every animated entity in its model's own pose */
static cvar_t anim_debug = {"anim_debug", "0", CVAR_NONE}; /* 1 prints a clip's events as they are passed */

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
	free (s->morphs);
	memset (s, 0, sizeof (*s));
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
		if (!s->layer.clip && !s->base.clip) Anim_Release (s);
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

static void Anim_Events (slot_t *s, play_t *p, float now, const entity_t *e)
{
	const mdxanim_t *clip = p->clip;
	if (!clip->numevents || now == p->last) return;
	int indexes[32];
	const int count = MDXAnim_EventsBetween (clip, p->last, now, p->loop, indexes, 32);
	for (int i = 0; i < count && i < 32; ++i)
	{
		const mdxanim_event_t *ev = &clip->events[indexes[i]];
		if (ev->kind == MDXANIM_EVENT_SOUND)
		{
			sfx_t *sfx = S_PrecacheSound (ev->name);
			if (sfx) S_StartSound (s->entnum, 0 /* CHAN_AUTO */, sfx, (float *)e->origin, 1.0f, 1.0f);
		}
		if (anim_debug.value)
			Con_Printf ("anim: entity %d %s at %.2f s: %s %s\n", s->entnum, p->path, ev->time,
				ev->kind == MDXANIM_EVENT_FOOT ? "foot" : ev->kind == MDXANIM_EVENT_SOUND ? "sound" : ev->kind == MDXANIM_EVENT_SYNC ? "sync" :
				ev->kind == MDXANIM_EVENT_TAG ? "tag" : "id", ev->name);
	}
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

/* a clip played on its own: a pose clip as it is, an additive one added over the bind pose */
static void Anim_SamplePose (const mdxanim_t *clip, const int *map, int n, float t, const animxform_t *bind, animxform_t *out)
{
	MDXAnim_SamplePose (clip, map, n, t, bind, out);
	if (clip->flags & MDXANIM_ADDITIVE) AnimPose_Add (out, bind, out, n, 1.0f, NULL);
}

void CL_Anim_Frame (void)
{
	for (int i = 0; i < ANIM_SLOTS; ++i)
	{
		slot_t *s = &slots[i];
		if (!s->used) continue;
		s->has_pose = s->has_morphs = false;
		if (s->entnum <= 0 || s->entnum >= cl.num_entities || (!s->base.clip && !s->layer.clip)) continue;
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
		if (s->base.clip)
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
			if (!s->layer.clip && !s->base.clip)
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
				if (!s->layer.clip && !s->base.clip)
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
		if (slots[i].used && !slots[i].base.clip && !slots[i].layer.clip) Anim_Release (&slots[i]);
	}
	Con_Printf ("animation clips read again\n");
}

void CL_Anim_Init (void)
{
	Cvar_RegisterVariable (&r_anim);
	Cvar_RegisterVariable (&anim_debug);
	Cmd_AddCommand ("anim_play", Anim_Play_f);
	Cmd_AddCommand ("anim_stop", Anim_Stop_f);
	Cmd_AddCommand ("anim_layer", Anim_Layer_f);
	Cmd_AddCommand ("anim_info", Anim_Info_f);
	Cmd_AddCommand ("anim_reload", Anim_Reload_f);
}
