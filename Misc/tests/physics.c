// Headless server physics. Run with meson test -C <build> --suite physics.
// The fixture uses the real tick, QuakeC interpreter and collision code.
#include "physics.h"
#undef main

func_t	 qc_idle, qc_callback;
float	*qc_actions, *qc_steps, *qc_blocks;
edict_t *player, *lift, *passenger;
qmodel_t models[4];
int		 calls;

static qmodel_t *TestModel (int index)
{
	return &models[index];
}

// The point hull tests a monster's footing at its corners. The expanded
// hulls test its whole body, which may overlap two adjacent brushes.
static void InitLiftHulls (void)
{
	static mclipnode_t	clips[6];
	static mplane_t		planes[3][6];
	static const vec3_t mins[] = {{0, 0, 0}, {-16, -16, -24}, {-32, -32, -24}};
	static const vec3_t maxs[] = {{0, 0, 0}, {16, 16, 32}, {32, 32, 64}};
	qmodel_t		   *model = &models[1];
	model->mins[0] = model->mins[1] = -128;
	model->mins[2] = -16;
	model->maxs[0] = model->maxs[1] = 128;
	for (int i = 0; i < 6; ++i)
	{
		clips[i].planenum = i;
		clips[i].children[i & 1] = CONTENTS_EMPTY;
		clips[i].children[1 - (i & 1)] = i == 5 ? CONTENTS_SOLID : i + 1;
	}
	for (int h = 0; h < 3; ++h)
	{
		hull_t *hull = &model->hulls[h];
		hull->clipnodes = clips;
		hull->planes = planes[h];
		hull->lastclipnode = 5;
		VectorCopy (mins[h], hull->clip_mins);
		VectorCopy (maxs[h], hull->clip_maxs);
		for (int i = 0; i < 6; ++i)
		{
			const int axis = i / 2;
			planes[h][i].type = axis;
			planes[h][i].normal[axis] = 1;
			planes[h][i].dist = (i & 1) ? model->mins[axis] - maxs[h][axis] : model->maxs[axis] - mins[h][axis];
		}
	}
}

// A raised half on the positive X side of the same brush. This is
// either a walkable step or the inside wall of a cable car.
static void InitSteppedLift (int index, float height, const vec3_t offset, float width)
{
	static mclipnode_t clips[8];
	static mplane_t	   planes[2][3][8];
	qmodel_t		  *model = &models[index];
	*model = models[1];
	model->maxs[2] = height;
	model->mins[0] = -width;
	VectorAdd (model->mins, offset, model->mins);
	VectorAdd (model->maxs, offset, model->maxs);
	memcpy (clips, model->hulls[0].clipnodes, 6 * sizeof (*clips));
	clips[4].children[0] = 6;
	clips[6] = (mclipnode_t){6, {7, CONTENTS_EMPTY}};
	clips[7] = (mclipnode_t){7, {CONTENTS_EMPTY, CONTENTS_SOLID}};
	for (int i = 0; i < 3; ++i)
	{
		hull_t	 *hull = &model->hulls[i];
		mplane_t *face = planes[index - 2][i];
		memcpy (face, hull->planes, 6 * sizeof (mplane_t));
		face[1].dist = -width - hull->clip_maxs[0];
		face[6] = face[0];
		face[6].dist = -hull->clip_maxs[0];
		face[7] = face[4];
		face[7].dist += height;
		for (int j = 0; j < 8; ++j)
			face[j].dist += offset[face[j].type];
		hull->clipnodes = clips;
		hull->planes = face;
		hull->lastclipnode = 7;
	}
}

// #149 and #170 Use the real host_maxfps callback to verify high and
// uncapped render rates keep the server tick near 72 Hz.
static void TestServerRate (void)
{
	extern float  host_netinterval;
	extern cvar_t host_maxfps;
	Cvar_SetQuick (&host_maxfps, "60");
	CHECK (host_netinterval == 0);
	Cvar_SetQuick (&host_maxfps, "144");
	CHECK (fabs (host_netinterval - 1.0 / HOST_NETITERVAL_FREQ) < 1e-8);
	Cvar_SetQuick (&host_maxfps, "0");
	CHECK (fabs (host_netinterval - 1.0 / HOST_NETITERVAL_FREQ) < 1e-8);
}

// Peril mountain s17. The gondola climbs faster than stair smoothing.
// Feed snapshots without a local server and render twice per tick.
static void TestGondolaView (void)
{
	static entity_t entities[5];
	static qmodel_t model;
	InitSteppedLift (2, 12, vec3_origin, 128);
	model.type = mod_alias;
	model.emiteffect = model.traileffect = -1;
	models[2].emiteffect = models[2].traileffect = -1;
	sv.active = false;
	cl.entities = entities;
	cl.num_entities = cl.max_edicts = countof (entities);
	cl.viewentity = 3;
	cl.onground = true;
	cl.stats[STAT_VIEWHEIGHT] = 22;
	cl.stats[STAT_HEALTH] = 100;
	cl.time = cl.mtime[0] = 1;
	memset (entities, 0, sizeof (entities));
	for (int i = 1; i < cl.num_entities; ++i)
		entities[i].model = i == cl.viewentity ? &model : &models[2];
	for (int tick = 0; tick < 72; ++tick)
	{
		const float z = tick * host_frametime * 105.902771;
		cl.mtime[1] = cl.mtime[0];
		cl.mtime[0] += host_frametime;
		for (int i = 1; i < cl.num_entities; ++i)
		{
			entities[i].msgtime = cl.mtime[0];
			VectorCopy (entities[i].msg_origins[0], entities[i].msg_origins[1]);
			entities[i].msg_origins[0][0] = tick * host_frametime * 169.660263;
			entities[i].msg_origins[0][2] = z;
		}
		// The first brush passes below the rider. The other two meet at
		// a seam and must contribute their displacement only once.
		entities[1].msg_origins[0][2] -= 4 + tick * 0.25f;
		entities[2].msg_origins[0][1] = -128;
		entities[4].msg_origins[0][1] = 128;
		// Cross the step at x = -16 in the expanded player hull.
		entities[3].msg_origins[0][0] += tick < 36 ? -17 : -15;
		entities[3].msg_origins[0][2] += 24 + DIST_EPSILON + (tick < 36 ? 0 : 12);

		// Starting a recording mid-ride resets the delta stream.
		if (tick == 0 || tick == 18)
			for (int i = 1; i < cl.num_entities; ++i)
			{
				entities[i].forcelink = true;
				VectorCopy (entities[i].msg_origins[0], entities[i].msg_origins[1]);
				VectorCopy (entities[i].msg_origins[0], entities[i].origin);
			}
		for (int frame = 1; frame <= 2; ++frame)
		{
			cl.oldtime = cl.time;
			cl.time = cl.mtime[1] + host_frametime * frame / 2;
			CL_RelinkEntities ();
			V_SetupFrame ();
			const double step = CLAMP (0.0, (tick - 36 + frame * 0.5) * host_frametime * 80, 12.0);
			const double eye = entities[2].origin[2] + 24 + DIST_EPSILON + 22 + step;
			CHECK (cl.onground && fabs (r_refdef.vieworg[2] - eye - 1.0 / 32) < 0.001);
			CHECK (fabs (cl.viewent.origin[2] - eye) < 0.001);
		}
	}
}

// #256, #309, #953. Parse a real FitzQuake step update, then render
// several times between messages. Later finish hints for an unchanged
// frame must not restart either the pose or the movement.
static void TestInterpolation (void)
{
	extern cvar_t r_lerpmodels, r_lerpmove;
	extern float  CL_LerpPoint (void);
	r_lerpmodels.value = r_lerpmove.value = 1;
	static entity_t entities[2];
	static qmodel_t model;
	cl.entities = entities;
	cl.num_entities = cl.max_edicts = countof (entities);
	entity_t *ent = &entities[1];
	ent->model = cl.model_precache[1] = &model;
	ent->baseline.modelindex = 1;
	cl.protocol = PROTOCOL_FITZQUAKE;
	ent->msgtime = cl.mtime[1] = 1.0 - 1.0 / 72;
	cl.mtime[0] = 1;
	cl.time = 1.0 - 1.0 / 144;
	sv.active = true;
	CHECK (fabs (CL_LerpPoint () - 0.5) < 0.00001);
	sv.active = false;
	const double start = cl.time;
	byte		 packet[32];
	net_message = (sizebuf_t){.data = packet, .maxsize = sizeof (packet)};
	MSG_WriteByte (&net_message, U_SIGNAL | U_MOREBITS | U_STEP | U_FRAME | U_ORIGIN1);
	MSG_WriteByte (&net_message, U_EXTEND1 >> 8);
	MSG_WriteByte (&net_message, U_LERPFINISH >> 16);
	MSG_WriteByte (&net_message, 1); // entity
	MSG_WriteByte (&net_message, 1); // frame
	MSG_WriteCoord (&net_message, 10, 0);
	MSG_WriteByte (&net_message, 13); // finish in 13/255 seconds
	CL_ParseServerMessage ();
	aliashdr_t *header = Mem_Alloc (sizeof (*header) + sizeof (header->frames[0]));
	header->numposes = header->numframes = 2;
	header->frames[0].numposes = header->frames[1].numposes = 1;
	header->frames[1].firstpose = 1;
	for (int i = 0; i <= 8; i++)
	{
		cl.time = start + i / 144.0;
		if (i == 2)
		{
			cl.mtime[1] = cl.mtime[0];
			cl.mtime[0] += 1.0 / 72;
			packet[net_message.cursize - 1] = 10;
			CL_ParseServerMessage ();
		}
		vec3_t	   pos, angles;
		lerpdata_t pose;
		R_GetEntityLerpedTransform (ent, pos, angles);
		R_SetupAliasFrame (ent, header, &pose);
		const double blend = q_min (1.0, (cl.time - start) * 255 / 13);
		CHECK (fabs (pos[0] - 10 * blend) < 0.0001);
		CHECK (pose.pose1 == 0 && pose.pose2 == 1 && fabs (pose.blend - blend) < 0.0001);
	}
	// #309 The local FTE path sends a pendulum's changing think interval
	// in milliseconds plus one. Reverse direction and time each half pose.
	cl.protocol_pext2 = PEXT2_REPLACEMENTDELTAS;
	ent->update_type = true;
	ent->netstate.modelindex = 1;
	const int intervals[] = {40, 80, 50};
	for (int i = 0; i < countof (intervals); ++i)
	{
		const int frame = i & 1;
		cl.time = cl.mtime[0] + (i ? intervals[i - 1] : 50) / 1000.0;
		SZ_Clear (&net_message);
		MSG_WriteByte (&net_message, svcfte_updateentities);
		MSG_WriteFloat (&net_message, cl.time);
		MSG_WriteShort (&net_message, 1);
		MSG_WriteLong (&net_message, UF_FRAME | UF_EXTEND1 | UF_EXTEND2 | UF_EXTEND3 | UF_UNUSED2);
		MSG_WriteByte (&net_message, frame);
		MSG_WriteShort (&net_message, intervals[i] + 1);
		MSG_WriteShort (&net_message, 0);
		CL_ParseServerMessage ();
		cl.time += intervals[i] / 2000.0;
		lerpdata_t pose;
		R_SetupAliasFrame (ent, header, &pose);
		CHECK (pose.pose1 == 1 - frame && pose.pose2 == frame && fabs (pose.blend - 0.5) < 0.0001);
	}
	Mem_Free (header);

	// #390 Two consecutive FTE updates can have the same timestamp
	// when sv_freezenonclients freezes the clock. Still move the client.
	for (int i = 1; i <= 2; ++i)
	{
		SZ_Clear (&net_message);
		MSG_WriteByte (&net_message, svcfte_updateentities);
		MSG_WriteFloat (&net_message, 2);
		MSG_WriteShort (&net_message, 1);
		MSG_WriteByte (&net_message, UF_ORIGINZ);
		MSG_WriteCoord (&net_message, 16 * i, 0);
		MSG_WriteShort (&net_message, 0);
		CL_ParseServerMessage ();
		CHECK (ent->msgtime == 2 && ent->msg_origins[0][2] == 16 * i);
	}
	net_message = (sizebuf_t){0};
}

func_t TestFunction (const char *name)
{
	const dfunction_t *fn = ED_FindFunction (name);
	CHECK (fn && fn->first_statement > 0);
	return (func_t)(fn - qcvm->functions);
}

float *TestFloat (const char *name)
{
	const ddef_t *def = ED_FindGlobal (name);
	CHECK (def && (def->type & ~DEF_SAVEGLOBAL) == ev_float);
	return &G_FLOAT (def->ofs);
}

void SetHook (builtin_t hook)
{
	const dfunction_t *fn = ED_FindFunction ("test_hook");
	CHECK (fn && fn->first_statement < 0 && -fn->first_statement < qcvm->numbuiltins);
	qcvm->builtins[-fn->first_statement] = hook;
}

// Give the normal loader a one-file memory pack, isolated from installed games.
static void InitTestProgs (void)
{
	extern const byte physics_progs[];
	extern const int  physics_progs_size;
	packfile_t		  file = {.name = "progs.dat", .filelen = physics_progs_size};
	pack_t			  pack = {.numfiles = 1, .files = &file};
	searchpath_t	  path = {.pack = &pack};
	PR_Init ();
	PR_SwitchQCVM (&sv.qcvm);
	Sys_MemFileOpenRead (physics_progs, physics_progs_size, &pack.handle);
	com_searchpaths = &path;
	CHECK (PR_LoadProgs (file.name, false, PROGHEADER_CRC, pr_ssqcbuiltins, pr_ssqcnumbuiltins));
	com_searchpaths = NULL;
	Sys_FileClose (pack.handle);
	qc_idle = TestFunction ("PlayerPreThink");
	qc_callback = TestFunction ("callback");
	qc_actions = TestFloat ("actions");
	qc_steps = TestFloat ("steps");
	qc_blocks = TestFloat ("blocks");
}

static void InitWorld (void)
{
	static mclipnode_t empty;
	static mplane_t	   plane;
	static mnode_t	   node;

	Mem_Init ();
	Sys_FileInit ();
	extern void Host_InitLocal (void);
	Cmd_Init ();
	Cvar_Init ();
	Host_InitLocal ();
	TestServerRate ();
	InitTestProgs ();
	ED_AllocStorage (2052, 0);
	plane.normal[2] = 1;
	plane.type = 2;
	node.contents = CONTENTS_SOLID; // no visibility leaves to link
	models[0].type = models[1].type = mod_brush;
	models[0].nodes = models[1].nodes = &node;
	empty.children[0] = empty.children[1] = CONTENTS_EMPTY;
	for (int i = 0; i < 3; ++i)
	{
		models[0].hulls[i].planes = &plane;
		models[0].hulls[i].clipnodes = &empty;
	}
	InitLiftHulls ();
	const vec3_t wall = {-8438, -1512, -5920};
	InitSteppedLift (2, 12, vec3_origin, 128);
	InitSteppedLift (3, 80, wall, 330);
	sv.sound_precache[1] = "demon/dland2.wav";
	qcvm->worldmodel = &models[0];
	qcvm->GetModel = TestModel;
	svs.clients->active = svs.clients->knowntoqc = true;
	sv_maxvelocity.value = 2000;
	pr_checkextension.value = 1;
}

void ResetWorld (void)
{
	SV_ClearWorld ();
	qcvm->time = 1;
	pr_global_struct->frametime = host_frametime;
	qcvm->num_edicts = 0;
	qcvm->free_list.size = 0;
	pr_global_struct->PlayerPreThink = pr_global_struct->PlayerPostThink = qc_idle;
	sv_gameplayfix_elevators.value = 3;
	sv_gravity.value = 800;
	passenger = NULL;
	calls = 0;
	*qc_actions = *qc_steps = *qc_blocks = 0;

	edict_t *world = ED_Alloc ();
	world->v.movetype = MOVETYPE_PUSH;
	world->v.solid = SOLID_BSP;
	player = sv_player = svs.clients->edict = ED_Alloc ();
}

void InitLift (edict_t *part, float x, float z)
{
	part->v.modelindex = 1;
	part->v.movetype = MOVETYPE_PUSH;
	part->v.solid = SOLID_BSP;
	part->v.nextthink = 10;
	part->v.origin[0] = x;
	part->v.origin[2] = z;
	VectorCopy (models[1].mins, part->v.mins);
	VectorCopy (models[1].maxs, part->v.maxs);
	VectorSubtract (part->v.maxs, part->v.mins, part->v.size);
	SV_LinkEdict (part, false);
}

void ResetRide (void)
{
	ResetWorld ();
	lift = ED_Alloc ();
	InitLift (lift, 0, 0);
	lift->v.velocity[0] = 100;
	player->v.movetype = MOVETYPE_WALK;
	player->v.solid = SOLID_SLIDEBOX;
	player->v.mins[0] = player->v.mins[1] = -16;
	player->v.maxs[0] = player->v.maxs[1] = 16;
	player->v.mins[2] = -24;
	player->v.maxs[2] = 32;
	VectorSubtract (player->v.maxs, player->v.mins, player->v.size);
	player->v.origin[2] = 24 + DIST_EPSILON;
	player->v.flags = FL_ONGROUND;
	player->v.groundentity = EDICT_TO_PROG (lift);
	SV_LinkEdict (player, false);
}

// #936 Both strafe commands exceed the vanilla server limit. Forward
// movement is the control where Always Run and the speed key do matter.
static void TestMovementSpeed (void)
{
	extern kbutton_t in_moveright, in_forward;
	extern cvar_t	 sv_maxspeed, sv_accelerate, sv_friction, sv_stopspeed;
	cvar_t			*defaults[] = {&cl_forwardspeed, &cl_sidespeed, &cl_movespeedkey, &sv_maxspeed, &sv_accelerate, &sv_friction, &sv_stopspeed};
	for (int i = 0; i < countof (defaults); ++i)
		defaults[i]->value = (float)atof (defaults[i]->string);

	cls.signon = SIGNONS;
	host_client = svs.clients;
	for (int settings = 0; settings < 8; ++settings)
	{
		ResetRide ();
		player->v.health = 100;
		const int strafe = settings & 1;
		in_moveright.state = strafe;
		in_forward.state = !strafe;
		in_speed.state = (settings >> 1) & 1;
		cl_alwaysrun.value = settings >> 2;
		const qboolean run = in_speed.state != cl_alwaysrun.value;
		CL_BaseMove (&host_client->cmd);
		CHECK (host_client->cmd.sidemove == (strafe ? (run ? 700 : 350) : 0));
		CHECK (host_client->cmd.forwardmove == (strafe ? 0 : (run ? 400 : 200)));
		for (int tick = 0; tick < 16; ++tick)
			SV_ClientThink ();
		CHECK (fabs (VectorLength (player->v.velocity) - (strafe || run ? 320 : 200)) < 0.001);
	}
	in_moveright.state = in_forward.state = in_speed.state = 0;
	cls.signon = 0;
	host_client = NULL;
}

static void TestMatrix (void (*test) (void))
{
	for (int settings = 0; settings < 8; ++settings)
		for (int rate = 60; rate <= 72; rate += 12)
		{
			host_frametime = 1.0 / rate;
			sv_fastpushmove.value = (settings & 1) != 0;
			sv_analyticphysics.value = (settings & 2) != 0;
			sv_fte_recursivehullckeck.value = (settings & 4) != 0;
			test ();
		}
}

int main (int argc, char **argv)
{
	InitWorld ();
	host_frametime = 1.0 / 72;
	CHECK (argc == 2);
	if (!strcmp (argv[1], "pushers"))
		TestMatrix (TestPushers);
	else if (!strcmp (argv[1], "physics-saves"))
		TestMatrix (TestSaves);
	else if (!strcmp (argv[1], "physics-collision"))
		TestMatrix (TestCollision);
	else if (!strcmp (argv[1], "physics-rogue"))
		TestRogue ();
	else if (!strcmp (argv[1], "physics-sections"))
		TestSectionCounts ();
	else if (!strcmp (argv[1], "physics-client"))
	{
		TestMatrix (TestRiderInterpolation);
		TestMatrix (TestGondolaView);
		cls.demoplayback = true;
		TestMatrix (TestGondolaView);
		cls.demoplayback = false;
		TestMovementSpeed ();
		TestInterpolation ();
	}
	else
		return 1;
	PR_ClearProgs (qcvm);
	return 0;
}
