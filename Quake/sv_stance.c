/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "sv_ecs.h"
#include "sv_stance.h"
#include "stance.h"

/* Walking, running fresh and running spent, in units a second. A walking
 * speed of 0 leaves the old rule, sv_maxspeed, alone. */
cvar_t sv_walkspeed = {"sv_walkspeed", "170", CVAR_ARCHIVE};
cvar_t sv_runspeed = {"sv_runspeed", "300", CVAR_ARCHIVE};
cvar_t sv_runspeed_tired = {"sv_runspeed_tired", "215", CVAR_ARCHIVE};
/* Seconds of running a full wind is good for, and of walking to get it back. */
cvar_t sv_stamina = {"sv_stamina", "12", CVAR_ARCHIVE};
cvar_t sv_stamina_recover = {"sv_stamina_recover", "16", CVAR_ARCHIVE};
/* Crouching: whether there is any, how tall a crouched player is, and the
 * share of walking speed it has. */
cvar_t sv_crouch = {"sv_crouch", "1", CVAR_ARCHIVE};
cvar_t sv_crouch_height = {"sv_crouch_height", "30", CVAR_ARCHIVE};
cvar_t sv_crouch_speed = {"sv_crouch_speed", "0.45", CVAR_ARCHIVE};
/* How wide and deep a player's box is, in units. The original game's is 32;
 * 16 is half. 0 leaves the game's own box alone. */
cvar_t sv_player_width = {"sv_player_width", "16", CVAR_ARCHIVE};
/* How tall a standing player's box is, in units. The original game's is 56.
 * 0 leaves the game's own height alone. */
cvar_t sv_player_height = {"sv_player_height", "0", CVAR_ARCHIVE};
/* Leaning: whether there is any, how far the eye goes to the side, up and
 * down, and how long from upright to as far as it goes. */
cvar_t sv_lean = {"sv_lean", "1", CVAR_ARCHIVE};
cvar_t sv_lean_side = {"sv_lean_side", "16", CVAR_ARCHIVE};
cvar_t sv_lean_up = {"sv_lean_up", "10", CVAR_ARCHIVE};
cvar_t sv_lean_down = {"sv_lean_down", "14", CVAR_ARCHIVE};
cvar_t sv_lean_time = {"sv_lean_time", "0.15", CVAR_ARCHIVE};

/* How far below the top of its box a crouched player's eye is, how far a
 * leaning eye is kept from what it leans toward, and where a standing eye
 * sits in a box of another height: the game has it 46 above the feet of 56. */
#define SV_CROUCH_EYE 5.0f
#define SV_LEAN_CLEAR 6.0f
#define SV_STAND_EYE_SHARE (46.0f / 56.0f)

static struct
{
	qboolean		scripted;
	ecs_component_t exact;
} sv_stance;

void SV_Stance_Init (void)
{
	Cvar_RegisterVariable (&sv_walkspeed);
	Cvar_RegisterVariable (&sv_runspeed);
	Cvar_RegisterVariable (&sv_runspeed_tired);
	Cvar_RegisterVariable (&sv_stamina);
	Cvar_RegisterVariable (&sv_stamina_recover);
	Cvar_RegisterVariable (&sv_crouch);
	Cvar_RegisterVariable (&sv_crouch_height);
	Cvar_RegisterVariable (&sv_crouch_speed);
	Cvar_RegisterVariable (&sv_player_width);
	Cvar_RegisterVariable (&sv_player_height);
	Cvar_RegisterVariable (&sv_lean);
	Cvar_RegisterVariable (&sv_lean_side);
	Cvar_RegisterVariable (&sv_lean_up);
	Cvar_RegisterVariable (&sv_lean_down);
	Cvar_RegisterVariable (&sv_lean_time);
}

void SV_Stance_Frame (void)
{
	sv_stance.scripted = qcvm == &sv.qcvm && qcvm->ecs_world && SV_ECS_ScriptComponent (SV_EXACT_BOX_COMPONENT, SV_EXACT_BOX_LAYOUT, &sv_stance.exact);
}

static client_t *SV_Stance_Client (const edict_t *ent)
{
	if (!ent || qcvm != &sv.qcvm || !sv.active) return NULL;
	const int number = NUM_FOR_EDICT ((edict_t *)ent);
	if (number < 1 || number > svs.maxclients || !svs.clients[number - 1].active) return NULL;
	return &svs.clients[number - 1];
}

qboolean SV_Stance_ExactBox (const edict_t *ent)
{
	if (!ent || qcvm != &sv.qcvm) return false;
	const client_t *client = SV_Stance_Client (ent);
	if (client) return client->stance.exact;
	return sv_stance.scripted && (ECS_SlotMask (qcvm->ecs_world, (uint32_t)NUM_FOR_EDICT ((edict_t *)ent)) & ECS_MASK (sv_stance.exact)) != 0;
}

void SV_Stance_Buttons (client_t *client, int bits)
{
	client->stance.buttons = bits;
}

void SV_Stance_LeanCommand (client_t *client, const char *command)
{
	float right = 0, up = 0;
	if (sscanf (command, "%*s %f %f", &right, &up) != 2 || !isfinite (right + up)) right = up = 0;
	client->stance.lean_want[0] = CLAMP (-1.0f, right, 1.0f);
	client->stance.lean_want[1] = CLAMP (-1.0f, up, 1.0f);
}

static void SV_Stance_Speeds (stance_speeds_t *speeds)
{
	speeds->walk = sv_walkspeed.value;
	speeds->run = sv_runspeed.value;
	speeds->tired = sv_runspeed_tired.value;
	speeds->lasts = sv_stamina.value;
	speeds->recovers = sv_stamina_recover.value;
	speeds->crouch = sv_crouch_speed.value;
}

static qboolean SV_Stance_Running (const client_t *client)
{
	return (client->stance.buttons & SV_STANCE_RUN) && !client->stance.crouched;
}

float SV_Stance_MaxSpeed (const client_t *client)
{
	stance_speeds_t speeds;
	SV_Stance_Speeds (&speeds);
	return Stance_Speed (1 - client->stance.spent, SV_Stance_Running (client), client->stance.crouched, &speeds);
}

/* Whether a box stands free at a place, as the map's own cut for a box of
 * its size has it. */
static qboolean SV_Stance_Fits (edict_t *ent, vec3_t origin, vec3_t maxs)
{
	trace_t trace = SV_Move (origin, ent->v.mins, maxs, origin, MOVE_NORMAL, ent);
	return !trace.startsolid && !trace.allsolid;
}

/* A player's box is the game's to set, but it is made thinner here so that
 * its collision is half as wide as the game's own. The box is set every
 * tick, in case the game's code sets it again, and the exact-box path moves
 * it against what is drawn rather than as the map's 32-unit hull. */
static void SV_Stance_Width (edict_t *ent, qboolean alive)
{
	if (!alive) return;
	const float requested = sv_player_width.value;
	if (!isfinite (requested) || requested <= 0) return;
	const float width = CLAMP (4.0f, requested, 64.0f), half = width * 0.5f;
	if (ent->v.mins[0] == -half && ent->v.mins[1] == -half && ent->v.maxs[0] == half && ent->v.maxs[1] == half) return;
	ent->v.mins[0] = ent->v.mins[1] = -half;
	ent->v.maxs[0] = ent->v.maxs[1] = half;
	ent->v.size[0] = ent->v.size[1] = width;
	SV_LinkEdict (ent, false);
}

/* A standing player's height is its own too: the box grows from the same
 * feet, and the eye keeps the game's share of it. 0 leaves the game's own
 * height and eye alone. */
static void SV_Stance_Height (client_t *client, edict_t *ent, qboolean alive)
{
	if (!alive) return;
	const float requested = sv_player_height.value;
	if (!isfinite (requested) || requested <= 0) return;
	const float height = CLAMP (8.0f, requested, 256.0f), top = ent->v.mins[2] + height;
	float		eye = ent->v.mins[2] + height * SV_STAND_EYE_SHARE;
	if (eye < ent->v.mins[2] + 2) eye = ent->v.mins[2] + 2;
	if (eye > top - 1) eye = top - 1;
	if (client->stance.crouched)
	{
		/* The box is the crouch's; its standing up is to this height. */
		client->stance.stand_top = top;
		client->stance.stand_eye = eye;
		return;
	}
	if (ent->v.maxs[2] == top && ent->v.view_ofs[2] == eye) return;
	ent->v.maxs[2] = top;
	ent->v.size[2] = height;
	ent->v.view_ofs[2] = eye;
	SV_LinkEdict (ent, false);
}

static void SV_Stance_Crouch (client_t *client, edict_t *ent, qboolean alive)
{
	sv_stance_t	  *st = &client->stance;
	const qboolean want = alive && sv_crouch.value > 0 && (st->buttons & SV_STANCE_CROUCH);
	if (!alive)
	{
		/* Dead, or not walking: what its box is now is the game's business. */
		st->crouched = false;
		return;
	}
	const qboolean onground = ((int)ent->v.flags & FL_ONGROUND) != 0;
	if (want && !st->crouched)
	{
		const float standing = ent->v.maxs[2] - ent->v.mins[2], height = CLAMP (8.0f, sv_crouch_height.value, 256.0f);
		if (!(standing > height + 4)) return; /* it is no taller than a crouch already */
		st->stand_top = ent->v.maxs[2];
		st->stand_eye = ent->v.view_ofs[2];
		st->crouched = true;
		/* In the air its feet come up as its head comes down, about its
		 * middle: a jump clears more crouched. */
		st->lifted = onground ? 0 : (standing - height) * 0.5f;
		ent->v.origin[2] += st->lifted;
	}
	else if (!want && st->crouched)
	{
		/* It stands if there is room to: with its feet let down again if it
		 * drew them up and is still in the air, or else where they are. */
		vec3_t maxs = {ent->v.maxs[0], ent->v.maxs[1], st->stand_top}, at;
		VectorCopy (ent->v.origin, at);
		st->crouched = false;
		qboolean room = false;
		if (st->lifted > 0 && !onground)
		{
			at[2] -= st->lifted;
			room = SV_Stance_Fits (ent, at, maxs);
			if (!room) at[2] += st->lifted;
		}
		if (!room) room = SV_Stance_Fits (ent, at, maxs);
		if (room)
		{
			VectorCopy (at, ent->v.origin);
			ent->v.maxs[2] = st->stand_top;
			ent->v.view_ofs[2] = st->stand_eye;
			ent->v.size[2] = ent->v.maxs[2] - ent->v.mins[2];
			st->lifted = 0;
			SV_LinkEdict (ent, false);
		}
		else
			st->crouched = true;
	}
	if (st->crouched)
	{
		const float height = CLAMP (8.0f, sv_crouch_height.value, 256.0f);
		ent->v.maxs[2] = ent->v.mins[2] + height;
		ent->v.size[2] = height;
		ent->v.view_ofs[2] = ent->v.maxs[2] - SV_CROUCH_EYE;
		/* Never level with its origin: the game's own code takes an eye at
		 * '0 0 0' for the level being over, and runs no weapons. */
		if (fabsf (ent->v.view_ofs[2]) < 1) ent->v.view_ofs[2] = 1;
		SV_LinkEdict (ent, false);
	}
}

static void SV_Stance_Lean (client_t *client, edict_t *ent, qboolean alive, float frametime)
{
	sv_stance_t *st = &client->stance;
	const float	 none[2] = {0, 0};
	Stance_Lean (st->lean, alive && sv_lean.value > 0 ? st->lean_want : none, frametime, sv_lean_time.value);
	st->lean_offset[0] = st->lean_offset[1] = st->lean_offset[2] = 0;
	if (st->lean[0] == 0 && st->lean[1] == 0) return;
	vec3_t level = {0, ent->v.v_angle[1], 0}, forward, right, up, eye, to;
	AngleVectors (level, forward, right, up);
	float offset[3];
	Stance_LeanOffset (st->lean, right, sv_lean_side.value, sv_lean_up.value, sv_lean_down.value, offset);
	const float length = VectorLength (offset);
	if (!(length > 0.01f) || !isfinite (length)) return;
	/* No further than there is room for the eye to go, and a little short of that. */
	VectorAdd (ent->v.origin, ent->v.view_ofs, eye);
	VectorAdd (eye, offset, to);
	trace_t trace = SV_Move (eye, vec3_origin, vec3_origin, to, MOVE_NOMONSTERS, ent);
	float	share = 1;
	if (trace.startsolid || trace.allsolid) share = 0;
	else if (trace.fraction < 1)
		share = q_max (0.0f, (trace.fraction * length - SV_LEAN_CLEAR) / length);
	VectorScale (offset, share, st->lean_offset);
}

void SV_Stance_Think (client_t *client, edict_t *ent, float frametime)
{
	sv_stance_t	  *st = &client->stance;
	const qboolean alive = ent->v.health > 0 && ent->v.movetype == MOVETYPE_WALK;
	/* A box that is not the map's hull has to be moved as it is. Set it
	 * before standing up, which asks the map whether there is room. */
	const qboolean resized = (isfinite (sv_player_width.value) && sv_player_width.value > 0) ||
		(isfinite (sv_player_height.value) && sv_player_height.value > 0);
	st->exact = alive && (st->crouched || resized);
	SV_Stance_Width (ent, alive);
	SV_Stance_Height (client, ent, alive);
	SV_Stance_Crouch (client, ent, alive);
	if (!st->crouched) SV_Stance_Height (client, ent, alive);
	st->exact = alive && (st->crouched || resized);
	SV_Stance_Lean (client, ent, alive, frametime);
	stance_speeds_t speeds;
	SV_Stance_Speeds (&speeds);
	const qboolean moving = client->cmd.forwardmove != 0 || client->cmd.sidemove != 0;
	st->spent = 1 - Stance_Wind (1 - st->spent, alive && SV_Stance_Running (client), alive && moving, frametime, &speeds);
}

void SV_Stance_Shift (edict_t *ent, qboolean there)
{
	client_t *client = SV_Stance_Client (ent);
	if (!client) return;
	sv_stance_t *st = &client->stance;
	if (there)
	{
		if (st->shifted || !(ent->v.health > 0)) return;
		VectorCopy (st->lean_offset, st->shift);
		/* What the game takes for a standing player's height is too high by
		 * as much as the eye has come down. */
		if (st->crouched) st->shift[2] -= st->stand_eye - ent->v.view_ofs[2];
		if (st->shift[0] == 0 && st->shift[1] == 0 && st->shift[2] == 0) return;
		VectorAdd (ent->v.origin, st->shift, ent->v.origin);
		st->shifted = true;
	}
	else if (st->shifted)
	{
		VectorSubtract (ent->v.origin, st->shift, ent->v.origin);
		st->shifted = false;
	}
}

qboolean SV_Stance_View (int entity, vec3_t offset, float lean[2])
{
	if (!sv.active || entity < 1 || entity > svs.maxclients || !svs.clients[entity - 1].active) return false;
	const sv_stance_t *st = &svs.clients[entity - 1].stance;
	VectorCopy (st->lean_offset, offset);
	lean[0] = st->lean[0];
	lean[1] = st->lean[1];
	return true;
}

float SV_Stance_Wind (int entity)
{
	if (!sv.active || entity < 1 || entity > svs.maxclients || !svs.clients[entity - 1].active) return 1;
	return 1 - svs.clients[entity - 1].stance.spent;
}
