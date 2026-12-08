/*
Copyright (C) 2026 Quiver contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.
*/
/* Animation graphs: reading a compiled definition, instances, the update (decisions) and the tasks (poses).
 * See animgraph.h and docs/animgraph.md. The split of definition and instance, value and pose nodes, and of
 * deciding from computing poses follows the public design of Bobby Anguelov's Esoterica (MIT); the code is ours. */

#include "animgraph.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AG_MOST_JOINTS 256

static int Fail (char *error, size_t size, const char *format, ...)
{
	if (error && size)
	{
		va_list args;
		va_start (args, format);
		vsnprintf (error, size, format, args);
		va_end (args);
	}
	return 0;
}

uint32_t AnimGraph_Id (const char *name)
{
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)name; p && *p; ++p)
		h = (h ^ *p) * 16777619u;
	return h & 0xffffffu;
}

const char *AnimGraph_String (const animgraph_def_t *def, uint32_t offset)
{
	return def && offset < def->strings_size ? def->strings + offset : "";
}

int AnimGraph_FindParam (const animgraph_def_t *def, const char *name)
{
	for (int i = 0; def && i < def->numparams; ++i)
		if (!strcmp (AnimGraph_String (def, def->params[i].name), name)) return i;
	return -1;
}

/* ---- reading ---- */

typedef struct
{
	const uint8_t *p;
	size_t		   left;
} reader_t;

static uint32_t U32 (const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline float F32 (const uint8_t *p)
{
	uint32_t u = U32 (p);
	float	 f;
	memcpy (&f, &u, sizeof (f));
	return f;
}

/* a chunk of count records of words 32-bit words each, after its count */
static void *Records (const uint8_t *body, uint32_t size, int words, int *count, char *error, size_t error_size, const char *what)
{
	*count = 0;
	if (size < 4)
	{
		Fail (error, error_size, "%s: no count", what);
		return NULL;
	}
	const uint32_t n = U32 (body);
	if (n > 65536 || (uint64_t)n * (uint64_t)words * 4u != size - 4)
	{
		Fail (error, error_size, "%s: %u records do not fill it", what, n);
		return NULL;
	}
	uint32_t *out = calloc (n ? n : 1, (size_t)words * 4u);
	if (!out)
	{
		Fail (error, error_size, "%s: out of memory", what);
		return NULL;
	}
	for (uint32_t i = 0; i < n * (uint32_t)words; ++i)
		out[i] = U32 (body + 4 + 4 * i); /* floats are copied as their bits */
	*count = (int)n;
	return out;
}

void AnimGraph_FreeDef (animgraph_def_t *def)
{
	if (!def) return;
	free (def->strings);
	free (def->params);
	free (def->values);
	free (def->poses);
	free (def->kids);
	free (def->tris);
	free (def->clips);
	free (def->masks);
	free (def->machines);
	free (def->states);
	free (def->trans);
	free (def);
}

static int StringOk (const animgraph_def_t *d, uint32_t s)
{
	return s < d->strings_size;
}

static int Check (const animgraph_def_t *d, char *error, size_t size)
{
#define BAD(...) return Fail (error, size, __VA_ARGS__)
	for (int i = 0; i < d->numparams; ++i)
		if (!StringOk (d, d->params[i].name) || d->params[i].type >= AG_PARAM_TYPES) BAD ("parameter %d: a name and a type", i);
	for (int i = 0; i < d->numvalues; ++i)
	{
		const agvalue_t *v = &d->values[i];
		if (v->op >= AG_V_OPS) BAD ("value %d: op %u", i, v->op);
		if (v->op == AG_V_PARAM || v->op == AG_V_LEN || v->op == AG_V_YAW)
		{
			if (v->a < 0 || v->a >= d->numparams || v->b < 0 || v->b > 2) BAD ("value %d: no such parameter", i);
			const uint32_t t = d->params[v->a].type;
			if ((v->op != AG_V_PARAM || v->b > 0) && t != AG_PARAM_VECTOR && t != AG_PARAM_TARGET) BAD ("value %d: not a vector", i);
			continue;
		}
		const int uses = v->op == AG_V_CONST ? 0 : v->op <= AG_V_ABS ? 1 : v->op == AG_V_CLAMP ? 3 : 2;
		const int32_t in[3] = {v->a, v->b, v->c};
		for (int k = 0; k < uses; ++k)
			if (in[k] < 0 || in[k] >= i) BAD ("value %d: its inputs come before it", i);
		if (v->op == AG_V_CONST && !isfinite (v->k)) BAD ("value %d: not a number", i);
	}
	for (int i = 0; i < d->numclips; ++i)
		if (!StringOk (d, d->clips[i])) BAD ("clip %d: a path", i);
	for (int i = 0; i < d->nummasks; ++i)
		if (!StringOk (d, d->masks[i].name) || !StringOk (d, d->masks[i].spec)) BAD ("mask %d: a name and joints", i);
	for (int i = 0; i < d->numtris; ++i)
		if (d->tris[i] < 0) BAD ("triangle %d", i / 3);
	int *machine_node = malloc (sizeof (int) * (size_t)(d->nummachines ? d->nummachines : 1));
	if (!machine_node) BAD ("out of memory");
	for (int m = 0; m < d->nummachines; ++m)
		machine_node[m] = -1;
#undef BAD
#define BAD(...)                                \
	do                                          \
	{                                           \
		free (machine_node);                    \
		return Fail (error, size, __VA_ARGS__); \
	} while (0)
	for (int i = 0; i < d->numposes; ++i)
	{
		const agpose_t *p = &d->poses[i];
		if (p->type >= AG_P_TYPES || !StringOk (d, p->name)) BAD ("pose node %d: a type and a name", i);
		if ((uint64_t)p->first_kid + p->numkids > (uint64_t)d->numkids) BAD ("pose node %d: its inputs", i);
		for (uint32_t k = 0; k < p->numkids; ++k)
		{
			const agkid_t *kid = &d->kids[p->first_kid + k];
			if (kid->node < 0 || kid->node >= i || !isfinite (kid->x) || !isfinite (kid->y)) BAD ("pose node %d: its inputs come before it", i);
		}
		const int value_ok_0 = p->i[0] >= -1 && p->i[0] < d->numvalues, value_ok_1 = p->i[1] >= -1 && p->i[1] < d->numvalues;
		switch (p->type)
		{
		case AG_P_BIND:
			break;
		case AG_P_CLIP:
			if (p->i[0] < 0 || p->i[0] >= d->numclips || !value_ok_1 || !isfinite (p->f[0])) BAD ("clip node %d", i);
			break;
		case AG_P_BLEND1D:
			if (p->i[0] < 0 || !value_ok_0 || p->numkids < 1) BAD ("blend node %d", i);
			for (uint32_t k = 1; k < p->numkids; ++k)
				if (!(d->kids[p->first_kid + k].x > d->kids[p->first_kid + k - 1].x)) BAD ("blend node %d: places rising", i);
			break;
		case AG_P_BLEND2D:
			if (p->i[0] < 0 || p->i[1] < 0 || !value_ok_0 || !value_ok_1 || p->numkids < 3 || p->i[3] < 1 || p->i[2] < 0 ||
				(int64_t)p->i[2] + 3 * (int64_t)p->i[3] > d->numtris)
				BAD ("blendspace node %d", i);
			for (int t = 0; t < 3 * p->i[3]; ++t)
				if (d->tris[p->i[2] + t] >= (int32_t)p->numkids) BAD ("blendspace node %d: a triangle", i);
			break;
		case AG_P_LAYER:
			if (p->i[0] < 0 || p->i[0] >= i || p->i[1] < 0 || p->i[1] >= i || p->i[2] < -1 || p->i[2] >= d->numvalues || p->i[3] < -1 ||
				p->i[3] >= d->nummasks)
				BAD ("layer node %d", i);
			break;
		case AG_P_TIMESCALE:
			if (p->i[0] < 0 || p->i[0] >= i || p->i[1] < 0 || p->i[1] >= d->numvalues) BAD ("time scale node %d", i);
			break;
		case AG_P_MACHINE:
		{
			if (p->i[0] < 0 || p->i[0] >= d->nummachines || machine_node[p->i[0]] >= 0) BAD ("machine node %d: one machine, once", i);
			machine_node[p->i[0]] = i;
			const agmachine_t *m = &d->machines[p->i[0]];
			if ((uint64_t)m->first_state + m->numstates > (uint64_t)d->numstates) BAD ("machine node %d: its states", i);
			for (uint32_t s = 0; s < m->numstates; ++s)
				if (d->states[m->first_state + s].pose < 0 || d->states[m->first_state + s].pose >= i) BAD ("machine node %d: its states come before it", i);
			break;
		}
		}
	}
	for (int m = 0; m < d->nummachines; ++m)
	{
		const agmachine_t *mc = &d->machines[m];
		if (!StringOk (d, mc->name) || mc->numstates < 1 || (uint64_t)mc->first_state + mc->numstates > (uint64_t)d->numstates ||
			(uint64_t)mc->first_trans + mc->numtrans > (uint64_t)d->numtrans || mc->start >= mc->numstates)
			BAD ("machine %d: states and transitions", m);
		if (machine_node[m] < 0) BAD ("machine %d: no node plays it", m);
		for (uint32_t s = 0; s < mc->numstates; ++s)
		{
			const agstate_t *st = &d->states[mc->first_state + s];
			if (!StringOk (d, st->name) || st->pose < 0 || st->root > AG_ROOT_DRIVE) BAD ("machine %d: state %u", m, s);
		}
		for (uint32_t t = 0; t < mc->numtrans; ++t)
		{
			const agtrans_t *tr = &d->trans[mc->first_trans + t];
			if (tr->from < -1 || tr->from >= (int32_t)mc->numstates || tr->to >= mc->numstates || tr->condition < -1 ||
				tr->condition >= d->numvalues || !(tr->duration >= 0.0f) || !(tr->after >= 0.0f) || !isfinite (tr->duration))
				BAD ("machine %d: transition %u", m, t);
		}
	}
	free (machine_node);
	if (d->root < 0 || d->root >= d->numposes) return Fail (error, size, "no output");
	return 1;
#undef BAD
}

animgraph_def_t *AnimGraph_Read (const void *data, size_t size, char *error, size_t error_size)
{
	const uint8_t *bytes = data;
	if (!data || size < 16 || memcmp (bytes, ANIMGRAPH_MAGIC, 4))
	{
		Fail (error, error_size, "not an animation graph (no QMDG)");
		return NULL;
	}
	if (U32 (bytes + 4) != ANIMGRAPH_VERSION)
	{
		Fail (error, error_size, "version %u; this engine reads %d", U32 (bytes + 4), ANIMGRAPH_VERSION);
		return NULL;
	}
	animgraph_def_t *d = calloc (1, sizeof (*d));
	if (!d) return NULL;
	d->root = -1;
	const uint32_t chunks = U32 (bytes + 8);
	size_t		   at = 16;
	int			   have_graph = 0;
	char		   seen[16][4];
	int			   numseen = 0;
	for (uint32_t c = 0; c < chunks; ++c)
	{
		if (at + 8 > size)
		{
			Fail (error, error_size, "chunk %u past the end", c);
			goto bad;
		}
		const uint8_t *kind = bytes + at;
		const uint32_t len = U32 (bytes + at + 4);
		if ((uint64_t)at + 8 + len > size)
		{
			Fail (error, error_size, "chunk %.4s past the end", kind);
			goto bad;
		}
		const uint8_t *body = bytes + at + 8;
		for (int s = 0; s < numseen; ++s)
			if (!memcmp (seen[s], kind, 4))
			{
				Fail (error, error_size, "chunk %.4s twice", kind);
				goto bad;
			}
		if (numseen < 16) memcpy (seen[numseen++], kind, 4);
		int n = 0;
#define TAKE(fourcc, field, words, counter)                                                         \
	else if (!memcmp (kind, fourcc, 4))                                                            \
	{                                                                                               \
		d->field = Records (body, len, words, &n, error, error_size, fourcc);                       \
		if (!d->field) goto bad;                                                                    \
		d->counter = n;                                                                             \
	}
		if (!memcmp (kind, "STRS", 4))
		{
			d->strings = malloc (len + 1);
			if (!d->strings) goto bad;
			memcpy (d->strings, body, len);
			d->strings[len] = 0;
			d->strings_size = len;
		}
		else if (!memcmp (kind, "GRPH", 4))
		{
			if (len != 8)
			{
				Fail (error, error_size, "GRPH: 8 bytes");
				goto bad;
			}
			const uint32_t name = U32 (body);
			d->root = (int)U32 (body + 4);
			have_graph = 1;
			d->strings_size = d->strings_size; /* the name is copied once STRS is known */
			memcpy (d->name, &name, sizeof (name));
		}
		TAKE ("PARM", params, 5, numparams)
		TAKE ("VALU", values, 5, numvalues)
		TAKE ("POSE", poses, 11, numposes)
		TAKE ("KIDS", kids, 3, numkids)
		TAKE ("CLPS", clips, 1, numclips)
		TAKE ("MASK", masks, 2, nummasks)
		TAKE ("MACH", machines, 6, nummachines)
		TAKE ("STAT", states, 4, numstates)
		TAKE ("TRAN", trans, 6, numtrans)
		else if (!memcmp (kind, "TRIS", 4))
		{
			d->tris = Records (body, len, 3, &n, error, error_size, "TRIS");
			if (!d->tris) goto bad;
			d->numtris = n * 3;
		}
#undef TAKE
		at += 8 + ((len + 3u) & ~3u);
	}
	if (!d->strings || !have_graph)
	{
		Fail (error, error_size, "no %s", d->strings ? "GRPH" : "STRS");
		goto bad;
	}
	{
		uint32_t name;
		memcpy (&name, d->name, sizeof (name));
		if (!StringOk (d, name))
		{
			Fail (error, error_size, "GRPH: its name");
			goto bad;
		}
		snprintf (d->name, sizeof (d->name), "%s", d->strings + name);
	}
	if (!Check (d, error, error_size)) goto bad;
	return d;
bad:
	AnimGraph_FreeDef (d);
	return NULL;
}

/* ---- instances ---- */

typedef struct
{
	float time, prev; /* a clip: where it is, and where it was before this update */
	float weight;	  /* its weight in the result, last update */
	float blend[3];	  /* a blend: the weights it gave (for debugging) */
	int	  kid[3];
	int	  fresh;	  /* reset: the next update starts it, passing no events */
	unsigned frame;	  /* the update it last moved on in: a node used in two places moves on once */
} agnode_t;

typedef struct
{
	int			 active, from; /* from: a state, -2 the cached pose, -1 none */
	float		 elapsed, duration, state_time;
	uint32_t	 flags;
	int			 started;
	int			 cache_valid;
	animxform_t *cache;
} agmach_t;

struct animgraph_s
{
	const animgraph_def_t *def;
	int					   numjoints;
	int					  *parents;
	animxform_t			  *bind;
	const mdxanim_t		 **clips;
	int					  *maps;  /* numclips * numjoints */
	float				  *masks; /* nummasks * numjoints */
	float (*params)[3];
	float	  *values;
	agnode_t  *nodes;
	agmach_t  *machs;
	int		   snap_next;
	int		   snapping;
	int		   probing; /* a target set to its source's place: it does not count as its update */
	unsigned   frame;
	agtask_t   tasks[ANIMGRAPH_TASKS];
	int		   numtasks;
	agcontrib_t contrib[ANIMGRAPH_CONTRIB];
	int		   numcontrib;
	animxform_t root;
	agroot_mode_t root_mode;
};

const animgraph_def_t *AnimGraph_Def (const animgraph_t *g)
{
	return g ? g->def : NULL;
}

void AnimGraph_Destroy (animgraph_t *g)
{
	if (!g) return;
	for (int m = 0; g->machs && m < g->def->nummachines; ++m)
		free (g->machs[m].cache);
	free (g->parents);
	free (g->bind);
	free (g->clips);
	free (g->maps);
	free (g->masks);
	free (g->params);
	free (g->values);
	free (g->nodes);
	free (g->machs);
	free (g);
}

animgraph_t *AnimGraph_Create (const animgraph_def_t *def, const animgraph_skeleton_t *sk, animgraph_clip_fn clip_fn, void *context, char *error,
	size_t error_size)
{
	if (error && error_size) error[0] = 0;
	if (!def || !sk || sk->numjoints < 1 || sk->numjoints > AG_MOST_JOINTS)
	{
		Fail (error, error_size, "a skeleton of 1 to %d joints", AG_MOST_JOINTS);
		return NULL;
	}
	const int	 n = sk->numjoints;
	animgraph_t *g = calloc (1, sizeof (*g));
	if (!g) return NULL;
	g->def = def;
	g->numjoints = n;
	g->parents = malloc (sizeof (int) * (size_t)n);
	g->bind = malloc (sizeof (animxform_t) * (size_t)n);
	g->clips = calloc ((size_t)def->numclips + 1, sizeof (*g->clips));
	g->maps = calloc ((size_t)def->numclips * (size_t)n + 1, sizeof (int));
	g->masks = calloc ((size_t)def->nummasks * (size_t)n + 1, sizeof (float));
	g->params = calloc ((size_t)def->numparams + 1, sizeof (*g->params));
	g->values = calloc ((size_t)def->numvalues + 1, sizeof (float));
	g->nodes = calloc ((size_t)def->numposes + 1, sizeof (agnode_t));
	g->machs = calloc ((size_t)def->nummachines + 1, sizeof (agmach_t));
	if (!g->parents || !g->bind || !g->clips || !g->maps || !g->masks || !g->params || !g->values || !g->nodes || !g->machs) goto bad;
	memcpy (g->parents, sk->parents, sizeof (int) * (size_t)n);
	for (int j = 0; j < n; ++j)
		if (sk->bind)
			g->bind[j] = sk->bind[j];
		else
			AnimXform_Identity (&g->bind[j]);
	for (int m = 0; m < def->nummachines; ++m)
		if (!(g->machs[m].cache = malloc (sizeof (animxform_t) * (size_t)n))) goto bad;
	for (int c = 0; c < def->numclips; ++c)
	{
		const char *path = AnimGraph_String (def, def->clips[c]);
		g->clips[c] = clip_fn ? clip_fn (context, path) : NULL;
		int *map = g->maps + (size_t)c * (size_t)n;
		if (g->clips[c])
			AnimPose_BindNames (sk->names, sk->stride, n, g->clips[c]->tracks[0].name, sizeof (mdxanim_track_t), g->clips[c]->numtracks, map);
		else
		{
			for (int j = 0; j < n; ++j)
				map[j] = -1;
			if (error && error_size && !error[0]) snprintf (error, error_size, "no clip %s: it plays as the bind pose", path);
		}
	}
	for (int k = 0; k < def->nummasks; ++k)
	{
		char why[160];
		if (!AnimMask_Build (g->masks + (size_t)k * (size_t)n, sk->names, sk->stride, sk->parents, n, AnimGraph_String (def, def->masks[k].spec), why,
				sizeof (why)))
		{
			Fail (error, error_size, "mask %s: %s", AnimGraph_String (def, def->masks[k].name), why);
			goto bad;
		}
	}
	for (int p = 0; p < def->numparams; ++p)
		memcpy (g->params[p], def->params[p].value, sizeof (g->params[p]));
	AnimGraph_Reset (g);
	return g;
bad:
	if (error && error_size && !error[0]) snprintf (error, error_size, "out of memory");
	AnimGraph_Destroy (g);
	return NULL;
}

void AnimGraph_SetParam (animgraph_t *g, int param, const float value[3])
{
	if (!g || param < 0 || param >= g->def->numparams) return;
	const uint32_t type = g->def->params[param].type;
	g->params[param][0] = value[0];
	g->params[param][1] = type == AG_PARAM_VECTOR || type == AG_PARAM_TARGET ? value[1] : 0.0f;
	g->params[param][2] = type == AG_PARAM_VECTOR || type == AG_PARAM_TARGET ? value[2] : 0.0f;
	if (type == AG_PARAM_BOOL) g->params[param][0] = value[0] != 0.0f ? 1.0f : 0.0f;
}

void AnimGraph_GetParam (const animgraph_t *g, int param, float value[3])
{
	value[0] = value[1] = value[2] = 0.0f;
	if (g && param >= 0 && param < g->def->numparams) memcpy (value, g->params[param], sizeof (float) * 3);
}

static void ResetNode (animgraph_t *g, int node);

static void ResetMachine (animgraph_t *g, int m)
{
	agmach_t		  *s = &g->machs[m];
	const agmachine_t *mc = &g->def->machines[m];
	s->active = (int)mc->start;
	s->from = -1;
	s->elapsed = s->duration = s->state_time = 0.0f;
	s->started = 0;
	s->cache_valid = 0;
	ResetNode (g, g->def->states[mc->first_state + mc->start].pose);
}

static void ResetNode (animgraph_t *g, int node)
{
	const agpose_t *p = &g->def->poses[node];
	agnode_t	   *s = &g->nodes[node];
	s->time = s->prev = 0.0f;
	s->fresh = 1;
	for (uint32_t k = 0; k < p->numkids; ++k)
		ResetNode (g, g->def->kids[p->first_kid + k].node);
	switch (p->type)
	{
	case AG_P_LAYER:
		ResetNode (g, p->i[0]);
		ResetNode (g, p->i[1]);
		break;
	case AG_P_TIMESCALE:
		ResetNode (g, p->i[0]);
		break;
	case AG_P_MACHINE:
		ResetMachine (g, p->i[0]);
		break;
	default:
		break;
	}
}

void AnimGraph_Reset (animgraph_t *g)
{
	if (!g) return;
	ResetNode (g, g->def->root);
	g->snap_next = 1;
	g->numtasks = g->numcontrib = 0;
	AnimXform_Identity (&g->root);
	g->root_mode = AG_ROOT_IGNORE;
}

/* ---- values ---- */

static void Values (animgraph_t *g)
{
	const animgraph_def_t *d = g->def;
	float				  *v = g->values;
	for (int i = 0; i < d->numvalues; ++i)
	{
		const agvalue_t *n = &d->values[i];
		const float		 a = n->a >= 0 && n->a < i ? v[n->a] : 0.0f, b = n->b >= 0 && n->b < i ? v[n->b] : 0.0f, c = n->c >= 0 && n->c < i ? v[n->c] : 0.0f;
		float			 r = 0.0f;
		switch ((agvalue_op_t)n->op)
		{
		case AG_V_CONST: r = n->k; break;
		case AG_V_PARAM: r = g->params[n->a][n->b]; break;
		case AG_V_NEG: r = -a; break;
		case AG_V_NOT: r = a == 0.0f; break;
		case AG_V_ABS: r = fabsf (a); break;
		case AG_V_ADD: r = a + b; break;
		case AG_V_SUB: r = a - b; break;
		case AG_V_MUL: r = a * b; break;
		case AG_V_DIV: r = b != 0.0f ? a / b : 0.0f; break;
		case AG_V_LT: r = a < b; break;
		case AG_V_LE: r = a <= b; break;
		case AG_V_GT: r = a > b; break;
		case AG_V_GE: r = a >= b; break;
		case AG_V_EQ: r = a == b; break;
		case AG_V_NE: r = a != b; break;
		case AG_V_AND: r = a != 0.0f && b != 0.0f; break;
		case AG_V_OR: r = a != 0.0f || b != 0.0f; break;
		case AG_V_MIN: r = a < b ? a : b; break;
		case AG_V_MAX: r = a > b ? a : b; break;
		case AG_V_CLAMP: r = a < b ? b : a > c ? c : a; break;
		case AG_V_LEN: r = sqrtf (g->params[n->a][0] * g->params[n->a][0] + g->params[n->a][1] * g->params[n->a][1]); break;
		case AG_V_YAW:
		{
			const float x = g->params[n->a][0], y = g->params[n->a][1];
			r = x == 0.0f && y == 0.0f ? 0.0f : atan2f (y, x) * (180.0f / 3.14159265f);
			break;
		}
		default: break;
		}
		v[i] = isfinite (r) ? r : 0.0f;
	}
}

static float Value (const animgraph_t *g, int v, float otherwise)
{
	return v >= 0 && v < g->def->numvalues ? g->values[v] : otherwise;
}

/* ---- sync tracks ---- */

static int SyncCount (const mdxanim_t *clip)
{
	return clip && clip->numsync > 0 ? clip->numsync : 1;
}

/* where a time is on a clip's sync track: marker index plus the fraction to the next */
static float SyncPos (const mdxanim_t *clip, float t, int loop)
{
	if (!clip || !(clip->duration > 0.0f)) return 0.0f;
	if (!clip->numsync) return t / clip->duration;
	const int n = clip->numsync;
	int		  at = -1;
	for (int s = 0; s < n; ++s)
		if (clip->events[clip->sync[s]].time <= t) at = s;
	if (at < 0)
	{
		if (!loop) return 0.0f;
		at = n - 1;
	}
	const float start = clip->events[clip->sync[at]].time;
	const float end = at + 1 < n ? clip->events[clip->sync[at + 1]].time : (loop ? clip->events[clip->sync[0]].time + clip->duration : clip->duration);
	float		tt = t < start ? t + clip->duration : t;
	float		f = end > start ? (tt - start) / (end - start) : 0.0f;
	f = f < 0.0f ? 0.0f : f > 0.9999f ? 0.9999f : f;
	return (float)at + f;
}

/* the time in a clip at a place on its sync track (the place taken round its number of markers) */
static float SyncTimeAt (const mdxanim_t *clip, float pos, int loop)
{
	if (!clip || !(clip->duration > 0.0f)) return 0.0f;
	const int n = SyncCount (clip);
	pos = fmodf (pos, (float)n);
	if (pos < 0.0f) pos += (float)n;
	if (!clip->numsync) return pos * clip->duration;
	const int	at = (int)pos;
	const float f = pos - (float)at;
	const float start = clip->events[clip->sync[at]].time;
	const float end = at + 1 < n ? clip->events[clip->sync[at + 1]].time : (loop ? clip->events[clip->sync[0]].time + clip->duration : clip->duration);
	float		t = start + f * (end - start);
	if (loop && t >= clip->duration) t -= clip->duration;
	return t < 0.0f ? 0.0f : t > clip->duration ? clip->duration : t;
}

/* ---- the update ---- */

static int Task (animgraph_t *g, agtask_type_t type, int a, int b, float w)
{
	if (g->numtasks >= ANIMGRAPH_TASKS) return a >= 0 ? a : 0; /* too many: the rest are dropped (the pose so far stands) */
	agtask_t *t = &g->tasks[g->numtasks];
	memset (t, 0, sizeof (*t));
	t->type = (uint8_t)type;
	t->a = (int16_t)a;
	t->b = (int16_t)b;
	t->w = w;
	t->mask = t->clip = -1;
	t->store = -1;
	return g->numtasks++;
}

static int ClipLoops (const animgraph_t *g, const agpose_t *p)
{
	const mdxanim_t *clip = g->clips[p->i[0]];
	if (p->flags & AG_ONCE) return 0;
	if (p->flags & AG_LOOP) return 1;
	return clip && (clip->flags & MDXANIM_LOOPS);
}

/* a node's place on its sync track, and how many markers that track has: the clip it follows */
static int SyncOf (const animgraph_t *g, int node, float *pos)
{
	const agpose_t *p = &g->def->poses[node];
	const agnode_t *s = &g->nodes[node];
	switch (p->type)
	{
	case AG_P_CLIP:
	{
		const mdxanim_t *clip = g->clips[p->i[0]];
		*pos = SyncPos (clip, s->time, ClipLoops (g, p));
		return SyncCount (clip);
	}
	case AG_P_BLEND1D:
	case AG_P_BLEND2D:
	{
		/* its heaviest input's */
		int best = 0;
		for (int k = 1; k < 3; ++k)
			if (s->blend[k] > s->blend[best]) best = k;
		const int kid = s->kid[best];
		if (kid >= 0 && (uint32_t)kid < p->numkids) return SyncOf (g, g->def->kids[p->first_kid + kid].node, pos);
		break;
	}
	case AG_P_LAYER:
	case AG_P_TIMESCALE: return SyncOf (g, p->i[0], pos);
	case AG_P_MACHINE:
	{
		const agmach_t *m = &g->machs[p->i[0]];
		return SyncOf (g, g->def->states[g->def->machines[p->i[0]].first_state + m->active].pose, pos);
	}
	default: break;
	}
	*pos = 0.0f;
	return 1;
}

/* a node's fraction of the way through (for transitions that match time) */
static float FractionOf (const animgraph_t *g, int node)
{
	float	  pos;
	const int n = SyncOf (g, node, &pos);
	return pos / (float)n;
}

static int Node (animgraph_t *g, int node, float dt, float weight, const float *sync);

static void Contribute (animgraph_t *g, const mdxanim_t *clip, float from, float to, float weight, int loop)
{
	if (!clip || weight <= 0.0f) return;
	for (int i = 0; i < g->numcontrib; ++i)
		if (g->contrib[i].clip == clip && g->contrib[i].to == to)
		{
			g->contrib[i].weight += weight;
			return;
		}
	if (g->numcontrib >= ANIMGRAPH_CONTRIB) return;
	agcontrib_t *c = &g->contrib[g->numcontrib++];
	c->clip = clip;
	c->from = from;
	c->to = to;
	c->weight = weight;
	c->loop = loop;
}

static int ClipNode (animgraph_t *g, int node, float dt, float weight, const float *sync)
{
	const agpose_t	*p = &g->def->poses[node];
	agnode_t		*s = &g->nodes[node];
	const mdxanim_t *clip = g->clips[p->i[0]];
	const int		 loop = ClipLoops (g, p);
	if (s->frame == g->frame && !s->fresh && !sync)
	{
		/* played already this update, in another place: the same time again */
		const int t = Task (g, AG_TASK_SAMPLE, -1, -1, 1.0f);
		agtask_t *task = &g->tasks[t];
		task->clip = (int16_t)p->i[0];
		task->from = s->prev;
		task->to = s->time;
		task->loop = (uint8_t)loop;
		s->weight += weight;
		Contribute (g, clip, s->prev, s->time, weight, loop);
		return t;
	}
	if (!g->probing) s->frame = g->frame;
	s->prev = s->time;
	if (clip)
	{
		if (sync)
			s->time = SyncTimeAt (clip, *sync, loop);
		else if (!s->fresh)
		{
			const float rate = p->f[0] * Value (g, p->i[1], 1.0f);
			s->time = MDXAnim_Wrap (clip, s->time + dt * rate, loop);
		}
	}
	if (s->fresh) s->prev = s->time;
	s->fresh = 0;
	s->weight = weight;
	const int t = Task (g, AG_TASK_SAMPLE, -1, -1, 1.0f);
	agtask_t *task = &g->tasks[t];
	task->clip = (int16_t)p->i[0];
	task->from = s->prev;
	task->to = s->time;
	task->loop = (uint8_t)loop;
	Contribute (g, clip, s->prev, s->time, weight, loop);
	return t;
}

/* weights of up to three inputs: blend the first two, then the third over them */
static int Mix (animgraph_t *g, const int *task, const float *w, int count)
{
	int	  out = task[0];
	float sum = w[0];
	for (int k = 1; k < count; ++k)
	{
		sum += w[k];
		if (w[k] <= 0.0f) continue;
		out = Task (g, AG_TASK_BLEND, out, task[k], sum > 0.0f ? w[k] / sum : 0.0f);
	}
	return out;
}

/* updates the inputs a blend gives weight to: the heaviest at its own pace (or the one asked), the others kept to
 * its place on the sync track unless the blend says not */
static int BlendKids (animgraph_t *g, int node, const int *kid, const float *w, int count, float dt, float weight, const float *sync)
{
	const agpose_t *p = &g->def->poses[node];
	agnode_t	   *s = &g->nodes[node];
	int				order[3], used = 0, best = -1;
	for (int k = 0; k < count && used < 3; ++k)
		if (w[k] > 1e-4f)
		{
			order[used++] = k;
			if (best < 0 || w[k] > w[best]) best = k;
		}
	s->weight = weight;
	for (int k = 0; k < 3; ++k)
	{
		s->kid[k] = k < count ? kid[k] : -1;
		s->blend[k] = k < count ? w[k] : 0.0f;
	}
	if (best < 0) return Task (g, AG_TASK_BIND, -1, -1, 1.0f);
	int	  tasks[3];
	float ws[3];
	float lead;
	const int lead_node = g->def->kids[p->first_kid + kid[best]].node;
	tasks[0] = Node (g, lead_node, dt, weight * w[best], sync);
	ws[0] = w[best];
	SyncOf (g, lead_node, &lead);
	int n = 1;
	for (int u = 0; u < used; ++u)
	{
		const int k = order[u];
		if (k == best) continue;
		const int other = g->def->kids[p->first_kid + kid[k]].node;
		tasks[n] = Node (g, other, dt, weight * w[k], (p->flags & AG_NOSYNC) ? sync : &lead);
		ws[n++] = w[k];
	}
	return Mix (g, tasks, ws, n);
}

static int Blend1D (animgraph_t *g, int node, float dt, float weight, const float *sync)
{
	const agpose_t *p = &g->def->poses[node];
	const agkid_t  *kids = g->def->kids + p->first_kid;
	const float		x = Value (g, p->i[0], 0.0f);
	int				kid[2] = {0, 0};
	float			w[2] = {1.0f, 0.0f};
	if (p->numkids > 1)
	{
		if (x <= kids[0].x)
			kid[0] = kid[1] = 0;
		else if (x >= kids[p->numkids - 1].x)
			kid[0] = kid[1] = (int)p->numkids - 1;
		else
			for (uint32_t k = 0; k + 1 < p->numkids; ++k)
				if (x < kids[k + 1].x)
				{
					kid[0] = (int)k;
					kid[1] = (int)k + 1;
					w[1] = (x - kids[k].x) / (kids[k + 1].x - kids[k].x);
					w[0] = 1.0f - w[1];
					break;
				}
	}
	return BlendKids (g, node, kid, w, kid[1] != kid[0] ? 2 : 1, dt, weight, sync);
}

/* barycentric weights of p in triangle a b c; returns 0 for a flat one */
static int Barycentric (const float *p, const float *a, const float *b, const float *c, float *w)
{
	const float v0x = b[0] - a[0], v0y = b[1] - a[1], v1x = c[0] - a[0], v1y = c[1] - a[1], v2x = p[0] - a[0], v2y = p[1] - a[1];
	const float den = v0x * v1y - v1x * v0y;
	if (fabsf (den) < 1e-9f) return 0;
	w[1] = (v2x * v1y - v1x * v2y) / den;
	w[2] = (v0x * v2y - v2x * v0y) / den;
	w[0] = 1.0f - w[1] - w[2];
	return 1;
}

/* the point of segment a b nearest p, as the weight of b */
static float Along (const float *p, const float *a, const float *b)
{
	const float dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy;
	if (l <= 0.0f) return 0.0f;
	float t = ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l;
	return t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
}

/* The weights of a blendspace's triangles at a point: the triangle it is in, else the nearest point on the edge of
 * the space (so a speed past the fastest clip plays the fastest clip, at its own speed). */
int AnimGraph_BlendspaceWeights (const agkid_t *kids, const int32_t *tris, int numtris, const float *at, int *kid, float *w)
{
	float best = 1e30f;
	int	  found = 0;
	for (int t = 0; t < numtris; ++t)
	{
		const int32_t *tri = tris + 3 * t;
		const float	   a[2] = {kids[tri[0]].x, kids[tri[0]].y}, b[2] = {kids[tri[1]].x, kids[tri[1]].y}, c[2] = {kids[tri[2]].x, kids[tri[2]].y};
		float		   bw[3];
		if (!Barycentric (at, a, b, c, bw)) continue;
		if (bw[0] >= -1e-5f && bw[1] >= -1e-5f && bw[2] >= -1e-5f)
		{
			for (int k = 0; k < 3; ++k)
			{
				kid[k] = tri[k];
				w[k] = bw[k] < 0.0f ? 0.0f : bw[k];
			}
			const float sum = w[0] + w[1] + w[2];
			for (int k = 0; k < 3; ++k)
				w[k] /= sum;
			return 1;
		}
		/* outside: the nearest of its edges */
		const float *corner[3] = {a, b, c};
		for (int e = 0; e < 3; ++e)
		{
			const float *p0 = corner[e], *p1 = corner[(e + 1) % 3];
			const float	 u = Along (at, p0, p1);
			const float	 qx = p0[0] + u * (p1[0] - p0[0]) - at[0], qy = p0[1] + u * (p1[1] - p0[1]) - at[1];
			const float	 dd = qx * qx + qy * qy;
			if (dd < best)
			{
				best = dd;
				kid[0] = tri[e];
				kid[1] = tri[(e + 1) % 3];
				kid[2] = tri[(e + 2) % 3];
				w[0] = 1.0f - u;
				w[1] = u;
				w[2] = 0.0f;
				found = 1;
			}
		}
	}
	return found;
}

static int Blend2D (animgraph_t *g, int node, float dt, float weight, const float *sync)
{
	const agpose_t *p = &g->def->poses[node];
	const float		at[2] = {Value (g, p->i[0], 0.0f), Value (g, p->i[1], 0.0f)};
	int				kid[3] = {0, 0, 0};
	float			w[3] = {1.0f, 0.0f, 0.0f};
	AnimGraph_BlendspaceWeights (g->def->kids + p->first_kid, g->def->tris + p->i[2], p->i[3], at, kid, w);
	return BlendKids (g, node, kid, w, 3, dt, weight, sync);
}

static int Layer (animgraph_t *g, int node, float dt, float weight, const float *sync)
{
	const agpose_t *p = &g->def->poses[node];
	agnode_t	   *s = &g->nodes[node];
	float			w = Value (g, p->i[2], 1.0f);
	w = w < 0.0f ? 0.0f : w > 1.0f ? 1.0f : w;
	s->weight = weight;
	s->blend[0] = w;
	const int base = Node (g, p->i[0], dt, weight, sync);
	if (w <= 1e-4f) return base;
	const int layer = Node (g, p->i[1], dt, weight * w, NULL);
	const int t = Task (g, (p->flags & AG_ADDITIVE) ? AG_TASK_ADD : (p->i[3] >= 0 ? AG_TASK_MASK : AG_TASK_BLEND), base, layer, w);
	g->tasks[t].mask = (int16_t)p->i[3];
	return t;
}

static float Ease (float x, uint32_t flags)
{
	x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
	return (flags & AG_T_SMOOTH) ? x * x * (3.0f - 2.0f * x) : x;
}

static int Machine (animgraph_t *g, int node, float dt, float weight, const float *sync)
{
	const agpose_t	  *p = &g->def->poses[node];
	const int		   mi = p->i[0];
	const agmachine_t *mc = &g->def->machines[mi];
	agmach_t		  *m = &g->machs[mi];
	const agstate_t	  *states = g->def->states + mc->first_state;
	g->nodes[node].weight = weight;
	const int again = g->nodes[node].frame == g->frame && m->started && !g->probing;
	if (again) dt = 0.0f; /* played already this update, in another place: no time, no transitions */
	if (!g->probing) g->nodes[node].frame = g->frame;

	/* transitions: one a frame, or in a row until none fires when snapping */
	for (int hop = 0; hop < (again ? 0 : g->snapping ? 8 : 1); ++hop)
	{
		const agtrans_t *fire = NULL;
		for (uint32_t t = 0; t < mc->numtrans; ++t)
		{
			const agtrans_t *tr = &g->def->trans[mc->first_trans + t];
			if (tr->from >= 0 && tr->from != m->active) continue;
			if ((int)tr->to == m->active) continue;
			if (!g->snapping && m->state_time < tr->after) continue;
			if (tr->condition >= 0 && Value (g, tr->condition, 0.0f) == 0.0f) continue;
			fire = tr;
			break;
		}
		if (!fire) break;
		const int source_node = states[m->active].pose;
		float	  start_pos = 0.0f;
		int		  start_mode = 0;
		if (fire->flags & AG_T_SYNC)
		{
			SyncOf (g, source_node, &start_pos);
			start_mode = 1;
		}
		else if (fire->flags & AG_T_MATCH)
		{
			start_pos = FractionOf (g, source_node);
			start_mode = 2;
		}
		const int blending = !g->snapping && fire->duration > 0.0f;
		if (blending)
			m->from = (m->from != -1 && m->elapsed < m->duration) ? (m->cache_valid ? -2 : -1) : m->active; /* cut short: from what was seen */
		else
			m->from = -1;
		m->active = (int)fire->to;
		m->elapsed = 0.0f;
		m->duration = blending ? fire->duration : 0.0f;
		m->flags = fire->flags;
		m->state_time = 0.0f;
		const int target = states[m->active].pose;
		ResetNode (g, target);
		if (start_mode)
		{
			/* one update with no time sets the target to the source's place */
			const int keep = g->numtasks, keep_c = g->numcontrib;
			float	  pos = start_pos;
			if (start_mode == 2)
			{
				float	  dummy;
				const int count = SyncOf (g, target, &dummy);
				pos = start_pos * (float)count;
			}
			const int was = g->probing;
			g->probing = 1;
			Node (g, target, 0.0f, 0.0f, &pos);
			g->probing = was;
			g->numtasks = keep;
			g->numcontrib = keep_c;
		}
	}
	m->started = 1;

	float alpha = 1.0f;
	if (m->from != -1 && m->duration > 0.0f)
	{
		m->elapsed += dt;
		if (m->elapsed >= m->duration)
			m->from = -1;
		else
			alpha = Ease (m->elapsed / m->duration, m->flags);
	}
	else
		m->from = -1;

	float	   source_pos;
	const float *keep_sync = sync;
	if (m->from >= 0 && (m->flags & AG_T_SYNC))
	{
		SyncOf (g, states[m->from].pose, &source_pos);
		/* the source moves on by itself; the target is kept to it while they blend */
	}
	int out;
	int source_task = -1;
	if (m->from >= 0)
	{
		source_task = Node (g, states[m->from].pose, dt, weight * (1.0f - alpha), keep_sync);
		source_task = Task (g, AG_TASK_ROOT, source_task, -1, 1.0f);
		g->tasks[source_task].mode = (uint8_t)states[m->from].root;
		if (m->flags & AG_T_SYNC)
		{
			SyncOf (g, states[m->from].pose, &source_pos);
			keep_sync = &source_pos;
		}
	}
	else if (m->from == -2)
		source_task = Task (g, AG_TASK_CACHED, -1, -1, 1.0f), g->tasks[source_task].clip = (int16_t)mi;
	int target_task = Node (g, states[m->active].pose, dt, weight * alpha, keep_sync);
	target_task = Task (g, AG_TASK_ROOT, target_task, -1, 1.0f);
	g->tasks[target_task].mode = (uint8_t)states[m->active].root;
	out = source_task >= 0 ? Task (g, AG_TASK_BLEND, source_task, target_task, alpha) : target_task;
	g->tasks[out].store = (int16_t)mi;
	m->state_time += dt;
	m->elapsed = m->from != -1 ? m->elapsed : m->duration;
	g->nodes[node].blend[0] = alpha;
	return out;
}

static int Node (animgraph_t *g, int node, float dt, float weight, const float *sync)
{
	if (g->numtasks >= ANIMGRAPH_TASKS) return ANIMGRAPH_TASKS - 1; /* too many: the rest are not looked at */
	const agpose_t *p = &g->def->poses[node];
	switch (p->type)
	{
	case AG_P_CLIP: return ClipNode (g, node, dt, weight, sync);
	case AG_P_BLEND1D: return Blend1D (g, node, dt, weight, sync);
	case AG_P_BLEND2D: return Blend2D (g, node, dt, weight, sync);
	case AG_P_LAYER: return Layer (g, node, dt, weight, sync);
	case AG_P_TIMESCALE:
	{
		float rate = Value (g, p->i[1], 1.0f);
		rate = rate < 0.0f ? 0.0f : rate;
		g->nodes[node].weight = weight;
		g->nodes[node].blend[0] = rate;
		return Node (g, p->i[0], dt * rate, weight, sync);
	}
	case AG_P_MACHINE: return Machine (g, node, dt, weight, sync);
	default: g->nodes[node].weight = weight; return Task (g, AG_TASK_BIND, -1, -1, 1.0f);
	}
}

void AnimGraph_Update (animgraph_t *g, float dt, int snap)
{
	if (!g) return;
	if (!(dt >= 0.0f) || !isfinite (dt)) dt = 0.0f;
	g->snapping = snap || g->snap_next;
	g->snap_next = 0;
	g->numtasks = g->numcontrib = 0;
	++g->frame;
	Values (g);
	Node (g, g->def->root, g->snapping ? 0.0f : dt, 1.0f, NULL);
	g->snapping = 0;
}

/* ---- the tasks ---- */

static animxform_t *pool;
static int			pool_joints;

static void RootDelta (const mdxanim_t *clip, float from, float to, int loop, animxform_t *out)
{
	AnimXform_Identity (out);
	if (!clip || !clip->root) return;
	animxform_t a, b, inv;
	if (loop && to < from)
	{
		/* round the end: from to the end, then the start to to */
		animxform_t first, second, end, start;
		MDXAnim_RootAt (clip, from, &a);
		MDXAnim_RootAt (clip, clip->duration, &end);
		AnimXform_Relative (&a, &end, &first);
		MDXAnim_RootAt (clip, 0.0f, &start);
		MDXAnim_RootAt (clip, to, &b);
		AnimXform_Relative (&start, &b, &second);
		AnimXform_Concat (&first, &second, out);
		return;
	}
	MDXAnim_RootAt (clip, from, &a);
	MDXAnim_RootAt (clip, to, &b);
	AnimXform_Relative (&a, &b, &inv);
	*out = inv;
}

void AnimGraph_Execute (animgraph_t *g, animxform_t *pose)
{
	if (!g) return;
	const int n = g->numjoints;
	if (!g->numtasks)
	{
		memcpy (pose, g->bind, sizeof (animxform_t) * (size_t)n);
		AnimXform_Identity (&g->root);
		g->root_mode = AG_ROOT_IGNORE;
		return;
	}
	if (pool_joints < n)
	{
		animxform_t *grown = realloc (pool, sizeof (animxform_t) * (size_t)n * ANIMGRAPH_TASKS);
		if (!grown)
		{
			memcpy (pose, g->bind, sizeof (animxform_t) * (size_t)n);
			return;
		}
		pool = grown;
		pool_joints = n;
	}
	animxform_t	  root[ANIMGRAPH_TASKS];
	uint8_t		  additive[ANIMGRAPH_TASKS], mode[ANIMGRAPH_TASKS];
	static animxform_t scratch[AG_MOST_JOINTS];
	for (int i = 0; i < g->numtasks; ++i)
	{
		const agtask_t *t = &g->tasks[i];
		animxform_t	   *out = pool + (size_t)i * (size_t)n;
		const animxform_t *a = t->a >= 0 && t->a < i ? pool + (size_t)t->a * (size_t)n : g->bind;
		const animxform_t *b = t->b >= 0 && t->b < i ? pool + (size_t)t->b * (size_t)n : g->bind;
		const float		  *mask = t->mask >= 0 && t->mask < g->def->nummasks ? g->masks + (size_t)t->mask * (size_t)n : NULL;
		additive[i] = 0;
		mode[i] = AG_ROOT_IGNORE;
		AnimXform_Identity (&root[i]);
		const int ai = t->a >= 0 && t->a < i, bi = t->b >= 0 && t->b < i;
		switch ((agtask_type_t)t->type)
		{
		case AG_TASK_SAMPLE:
		{
			const mdxanim_t *clip = t->clip >= 0 ? g->clips[t->clip] : NULL;
			if (clip)
			{
				MDXAnim_SamplePose (clip, g->maps + (size_t)t->clip * (size_t)n, n, t->to, g->bind, out);
				additive[i] = (clip->flags & MDXANIM_ADDITIVE) != 0;
				RootDelta (clip, t->from, t->to, t->loop, &root[i]);
				mode[i] = AG_ROOT_EXTRACT;
			}
			else
				memcpy (out, g->bind, sizeof (animxform_t) * (size_t)n);
			break;
		}
		case AG_TASK_BLEND:
		case AG_TASK_MASK:
		{
			/* an additive input blended with a pose is taken as over the bind pose */
			const animxform_t *pa = a, *pb = b;
			static animxform_t scratch_b[AG_MOST_JOINTS];
			if (ai && additive[t->a])
			{
				AnimPose_Add (scratch, g->bind, a, n, 1.0f, NULL);
				pa = scratch;
			}
			if (bi && additive[t->b])
			{
				AnimPose_Add (scratch_b, g->bind, b, n, 1.0f, NULL);
				pb = scratch_b;
			}
			if (ai && bi && additive[t->a] && additive[t->b] && t->type == AG_TASK_BLEND)
			{
				/* two additives blend as additives */
				AnimPose_Blend (out, a, b, n, t->w, NULL);
				additive[i] = 1;
			}
			else
				AnimPose_Blend (out, pa, pb, n, t->w, t->type == AG_TASK_MASK ? mask : NULL);
			if (t->type == AG_TASK_BLEND)
			{
				animxform_t ra, rb;
				AnimXform_Identity (&ra);
				AnimXform_Identity (&rb);
				if (ai) ra = root[t->a];
				if (bi) rb = root[t->b];
				AnimPose_Blend (&root[i], &ra, &rb, 1, t->w, NULL);
				mode[i] = t->w < 0.5f ? (ai ? mode[t->a] : AG_ROOT_IGNORE) : (bi ? mode[t->b] : AG_ROOT_IGNORE);
			}
			else
			{
				root[i] = ai ? root[t->a] : root[i];
				mode[i] = ai ? mode[t->a] : AG_ROOT_IGNORE;
			}
			break;
		}
		case AG_TASK_ADD:
		{
			const animxform_t *pa = a;
			if (ai && additive[t->a])
			{
				AnimPose_Add (scratch, g->bind, a, n, 1.0f, NULL);
				pa = scratch;
			}
			if (bi && additive[t->b])
				AnimPose_Add (out, pa, b, n, t->w, mask);
			else
			{
				/* a pose clip as a layer to add: its change from the bind pose */
				static animxform_t change[AG_MOST_JOINTS];
				AnimPose_MakeAdditive (change, b, g->bind, n);
				AnimPose_Add (out, pa, change, n, t->w, mask);
			}
			root[i] = ai ? root[t->a] : root[i];
			mode[i] = ai ? mode[t->a] : AG_ROOT_IGNORE;
			break;
		}
		case AG_TASK_ROOT:
			memcpy (out, a, sizeof (animxform_t) * (size_t)n);
			additive[i] = ai ? additive[t->a] : 0;
			if (t->mode == AG_ROOT_IGNORE)
				AnimXform_Identity (&root[i]);
			else
				root[i] = ai ? root[t->a] : root[i];
			mode[i] = t->mode;
			break;
		case AG_TASK_CACHED:
		{
			const agmach_t *m = t->clip >= 0 && t->clip < g->def->nummachines ? &g->machs[t->clip] : NULL;
			memcpy (out, m && m->cache_valid ? m->cache : g->bind, sizeof (animxform_t) * (size_t)n);
			break;
		}
		default: memcpy (out, g->bind, sizeof (animxform_t) * (size_t)n); break;
		}
		if (t->store >= 0 && t->store < g->def->nummachines)
		{
			agmach_t *m = &g->machs[t->store];
			if (additive[i])
				AnimPose_Add (m->cache, g->bind, out, n, 1.0f, NULL);
			else
				memcpy (m->cache, out, sizeof (animxform_t) * (size_t)n);
			m->cache_valid = 1;
		}
	}
	const int last = g->numtasks - 1;
	if (additive[last])
		AnimPose_Add (pose, g->bind, pool + (size_t)last * (size_t)n, n, 1.0f, NULL);
	else
		memcpy (pose, pool + (size_t)last * (size_t)n, sizeof (animxform_t) * (size_t)n);
	g->root = root[last];
	g->root_mode = (agroot_mode_t)mode[last];
}

void AnimGraph_Root (const animgraph_t *g, animxform_t *delta, agroot_mode_t *mode)
{
	if (!g)
	{
		AnimXform_Identity (delta);
		*mode = AG_ROOT_IGNORE;
		return;
	}
	*delta = g->root;
	*mode = g->root_mode;
}

int AnimGraph_Contributions (const animgraph_t *g, const agcontrib_t **out)
{
	*out = g ? g->contrib : NULL;
	return g ? g->numcontrib : 0;
}

int AnimGraph_Tasks (const animgraph_t *g, const agtask_t **out)
{
	*out = g ? g->tasks : NULL;
	return g ? g->numtasks : 0;
}

void AnimGraph_MachineStatus (const animgraph_t *g, int machine, agmachine_status_t *out)
{
	memset (out, 0, sizeof (*out));
	out->state = out->from = -1;
	if (!g || machine < 0 || machine >= g->def->nummachines) return;
	const agmach_t *m = &g->machs[machine];
	out->state = m->active;
	out->from = m->from;
	out->blend = m->from != -1 && m->duration > 0.0f ? Ease (m->elapsed / m->duration, m->flags) : 1.0f;
	out->time = m->state_time;
}

static void Append (char *out, size_t size, size_t *at, const char *format, ...)
{
	if (*at >= size) return;
	va_list args;
	va_start (args, format);
	const int n = vsnprintf (out + *at, size - *at, format, args);
	va_end (args);
	if (n > 0) *at += (size_t)n < size - *at ? (size_t)n : size - *at - 1;
}

static void DescribeNode (const animgraph_t *g, int node, int depth, char *out, size_t size, size_t *at)
{
	const animgraph_def_t *d = g->def;
	const agpose_t		  *p = &d->poses[node];
	const agnode_t		  *s = &g->nodes[node];
	const char			  *name = AnimGraph_String (d, p->name);
	if (depth > 8) return;
	switch (p->type)
	{
	case AG_P_MACHINE:
	{
		agmachine_status_t st;
		const agmachine_t *mc = &d->machines[p->i[0]];
		AnimGraph_MachineStatus (g, p->i[0], &st);
		Append (out, size, at, "%*s%s: %s", depth * 2, "", AnimGraph_String (d, mc->name), AnimGraph_String (d, d->states[mc->first_state + st.state].name));
		if (st.from >= 0)
			Append (out, size, at, " %.2f from %s", st.blend, AnimGraph_String (d, d->states[mc->first_state + st.from].name));
		else if (st.from == -2)
			Append (out, size, at, " %.2f from the cut-short blend", st.blend);
		Append (out, size, at, " (%.1f s)\n", st.time);
		DescribeNode (g, d->states[mc->first_state + st.state].pose, depth + 1, out, size, at);
		if (st.from >= 0) DescribeNode (g, d->states[mc->first_state + st.from].pose, depth + 1, out, size, at);
		break;
	}
	case AG_P_BLEND1D:
	case AG_P_BLEND2D:
		Append (out, size, at, "%*s%s:", depth * 2, "", name);
		for (int k = 0; k < 3; ++k)
			if (s->kid[k] >= 0 && s->blend[k] > 1e-3f && (uint32_t)s->kid[k] < p->numkids)
				Append (out, size, at, " %s %.2f", AnimGraph_String (d, d->poses[d->kids[p->first_kid + s->kid[k]].node].name), s->blend[k]);
		Append (out, size, at, "\n");
		break;
	case AG_P_LAYER:
		Append (out, size, at, "%*s%s: layer %s %.2f%s\n", depth * 2, "", name, AnimGraph_String (d, d->poses[p->i[1]].name), s->blend[0],
			(p->flags & AG_ADDITIVE) ? " additive" : "");
		DescribeNode (g, p->i[0], depth + 1, out, size, at);
		break;
	case AG_P_TIMESCALE:
		Append (out, size, at, "%*s%s: rate %.2f\n", depth * 2, "", name, s->blend[0]);
		DescribeNode (g, p->i[0], depth + 1, out, size, at);
		break;
	case AG_P_CLIP:
		Append (out, size, at, "%*s%s: %.2f s, weight %.2f\n", depth * 2, "", name, s->time, s->weight);
		break;
	default: break;
	}
}

void AnimGraph_Describe (const animgraph_t *g, char *out, size_t size)
{
	size_t at = 0;
	if (!size) return;
	out[0] = 0;
	if (!g) return;
	Append (out, size, &at, "graph %s, %d tasks\n", g->def->name, g->numtasks);
	DescribeNode (g, g->def->root, 1, out, size, &at);
	for (int p = 0; p < g->def->numparams; ++p)
	{
		const agparam_t *par = &g->def->params[p];
		if (par->type == AG_PARAM_VECTOR || par->type == AG_PARAM_TARGET)
			Append (out, size, &at, "  %s = %.1f %.1f %.1f\n", AnimGraph_String (g->def, par->name), g->params[p][0], g->params[p][1], g->params[p][2]);
		else
			Append (out, size, &at, "  %s = %g\n", AnimGraph_String (g->def, par->name), g->params[p][0]);
	}
}
