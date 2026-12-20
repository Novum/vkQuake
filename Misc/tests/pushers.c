#include "physics.h"

// Within the release tolerance the ride survives until QuakeC runs,
// but the player is too far from the floor to skip gravity or snap down.
static void CheckDrift (void)
{
	++calls;
	CHECK ((int)player->v.flags & FL_ONGROUND);
	CHECK (ED_Physics (player)->support.floor == NUM_FOR_EDICT (lift));
}

static void TestRideDrift (void)
{
	ResetRide ();
	SV_Physics ();
	player->v.origin[2] = 24.5f;
	SV_LinkEdict (player, false);
	SetHook (CheckDrift);
	pr_global_struct->PlayerPreThink = qc_callback;
	SV_Physics ();
	CHECK (calls == 1 && player->v.velocity[2] < 0 && player->v.origin[2] > 24 + DIST_EPSILON);
}

// Clipping leaves a gap wider than one low-gravity tick. A lift which
// just stopped must still be the player's floor on the first stationary tick.
static void TestFirstStoppedTick (void)
{
	ResetRide ();
	sv_gravity.value = 100;
	SV_Physics ();
	VectorCopy (vec3_origin, lift->v.velocity);
	SV_Physics ();
	CHECK ((int)player->v.flags & FL_ONGROUND);
	CHECK (player->v.groundentity == EDICT_TO_PROG (lift) && player->v.velocity[2] == 0);
}

static void TestLowGravity (qboolean descending)
{
	ResetRide ();
	sv_gravity.value = 100;
	SV_Physics ();
	const float x = player->v.origin[0];
	if (descending)
		lift->v.velocity[2] = -100;
	player->v.think = TestFunction ("drop");
	player->v.nextthink = qcvm->time;
	SV_Physics ();
	CHECK (*qc_actions == 1 && lift->v.origin[0] > x);
	if (descending)
	{
		CHECK (player->v.origin[0] == x && player->v.velocity[2] < 0);
		CHECK (!((int)player->v.flags & FL_ONGROUND));
	}
	else
	{
		CHECK (player->v.origin[0] == lift->v.origin[0]);
		CHECK (((int)player->v.flags & FL_ONGROUND) && player->v.velocity[2] == 0);
	}
}

static void TestReload (void)
{
	ResetRide ();
	SV_Physics ();
	CHECK (ED_Physics (player)->support.pusher == NUM_FOR_EDICT (lift));
	const entvars_t saved = player->v;
	ED_ClearFields (player);
	player->v = saved;
	CHECK (!ED_Physics (player)->support.pusher);
	CHECK (player->v.groundentity == EDICT_TO_PROG (lift) && ((int)player->v.flags & FL_ONGROUND));
	SV_Physics ();
	CHECK (fabs (player->v.origin[0] - lift->v.origin[0]) < 0.001);
}

static void TestPostThink (void)
{
	ResetRide ();
	pr_global_struct->PlayerPostThink = TestFunction ("relocate");
	SV_Physics ();
	CHECK (*qc_actions == 1 && player->v.origin[0] == 0 && lift->v.origin[0] > 0);
	pr_global_struct->PlayerPostThink = qc_idle;
	SV_Physics ();
	CHECK (!((int)player->v.flags & FL_ONGROUND) && player->v.velocity[2] < 0);
}

static edict_t *AddPassenger (void)
{
	edict_t *ent = ED_Alloc ();
	ent->v = player->v;
	ent->v.movetype = MOVETYPE_TOSS;
	ent->v.origin[0] = 64;
	SV_LinkEdict (ent, false);
	return ent;
}

// #1010 The hanging ranger oscillates under QuakeC control. Its
// groundentity is a door many units below the entity, even when moving.
static void TestScriptedGround (void)
{
	ResetRide ();
	ED_LoadEdict (
		"movetype 4 solid 3 flags 512 groundentity 2 origin \"64 0 224\" "
		"mins \"-16 -16 -56\" maxs \"16 16 0\" size \"32 32 56\" }",
		3);
	passenger = EDICT_NUM (3);
	passenger->v.think = TestFunction ("oscillate");
	passenger->v.nextthink = qcvm->time;
	for (int i = 0; i < 72; ++i)
	{
		SV_Physics ();
		CHECK (!ED_Physics (passenger)->support.pusher && ((int)passenger->v.flags & FL_ONGROUND));
		CHECK (passenger->v.groundentity == EDICT_TO_PROG (lift) && !passenger->v.velocity[2]);
		CHECK (passenger->v.origin[2] >= 208 && passenger->v.origin[2] <= 224);
	}
	CHECK (*qc_actions > 32);
}

// #694, #1019 The Gibtropolis shotgun rides its brush from x=-33
// to -172. When the brush vanishes it must fall to the floor at z=32.
static void TestDisabledGround (void)
{
	ResetRide ();
	InitLift (lift, -33, 448);
	lift->v.velocity[0] = -139;
	edict_t *floor = ED_Alloc ();
	InitLift (floor, -172, 32);
	ED_LoadEdict (
		"movetype 6 solid 1 flags 768 groundentity 2 origin \"-33 0 448.03125\" "
		"mins \"-16 -16 0\" maxs \"16 16 56\" size \"32 32 56\" }",
		4);
	edict_t *item = EDICT_NUM (4);
	for (int i = 0; i < 1.0 / host_frametime; ++i)
		SV_Physics ();
	CHECK (ED_Physics (item)->support.pusher == NUM_FOR_EDICT (lift) && fabs (item->v.origin[0] + 172) < 0.01);
	lift->v.solid = SOLID_NOT;
	SV_LinkEdict (lift, false);
	SV_Physics ();
	CHECK (!ED_Physics (item)->support.pusher && item->v.velocity[2] < 0 && !((int)item->v.flags & FL_ONGROUND));
	for (int i = 0; i < 90; ++i)
		SV_Physics ();
	CHECK (fabs (item->v.origin[2] - 32) < 0.04 && item->v.groundentity == EDICT_TO_PROG (floor));
}

static void TestReusedRider (void)
{
	ResetRide ();
	edict_t *item = AddPassenger ();
	SV_Physics ();
	CHECK (ED_Physics (item)->support.pusher == NUM_FOR_EDICT (lift));
	ED_Free (item);
	edict_t					  *replacement = ED_Alloc ();
	const sv_pusher_support_t *support = &ED_Physics (replacement)->support;
	CHECK (replacement == item && !replacement->v.groundentity && !support->pusher && !support->frame && !support->carry_frame);
}

// QuakeC can populate a new rider before its first setorigin. The brush
// later in the same tick must see it, including when spawn reuses a slot.
static void SpawnRider (void)
{
	passenger = ED_Alloc ();
	passenger->v = player->v;
	passenger->v.movetype = MOVETYPE_TOSS;
	passenger->v.origin[0] += 64;
	passenger->v.absmin[0] += 64;
	passenger->v.absmax[0] += 64;
}

static void TestSpawnRider (qboolean reuse)
{
	ResetRide ();
	edict_t *slot = NULL;
	if (reuse)
	{
		slot = ED_Alloc ();
		ED_Free (slot);
	}
	SetHook (SpawnRider);
	pr_global_struct->PlayerPreThink = qc_callback;
	SV_Physics ();
	CHECK (passenger && (!reuse || passenger == slot));
	CHECK (!passenger->retain_count && ED_Physics (passenger)->support.pusher == NUM_FOR_EDICT (lift));
	CHECK (fabs (passenger->v.origin[0] - 64 - lift->v.origin[0]) < 0.001);
}

// Hipnotic spike mines (#1020) need the second touch after the nail
// removed itself. The slot must still identify that nail during the call.
static void ProjectileTouch (void)
{
	edict_t *self = PROG_TO_EDICT (pr_global_struct->self);
	edict_t *other = PROG_TO_EDICT (pr_global_struct->other);
	if (!calls)
	{
		CHECK (self == passenger && other == lift);
		ED_Free (self);
	}
	else
	{
		CHECK (self == lift && other == passenger && other->free);
		CHECK (ED_Alloc () != other);
	}
	++calls;
}

static void TestReciprocalTouch (void)
{
	ResetWorld ();
	SetHook (ProjectileTouch);
	lift = ED_Alloc ();
	InitLift (lift, 0, 0);
	lift->v.touch = qc_callback;
	passenger = ED_Alloc ();
	passenger->v.movetype = MOVETYPE_FLYMISSILE;
	passenger->v.solid = SOLID_BBOX;
	passenger->v.touch = qc_callback;
	passenger->v.origin[0] = 64;
	passenger->v.origin[2] = 8;
	passenger->v.velocity[2] = -1000;
	SV_LinkEdict (passenger, false);
	SV_Physics ();
	CHECK (calls == 2 && passenger->free && !passenger->retain_count);
}

static void AddRiderTrigger (const char *action, int axis, float dx, float dz)
{
	edict_t *trigger = ED_Alloc ();
	trigger->v.solid = SOLID_TRIGGER;
	trigger->v.touch = TestFunction (action);
	trigger->v.goalentity = EDICT_TO_PROG (player);
	trigger->v.enemy = EDICT_TO_PROG (passenger);
	VectorCopy (player->v.origin, trigger->v.origin);
	trigger->v.origin[axis] = player->v.absmax[axis] + 2;
	trigger->v.movedir[0] = dx;
	trigger->v.movedir[2] = dz;
	SV_LinkEdict (trigger, false);
}

static void TestRiderTrigger (const char *action, int mode)
{
	ResetRide ();
	sv_gameplayfix_elevators.value = mode;
	passenger = AddPassenger ();
	edict_t *upper = AddPassenger ();
	upper->v.origin[2] += 56 + DIST_EPSILON;
	upper->v.groundentity = EDICT_TO_PROG (passenger);
	SV_LinkEdict (upper, false);
	if (mode == 3 && strcmp (action, "launch_rider"))
	{
		SV_Physics ();
		CHECK (fabs (passenger->v.origin[0] - 64 - lift->v.origin[0]) < 0.001);
	}
	const float x = passenger->v.origin[0];

	// The first rider touches a trigger before the second rider moves.
	// Legacy modes trust its ground flags even if the callback teleports it.
	// Contact mode must invalidate both it and the rider above it.
	AddRiderTrigger (action, 0, 0, 96);
	SV_Physics ();
	CHECK (*qc_actions == 1);
	CHECK (upper->v.origin[0] == x);
	if (mode < 3)
	{
		CHECK (!strcmp (action, "move_rider") && passenger->v.origin[2] > 100);
		CHECK (fabs (passenger->v.origin[0] - x - lift->v.origin[0]) < 0.001);
		return;
	}
	if (!strcmp (action, "remove_rider"))
	{
		CHECK (passenger->free && !passenger->retain_count);
		CHECK (!((int)upper->v.flags & FL_ONGROUND) && upper->v.velocity[2] < 0);
	}
	else
	{
		CHECK (passenger->v.origin[0] == x);
		CHECK (!((int)passenger->v.flags & FL_ONGROUND));
	}
}

static void SetPlayerThink (const char *name, qboolean prethink)
{
	if (prethink)
		pr_global_struct->PlayerPreThink = TestFunction (name);
	else
	{
		player->v.think = TestFunction (name);
		player->v.nextthink = qcvm->time;
	}
}

// Moving the origin or the bounds must invalidate the old floor before
// the scheduled think tests FL_ONGROUND to decide whether it can jump.
static void TestTwoThinks (const char *action)
{
	ResetRide ();
	SV_Physics ();
	SetPlayerThink (action, true);
	SetPlayerThink ("jump", false);
	SV_Physics ();
	CHECK (*qc_actions == 1 && player->v.velocity[2] < 0);
	CHECK (!((int)player->v.flags & FL_ONGROUND) && !player->v.groundentity);
}

// #1077 bonk_spoot s19. PlayerPreThink leaves the ground untouched.
// The scheduled hammer think changes vertical velocity later in the tick.
static void TestBonk (int mode)
{
	ResetRide ();
	sv_gameplayfix_elevators.value = mode;
	ED_LoadEdict (
		"origin \"2718.210693 590.151733 -1319.96875\" flags 4616 groundentity 2 "
		"movetype 3 solid 3 mins \"-16 -16 -24\" maxs \"16 16 32\" size \"32 32 56\" }",
		1);
	VectorCopy (player->v.origin, lift->v.origin);
	lift->v.origin[2] = -1344;
	lift->v.velocity[0] = 0;
	lift->v.velocity[1] = 100;
	SV_LinkEdict (lift, false);
	for (int i = 0; i < 89; ++i)
		SV_Physics ();
	const float y = player->v.origin[1];
	CHECK (fabs (y - lift->v.origin[1]) < 0.01);
	CHECK (player->v.flags == 4616 && player->v.groundentity == EDICT_TO_PROG (lift));
	SetPlayerThink ("bonk", false);
	float peak = player->v.origin[2];
	for (int i = 0; i < 60; ++i)
	{
		SV_Physics ();
		CHECK (*qc_actions == 1 && player->v.origin[1] == y && !((int)player->v.flags & FL_ONGROUND));
		CHECK (player->v.groundentity == 0);
		peak = q_max (peak, player->v.origin[2]);
		if (i == 52 && host_frametime == 1.0 / 72)
		{
			CHECK (fabs (player->v.origin[2] + 1100.1) < 0.1 && fabs (player->v.velocity[2] - 9.8) < 0.1);
			CHECK (fabs (y - 713.7653) < 0.01);
		}
	}
	CHECK (peak > -1102 && peak < -1099);
}

static void TestRelease (const char *callback, qboolean prethink)
{
	ResetRide ();
	SV_Physics ();
	CHECK (player->v.origin[0] == lift->v.origin[0] && lift->v.origin[0] > 0);
	const float x = player->v.origin[0], z = player->v.origin[2];
	SetPlayerThink (callback, prethink);
	SV_Physics ();
	CHECK (*qc_actions == 1);
	CHECK (!((int)player->v.flags & FL_ONGROUND));
	CHECK (player->v.origin[0] == x && lift->v.origin[0] > x);
	if (!strcmp (callback, "relocate"))
		CHECK (player->v.origin[2] > z + 11 && player->v.velocity[2] < 0);
	else
	{
		CHECK (player->v.origin[2] > z);
		CHECK (fabs (player->v.velocity[2] - (600 - 800 * host_frametime)) < 0.001);
	}
}

// Quake carries the player to the takeoff point without imparting the
// mover's velocity. Compare each airborne tick with a stationary floor.
static void TestJumpWithoutInertia (qboolean prethink, qboolean running)
{
	static const vec3_t speeds[] = {{0, 0, 0}, {120, -80, 0}, {0, 0, 64}, {0, 0, -64}, {-96, 72, 48}};
	// At 60 and 72 Hz this covers the apex and part of the descent,
	// ending before even the fastest rising floor catches the player.
	vec3_t				displacement[28], velocity[28];

	for (int i = 0; i < countof (speeds); ++i)
	{
		vec3_t start, takeoff;
		ResetRide ();
		VectorCopy (player->v.origin, start);
		VectorCopy (speeds[i], lift->v.velocity);
		SV_Physics ();
		CHECK (VectorCompare (player->v.velocity, vec3_origin));
		VectorCopy (player->v.origin, takeoff);
		for (int axis = 0; axis < 3; ++axis)
			CHECK (fabs (takeoff[axis] - start[axis] - speeds[i][axis] * host_frametime) < 0.001);
		if (running)
		{
			player->v.velocity[0] = 160;
			player->v.velocity[1] = -40;
		}
		SetPlayerThink ("jump", prethink);
		for (int tick = 0; tick < countof (displacement); ++tick)
		{
			SV_Physics ();
			pr_global_struct->PlayerPreThink = qc_idle;
			CHECK (*qc_actions == 1 && !((int)player->v.flags & FL_ONGROUND));
			if (tick == 0)
			{
				CHECK (player->v.velocity[0] == (running ? 160 : 0));
				CHECK (player->v.velocity[1] == (running ? -40 : 0));
				CHECK (fabs (player->v.velocity[2] - (270 - sv_gravity.value * host_frametime)) < 0.001);
			}
			vec3_t delta;
			VectorSubtract (player->v.origin, takeoff, delta);
			if (i == 0)
			{
				VectorCopy (delta, displacement[tick]);
				VectorCopy (player->v.velocity, velocity[tick]);
				continue;
			}
			CHECK (VectorCompare (player->v.velocity, velocity[tick]));
			for (int axis = 0; axis < 3; ++axis)
				CHECK (fabs (delta[axis] - displacement[tick][axis]) < 0.001);
		}
	}
}

static void TestSplitLift (int monster_slot, qboolean destination_first, qboolean pounce)
{
	ResetWorld ();
	edict_t *parts[3];
	for (int i = 0; i < 3; ++i)
		parts[i] = ED_Alloc ();
	edict_t	   *monster = parts[monster_slot];
	edict_t	   *first = parts[monster_slot == 0 ? 1 : 0];
	edict_t	   *last = parts[monster_slot == 2 ? 1 : 2];
	edict_t	   *left = destination_first ? last : first;
	edict_t	   *right = destination_first ? first : last;
	const float dz = 72 * host_frametime;
	InitLift (left, -128, 0);
	InitLift (right, 128, -6 * dz);
	right->v.velocity[2] = 72;

	monster->v.movetype = MOVETYPE_STEP;
	monster->v.solid = SOLID_SLIDEBOX;
	monster->v.flags = FL_MONSTER | FL_ONGROUND;
	monster->v.groundentity = EDICT_TO_PROG (left);
	VectorCopy (models[1].hulls[2].clip_mins, monster->v.mins);
	VectorCopy (models[1].hulls[2].clip_maxs, monster->v.maxs);
	VectorSubtract (monster->v.maxs, monster->v.mins, monster->v.size);
	monster->v.origin[0] = -40;
	monster->v.origin[2] = 24 + DIST_EPSILON;
	SV_LinkEdict (monster, false);

	for (int i = 0; i < 6; ++i)
		SV_Physics ();
	CHECK (fabs (left->v.origin[2] - right->v.origin[2]) < 0.001);
	left->v.velocity[2] = 72;
	for (int i = 0; i < 3; ++i)
		SV_Physics ();
	CHECK (fabs (monster->v.origin[2] - 24 - DIST_EPSILON - 3 * dz) < 0.001);

	// The monster steps from X = -40 to -16. Its 64-unit hull now
	// straddles the seam while both parts travel at the same speed.
	// A target ahead makes the monster pounce. A target behind leaves it walking.
	player->v.origin[0] = pounce ? 192 : -192;
	monster->v.enemy = EDICT_TO_PROG (player);
	left->v.blocked = right->v.blocked = TestFunction ("crush");
	monster->v.think = TestFunction ("pounce");
	monster->v.nextthink = qcvm->time;
	SV_Physics ();
	CHECK (*qc_steps == 1 && *qc_actions == pounce && !*qc_blocks && monster->v.origin[0] == -16);
	CHECK (fabs (monster->v.origin[2] - 24 - DIST_EPSILON - 4 * dz) < 0.001);
	if (!pounce)
	{
		// Without a jump, both brushes together still carry it only once.
		for (int i = 1; i <= 4; ++i)
		{
			SV_Physics ();
			CHECK (!*qc_blocks && ((int)monster->v.flags & FL_ONGROUND));
			CHECK (fabs (monster->v.origin[2] - 24 - DIST_EPSILON - (4 + i) * dz) < 0.001);
		}
		return;
	}

	CHECK (monster->v.velocity[2] == 250);
	CHECK (!((int)monster->v.flags & FL_ONGROUND));
	qboolean crossed = false;
	for (int i = 0; i < 60; ++i)
	{
		SV_Physics ();
		CHECK (fabs (left->v.origin[2] - right->v.origin[2]) < 0.001);
		if ((int)monster->v.flags & FL_ONGROUND)
			break;
		if (monster->v.origin[0] >= 0 && monster->v.origin[2] > right->v.origin[2] + 24 + 1)
			crossed = true;
	}
	CHECK ((int)monster->v.flags & FL_ONGROUND);
	CHECK (!*qc_blocks && crossed && monster->v.origin[0] > 32 && monster->v.groundentity == EDICT_TO_PROG (right));
	const float z = monster->v.origin[2];
	SV_Physics ();
	CHECK (fabs (monster->v.origin[2] - z - dz) < 0.001);
}

static void AddCeiling (edict_t *ent)
{
	edict_t *roof = ED_Alloc ();
	roof->v.solid = SOLID_BBOX;
	roof->v.origin[0] = ent->v.origin[0];
	roof->v.origin[2] = ent->v.origin[2] + ent->v.maxs[2] + 0.25f;
	roof->v.mins[0] = roof->v.mins[1] = -24;
	roof->v.maxs[0] = roof->v.maxs[1] = 24;
	roof->v.maxs[2] = 16;
	VectorSubtract (roof->v.maxs, roof->v.mins, roof->v.size);
	SV_LinkEdict (roof, false);
}

// Peril blimp, #963 s15. The save names the train but lacks ONGROUND,
// and the monster starts just deeper than the ordinary floor probe.
static void TestEmbeddedMonster (qboolean pinned)
{
	ResetRide ();
	edict_t *monster = AddPassenger ();
	monster->v.movetype = MOVETYPE_STEP;
	monster->v.flags = FL_MONSTER;
	monster->v.origin[2] = 24 - 0.068f;
	monster->v.health = 696;
	SV_LinkEdict (monster, false);
	edict_t *others[4];
	for (int i = 0; i < countof (others); ++i)
	{
		edict_t *rider = others[i] = AddPassenger ();
		rider->v.movetype = MOVETYPE_STEP;
		rider->v.flags = FL_MONSTER | FL_ONGROUND;
		rider->v.origin[0] = (i / 2) * 48 - 64;
		rider->v.origin[1] = (i & 1) ? -48 : 48;
		rider->v.health = 200;
		SV_LinkEdict (rider, false);
	}
	lift->v.nextthink = 20;
	lift->v.velocity[0] = 21.859079f;
	lift->v.velocity[1] = -97.556259f;
	lift->v.velocity[2] = 2.226388f;
	if (pinned)
	{
		AddCeiling (monster);
		lift->v.velocity[2] = 100;
	}
	lift->v.blocked = TestFunction ("crush");
	for (int i = 0; i < 943; ++i)
	{
		SV_Physics ();
		if (pinned)
		{
			CHECK (*qc_blocks == 1 && monster->v.health == 596 && lift->v.ltime == 0);
			return;
		}
		CHECK (!*qc_blocks && monster->v.health == 696);
		for (int j = 0; j < countof (others); ++j)
			CHECK (others[j]->v.health == 200 && ED_Physics (others[j])->support.floor == NUM_FOR_EDICT (lift));
		CHECK ((int)monster->v.flags & FL_ONGROUND);
		CHECK (fabs (monster->v.origin[0] - lift->v.origin[0] - 64) < 0.01);
		CHECK (!SV_TestEntityPosition (monster));
	}
}

// #963 Immortal Lock s19. The introductory elevator slows at each
// path corner. Use the recorded heights, including a fractional final tick.
static void TestSlowingLift (void)
{
	ResetRide ();
	InitLift (lift, 0, -5251.896f);
	player->v.origin[2] += lift->v.origin[2];
	SV_LinkEdict (player, false);
	lift->v.velocity[0] = 0;
	const float heights[] = {-5876, -6132, -6260, -6266.667f};
	const float speeds[] = {-440.66669f, -256, -128, -80};
	for (int i = 0; i < countof (heights); ++i)
	{
		lift->v.velocity[2] = speeds[i];
		lift->v.nextthink = lift->v.ltime + (heights[i] - lift->v.origin[2]) / speeds[i];
		lift->v.think = qc_idle;
		for (int j = 0; j < 120 && lift->v.nextthink; ++j)
		{
			SV_Physics ();
			CHECK (((int)player->v.flags & FL_ONGROUND) && !player->v.velocity[2]);
			CHECK (fabs (player->v.origin[2] - lift->v.origin[2] - 24 - DIST_EPSILON) < 0.002);
		}
		CHECK (fabs (lift->v.origin[2] - heights[i]) < 0.04);
	}
}

// #963 Immortal Lock s16. The last partial movement before the top
// stop must carry both sizes of pickup, including saved sub-epsilon gaps.
static void TestLiftStop (void)
{
	ResetRide ();
	InitLift (lift, 0, 2785.62988f);
	lift->v.velocity[0] = 0;
	lift->v.velocity[2] = 45;
	lift->v.nextthink = (2816 - lift->v.origin[2]) / 45;
	lift->v.think = qc_idle;
	player->v.origin[2] += lift->v.origin[2];
	SV_LinkEdict (player, false);
	edict_t *items[15];
	for (int i = 0; i < countof (items); ++i)
	{
		edict_t *item = items[i] = AddPassenger ();
		item->v.solid = SOLID_TRIGGER;
		item->v.flags = FL_ITEM | FL_ONGROUND;
		item->v.origin[0] = (i % 5 - 2) * 40;
		item->v.origin[1] = (i / 5 - 2) * 40;
		item->v.mins[2] = (i & 1) ? 0 : -24;
		item->v.maxs[2] = item->v.mins[2] + 56;
		item->v.origin[2] = lift->v.origin[2] - item->v.mins[2] + 0.02637f;
		SV_LinkEdict (item, false);
	}
	for (int tick = 0; tick < 222; ++tick)
	{
		SV_Physics ();
		for (int i = 0; i < countof (items); ++i)
		{
			edict_t *item = items[i];
			CHECK (((int)item->v.flags & FL_ONGROUND) && item->v.groundentity == EDICT_TO_PROG (lift));
			CHECK (fabs (item->v.origin[2] + item->v.mins[2] - lift->v.origin[2] - 0.02637f) < 0.002);
		}
	}
	CHECK (fabs (lift->v.origin[2] - 2816) < 0.01);
}

// Immortal Lock #963. A partial-ground step can leave groundentity
// pointing at the lift while a second monster supports the first one.
static void TestStackedMonsters (qboolean upper_first, qboolean pinned, qboolean lift_last)
{
	ResetRide ();
	edict_t *first = lift_last ? lift : ED_Alloc ();
	edict_t *second = ED_Alloc ();
	if (lift_last)
	{
		lift = ED_Alloc ();
		InitLift (lift, 0, 0);
		player->v.groundentity = EDICT_TO_PROG (lift);
	}
	lift->v.origin[2] = 240; // stack crosses a spatial grid cell boundary
	lift->v.velocity[0] = 0;
	lift->v.velocity[2] = 45;
	lift->v.blocked = TestFunction ("crush");
	SV_LinkEdict (lift, false);
	player->v.origin[2] += lift->v.origin[2];
	SV_LinkEdict (player, false);
	first->v = second->v = player->v;
	first->v.origin[0] = second->v.origin[0] = 64;
	edict_t *upper = upper_first ? first : second;
	edict_t *lower = upper_first ? second : first;
	lower->v.movetype = upper->v.movetype = MOVETYPE_STEP;
	lower->v.health = 156;
	lower->v.flags = FL_MONSTER | FL_ONGROUND;
	upper->v.flags = FL_MONSTER | FL_ONGROUND | FL_PARTIALGROUND;
	upper->v.origin[2] += 56 + DIST_EPSILON;
	SV_LinkEdict (lower, false);
	SV_LinkEdict (upper, false);
	if (pinned)
		AddCeiling (upper);
	const float z = upper->v.origin[2];
	SV_Physics ();
	if (pinned)
	{
		CHECK (*qc_blocks == 1 && lift->v.ltime == 0 && upper->v.origin[2] == z);
		return;
	}
	CHECK (!*qc_blocks && fabs (upper->v.origin[2] - z - 45 * host_frametime) < 0.001);
	for (int i = 1; i < 228; ++i)
	{
		SV_Physics ();
		CHECK (!*qc_blocks && lower->v.health == 156);
		CHECK (ED_Physics (upper)->support.floor == NUM_FOR_EDICT (lower));
		CHECK (!SV_TestEntityPosition (upper) && !SV_TestEntityPosition (lower));
	}
	lower->v.origin[0] = 110;
	SV_LinkEdict (lower, false);
	SV_Physics ();
	CHECK (!*qc_blocks && upper->v.velocity[2] < 0 && !((int)upper->v.flags & FL_ONGROUND));
}

// Follow contacts across many spatial cells. The order alternates
// between top-down and bottom-up, with both actual and stale QC ground.
static void TestStack (int axis, float speed, qboolean reverse, qboolean pinned)
{
	ResetRide ();
	edict_t *stack[64];
	for (int i = 0; i < countof (stack); ++i)
		stack[reverse ? countof (stack) - i - 1 : i] = AddPassenger ();
	for (int i = 0; i < countof (stack); ++i)
	{
		edict_t *ent = stack[i];
		ent->v.movetype = i % 2 ? MOVETYPE_STEP : MOVETYPE_TOSS;
		ent->v.solid = i % 2 ? SOLID_SLIDEBOX : SOLID_BBOX;
		ent->v.origin[2] += (56 + DIST_EPSILON) * i;
		if (i && i % 3)
			ent->v.groundentity = EDICT_TO_PROG (stack[i - 1]);
		SV_LinkEdict (ent, false);
	}
	VectorCopy (vec3_origin, lift->v.velocity);
	lift->v.velocity[axis] = speed;
	lift->v.blocked = TestFunction ("crush");
	if (pinned)
		AddCeiling (stack[countof (stack) - 1]);
	for (int tick = 1; tick <= (pinned ? 1 : 12); ++tick)
	{
		SV_Physics ();
		CHECK (*qc_blocks == (pinned ? 1 : 0));
		CHECK (fabs (lift->v.origin[axis] - (pinned ? 0 : tick * speed * host_frametime)) < 0.01);
		for (int i = 0; i < countof (stack); ++i)
		{
			edict_t *ent = stack[i];
			CHECK (!ent->retain_count && ((int)ent->v.flags & FL_ONGROUND));
			CHECK (fabs (ent->v.origin[0] - 64 - lift->v.origin[0]) < 0.01);
			CHECK (fabs (ent->v.origin[2] - lift->v.origin[2] - (24 + DIST_EPSILON + i * (56 + DIST_EPSILON))) < 0.01);
			if (!pinned)
				CHECK (ED_Physics (ent)->support.floor == NUM_FOR_EDICT (i ? stack[i - 1] : lift));
		}
	}
}

// A player walks on the top of a moving stack, then leaves under
// their own power. The floor's velocity must never enter the jump.
static void TestStackJump (void)
{
	ResetRide ();
	lift->v.velocity[0] = 1200;
	edict_t *floor = AddPassenger ();
	floor->v.origin[0] = 0;
	SV_LinkEdict (floor, false);
	player->v.groundentity = EDICT_TO_PROG (floor);
	player->v.origin[2] += 56 + DIST_EPSILON;
	player->v.velocity[0] = 40;
	SV_LinkEdict (player, false);
	for (int i = 1; i <= 6; ++i)
	{
		SV_Physics ();
		CHECK (fabs (player->v.origin[0] - floor->v.origin[0] - 40 * i * host_frametime) < 0.001);
		CHECK ((int)player->v.flags & FL_ONGROUND);
	}
	const float x = player->v.origin[0];
	SetPlayerThink ("jump", false);
	SV_Physics ();
	CHECK (*qc_actions == 1 && !((int)player->v.flags & FL_ONGROUND));
	CHECK (fabs (player->v.origin[0] - x - 40 * host_frametime) < 0.001);
	CHECK (player->v.velocity[0] == 40 && fabs (player->v.velocity[2] - (270 - 800 * host_frametime)) < 0.001);
}

// A platform may move farther than the thickness of a passenger.
// The upper object then intersects the new brush as well as resting
// on the lower object. It must receive exactly one translation.
static void TestThinStack (void)
{
	ResetRide ();
	lift->v.velocity[0] = 0;
	lift->v.velocity[2] = 2000;
	lift->v.blocked = TestFunction ("crush");
	edict_t *top = AddPassenger ();
	edict_t *base = AddPassenger ();
	base->v.maxs[2] = -16;
	base->v.size[2] = 8;
	SV_LinkEdict (base, false);
	top->v.origin[2] += 8 + DIST_EPSILON;
	top->v.groundentity = EDICT_TO_PROG (base);
	SV_LinkEdict (top, false);
	for (int i = 0; i < 5; ++i)
	{
		SV_Physics ();
		CHECK (!*qc_blocks && ED_Physics (top)->support.floor == NUM_FOR_EDICT (base));
		CHECK (!top->retain_count && !base->retain_count);
		CHECK (fabs (top->v.origin[2] - base->v.origin[2] - 8 - DIST_EPSILON) < 0.001);
	}
}

static void TestFastRide (int axis, float speed)
{
	ResetRide ();
	lift->v.blocked = TestFunction ("crush");
	VectorCopy (vec3_origin, lift->v.velocity);
	lift->v.velocity[axis] = speed;
	const float offsets[] = {0, 36, -36};
	edict_t	   *riders[] = {player, AddPassenger (), AddPassenger ()};
	riders[1]->v.movetype = MOVETYPE_STEP;
	for (int i = 0; i < countof (riders); ++i)
	{
		riders[i]->v.origin[0] = offsets[i];
		riders[i]->v.health = 100;
		SV_LinkEdict (riders[i], false);
	}
	for (int tick = 1; tick <= 90; ++tick)
	{
		SV_Physics ();
		CHECK (!*qc_blocks && fabs (lift->v.origin[axis] - tick * speed * host_frametime) < 0.01);
		for (int i = 0; i < countof (riders); ++i)
		{
			edict_t *ent = riders[i];
			CHECK (ent->v.health == 100 && ((int)ent->v.flags & FL_ONGROUND));
			CHECK (ent->v.groundentity == EDICT_TO_PROG (lift));
			CHECK (fabs (ent->v.origin[0] - lift->v.origin[0] - offsets[i]) < 0.01);
			CHECK (fabs (ent->v.origin[2] - lift->v.origin[2] - 24 - DIST_EPSILON) < 0.01);
		}
	}
}

// #648 and #963 A train accelerates, turns, descends to a path
// corner, stops, then reverses. Each change is made by its own think.
static const vec3_t route[] = {{0, 0, 0}, {100, 0, 0}, {700, 0, 0}, {0, 700, 0}, {0, 0, -100}, {0, 0, 0}, {0, 0, 100}, {0, 0, 0}};

static void TestTrainRoute (void)
{
	ResetRide ();
	edict_t *previous = lift;
	for (int i = 1; i < countof (route); ++i)
	{
		edict_t *corner = ED_Alloc ();
		VectorCopy (route[i], corner->v.movedir);
		corner->v.ltime = (i == 4 || i == 6) ? 3.84f : 0.125f;
		previous->v.goalentity = EDICT_TO_PROG (corner);
		previous = corner;
	}
	lift->v.think = TestFunction ("next_corner");
	lift->v.nextthink = 0.125f;
	VectorCopy (route[0], lift->v.velocity);
	edict_t	   *item = AddPassenger ();
	const float base = player->v.origin[2];
	for (int tick = 0; tick < 650 && *qc_actions < countof (route) - 1; ++tick)
	{
		SV_Physics ();
		CHECK (fabs (player->v.origin[0] - lift->v.origin[0]) < 0.01);
		CHECK (fabs (player->v.origin[1] - lift->v.origin[1]) < 0.01);
		CHECK (fabs (player->v.origin[2] - lift->v.origin[2] - base) < 0.01);
		CHECK (fabs (item->v.origin[2] - player->v.origin[2]) < 0.01);
		CHECK ((int)player->v.flags & FL_ONGROUND);
		if (*qc_actions == 5)
			CHECK (fabs (lift->v.origin[2] + 384) < 0.01);
	}
	CHECK (*qc_actions == countof (route) - 1 && fabs (lift->v.origin[2]) < 0.01);
}

// A wall stops the front rider short. The rear rider would end up inside
// them if the final position check ignored both riders like the sweep does.
static void TestPinnedRiders (qboolean player_first)
{
	ResetRide ();
	lift->v.velocity[0] = 2000;
	lift->v.blocked = TestFunction ("crush");
	passenger = AddPassenger ();
	player->v.origin[0] = player_first ? 36 : 0;
	passenger->v.origin[0] = player_first ? 0 : 36;
	SV_LinkEdict (player, false);
	SV_LinkEdict (passenger, false);

	edict_t *wall = ED_Alloc ();
	wall->v.solid = SOLID_BBOX;
	wall->v.origin[0] = 71;
	wall->v.origin[2] = 32;
	VectorCopy (player->v.mins, wall->v.mins);
	VectorCopy (player->v.maxs, wall->v.maxs);
	VectorCopy (player->v.size, wall->v.size);
	SV_LinkEdict (wall, false);

	SV_Physics ();
	CHECK (*qc_blocks == 1 && lift->v.ltime == 0);
	CHECK (player->v.origin[0] == (player_first ? 36 : 0) && passenger->v.origin[0] == (player_first ? 0 : 36));
	CHECK (!SV_TestEntityPosition (player) && !SV_TestEntityPosition (passenger));
}

static void TestCrowdedStep (qboolean pinned, qboolean jump, float vertical, float front_speed)
{
	ResetRide ();
	edict_t *low = ED_Alloc ();
	InitLift (lift, 128, 12);
	InitLift (low, -128, 0);
	lift->v.velocity[0] = -2000;
	low->v.velocity[0] = front_speed;
	lift->v.velocity[2] = low->v.velocity[2] = vertical;
	lift->v.blocked = low->v.blocked = TestFunction ("crush");
	player->v.health = 100;
	player->v.groundentity = EDICT_TO_PROG (low);
	player->v.origin[0] = -24;
	SV_LinkEdict (player, false);
	passenger = AddPassenger ();
	passenger->v.origin[0] = -60;
	// A fixed obstacle in the same spot really does pin the player.
	if (pinned)
		passenger->v.movetype = MOVETYPE_NONE;
	SV_LinkEdict (passenger, false);
	if (jump)
		SetPlayerThink ("jump", true);
	if (front_speed != lift->v.velocity[0])
	{
		// Start or reverse the leading section after the grid was built.
		player->v.goalentity = EDICT_TO_PROG (lift);
		SetPlayerThink ("start_section", true);
	}
	SV_Physics ();
	CHECK (low->v.velocity[0] == lift->v.velocity[0]);
	if (pinned)
	{
		CHECK (*qc_blocks == 1 && player->v.health == 0);
		CHECK (lift->v.origin[0] == 128 && lift->v.ltime == 0);
		return;
	}
	CHECK (*qc_actions == jump && !*qc_blocks && player->v.health == 100);
	if (jump)
	{
		// The raised step catches the player's side. It can displace the
		// player but must not add the train speed to the jump velocity.
		CHECK (!((int)player->v.flags & FL_ONGROUND) && player->v.velocity[0] == 0);
		CHECK (fabs (player->v.velocity[2] - (270 - sv_gravity.value * host_frametime)) < 0.001);
	}
	CHECK (fabs (player->v.origin[0] - low->v.origin[0] - 104) < 0.01);
	CHECK (fabs (passenger->v.origin[0] - low->v.origin[0] - 68) < 0.01);
}

// PlayerPostThink can replace groundentity after the walk, leaving the
// ground flag set. Neither half of the platform may reclaim the launch.
static void TestSeamLaunch (qboolean reverse)
{
	ResetRide ();
	edict_t *second = ED_Alloc ();
	InitLift (lift, -128, 0);
	InitLift (second, 128, 0);
	lift->v.velocity[0] = 0;
	lift->v.velocity[1] = second->v.velocity[1] = 100;
	player->v.groundentity = reverse ? EDICT_TO_PROG (second) : EDICT_TO_PROG (lift);
	SV_Physics ();
	const float y = player->v.origin[1], z = player->v.origin[2];
	CHECK (y > 0 && y == lift->v.origin[1]);

	pr_global_struct->PlayerPostThink = TestFunction ("reassign");
	SV_Physics ();
	CHECK (*qc_actions == 1 && !player->v.groundentity && player->v.origin[1] == y);
	pr_global_struct->PlayerPostThink = qc_idle;
	SV_Physics ();
	CHECK (player->v.origin[1] == y && player->v.origin[2] > z);
	CHECK (!((int)player->v.flags & FL_ONGROUND) && fabs (player->v.velocity[2] - (600 - sv_gravity.value * host_frametime)) < 0.001);
}

typedef enum
{
	SINGLE_BRUSH,
	SOURCE_FIRST,
	DESTINATION_FIRST
} crossing_t;

// The named floor wins lateral ties. Either section can carry a split lift rider.
// A second zero-length sweep would fire the newly entered trigger twice.
static void TestSeamOwner (qboolean reverse, float speed, float other_speed, float vertical)
{
	ResetRide ();
	edict_t *second = ED_Alloc ();
	edict_t *left = reverse ? second : lift;
	edict_t *right = reverse ? lift : second;
	InitLift (left, -128, 0);
	InitLift (right, 128, 0);
	left->v.velocity[0] = right->v.velocity[0] = 0;
	left->v.velocity[1] = speed;
	right->v.velocity[1] = other_speed;
	left->v.velocity[2] = right->v.velocity[2] = vertical;
	player->v.groundentity = EDICT_TO_PROG (left);
	player->v.health = 100;

	// A saved pickup can sit a fraction above the clipping gap.
	edict_t *item = AddPassenger ();
	item->v.solid = SOLID_TRIGGER;
	item->v.flags = FL_ITEM | FL_ONGROUND;
	item->v.origin[0] = 0;
	item->v.origin[1] = -72;
	item->v.origin[2] = 24.04f;
	SV_LinkEdict (item, false);

	edict_t *trigger = ED_Alloc ();
	trigger->v.solid = SOLID_TRIGGER;
	trigger->v.touch = TestFunction ("medkit");
	trigger->v.origin[1] = 20;
	trigger->v.origin[2] = player->v.origin[2];
	SV_LinkEdict (trigger, false);

	const float z = player->v.origin[2];
	for (int tick = 1; tick <= 3; ++tick)
	{
		SV_Physics ();
		CHECK (fabs (player->v.origin[1] - tick * speed * host_frametime) < 0.001);
		CHECK (fabs (player->v.origin[2] - z - tick * vertical * host_frametime) < 0.001);
		CHECK (fabs (item->v.origin[1] + 72 - player->v.origin[1]) < 0.001);
		CHECK (fabs (item->v.origin[2] - left->v.origin[2] - 24.04f) < 0.001);
		CHECK ((int)item->v.flags & FL_ONGROUND);
		if (tick == 1)
			CHECK (*qc_actions == (speed != 0));
		if (!vertical)
			CHECK (player->v.groundentity == EDICT_TO_PROG (left));
		CHECK (player->v.velocity[1] == 0 && !SV_TestEntityPosition (player));
	}

	// A neighboring section that rises into the player must still push them.
	if (!speed)
	{
		right->v.velocity[1] = 0;
		right->v.velocity[2] = 360;
		SV_Physics ();
		CHECK (fabs (player->v.origin[2] - z - 360 * host_frametime) < 0.001 && !SV_TestEntityPosition (player));
	}
}

static void TestFastCrossing (int axis, float speed, float step, crossing_t layout)
{
	ResetRide ();
	edict_t		  *left = lift, *right = lift;
	const qboolean single = layout == SINGLE_BRUSH;
	if (single)
	{
		lift->v.modelindex = 2;
		lift->v.maxs[2] = 12;
		VectorSubtract (lift->v.maxs, lift->v.mins, lift->v.size);
		SV_LinkEdict (lift, false);
	}
	else
	{
		edict_t *second = ED_Alloc ();
		left = layout == DESTINATION_FIRST ? second : lift;
		right = layout == DESTINATION_FIRST ? lift : second;
		InitLift (left, -128, 0);
		InitLift (right, 128, step);
	}
	VectorCopy (vec3_origin, lift->v.velocity);
	left->v.velocity[axis] = speed;
	right->v.velocity[axis] = speed;
	left->v.blocked = right->v.blocked = TestFunction ("crush");
	player->v.health = 100;
	player->v.groundentity = EDICT_TO_PROG (left);
	player->v.origin[0] = -64;
	player->v.velocity[0] = 240;
	SV_LinkEdict (player, false);

	const float start = left->v.origin[axis];
	for (int tick = 1; tick <= 36; ++tick)
	{
		SV_Physics ();
		const float x = player->v.origin[0] - (left->v.origin[0] + (single ? 0 : 128));
		const float expected = -64 + tick * 240 * host_frametime;
		CHECK (!*qc_blocks && player->v.health == 100);
		CHECK (single || fabs (right->v.origin[0] - left->v.origin[0] - 256) < 0.01);
		CHECK (fabs (x - expected) < 0.01);
		CHECK (fabs (player->v.origin[1] - left->v.origin[1]) < 0.01);
		CHECK (fabs (left->v.origin[axis] - start - tick * speed * host_frametime) < 0.01);
		CHECK ((int)player->v.flags & FL_ONGROUND);
		CHECK (!SV_TestEntityPosition (player));
	}
	CHECK (player->v.groundentity == EDICT_TO_PROG (right));
	CHECK (fabs (player->v.origin[2] - 24 - DIST_EPSILON - step) < 0.001);
}

// #700, #963 Peril mountain s17. The health and shells think before
// the train, naming it without FL_ONGROUND. Keep the large map coordinates
// and small Y drift. Walk into the car wall as it climbs.
static void TestCableCar (void)
{
	ResetWorld ();
	edict_t *items[] = {ED_Alloc (), ED_Alloc ()};
	lift = ED_Alloc ();
	InitLift (lift, 252.137695f, 157.385452f);
	lift->v.origin[1] = -0.063309f;
	lift->v.modelindex = 3;
	VectorCopy (models[3].mins, lift->v.mins);
	VectorCopy (models[3].maxs, lift->v.maxs);
	VectorSubtract (lift->v.maxs, lift->v.mins, lift->v.size);
	const vec3_t speed = {169.660263f, -0.042600f, 105.902771f};
	VectorCopy (speed, lift->v.velocity);
	lift->v.blocked = TestFunction ("crush");
	SV_LinkEdict (lift, false);

	ED_LoadEdict (
		"movetype 3 solid 3 health 100 flags 4616 groundentity 4 origin \"-8202.758789 -1485.037476 -5738.603516\" "
		"mins \"-16 -16 -24\" maxs \"16 16 32\" size \"32 32 56\" }",
		1);
	ED_LoadEdict (
		"movetype 6 solid 1 flags 256 groundentity 4 origin \"-8431.859375 -1534.065308 -5762.603516\" "
		"mins \"-16 -16 0\" maxs \"16 16 56\" size \"32 32 56\" }",
		2);
	ED_LoadEdict (
		"movetype 6 solid 1 flags 256 groundentity 4 origin \"-8407.859375 -1472.065308 -5762.603516\" "
		"mins \"-16 -16 0\" maxs \"16 16 56\" size \"32 32 56\" }",
		3);
	for (int tick = 1; tick <= 144; ++tick)
	{
		player->v.velocity[0] = 120;
		SV_Physics ();
		CHECK (!*qc_blocks && player->v.health == 100 && !SV_TestEntityPosition (player));
		CHECK ((int)player->v.flags & FL_ONGROUND);
		CHECK (fabs (lift->v.origin[0] - 252.137695 - tick * speed[0] * host_frametime) < 0.01);
		CHECK (fabs (player->v.origin[0] - lift->v.origin[0] + 8438 + 16 + DIST_EPSILON) < 0.01);
		CHECK (fabs (player->v.origin[2] - lift->v.origin[2] + 5920 - 24 - DIST_EPSILON) < 0.05);
		for (int i = 0; i < countof (items); ++i)
		{
			edict_t *item = items[i];
			CHECK (fabs (item->v.origin[2] - player->v.origin[2] + 24) < 0.05);
			CHECK ((int)item->v.flags & FL_ONGROUND);
			CHECK (item->v.groundentity == EDICT_TO_PROG (lift));
		}
	}
}

static void TestFastJump (int axis, float speed)
{
	ResetRide ();
	VectorCopy (vec3_origin, lift->v.velocity);
	lift->v.velocity[axis] = speed;
	player->v.health = 100;
	SV_Physics ();
	vec3_t takeoff;
	VectorCopy (player->v.origin, takeoff);
	SetPlayerThink ("jump", true);
	lift->v.blocked = TestFunction ("crush");
	for (int tick = 1; tick <= 12; ++tick)
	{
		SV_Physics ();
		pr_global_struct->PlayerPreThink = qc_idle;
		CHECK (*qc_actions == 1 && !*qc_blocks && player->v.health == 100 && !SV_TestEntityPosition (player));
		CHECK (player->v.origin[0] == takeoff[0] && player->v.velocity[0] == 0);
		CHECK (fabs (player->v.velocity[2] - (270 - tick * sv_gravity.value * host_frametime)) < 0.001);
		CHECK (!((int)player->v.flags & FL_ONGROUND));
		if (axis == 2 && speed > 0)
			CHECK (player->v.origin[2] >= lift->v.origin[2] + 24);
	}
}

// #963 QBJ2. Repeated jumps on a rising lift must never accumulate
// speed. On descent the player must leave the deck and fall back onto it.
static void TestRepeatedJump (float speed)
{
	ResetRide ();
	lift->v.velocity[0] = 0;
	lift->v.velocity[2] = speed;
	SV_Physics ();
	for (int jump = 1; jump <= 3; ++jump)
	{
		CHECK (player->v.velocity[2] == 0);
		SetPlayerThink ("jump", true);
		SV_Physics ();
		pr_global_struct->PlayerPreThink = qc_idle;
		CHECK (fabs (player->v.velocity[2] - (270 - sv_gravity.value * host_frametime)) < 0.001);
		CHECK (!((int)player->v.flags & FL_ONGROUND));
		for (int tick = 0; tick < 180 && !((int)player->v.flags & FL_ONGROUND); ++tick)
		{
			CHECK (player->v.velocity[2] < 270 && !SV_TestEntityPosition (player));
			SV_Physics ();
		}
		CHECK (*qc_actions == jump && ((int)player->v.flags & FL_ONGROUND));
		CHECK (player->v.groundentity == EDICT_TO_PROG (lift));
		CHECK (fabs (player->v.origin[2] - lift->v.origin[2] - 24) < 0.1);
	}
}

// #771 Exercise a long chain and the same number of unrelated movers.
// Each section must advance once and release its traversal references.
static void TestSections (int spacing, int count)
{
	ResetRide ();
	for (int i = 0; i < count; ++i)
	{
		edict_t *part = i ? ED_Alloc () : lift;
		InitLift (part, i * spacing, 0);
		part->v.velocity[0] = 2000;
	}
	SV_Physics ();
	for (int i = 0; i < count; ++i)
	{
		edict_t *part = EDICT_NUM (i + 2);
		CHECK (fabs (part->v.origin[0] - (float)(i * spacing + 2000 * host_frametime)) < 0.01);
		CHECK (!part->retain_count);
	}
	CHECK (player->v.origin[0] == lift->v.origin[0]);
}

// The player spans eight grid cells. Repeated setorigin calls can
// produce more entries than there are edicts, all for a single rider.
void TestSectionCounts (void)
{
	extern cvar_t sv_speeds;
	extern double sv_speeds_candidates;
	sv_fastpushmove.value = sv_speeds.value = 1;
	ResetRide ();
	sv_speeds_candidates = 0;
	*TestFloat ("relinks") = MAX_EDICTS / 8 + 1;
	pr_global_struct->PlayerPreThink = TestFunction ("relink");
	SV_Physics ();
	CHECK (sv_speeds_candidates > MAX_EDICTS);
	CHECK (player->v.origin[0] == lift->v.origin[0] && !player->retain_count);

	for (int count = 32; count <= 2048; count *= 8)
		for (int spacing = 256; spacing <= 1024; spacing *= 4)
		{
			sv_speeds_candidates = 0;
			TestSections (spacing, count);
			// Count raw candidates including multi-cell duplicates.
			// One full scan per pusher would exceed this even at 32.
			CHECK (sv_speeds_candidates > 0 && sv_speeds_candidates <= 12 * count);
		}
}

static void PartThink (void)
{
	CHECK (PROG_TO_EDICT (pr_global_struct->self) == EDICT_NUM (2 + calls));
	// All equal-duration sections ahead must have already translated.
	// When the rear stops earlier, the other two still await their turn.
	if (!calls && lift->v.ltime < EDICT_NUM (3)->v.nextthink)
		CHECK (EDICT_NUM (4)->v.origin[0] == 512);
	else
		CHECK (EDICT_NUM (4)->v.origin[0] > 512);
	++calls;
}

static void TestPusherThinkOrder (qboolean stop_early)
{
	ResetRide ();
	SetHook (PartThink);
	for (int i = 0; i < 3; ++i)
	{
		edict_t *part = i ? ED_Alloc () : lift;
		InitLift (part, i * 256, 0);
		part->v.velocity[0] = 2000;
		part->v.nextthink = host_frametime * (stop_early && !i ? 0.25 : 0.5);
		part->v.think = qc_callback;
	}
	if (!stop_early)
	{
		EDICT_NUM (3)->v.origin[0] = 2048;
		SV_LinkEdict (EDICT_NUM (3), false);
		// Join the train in PlayerPreThink, after the grid has been built.
		player->v.goalentity = EDICT_TO_PROG (EDICT_NUM (3));
		pr_global_struct->PlayerPreThink = TestFunction ("join_section");
	}
	SV_Physics ();
	CHECK (calls == 3);
	for (int i = 0; i < 3; ++i)
	{
		edict_t *part = EDICT_NUM (i + 2);
		CHECK (fabs (part->v.origin[0] - i * 256 - (stop_early && !i ? 500 : 1000) * host_frametime) < 0.001);
		CHECK (!part->retain_count);
	}
}

// The front section moves first. Its rider crosses a trigger while the
// rear section is waiting. Re-read the rear section before translating it.
static void CheckRearSection (void)
{
	CHECK (PROG_TO_EDICT (pr_global_struct->other) == player);
	CHECK (lift->v.origin[0] == 0);
	++calls;
}

static void TestSectionTouch (void)
{
	ResetRide ();
	edict_t *front = ED_Alloc ();
	InitLift (front, 256, 0);
	front->v.velocity[0] = lift->v.velocity[0] = 2000;
	player->v.origin[0] = 256;
	player->v.groundentity = EDICT_TO_PROG (front);
	SV_LinkEdict (player, false);

	edict_t *trigger = ED_Alloc ();
	trigger->v.solid = SOLID_TRIGGER;
	trigger->v.touch = TestFunction ("reverse_rear");
	trigger->v.goalentity = EDICT_TO_PROG (lift);
	trigger->v.origin[0] = 288;
	trigger->v.origin[2] = player->v.origin[2];
	SetHook (CheckRearSection);
	SV_LinkEdict (trigger, false);
	SV_Physics ();
	CHECK (calls == 1 && !front->retain_count && !lift->retain_count);
	CHECK (fabs (lift->v.origin[0] + 200 * host_frametime) < 0.001);
	CHECK (fabs (front->v.origin[0] - 256 - 2000 * host_frametime) < 0.001);
	CHECK (player->v.origin[0] == front->v.origin[0]);
}

static void CheckRollback (void)
{
	CHECK (PROG_TO_EDICT (pr_global_struct->other) == (passenger ? passenger : player));
	CHECK (lift->v.origin[2] == 0 && lift->v.ltime == 0);
	// Legacy blocked callbacks see earlier riders still displaced.
	const qboolean legacy = sv_gameplayfix_elevators.value < 3;
	const float	   z = 24 + DIST_EPSILON;
	CHECK (player->v.origin[2] == z + (legacy && passenger ? 100 * (float)host_frametime : 0));
	if (passenger)
	{
		CHECK (passenger->v.origin[2] == z);
		CHECK (passenger->v.origin[0] == (*qc_actions ? 68 : 64));
		CHECK (!!((int)passenger->v.flags & FL_ONGROUND) == !legacy);
	}
	++calls;
}

static void Pickup (void)
{
	CHECK (PROG_TO_EDICT (pr_global_struct->other) == player);
	++calls;
}

// #1028 Fading Embers s1 already contains a flattened trigger. The
// closest the player can reach on foot is 32 units from its center.
static void TestSavedPickup (void)
{
	ResetRide ();
	const hull_t original = models[0].hulls[1];
	hull_t		*hull = &models[0].hulls[1];
	VectorCopy (player->v.mins, hull->clip_mins);
	VectorCopy (player->v.maxs, hull->clip_maxs);
	const char *record = "movetype 6 solid 1 flags 768 groundentity 2 origin \"-704 960 -959.96875\" "
						 "mins \"0 0 -24\" maxs \"0 0 -24\" size \"32 32 56\" }";
	ED_LoadEdict (record, 3);
	edict_t *item = EDICT_NUM (3);
	CHECK (VectorCompare (item->v.mins, player->v.mins) && VectorCompare (item->v.maxs, player->v.maxs));
	item->v.touch = qc_callback;
	SetHook (Pickup);
	VectorCopy (item->v.origin, player->v.origin);
	player->v.origin[1] = 992;
	SV_LinkEdict (player, true);
	CHECK (calls == 1);
	// A custom point trigger with a different saved size is ambiguous.
	ED_LoadEdict ("solid 1 flags 768 mins \"0 0 -24\" maxs \"0 0 -24\" size \"16 16 56\" }", 4);
	CHECK (VectorCompare (EDICT_NUM (4)->v.mins, EDICT_NUM (4)->v.maxs));
	models[0].hulls[1] = original;
}

// #1028 A pickup squeezed against a plinth must remain touchable after
// the plinth retracts. Collapsing it like a corpse loses its trigger box.
static void TestSqueezedPickup (void)
{
	ResetRide ();
	edict_t *item = AddPassenger ();
	item->v.solid = SOLID_TRIGGER;
	item->v.flags = FL_ITEM | FL_ONGROUND;
	SV_LinkEdict (item, false);
	AddCeiling (item);
	lift->v.velocity[2] = 100;
	SV_Physics ();
	CHECK (lift->v.ltime > 0);
	CHECK (item->v.mins[0] == -16 && item->v.maxs[0] == 16);
	CHECK (item->v.mins[2] == -24 && item->v.maxs[2] == 32);
	lift->v.velocity[2] = -100;
	SV_Physics ();
	item->v.touch = qc_callback;
	SetHook (Pickup);
	VectorCopy (item->v.origin, player->v.origin);
	player->v.origin[0] += 40; // reach the expanded item box from the side
	SV_LinkEdict (player, true);
	CHECK (calls == 1);
}

// Legacy movement dispatches the type selected after PlayerPreThink.
// Contact mode uses the state left by the scheduled think.
static void TestPlayerThinkMoveType (int mode)
{
	ResetRide ();
	sv_gameplayfix_elevators.value = mode;
	lift->v.velocity[0] = 0;
	player->v.velocity[0] = 144;
	SetPlayerThink ("freeze_player", false);
	SV_Physics ();
	CHECK (*qc_actions == 1 && player->v.movetype == MOVETYPE_NONE);
	CHECK (fabs (player->v.origin[0] - (mode == 3 ? 0 : 144 * host_frametime)) < 0.001);
	const float x = player->v.origin[0];
	SV_Physics ();
	CHECK (player->v.origin[0] == x);
}

// Modes 0-2 disagree about who gets the original epsilon nudge.
// Mode 3 resolves the same shallow contact using the floor trace.
static void TestPusherMode (int mode, qboolean client)
{
	ResetRide ();
	sv_gameplayfix_elevators.value = mode;
	edict_t *rider = client ? player : AddPassenger ();
	rider->v.movetype = MOVETYPE_TOSS;
	rider->v.origin[2] = 24 - DIST_EPSILON / 2;
	SV_LinkEdict (rider, false);
	lift->v.blocked = TestFunction ("crush");

	SV_Physics ();
	const qboolean blocked = mode == 0 || (mode == 1 && !client);
	CHECK (*qc_blocks == blocked && (lift->v.ltime == 0) == blocked);
	CHECK (!rider->retain_count && !lift->retain_count);
	CHECK (!!ED_Physics (rider)->support.pusher == (mode == 3));
	if (!blocked)
		CHECK (!SV_TestEntityPosition (rider));
}

typedef enum
{
	BLOCK_PLAYER,
	BLOCK_PASSENGER,
	SHIFT_PASSENGER
} rollback_case_t;

static void TestRollback (int mode, rollback_case_t scenario)
{
	ResetRide ();
	sv_gameplayfix_elevators.value = mode;
	if (scenario != BLOCK_PLAYER)
		passenger = AddPassenger ();
	lift->v.velocity[0] = 0;
	lift->v.velocity[2] = 100;
	lift->v.goalentity = EDICT_TO_PROG (player);
	lift->v.blocked = TestFunction ("reverse_lift");
	SetHook (CheckRollback);
	AddCeiling (passenger ? passenger : player);
	// The player's touch shifts the pending blocker sideways. Undo the
	// lift's vertical push but preserve the position written by QuakeC.
	if (scenario == SHIFT_PASSENGER)
		AddRiderTrigger ("move_rider", 2, 4, 0);
	SV_Physics ();
	CHECK (*qc_actions == (scenario == SHIFT_PASSENGER));
	CHECK (calls == 1 && lift->v.velocity[2] == -100);
	CHECK (!ED_Physics (player)->support.carry_frame);
	CHECK (!!((int)player->v.flags & FL_ONGROUND) == (mode < 3) && player->v.movetype == MOVETYPE_TOSS);
	CHECK (player->v.velocity[2] == 600);
	if (passenger)
		CHECK (passenger->free && !passenger->retain_count);
}

// Server side of #256, #309 and #953. A non-default think interval
// must be sent, and prediction must end where the train stops.
void TestRiderInterpolation (void)
{
	ResetRide ();
	passenger = AddPassenger ();
	passenger->v.movetype = MOVETYPE_STEP;
	passenger->v.nextthink = qcvm->time;
	passenger->v.think = TestFunction ("animate");
	lift->v.nextthink = 0.04f;
	lift->v.think = qc_idle;
	SV_Physics ();
	CHECK (*qc_actions == 1 && passenger->sendinterval && !passenger->sendinterval_default);
	CHECK (passenger->lastthink == 1 && fabs (passenger->predthinkpos[0] - 68) < 0.001);

	// A scripted value between edict slots cannot supply a velocity.
	passenger->v.groundentity = EDICT_TO_PROG (lift) - 1;
	passenger->v.nextthink = qcvm->time;
	lift->v.velocity[0] = 0;
	SV_Physics ();
	CHECK (*qc_actions == 2 && !passenger->lastthink);
	CHECK (passenger->v.groundentity == EDICT_TO_PROG (lift) - 1);
}

// #700 rm_resurgence. Sweep past a retracted shaft door at the reported
// frame intervals. Moving its lip one unit inside the shaft must block.
static void TestShaftDoor (qboolean obstructed)
{
	const double saved = host_frametime;
	const double intervals[] = {0.013888, 0.0138888, 0.01388888, 0.013889, 0.01388, 1.0 / HOST_NETITERVAL_FREQ};
	for (int i = 0; i < countof (intervals); ++i)
	{
		host_frametime = intervals[i];
		ResetRide ();
		lift->v.origin[0] = 2662;
		lift->v.origin[1] = -2601;
		lift->v.origin[2] = -1791;
		SV_LinkEdict (lift, false);
		VectorCopy (lift->v.origin, player->v.origin);
		player->v.origin[2] += 24 + DIST_EPSILON;
		SV_LinkEdict (player, false);
		edict_t *door = ED_Alloc ();
		door->v.solid = SOLID_BBOX;
		VectorCopy (player->v.origin, door->v.origin);
		door->v.origin[0] += obstructed ? 15 : 16 + DIST_EPSILON;
		door->v.origin[2] += 92;
		door->v.mins[1] = -32;
		door->v.maxs[1] = 32;
		door->v.maxs[0] = door->v.maxs[2] = 16;
		VectorSubtract (door->v.maxs, door->v.mins, door->v.size);
		SV_LinkEdict (door, false);
		lift->v.blocked = TestFunction ("crush");
		lift->v.velocity[0] = 0;
		lift->v.think = qc_idle;
		for (int leg = 0; leg < 2 && !*qc_blocks; ++leg)
		{
			lift->v.nextthink = lift->v.ltime + 1;
			lift->v.velocity[2] = leg ? -160 : 160;
			for (int tick = 0; tick < 80 && lift->v.nextthink && !*qc_blocks; ++tick)
			{
				SV_Physics ();
				CHECK (fabs (player->v.origin[2] - lift->v.origin[2] - 24 - DIST_EPSILON) < 0.01);
			}
			if (!obstructed)
				CHECK (!lift->v.nextthink && fabs (lift->v.origin[2] - (leg ? -1791 : -1631)) < 0.02);
		}
		CHECK (*qc_blocks == obstructed);
	}
	host_frametime = saved;
}

void TestSaves (void)
{
	TestCableCar ();
	TestShaftDoor (false);
	TestShaftDoor (true);
	TestBonk (2);
	TestBonk (3);
	TestSavedPickup ();
	TestReload ();
	TestReusedRider ();
	TestSpawnRider (false);
	TestSpawnRider (true);
	TestDisabledGround ();
	TestScriptedGround ();
	TestSlowingLift ();
	TestLiftStop ();
	TestEmbeddedMonster (false);
	TestEmbeddedMonster (true);
}

void TestPushers (void)
{
	for (int order = 0; order < 2; ++order)
	{
		TestPinnedRiders (order);
		TestSeamLaunch (order);
		TestSeamOwner (order, 360, 360, 0);
		TestSeamOwner (order, 360, -360, 0);
		TestSeamOwner (order, 0, 360, 0);
		TestSeamOwner (order, 360, 360, -30);
		TestSeamOwner (order, 360, 360, -360);
		TestSeamOwner (order, 360, 360, 30);
		TestSeamOwner (order, 360, 360, 360);
	}
	TestTrainRoute ();
	TestRelease ("launch", true);
	TestRelease ("launch", false);
	TestRelease ("toss", false);
	TestRelease ("reassign", false);
	TestRelease ("relocate", false);
	TestJumpWithoutInertia (true, false);
	TestJumpWithoutInertia (true, true);
	TestJumpWithoutInertia (false, false);
	TestJumpWithoutInertia (false, true);
	for (int mode = 0; mode <= 3; ++mode)
	{
		TestPlayerThinkMoveType (mode);
		TestRiderTrigger ("move_rider", mode);
		TestPusherMode (mode, true);
		TestPusherMode (mode, false);
		TestRollback (mode, BLOCK_PLAYER);
		TestRollback (mode, BLOCK_PASSENGER);
		TestRollback (mode, SHIFT_PASSENGER);
	}
	TestSqueezedPickup ();
	TestReciprocalTouch ();
	TestPostThink ();
	TestRiderTrigger ("remove_rider", 3);
	TestRiderTrigger ("launch_rider", 3);
	TestRiderTrigger ("resize_rider", 3);
	TestRideDrift ();
	TestFirstStoppedTick ();
	TestTwoThinks ("relocate");
	TestTwoThinks ("raise_bounds");
	TestLowGravity (true);
	TestLowGravity (false);
	for (int order = 0; order < 4; ++order)
	{
		TestStackedMonsters ((order & 1) != 0, false, (order & 2) != 0);
		TestStackedMonsters ((order & 1) != 0, true, (order & 2) != 0);
	}
	TestStackJump ();
	TestThinStack ();
	TestStack (2, 2000, true, false);
	TestStack (2, -2000, false, false);
	TestStack (0, 2000, true, false);
	TestStack (2, 2000, false, true);
	TestCrowdedStep (false, false, 0, -2000);
	TestCrowdedStep (false, false, 0, 0);
	TestCrowdedStep (false, false, 0, 2000);
	TestCrowdedStep (false, false, -120, -2000);
	TestCrowdedStep (false, false, 120, -2000);
	TestCrowdedStep (false, true, 0, -2000);
	TestCrowdedStep (true, false, 0, -2000);
	TestPusherThinkOrder (false);
	TestPusherThinkOrder (true);
	TestSectionTouch ();
	TestSections (256, 32);
	TestSections (1024, 32);
	for (int sign = -1; sign <= 1; sign += 2)
	{
		TestRepeatedJump (sign * 600);
		TestFastJump (0, sign * 2000);
		TestFastJump (2, sign * 2000);
		TestFastRide (0, sign * 2000);
		TestFastRide (2, sign * 2000);
		for (int axis = 0; axis < 2; ++axis)
		{
			TestFastCrossing (axis, sign * 2000, 12, SINGLE_BRUSH);
			for (int step = -12; step <= 12; step += 12)
			{
				TestFastCrossing (axis, sign * 2000, step, SOURCE_FIRST);
				TestFastCrossing (axis, sign * 2000, step, DESTINATION_FIRST);
			}
		}
	}
	for (int slot = 0; slot < 3; ++slot)
	{
		TestSplitLift (slot, true, true);
		TestSplitLift (slot, false, true);
		TestSplitLift (slot, true, false);
		TestSplitLift (slot, false, false);
	}
}
