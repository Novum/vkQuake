/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// cl_main.c  -- client main loop

#include "quakedef.h"
#include "bgmusic.h"
#include "ecs.h"
#include "sv_ragdoll.h"
#include "cl_anim.h"
#include "net_sys.h"
#include "net_defs.h"

// we need to declare some mouse variables here, because the menu system
// references them even when on a unix system.

// these two are not intended to be set directly
cvar_t cl_name = {"_cl_name", "player", CVAR_ARCHIVE_GAME | CVAR_USERINFO};

cvar_t cl_topcolor = {"topcolor", "0", CVAR_ARCHIVE_GAME | CVAR_USERINFO};
cvar_t cl_bottomcolor = {"bottomcolor", "0", CVAR_ARCHIVE_GAME | CVAR_USERINFO};

cvar_t cl_shownet = {"cl_shownet", "0", CVAR_NONE}; // can be 0, 1, or 2
cvar_t cl_nolerp = {"cl_nolerp", "0", CVAR_NONE};

cvar_t cfg_unbindall = {"cfg_unbindall", "1", CVAR_ARCHIVE_GAME};

cvar_t lookspring = {"lookspring", "0", CVAR_NONE};
cvar_t lookstrafe = {"lookstrafe", "0", CVAR_NONE};
cvar_t sensitivity = {"sensitivity", "3", CVAR_ARCHIVE_GAME};

cvar_t m_pitch = {"m_pitch", "0.022", CVAR_ARCHIVE_GAME};
cvar_t m_yaw = {"m_yaw", "0.022", CVAR_ARCHIVE_GAME};
cvar_t m_forward = {"m_forward", "1", CVAR_ARCHIVE_GAME};
cvar_t m_side = {"m_side", "0.8", CVAR_ARCHIVE_GAME};

cvar_t cl_maxpitch = {"cl_maxpitch", "90", CVAR_ARCHIVE_GAME};	// johnfitz -- variable pitch clamping
cvar_t cl_minpitch = {"cl_minpitch", "-90", CVAR_ARCHIVE_GAME}; // johnfitz -- variable pitch clamping

cvar_t cl_startdemos = {"cl_startdemos", "1", CVAR_ARCHIVE};
cvar_t cl_startmenu = {"cl_startmenu", "1", CVAR_ARCHIVE};
cvar_t cl_confirmquit = {"cl_confirmquit", "0", CVAR_ARCHIVE};

client_static_t cls;
client_state_t	cl;
// FIXME: put these on hunk?
lightstyle_t	cl_lightstyle[MAX_LIGHTSTYLES];
dlight_t		cl_dlights[MAX_DLIGHTS];

int		   cl_numvisedicts;
int		   cl_numvisedicts_alpha_overwater;
int		   cl_numvisedicts_alpha_underwater;
int		   cl_maxvisedicts;
entity_t **cl_visedicts;
entity_t **cl_visedicts_alpha;

/* These are client-owned render objects, never protocol entities.  The local
 * server publishes their positions after its authoritative ECS tick. */
static entity_t *cl_ecs_visual_entities;
static vec3_t *cl_ecs_visual_positions;
static vec3_t *cl_ecs_visual_sizes;
static uint32_t cl_ecs_visual_capacity, cl_ecs_visual_count;
static qmodel_t *cl_ecs_visual_model;
static qboolean cl_ecs_visual_batched;
static uint64_t cl_ecs_visual_revision;
/* Never reuse a nonzero batch identity across reallocations or server binds. */
static byte *cl_ecs_visual_colormap;
static uint32_t cl_ecs_visual_snapshot_count;
extern uint32_t SV_ECSStressVisualSnapshot (vec3_t *positions, vec3_t *sizes, uint32_t capacity);

static void CL_FreeECSVisuals (void)
{
	Mem_Free (cl_ecs_visual_entities);
	Mem_Free (cl_ecs_visual_positions);
	Mem_Free (cl_ecs_visual_sizes);
	cl_ecs_visual_entities = NULL;
	cl_ecs_visual_positions = NULL;
	cl_ecs_visual_sizes = NULL;
	cl_ecs_visual_capacity = cl_ecs_visual_count = 0;
	cl_ecs_visual_model = NULL;
	cl_ecs_visual_batched = false;
	cl_ecs_visual_revision = 0;
	cl_ecs_visual_colormap = NULL;
	cl_ecs_visual_snapshot_count = 0;
}

/* The returned client-owned array is valid until the next relink or teardown.
 * The renderer calls this only after the relink has published a complete frame. */
uint32_t CL_ECSVisualBatch (entity_t **entities)
{
	if (entities) *entities = cl_ecs_visual_batched ? cl_ecs_visual_entities : NULL;
	return cl_ecs_visual_batched ? cl_ecs_visual_count : 0;
}

/* The renderer and temporary-entity list share these arrays. Grow together,
 * on the main thread before rendering, rather than losing entities for many
 * frames while a large level slowly grows its visible list. */
static void CL_ReserveVisedicts (size_t required)
{
	if (required <= (size_t)cl_maxvisedicts) return;
	size_t capacity = cl_maxvisedicts ? (size_t)cl_maxvisedicts : 4096;
	while (capacity < required)
	{
		if (capacity > (size_t)INT_MAX / 2) { capacity = required; break; }
		capacity *= 2;
	}
	if (capacity > (size_t)INT_MAX || capacity > SIZE_MAX / sizeof (*cl_visedicts))
		Host_Error ("CL_ReserveVisedicts: capacity overflow");
	cl_visedicts = Mem_Realloc (cl_visedicts, capacity * sizeof (*cl_visedicts));
	cl_visedicts_alpha = Mem_Realloc (cl_visedicts_alpha, capacity * sizeof (*cl_visedicts_alpha));
	if (!cl_visedicts || !cl_visedicts_alpha)
		Host_Error ("CL_ReserveVisedicts: allocation failed");
	cl_maxvisedicts = (int)capacity;
}

static void CL_AppendECSVisuals (void)
{
	cl_ecs_visual_count = 0;
	cl_ecs_visual_batched = false;
	if (!sv.active || cls.demoplayback || cls.signon != SIGNONS || !cls.netcon || !IS_LOOP_DRIVER (cls.netcon->driver)) return;
	uint32_t count = SV_ECSStressVisualSnapshot (NULL, NULL, 0);
	if (!count) return;
	if (count > (uint32_t)MAX_EDICTS || count > SIZE_MAX / sizeof (*cl_ecs_visual_entities) ||
		count > SIZE_MAX / sizeof (*cl_ecs_visual_positions))
		Host_Error ("CL_AppendECSVisuals: invalid snapshot size");
	if (count > cl_ecs_visual_capacity)
	{
		CL_FreeECSVisuals ();
		cl_ecs_visual_entities = Mem_Alloc ((size_t)count * sizeof (*cl_ecs_visual_entities));
		cl_ecs_visual_positions = Mem_Alloc ((size_t)count * sizeof (*cl_ecs_visual_positions));
		cl_ecs_visual_sizes = Mem_Alloc ((size_t)count * sizeof (*cl_ecs_visual_sizes));
		if (!cl_ecs_visual_entities || !cl_ecs_visual_positions || !cl_ecs_visual_sizes)
			Host_Error ("CL_AppendECSVisuals: allocation failed");
		cl_ecs_visual_capacity = count;
	}
	if (!cl_ecs_visual_model)
		cl_ecs_visual_model = Mod_ForName ("progs/quiver_ripple.mdl", false);
	if (!cl_ecs_visual_model) { Con_Warning ("ECS visuals: marker model unavailable\n"); return; }
	uint64_t revision = SV_ECSStressVisualRevision ();
	qboolean changed = !revision || revision != cl_ecs_visual_revision || count != cl_ecs_visual_snapshot_count;
	if (changed)
	{
		uint32_t actual = SV_ECSStressVisualSnapshot (cl_ecs_visual_positions, cl_ecs_visual_sizes, count);
		if (actual != count) return; /* Do not publish a partial snapshot. */
	}
	qboolean batch = R_ECSVisualBatchSupported (cl_ecs_visual_model);
	/* The legacy path needs room for temporary and static entities appended later. */
	if (!batch) CL_ReserveVisedicts ((size_t)cl_numvisedicts + count + (size_t)cl.num_statics + 4096);
	if (changed || cl_ecs_visual_colormap != vid.colormap)
	{
		/* A marker with a box is the model stretched to it. */
		float model_size[3];
		for (int axis = 0; axis < 3; ++axis)
			model_size[axis] = cl_ecs_visual_model->maxs[axis] - cl_ecs_visual_model->mins[axis];
		const qboolean stretchable = model_size[0] > 0 && model_size[1] > 0 && model_size[2] > 0;
		for (uint32_t i = 0; i < count; ++i)
		{
			entity_t *ent = &cl_ecs_visual_entities[i];
			ent->model = cl_ecs_visual_model;
			ent->colormap = vid.colormap;
			ent->netstate.scale = ENTSCALE_DEFAULT;
			VectorCopy (cl_ecs_visual_positions[i], ent->origin);
			const float *size = cl_ecs_visual_sizes[i];
			const qboolean boxed = stretchable && size[0] > 0 && size[1] > 0 && size[2] > 0;
			for (int axis = 0; axis < 3; ++axis)
				ent->stretch[axis] = boxed ? size[axis] / model_size[axis] : 0;
		}
	}
	if (!batch)
		for (uint32_t i = 0; i < count; ++i)
			cl_visedicts[cl_numvisedicts++] = &cl_ecs_visual_entities[i];
	cl_ecs_visual_revision = revision;
	cl_ecs_visual_colormap = vid.colormap;
	cl_ecs_visual_snapshot_count = count;
	cl_ecs_visual_count = count;
	cl_ecs_visual_batched = batch;
}

static void CL_ECSVisualStats_f (void)
{
	Con_Printf ("ECS visuals: local=%u capacity=%u revision=%llu batched=%u\n", cl_ecs_visual_count, cl_ecs_visual_capacity,
		(unsigned long long)(cl_ecs_visual_count ? cl_ecs_visual_revision : 0), (unsigned)cl_ecs_visual_batched);
	if (Cmd_Argc () == 2)
	{
		int index = atoi (Cmd_Argv (1));
		if (index >= 0 && (uint32_t)index < cl_ecs_visual_count)
			Con_Printf ("ECS visual %i: %.3f %.3f %.3f size %g %g %g\n", index,
				cl_ecs_visual_positions[index][0], cl_ecs_visual_positions[index][1], cl_ecs_visual_positions[index][2],
				cl_ecs_visual_sizes[index][0], cl_ecs_visual_sizes[index][1], cl_ecs_visual_sizes[index][2]);
	}
}

extern cvar_t r_lerpmodels, r_lerpmove; // johnfitz
extern cvar_t r_lerpturn;				// Danni
extern float  host_netinterval;			// Spike

qboolean needs_relink;

/* Network numbers continue to index cl.entities and are never ECS handles.
 * A binding represents the protocol slot (including an empty slot), not the
 * transient model in it. This preserves baselines and packet/demoplayback
 * behavior while render lists continue to hold stable entity_t pointers. */
typedef struct cl_network_binding_s
{
	entity_t *entity;
	int protocol_number;
} cl_network_binding_t;

static ecs_world_t *cl_network_world;
static ecs_component_t cl_network_binding_type = ECS_INVALID_COMPONENT;

size_t CL_ECSBytesAllocated (void)
{
	return ECS_BytesAllocated (cl_network_world);
}

unsigned int CL_ECSBindingCount (void)
{
	return cl_network_world ? (unsigned int)cl.num_entities : 0;
}

void CL_ECSBindNetworkEntity (int index)
{
	ecs_entity_t handle;
	cl_network_binding_t *binding;

	if (!cl_network_world || index < 0 || index >= cl.max_edicts)
		Host_Error ("CL_ECSBindNetworkEntity: invalid client world or index %i", index);
	handle = ECS_Spawn (cl_network_world, (uint32_t)index);
	binding = ECS_Add (cl_network_world, handle, cl_network_binding_type);
	if (!binding)
		Host_Error ("CL_ECSBindNetworkEntity: failed to bind %i", index);
	binding->entity = &cl.entities[index];
	binding->protocol_number = index;
}

void CL_ClearTrailStates (void)
{
	int i;
	for (i = 0; i < cl.num_statics; i++)
	{
		PScript_DelinkTrailstate (&(cl.static_entities[i]->trailstate));
		PScript_DelinkTrailstate (&(cl.static_entities[i]->emitstate));
	}
	/* Entities past num_entities were never used. */
	for (i = 0; i < cl.num_entities; i++)
	{
		PScript_DelinkTrailstate (&(cl.entities[i].trailstate));
		PScript_DelinkTrailstate (&(cl.entities[i].emitstate));
	}
	for (i = 0; i < MAX_BEAMS; i++)
	{
		PScript_DelinkTrailstate (&(cl_beams[i].trailstate));
	}
}

void CL_FreeState (void)
{
	int i;
	CL_FreeECSVisuals ();
	/* Destroy the world before its protocol-slot pointers become invalid. */
	ECS_DestroyWorld (cl_network_world);
	cl_network_world = NULL;
	cl_network_binding_type = ECS_INVALID_COMPONENT;
	for (i = 0; i < MAX_CL_STATS; i++)
		Mem_Free (cl.statss[i]);
	PR_ClearProgs (&cl.qcvm);
	// Free entity BLASes before freeing entities
	if (cl.entities)
	{
		for (i = 0; i < cl.num_entities; i++)
			R_FreeEntityBLAS (&cl.entities[i]);
	}
	Mem_Release (cl.entities, (size_t)cl.max_edicts * sizeof (entity_t));
	for (i = 0; i < cl.num_statics; i++)
		R_FreeEntityBLAS (cl.static_entities[i]);
	for (i = 0; i < cl.num_statics; i += 64)
		Mem_Free (cl.static_entities[i]);
	Mem_Free (cl.static_entities);
	Mem_Free (cl.scores);
	for (i = 0; i < MAX_PARTICLETYPES; ++i)
		Mem_Free (cl.particle_precache[i].name);
	for (i = 0; i < cl.num_efragallocs; ++i)
		Mem_Free (cl.efrag_allocs[i]);
	Mem_Free (cl.efrag_allocs);
	memset (&cl, 0, sizeof (cl));
}

/*
=====================
CL_ClearState

=====================
*/
void CL_ClearState (void)
{
	if (!sv.active)
		Host_ClearMemory ();

	// wipe the entire cl structure
	CL_FreeState ();
	CL_Automap_Clear ();
	CL_Anim_Clear ();
	V_ResetMotion ();

	SZ_Clear (&cls.message);

	// clear other arrays
	memset (cl_dlights, 0, sizeof (cl_dlights));
	memset (cl_lightstyle, 0, sizeof (cl_lightstyle));
	CL_ClearTempEntities ();
	memset (cl_beams, 0, sizeof (cl_beams));

	// johnfitz -- cl_entities is now dynamically allocated
	cl.max_edicts = CLAMP (MIN_EDICTS, (int)max_edicts.value, MAX_EDICTS);
	if ((size_t)cl.max_edicts > SIZE_MAX / sizeof (entity_t))
		Host_Error ("CL_ClearState: client entity allocation overflow");
	/* Room for max_edicts; an entity takes memory once the server names it. */
	cl.entities = (entity_t *)Mem_Reserve ((size_t)cl.max_edicts * sizeof (entity_t));
	if (!cl.entities)
		Host_Error ("CL_ClearState: could not allocate %i client entities", cl.max_edicts);
	cl_network_world = ECS_CreateWorld ((uint32_t)cl.max_edicts);
	if (!cl_network_world)
		Host_Error ("CL_ClearState: could not create client entity world");
	cl_network_binding_type = ECS_Register (cl_network_world, sizeof (cl_network_binding_t));
	if (cl_network_binding_type == ECS_INVALID_COMPONENT)
		Host_Error ("CL_ClearState: could not register network entity component");
	// johnfitz

	cl.viewent.netstate = nullentitystate;
	// Spike -- this stuff needs to get reset to defaults.
	PScript_Shutdown ();
}

/*
=====================
CL_Disconnect

Sends a disconnect message to the server
This is also called on Host_Error, so it shouldn't cause any errors
=====================
*/
void CL_Disconnect (void)
{
	if (key_dest == key_message)
		Key_EndChat (); // don't get stuck in chat mode

	// stop sounds (especially looping!)
	S_StopAllSounds (true, false);
	BGM_Stop ();
	CDAudio_Stop ();

	// if running a local server, shut it down
	if (cls.demoplayback)
		CL_StopPlayback ();
	else if (cls.state == ca_connected)
	{
		if (cls.demorecording)
			CL_Stop_f ();

		Con_DPrintf ("Sending clc_disconnect\n");
		SZ_Clear (&cls.message);
		MSG_WriteByte (&cls.message, clc_disconnect);
		NET_SendUnreliableMessage (cls.netcon, &cls.message);
		SZ_Clear (&cls.message);
		NET_Close (cls.netcon);
		cls.netcon = NULL;

		cls.state = ca_disconnected;
		if (sv.active)
			Host_ShutdownServer (false);
	}

	cls.demoplayback = cls.timedemo = false;
	cls.demopaused = false;
	cls.signon = 0;
	cls.netcon = NULL;
	cl.intermission = 0;
	cl.worldmodel = NULL;
	cl.sendprespawn = false;
	SCR_CenterPrintClear ();
}

void CL_Disconnect_f (void)
{
	CL_Disconnect ();
	if (sv.active)
		Host_ShutdownServer (false);
}

/*
=====================
CL_EstablishConnection

Host should be either "local" or a net address to be passed on
=====================
*/
void CL_EstablishConnection (const char *host)
{
	if (cls.state == ca_dedicated)
		return;

	if (cls.demoplayback)
		return;

	CL_Disconnect ();

	cls.netcon = NET_Connect (host);
	if (!cls.netcon)
		Host_Error ("CL_Connect: connect failed");
	Con_DPrintf ("CL_EstablishConnection: connected to %s\n", host);

	cls.demonum = -1; // not in the demo loop now
	cls.state = ca_connected;
	cls.signon = 0;						   // need all the signon messages before playing
	MSG_WriteByte (&cls.message, clc_nop); // NAT Fix from ProQuake
}

void CL_SendInitialUserinfo (void *ctx, const char *key, const char *val)
{
	if (*key == '*')
		return; // servers don't like that sort of userinfo key
	if (!strcmp (key, "name"))
		return; // already unconditionally sent earlier.
	MSG_WriteByte (&cls.message, clc_stringcmd);
	MSG_WriteString (&cls.message, va ("setinfo \"%s\" \"%s\"\n", key, val));
}
/*
=====================
CL_SignonReply

An svc_signonnum has been received, perform a client side setup
=====================
*/
void CL_SignonReply (void)
{
	char str[8192];

	Con_DPrintf ("CL_SignonReply: %i\n", cls.signon);

	switch (cls.signon)
	{
	case 1:
		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, va ("name \"%s\"\n", cl_name.string));

		cl.sendprespawn = true;
		break;

	case 2:
		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, va ("color %i %i\n", (int)cl_topcolor.value, (int)cl_bottomcolor.value));

		if (*cl.serverinfo)
			Info_Enumerate (cls.userinfo, CL_SendInitialUserinfo, NULL);

		MSG_WriteByte (&cls.message, clc_stringcmd);
		q_snprintf (str, sizeof (str), "spawn %s", cls.spawnparms);
		MSG_WriteString (&cls.message, str);
		break;

	case 3:
		MSG_WriteByte (&cls.message, clc_stringcmd);
		MSG_WriteString (&cls.message, "begin");
		break;

	case 4:
		SCR_EndLoadingPlaque (); // allow normal screen updates
		break;
	}
}

/*
=====================
CL_NextDemo

Called to play the next demo in the demo loop
=====================
*/
void CL_NextDemo (void)
{
	char str[1024];

	if (cls.demonum == -1)
		return; // don't play demos

	if (!cls.demos[cls.demonum][0] || cls.demonum == MAX_DEMOS)
	{
		cls.demonum = 0;
		if (!cls.demos[cls.demonum][0])
		{
			Con_Printf ("No demos listed with startdemos\n");
			cls.demonum = -1;
			CL_Disconnect ();
			return;
		}
	}

	SCR_BeginLoadingPlaque ();

	q_snprintf (str, sizeof (str), "playdemo %s\n", cls.demos[cls.demonum]);
	Cbuf_InsertText (str);
	cls.demonum++;
}

/*
==============
CL_PrintEntities_f
==============
*/
void CL_PrintEntities_f (void)
{
	entity_t *ent;
	int		  i, first = 0, last = cl.num_entities;

	if (cls.state != ca_connected)
		return;

	if (Cmd_Argc () > 2)
	{
		Con_Printf ("entities [index]\n");
		return;
	}
	if (Cmd_Argc () == 2)
	{
		char *end;
		const char *arg = Cmd_Argv (1);
		long index = strtol (arg, &end, 10);
		if (!*arg || *end || index < 0 || index >= cl.num_entities)
		{
			Con_Printf ("entities: index must be between 0 and %d\n", cl.num_entities - 1);
			return;
		}
		first = (int) index;
		last = first + 1;
	}
	for (i = first, ent = cl.entities + first; i < last; i++, ent++)
	{
		Con_Printf ("%3i:", i);
		if (!ent->model)
		{
			Con_Printf ("EMPTY\n");
			continue;
		}
		Con_Printf (
			"%s:%2i  (%5.1f,%5.1f,%5.1f) [%5.1f %5.1f %5.1f]\n", ent->model->name, ent->frame, ent->origin[0], ent->origin[1], ent->origin[2], ent->angles[0],
			ent->angles[1], ent->angles[2]);
	}
}

/*
===============
CL_AllocDlight

===============
*/
dlight_t *CL_AllocDlight (int key)
{
	int		  i;
	dlight_t *dl;

	// first look for an exact key match
	if (key)
	{
		dl = cl_dlights;
		for (i = 0; i < MAX_DLIGHTS; i++, dl++)
		{
			if (dl->key == key)
			{
				memset (dl, 0, sizeof (*dl));
				dl->key = key;
				dl->color[0] = dl->color[1] = dl->color[2] = 1; // johnfitz -- lit support via lordhavoc
				dl->cone_cos = -2.0f;
				dl->kex_intensity = 0.0f;
				return dl;
			}
		}
	}

	// then look for anything else
	dl = cl_dlights;
	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		if (dl->die < cl.time)
		{
			memset (dl, 0, sizeof (*dl));
			dl->key = key;
			dl->color[0] = dl->color[1] = dl->color[2] = 1; // johnfitz -- lit support via lordhavoc
			dl->cone_cos = -2.0f;
			dl->kex_intensity = 0.0f;
			return dl;
		}
	}

	dl = &cl_dlights[0];
	memset (dl, 0, sizeof (*dl));
	dl->key = key;
	dl->color[0] = dl->color[1] = dl->color[2] = 1; // johnfitz -- lit support via lordhavoc
	dl->cone_cos = -2.0f;
	return dl;
}

/* Ragdolls. The server simulates them; on the machine the server runs on the
 * client copies each visible entity's joints once a frame, on the host
 * thread, and the renderer's workers draw from the copy. Other clients are
 * sent no joints, and see the entity's animation. */
static jointpose_t *cl_ragdoll_poses;
static int			cl_ragdoll_count, cl_ragdoll_capacity;

/* A gun that has been fired lets fire and smoke out of its muzzle. The
 * player's own, seen from behind it, lets out as much as the weapon in the
 * hand does, where the weapon is drawn; anything else's is where its flash
 * is. What throws lightning or is swung smokes not at all. */
static void CL_GunSmoke (const entity_t *ent, int entity, vec3_t forward)
{
	if (cl.paused) return;
	vec3_t at, toward;
	float  much = 0.7f;
	if (entity == cl.viewentity && !chase_active.value)
	{
		vec3_t right, up;
		switch (cl.stats[STAT_ACTIVEWEAPON])
		{
		case IT_SHOTGUN:
			much = 0.35f; /* the Glock, not a shotgun */
			break;
		case IT_SUPER_SHOTGUN:
			much = 1.3f;
			break;
		case IT_NAILGUN:
			much = 0.25f;
			break;
		case IT_SUPER_NAILGUN:
			much = 0.3f;
			break;
		case IT_GRENADE_LAUNCHER:
			much = 0.8f;
			break;
		case IT_ROCKET_LAUNCHER:
			much = 1.2f;
			break;
		default:
			return;
		}
		AngleVectors (cl.viewangles, toward, right, up);
		VectorMA (r_refdef.vieworg, 26, toward, at);
		VectorMA (at, -8, up, at);
	}
	else
	{
		VectorCopy (forward, toward);
		VectorMA (ent->origin, 20, toward, at);
		at[2] += 16;
	}
	R_MuzzleFire (at, toward, 6 + (int)(14 * much));
	CL_Smoke_Muzzle (at, toward, much);
}

/* `between` is how far this frame is from the server's tick before last to
 * its last, 0 to 1: a body is drawn between its two poses as an entity is
 * drawn between its two places, so that it lies still on a lift that is
 * drawn moving smoothly and does not shake against it. */
static void CL_CopyRagdoll (entity_t *ent, int entity, float between)
{
	ent->ragdoll_joints = 0;
	if (!sv.active || cls.demoplayback || !cls.netcon || !IS_LOOP_DRIVER (cls.netcon->driver)) return;
	int				   joints = 0;
	const jointpose_t *before = NULL, *pose = SV_Ragdoll_Pose (entity, &joints, &before);
	if (!pose || joints < 1) return;
	if (cl_ragdoll_count + joints > cl_ragdoll_capacity)
	{
		const int capacity = q_max (cl_ragdoll_capacity * 2, cl_ragdoll_count + joints + 1024);
		cl_ragdoll_poses = (jointpose_t *)Mem_Realloc (cl_ragdoll_poses, (size_t)capacity * sizeof (*cl_ragdoll_poses));
		cl_ragdoll_capacity = capacity;
	}
	if (!before || !(between < 1) || !isfinite (between)) memcpy (cl_ragdoll_poses + cl_ragdoll_count, pose, (size_t)joints * sizeof (*pose));
	else
	{
		/* Between two ticks a joint has turned too little for what is
		 * between its two turns not to be a turn, near enough. */
		const float at = between > 0 ? between : 0;
		for (int j = 0; j < joints; ++j)
			for (int k = 0; k < 12; ++k)
				cl_ragdoll_poses[cl_ragdoll_count + j].mat[k] = before[j].mat[k] + (pose[j].mat[k] - before[j].mat[k]) * at;
	}
	ent->ragdoll_first = cl_ragdoll_count;
	ent->ragdoll_joints = joints;
	cl_ragdoll_count += joints;
}

const jointpose_t *CL_RagdollPose (const entity_t *e, int numjoints)
{
	if (!e || e->ragdoll_joints < 1 || e->ragdoll_joints != numjoints || e->ragdoll_first < 0 || e->ragdoll_first + e->ragdoll_joints > cl_ragdoll_count) return NULL;
	return cl_ragdoll_poses + e->ragdoll_first;
}

/* The player's flashlight: a spotlight that looks where the player looks.
 * `flashlight` turns it on and off; cl_flashlight is whether it is on. It
 * is held a little to the right of the eye and below it, inside the room the
 * player takes up, so that what it lights casts shadows the player can see:
 * a light exactly at the eye hides every shadow it makes. */
cvar_t cl_flashlight = {"cl_flashlight", "0", CVAR_NONE};
cvar_t cl_flashlight_radius = {"cl_flashlight_radius", "1024", CVAR_ARCHIVE};	   /* how far it reaches, in units */
cvar_t cl_flashlight_cone = {"cl_flashlight_cone", "30", CVAR_ARCHIVE};		   /* from the middle of the beam to its edge, in degrees */
cvar_t cl_flashlight_intensity = {"cl_flashlight_intensity", "10", CVAR_ARCHIVE}; /* its brightness, as a dynamiclight entity's */
cvar_t cl_flashlight_bob = {"cl_flashlight_bob", "1", CVAR_ARCHIVE};	   /* how much the hand swings it with each step; 0 keeps it rigid with the view */
cvar_t cl_flashlight_waver = {"cl_flashlight_waver", "0.75", CVAR_ARCHIVE}; /* how far an unsteady hand lets the beam drift, in degrees */
/* It runs off a battery, as the one on the marine's armour does: it is good
 * for this many seconds, goes out when they are spent, and fills again in
 * `recharge` seconds while it is off. A battery of 0 never runs down. */
cvar_t cl_flashlight_battery = {"cl_flashlight_battery", "45", CVAR_ARCHIVE};
cvar_t cl_flashlight_recharge = {"cl_flashlight_recharge", "8", CVAR_ARCHIVE};
/* The beam is not lit evenly, as no torch's is. It has a bright middle,
 * the hotspot; a ring round that, the corona, where the reflector's light
 * thins out; and a wide dim spill, the light that leaves the bulb without
 * meeting the reflector at all. The cone above is the whole of it. Each
 * part has its own tint, as a torch's has: the middle near white, the
 * corona warm, the spill cool. A hotspot and a corona of 0 leave one cone
 * lit evenly. */
cvar_t cl_flashlight_hotspot = {"cl_flashlight_hotspot", "6", CVAR_ARCHIVE};	 /* from the middle of the beam to the edge of the hotspot, in degrees */
cvar_t cl_flashlight_corona = {"cl_flashlight_corona", "13", CVAR_ARCHIVE};		 /* and to the edge of the corona */
cvar_t cl_flashlight_spill = {"cl_flashlight_spill", "0.2", CVAR_ARCHIVE};		 /* how bright the spill is, as a share of the middle */
cvar_t cl_flashlight_corona_light = {"cl_flashlight_corona_light", "0.5", CVAR_ARCHIVE}; /* and the corona */
#define CL_FLASHLIGHT_KEY 0x7f000001 /* outside entity numbers and the map's light entities; the two after it are the beam's other parts */
#define CL_FLASHLIGHT_PARTS 3

typedef struct
{
	float degrees; /* from the middle of the beam to this part's edge */
	float intensity;
	float color[3];
} cl_flashlight_part_t;

/* The lights a beam is made of, widest first: each lights all within its
 * edge, so that the middle of the beam has all of them and is as bright as
 * `intensity`. Returns how many there are. */
static int CL_FlashlightBeam (float cone, float hotspot, float corona, float spill, float corona_light, float intensity, cl_flashlight_part_t parts[CL_FLASHLIGHT_PARTS])
{
	static const float even[3] = {1.0f, 0.95f, 0.85f}, cool[3] = {0.86f, 0.92f, 1.0f}, warm[3] = {1.0f, 0.92f, 0.74f}, white[3] = {1.0f, 0.98f, 0.93f};
	const qboolean ring = isfinite (corona) && corona > 0 && corona < cone;
	const qboolean middle = isfinite (hotspot) && hotspot > 0 && hotspot < (ring ? corona : cone);
	parts[0].degrees = cone;
	if (!ring && !middle)
	{
		parts[0].intensity = intensity;
		memcpy (parts[0].color, even, sizeof (even));
		return 1;
	}
	const float outer = isfinite (spill) ? CLAMP (0.01f, spill, 1.0f) : 0.2f;
	const float between = middle ? (isfinite (corona_light) ? CLAMP (outer, corona_light, 1.0f) : outer) : 1.0f;
	int			count = 1;
	parts[0].intensity = intensity * outer;
	memcpy (parts[0].color, cool, sizeof (cool));
	if (ring && between > outer)
	{
		parts[count].degrees = corona;
		parts[count].intensity = intensity * (between - outer);
		memcpy (parts[count++].color, warm, sizeof (warm));
	}
	const float under = ring ? between : outer;
	if (middle && under < 1)
	{
		parts[count].degrees = hotspot;
		parts[count].intensity = intensity * (1 - under);
		memcpy (parts[count++].color, white, sizeof (white));
	}
	return count;
}
/* It will not come on with less in it than this, and dims below FADES. */
#define CL_FLASHLIGHT_LEAST 0.1f
#define CL_FLASHLIGHT_FADES 0.2f

static float cl_flashlight_charge = 1; /* how full the battery is, 0 to 1 */

float CL_FlashlightCharge (void)
{
	return cl_flashlight_charge;
}

/* The battery after `seconds` on or off. */
static float CL_FlashlightDrain (float charge, qboolean on, float seconds, float lasts, float recharge)
{
	if (!(lasts > 0) || !isfinite (lasts)) return 1;
	if (!(seconds > 0) || !isfinite (seconds)) return charge;
	if (on) charge -= seconds / lasts;
	else
		charge = recharge > 0 && isfinite (recharge) ? charge + seconds / recharge : 1;
	return CLAMP (0.0f, charge, 1.0f);
}

/* How bright it is for what is left in the battery: all of it down to a
 * fifth, then failing, and guttering as it fails. */
static float CL_FlashlightBrightness (float charge, double time)
{
	if (charge >= CL_FLASHLIGHT_FADES) return 1;
	const float left = charge / CL_FLASHLIGHT_FADES, flicker = 0.5f + 0.5f * (float)(sin (time * 37.0) * sin (time * 23.0 + 1.3));
	return (0.25f + 0.75f * left) * (1 - (1 - left) * 0.6f * flicker);
}

static void CL_Flashlight_f (void)
{
	const qboolean limited = cl_flashlight_battery.value > 0;
	if (!cl_flashlight.value && limited && cl_flashlight_charge < CL_FLASHLIGHT_LEAST) return; /* flat: it has to fill a little first */
	Cvar_SetValueQuick (&cl_flashlight, cl_flashlight.value ? 0 : 1);
}

static void CL_UpdateFlashlight (void)
{
	/* The battery runs down by the client's clock, so not while paused. */
	static double last;
	const double  passed = cl.time - last;
	last = cl.time;
	cl_flashlight_charge = CL_FlashlightDrain (
		cl_flashlight_charge, cl_flashlight.value != 0, passed > 0 && passed < 0.5 ? (float)passed : 0, cl_flashlight_battery.value, cl_flashlight_recharge.value);
	if (cl_flashlight.value && cl_flashlight_battery.value > 0 && cl_flashlight_charge <= 0) Cvar_SetValueQuick (&cl_flashlight, 0);
	if (!cl_flashlight.value || cls.signon != SIGNONS || cl.intermission || cl.viewentity < 1 || cl.viewentity >= cl.num_entities) return;
	const float radius = cl_flashlight_radius.value, cone = cl_flashlight_cone.value;
	const float intensity = cl_flashlight_intensity.value * (cl_flashlight_battery.value > 0 ? CL_FlashlightBrightness (cl_flashlight_charge, cl.time) : 1);
	if (!(radius > 0) || !(cone > 0) || !(intensity > 0) || !isfinite (radius + cone + intensity)) return;
	const entity_t *view = &cl.entities[cl.viewentity];
	vec3_t			forward, right, up;
	AngleVectors (cl.viewangles, forward, right, up);
	cl_flashlight_part_t parts[CL_FLASHLIGHT_PARTS];
	const int count = CL_FlashlightBeam (
		q_min (cone, 89.0f), cl_flashlight_hotspot.value, cl_flashlight_corona.value, cl_flashlight_spill.value, cl_flashlight_corona_light.value, intensity, parts);
	for (int i = 0; i < count; ++i)
	{
		dlight_t *dl = CL_AllocDlight (CL_FLASHLIGHT_KEY + i);
		VectorCopy (view->origin, dl->origin);
		dl->origin[2] += cl.viewheight;
		VectorMA (dl->origin, 6, right, dl->origin);
		VectorMA (dl->origin, -6, up, dl->origin);
		dl->radius = q_min (radius, 8192.0f);
		dl->die = cl.time + 0.001f;
		VectorCopy (parts[i].color, dl->color);
		VectorCopy (forward, dl->cone_dir);
		dl->cone_cos = cosf (DEG2RAD (parts[i].degrees));
		dl->kex_intensity = parts[i].intensity;
	}
}

/* Puts the flashlight where this frame's view has it, once the view is
 * worked out: beside the eye as the view moves it, with its bob, its breath
 * and its shift of weight. The beam goes where the view looks and, being in
 * a hand, a little further: it dips as the body does at each footfall and
 * leans with the weight, and it wavers, slowly and never quite the same way
 * twice. `bob` is the view's rise in units and `sway` its shift to the
 * right. The light is the one the relink made for this frame; without one
 * there is nothing to do. */
void CL_PlaceFlashlight (const vec3_t eye, const vec3_t view_angles, float bob, float sway)
{
	/* Every part of the beam is one light, in one place, looking one way. */
	dlight_t *lights[CL_FLASHLIGHT_PARTS];
	int		  count = 0;
	for (int i = 0; i < MAX_DLIGHTS && count < CL_FLASHLIGHT_PARTS; ++i)
		if (cl_dlights[i].key >= CL_FLASHLIGHT_KEY && cl_dlights[i].key < CL_FLASHLIGHT_KEY + CL_FLASHLIGHT_PARTS && cl_dlights[i].die >= cl.time)
			lights[count++] = &cl_dlights[i];
	if (!count) return;
	const float swing = isfinite (cl_flashlight_bob.value) ? CLAMP (0.0f, cl_flashlight_bob.value, 4.0f) : 0;
	const float waver = isfinite (cl_flashlight_waver.value) ? CLAMP (0.0f, cl_flashlight_waver.value, 5.0f) : 0;
	/* Two slow waves a turn apart that never fall into step: a hand's drift. */
	const double t = cl.time;
	vec3_t		 angles, forward, right, up;
	/* Positive pitch looks down and positive yaw turns left. */
	angles[PITCH] = view_angles[PITCH] - bob * 0.5f * swing + waver * (float)(0.6 * sin (t * 1.3) + 0.4 * sin (t * 2.9 + 1.0));
	angles[YAW] = view_angles[YAW] - sway * 1.5f * swing + waver * (float)(0.6 * sin (t * 1.7 + 2.0) + 0.4 * sin (t * 3.7));
	angles[ROLL] = 0;
	vec3_t beam, at;
	AngleVectors (angles, beam, right, up);
	angles[PITCH] = view_angles[PITCH];
	angles[YAW] = view_angles[YAW];
	angles[ROLL] = view_angles[ROLL];
	AngleVectors (angles, forward, right, up);
	VectorCopy (eye, at);
	VectorMA (at, 6, right, at);
	VectorMA (at, -6, up, at);
	for (int i = 0; i < count; ++i)
	{
		VectorCopy (beam, lights[i]->cone_dir);
		VectorCopy (at, lights[i]->origin);
	}
}

/*
===============
CL_DecayLights

===============
*/
void CL_DecayLights (void)
{
	int		  i;
	dlight_t *dl;
	float	  time;

	time = cl.time - cl.oldtime;
	if (time < 0)
		return;

	dl = cl_dlights;
	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		if (dl->die < cl.time || !dl->radius)
			continue;

		dl->radius -= time * dl->decay;
		if (dl->radius < 0)
			dl->radius = 0;
	}
}

/*
===============
CL_LerpPoint

Determines the fraction between the last two messages that the objects
should be put at.
===============
*/
float CL_LerpPoint (void)
{
	float f, frac;

	f = cl.mtime[0] - cl.mtime[1];

	if (!f || cls.timedemo || (sv.active && !host_netinterval))
	{
		cl.time = cl.mtime[0];
		return 1;
	}

	if (f > 0.1) // dropped packet, or start of demo
	{
		cl.mtime[1] = cl.mtime[0] - 0.1;
		f = 0.1;
	}

	frac = (cl.time - cl.mtime[1]) / f;

	if (frac < 0)
	{
		if (frac < -0.01)
			cl.time = cl.mtime[1];
		frac = 0;
	}
	else if (frac > 1)
	{
		if (frac > 1.01)
			cl.time = cl.mtime[0];
		frac = 1;
	}

	// johnfitz -- better nolerp behavior
	if (cl_nolerp.value)
		return 1;
	// johnfitz

	return frac;
}

static qboolean CL_LerpEntity (entity_t *ent, vec3_t org, vec3_t ang, float frac)
{
	float	 f, d, a;
	int		 j;
	vec3_t	 delta;
	qboolean teleported = false;
	// figure out the pos+angles of the parent
	if (ent->forcelink)
	{ // the entity was not updated in the last message
		// so move to the final spot
		VectorCopy (ent->msg_origins[0], org);
		VectorCopy (ent->msg_angles[0], ang);
	}
	else
	{ // if the delta is large, assume a teleport and don't lerp
		f = frac;
		for (j = 0; j < 3; j++)
		{
			delta[j] = ent->msg_origins[0][j] - ent->msg_origins[1][j];
			if (delta[j] > 100 || delta[j] < -100)
			{
				f = 1;			   // assume a teleportation, not a motion
				teleported = true; // johnfitz -- don't lerp teleports
			}
		}

		a = f;

		// johnfitz -- don't cl_lerp entities that will be r_lerped
		if (r_lerpmove.value && ent->lerp.movestep)
		{
			f = 1;

			// same but for angles
			if (r_lerpturn.value)
				a = 1;
		}
		// johnfitz

		// interpolate the origin and angles
		for (j = 0; j < 3; j++)
		{
			org[j] = ent->msg_origins[1][j] + f * delta[j];

			d = ent->msg_angles[0][j] - ent->msg_angles[1][j];
			if (d > 180)
				d -= 360;
			else if (d < -180)
				d += 360;
			ang[j] = ent->msg_angles[1][j] + a * d;
		}
	}
	return teleported;
}

static qboolean CL_AttachEntity (entity_t *ent, float frac)
{
	entity_t	*parent;
	vec3_t		 porg, pang;
	vec3_t		 paxis[3];
	vec3_t		 tmp, fwd, up;
	unsigned int tagent = ent->netstate.tagentity;
	int			 runaway = 0;

	while (1)
	{
		if (!tagent)
			return true; // nothing to do.
		if (runaway++ == 10 || tagent >= (unsigned int)cl.num_entities)
			return false; // parent isn't valid
		parent = &cl.entities[tagent];

		if (tagent == cl.viewentity)
			ent->eflags |= EFLAGS_EXTERIORMODEL;

		if (!parent->model)
			return false;
		if (0) // tagent < ent-cl_entities)
		{
			tagent = parent->netstate.tagentity;
			VectorCopy (parent->origin, porg);
			VectorCopy (parent->angles, pang);
		}
		else
		{
			tagent = parent->netstate.tagentity;
			CL_LerpEntity (parent, porg, pang, frac);
		}

		// FIXME: this code needs to know the exact lerp info of the underlaying model.
		// however for some idiotic reason, someone decided to figure out what should be displayed somewhere far removed from the code that deals with timing
		// so we have absolutely no way to get a reliable origin
		// in the meantime, r_lerpmove 0; r_lerpmodels 0
		// you might be able to work around it by setting the attached entity to movetype_step to match the attachee, and to avoid EF_MUZZLEFLASH.
		// personally I'm just going to call it a quakespasm bug that I cba to fix.

		// FIXME: update porg+pang according to the tag index (we don't support md3s/iqms, so we don't need to do anything here yet)

		if (parent->model && parent->model->type == mod_alias)
			pang[0] *= -1;
		AngleVectors (pang, paxis[0], paxis[1], paxis[2]);

		if (ent->model && ent->model->type == mod_alias)
			ent->angles[0] *= -1;
		AngleVectors (ent->angles, fwd, tmp, up);

		// transform the origin
		VectorMA (parent->origin, ent->origin[0], paxis[0], tmp);
		VectorMA (tmp, -ent->origin[1], paxis[1], tmp);
		VectorMA (tmp, ent->origin[2], paxis[2], ent->origin);

		// transform the forward vector
		VectorMA (vec3_origin, fwd[0], paxis[0], tmp);
		VectorMA (tmp, -fwd[1], paxis[1], tmp);
		VectorMA (tmp, fwd[2], paxis[2], fwd);
		// transform the up vector
		VectorMA (vec3_origin, up[0], paxis[0], tmp);
		VectorMA (tmp, -up[1], paxis[1], tmp);
		VectorMA (tmp, up[2], paxis[2], up);
		// regenerate the new angles.
		VectorAngles (fwd, up, ent->angles);
		if (ent->model && ent->model->type == mod_alias)
			ent->angles[0] *= -1;

		ent->eflags |= parent->netstate.eflags & (EFLAGS_VIEWMODEL | EFLAGS_EXTERIORMODEL);
	}
}

/*
===============
CL_ResetTrail
===============
*/
static void CL_ResetTrail (entity_t *ent)
{
	ent->traildelay = 1.f / MAX_PHYSICS_FREQ;
	VectorCopy (ent->origin, ent->trailorg);
}

/*
===============
CL_RocketTrail

Rate-limiting wrapper over R_RocketTrail
===============
*/
static void CL_RocketTrail (entity_t *ent, int type)
{
	ent->traildelay -= cl.time - cl.oldtime;
	if (ent->traildelay > 0.f)
		return;
	R_RocketTrail (ent->trailorg, ent->origin, type);

	ent->traildelay = q_max (0.f, ent->traildelay + 1.f / MAX_PHYSICS_FREQ);
	VectorCopy (ent->origin, ent->trailorg);
}

/*
===============
CL_RelinkEntities
===============
*/
void CL_RelinkEntities (void)
{
	entity_t *ent;
	int		  i, j;
	float	  frac, d;
	float	  bobjrotate;
	vec3_t	  oldorg;
	dlight_t *dl;
	float	  frametime;
	int		  modelflags;
	qboolean  teleported;

	// determine partial update time
	frac = CL_LerpPoint ();

	frametime = cl.time - cl.oldtime;
	if (frametime < 0)
		frametime = 0;
	if (frametime > 0.1)
		frametime = 0.1;

	CL_ReserveVisedicts ((size_t)cl_numvisedicts + (size_t)cl.num_statics + 256);
	cl_numvisedicts = 0;
	cl_ragdoll_count = 0;

	//
	// interpolate player info
	//
	for (i = 0; i < 3; i++)
		cl.velocity[i] = cl.mvelocity[1][i] + frac * (cl.mvelocity[0][i] - cl.mvelocity[1][i]);

	SCR_UpdateZoom ();

	if (cls.demoplayback)
	{
		// interpolate the angles
		for (j = 0; j < 3; j++)
		{
			d = cl.mviewangles[0][j] - cl.mviewangles[1][j];
			if (d > 180)
				d -= 360;
			else if (d < -180)
				d += 360;
			cl.viewangles[j] = cl.mviewangles[1][j] + frac * d;
		}
	}

	bobjrotate = anglemod (100 * cl.time);

	// Ordered ECS system: protocol slot order is observable through effects,
	// particle RNG and attachment resolution. Keep the renderer's entity_t
	// pointers stable and leave all mutable network state in those entities.
	uint32_t slot = 0;
	cl_network_binding_t *binding;
	while ((binding = ECS_NextComponentUntil (cl_network_world, slot + 1, (uint32_t)cl.num_entities, cl_network_binding_type, &slot)) != NULL)
	{
		i = binding->protocol_number;
		ent = binding->entity;
		if (!ent->model)
		{ // empty slot, ish.

			// ericw -- efrags are only used for static entities in GLQuake
			// ent can't be static, so this is a no-op.
			// if (ent->forcelink)
			//	R_RemoveEfrags (ent);	// just became empty
			continue;
		}
		ent->eflags = ent->netstate.eflags;

		// if the object wasn't included in the last packet, remove it
		if (ent->msgtime != cl.mtime[0])
		{
			ent->model = NULL;
			R_FreeEntityBLAS (ent);
			InvalidateTraceLineCache ();
			continue;
		}

		VectorCopy (ent->origin, oldorg);

		teleported = CL_LerpEntity (ent, ent->origin, ent->angles, frac);

		if (cl.time < cl.oldtime)
		{
			// time ran backwards (demo jump): show current state without lerping
			++ent->render_generation; /* prior cached pose belongs to future time */
			ent->lerp.prev_frame = ent->frame;
			ent->lerp.frame_change_time = 0;
			ent->lerp.snap_frames = 0;
			VectorCopy (ent->msg_origins[0], ent->lerp.prev_origin);
			VectorCopy (ent->msg_angles[0], ent->lerp.prev_angles);
			ent->lerp.move_change_time = 0;
		}

		if (ent->netstate.tagentity)
			if (!CL_AttachEntity (ent, frac))
			{
				// can't draw it if we don't know where its parent is.
				continue;
			}

		modelflags = (ent->effects >> 24) & 0xff;
		modelflags |= ent->model->flags;

		if (ent->forcelink || teleported)
			CL_ResetTrail (ent);

		// rotate binary objects locally
		if (modelflags & EF_ROTATE)
			ent->angles[1] = bobjrotate;

		if (ent->effects & EF_BRIGHTFIELD)
			R_EntityParticles (ent);

		if (ent->effects & EF_MUZZLEFLASH)
		{
			vec3_t fv, rv, uv;

			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin, dl->origin);
			dl->origin[2] += 16;
			AngleVectors (ent->angles, fv, rv, uv);

			VectorMA (dl->origin, 18, fv, dl->origin);
			dl->radius = 200 + (COM_Rand () & 31);
			dl->minlight = 32;
			dl->die = cl.time + 0.1;
			/* The flash is on for every frame until the next update: the gun smokes once for it. */
			if (ent->smoked_msgtime != ent->msgtime)
			{
				ent->smoked_msgtime = ent->msgtime;
				CL_GunSmoke (ent, i, fv);
			}

			// johnfitz -- assume muzzle flash accompanied by muzzle flare, which looks bad when lerped:
			// snap the transition into the flash frame and the one out of it
			if (r_lerpmodels.value != 2)
			{
				if (ent == &cl.entities[cl.viewentity])
				{
					// viewent frame changes are detected later in V_CalcRefdef, so the
					// transitions into and out of the flash frame both consume the counter.
					// effects keeps the flash bit until the next update overwrites it and
					// relink runs per render frame, so arm only once per server update
					if (cl.viewent.lerp.snap_msgtime != ent->msgtime)
					{
						cl.viewent.lerp.prev_frame = cl.viewent.frame;
						cl.viewent.lerp.frame_change_time = 0;
						cl.viewent.lerp.snap_frames = 2;
						cl.viewent.lerp.snap_msgtime = ent->msgtime;
					}
				}
				else
				{
					// the flash frame arrived in the same packet and was already recorded
					// at parse; snap it retroactively, the counter covers the change out
					ent->lerp.prev_frame = ent->frame;
					ent->lerp.frame_change_time = 0;
					ent->lerp.snap_frames = 1;
				}
			}
			// johnfitz
		}
		if (ent->effects & EF_BRIGHTLIGHT)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin, dl->origin);
			dl->origin[2] += 16;
			dl->radius = 400 + (COM_Rand () & 31);
			dl->die = cl.time + 0.001;
		}
		if (ent->effects & EF_DIMLIGHT)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin, dl->origin);
			dl->radius = 200 + (COM_Rand () & 31);
			dl->die = cl.time + 0.001;
		}
		if (ent->effects & EF_QEX_QUADLIGHT)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin, dl->origin);
			dl->radius = 200 + (COM_Rand () & 31);
			dl->die = cl.time + 0.001;
			dl->color[0] = 0.25f;
			dl->color[1] = 0.25f;
			dl->color[2] = 1.0f;
		}
		if (ent->effects & EF_QEX_PENTALIGHT)
		{
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin, dl->origin);
			dl->radius = 200 + (COM_Rand () & 31);
			dl->die = cl.time + 0.001;
			dl->color[0] = 1.0f;
			dl->color[1] = 0.25f;
			dl->color[2] = 0.25f;
		}

		if (cl.paused)
			;
		else if (ent->netstate.traileffectnum > 0 && ent->netstate.traileffectnum < MAX_PARTICLETYPES)
		{
			vec3_t axis[3];
			AngleVectors (ent->angles, axis[0], axis[1], axis[2]);
			PScript_ParticleTrail (oldorg, ent->origin, cl.particle_precache[ent->netstate.traileffectnum].index, frametime, i, axis, &ent->trailstate);
		}
		else if (ent->model->traileffect >= 0)
		{
			vec3_t axis[3];
			AngleVectors (ent->angles, axis[0], axis[1], axis[2]);
			PScript_ParticleTrail (oldorg, ent->origin, ent->model->traileffect, frametime, i, axis, &ent->trailstate);
		}
		else if (ent->model->flags & EF_GIB)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_BLOOD"))
				CL_RocketTrail (ent, 2);
		}
		else if (ent->model->flags & EF_ZOMGIB)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_SLIGHTBLOOD"))
				CL_RocketTrail (ent, 4);
		}
		else if (ent->model->flags & EF_TRACER)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_WIZSPIKE"))
				CL_RocketTrail (ent, 3);
		}
		else if (ent->model->flags & EF_TRACER2)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_KNIGHTSPIKE"))
				CL_RocketTrail (ent, 5);
		}
		else if (ent->model->flags & EF_ROCKET)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_ROCKET"))
				CL_RocketTrail (ent, 0);
			dl = CL_AllocDlight (i);
			VectorCopy (ent->origin, dl->origin);
			dl->radius = 200;
			dl->die = cl.time + 0.01;
		}
		else if (ent->model->flags & EF_GRENADE)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_GRENADE"))
				CL_RocketTrail (ent, 1);
		}
		else if (ent->model->flags & EF_TRACER3)
		{
			if (PScript_EntParticleTrail (oldorg, ent, "TR_VORESPIKE"))
				CL_RocketTrail (ent, 6);
		}

		ent->forcelink = false;

		if (ent->netstate.emiteffectnum > 0)
		{
			vec3_t axis[3];
			AngleVectors (ent->angles, axis[0], axis[1], axis[2]);
			if (ent->model->type == mod_alias)
				axis[0][2] *= -1; // stupid vanilla bug
			PScript_RunParticleEffectState (ent->origin, axis[0], frametime, cl.particle_precache[ent->netstate.emiteffectnum].index, &ent->emitstate);
		}
		else if (ent->model->emiteffect >= 0)
		{
			vec3_t axis[3];
			AngleVectors (ent->angles, axis[0], axis[1], axis[2]);
			if (ent->model->flags & MOD_EMITFORWARDS)
			{
				if (ent->model->type == mod_alias)
					axis[0][2] *= -1; // stupid vanilla bug
			}
			else
				VectorScale (axis[2], -1, axis[0]);
			PScript_RunParticleEffectState (ent->origin, axis[0], frametime, ent->model->emiteffect, &ent->emitstate);
			if (ent->model->flags & MOD_EMITREPLACE)
				continue;
		}

		if (i == cl.viewentity && !chase_active.value)
			continue;
		/* An explosion is fire in the smoke: the picture of one that the game puts there is not drawn as well. A thing
		 * that turns into that picture is an explosion, whether or not the game also said there was one: a barrel
		 * that is shot only turns into it. Once for each time it does. */
		if (ent->model->type == mod_sprite && CL_Smoke_Replaces () && !strcmp (ent->model->name, "progs/s_explod.spr"))
		{
			if (ent->frame <= 1 && (!ent->exploded_at || cl.time - ent->exploded_at > 0.4 || cl.time < ent->exploded_at))
			{
				ent->exploded_at = cl.time;
				CL_Smoke_Explosion (ent->origin);
			}
			continue;
		}

		CL_ReserveVisedicts ((size_t)cl_numvisedicts + 257);
		CL_CopyRagdoll (ent, i, frac);
		R_AllocateEntityBLAS (ent);
		cl_visedicts[cl_numvisedicts++] = ent;
	}

	CL_AppendECSVisuals ();
	/* Blood, a drop to an entity: drawn and lit as any model is. */
	if (CL_Blood_Count ())
	{
		CL_ReserveVisedicts ((size_t)cl_numvisedicts + CL_BLOOD_MOST);
		for (uint32_t place = 0; place < CL_BLOOD_MOST; ++place)
		{
			entity_t *drop = CL_Blood_Entity (place);
			if (drop) cl_visedicts[cl_numvisedicts++] = drop;
		}
	}
	R_UpdateEntityDlights (); // 2021 rerelease shadow casting light entities
	CL_UpdateFlashlight ();
}

int CL_GenerateRandomParticlePrecache (const char *pname)
{ // for dpp7 compat
	size_t i;
	pname = va ("%s", pname);
	for (i = 1; i < MAX_PARTICLETYPES; i++)
	{
		if (!cl.particle_precache[i].name)
		{
			cl.particle_precache[i].name = q_strdup (pname);
			cl.particle_precache[i].index = PScript_FindParticleType (cl.particle_precache[i].name);
			return i;
		}
		if (!strcmp (cl.particle_precache[i].name, pname))
			return i;
	}
	return 0;
}

/*
===============
CL_ReadFromServer

Read all incoming data from the server
===============
*/
int CL_ReadFromServer (void)
{
	int		   ret;
	extern int num_temp_entities; // johnfitz
	int		   num_beams = 0;	  // johnfitz
	int		   num_dlights = 0;	  // johnfitz
	beam_t	  *b;				  // johnfitz
	dlight_t  *l;				  // johnfitz
	int		   i;				  // johnfitz

	cl.oldtime = cl.time;
	cl.time += host_frametime;

	needs_relink = true;
	do
	{
		ret = CL_GetMessage ();
		if (ret == -1)
			Host_Error ("CL_ReadFromServer: lost server connection");
		if (!ret)
			break;

		cl.last_received_message = realtime;
		CL_ParseServerMessage ();
	} while (ret && cls.state == ca_connected);

	// Finish precaches before relinking entities and submitting rendering work.
	if (cls.signon == SIGNONS && cl.brushmodels_changed)
		CL_UpdateBrushModels ();

	if (cl_shownet.value)
		Con_Printf ("\n");

	CL_RelinkEntities ();
	needs_relink = false;
	CL_UpdateTEnts ();
	CL_Anim_Frame (); /* the poses of entities playing clips, before they are drawn */

	// johnfitz -- devstats

	// visedicts
	if (cl_numvisedicts > 256 && dev_peakstats.visedicts <= 256)
		Con_DWarning ("%i visedicts exceeds standard limit of 256.\n", cl_numvisedicts);
	dev_stats.visedicts = cl_numvisedicts;
	dev_peakstats.visedicts = q_max (cl_numvisedicts, dev_peakstats.visedicts);

	// temp entities
	if (num_temp_entities > 64 && dev_peakstats.tempents <= 64)
		Con_DWarning ("%i tempentities exceeds standard limit of 64 (max = %d).\n", num_temp_entities, MAX_TEMP_ENTITIES);
	dev_stats.tempents = num_temp_entities;
	dev_peakstats.tempents = q_max (num_temp_entities, dev_peakstats.tempents);

	// beams
	for (i = 0, b = cl_beams; i < MAX_BEAMS; i++, b++)
		if (b->model && b->endtime >= cl.time)
			num_beams++;
	if (num_beams > 24 && dev_peakstats.beams <= 24)
		Con_DWarning ("%i beams exceeded standard limit of 24 (max = %d).\n", num_beams, MAX_BEAMS);
	dev_stats.beams = num_beams;
	dev_peakstats.beams = q_max (num_beams, dev_peakstats.beams);

	// dlights
	for (i = 0, l = cl_dlights; i < MAX_DLIGHTS; i++, l++)
		if (l->die >= cl.time && l->radius)
			num_dlights++;
	if (num_dlights > 32 && dev_peakstats.dlights <= 32)
		Con_DWarning ("%i dlights exceeded standard limit of 32 (max = %d).\n", num_dlights, MAX_DLIGHTS);
	dev_stats.dlights = num_dlights;
	dev_peakstats.dlights = q_max (num_dlights, dev_peakstats.dlights);

	// johnfitz

	//
	// bring the links up to date
	//
	return 0;
}

/*
=================
CL_UpdateViewAngles

Spike: split from CL_SendCmd, to do clientside viewangle changes separately from outgoing packets.
=================
*/
void CL_AccumulateCmd (void)
{
	if (cls.signon == SIGNONS)
	{
		// basic keyboard looking
		CL_AdjustAngles ();

		// accumulate movement from other devices
		IN_Move (&cl.pendingcmd);
	}

	cl.pendingcmd.seconds = cl.mtime[0] - cl.pendingcmd.servertime;
}

/*
=================
CL_SendCmd
=================
*/
void CL_SendCmd (void)
{
	usercmd_t cmd;

	if (cls.state != ca_connected)
		return;

	// get basic movement from keyboard
	CL_BaseMove (&cmd);

	// allow mice or other external controllers to add to the move
	cmd.forwardmove += cl.pendingcmd.forwardmove + cl.pendingcmd.forwardmove_accumulator;
	cmd.sidemove += cl.pendingcmd.sidemove + cl.pendingcmd.sidemove_accumulator;
	cmd.upmove += cl.pendingcmd.upmove + cl.pendingcmd.upmove_accumulator;
	cmd.sequence = cl.movemessages;
	cmd.servertime = cl.time;
	cmd.seconds = cmd.servertime - cl.pendingcmd.servertime;

	CL_FinishMove (&cmd);

	if (cls.signon == SIGNONS)
		CL_SendMove (&cmd); // send the unreliable message
	else
		CL_SendMove (NULL);
	memset (&cl.pendingcmd, 0, sizeof (cl.pendingcmd));
	cl.pendingcmd.servertime = cmd.servertime;

	if (cls.demoplayback)
	{
		SZ_Clear (&cls.message);
		return;
	}

	// send the reliable message
	if (!cls.message.cursize)
		return; // no message at all

	if (!NET_CanSendMessage (cls.netcon))
	{
		Con_DPrintf ("CL_SendCmd: can't send\n");
		return;
	}

	if (NET_SendMessage (cls.netcon, &cls.message) == -1)
		Host_Error ("CL_SendCmd: lost server connection");

	SZ_Clear (&cls.message);
}

/*
=============
CL_Tracepos_f -- johnfitz

display impact point of trace along VPN
=============
*/
void CL_Tracepos_f (void)
{
	vec3_t v, w;

	if (cls.state != ca_connected)
		return;

	VectorMA (r_refdef.vieworg, 8192.0, vpn, v);
	TraceLine (r_refdef.vieworg, v, w);

	if (VectorLength (w) == 0)
		Con_Printf ("Tracepos: trace didn't hit anything\n");
	else
		Con_Printf ("Tracepos: (%i %i %i)\n", (int)w[0], (int)w[1], (int)w[2]);
}

/*
=============
CL_Viewpos_f -- johnfitz

display client's position and angles
=============
*/
void CL_Viewpos_f (void)
{
	if (cls.state != ca_connected)
		return;
	/* While a map loads the player's entity may not exist yet: its memory is
	 * only there once the server names it. */
	if (!cl.entities || cl.viewentity < 0 || cl.viewentity >= cl.num_entities)
	{
		Con_Printf ("viewpos: not in a level yet\n");
		return;
	}
#if 0
	//camera position
	Con_Printf ("Viewpos: (%i %i %i) %i %i %i\n",
		(int)r_refdef.vieworg[0],
		(int)r_refdef.vieworg[1],
		(int)r_refdef.vieworg[2],
		(int)r_refdef.viewangles[PITCH],
		(int)r_refdef.viewangles[YAW],
		(int)r_refdef.viewangles[ROLL]);
#else
	char buf[256];
	// player position
	q_snprintf (
		buf, sizeof (buf), "(%i %i %i) %i %i %i", (int)cl.entities[cl.viewentity].origin[0], (int)cl.entities[cl.viewentity].origin[1],
		(int)cl.entities[cl.viewentity].origin[2], (int)cl.viewangles[PITCH], (int)cl.viewangles[YAW], (int)cl.viewangles[ROLL]);

	// player position
	Con_SafePrintf ("Viewpos: %s\n", buf);

	if (Cmd_Argc () >= 2 && !q_strcasecmp (Cmd_Argv (1), "copy"))
	{
		SDL_SetClipboardText (buf);
	}
#endif
}

/*
===============
CL_Viewpos_Completion_f -- tab completion for the viewpos command
===============
*/
static void CL_Viewpos_Completion_f (const char *partial)
{
	if (Cmd_Argc () != 2)
		return;
	Con_AddToTabList ("copy", partial, NULL);
}

static void CL_ServerExtension_FullServerinfo_f (void)
{
	const char *newserverinfo = Cmd_Argv (1);
	memcpy (cl.serverinfo, newserverinfo, sizeof (cl.serverinfo)); // just replace it
}
static void CL_ServerExtension_ServerinfoUpdate_f (void)
{
	const char *newserverkey = Cmd_Argv (1);
	const char *newservervalue = Cmd_Argv (2);
	Info_SetKey (cl.serverinfo, sizeof (cl.serverinfo), newserverkey, newservervalue);
}

static void CL_UserinfoChanged (scoreboard_t *sb)
{
	char tmp[64];
	int	 colors;
	Info_GetKey (sb->userinfo, "name", sb->name, sizeof (sb->name));

	Info_GetKey (sb->userinfo, "topcolor", tmp, sizeof (tmp));
	colors = (strtoul (tmp, NULL, 0) & 0xf) << 4;
	Info_GetKey (sb->userinfo, "bottomcolor", tmp, sizeof (tmp));
	colors |= strtoul (tmp, NULL, 0) & 0xf;

	if (colors != sb->colors)
	{
		sb->colors = colors;
		R_TranslateNewPlayerSkin (sb - cl.scores);
	}
}
static void CL_ServerExtension_FullUserinfo_f (void)
{
	int			slot = atoi (Cmd_Argv (1));
	const char *newserverinfo = Cmd_Argv (2);
	if (slot < cl.maxclients)
	{
		scoreboard_t *sb = &cl.scores[slot];
		strncpy (sb->userinfo, newserverinfo, sizeof (sb->userinfo) - 1); // just replace it
		CL_UserinfoChanged (sb);
	}
}
static void CL_ServerExtension_UserinfoUpdate_f (void)
{
	int			slot = atoi (Cmd_Argv (1));
	const char *newserverkey = Cmd_Argv (2);
	const char *newservervalue = Cmd_Argv (3);
	if (slot < cl.maxclients)
	{
		scoreboard_t *sb = &cl.scores[slot];
		Info_SetKey (sb->userinfo, sizeof (sb->userinfo), newserverkey, newservervalue);
		CL_UserinfoChanged (sb);
	}
}

static void SV_DecodeUserInfo (client_t *client)
{
	char tmp[64];
	int	 top, bot;

	// figure out the player's colours
	Info_GetKey (client->userinfo, "topcolor", tmp, sizeof (tmp));
	top = atoi (tmp) & 15;
	if (top > 13)
		top = 13;
	Info_GetKey (client->userinfo, "bottomcolor", tmp, sizeof (tmp));
	bot = atoi (tmp) & 15;
	if (bot > 13)
		bot = 13;
	// update their entity
	client->edict->v.team = bot + 1;
	client->colors = (top << 4) | bot;

	// pick out a name and try to clean it up a little.
	Info_GetKey (client->userinfo, "name", tmp, sizeof (tmp));

	if (!*tmp)
		q_strlcpy (tmp, "unnamed", sizeof (tmp));

	if (strcmp (client->name, tmp) != 0)
	{ // name changed.
		if (client->name[0] && strcmp (client->name, "unconnected"))
			Con_DPrintf ("\"%s\" renamed to \"%s\"\n", client->name, tmp);
		q_strlcpy (client->name, tmp, sizeof (client->name));

		client->edict->v.netname = PR_SetEngineString (client->name);
	}
}
void SV_UpdateInfo (int edict, const char *keyname, const char *value)
{
	char oldvalue[1024];

	char	   *info;
	size_t		infosize;
	const char *pre;
	client_t   *infoplayer = NULL;

	if (!edict)
	{
		cvar_t *var = Cvar_FindVar (keyname);
		if (var && var->flags & CVAR_SERVERINFO)
		{
			Cvar_Set (var->name, value);
			return;
		}
		info = svs.serverinfo;
		infosize = sizeof (svs.serverinfo);
		pre = "//svi ";
	}
	else if (edict <= svs.maxclients)
	{
		edict -= 1;
		infoplayer = &svs.clients[edict];
		info = infoplayer->userinfo;
		infosize = sizeof (infoplayer->userinfo);
		pre = va ("//ui %i", edict);
	}
	else
		return;

	Info_GetKey (info, keyname, oldvalue, sizeof (oldvalue));

	if (strcmp (value, oldvalue))
	{
		// its changed. actually broadcast it.
		Info_SetKey (info, infosize, keyname, value);

		if (infoplayer)
			SV_DecodeUserInfo (infoplayer);

		if (*keyname == '_' || !sv.active)
			return; // underscore means private (user) keys. these are not networked to clients.

		Info_GetKey (info, keyname, oldvalue, sizeof (oldvalue));
		value = oldvalue;

		for (client_t *current_client = svs.clients; current_client < svs.clients + svs.maxclients; current_client++)
		{
			if (current_client->active)
			{
				if (current_client->protocol_pext2 & PEXT2_PREDINFO)
				{
					MSG_WriteByte (&current_client->message, svc_stufftext);
					MSG_WriteString (&current_client->message, va ("%s \"%s\" \"%s\"\n", pre, keyname, value));
				}
				else if (infoplayer && !strcmp (keyname, "name"))
				{
					MSG_WriteByte (&current_client->message, svc_updatename);
					MSG_WriteByte (&current_client->message, edict);
					MSG_WriteString (&current_client->message, value);
				}
				else if (infoplayer && (!strcmp (keyname, "topcolor") || !strcmp (keyname, "bottomcolor")))
				{
					MSG_WriteByte (&current_client->message, svc_updatecolors);
					MSG_WriteByte (&current_client->message, edict);
					MSG_WriteByte (&current_client->message, infoplayer->colors);
				}
			}
		}
	}
}

static void CL_ServerExtension_Ignore_f (void)
{
	Con_DPrintf2 ("Ignoring stufftext: %s\n", Cmd_Argv (0));
}

static void CL_LegacyColor_f (void)
{
	// spike -- code to handle the legacy _cl_color cvar (we now use separate qw-style topcolor/bottomcolor userinfo cvars)
	int col = atoi (Cmd_Argv (1));
	Cvar_SetValue ("topcolor", (col >> 4) & 0xf);
	Cvar_SetValue ("bottomcolor", (col >> 0) & 0xf);
}

/*
=================
V_Water_f
=================
*/
static void V_Water_f (void)
{
	if (Cmd_Argc () < 2)
		return;
	cl.forceunderwater = atoi (Cmd_Argv (1));
}

/*
=================
CL_Init
=================
*/
void CL_Init (void)
{
	SZ_Alloc (&cls.message, 1024);

	CL_InitInput ();
	CL_InitTEnts ();

	cmd_function_t *cmd;

	Cvar_RegisterVariable (&cl_name);
	Cvar_RegisterVariable (&cl_topcolor);
	Cvar_RegisterVariable (&cl_bottomcolor);
	Cmd_AddCommand ("_cl_color", CL_LegacyColor_f); // for loading vanilla configs (we have separate qw-style topcolor/bottomcolor userinfo cvars instead)
	Cvar_RegisterVariable (&cl_upspeed);
	Cvar_RegisterVariable (&cl_forwardspeed);
	Cvar_RegisterVariable (&cl_backspeed);
	Cvar_RegisterVariable (&cl_sidespeed);
	Cvar_RegisterVariable (&cl_movespeedkey);
	Cvar_RegisterVariable (&cl_yawspeed);
	Cvar_RegisterVariable (&cl_pitchspeed);
	Cvar_RegisterVariable (&cl_anglespeedkey);
	Cvar_RegisterVariable (&cl_shownet);
	Cvar_RegisterVariable (&cl_nolerp);
	Cvar_RegisterVariable (&lookspring);
	Cvar_RegisterVariable (&lookstrafe);
	Cvar_RegisterVariable (&sensitivity);

	Cvar_RegisterVariable (&cl_alwaysrun);

	Cvar_RegisterVariable (&m_pitch);
	Cvar_RegisterVariable (&m_yaw);
	Cvar_RegisterVariable (&m_forward);
	Cvar_RegisterVariable (&m_side);

	Cvar_RegisterVariable (&cfg_unbindall);

	Cvar_RegisterVariable (&cl_maxpitch); // johnfitz -- variable pitch clamping
	Cvar_RegisterVariable (&cl_minpitch); // johnfitz -- variable pitch clamping

	Cvar_RegisterVariable (&cl_startdemos);
	Cvar_RegisterVariable (&cl_startmenu);
	Cvar_RegisterVariable (&cl_confirmquit);

	Cmd_AddCommand ("entities", CL_PrintEntities_f);
	Cvar_RegisterVariable (&cl_flashlight);
	Cvar_RegisterVariable (&cl_flashlight_radius);
	Cvar_RegisterVariable (&cl_flashlight_cone);
	Cvar_RegisterVariable (&cl_flashlight_intensity);
	Cvar_RegisterVariable (&cl_flashlight_bob);
	Cvar_RegisterVariable (&cl_flashlight_waver);
	Cvar_RegisterVariable (&cl_flashlight_hotspot);
	Cvar_RegisterVariable (&cl_flashlight_corona);
	Cvar_RegisterVariable (&cl_flashlight_spill);
	Cvar_RegisterVariable (&cl_flashlight_corona_light);
	Cvar_RegisterVariable (&cl_flashlight_battery);
	Cvar_RegisterVariable (&cl_flashlight_recharge);
	Cmd_AddCommand ("flashlight", CL_Flashlight_f);
	CL_Blood_Init ();
	CL_Smoke_Init ();
	R_Flare_Init ();
	R_Post_Init ();
	Cmd_AddCommand ("ecs_visual_stats", CL_ECSVisualStats_f);
	Cmd_AddCommand ("disconnect", CL_Disconnect_f);
	Cmd_AddCommand ("record", CL_Record_f);
	Cmd_AddCommand ("stop", CL_Stop_f);
	Cmd_AddCommand ("playdemo", CL_PlayDemo_f);
	Cmd_AddCommand ("timedemo", CL_TimeDemo_f);
	Cmd_AddCommand ("seek", CL_Seek_f);

	Cmd_AddCommand ("tracepos", CL_Tracepos_f);		// johnfitz
	cmd = Cmd_AddCommand ("viewpos", CL_Viewpos_f); // johnfitz
	if (cmd)
		cmd->completion = CL_Viewpos_Completion_f;

	// spike -- serverinfo stuff
	Cmd_AddCommand_ServerCommand ("fullserverinfo", CL_ServerExtension_FullServerinfo_f);
	Cmd_AddCommand_ServerCommand ("svi", CL_ServerExtension_ServerinfoUpdate_f);

	// spike -- userinfo stuff
	Cmd_AddCommand_ServerCommand ("fui", CL_ServerExtension_FullUserinfo_f);
	Cmd_AddCommand_ServerCommand ("ui", CL_ServerExtension_UserinfoUpdate_f);

	Cmd_AddCommand_ServerCommand ("paknames", CL_ServerExtension_Ignore_f);		 // package names in use by the server (including gamedir+extension)
	Cmd_AddCommand_ServerCommand ("paks", CL_ServerExtension_Ignore_f);			 // provides hashes to go with the paknames list
	Cmd_AddCommand_ServerCommand ("wps", CL_ServerExtension_Ignore_f);			 // ktx/cspree weapon stats
	Cmd_AddCommand_ServerCommand ("it", CL_ServerExtension_Ignore_f);			 // cspree item timers
	Cmd_AddCommand_ServerCommand ("tinfo", CL_ServerExtension_Ignore_f);		 // ktx team info
	Cmd_AddCommand_ServerCommand ("exectrigger", CL_ServerExtension_Ignore_f);	 // spike
	Cmd_AddCommand_ServerCommand ("csqc_progname", CL_ServerExtension_Ignore_f); // spike
	Cmd_AddCommand_ServerCommand ("csqc_progsize", CL_ServerExtension_Ignore_f); // spike
	Cmd_AddCommand_ServerCommand ("csqc_progcrc", CL_ServerExtension_Ignore_f);	 // spike
	Cmd_AddCommand_ServerCommand ("cl_fullpitch", CL_ServerExtension_Ignore_f);	 // spike
	Cmd_AddCommand_ServerCommand ("pq_fullpitch", CL_ServerExtension_Ignore_f);	 // spike

	Cmd_AddCommand_ServerCommand ("cl_serverextension_download", CL_ServerExtension_Ignore_f); // spike
	Cmd_AddCommand_ServerCommand ("cl_downloadbegin", CL_ServerExtension_Ignore_f);			   // spike
	Cmd_AddCommand_ServerCommand ("cl_downloadfinished", CL_ServerExtension_Ignore_f);		   // spike

	Cmd_AddCommand_ServerCommand ("v_water", V_Water_f);
}
