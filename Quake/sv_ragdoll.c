/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "sv_ecs.h"
#include "sv_ragdoll.h"
#include "phys_ragdoll.h"
#include "phys_box3d_ragdoll.h"
#include "sv_box3d.h"
#include "q_ctype.h"

extern cvar_t sv_gravity;

/* A monster that dies becomes a ragdoll without game code asking. */
cvar_t sv_ragdolls = {"sv_ragdolls", "1", CVAR_ARCHIVE};
/* The most bodies there may be at once. Past that the dead keep to their
 * animations. */
cvar_t sv_ragdoll_max = {"sv_ragdoll_max", "256", CVAR_ARCHIVE};
/* How hard a kill throws the body away from whoever made it, in units a
 * second, before what the last blow did beyond killing is added. */
cvar_t sv_ragdoll_push = {"sv_ragdoll_push", "180", CVAR_ARCHIVE};
/* A body is made of rigid parts by Box3D, which has it meet props and other
 * bodies, when Box3D is on (sv_box3d 1). 0 makes it of the engine's own
 * particles. A body keeps what it was made of, but that Box3D's bodies are
 * made again of particles when Box3D is turned off. */
cvar_t sv_ragdoll_box3d = {"sv_ragdoll_box3d", "1", CVAR_ARCHIVE};

/* A body, with all it needs: a model may be loaded again under it. */
typedef struct
{
	int			  entity;
	int			  modelindex; /* the model it was made of: another, and it is over */
	qboolean	  automatic;  /* made for a dead monster, not for a component */
	ragdoll_rig_t rig;
	ragdoll_t	  body;
	/* Or the body Box3D has of it, in the world it is in. */
	physb3_ragdoll_t *b3;
	physb3_t		 *world;
	jointpose_t	  pose[RAGDOLL_MOST_JOINTS];
	/* The pose it had at the tick before, for whoever draws it between two
	 * ticks, and whether that is another pose than the one it has now. */
	jointpose_t pose_before[RAGDOLL_MOST_JOINTS];
	qboolean	pose_moved;
	float		radius; /* how thick its bones are */
	/* What each particle lies on: an entity, 0 for the world, or -1 for
	 * nothing, in the air or on another part of the body. A particle on a
	 * lift goes where the lift goes, and so does what lies on it. */
	int		 on[RAGDOLL_MOST_JOINTS];
	byte	 floored[RAGDOLL_MOST_JOINTS]; /* it was on a floor this tick */
	qboolean rides;						   /* some of it lies on what is not the world */
	float	 wildest;					   /* the fastest any part of it has gone since it was last asked about */
	/* What the entity was before it was a body, for one that is given back
	 * to its animation. */
	vec3_t was_mins, was_maxs;
	float  was_movetype;
} sv_ragdoll_t;

/* The most brush entities that may move bodies in one tick. */
#define SV_RAGDOLL_MOVERS 128

/* What is known of an entity: its body, or that none can be made of it. */
#define SV_RAGDOLL_UNKNOWN 0u
#define SV_RAGDOLL_REFUSED 0xffffffffu

static struct
{
	sv_ragdoll_t **bodies;
	uint32_t	   count, capacity;
	uint32_t	  *of_entity; /* body index + 1, by entity number */
	int			  *model_of;  /* the model the entry was made for */
	uint32_t	   entities;
	/* Where each entity made of brushes was at the last tick, and those that
	 * have moved since, with how far: lifts, doors, trains. */
	float (*mover_at)[3];
	byte  *mover_known;
	struct
	{
		int	  entity;
		float moved[3];
	} movers[SV_RAGDOLL_MOVERS];
	uint32_t mover_count;
	qboolean movers_stale; /* nothing was watching them for a while */
	uint32_t moving, started; /* of the last tick, and since the map began */
	uint64_t	   ticks;
	double		   tick_ms, total_ms;
} sv_ragdoll;

void SV_Ragdoll_Reset (void)
{
	for (uint32_t i = 0; i < sv_ragdoll.count; ++i)
	{
		/* The world they are in goes after them, with whatever is left in it. */
		if (sv_ragdoll.bodies[i]->b3) PhysB3_RemoveRagdoll (NULL, sv_ragdoll.bodies[i]->b3);
		free (sv_ragdoll.bodies[i]);
	}
	free (sv_ragdoll.bodies);
	free (sv_ragdoll.of_entity);
	free (sv_ragdoll.model_of);
	free (sv_ragdoll.mover_at);
	free (sv_ragdoll.mover_known);
	memset (&sv_ragdoll, 0, sizeof (sv_ragdoll));
}

static qboolean SV_Ragdoll_Know (uint32_t entities)
{
	if (entities <= sv_ragdoll.entities) return true;
	uint32_t capacity = sv_ragdoll.entities ? sv_ragdoll.entities : 1024;
	while (capacity < entities)
		capacity *= 2;
	uint32_t *of_entity = realloc (sv_ragdoll.of_entity, (size_t)capacity * sizeof (*of_entity));
	if (of_entity) sv_ragdoll.of_entity = of_entity;
	int *model_of = realloc (sv_ragdoll.model_of, (size_t)capacity * sizeof (*model_of));
	if (model_of) sv_ragdoll.model_of = model_of;
	float (*mover_at)[3] = realloc (sv_ragdoll.mover_at, (size_t)capacity * sizeof (*mover_at));
	if (mover_at) sv_ragdoll.mover_at = mover_at;
	byte *mover_known = realloc (sv_ragdoll.mover_known, (size_t)capacity);
	if (mover_known) sv_ragdoll.mover_known = mover_known;
	if (!of_entity || !model_of || !mover_at || !mover_known) return false;
	memset (of_entity + sv_ragdoll.entities, 0, (size_t)(capacity - sv_ragdoll.entities) * sizeof (*of_entity));
	memset (model_of + sv_ragdoll.entities, 0, (size_t)(capacity - sv_ragdoll.entities) * sizeof (*model_of));
	memset (mover_known + sv_ragdoll.entities, 0, (size_t)(capacity - sv_ragdoll.entities));
	sv_ragdoll.entities = capacity;
	return true;
}

/* A body is over. An entity that goes on without it is given back the box
 * it had, standing where its body lay. */
static void SV_Ragdoll_Remove (uint32_t index, qboolean goes_on)
{
	sv_ragdoll_t *body = sv_ragdoll.bodies[index];
	if ((uint32_t)body->entity < sv_ragdoll.entities) sv_ragdoll.of_entity[body->entity] = SV_RAGDOLL_UNKNOWN;
	if (goes_on && body->entity > 0 && body->entity < qcvm->num_edicts && !EDICT_NUM (body->entity)->free)
	{
		edict_t *ent = EDICT_NUM (body->entity);
		float	 root[3], lowest;
		if (body->b3)
		{
			float mins[3], maxs[3];
			PhysB3_RagdollBounds (body->world, body->b3, root, mins, maxs);
			lowest = mins[2] + body->radius;
		}
		else
		{
			memcpy (root, body->body.particles[body->rig.particle_of[body->rig.root]].position, sizeof (root));
			lowest = root[2];
			for (uint32_t i = 0; i < body->body.body.particle_count; ++i)
				if (body->body.particles[i].position[2] < lowest) lowest = body->body.particles[i].position[2];
		}
		ent->v.origin[0] = root[0];
		ent->v.origin[1] = root[1];
		ent->v.origin[2] = lowest - body->radius - body->was_mins[2];
		VectorCopy (body->was_mins, ent->v.mins);
		VectorCopy (body->was_maxs, ent->v.maxs);
		VectorSubtract (ent->v.maxs, ent->v.mins, ent->v.size);
		ent->v.movetype = body->was_movetype;
		SV_LinkEdict (ent, false);
	}
	if (body->b3)
	{
		PhysB3_RemoveRagdoll (body->world, body->b3);
		SV_Box3D_Hold (-1);
	}
	free (body);
	sv_ragdoll.bodies[index] = sv_ragdoll.bodies[--sv_ragdoll.count];
	if (index < sv_ragdoll.count) sv_ragdoll.of_entity[sv_ragdoll.bodies[index]->entity] = index + 1;
}

/* What stops a particle: the world, its static models and whatever else is
 * solid to a thing that passes monsters by. What it comes down on is
 * remembered: a lift carries what lies on it. */
static bool SV_Ragdoll_Trace (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	sv_ragdoll_t *body = (sv_ragdoll_t *)user;
	vec3_t		  start = {from[0], from[1], from[2]}, end = {to[0], to[1], to[2]};
	trace_t		  trace = SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, EDICT_NUM (body->entity));
	/* A particle that is in something solid already, a hand that was through
	 * a wall when its owner died, is let go on until it is out. */
	if (trace.allsolid || trace.startsolid || !(trace.fraction < 1)) return false;
	*fraction = trace.fraction;
	VectorCopy (trace.plane.normal, normal);
	if (trace.plane.normal[2] > 0.7f && particle < RAGDOLL_MOST_JOINTS)
	{
		body->on[particle] = trace.ent ? NUM_FOR_EDICT (trace.ent) : 0;
		body->floored[particle] = 1;
	}
	return true;
}

/* What a joint is, by what it is called. The models of the game name a
 * knee for the bone below it, "lower_leg", "Calf", and so with an elbow. */
static byte SV_Ragdoll_JointKind (const char *name)
{
	static const char *const hinges[] = {"lower", "calf", "shin", "forearm", "knee", "elbow"};
	/* A neck and a collarbone bend only a little. A "shoulder" is taken for a collarbone further on, if an arm hangs from it. */
	static const char *const stiff[] = {"neck", "clav", "collar"};
	static const char *const balls[] = {"upper", "thigh", "shoulder", "tail", "tentacle", "spine", "head", "jaw", "hand", "wrist"};
	char					 lower[32];
	size_t					 length = 0;
	for (; name[length] && length < sizeof (lower) - 1; ++length)
		lower[length] = (char)q_tolower ((unsigned char)name[length]);
	lower[length] = 0;
	for (size_t i = 0; i < countof (hinges); ++i)
		if (strstr (lower, hinges[i])) return RAGDOLL_JOINT_HINGE;
	for (size_t i = 0; i < countof (stiff); ++i)
		if (strstr (lower, stiff[i])) return RAGDOLL_JOINT_STIFF;
	for (size_t i = 0; i < countof (balls); ++i)
		if (strstr (lower, balls[i])) return RAGDOLL_JOINT_BALL;
	return RAGDOLL_JOINT_UNKNOWN;
}

/* What each joint of a skeleton is. A joint called a shoulder is a collarbone, and stiff, if what hangs from it is an
 * arm of two bones or more: the models of the game have a "Shoulder" at the neck's side with an "UpperArm" out at its
 * end. One with a single bone below it is where that arm itself turns. */
static void SV_Ragdoll_JointKinds (const alias_skeleton_t *skeleton, byte *kinds)
{
	for (int j = 0; j < skeleton->numjoints; ++j)
		kinds[j] = SV_Ragdoll_JointKind (skeleton->names[j]);
	for (int j = 0; j < skeleton->numjoints; ++j)
	{
		char   lower[32];
		size_t length = 0;
		for (; skeleton->names[j][length] && length < sizeof (lower) - 1; ++length)
			lower[length] = (char)q_tolower ((unsigned char)skeleton->names[j][length]);
		lower[length] = 0;
		if (kinds[j] != RAGDOLL_JOINT_BALL || !strstr (lower, "shoulder")) continue;
		for (int child = j + 1; child < skeleton->numjoints; ++child)
		{
			if (skeleton->parents[child] != j || kinds[child] == RAGDOLL_JOINT_HINGE) continue;
			for (int below = child + 1; below < skeleton->numjoints; ++below)
				if (skeleton->parents[below] == child) kinds[j] = RAGDOLL_JOINT_STIFF;
		}
	}
}

/* The skeletal model an entity is drawn with, if it has one. */
static const alias_skeleton_t *SV_Ragdoll_Skeleton (const edict_t *ent, const aliashdr_t **header)
{
	const int index = (int)ent->v.modelindex;
	if (index <= 0 || index >= MAX_MODELS || !sv.models[index] || sv.models[index]->type != mod_alias) return NULL;
	/* The model a client draws the entity with. A server with no screen has
	 * no skins to choose a model by, and takes the skeletal one if there is one. */
	const aliashdr_t *hdr = (const aliashdr_t *)Mod_Extradata_CheckSkin (sv.models[index], (int)ent->v.skin);
	if (isDedicated && sv.models[index]->extradata[PV_MD5]) hdr = (const aliashdr_t *)sv.models[index]->extradata[PV_MD5];
	if (!hdr || (hdr->poseverttype != PV_MD5 && hdr->poseverttype != PV_MD5_8) || !hdr->skeleton) return NULL;
	if (hdr->skeleton->numjoints < 1 || hdr->skeleton->numjoints > RAGDOLL_MOST_JOINTS || hdr->skeleton->numposes < 1) return NULL;
	*header = hdr;
	return hdr->skeleton;
}

/* Makes a body of an entity as it stands, in the pose it is in. */
static sv_ragdoll_t *SV_Ragdoll_Start (edict_t *ent, qboolean automatic)
{
	const int entity = NUM_FOR_EDICT (ent);
	if (!SV_Ragdoll_Know ((uint32_t)entity + 1)) return NULL;
	sv_ragdoll.model_of[entity] = (int)ent->v.modelindex;
	sv_ragdoll.of_entity[entity] = SV_RAGDOLL_REFUSED;
	const aliashdr_t	   *hdr = NULL;
	const alias_skeleton_t *skeleton = SV_Ragdoll_Skeleton (ent, &hdr);
	const float				most = sv_ragdoll_max.value;
	if (!skeleton || !(most >= 1) || sv_ragdoll.count >= (uint32_t)(most < 65536 ? most : 65536)) return NULL;
	if (sv_ragdoll.count == sv_ragdoll.capacity)
	{
		const uint32_t capacity = sv_ragdoll.capacity ? sv_ragdoll.capacity * 2 : 64;
		void		  *grown = realloc (sv_ragdoll.bodies, (size_t)capacity * sizeof (*sv_ragdoll.bodies));
		if (!grown) return NULL;
		sv_ragdoll.bodies = grown;
		sv_ragdoll.capacity = capacity;
	}
	sv_ragdoll_t *body = calloc (1, sizeof (*body));
	if (!body) return NULL;
	int16_t parents[RAGDOLL_MOST_JOINTS];
	byte	kinds[RAGDOLL_MOST_JOINTS];
	for (int j = 0; j < skeleton->numjoints; ++j)
		parents[j] = skeleton->parents[j];
	SV_Ragdoll_JointKinds (skeleton, kinds);
	const ragdoll_skeleton_t described = {(uint32_t)skeleton->numjoints, parents, (const float (*)[12])skeleton->bind, skeleton->skinned, kinds};
	/* One joint, or two, is a thing and not a body: a head, a gib. */
	if (!Ragdoll_BuildRig (&body->rig, &described) || body->rig.particle_count < 4)
	{
		free (body);
		return NULL;
	}
	/* The pose it is in: its frame of the animation, turned as it is turned
	 * and put where it is. */
	int frame = (int)ent->v.frame;
	if (frame < 0 || frame >= hdr->numframes) frame = 0;
	int pose = hdr->frames[frame].firstpose;
	if (pose < 0 || pose >= skeleton->numposes) pose = 0;
	const float		   yaw = ent->v.angles[1] * (float)(M_PI / 180.0), c = cosf (yaw), s = sinf (yaw);
	const jointpose_t *in = skeleton->poses + (size_t)pose * skeleton->numjoints;
	for (int j = 0; j < skeleton->numjoints; ++j)
	{
		const float *m = in[j].mat;
		float		*out = body->pose[j].mat;
		for (int column = 0; column < 4; ++column)
		{
			out[column] = c * m[column] - s * m[4 + column];
			out[4 + column] = s * m[column] + c * m[4 + column];
			out[8 + column] = m[8 + column];
		}
		out[3] += ent->v.origin[0];
		out[7] += ent->v.origin[1];
		out[11] += ent->v.origin[2];
	}
	memcpy (body->pose_before, body->pose, sizeof (body->pose));
	body->radius = CLAMP (2.0f, body->rig.reach * 0.09f, 6.0f);
	body->world = sv_ragdoll_box3d.value > 0 ? SV_Box3D_World () : NULL;
	if (body->world)
	{
		body->b3 = PhysB3_AddRagdoll (body->world, &body->rig, kinds, (const float (*)[12])body->pose, ent->v.velocity, body->radius,
			PhysB3_RagdollWeight (body->rig.reach));
		if (!body->b3)
		{
			free (body);
			return NULL;
		}
		SV_Box3D_Hold (1);
	}
	else if (!Ragdoll_Start (&body->body, &body->rig, (const float (*)[12])body->pose, ent->v.velocity, body->radius))
	{
		free (body);
		return NULL;
	}
	for (int j = 0; j < RAGDOLL_MOST_JOINTS; ++j)
		body->on[j] = -1;
	body->entity = entity;
	body->modelindex = (int)ent->v.modelindex;
	body->automatic = automatic;
	sv_ragdoll.bodies[sv_ragdoll.count] = body;
	sv_ragdoll.of_entity[entity] = ++sv_ragdoll.count;
	++sv_ragdoll.started;
	/* From here the body moves the entity, and nothing else does. */
	VectorCopy (ent->v.mins, body->was_mins);
	VectorCopy (ent->v.maxs, body->was_maxs);
	body->was_movetype = ent->v.movetype;
	ent->v.movetype = MOVETYPE_NONE;
	ent->v.velocity[0] = ent->v.velocity[1] = ent->v.velocity[2] = 0;
	ent->v.avelocity[0] = ent->v.avelocity[1] = ent->v.avelocity[2] = 0;
	return body;
}

/* A kill throws the body away from whoever made it, the harder the more the
 * last blow did beyond killing, and the top of it hardest, so that it goes
 * over backwards. */
static void SV_Ragdoll_Kill (sv_ragdoll_t *body, const edict_t *ent)
{
	const float push = sv_ragdoll_push.value;
	if (!(push > 0) || !isfinite (push)) return;
	float away[3] = {0, 0, 0};
	if (ent->v.enemy > 0 && ent->v.enemy % qcvm->edict_size == 0 && ent->v.enemy / qcvm->edict_size < qcvm->num_edicts)
	{
		const edict_t *killer = PROG_TO_EDICT (ent->v.enemy);
		if (!killer->free)
		{
			away[0] = ent->v.origin[0] - killer->v.origin[0];
			away[1] = ent->v.origin[1] - killer->v.origin[1];
		}
	}
	float length = sqrtf (away[0] * away[0] + away[1] * away[1]);
	if (length < 1 && svs.maxclients >= 1 && svs.clients[0].active && svs.clients[0].edict)
	{
		/* Killed by the world, a trap or a fall, it goes away from whoever is there to see. */
		away[0] = ent->v.origin[0] - svs.clients[0].edict->v.origin[0];
		away[1] = ent->v.origin[1] - svs.clients[0].edict->v.origin[1];
		length = sqrtf (away[0] * away[0] + away[1] * away[1]);
	}
	if (length < 1) return;
	const float beyond = CLAMP (0.0f, -ent->v.health, 80.0f), speed = push + beyond * 8;
	const float velocity[3] = {away[0] / length * speed, away[1] / length * speed, speed * 0.35f};
	if (body->b3) PhysB3_ShoveRagdoll (body->world, body->b3, velocity, 1.0f);
	else Ragdoll_Shove (&body->body, velocity, 1.0f);
}

/* The entity goes about with its body: it is where the body's root is, and
 * its box is the body's. */
static void SV_Ragdoll_Carry (const sv_ragdoll_t *body, edict_t *ent)
{
	const float *root = body->body.particles[body->rig.particle_of[body->rig.root]].position;
	float		 mins[3] = {0, 0, 0}, maxs[3] = {0, 0, 0};
	for (uint32_t i = 0; i < body->body.body.particle_count; ++i)
		for (int axis = 0; axis < 3; ++axis)
		{
			const float offset = body->body.particles[i].position[axis] - root[axis];
			if (offset - body->radius < mins[axis]) mins[axis] = offset - body->radius;
			if (offset + body->radius > maxs[axis]) maxs[axis] = offset + body->radius;
		}
	VectorCopy (root, ent->v.origin);
	VectorCopy (mins, ent->v.mins);
	VectorCopy (maxs, ent->v.maxs);
	VectorSubtract (maxs, mins, ent->v.size);
	SV_LinkEdict (ent, false);
}

/* Which entities made of brushes have moved since the last tick, and how far. */
static void SV_Ragdoll_Movers (void)
{
	sv_ragdoll.mover_count = 0;
	for (int e = 1; e < qcvm->num_edicts; ++e)
	{
		const edict_t *ent = EDICT_NUM (e);
		if (ent->free || ent->v.solid != SOLID_BSP)
		{
			sv_ragdoll.mover_known[e] = 0;
			continue;
		}
		float *at = sv_ragdoll.mover_at[e];
		if (sv_ragdoll.mover_known[e] && !sv_ragdoll.movers_stale && sv_ragdoll.mover_count < SV_RAGDOLL_MOVERS)
		{
			const float moved[3] = {ent->v.origin[0] - at[0], ent->v.origin[1] - at[1], ent->v.origin[2] - at[2]};
			if ((moved[0] != 0 || moved[1] != 0 || moved[2] != 0) && isfinite (moved[0] + moved[1] + moved[2]))
			{
				sv_ragdoll.movers[sv_ragdoll.mover_count].entity = e;
				memcpy (sv_ragdoll.movers[sv_ragdoll.mover_count++].moved, moved, sizeof (moved));
			}
		}
		VectorCopy (ent->v.origin, at);
		sv_ragdoll.mover_known[e] = 1;
	}
	sv_ragdoll.movers_stale = false;
}

/* A body goes with what has moved under it or into it. A particle that lies
 * on a mover is carried as far as the mover went. So is one that lies on
 * nothing but the rest of the body, an arm across a chest, by as much of
 * the way as the mover has of what holds the body up: all of it for a body
 * wholly on a lift, none for one with only a hand on it. Left behind, such
 * a particle would pull the ones on the lift up off it, and in a few ticks
 * nothing would be on the lift at all. One the mover has come upon, from
 * below or from the side, is put back to the mover's face: it would have
 * been outside it had it gone along. And a body anywhere by a mover is
 * woken: what it leant on may be gone. */
static void SV_Ragdoll_Moved (sv_ragdoll_t *body, const edict_t *ent)
{
	for (uint32_t m = 0; m < sv_ragdoll.mover_count; ++m)
	{
		edict_t		*mover = EDICT_NUM (sv_ragdoll.movers[m].entity);
		const float *moved = sv_ragdoll.movers[m].moved;
		qboolean	 near = true;
		for (int axis = 0; axis < 3; ++axis)
		{
			const float room = fabsf (moved[axis]) + body->radius + 1;
			if (ent->v.absmax[axis] < mover->v.absmin[axis] - room || ent->v.absmin[axis] > mover->v.absmax[axis] + room) near = false;
		}
		if (!near) continue;
		Phys_Wake (&body->body.body);
		uint32_t on_it = 0, on_other = 0;
		for (uint32_t i = 0; i < body->body.body.particle_count; ++i)
			if (body->on[i] == sv_ragdoll.movers[m].entity) ++on_it;
			else if (body->on[i] >= 0)
				++on_other;
		const float share = on_it ? (float)on_it / (float)(on_it + on_other) : 0, with_it[3] = {moved[0] * share, moved[1] * share, moved[2] * share};
		for (uint32_t i = 0; i < body->body.body.particle_count; ++i)
		{
			const float *at = body->body.particles[i].position;
			if (body->on[i] == sv_ragdoll.movers[m].entity)
			{
				Phys_Carry (&body->body.body, i, moved);
				continue;
			}
			if (body->on[i] < 0 && on_it)
			{
				Phys_Carry (&body->body.body, i, with_it);
				continue;
			}
			vec3_t	here = {at[0], at[1], at[2]}, carried = {at[0] + moved[0], at[1] + moved[1], at[2] + moved[2]};
			trace_t trace = SV_ClipMoveToEntity (mover, carried, vec3_origin, vec3_origin, here, CONTENTMASK_ANYSOLID);
			if (trace.allsolid || trace.startsolid || !(trace.fraction < 1)) continue;
			const float out[3] = {trace.endpos[0] + trace.plane.normal[0] * 0.05f, trace.endpos[1] + trace.plane.normal[1] * 0.05f,
				trace.endpos[2] + trace.plane.normal[2] * 0.05f};
			Phys_Place (&body->body.body, i, out);
		}
	}
	/* What a body at rest lay on may have gone altogether: a wall that was
	 * blown away, a bridge that was taken. */
	if (!body->rides || !body->body.body.resting) return;
	for (uint32_t i = 0; i < body->body.body.particle_count; ++i)
	{
		if (body->on[i] <= 0) continue;
		if (body->on[i] < qcvm->num_edicts && !EDICT_NUM (body->on[i])->free && EDICT_NUM (body->on[i])->v.solid == SOLID_BSP) continue;
		body->on[i] = -1;
		Phys_Wake (&body->body.body);
	}
}

void SV_Ragdoll_Tick (double frametime)
{
	if (!qcvm || qcvm != &sv.qcvm || !sv.active || !(frametime > 0)) return;
	const double   start = Sys_DoubleTime ();
	ecs_component_t component;
	const qboolean  scripted = qcvm->ecs_world && SV_ECS_ScriptComponent (SV_RAGDOLL_COMPONENT, SV_RAGDOLL_LAYOUT, &component);
	if (!sv_ragdoll.count && !scripted && !(sv_ragdolls.value > 0)) return;
	if (!SV_Ragdoll_Know ((uint32_t)qcvm->num_edicts)) return;
	if (sv_ragdoll.count) SV_Ragdoll_Movers ();
	else
	{
		sv_ragdoll.mover_count = 0;
		sv_ragdoll.movers_stale = true;
	}
	/* What was known of an entity is forgotten when it is freed or is another thing. */
	for (int e = 1; e < qcvm->num_edicts; ++e)
	{
		if (sv_ragdoll.of_entity[e] == SV_RAGDOLL_UNKNOWN) continue;
		const edict_t *ent = EDICT_NUM (e);
		if (!ent->free && (int)ent->v.modelindex == sv_ragdoll.model_of[e]) continue;
		if (sv_ragdoll.of_entity[e] != SV_RAGDOLL_REFUSED) SV_Ragdoll_Remove (sv_ragdoll.of_entity[e] - 1, false);
		sv_ragdoll.of_entity[e] = SV_RAGDOLL_UNKNOWN;
	}
	/* A monster that has died is a body from the tick it died on. */
	if (sv_ragdolls.value > 0)
		for (int e = svs.maxclients + 1; e < qcvm->num_edicts; ++e)
		{
			if (sv_ragdoll.of_entity[e] != SV_RAGDOLL_UNKNOWN) continue;
			edict_t *ent = EDICT_NUM (e);
			if (ent->free || !((int)ent->v.flags & FL_MONSTER) || ent->v.health > 0 || !ent->v.modelindex) continue;
			sv_ragdoll_t *body = SV_Ragdoll_Start (ent, true);
			if (body) SV_Ragdoll_Kill (body, ent);
		}
	/* Entities game code has made ragdolls of. */
	if (scripted)
	{
		uint32_t slot, count, cursor = 0;
		size_t	 stride;
		for (uint8_t *run = ECS_NextComponentRun (qcvm->ecs_world, 0, (uint32_t)qcvm->num_edicts, component, &slot, &count, &stride); run;
			 run = ECS_NextComponentRun (qcvm->ecs_world, cursor, (uint32_t)qcvm->num_edicts, component, &slot, &count, &stride))
		{
			for (uint32_t i = 0; i < count; ++i, run += stride)
			{
				edict_t *ent = EDICT_NUM (slot + i);
				if (ent->free || slot + i >= sv_ragdoll.entities) continue;
				struct
				{
					float push[3], state;
				} fields;
				memcpy (&fields, run, sizeof (fields));
				uint32_t	  known = sv_ragdoll.of_entity[slot + i];
				sv_ragdoll_t *body = known == SV_RAGDOLL_UNKNOWN ? SV_Ragdoll_Start (ent, false) : known == SV_RAGDOLL_REFUSED ? NULL : sv_ragdoll.bodies[known - 1];
				if (body)
				{
					body->automatic = false;
					if ((fields.push[0] != 0 || fields.push[1] != 0 || fields.push[2] != 0) && isfinite (fields.push[0] + fields.push[1] + fields.push[2]))
					{
						if (body->b3) PhysB3_ShoveRagdoll (body->world, body->b3, fields.push, 0);
						else Ragdoll_Shove (&body->body, fields.push, 0);
					}
					const qboolean resting = body->b3 ? !PhysB3_RagdollAwake (body->world, body->b3) : body->body.body.resting;
					fields.state = resting ? SV_RAGDOLL_RESTING : SV_RAGDOLL_MOVING;
				}
				else
					fields.state = SV_RAGDOLL_NONE;
				fields.push[0] = fields.push[1] = fields.push[2] = 0;
				memcpy (run, &fields, sizeof (fields));
			}
			cursor = slot + count;
		}
	}
	/* A body game code asked for is over when its component is gone. */
	for (uint32_t i = sv_ragdoll.count; i-- > 0;)
	{
		const sv_ragdoll_t *body = sv_ragdoll.bodies[i];
		if (body->automatic) continue;
		if (!scripted || !(ECS_SlotMask (qcvm->ecs_world, (uint32_t)body->entity) & ECS_MASK (component))) SV_Ragdoll_Remove (i, true);
	}
	phys_settings_t settings;
	Phys_DefaultSettings (&settings);
	settings.gravity[2] = -sv_gravity.value;
	/* Whole steps enough for the tick, on a server that ticks slowly too:
	 * a body does not fall in slow motion there. A hitch is still let go. */
	const int steps = (int)ceil (frametime / settings.step) + 1;
	settings.most_steps = CLAMP (4, steps, 12);
	sv_ragdoll.moving = 0;
	for (uint32_t i = 0; i < sv_ragdoll.count; ++i)
	{
		sv_ragdoll_t *body = sv_ragdoll.bodies[i];
		edict_t		 *ent = EDICT_NUM (body->entity);
		/* What it was a tick ago is kept, for drawing it between the two. */
		if (body->pose_moved)
		{
			memcpy (body->pose_before, body->pose, sizeof (body->pose));
			body->pose_moved = false;
		}
		/* Box3D moves it, after everything else has moved: SV_Ragdoll_Box3DStepped. */
		if (body->b3)
		{
			PhysB3_RagdollSettle (body->world, body->b3);
			sv_ragdoll.moving += PhysB3_RagdollAwake (body->world, body->b3);
			continue;
		}
		if (sv_ragdoll.mover_count || body->rides) SV_Ragdoll_Moved (body, ent);
		if (body->body.body.resting) continue;
		++sv_ragdoll.moving;
		memset (body->floored, 0, sizeof (body->floored));
		if (Phys_Advance (&body->body.body, &settings, (float)frametime, SV_Ragdoll_Trace, body) > 0)
		{
			/* What a particle did not come down on this tick it is not on. */
			body->rides = false;
			for (uint32_t p = 0; p < body->body.body.particle_count; ++p)
			{
				if (!body->floored[p]) body->on[p] = -1;
				if (body->on[p] > 0) body->rides = true;
			}
		}
		for (uint32_t p = 0; p < body->body.body.particle_count; ++p)
		{
			const float *v = body->body.particles[p].velocity, speed = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
			if (speed > body->wildest) body->wildest = speed;
		}
		Ragdoll_Pose (&body->body, &body->rig, (float (*)[12])body->pose);
		body->pose_moved = true;
		SV_Ragdoll_Carry (body, ent);
	}
	sv_ragdoll.tick_ms = (Sys_DoubleTime () - start) * 1000.0;
	sv_ragdoll.total_ms += sv_ragdoll.tick_ms;
	++sv_ragdoll.ticks;
}

void SV_Ragdoll_Box3DStepped (void)
{
	const double start = Sys_DoubleTime ();
	for (uint32_t i = 0; i < sv_ragdoll.count; ++i)
	{
		sv_ragdoll_t *body = sv_ragdoll.bodies[i];
		if (!body->b3 || !PhysB3_RagdollAwake (body->world, body->b3)) continue;
		edict_t *ent = EDICT_NUM (body->entity);
		PhysB3_RagdollPose (body->world, body->b3, (float (*)[12])body->pose);
		body->pose_moved = true;
		body->wildest = q_max (body->wildest, PhysB3_RagdollFastest (body->world, body->b3));
		/* The entity goes with its body: where its root is, its box all of it. */
		float root[3], mins[3], maxs[3];
		PhysB3_RagdollBounds (body->world, body->b3, root, mins, maxs);
		VectorCopy (root, ent->v.origin);
		VectorSubtract (mins, root, ent->v.mins);
		VectorSubtract (maxs, root, ent->v.maxs);
		VectorSubtract (maxs, mins, ent->v.size);
		SV_LinkEdict (ent, false);
	}
	const double ms = (Sys_DoubleTime () - start) * 1000.0;
	sv_ragdoll.tick_ms += ms;
	sv_ragdoll.total_ms += ms;
}

void SV_Ragdoll_LoseBox3D (void)
{
	/* Each entity is stood where its body lay and made a body again, of
	 * particles, from its animation there. A dead monster's is made here, so
	 * that it is not thrown again as one that has just died; one given the
	 * component is made again by the next tick. */
	for (uint32_t i = sv_ragdoll.count; i-- > 0;)
	{
		const sv_ragdoll_t *body = sv_ragdoll.bodies[i];
		if (!body->b3) continue;
		const int	   entity = body->entity;
		const qboolean automatic = body->automatic;
		SV_Ragdoll_Remove (i, true);
		if (automatic && entity > 0 && entity < qcvm->num_edicts && !EDICT_NUM (entity)->free) SV_Ragdoll_Start (EDICT_NUM (entity), true);
	}
}

const jointpose_t *SV_Ragdoll_Pose (int entity, int *numjoints, const jointpose_t **before)
{
	if (!sv.active || entity < 1 || (uint32_t)entity >= sv_ragdoll.entities) return NULL;
	const uint32_t known = sv_ragdoll.of_entity[entity];
	if (known == SV_RAGDOLL_UNKNOWN || known == SV_RAGDOLL_REFUSED) return NULL;
	const sv_ragdoll_t *body = sv_ragdoll.bodies[known - 1];
	if (numjoints) *numjoints = (int)body->rig.joint_count;
	if (before) *before = body->pose_before;
	return body->pose;
}

static void SV_Ragdoll_Stats_Of (int entity, qboolean list);
static void SV_Ragdoll_Stats_f (void)
{
	if (!sv.active)
	{
		Con_Printf ("Ragdolls: no server is running\n");
		return;
	}
	Con_Printf ("Ragdolls: %u bodies, %u moving last tick, %u begun on this map; %.3f ms last tick, mean %.3f ms over %llu ticks\n", sv_ragdoll.count,
		sv_ragdoll.moving, sv_ragdoll.started, sv_ragdoll.tick_ms, sv_ragdoll.ticks ? sv_ragdoll.total_ms / (double)sv_ragdoll.ticks : 0,
		(unsigned long long)sv_ragdoll.ticks);
	if (Cmd_Argc () >= 2)
	{
		/* The console may have no VM, or the client's: entities are the server's. */
		qcvm_t *was = qcvm;
		PR_SwitchQCVM (NULL);
		PR_SwitchQCVM (&sv.qcvm);
		SV_Ragdoll_Stats_Of (atoi (Cmd_Argv (1)), Cmd_Argc () >= 3 && !q_strcasecmp (Cmd_Argv (2), "joints"));
		PR_SwitchQCVM (NULL);
		PR_SwitchQCVM (was);
	}
}

/* ragdoll_stats <entity> [joints]: one body, and where each of its joints is. */
static void SV_Ragdoll_Stats_Of (int entity, qboolean list)
{
	int				   joints = 0;
	const jointpose_t *pose = SV_Ragdoll_Pose (entity, &joints, NULL);
	if (!pose)
	{
		Con_Printf ("Ragdoll %d: none\n", entity);
		return;
	}
	sv_ragdoll_t			 *body = sv_ragdoll.bodies[sv_ragdoll.of_entity[entity] - 1];
	const aliashdr_t		 *header;
	const alias_skeleton_t *skeleton = SV_Ragdoll_Skeleton (EDICT_NUM (entity), &header);
	if (body->b3)
	{
		physb3_ragdoll_stats_t stats;
		float				   root[3], mins[3], maxs[3], stepped = 0;
		PhysB3_RagdollStats (body->world, body->b3, &stats);
		PhysB3_RagdollBounds (body->world, body->b3, root, mins, maxs);
		for (int j = 0; j < joints; ++j)
		{
			const float *now = pose[j].mat, *was = body->pose_before[j].mat;
			const float	 went[3] = {now[3] - was[3], now[7] - was[7], now[11] - was[11]};
			stepped = q_max (stepped, sqrtf (went[0] * went[0] + went[1] * went[1] + went[2] * went[2]));
		}
		/* And how far what it lies on went in that tick: anything that
		 * moved and whose box its box is on or in. */
		float carried = 0;
		for (uint32_t m = 0; m < sv_ragdoll.mover_count; ++m)
		{
			const edict_t *mover = EDICT_NUM (sv_ragdoll.movers[m].entity);
			qboolean	   by = true;
			for (int axis = 0; axis < 3; ++axis)
				if (maxs[axis] < mover->v.absmin[axis] - 1 || mins[axis] > mover->v.absmax[axis] + 1) by = false;
			const float *moved = sv_ragdoll.movers[m].moved;
			if (by) carried = q_max (carried, sqrtf (moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]));
		}
		Con_Printf ("Ragdoll %d: Box3D, %s, %d parts, %d hinges, %d other joints, %d pairs apart, %.1f kg, %d joints, root %.1f %.1f %.1f, middle %.1f %.1f %.1f, "
					"from %.1f %.1f %.1f to %.1f %.1f %.1f, worst joint %.2f apart and %.1f degrees past its limit (%s), fastest since last asked %.0f, "
					"went %.2f in the last tick and what it lies on %.2f\n",
			entity, PhysB3_RagdollAwake (body->world, body->b3) ? "moving" : "resting", stats.bodies, stats.hinges, stats.balls, stats.apart, stats.mass, joints,
			root[0], root[1], root[2], (mins[0] + maxs[0]) * 0.5f, (mins[1] + maxs[1]) * 0.5f, (mins[2] + maxs[2]) * 0.5f, mins[0], mins[1], mins[2], maxs[0],
			maxs[1], maxs[2], stats.worst_gap, stats.worst_limit, skeleton && stats.worst_joint >= 0 && stats.worst_joint < skeleton->numjoints ? skeleton->names[stats.worst_joint] : "none",
				body->wildest, stepped, carried);
		body->wildest = 0;
	}
	else
	{
		float middle[3], radius;
		Ragdoll_Bounds (&body->body, middle, &radius);
		/* How far the joint that went furthest went in the last tick:
		 * what is drawn between two ticks is drawn that far apart. */
		float stepped = 0;
		for (int j = 0; j < joints; ++j)
		{
			const float *now = pose[j].mat, *was = body->pose_before[j].mat;
			const float	 went[3] = {now[3] - was[3], now[7] - was[7], now[11] - was[11]};
			stepped = q_max (stepped, sqrtf (went[0] * went[0] + went[1] * went[1] + went[2] * went[2]));
		}
		/* And how far what it lies on went in that tick: a body riding
		 * a lift goes as far as the lift, tick by tick. */
		float carried = 0;
		for (uint32_t m = 0; m < sv_ragdoll.mover_count; ++m)
			for (uint32_t p = 0; p < body->body.body.particle_count; ++p)
				if (body->on[p] == sv_ragdoll.movers[m].entity)
				{
					const float *moved = sv_ragdoll.movers[m].moved;
					carried = q_max (carried, sqrtf (moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]));
					break;
				}
		Con_Printf (
			"Ragdoll %d: %s, %u particles, %u links, %u hinges, %d joints, middle %.1f %.1f %.1f, reach %.1f, worst link %.2f, worst hinge %.2f, fastest since last asked %.0f, went %.2f in the last tick and what it lies on %.2f; %u twist limits, its chest turned %.0f degrees on its hips\n",
			entity,
			body->body.body.resting ? "resting" : "moving", body->body.body.particle_count, body->body.body.link_count, body->body.body.hinge_count, joints,
			middle[0], middle[1], middle[2], radius, Phys_WorstLink (&body->body.body), Phys_WorstHinge (&body->body.body), body->wildest, stepped, carried,
			body->body.body.twist_count, body->body.body.twist_count ? fabsf (Phys_TwistAngle (&body->body.body, 0)) * (float)(180.0 / M_PI) : 0.0f);
		body->wildest = 0;
	}
	if (list)
	{
		for (int j = 0; j < joints; ++j)
			Con_Printf ("  joint %d %s: %.1f %.1f %.1f\n", j, skeleton && j < skeleton->numjoints ? skeleton->names[j] : "?", pose[j].mat[3], pose[j].mat[7],
				pose[j].mat[11]);
	}
}

void SV_Ragdoll_Init (void)
{
	Cvar_RegisterVariable (&sv_ragdolls);
	Cvar_RegisterVariable (&sv_ragdoll_max);
	Cvar_RegisterVariable (&sv_ragdoll_push);
	Cvar_RegisterVariable (&sv_ragdoll_box3d);
	Cmd_AddCommand ("ragdoll_stats", SV_Ragdoll_Stats_f);
}
