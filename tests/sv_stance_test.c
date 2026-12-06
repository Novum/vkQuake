/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server's players crouching, standing, running out of wind and leaning,
 * in a room that is only a floor, a ceiling and a wall. The engine's own code
 * for it, with what it asks of the rest of the server stood in for. */
#include "sv_stance.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

server_t		sv;
server_static_t svs;
qcvm_t			*qcvm;
double			host_frametime;

static edict_t	edicts[4];
static client_t clients[2];
/* The room: a floor at 0, a ceiling, and a wall across y at -wall. */
static float ceiling = 200, wall = 1000;
static int	 links, moves;

int NUM_FOR_EDICT (edict_t *e)
{
	return (int)(e - edicts);
}
edict_t *EDICT_NUM (int n)
{
	return &edicts[n];
}
void Cvar_RegisterVariable (cvar_t *variable)
{
	variable->value = (float)atof (variable->string);
}
void SV_LinkEdict (edict_t *ent, qboolean touch_triggers)
{
	(void)ent;
	(void)touch_triggers;
	++links;
}
qboolean SV_ECS_ScriptComponent (const char *name, const char *layout, ecs_component_t *id)
{
	(void)name;
	(void)layout;
	(void)id;
	return false;
}
uint64_t ECS_SlotMask (const ecs_world_t *world, uint32_t index)
{
	(void)world;
	(void)index;
	return 0;
}
trace_t SV_Move (vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, int type, edict_t *passedict)
{
	trace_t trace;
	(void)type;
	(void)passedict;
	memset (&trace, 0, sizeof (trace));
	trace.fraction = 1;
	++moves;
	VectorCopy (end, trace.endpos);
	if (start[2] + mins[2] < 0 || start[2] + maxs[2] > ceiling || start[1] + mins[1] < -wall)
	{
		trace.startsolid = trace.allsolid = true;
		return trace;
	}
	if (end[1] + mins[1] < -wall) trace.fraction = (start[1] + mins[1] + wall) / (start[1] - end[1]);
	return trace;
}

static void Stand (edict_t *ent)
{
	memset (ent, 0, sizeof (*ent));
	ent->v.health = 100;
	ent->v.movetype = MOVETYPE_WALK;
	ent->v.flags = FL_ONGROUND;
	ent->v.mins[0] = ent->v.mins[1] = -16;
	ent->v.mins[2] = -24;
	ent->v.maxs[0] = ent->v.maxs[1] = 16;
	ent->v.maxs[2] = 32;
	ent->v.view_ofs[2] = 22;
	ent->v.origin[2] = 24;
}

int main (void)
{
	SV_Stance_Init ();
	assert (sv_walkspeed.value == 170 && sv_crouch_height.value == 30 && sv_lean_side.value == 16);
	qcvm = &sv.qcvm;
	sv.active = true;
	svs.maxclients = 2;
	svs.clients = clients;
	clients[0].active = true;
	client_t *client = &clients[0];
	edict_t	 *ent = &edicts[1];
	Stand (ent);
	SV_Stance_Frame ();

	/* Standing and fresh: it walks at a walk, runs at a run, and its box is
	 * half the game's width, so it is moved as the box it is. No other
	 * entity is, and neither is one that is no client. */
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && SV_Stance_MaxSpeed (client) == 170 && SV_Stance_ExactBox (ent) && !SV_Stance_ExactBox (&edicts[3]) && !SV_Stance_ExactBox (NULL));
	assert (ent->v.mins[0] == -8 && ent->v.mins[1] == -8 && ent->v.maxs[0] == 8 && ent->v.maxs[1] == 8 && ent->v.size[0] == 16);
	SV_Stance_Buttons (client, SV_STANCE_RUN);
	assert (SV_Stance_MaxSpeed (client) == 300);

	/* Crouch is asked for: it is 30 tall with its feet where they were and
	 * its eye 5 under its top, goes at its share of a walk and does not
	 * run, and is moved as the box it is. */
	SV_Stance_Buttons (client, SV_STANCE_CROUCH | SV_STANCE_RUN);
	SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.crouched && ent->v.maxs[2] == 6 && ent->v.mins[2] == -24 && ent->v.size[2] == 30 && ent->v.view_ofs[2] == 1 && ent->v.origin[2] == 24);
	assert (fabsf (SV_Stance_MaxSpeed (client) - 76.5f) < 1e-3f && SV_Stance_ExactBox (ent) && links > 0);
	/* Under a ceiling too low to stand under, letting go does nothing. */
	ceiling = 40;
	SV_Stance_Buttons (client, 0);
	SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.crouched && ent->v.maxs[2] == 6 && SV_Stance_ExactBox (ent));
	/* With room, it stands: as tall as it was, its eye where it was. */
	ceiling = 200;
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.maxs[2] == 32 && ent->v.size[2] == 56 && ent->v.view_ofs[2] == 22 && ent->v.origin[2] == 24 && SV_Stance_ExactBox (ent));

	/* In the air its feet come up as its head comes down, 13 each. Let go
	 * in the air with room below, its feet go down again. */
	ent->v.flags = 0;
	ent->v.origin[2] = 100;
	SV_Stance_Buttons (client, SV_STANCE_CROUCH);
	SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.crouched && ent->v.origin[2] == 113 && ent->v.maxs[2] == 6 && client->stance.lifted == 13);
	SV_Stance_Buttons (client, 0);
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.origin[2] == 100 && ent->v.maxs[2] == 32);
	/* With no room below, the floor having come up under them, it stands
	 * where its feet are. */
	ent->v.origin[2] = 24;
	SV_Stance_Buttons (client, SV_STANCE_CROUCH);
	SV_Stance_Think (client, ent, 0.05f);
	assert (ent->v.origin[2] == 37);
	ent->v.origin[2] = 30; /* its feet 6 off the floor: 13 lower they would be in it */
	SV_Stance_Buttons (client, 0);
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.origin[2] == 30 && ent->v.maxs[2] == 32);
	/* Landed while crouched, it stands on its feet and is not let down. */
	SV_Stance_Buttons (client, SV_STANCE_CROUCH);
	SV_Stance_Think (client, ent, 0.05f);
	ent->v.flags = FL_ONGROUND;
	ent->v.origin[2] = 24;
	SV_Stance_Buttons (client, 0);
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.origin[2] == 24);

	/* Nothing is crouched that is no taller than a crouch, and nothing at
	 * all with crouching off. */
	ent->v.maxs[2] = 8;
	SV_Stance_Buttons (client, SV_STANCE_CROUCH);
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.maxs[2] == 8);
	ent->v.maxs[2] = 32;
	sv_crouch.value = 0;
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched);
	sv_crouch.value = 1;
	/* Killed while crouched, it is crouched no longer, and its box is left
	 * as the game's own code will have it. */
	SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.crouched);
	ent->v.health = 0;
	ent->v.maxs[2] = -8;
	ent->v.view_ofs[2] = -8;
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.maxs[2] == -8 && ent->v.view_ofs[2] == -8 && !SV_Stance_ExactBox (ent));

	/* With the width set to 0 the game's own box is left alone, and the
	 * map's hull is the right shape for it again. */
	SV_Stance_Buttons (client, 0);
	Stand (ent);
	sv_player_width.value = 0;
	SV_Stance_Think (client, ent, 0.05f);
	assert (ent->v.mins[0] == -16 && ent->v.maxs[0] == 16 && !SV_Stance_ExactBox (ent));
	sv_player_width.value = 16;

	/* Wind. Six seconds of running is half of it, and it runs as fast as
	 * ever; six more and it is spent and runs at its tired pace, still
	 * faster than a walk. Running without going anywhere spends nothing.
	 * Eight seconds of walking is half of it back. */
	Stand (ent);
	memset (&client->stance, 0, sizeof (client->stance));
	SV_Stance_Buttons (client, SV_STANCE_RUN);
	for (int i = 0; i < 120; ++i)
		SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.spent == 0 && SV_Stance_Wind (1) == 1);
	client->cmd.forwardmove = 400;
	for (int i = 0; i < 120; ++i)
		SV_Stance_Think (client, ent, 0.05f);
	assert (fabsf (client->stance.spent - 0.5f) < 1e-3f && SV_Stance_MaxSpeed (client) > 290 && fabsf (SV_Stance_Wind (1) - 0.5f) < 1e-3f);
	for (int i = 0; i < 130; ++i)
		SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.spent == 1 && SV_Stance_MaxSpeed (client) == 215);
	SV_Stance_Buttons (client, 0);
	assert (SV_Stance_MaxSpeed (client) == 170);
	for (int i = 0; i < 160; ++i)
		SV_Stance_Think (client, ent, 0.05f);
	assert (fabsf (client->stance.spent - 0.5f) < 1e-3f);
	assert (SV_Stance_Wind (2) == 1 && SV_Stance_Wind (0) == 1 && SV_Stance_Wind (9) == 1);

	/* Leaning. Asked to lean all the way right, it is there in 0.15 of a
	 * second, its eye 16 to its right: facing along x, that is toward -y. */
	SV_Stance_LeanCommand (client, "lean 1 0");
	SV_Stance_Think (client, ent, 0.075f);
	assert (fabsf (client->stance.lean[0] - 0.5f) < 1e-4f && fabsf (client->stance.lean_offset[1] + 8) < 1e-3f);
	SV_Stance_Think (client, ent, 0.075f);
	assert (client->stance.lean[0] == 1 && fabsf (client->stance.lean_offset[1] + 16) < 1e-3f && fabsf (client->stance.lean_offset[0]) < 1e-3f && client->stance.lean_offset[2] == 0);
	vec3_t offset;
	float  lean[2];
	assert (SV_Stance_View (1, offset, lean) && lean[0] == 1 && lean[1] == 0 && fabsf (offset[1] + 16) < 1e-3f);
	assert (!SV_Stance_View (2, offset, lean) && !SV_Stance_View (0, offset, lean) && !SV_Stance_View (7, offset, lean));
	/* A wall 10 to its right: the eye stops 6 short of it. */
	wall = 10;
	SV_Stance_Think (client, ent, 0.05f);
	assert (fabsf (client->stance.lean_offset[1] + 4) < 1e-3f);
	wall = 1000;
	/* Up and to the left, and what is no number is no lean. */
	SV_Stance_LeanCommand (client, "lean -0.5 1");
	SV_Stance_Think (client, ent, 1);
	assert (fabsf (client->stance.lean_offset[1] - 8) < 1e-3f && client->stance.lean_offset[2] == 10);
	SV_Stance_LeanCommand (client, "lean 0 -1");
	SV_Stance_Think (client, ent, 1);
	assert (client->stance.lean_offset[2] == -14);
	SV_Stance_LeanCommand (client, "lean 9 nan");
	assert (client->stance.lean_want[0] == 0 && client->stance.lean_want[1] == 0);
	SV_Stance_LeanCommand (client, "lean 9 -9");
	assert (client->stance.lean_want[0] == 1 && client->stance.lean_want[1] == -1);
	SV_Stance_LeanCommand (client, "lean");
	assert (client->stance.lean_want[0] == 0);

	/* Its shots come from where it leans to: for its own game code its
	 * entity is put there, and put back after. Crouched, lower by as much
	 * as its eye came down. Dead, it is not moved. */
	SV_Stance_LeanCommand (client, "lean 1 0");
	SV_Stance_Think (client, ent, 1);
	SV_Stance_Shift (ent, true);
	assert (fabsf (ent->v.origin[1] + 16) < 1e-3f && ent->v.origin[2] == 24 && client->stance.shifted);
	SV_Stance_Shift (ent, true); /* once */
	assert (fabsf (ent->v.origin[1] + 16) < 1e-3f);
	SV_Stance_Shift (ent, false);
	assert (fabsf (ent->v.origin[1]) < 1e-4f && !client->stance.shifted);
	SV_Stance_Shift (ent, false);
	assert (fabsf (ent->v.origin[1]) < 1e-4f);
	SV_Stance_Buttons (client, SV_STANCE_CROUCH);
	SV_Stance_Think (client, ent, 1);
	SV_Stance_Shift (ent, true);
	assert (fabsf (ent->v.origin[1] + 16) < 1e-3f && ent->v.origin[2] == 3);
	SV_Stance_Shift (ent, false);
	assert (ent->v.origin[2] == 24);
	/* The game's own code takes an eye level with the origin for the level
	 * being over, and fires nothing: a crouch of any height keeps clear of that. */
	for (float height = 20; height <= 40; height += 0.5f)
	{
		sv_crouch_height.value = height;
		SV_Stance_Think (client, ent, 0.05f);
		assert (client->stance.crouched && ent->v.size[2] == height && fabsf (ent->v.view_ofs[2]) >= 1);
	}
	sv_crouch_height.value = 30;
	SV_Stance_Think (client, ent, 0.05f);
	ent->v.health = 0;
	SV_Stance_Shift (ent, true);
	assert (ent->v.origin[1] == 0 && !client->stance.shifted);
	SV_Stance_Shift (&edicts[3], true);
	SV_Stance_Shift (NULL, true);
	/* Dead, it leans no more. */
	SV_Stance_Think (client, ent, 1);
	assert (client->stance.lean[0] == 0 && client->stance.lean_offset[1] == 0);
	/* With leaning off, nothing leans. */
	ent->v.health = 100;
	sv_lean.value = 0;
	SV_Stance_Think (client, ent, 1);
	assert (client->stance.lean[0] == 0);
	sv_lean.value = 1;
	/* The standing height is its own: the box grows from the same feet and
	 * the eye keeps the game's share of it. Crouching still goes under it,
	 * and 0 leaves the game's own height and eye alone. */
	SV_Stance_Buttons (client, 0);
	Stand (ent);
	memset (&client->stance, 0, sizeof (client->stance));
	sv_player_height.value = 40;
	SV_Stance_Think (client, ent, 0.05f);
	const float eye40 = -24.0f + 40.0f * 46.0f / 56.0f;
	assert (ent->v.maxs[2] == 16 && ent->v.size[2] == 40 && fabsf (ent->v.view_ofs[2] - eye40) < 1e-4f && SV_Stance_ExactBox (ent));
	SV_Stance_Buttons (client, SV_STANCE_CROUCH);
	SV_Stance_Think (client, ent, 0.05f);
	assert (client->stance.crouched && ent->v.maxs[2] == 6 && ent->v.view_ofs[2] == 1);
	SV_Stance_Buttons (client, 0);
	SV_Stance_Think (client, ent, 0.05f);
	assert (!client->stance.crouched && ent->v.maxs[2] == 16 && fabsf (ent->v.view_ofs[2] - eye40) < 1e-4f);
	sv_player_height.value = 0;
	Stand (ent);
	SV_Stance_Think (client, ent, 0.05f);
	assert (ent->v.maxs[2] == 32 && ent->v.view_ofs[2] == 22);
	assert (moves > 5);
	puts ("PASS: the server's players crouch, stand, tire and lean");
	return 0;
}
