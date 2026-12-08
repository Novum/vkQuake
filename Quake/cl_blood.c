/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Blood as drops the client simulates and draws as models: see blood_sim.h
 * for what a drop does and docs/blood.md for the rest. */
#include "quakedef.h"
#include "world_cutout.h"
#include "blood_sim.h"

cvar_t cl_blood = {"cl_blood", "1", CVAR_ARCHIVE};			   /* blood that gathers, runs and lies where it fell */
cvar_t cl_blood_drops = {"cl_blood_drops", "1024", CVAR_ARCHIVE}; /* the most drops at once, up to 2048 */
cvar_t cl_blood_time = {"cl_blood_time", "20", CVAR_ARCHIVE};	   /* seconds a drop lasts, as many as are wanted; 0 for a drop that never dries */
cvar_t cl_blood_amount = {"cl_blood_amount", "1", CVAR_ARCHIVE}; /* how many drops a wound throws, as a share of the usual */
cvar_t cl_blood_spray = {"cl_blood_spray", "0", CVAR_ARCHIVE};   /* Quake's own particles of blood as well as the drops */
cvar_t cl_blood_pools = {"cl_blood_pools", "0.667", CVAR_ARCHIVE}; /* the share of small drops that spread into a pool on a floor: the rest stay round */
cvar_t cl_blood_creep = {"cl_blood_creep", "0.5", CVAR_ARCHIVE};   /* the share of pools that go on spreading, slowly, after they have landed */

static blood_drop_t		cl_blood_store[CL_BLOOD_MOST];
static blood_t			cl_blood_all;
static entity_t			cl_blood_entities[CL_BLOOD_MOST];
static uint32_t			cl_blood_drawn[CL_BLOOD_MOST]; /* which drop each entity was last drawn as */
static qmodel_t		   *cl_blood_model; /* a drop in the air: light comes through it */
static qmodel_t		   *cl_blood_lying; /* the same ball for a drop that lies on something: none does */
static const qmodel_t  *cl_blood_world;
static blood_settings_t cl_blood_settings;
static double			cl_blood_then;

void CL_Blood_Init (void)
{
	Cvar_RegisterVariable (&cl_blood);
	Cvar_RegisterVariable (&cl_blood_drops);
	Cvar_RegisterVariable (&cl_blood_time);
	Cvar_RegisterVariable (&cl_blood_amount);
	Cvar_RegisterVariable (&cl_blood_spray);
	Cvar_RegisterVariable (&cl_blood_pools);
	Cvar_RegisterVariable (&cl_blood_creep);
}

/* A new level, or none: what there was is gone, and the model with it. */
static qboolean CL_Blood_Ready (void)
{
	if (!cl.worldmodel || cls.signon != SIGNONS || !(cl_blood.value > 0)) return false;
	uint32_t most = cl_blood_drops.value >= 1 ? (uint32_t)q_min (cl_blood_drops.value, (float)CL_BLOOD_MOST) : 1;
	if (cl_blood_world != cl.worldmodel || cl_blood_all.capacity != most || cl.time < cl_blood_then)
	{
		cl_blood_world = cl.worldmodel;
		cl_blood_model = Mod_ForName ("progs/quiver_blood.mdl", false);
		cl_blood_lying = Mod_ForName ("progs/quiver_blood_lying.mdl", false);
		if (!cl_blood_lying) cl_blood_lying = cl_blood_model;
		Blood_Init (&cl_blood_all, cl_blood_store, most);
	}
	cl_blood_then = cl.time;
	return cl_blood_model != NULL;
}

/* What stops a drop: the world as the client has it. */
static bool CL_Blood_Trace (void *user, const float from[3], const float to[3], float *fraction, float normal[3])
{
	(void)user;
	trace_t trace;
	vec3_t	start = {from[0], from[1], from[2]}, end = {to[0], to[1], to[2]};
	memset (&trace, 0, sizeof (trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);
	SV_RecursiveHullCheck (cl.worldmodel->hulls, start, end, &trace, CONTENTMASK_ANYSOLID);
	/* Through a fence's holes, as a shot goes (world_cutout.c). */
	SV_CutoutPointTrace (cl.worldmodel, cl.worldmodel->hulls, start, end, CONTENTMASK_ANYSOLID, &trace);
	/* One that begins in a wall is let go on until it is out, or dries up. */
	if (trace.allsolid || trace.startsolid || !(trace.fraction < 1)) return false;
	*fraction = trace.fraction;
	VectorCopy (trace.plane.normal, normal);
	return true;
}

static float CL_Blood_Random (float low, float high)
{
	return low + (high - low) * (float)(rand () & 0x7fff) / 32767.0f;
}

/* Whether blood is drops now: if it is, Quake's particles of blood are not
 * made as well, unless they are asked for. */
qboolean CL_Blood_Replaces (void)
{
	return CL_Blood_Ready () && !(cl_blood_spray.value > 0);
}

/* A wound: `count` is how many particles the game asked for, `dir` the way
 * they were to go. */
void CL_Blood_Splash (const vec3_t org, const vec3_t dir, int count)
{
	if (!CL_Blood_Ready ()) return;
	const float amount = isfinite (cl_blood_amount.value) ? CLAMP (0.0f, cl_blood_amount.value, 4.0f) : 1;
	int			drops = (int)((float)count * amount / 5.0f + 0.5f);
	if (count > 0 && amount > 0 && drops < 1) drops = 1;
	if (drops > 12) drops = 12;
	for (int i = 0; i < drops; ++i)
	{
		const float at[3] = {org[0] + CL_Blood_Random (-3, 3), org[1] + CL_Blood_Random (-3, 3), org[2] + CL_Blood_Random (-3, 3)};
		const float velocity[3] = {dir[0] * 12 + CL_Blood_Random (-70, 70), dir[1] * 12 + CL_Blood_Random (-70, 70), dir[2] * 12 + CL_Blood_Random (10, 130)};
		Blood_Spawn (&cl_blood_all, at, velocity, CL_Blood_Random (0.5f, 1.4f));
	}
}

/* What a thing leaves behind it as it flies bleeding: a drop. */
void CL_Blood_Trail (const vec3_t at, const vec3_t along)
{
	if (!CL_Blood_Ready ()) return;
	const float velocity[3] = {along[0] * 0.2f + CL_Blood_Random (-25, 25), along[1] * 0.2f + CL_Blood_Random (-25, 25), along[2] * 0.2f + CL_Blood_Random (-10, 30)};
	Blood_Spawn (&cl_blood_all, at, velocity, CL_Blood_Random (0.4f, 1.0f));
}

void CL_Blood_Run (float seconds)
{
	if (!CL_Blood_Ready () || !cl_blood_all.live) return;
	extern cvar_t sv_gravity;
	Blood_DefaultSettings (&cl_blood_settings);
	cl_blood_settings.gravity = sv_gravity.value;
	cl_blood_settings.pools = isfinite (cl_blood_pools.value) ? CLAMP (0.0f, cl_blood_pools.value, 1.0f) : 1;
	cl_blood_settings.creep = isfinite (cl_blood_creep.value) ? CLAMP (0.0f, cl_blood_creep.value, 1.0f) : 0;
	/* For as long as is asked, and for ever if no time is asked for. */
	cl_blood_settings.lifetime = cl_blood_time.value > 0 && isfinite (cl_blood_time.value) ? cl_blood_time.value : 0;
	if (cl_blood_settings.lifetime > 0 && cl_blood_settings.fade > cl_blood_settings.lifetime * 0.5f) cl_blood_settings.fade = cl_blood_settings.lifetime * 0.5f;
	Blood_Step (&cl_blood_all, &cl_blood_settings, seconds, CL_Blood_Trace, NULL);
}

uint32_t CL_Blood_Count (void)
{
	return cl_blood.value > 0 && cl_blood_model && cl_blood_world == cl.worldmodel ? cl_blood_all.live : 0;
}

/* The entity a drop is drawn as this frame, or NULL for a place with no drop. */
entity_t *CL_Blood_Entity (uint32_t place)
{
	if (place >= cl_blood_all.capacity || !CL_Blood_Count ()) return NULL;
	const blood_drop_t *drop = &cl_blood_store[place];
	float				middle[3], stretch[3];
	if (!cl_blood_settings.gravity) Blood_DefaultSettings (&cl_blood_settings);
	if (!Blood_Shape (drop, &cl_blood_settings, middle, stretch)) return NULL;
	entity_t *ent = &cl_blood_entities[place];
	/* What is behind a drop that lies on something is what it lies on: it is
	 * drawn with the material no light comes through. */
	qmodel_t *model = drop->state == BLOOD_FALLING ? cl_blood_model : cl_blood_lying;
	if (cl_blood_drawn[place] != drop->born || ent->model != model)
	{
		/* Another drop than the one this entity was: what the renderer kept for it is stale. */
		const uint32_t generation = ent->render_generation + 1u;
		memset (ent, 0, sizeof (*ent));
		ent->render_generation = generation;
		ent->netstate = nullentitystate;
		ent->netstate.scale = ENTSCALE_DEFAULT;
		ent->model = model;
		ent->colormap = vid.colormap;
		/* A drop casts no shadow, which would cost far more than it showed,
		 * and is never quite black: blood is made out in the dark. */
		ent->no_occlusion = true;
		ent->never_black = true;
		cl_blood_drawn[place] = drop->born;
	}
	VectorCopy (middle, ent->origin);
	VectorCopy (stretch, ent->stretch);
	return ent;
}
