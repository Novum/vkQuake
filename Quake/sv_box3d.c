/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Loose things moved by Box3D on the server. See sv_box3d.h and
 * docs/physics.md. */
#include "quakedef.h"
#include "sv_box3d.h"
#include "world_cutout.h"
#include "phys_box3d.h"
#include "phys_box3d_torque.h"
#include "sv_stance.h"
#include "sv_ragdoll.h"
#include "sv_grab.h"
#include "sv_node_loader.h"
#include "node_components.h"

extern cvar_t sv_gravity, sv_maxspeed;

/* Whether a map's prop_movable is moved by Box3D. 0 gives them back to
 * Quake's toss: boxes that slide upright when walked into. */
cvar_t sv_box3d = {"sv_box3d", "1", CVAR_ARCHIVE};
/* How heavy a prop is for its size, in kilograms a cubic metre: a cube of 32
 * units is a cubic metre. */
cvar_t sv_box3d_density = {"sv_box3d_density", "150", CVAR_ARCHIVE};
/* The heaviest a prop may be and still be pushed at half a player's pace, in
 * kilograms. A heavier one goes slower, in proportion. */
cvar_t sv_box3d_push = {"sv_box3d_push", "150", CVAR_ARCHIVE};

/* What an entity is to Box3D. */
enum
{
	SV_B3_NONE,
	SV_B3_LOOSE, /* a prop: Box3D moves it */
	SV_B3_MOVER, /* a door, a lift, a wall: Box3D is told where it is */
	SV_B3_BOX,	 /* a player or a monster: the same, as the box it is */
	SV_B3_GONE,	 /* a prop that fell out of the world: left where it is */
};

typedef struct
{
	physb3_body_t body;
	byte		  kind;
	int			  modelindex; /* what it was made of: another, and it is made again */
	vec3_t		  mins, maxs; /* a box's size when it was made */
} sv_box3d_entity_t;

/* A mover or a box that goes further than this in one tick has been put
 * there, and does not go through what is between. */
#define SV_B3_TELEPORT 128.0f

/* Box3D's step is a fixed length of time, and a long one breaks it: a
 * ragdoll's joints go past their limits and a crate is left behind a lift.
 * A tick much longer than those before it is a hitch, and is stepped in
 * slices, at most this many and no shorter than this. One about as long as
 * they are is one step, however slowly the server runs. */
#define SV_B3_STEP		 0.03f /* the shortest slice, in seconds */
#define SV_B3_HITCH		 1.5f  /* how much longer than usual a frame is a hitch */
#define SV_B3_STEPS_MOST  8

static struct
{
	physb3_t		  *world;
	physb3_body_t	   map;
	int				   map_shapes;
	double			   map_ms;
	sv_box3d_entity_t *of; /* by entity number */
	int				   room;
	int				   loose;
	int				   held; /* bodies others keep in it: ragdolls */
	int				   game_props; /* -1 not yet asked: whether the game's own code has prop_movable */
	float			   gravity;
	float			   usual; /* how long a tick has been lately: what a hitch is longer than */
	uint64_t		   ticks;
	double			   tick_ms, total_ms;
} sv_b3 = {.map = -1, .game_props = -1};

/* How far angle a is from angle b, in degrees, the short way round. */
static float SV_Box3D_AngleDelta (float a, float b)
{
	float d = fmodf (a - b, 360.0f);
	if (d > 180) d -= 360;
	else if (d < -180) d += 360;
	return d;
}

static void SV_Box3D_Forget (int e)
{
	sv_box3d_entity_t *of = &sv_b3.of[e];
	if (of->kind == SV_B3_LOOSE || of->kind == SV_B3_GONE) --sv_b3.loose;
	PhysB3_Remove (sv_b3.world, of->body);
	memset (of, 0, sizeof (*of));
	of->body = -1;
}

void SV_Box3D_Reset (void)
{
	PhysB3_Free (sv_b3.world);
	free (sv_b3.of);
	memset (&sv_b3, 0, sizeof (sv_b3));
	sv_b3.map = -1;
	sv_b3.game_props = -1;
}

static qboolean SV_Box3D_Know (int count)
{
	if (count <= sv_b3.room) return true;
	const int		   room = q_max (count, sv_b3.room * 2);
	sv_box3d_entity_t *grown = (sv_box3d_entity_t *)realloc (sv_b3.of, (size_t)room * sizeof (*grown));
	if (!grown) return false;
	for (int e = sv_b3.room; e < room; ++e)
	{
		memset (&grown[e], 0, sizeof (grown[e]));
		grown[e].body = -1;
	}
	sv_b3.of = grown;
	sv_b3.room = room;
	return true;
}

/* Brushes of the map's own: a door, a lift, a prop_movable. */
static qmodel_t *SV_Box3D_BrushModel (const edict_t *ent)
{
	if (!ent->v.modelindex) return NULL;
	qmodel_t *model = qcvm->GetModel ((int)ent->v.modelindex);
	return model && model->type == mod_brush && model->name[0] == '*' ? model : NULL;
}

/* Brushes of the map's or of a model of their own, maps/b_explob.bsp: what
 * the hull of a SOLID_BSP entity is cut from. */
static qmodel_t *SV_Box3D_Brushes (const edict_t *ent)
{
	if (!ent->v.modelindex) return NULL;
	qmodel_t *model = qcvm->GetModel ((int)ent->v.modelindex);
	return model && model->type == mod_brush ? model : NULL;
}

/* A map's prop_movable, the engine's own and not the game's. One a node's
 * Geometry has claimed moves with that node instead (sv_node_loader.c). */
static qboolean SV_Box3D_IsProp (const edict_t *ent)
{
	if (SV_NodeLoader_Drives (ent)) return false;
	if (ent->free || ent->v.solid == SOLID_NOT || ent->v.solid == SOLID_TRIGGER) return false;
	if (ent->v.movetype != MOVETYPE_TOSS && ent->v.movetype != MOVETYPE_NONE) return false;
	if (!SV_Box3D_BrushModel (ent) || strcmp (PR_GetString (ent->v.classname), "prop_movable")) return false;
	if (sv_b3.game_props < 0) sv_b3.game_props = ED_FindFunction ("spawnfunc_prop_movable") || ED_FindFunction ("prop_movable");
	return !sv_b3.game_props;
}

/* The pieces of a brush model, as much of them as is near the model. */
static physb3_body_t SV_Box3D_AddModel (qmodel_t *model, physb3_kind_t kind, const vec3_t origin, const vec3_t angles, float density, int *shapes)
{
	struct boxw_s *pieces = SV_BoxWorldFor (model);
	if (!pieces) return -1;
	vec3_t mins, maxs;
	for (int k = 0; k < 3; ++k)
	{
		mins[k] = model->mins[k] - 32;
		maxs[k] = model->maxs[k] + 32;
	}
	/* A fence's holes are holes to what Box3D moves too. */
	physb3_holes_t holes;
	return PhysB3_AddModelWithHoles (sv_b3.world, kind, pieces, SV_CutoutHoles (model, pieces, &holes), mins, maxs, origin, angles, density, shapes);
}

static qboolean SV_Box3D_Start (void)
{
	if (sv_b3.world) return true;
	const double began = Sys_DoubleTime ();
	sv_b3.gravity = sv_gravity.value;
	sv_b3.world = PhysB3_Create (sv_b3.gravity);
	if (!sv_b3.world) return false;
	const vec3_t zero = {0, 0, 0};
	sv_b3.map = SV_Box3D_AddModel (qcvm->worldmodel, PHYSB3_STILL, zero, zero, 0, &sv_b3.map_shapes);
	sv_b3.map_ms = (Sys_DoubleTime () - began) * 1000.0;
	Con_DPrintf ("Box3D: %s is %d shapes, made in %.1f ms\n", qcvm->worldmodel->name, sv_b3.map_shapes, sv_b3.map_ms);
	return true;
}

/* A prop given to Box3D: it goes where its body goes. */
static void SV_Box3D_Take (int e, edict_t *ent)
{
	qmodel_t *model = SV_Box3D_BrushModel (ent);
	int		  shapes = 0;
	const physb3_body_t body = SV_Box3D_AddModel (model, PHYSB3_LOOSE, ent->v.origin, ent->v.angles, sv_box3d_density.value, &shapes);
	if (body < 0)
	{
		Con_DPrintf ("Box3D: no body could be made of %s\n", model->name);
		return;
	}
	PhysB3_Put (sv_b3.world, body, ent->v.origin, ent->v.angles, ent->v.velocity);
	sv_box3d_entity_t *of = &sv_b3.of[e];
	of->body = body;
	of->kind = SV_B3_LOOSE;
	of->modelindex = (int)ent->v.modelindex;
	++sv_b3.loose;
	/* Quake's toss and pushers leave it alone now. */
	ent->v.movetype = MOVETYPE_NONE;
}

/* A prop given back to Quake's toss, upright where it lies. */
static void SV_Box3D_GiveBack (int e, edict_t *ent)
{
	SV_Box3D_Forget (e);
	if (ent->free) return;
	qmodel_t *model = SV_Box3D_BrushModel (ent);
	ent->v.movetype = MOVETYPE_TOSS;
	VectorCopy (vec3_origin, ent->v.angles);
	VectorCopy (vec3_origin, ent->v.avelocity);
	if (model)
	{
		VectorCopy (model->mins, ent->v.mins);
		VectorCopy (model->maxs, ent->v.maxs);
	}
	SV_LinkEdict (ent, false);
}

/* Whether an entity is a mover to Box3D: drawn of brushes and solid.
 * A brush a node drives is moved by the node, not as a mover of its own,
 * or the door would be stuck against its own shape. */
static qboolean SV_Box3D_IsMover (const edict_t *ent)
{
	if (SV_NodeLoader_Drives (ent)) return false;
	return !ent->free && ent->v.solid == SOLID_BSP && SV_Box3D_Brushes (ent);
}

/* Whether it is a box: a player, a monster, or a thing that stands still.
 * A player flying through walls is nothing to what Box3D moves either, and
 * nor is a ragdoll's entity: its body is. */
static qboolean SV_Box3D_IsBox (const edict_t *ent)
{
	if (ent->free || ent->v.movetype == MOVETYPE_NOCLIP || SV_Ragdoll_Pose (NUM_FOR_EDICT ((edict_t *)ent), NULL, NULL)) return false;
	if (ent->v.solid == SOLID_SLIDEBOX) return true;
	return ent->v.solid == SOLID_BBOX && ent->v.movetype == MOVETYPE_NONE && !SV_Box3D_BrushModel (ent);
}

static void SV_Box3D_Release (void)
{
	/* The ragdolls in it go first: they are another's. */
	SV_Ragdoll_LoseBox3D ();
	for (int e = 1; e < sv_b3.room && e < qcvm->num_edicts; ++e)
		if (sv_b3.of[e].kind == SV_B3_LOOSE || sv_b3.of[e].kind == SV_B3_GONE) SV_Box3D_GiveBack (e, EDICT_NUM (e));
	SV_Box3D_Reset ();
}

/* Tells Box3D where a mover or a box is now. */
static void SV_Box3D_Follow (int e, edict_t *ent, double frametime)
{
	sv_box3d_entity_t *of = &sv_b3.of[e];
	vec3_t			   at, angles;
	PhysB3_Place (sv_b3.world, of->body, at, angles, NULL);
	const float *turn = of->kind == SV_B3_BOX ? vec3_origin : ent->v.angles;
	vec3_t		 way;
	VectorSubtract (ent->v.origin, at, way);
	if (VectorLength (way) > SV_B3_TELEPORT) PhysB3_Put (sv_b3.world, of->body, ent->v.origin, turn, NULL);
	else PhysB3_MoveTo (sv_b3.world, of->body, ent->v.origin, turn, (float)frametime);
}

void SV_Box3D_Tick (double frametime)
{
	if (!qcvm || qcvm != &sv.qcvm || !sv.active || !qcvm->worldmodel || !(frametime > 0)) return;
	if (!(sv_box3d.value > 0))
	{
		if (sv_b3.world) SV_Box3D_Release ();
		return;
	}
	if (!SV_Box3D_Know (qcvm->num_edicts)) return;
	const double began = Sys_DoubleTime ();
	/* What has been freed, or is another thing now, is forgotten. */
	for (int e = 1; e < qcvm->num_edicts; ++e)
	{
		sv_box3d_entity_t *of = &sv_b3.of[e];
		if (of->kind == SV_B3_NONE) continue;
		edict_t *ent = EDICT_NUM (e);
		if (ent->free || (int)ent->v.modelindex != of->modelindex) SV_Box3D_Forget (e);
		else if (of->kind == SV_B3_MOVER && !SV_Box3D_IsMover (ent)) SV_Box3D_Forget (e);
		else if (of->kind == SV_B3_BOX && (!SV_Box3D_IsBox (ent) || !VectorCompare (ent->v.mins, of->mins) || !VectorCompare (ent->v.maxs, of->maxs)))
			SV_Box3D_Forget (e);
		else if (of->kind == SV_B3_LOOSE && ent->v.movetype != MOVETYPE_NONE)
			SV_Box3D_GiveBack (e, ent); /* game code has moved it some other way */
	}
	/* Props. Until there is one nothing else is made. */
	for (int e = svs.maxclients + 1; e < qcvm->num_edicts; ++e)
	{
		edict_t *ent = EDICT_NUM (e);
		if (sv_b3.of[e].kind != SV_B3_NONE || !SV_Box3D_IsProp (ent)) continue;
		if (!SV_Box3D_Start ()) return;
		SV_Box3D_Take (e, ent);
	}
	/* Bodies the map's node document asked for (sv_node_loader.c). */
	SV_NodeLoader_Bind ();
	if (!sv_b3.loose && !sv_b3.held) return;
	/* The time this tick moves Box3D by: what a mover is told to cover, and
	 * what is stepped, a slice at a time. */
	const float seconds = (float)q_min (frametime, 0.1);
	const float usual = sv_b3.usual > 0 ? sv_b3.usual : seconds;
	const float slice = q_max (usual * SV_B3_HITCH, SV_B3_STEP);
	const int	steps = CLAMP (1, (int)ceilf (seconds / slice), SV_B3_STEPS_MOST);
	sv_b3.usual = usual + (seconds - usual) * 0.05f;
	/* What pushes them and what they are stopped by. */
	for (int e = 1; e < qcvm->num_edicts; ++e)
	{
		sv_box3d_entity_t *of = &sv_b3.of[e];
		edict_t			  *ent = EDICT_NUM (e);
		if (of->kind == SV_B3_NONE)
		{
			if (SV_Box3D_IsMover (ent))
			{
				of->body = SV_Box3D_AddModel (SV_Box3D_Brushes (ent), PHYSB3_MOVER, ent->v.origin, ent->v.angles, 0, NULL);
				of->kind = of->body >= 0 ? SV_B3_MOVER : SV_B3_NONE;
			}
			else if (SV_Box3D_IsBox (ent))
			{
				of->body = PhysB3_AddBox (sv_b3.world, ent->v.mins, ent->v.maxs, ent->v.origin, false);
				of->kind = of->body >= 0 ? SV_B3_BOX : SV_B3_NONE;
				VectorCopy (ent->v.mins, of->mins);
				VectorCopy (ent->v.maxs, of->maxs);
			}
			of->modelindex = (int)ent->v.modelindex;
			if (of->kind == SV_B3_NONE) of->body = -1;
		}
		else if (of->kind == SV_B3_MOVER || of->kind == SV_B3_BOX)
			SV_Box3D_Follow (e, ent, seconds);
	}
	if (sv_gravity.value != sv_b3.gravity)
	{
		sv_b3.gravity = sv_gravity.value;
		PhysB3_SetGravity (sv_b3.world, sv_b3.gravity);
	}
	/* Grab hook bound to the use key (button1). The look moved since the
	 * last tick, in degrees, is what moves what is held: x to the right, y
	 * down, as Quake's pitch goes. */
	if (svs.maxclients > 0)
	{
		static vec3_t last_look;
		static qboolean looked;
		client_t *cl = &svs.clients[0];
		edict_t *player = cl->edict;
		qboolean use_held = cl->active && player && !player->free && player->v.button1;
		if (use_held)
		{
			vec2_t mouse = {0, 0};
			if (looked)
			{
				mouse[0] = -SV_Box3D_AngleDelta (player->v.v_angle[YAW], last_look[YAW]);
				mouse[1] = SV_Box3D_AngleDelta (player->v.v_angle[PITCH], last_look[PITCH]);
			}
			VectorCopy (player->v.v_angle, last_look);
			looked = true;
			vec3_t eye;
			VectorAdd (player->v.origin, player->v.view_ofs, eye);
			SV_Grab_Update (&cl->cmd, eye, player->v.v_angle, mouse, seconds);
			SV_Grab_Apply (sv_b3.world);
		}
		else
		{
			looked = false;
			SV_Grab_Clear ();
		}
	}
	for (int i = 0; i < steps; ++i)
		PhysB3_Step (sv_b3.world, seconds / (float)steps);
	/* The props go where their bodies are. */
	const float lowest = qcvm->worldmodel->mins[2] - 1024;
	for (int e = svs.maxclients + 1; e < qcvm->num_edicts; ++e)
	{
		sv_box3d_entity_t *of = &sv_b3.of[e];
		if (of->kind != SV_B3_LOOSE) continue;
		edict_t *ent = EDICT_NUM (e);
		vec3_t	 mins, maxs;
		PhysB3_Place (sv_b3.world, of->body, ent->v.origin, ent->v.angles, ent->v.velocity);
		PhysB3_Bounds (sv_b3.world, of->body, mins, maxs);
		VectorSubtract (mins, ent->v.origin, ent->v.mins);
		VectorSubtract (maxs, ent->v.origin, ent->v.maxs);
		VectorSubtract (maxs, mins, ent->v.size);
		if (maxs[2] < lowest)
		{
			/* Out of the world, through a gap: it falls no further. */
			PhysB3_Enable (sv_b3.world, of->body, false);
			VectorCopy (vec3_origin, ent->v.velocity);
			of->kind = SV_B3_GONE;
		}
		SV_LinkEdict (ent, false);
	}
	/* Brushes a node's Geometry named go where that node has just gone. */
	SV_NodeLoader_DriveBrushes ();
	const double ms = (Sys_DoubleTime () - began) * 1000.0;
	if (sv_b3.held) SV_Ragdoll_Box3DStepped ();
	sv_b3.tick_ms = ms;
	sv_b3.total_ms += ms;
	++sv_b3.ticks;
}

void SV_Box3D_Adopt (edict_t *ent, physb3_body_t body)
{
	if (!sv_b3.world || !ent || ent->free || body < 0) return;
	const int e = NUM_FOR_EDICT (ent);
	if (!SV_Box3D_Know (e + 1)) return;
	sv_box3d_entity_t *of = &sv_b3.of[e];
	if (of->kind != SV_B3_NONE) SV_Box3D_Forget (e);
	of->body = body;
	of->kind = SV_B3_LOOSE;
	of->modelindex = (int)ent->v.modelindex;
	++sv_b3.loose;
	/* As with a prop: Quake's toss and pushers leave it alone now. */
	ent->v.movetype = MOVETYPE_NONE;
}

physb3_body_t SV_Box3D_BodyOf (const edict_t *ent)
{
	if (!sv_b3.world || !ent || ent->free || qcvm != &sv.qcvm) return -1;
	const int e = NUM_FOR_EDICT ((edict_t *)ent);
	if (e >= sv_b3.room || sv_b3.of[e].kind != SV_B3_LOOSE) return -1;
	return sv_b3.of[e].body;
}

struct physb3_s *SV_Box3D_World (void)
{
	if (!qcvm || qcvm != &sv.qcvm || !sv.active || !qcvm->worldmodel || !(sv_box3d.value > 0)) return NULL;
	return SV_Box3D_Start () ? sv_b3.world : NULL;
}

void SV_Box3D_Hold (int bodies)
{
	sv_b3.held = q_max (0, sv_b3.held + bodies);
}

qboolean SV_Box3D_Clip (edict_t *ent, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, trace_t *trace)
{
	if (!sv_b3.world || qcvm != &sv.qcvm) return false;
	const int e = NUM_FOR_EDICT (ent);
	if (e >= sv_b3.room || (sv_b3.of[e].kind != SV_B3_LOOSE && sv_b3.of[e].kind != SV_B3_GONE)) return false;
	boxw_trace_t t;
	PhysB3_Sweep (sv_b3.world, sv_b3.of[e].body, start, end, mins, maxs, &t);
	memset (trace, 0, sizeof (*trace));
	trace->fraction = t.fraction;
	trace->inopen = true;
	for (int k = 0; k < 3; ++k)
		trace->endpos[k] = start[k] + (end[k] - start[k]) * t.fraction;
	if (t.fraction < 1)
	{
		VectorCopy (t.normal, trace->plane.normal);
		trace->plane.dist = t.dist;
		trace->contents = CONTENTS_SOLID;
		trace->ent = ent;
	}
	return true;
}

/* Which way the player means to go, and how fast. The keys, not the velocity:
 * walked into something that stops them, they are going hardly at all. */
static qboolean SV_Box3D_Wish (edict_t *pusher, edict_t *thing, vec3_t way, float *speed)
{
	const int n = NUM_FOR_EDICT (pusher);
	if (n < 1 || n > svs.maxclients) return false;
	client_t *client = &svs.clients[n - 1];
	vec3_t	  forward, right, up;
	AngleVectors (pusher->v.angles, forward, right, up);
	for (int k = 0; k < 2; ++k)
		way[k] = forward[k] * client->cmd.forwardmove + right[k] * client->cmd.sidemove;
	way[2] = 0;
	*speed = VectorNormalize (way);
	const float pace = SV_Stance_MaxSpeed (client);
	*speed = q_min (*speed, sv_maxspeed.value);
	if (pace > 0) *speed = q_min (*speed, pace);
	if (*speed <= 1) return false;
	/* Only into it: from the player's middle toward the thing's. */
	const vec3_t towards = {(thing->v.absmin[0] + thing->v.absmax[0]) * 0.5f - pusher->v.origin[0], (thing->v.absmin[1] + thing->v.absmax[1]) * 0.5f - pusher->v.origin[1], 0};
	return DotProduct (way, towards) > 0;
}

/* One shove of a body a player has walked into, at most once a tick. `at` is
 * the contact, or NULL to push in front of the player. The point is kept no
 * higher than the player's middle or the thing's, so a crate slides instead
 * of tipping. */
static void SV_Box3D_Shove (edict_t *pusher, edict_t *thing, edict_t *body_ent, physb3_body_t body, const vec3_t at)
{
	vec3_t way;
	float  speed;
	if (!SV_Box3D_Wish (pusher, thing, way, &speed)) return;
	const float mass = PhysB3_Mass (sv_b3.world, body);
	if (!(mass > 0)) return;
	/* Once a tick for this player and this body: a walk traces it several times. */
	static struct
	{
		int	   player, body;
		double time;
	} walked[8];
	static int walked_n;
	const int  player = NUM_FOR_EDICT (pusher);
	const int  which = NUM_FOR_EDICT (body_ent);
	if (walked_n && walked[0].time != qcvm->time) walked_n = 0;
	for (int i = 0; i < walked_n; ++i)
		if (walked[i].player == player && walked[i].body == which) return;
	if (walked_n < (int)(sizeof (walked) / sizeof (walked[0])))
	{
		walked[walked_n].player = player;
		walked[walked_n].body = which;
		walked[walked_n].time = qcvm->time;
		++walked_n;
	}
	/* As fast as half the pusher's pace, a heavy thing slower. */
	float want = q_min (speed * 0.5f, 200.0f);
	if (sv_box3d_push.value > 0 && mass > sv_box3d_push.value) want *= sv_box3d_push.value / mass;
	vec3_t point;
	if (at) VectorCopy (at, point);
	else VectorMA (pusher->v.origin, pusher->v.maxs[0] + 1, way, point);
	point[2] = q_max (thing->v.absmin[2] + 1, q_min (pusher->v.origin[2], (thing->v.absmin[2] + thing->v.absmax[2]) * 0.5f));
	vec3_t going;
	PhysB3_PointVelocity (sv_b3.world, body, point, going);
	const float now = DotProduct (going, way);
	if (now >= want) return;
	vec3_t impulse;
	VectorScale (way, mass * (want - now), impulse);
	PhysB3_Push (sv_b3.world, body, point, impulse);
}

void SV_Box3D_Touch (edict_t *pusher, edict_t *thing)
{
	if (!sv_b3.world || qcvm != &sv.qcvm || pusher->v.movetype != MOVETYPE_WALK) return;
	const int e = NUM_FOR_EDICT (thing);
	if (e >= sv_b3.room || sv_b3.of[e].kind != SV_B3_LOOSE) return;
	/* Standing on it is not pushing it. */
	if (pusher->v.absmin[2] >= thing->v.absmax[2] - 1) return;
	SV_Box3D_Shove (pusher, thing, thing, sv_b3.of[e].body, NULL);
}

/* True when a push whose sign is positive toward the upper limit cannot move
 * a joint that is `below` from its lower limit and `above` from its upper.
 * `eps` is how close "at the limit" is. A push inside `dead` has no lever. */
static qboolean SV_Box3D_LimitHolds (float below, float above, float sign, float eps, float dead)
{
	const qboolean at_lower = below <= eps, at_upper = above <= eps;
	if (!at_lower && !at_upper) return false;
	if (at_lower && at_upper) return true;
	if (at_upper && sign >= -dead) return true;
	if (at_lower && sign <= dead) return true;
	return false;
}

/* When At Limits: stop the player only if this walk would drive the hinge or
 * slider further into a stop. A push that swings or slides it off the stop
 * does not. No limits at all is the same as Off. */
static qboolean SV_Box3D_LimitBlocks (edict_t *node, edict_t *walker, edict_t *thing, const vec3_t at)
{
	const physb3_body_t body = SV_Box3D_BodyOf (node);
	float				below, above;
	if (body < 0 || !PhysB3_JointRoom (sv_b3.world, body, &below, &above)) return false;
	editor_joint_type_t type;
	vec3_t				pivot, axis;
	if (!SV_NodeLoader_Joint (node, &type, pivot, axis)) return true;
	const qboolean slides = type == EDITOR_JOINT_PRISMATIC;
	const float	   eps = slides ? 2.0f : 3.0f * 3.14159265f / 180.0f;
	vec3_t		   way;
	float		   speed, sign;
	if (!walker || !SV_Box3D_Wish (walker, thing, way, &speed)) return SV_Box3D_LimitHolds (below, above, 0, eps, 0);
	(void)speed;
	if (slides) sign = DotProduct (way, axis);
	else
	{
		vec3_t r, tangent, point;
		if (at) VectorCopy (at, point);
		else VectorCopy (walker->v.origin, point);
		VectorSubtract (point, pivot, r);
		CrossProduct (axis, r, tangent);
		sign = DotProduct (tangent, way);
	}
	return SV_Box3D_LimitHolds (below, above, sign, eps, slides ? 0.25f : 8.0f);
}

qboolean SV_Box3D_Yields (const edict_t *hit, edict_t *walker, const vec3_t at)
{
	if (!hit || hit->free || !qcvm || qcvm != &sv.qcvm || hit == qcvm->edicts) return false;
	/* A brush a node drives is that node. Either one's Stop Player holds.
	 * A fixed joint never yields: its mode is Always. */
	edict_t	  *node = SV_NodeLoader_Drives (hit) ? SV_NodeLoader_Driver (hit) : (edict_t *)hit;
	int		   mode = NODE_STOP_OFF;
	if (node && SV_NodeLoader_StopMode (node, &mode))
	{
		if (mode == NODE_STOP_ALWAYS || hit->stop_player) return false;
		if (mode == NODE_STOP_LIMITS && SV_Box3D_LimitBlocks (node, walker, (edict_t *)hit, at)) return false;
		return true;
	}
	/* A loose prop that is not a node. Off unless its entity says otherwise. */
	return SV_Box3D_BodyOf (hit) >= 0 && !hit->stop_player;
}

void SV_Box3D_WalkInto (edict_t *player, edict_t *thing, const vec3_t at)
{
	if (!sv_b3.world || qcvm != &sv.qcvm || !player || player->v.movetype != MOVETYPE_WALK || !thing || thing->free) return;
	edict_t *body_ent = thing;
	if (SV_NodeLoader_Drives (thing))
	{
		body_ent = SV_NodeLoader_Driver (thing);
		if (!body_ent) return;
	}
	editor_joint_type_t type;
	vec3_t				pivot, axis;
	if (SV_NodeLoader_Joint (body_ent, &type, pivot, axis) && type == EDITOR_JOINT_FIXED) return;
	const physb3_body_t body = SV_Box3D_BodyOf (body_ent);
	if (body < 0) return;
	SV_Box3D_Shove (player, thing, body_ent, body, at);
}

void SV_Box3D_Shot (edict_t *hit, const vec3_t from, const vec3_t at, float impulse)
{
	if (!sv_b3.world || qcvm != &sv.qcvm || !hit || hit->free || !from || !at || !(impulse > 0)) return;
	/* The brush is the shape the shot hit. The body that moves is the node's. */
	edict_t *body_ent = hit;
	if (SV_NodeLoader_Drives (hit))
	{
		body_ent = SV_NodeLoader_Driver (hit);
		if (!body_ent) return;
	}
	editor_joint_type_t type;
	vec3_t				pivot, axis;
	if (SV_NodeLoader_Joint (body_ent, &type, pivot, axis) && type == EDITOR_JOINT_FIXED) return;
	const physb3_body_t body = SV_Box3D_BodyOf (body_ent);
	if (body < 0) return;
	vec3_t dir;
	VectorSubtract (at, from, dir);
	if (VectorNormalize (dir) < 1e-4f) return;
	vec3_t kick;
	VectorScale (dir, impulse, kick);
	PhysB3_Push (sv_b3.world, body, at, kick);
}

static void SV_Box3D_Stats_f (void)
{
	if (!sv_b3.world)
	{
		Con_Printf ("Box3D: nothing in this map is moved by it\n");
		return;
	}
	int		   awake = 0;
	const int  bodies = PhysB3_Bodies (sv_b3.world, &awake);
	Con_Printf ("Box3D: %d bodies, %d awake, %d props; the map is %d shapes, made in %.1f ms\n", bodies, awake, sv_b3.loose, sv_b3.map_shapes, sv_b3.map_ms);
	Con_Printf ("last tick %.3f ms, %.3f ms a tick over %" PRIu64 " ticks\n", sv_b3.tick_ms, sv_b3.ticks ? sv_b3.total_ms / (double)sv_b3.ticks : 0.0, sv_b3.ticks);
	if (Cmd_Argc () > 1)
	{
		const int e = atoi (Cmd_Argv (1));
		if (e <= 0 || e >= sv_b3.room || sv_b3.of[e].kind == SV_B3_NONE)
		{
			Con_Printf ("entity %d is not moved by Box3D\n", e);
			return;
		}
		static const char *const kinds[] = {"nothing", "a prop", "a mover", "a box", "a prop out of the world"};
		vec3_t					 at, angles, velocity;
		PhysB3_Place (sv_b3.world, sv_b3.of[e].body, at, angles, velocity);
		Con_Printf ("entity %d is %s: at %.2f %.2f %.2f, turned %.1f %.1f %.1f, going %.1f %.1f %.1f, %.1f kg, %s\n", e, kinds[sv_b3.of[e].kind], at[0], at[1], at[2],
			angles[0], angles[1], angles[2], velocity[0], velocity[1], velocity[2], PhysB3_Mass (sv_b3.world, sv_b3.of[e].body),
			PhysB3_Awake (sv_b3.world, sv_b3.of[e].body) ? "awake" : "asleep");
	}
}

void SV_Box3D_Init (void)
{
	Cvar_RegisterVariable (&sv_box3d);
	Cvar_RegisterVariable (&sv_box3d_density);
	Cvar_RegisterVariable (&sv_box3d_push);
	Cmd_AddCommand ("box3d_stats", SV_Box3D_Stats_f);
	SV_Grab_Init ();
}
