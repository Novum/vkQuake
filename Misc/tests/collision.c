#include "physics.h"

extern cvar_t sv_freezenonclients, sv_gameplayfix_setmodelrealbox;
void		  SetModelSize (edict_t *ent, qmodel_t *model);

// #326 Quake Rally relies on the original fixed alias box. Brushes
// always use their collision bounds, independent of this setting.
static void TestModelBounds (void)
{
	ResetWorld ();
	static qmodel_t model;
	model.type = mod_alias;
	model.mins[2] = -32;
	model.maxs[2] = 12;
	model.clipmins[2] = -8;
	model.clipmaxs[2] = 4;
	const float saved = sv_gameplayfix_setmodelrealbox.value;
	sv_gameplayfix_setmodelrealbox.value = 0;
	SetModelSize (player, &model);
	CHECK (player->v.mins[2] == -16 && player->v.maxs[2] == 16);
	sv_gameplayfix_setmodelrealbox.value = 1;
	SetModelSize (player, &model);
	CHECK (player->v.mins[2] == -32 && player->v.maxs[2] == 12);
	model.type = mod_brush;
	SetModelSize (player, &model);
	CHECK (player->v.mins[2] == -8 && player->v.maxs[2] == 4);
	sv_gameplayfix_setmodelrealbox.value = saved;
}

// #375 An orthogonal train far from the map origin must not acquire
// a map-sized clipping box or rotate its collision hull around zero.
static void TestTrainBounds (void)
{
	ResetRide ();
	InitLift (lift, 4096, 0);
	lift->v.modelindex = 2;
	lift->v.maxs[2] = 12;
	lift->v.angles[1] = 90;
	SV_LinkEdict (lift, false);
	CHECK (lift->v.absmin[0] == 4096 - 129 && lift->v.absmax[0] == 4096 + 129);
	vec3_t	end = {4160, -64, -8};
	vec3_t	start = {4160, -64, 20};
	trace_t trace = SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NORMAL, player);
	CHECK (trace.ent == lift && trace.plane.normal[2] == 1 && trace.endpos[2] == 12 + DIST_EPSILON);

	// A key on the upper tread must follow the train. A monster at the
	// map origin must neither block its think nor receive crush damage.
	edict_t *key = ED_Alloc ();
	key->v = player->v;
	key->v.movetype = MOVETYPE_TOSS;
	key->v.solid = SOLID_TRIGGER;
	key->v.flags = FL_ITEM | FL_ONGROUND;
	VectorCopy (trace.endpos, key->v.origin);
	key->v.origin[2] -= key->v.mins[2];
	SV_LinkEdict (key, false);
	edict_t *monster = ED_Alloc ();
	monster->v = player->v;
	monster->v.movetype = MOVETYPE_STEP;
	monster->v.flags = FL_MONSTER | FL_ONGROUND;
	monster->v.groundentity = 0;
	monster->v.health = 600;
	SV_LinkEdict (monster, false);
	lift->v.blocked = TestFunction ("crush");
	lift->v.nextthink = 0.02f;
	lift->v.think = TestFunction ("next_corner");
	edict_t *corner = ED_Alloc ();
	corner->v.ltime = 1;
	lift->v.goalentity = EDICT_TO_PROG (corner);
	SV_Physics ();
	SV_Physics ();
	CHECK (*qc_actions == 1 && !*qc_blocks && monster->v.health == 600);
	CHECK (fabs (lift->v.origin[0] - 4098) < 0.001 && fabs (key->v.origin[0] - 4162) < 0.001);
	CHECK (key->v.origin[2] == 36 + DIST_EPSILON);
}

// #390 Freeze non-clients, not the player's own movement. #1033 Noclip
// cutscenes use oldorigin as QuakeC scratch space.
static void TestFrozenNoclip (void)
{
	ResetRide ();
	const double time = qcvm->time;
	sv_freezenonclients.value = 1;
	player->v.movetype = MOVETYPE_NOCLIP;
	player->v.oldorigin[0] = 777;
	player->v.velocity[0] = 180;
	SV_Physics ();
	CHECK (qcvm->time == time && !lift->v.ltime && !lift->v.origin[0]);
	CHECK (fabs (player->v.origin[0] - 180 * host_frametime) < 0.001);
	CHECK (player->v.oldorigin[0] == 777);
	sv_freezenonclients.value = 0;
	SV_Physics ();
	CHECK (qcvm->time > time && lift->v.ltime > 0 && player->v.oldorigin[0] == 777);
}

// #878 A trigger can remove the projectile between tracing and impact.
// #920 and #932 A step monster can disappear on landing, before its think.
static void TestRemovedOnTouch (int movetype)
{
	ResetRide ();
	lift->v.velocity[0] = 0;
	passenger = ED_Alloc ();
	passenger->v = player->v;
	passenger->v.flags = 0;
	passenger->v.groundentity = 0;
	passenger->v.movetype = movetype;
	passenger->v.origin[0] = 64;
	passenger->v.origin[2] += 4;
	passenger->v.velocity[2] = -500;
	SV_LinkEdict (passenger, false);
	edict_t *trigger = ED_Alloc ();
	trigger->v.origin[0] = 64;
	trigger->v.origin[2] = 1;
	trigger->v.touch = TestFunction ("remove_other");
	trigger->v.solid = SOLID_TRIGGER;
	SV_LinkEdict (trigger, false);
	SV_Physics ();
	CHECK (*qc_actions == 1 && passenger->free && !passenger->retain_count);
}

static void BotLanding (void)
{
	++calls;
	CHECK (PROG_TO_EDICT (pr_global_struct->self) == passenger);
	CHECK (fabs (passenger->v.velocity[2] + 50 + sv_gravity.value * host_frametime) < 0.001);
	CHECK ((int)passenger->v.flags & FL_ONGROUND);
}

// #1027 Frogbot tests obstruction using the velocity visible at touch
// time, then uses the walkmove builtin to climb an ordinary step.
static void TestBotStep (void)
{
	ResetRide ();
	lift->v.velocity[0] = 0;
	lift->v.modelindex = 2;
	lift->v.maxs[2] = 12;
	SV_LinkEdict (lift, false);
	passenger = ED_Alloc ();
	passenger->v = player->v;
	passenger->v.movetype = MOVETYPE_STEP;
	passenger->v.flags = FL_MONSTER;
	passenger->v.origin[0] = -20;
	passenger->v.origin[1] = 64;
	passenger->v.origin[2] += 0.5f;
	passenger->v.velocity[2] = -50;
	passenger->v.touch = qc_callback;
	SetHook (BotLanding);
	SV_LinkEdict (passenger, false);
	SV_Physics ();
	CHECK (calls == 1);
	pr_global_struct->self = EDICT_TO_PROG (passenger);
	PR_ExecuteProgram (TestFunction ("bot_step"));
	CHECK (*qc_steps == 1 && passenger->v.origin[0] == -10);
	CHECK (fabs (passenger->v.origin[2] - 36 - DIST_EPSILON) < 0.001);
}

// #362 Changing solid in QuakeC does not relink the edict. Until the
// next link a trigger can still occupy the solid list.
static void TestChangedSolid (void)
{
	ResetRide ();
	vec3_t start = {64, 0, 16}, end = {64, 0, -8};
	CHECK (SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NORMAL, player).ent == lift);
	lift->v.solid = SOLID_TRIGGER;
	CHECK (SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NORMAL, player).fraction == 1);
}

// #337 Both Rogue revisions rely on corrected lava man placements.
// Use the actual bundled overrides and the floor heights from R2M3.
static void TestLavaMen (const char *path)
{
	static const vec3_t floors[] = {{-224, -200, -88}, {-888, -64, 136}, {-880, 64, 368}, {-200, -64, 384}};
	char			   *text = (char *)COM_LoadFile (path, NULL);
	CHECK (text);
	ResetWorld ();
	hull_t		*hull = &models[0].hulls[2];
	const hull_t saved = *hull;
	mplane_t	 plane = {.normal = {0, 0, 1}, .type = 2};
	mclipnode_t	 clip = {0, {CONTENTS_EMPTY, CONTENTS_SOLID}};
	hull->clipnodes = &clip;
	hull->planes = &plane;
	VectorCopy (models[1].hulls[2].clip_mins, player->v.mins);
	VectorCopy (models[1].hulls[2].clip_maxs, player->v.maxs);
	VectorCopy (player->v.mins, hull->clip_mins);
	int found = 0;
	for (const char *data = text; (data = COM_Parse (data));)
	{
		CHECK (!strcmp (com_token, "{"));
		qboolean lava = false;
		vec3_t	 origin = {0};
		while ((data = COM_Parse (data)) && strcmp (com_token, "}"))
		{
			const qboolean classname = !strcmp (com_token, "classname");
			const qboolean position = !strcmp (com_token, "origin");
			data = COM_Parse (data);
			CHECK (data);
			if (classname)
				lava = !strcmp (com_token, "monster_lava_man");
			if (position)
				CHECK (sscanf (com_token, "%f %f %f", &origin[0], &origin[1], &origin[2]) == 3);
		}
		CHECK (data);
		if (!lava)
			continue;
		int i;
		for (i = 0; i < countof (floors); ++i)
			if (origin[0] == floors[i][0] && origin[1] == floors[i][1])
				break;
		CHECK (i < countof (floors) && !(found & (1 << i)));
		found |= 1 << i;
		plane.dist = floors[i][2];
		VectorCopy (origin, player->v.origin);
		CHECK (SV_DropToFloor (player));
		CHECK (fabs (player->v.origin[2] - plane.dist) < 0.04f);
	}
	CHECK (found == (1 << countof (floors)) - 1);
	*hull = saved;
	Mem_Free (text);
}

void TestRogue (void)
{
	searchpath_t path = {.pack = COM_LoadEmbeddedPak (), .next = com_searchpaths};
	com_searchpaths = &path;
	for (int hull = 0; hull < 2; ++hull)
	{
		sv_fte_recursivehullckeck.value = hull;
		TestLavaMen ("maps/r2m3@63f4.ent");
		TestLavaMen ("maps/r2m3@76ec.ent");
	}
	com_searchpaths = path.next;
	Sys_FileClose (path.pack->handle);
	Mem_Free (path.pack->files);
	Mem_Free (path.pack);
}

// #787 tc_meat has an enforcer starting inside the upper slab.
// A downward trace can exit that slab and find the next room's floor.
// The item below it still needs to drop normally. #337 has the same
// hazard for monsters, with corrected spawn points in the bundled ents.
static void TestDropToFloor (void)
{
	ResetWorld ();
	hull_t		*hull = &models[0].hulls[1];
	const hull_t original = *hull;
	// Two adjoining solid leaves above the lower room. Quake stops at
	// the internal split, but permits a drop out of a single solid leaf.
	mplane_t	 planes[4] = {0};
	mclipnode_t	 clips[] = {{0, {CONTENTS_EMPTY, 1}}, {1, {CONTENTS_SOLID, 2}}, {2, {CONTENTS_SOLID, 3}}, {3, {CONTENTS_EMPTY, CONTENTS_SOLID}}};
	for (int i = 0; i < countof (planes); i++)
	{
		planes[i].type = 2;
		planes[i].normal[2] = 1;
	}
	planes[0].dist = 856;
	planes[1].dist = 704;
	planes[2].dist = 608;
	planes[3].dist = 552;
	hull->clipnodes = clips;
	hull->planes = planes;
	hull->lastclipnode = 3;
	hull->clip_mins[2] = -24;
	player->v.mins[0] = -16;
	player->v.maxs[0] = 16;
	player->v.mins[2] = -24;
	player->v.origin[2] = 761;
	pr_global_struct->self = EDICT_TO_PROG (player);
	pr_ssqcbuiltins[34](); // droptofloor
	CHECK (!G_FLOAT (OFS_RETURN) && player->v.origin[2] == 761);
	// A closer entity hit can replace trace.ent while retaining startsolid.
	edict_t *other = ED_Alloc ();
	other->v.solid = SOLID_BBOX;
	other->v.mins[0] = other->v.mins[1] = -16;
	other->v.maxs[0] = other->v.maxs[1] = 16;
	VectorSubtract (other->v.maxs, other->v.mins, other->v.size);
	other->v.origin[2] = 560;
	SV_LinkEdict (other, false);
	pr_ssqcbuiltins[34]();
	CHECK (!G_FLOAT (OFS_RETURN) && player->v.origin[2] == 761);
	player->v.origin[2] = 600;
	pr_ssqcbuiltins[34]();
	CHECK (G_FLOAT (OFS_RETURN) && player->v.groundentity == EDICT_TO_PROG (other));
	ED_Free (other);
	// Several original maps (including E2M4 and E3M3) deliberately
	// rely on a successful drop starting inside one solid leaf.
	player->v.origin[2] = 620;
	pr_ssqcbuiltins[34]();
	CHECK (G_FLOAT (OFS_RETURN) && player->v.origin[2] == 552 + DIST_EPSILON);
	player->v.origin[2] = 570;
	pr_ssqcbuiltins[34]();
	CHECK (G_FLOAT (OFS_RETURN) && player->v.origin[2] == 552 + DIST_EPSILON);
	player->v.origin[2] = 876;
	pr_ssqcbuiltins[34]();
	CHECK (G_FLOAT (OFS_RETURN) && player->v.origin[2] == 856 + DIST_EPSILON);
	*hull = original;
}

// #726, #734, #779 Rebuilding the free list after a reload must yield
// each slot once. A freshly fired projectile must move on its first tick.
static void TestReloadedMissile (void)
{
	ResetWorld ();
	// Simulate loading a shorter save over a longer one. The reference
	// to slot 4 reserves it before its record arrives. 2 and 3 are empty.
	for (int i = 0; i < 4; ++i)
	{
		SV_ClearWorld ();
		qcvm->num_edicts = 2;
		qcvm->physics[4].push_frame = 123;
		qcvm->physics[4].support.pusher = 3;
		ED_LoadEdict ("groundentity 4 }", 1);
		edict_t *target = EDICT_NUM (4);
		CHECK (player->v.groundentity == EDICT_TO_PROG (target));
		CHECK (!target->free && !ED_Physics (target)->push_frame && !ED_Physics (target)->support.pusher);
		ED_LoadEdict ("}", 2);
		ED_LoadEdict ("}", 3);
		ED_LoadEdict ("health 100 }", 4);
		CHECK (qcvm->free_list.size == 2); // empty records must not enqueue a gap twice
		ED_RebuildFreeList (true);
		CHECK (qcvm->free_list.size == 2 && target->v.health == 100);
		edict_t *shot = ED_Alloc ();
		edict_t *other = ED_Alloc ();
		CHECK (shot != other && shot != target && other != target && !qcvm->free_list.size);
		shot->v.movetype = MOVETYPE_FLYMISSILE;
		shot->v.solid = SOLID_BBOX;
		shot->v.velocity[0] = 1000;
		SV_LinkEdict (shot, false);
		SV_Physics ();
		CHECK (fabs (shot->v.origin[0] - 1000 * host_frametime) < 0.001);
	}
}

// #170, #744 Tiny steps at a slope join can lie on opposite sides of
// a plane even when both single-precision dot products round to dist.
static void TestSlopeContact (void)
{
	ResetWorld ();
	mplane_t plane = {0};
	plane.type = 3;
	plane.normal[0] = plane.normal[2] = 0.70710678f;
	plane.dist = 1448.09814453125f;
	mclipnode_t node = {0, {CONTENTS_SOLID, CONTENTS_EMPTY}};
	hull_t		hull = {0};
	hull.planes = &plane;
	hull.clipnodes = &node;
	vec3_t	start = {1024.6600341796875f, 0, 1023.260009765625f};
	vec3_t	end = {1024.66015625f, 0, 1023.260009765625f};
	trace_t trace = {0};
	trace.allsolid = true;
	trace.fraction = 1;
	SV_RecursiveHullCheck (&hull, start, end, &trace, CONTENTMASK_ANYSOLID);
	CHECK (!trace.startsolid && !trace.allsolid && trace.fraction == 0);
	CHECK (trace.plane.normal[0] < 0 && VectorCompare (trace.endpos, start));
}

// #744 Keep walking into two overhanging walls. Three successive
// contacts (both walls and the floor) must leave a finite, stable result.
static void TestCorner (void)
{
	ResetRide ();
	ED_Free (lift);
	hull_t		*hull = &models[0].hulls[1];
	const hull_t saved = *hull;
	mclipnode_t	 nodes[] = {{0, {1, CONTENTS_SOLID}}, {1, {2, CONTENTS_SOLID}}, {2, {CONTENTS_EMPTY, CONTENTS_SOLID}}};
	mplane_t	 planes[3] = {0};
	planes[0].normal[2] = 1;
	planes[0].type = 2;
	for (int i = 1; i <= 2; ++i)
	{
		planes[i].normal[i - 1] = -0.8944272f;
		planes[i].normal[2] = -0.4472136f;
		planes[i].dist = -32 * 0.8944272f;
		planes[i].type = 3;
	}
	hull->planes = planes;
	hull->clipnodes = nodes;
	hull->lastclipnode = 2;
	hull->clip_mins[0] = hull->clip_mins[1] = -16;
	player->v.groundentity = 0;
	for (int tick = 0; tick < 32; ++tick)
	{
		player->v.velocity[0] = player->v.velocity[1] = 200;
		SV_Physics ();
		for (int axis = 0; axis < 3; ++axis)
			CHECK (isfinite (player->v.origin[axis]) && isfinite (player->v.velocity[axis]));
	}
	CHECK (fabs (player->v.origin[0] - 32) < 0.1 && fabs (player->v.origin[1] - 32) < 0.1);
	CHECK (fabs (player->v.origin[2] - 24) < 0.1);
	*hull = saved;
}

// A corner stops the normal slide and step at the starting X. With
// extensions off, the legacy retry first probes +X (blocked), then +Y
// (clear), and repeats the horizontal move for exactly 0.1 seconds.
static void TestStepRetry (qboolean extensions)
{
	ResetRide ();
	lift->v.velocity[0] = 0;
	player->v.velocity[0] = 100;
	edict_t *wall = ED_Alloc ();
	wall->v.solid = SOLID_BBOX;
	wall->v.mins[0] = 16 + DIST_EPSILON;
	wall->v.maxs[0] = 64;
	wall->v.mins[1] = -64;
	wall->v.maxs[1] = -15;
	wall->v.maxs[2] = 128;
	VectorSubtract (wall->v.maxs, wall->v.mins, wall->v.size);
	SV_LinkEdict (wall, false);
	const float saved = pr_checkextension.value;
	pr_checkextension.value = extensions;
	SV_Physics ();
	pr_checkextension.value = saved;
	CHECK (player->v.origin[0] == (extensions ? 0 : 10));
	CHECK (player->v.origin[1] == (extensions ? 0 : 2));
	CHECK ((int)player->v.flags & FL_ONGROUND);
}

// #170 Run down an inclined BSP plane and across the join with a
// horizontal floor. Neither plane should become a wall at the seam.
static void TestRamp (void)
{
	ResetRide ();
	ED_Free (lift);
	hull_t		*hull = &models[0].hulls[1];
	const hull_t saved = *hull;
	mclipnode_t	 nodes[] = {{0, {1, CONTENTS_SOLID}}, {1, {CONTENTS_EMPTY, CONTENTS_SOLID}}};
	mplane_t	 planes[2] = {0};
	planes[0].normal[0] = 0.4472136f;
	planes[0].normal[2] = 0.8944272f;
	planes[0].type = 3;
	planes[1].normal[2] = 1;
	planes[1].type = 2;
	hull->planes = planes;
	hull->clipnodes = nodes;
	hull->lastclipnode = 1;
	player->v.groundentity = 0;
	player->v.origin[0] = -40;
	player->v.origin[2] = 44.05f;
	player->v.velocity[0] = 160;
	player->v.velocity[2] = -80;
	SV_LinkEdict (player, false);
	for (int tick = 0; tick < 32; ++tick)
	{
		const float x = player->v.origin[0];
		SV_Physics ();
		CHECK (player->v.origin[0] > x && isfinite (player->v.velocity[2]));
	}
	CHECK (player->v.origin[0] > 20 && fabs (player->v.origin[2] - 24) < 0.1);
	*hull = saved;
}

// #484 A client slot can be active before PutClientInServer. Only
// suppress pre-thinks in this interval when the compatibility fix is on.
static void TestSpawnBeforeThinks (void)
{
	extern cvar_t sv_gameplayfix_spawnbeforethinks;
	const float	  saved = sv_gameplayfix_spawnbeforethinks.value;
	for (int enabled = 0; enabled <= 1; ++enabled)
	{
		ResetRide ();
		sv_gameplayfix_spawnbeforethinks.value = enabled;
		pr_global_struct->PlayerPreThink = TestFunction ("relocate");
		svs.clients->knowntoqc = false;
		SV_Physics ();
		CHECK (*qc_actions == 1 - enabled);
		svs.clients->knowntoqc = true;
		SV_Physics ();
		CHECK (*qc_actions == 2 - enabled);
	}
	sv_gameplayfix_spawnbeforethinks.value = saved;
}

// #224 A flying attack hits a stationary player at chest height. Pass
// just over the player's head as a control. #252 A non-solid corpse
// must no longer block the player even before its next relink.
static void TestFlyingTouch (qboolean overhead)
{
	ResetRide ();
	lift->v.velocity[0] = 0;
	edict_t *flyer = ED_Alloc ();
	flyer->v.movetype = MOVETYPE_FLY;
	flyer->v.solid = SOLID_SLIDEBOX;
	flyer->v.touch = TestFunction ("crush");
	for (int i = 0; i < 3; ++i)
	{
		flyer->v.mins[i] = -8;
		flyer->v.maxs[i] = 8;
	}
	VectorSubtract (flyer->v.maxs, flyer->v.mins, flyer->v.size);
	flyer->v.origin[0] = 30;
	flyer->v.origin[2] = player->v.origin[2] + (overhead ? 41 : 8);
	flyer->v.velocity[0] = -800;
	player->v.health = 200;
	SV_LinkEdict (flyer, false);
	SV_Physics ();
	CHECK (*qc_blocks == !overhead && player->v.health == (overhead ? 200 : 100));
	if (overhead)
		return;
	vec3_t end;
	VectorCopy (player->v.origin, end);
	end[0] += 16;
	CHECK (SV_Move (player->v.origin, player->v.mins, player->v.maxs, end, MOVE_NORMAL, player).ent == flyer);
	flyer->v.solid = SOLID_NOT;
	CHECK (SV_Move (player->v.origin, player->v.mins, player->v.maxs, end, MOVE_NORMAL, player).fraction == 1);
}

static edict_t *AddTrigger (edict_t *target, const char *callback)
{
	edict_t *trigger = ED_Alloc ();
	trigger->v.solid = SOLID_TRIGGER;
	trigger->v.touch = TestFunction (callback);
	VectorCopy (target->v.origin, trigger->v.origin);
	SV_LinkEdict (trigger, false);
	return trigger;
}

// The first callback can invalidate later entries in the same touch list.
// Their slots must stay reserved until the last callback returns.
static void ChangeTriggers (void)
{
	edict_t *self = PROG_TO_EDICT (pr_global_struct->self);
	if (!calls++)
	{
		ED_Free (PROG_TO_EDICT (self->v.enemy));
		edict_t *moved = PROG_TO_EDICT (self->v.goalentity);
		moved->v.origin[0] += 256;
		SV_LinkEdict (moved, false);
	}
	else
	{
		CHECK (self == passenger);
		CHECK (ED_Alloc () != PROG_TO_EDICT (self->v.enemy));
	}
}

static void TestTriggerOrder (void)
{
	ResetRide ();
	SetHook (ChangeTriggers);
	edict_t *first = AddTrigger (player, "callback");
	edict_t *removed = AddTrigger (player, "callback");
	edict_t *moved = AddTrigger (player, "callback");
	passenger = AddTrigger (player, "callback");
	first->v.enemy = passenger->v.enemy = EDICT_TO_PROG (removed);
	first->v.goalentity = EDICT_TO_PROG (moved);
	SV_LinkEdict (player, true);
	CHECK (calls == 2 && ED_Alloc () == removed);
	CHECK (!first->retain_count && !moved->retain_count && !passenger->retain_count);
}

// #670 A declined medkit still gets the next touch at the same position.
static void TestMedkit (void)
{
	ResetRide ();
	edict_t *item = AddTrigger (player, "medkit");
	player->v.health = 50;
	SV_LinkEdict (player, true);
	CHECK (*qc_actions == 1 && !item->free);
	player->v.health = 40;
	SV_LinkEdict (player, true);
	CHECK (*qc_actions == 2 && item->free && player->v.health == 50);
}

// #1007 A telefrag trigger is placed over an already stationary target.
// QuakeC requests a retouch to deliver that contact on the following tick.
static void TestForceRetouch (void)
{
	ResetRide ();
	edict_t *target = ED_Alloc ();
	target->v.solid = SOLID_BBOX;
	target->v.origin[0] = 256;
	SV_LinkEdict (target, false);
	AddTrigger (target, "remove_other");
	SV_Physics ();
	CHECK (!target->free && !*qc_actions);
	pr_global_struct->force_retouch = 1;
	SV_Physics ();
	CHECK (target->free && *qc_actions == 1 && !pr_global_struct->force_retouch);
}

// #891, #923 Check activation separately from each map's game rules.
// A step monster uses global time while a train uses its local clock.
static void TestTriggerActivation (void)
{
	ResetRide ();
	lift->v.velocity[0] = lift->v.nextthink = 0;
	lift->v.think = TestFunction ("next_corner");
	edict_t *corner = ED_Alloc ();
	corner->v.movedir[2] = 100;
	corner->v.ltime = 1;
	lift->v.goalentity = EDICT_TO_PROG (corner);
	edict_t *monster = ED_Alloc ();
	monster->v = player->v;
	monster->v.flags = FL_MONSTER | FL_ONGROUND;
	monster->v.movetype = MOVETYPE_STEP;
	monster->v.origin[0] = 64;
	monster->v.think = TestFunction ("bot_step");
	SV_LinkEdict (monster, false);
	SV_Physics ();
	CHECK (!*qc_actions && !*qc_steps && !lift->v.ltime);
	edict_t *trigger = AddTrigger (player, "activate");
	trigger->v.enemy = EDICT_TO_PROG (monster);
	trigger->v.goalentity = EDICT_TO_PROG (lift);
	SV_Physics ();
	CHECK (*qc_actions == 2 && *qc_steps == 1 && monster->v.origin[0] == 74);
	SV_Physics ();
	CHECK (lift->v.origin[2] > 0 && fabs (monster->v.origin[2] - 24 - DIST_EPSILON - lift->v.origin[2]) < 0.001);
}

void TestCollision (void)
{
	TestTriggerOrder ();
	TestMedkit ();
	TestForceRetouch ();
	TestTriggerActivation ();
	TestSpawnBeforeThinks ();
	TestFlyingTouch (false);
	TestFlyingTouch (true);
	TestStepRetry (true);
	TestStepRetry (false);
	TestRamp ();
	TestCorner ();
	TestSlopeContact ();
	TestReloadedMissile ();
	TestDropToFloor ();
	TestModelBounds ();
	TestTrainBounds ();
	TestFrozenNoclip ();
	TestRemovedOnTouch (MOVETYPE_FLYMISSILE);
	TestRemovedOnTouch (MOVETYPE_STEP);
	TestBotStep ();
	TestChangedSolid ();
}
