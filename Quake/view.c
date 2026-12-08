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
// view.c -- player eye positioning

#include "quakedef.h"
#include "stance.h"
#include "sv_stance.h"
#include "editor_ui.h"
#include "model_editor.h"
#include "faceposer.h"
#include "view_motion.h"
#include "view_spring.h"

/*

The view is allowed to move slightly from it's true position for bobbing,
but if it exceeds 8 pixels linear distance (spherical, not box), the list of
entities sent from the server may not include everything in the pvs, especially
when crossing a water boudnary.

*/

cvar_t scr_ofsx = {"scr_ofsx", "0", CVAR_NONE};
cvar_t scr_ofsy = {"scr_ofsy", "0", CVAR_NONE};
cvar_t scr_ofsz = {"scr_ofsz", "0", CVAR_NONE};

cvar_t cl_rollspeed = {"cl_rollspeed", "200", CVAR_NONE};
cvar_t cl_rollangle = {"cl_rollangle", "2.0", CVAR_ARCHIVE_GAME};

cvar_t cl_bob = {"cl_bob", "0.02", CVAR_ARCHIVE_GAME};
cvar_t cl_bobcycle = {"cl_bobcycle", "0.6", CVAR_NONE};
cvar_t cl_bobup = {"cl_bobup", "0.5", CVAR_NONE};
/* How far each step moves the view, and how many times as often the steps come: 1 for both as they come, 0 for no bob,
 * 4 at most. Of the steps only: breathing is v_breath. */
cvar_t v_bob_intensity = {"v_bob_intensity", "1", CVAR_ARCHIVE_GAME};
cvar_t v_bob_frequency = {"v_bob_frequency", "1", CVAR_ARCHIVE_GAME};

cvar_t v_bodymotion = {"v_bodymotion", "1", CVAR_ARCHIVE_GAME};
cvar_t v_breath = {"v_breath", "1", CVAR_ARCHIVE_GAME};
cvar_t v_gait = {"v_gait", "1", CVAR_ARCHIVE_GAME};
cvar_t v_gait_pitch = {"v_gait_pitch", "0.25", CVAR_ARCHIVE_GAME};
cvar_t v_gait_yaw = {"v_gait_yaw", "0.3", CVAR_ARCHIVE_GAME};
cvar_t v_gait_roll = {"v_gait_roll", "0.35", CVAR_ARCHIVE_GAME};
cvar_t v_gait_sway = {"v_gait_sway", "0.35", CVAR_ARCHIVE_GAME};
cvar_t v_exertion_rise = {"v_exertion_rise", "10", CVAR_ARCHIVE_GAME};
cvar_t v_exertion_recover = {"v_exertion_recover", "7", CVAR_ARCHIVE_GAME};

/* The weapon on a spring: it lags turns, trails movement, dips on landing and
 * is thrown by its own recoil, with the camera and the field of view kicked
 * along. Only what is drawn moves; the aim does not. See docs/view-motion.md. */
cvar_t v_weapon_spring = {"v_weapon_spring", "1", CVAR_ARCHIVE_GAME};
cvar_t v_weapon_sway = {"v_weapon_sway", "1", CVAR_ARCHIVE_GAME};
cvar_t v_weapon_recoil = {"v_weapon_recoil", "1", CVAR_ARCHIVE_GAME};
cvar_t v_weapon_fovkick = {"v_weapon_fovkick", "1", CVAR_ARCHIVE_GAME};

cvar_t v_kicktime = {"v_kicktime", "0.5", CVAR_NONE};
cvar_t v_kickroll = {"v_kickroll", "0.6", CVAR_NONE};
cvar_t v_kickpitch = {"v_kickpitch", "0.6", CVAR_NONE};
cvar_t v_gunkick = {"v_gunkick", "1", CVAR_ARCHIVE_GAME}; // johnfitz

cvar_t v_autopitch = {"v_autopitch", "0", CVAR_ARCHIVE_GAME};

cvar_t v_iyaw_cycle = {"v_iyaw_cycle", "2", CVAR_NONE};
cvar_t v_iroll_cycle = {"v_iroll_cycle", "0.5", CVAR_NONE};
cvar_t v_ipitch_cycle = {"v_ipitch_cycle", "1", CVAR_NONE};
cvar_t v_iyaw_level = {"v_iyaw_level", "0.3", CVAR_NONE};
cvar_t v_iroll_level = {"v_iroll_level", "0.1", CVAR_NONE};
cvar_t v_ipitch_level = {"v_ipitch_level", "0.3", CVAR_NONE};

cvar_t v_idlescale = {"v_idlescale", "0", CVAR_NONE};

cvar_t crosshair = {"crosshair", "1", CVAR_ARCHIVE_GAME};
cvar_t crosshair_def = {"crosshair_def", "0", CVAR_ARCHIVE_GAME};
cvar_t crosshair_size = {"crosshair_size", "20", CVAR_ARCHIVE_GAME};
cvar_t crosshair_color = {"crosshair_color", "0", CVAR_ARCHIVE_GAME};
cvar_t crosshair_alpha = {"crosshair_alpha", "1", CVAR_ARCHIVE_GAME};

cvar_t gl_cshiftpercent = {"gl_cshiftpercent", "100", CVAR_NONE};
cvar_t gl_cshiftpercent_contents = {"gl_cshiftpercent_contents", "100", CVAR_NONE}; // QuakeSpasm
cvar_t gl_cshiftpercent_damage = {"gl_cshiftpercent_damage", "100", CVAR_NONE};		// QuakeSpasm
cvar_t gl_cshiftpercent_bonus = {"gl_cshiftpercent_bonus", "100", CVAR_NONE};		// QuakeSpasm
cvar_t gl_cshiftpercent_powerup = {"gl_cshiftpercent_powerup", "100", CVAR_NONE};	// QuakeSpasm

cvar_t r_viewmodel_quake = {"r_viewmodel_quake", "0", CVAR_ARCHIVE_GAME};
/* Quake never lets the weapon in the hand be darker than a certain grey, so
 * that it is seen in the dark. 0 is no such floor: in the dark it is dark.
 * 1 is Quake's. */
cvar_t r_viewmodel_minlight = {"r_viewmodel_minlight", "0", CVAR_ARCHIVE};
/* The weapon in the hand is drawn a little in front of the eye, and close to
 * a wall it reaches into it. 1 lights all of it as if it were at the eye: the
 * light there, and the lights seen from there. 0 lights each point of it
 * where it is drawn. */
cvar_t r_viewmodel_eye_light = {"r_viewmodel_eye_light", "1", CVAR_ARCHIVE};

extern int in_forward, in_forward2, in_back;

vec3_t v_punchangles[2];	   // johnfitz -- copied from cl.punchangle.  0 is current, 1 is previous value. never the same unless map just loaded
double v_punchangles_times[2]; // spike -- times, to avoid assumptions...

extern qboolean needs_relink;

static view_motion_state_t v_motion;
static double			   v_motion_time;
static view_weapon_state_t v_weapon;
/* The weapon in hand and its ammunition at the last look: fewer rounds in the
 * same weapon is a shot. */
static int v_weapon_held, v_weapon_ammo;

/*
===============
V_CalcRoll

Used by view and sv_user
===============
*/
float V_CalcRoll (vec3_t angles, vec3_t velocity)
{
	vec3_t forward, right, up;
	float  sign;
	float  side;
	float  value;

	AngleVectors (angles, forward, right, up);
	side = DotProduct (velocity, right);
	sign = side < 0 ? -1 : 1;
	side = fabs (side);

	value = cl_rollangle.value;
	//	if (cl.inwater)
	//		value *= 6;

	if (side < cl_rollspeed.value)
		side = side * value / cl_rollspeed.value;
	else
		side = value;

	return side * sign;
}

/*
===============
V_CalcBob

===============
*/
float V_CalcBob (void)
{
	float bob;
	float cycle;

	/* Twice as often is half as long a cycle. */
	const float frequency = CLAMP (0.0f, v_bob_frequency.value, 4.0f), period = frequency > 0 ? cl_bobcycle.value / frequency : 0.0f;
	if (!(period > 0.0f)) /* Avoid divide-by-zero, don't bob */
		return 0.0f;

	cycle = cl.time - (int)(cl.time / period) * period;
	cycle /= period;
	if (cycle < cl_bobup.value)
		cycle = M_PI * cycle / cl_bobup.value;
	else
		cycle = M_PI + M_PI * (cycle - cl_bobup.value) / (1.0 - cl_bobup.value);

	// bob is proportional to velocity in the xy plane
	// (don't count Z, or jumping messes it up)

	bob = sqrt (cl.velocity[0] * cl.velocity[0] + cl.velocity[1] * cl.velocity[1]) * cl_bob.value * CLAMP (0.0f, v_bob_intensity.value, 4.0f);
	// Con_Printf ("speed: %5.1f\n", VectorLength(cl.velocity));
	bob = bob * 0.3 + bob * 0.7 * sin (cycle);
	if (bob > 4)
		bob = 4;
	else if (bob < -7)
		bob = -7;
	return bob;
}

/*
===============
V_ResetMotion

A new map starts rested, and restarts cl.time
===============
*/
void V_ResetMotion (void)
{
	ViewMotion_Reset (&v_motion);
	v_motion_time = 0;
	ViewWeapon_Reset (&v_weapon);
	v_weapon_held = v_weapon_ammo = 0;
}

/*
===============
V_CalcMotion

Advances breathing and gait by the client time that has passed. Reads client state
and returns an offset for the rendered view only: cl.viewangles is never touched, so
aim, movement and demos are the same with this on or off.
===============
*/
static void V_CalcMotion (view_motion_pose_t *pose, view_weapon_pose_t *weapon)
{
	const view_motion_params_t params = {
		.bob = cl_bob.value,
		.bob_cycle = cl_bobcycle.value,
		.bob_up = cl_bobup.value,
		.bob_intensity = v_bob_intensity.value,
		.bob_frequency = v_bob_frequency.value,
		.roll_angle = cl_rollangle.value,
		.breath = v_breath.value,
		.gait = v_gait.value,
		.gait_pitch = v_gait_pitch.value,
		.gait_yaw = v_gait_yaw.value,
		.gait_roll = v_gait_roll.value,
		.gait_sway = v_gait_sway.value,
		.exertion_rise = v_exertion_rise.value,
		.exertion_recover = v_exertion_recover.value,
	};
	view_motion_input_t input = {
		.speed = sqrt (cl.velocity[0] * cl.velocity[0] + cl.velocity[1] * cl.velocity[1]),
		.vertical_speed = cl.velocity[2],
		.on_ground = cl.onground,
		.in_water = cl.inwater,
		.active = cl.stats[STAT_HEALTH] > 0 && !chase_active.value && cl.viewentity >= 1 && cl.viewentity <= cl.maxclients,
	};

	// cl.time can step back a little when it snaps to a server message
	if (cl.time > v_motion_time)
	{
		input.dt = cl.time - v_motion_time;
		v_motion_time = cl.time;
	}

	ViewMotion_Step (&v_motion, &params, &input);
	if (v_bodymotion.value)
		ViewMotion_Pose (&v_motion, &params, pose);
	else
		memset (pose, 0, sizeof (*pose));

	// the weapon on its spring, over the same stretch of time
	const view_weapon_params_t spring = {.sway = v_weapon_sway.value, .recoil = v_weapon_recoil.value, .fov_kick = v_weapon_fovkick.value};
	vec3_t					   angles = {0, cl.viewangles[YAW], 0}, forward, right, up;
	AngleVectors (angles, forward, right, up);
	const view_weapon_input_t held = {
		.dt = input.dt,
		.view_pitch = cl.viewangles[PITCH],
		.view_yaw = cl.viewangles[YAW],
		.forward_speed = DotProduct (cl.velocity, forward),
		.right_speed = DotProduct (cl.velocity, right),
		.vertical_speed = cl.velocity[2],
		.on_ground = cl.onground,
		.active = input.active,
	};
	// fewer rounds in the weapon that was already in hand: it was fired
	const int weapon_held = cl.stats[STAT_ACTIVEWEAPON], ammo = cl.stats[STAT_AMMO];
	if (v_weapon_spring.value && input.active && weapon_held == v_weapon_held && ammo < v_weapon_ammo)
		ViewWeapon_Fire (
			&v_weapon, &spring,
			weapon_held == IT_SUPER_SHOTGUN									   ? VIEW_WEAPON_SUPER_SHOTGUN
			: weapon_held == IT_SHOTGUN										   ? VIEW_WEAPON_SHOTGUN
			: weapon_held == IT_ROCKET_LAUNCHER || weapon_held == IT_GRENADE_LAUNCHER ? VIEW_WEAPON_HEAVY
																			   : VIEW_WEAPON_LIGHT);
	v_weapon_held = weapon_held;
	v_weapon_ammo = ammo;
	if (v_weapon_spring.value)
	{
		ViewWeapon_Step (&v_weapon, &spring, &held);
		ViewWeapon_Pose (&v_weapon, weapon);
	}
	else
	{
		ViewWeapon_Reset (&v_weapon);
		memset (weapon, 0, sizeof (*weapon));
	}
}

//=============================================================================

cvar_t v_centermove = {"v_centermove", "0.15", CVAR_NONE};
cvar_t v_centerspeed = {"v_centerspeed", "500", CVAR_NONE};

void V_StartPitchDrift (void)
{
#if 1
	if (cl.laststop == cl.time)
	{
		return; // something else is keeping it from drifting
	}
#endif
	if (cl.nodrift || !cl.pitchvel)
	{
		cl.pitchvel = v_centerspeed.value;
		cl.nodrift = false;
		cl.driftmove = 0;
	}
}

void V_StopPitchDrift (void)
{
	cl.laststop = cl.time;
	cl.nodrift = true;
	cl.pitchvel = 0;
}

/*
===============
V_DriftPitch

Moves the client pitch angle towards cl.idealpitch sent by the server.

If the user is adjusting pitch manually, either with lookup/lookdown,
mlook and mouse, or klook and keyboard, pitch drifting is constantly stopped.

Drifting is enabled when the center view key is hit, mlook is released and
lookspring is non 0, or when
===============
*/
void V_DriftPitch (void)
{
	float delta, move;

	if (noclip_anglehack || !cl.onground || cls.demoplayback || CL_AngleLocked ())
	// FIXME: noclip_anglehack is set on the server, so in a nonlocal game this won't work.
	{
		cl.driftmove = 0;
		cl.pitchvel = 0;
		return;
	}

	// don't count small mouse motion
	if (cl.nodrift)
	{
		if (fabs (cl.movecmds[(cl.movemessages - 1) & MOVECMDS_MASK].forwardmove) < cl_forwardspeed.value)
			cl.driftmove = 0;
		else
			cl.driftmove += host_frametime;

		if (cl.driftmove > v_centermove.value)
		{
			if (lookspring.value)
				V_StartPitchDrift ();
		}
		return;
	}

	if (v_autopitch.value)
		delta = cl.statsf[STAT_IDEALPITCH] - cl.viewangles[PITCH];
	else
		delta = -cl.viewangles[PITCH];

	if (!delta)
	{
		cl.pitchvel = 0;
		return;
	}

	move = host_frametime * cl.pitchvel;
	cl.pitchvel += host_frametime * v_centerspeed.value;

	// Con_Printf ("move: %f (%f)\n", move, host_frametime);

	if (delta > 0)
	{
		if (move > delta)
		{
			cl.pitchvel = 0;
			move = delta;
		}
		cl.viewangles[PITCH] += move;
	}
	else if (delta < 0)
	{
		if (move > -delta)
		{
			cl.pitchvel = 0;
			move = -delta;
		}
		cl.viewangles[PITCH] -= move;
	}
}

/*
==============================================================================

	VIEW BLENDING

==============================================================================
*/

const cshift_t cshift_water = {{130, 80, 50}, 128};
const cshift_t cshift_slime = {{0, 25, 5}, 150};
const cshift_t cshift_lava = {{255, 80, 0}, 150};

uint8_t v_blend[4]; // rgba 0 - 255

// johnfitz -- deleted BuildGammaTable(), V_CheckGamma(), gammatable[], and ramps[][]

/*
===============
V_ResetBlend
===============
*/
void V_ResetBlend (void)
{
	memset (&cl.cshift_empty, 0, sizeof (cl.cshift_empty));
	memset (cl.cshifts, 0, sizeof (cl.cshifts));
	cl.v_dmg_time = cl.v_dmg_roll = cl.v_dmg_pitch = 0.f;
	cl.faceanimtime = 0.f;
}

/*
===============
V_ParseDamage
===============
*/
void V_ParseDamage (void)
{
	int		  armor, blood;
	vec3_t	  from;
	int		  i;
	vec3_t	  forward, right, up;
	entity_t *ent;
	float	  side;
	float	  count;

	armor = MSG_ReadByte ();
	blood = MSG_ReadByte ();
	for (i = 0; i < 3; i++)
		from[i] = MSG_ReadCoord (cl.protocolflags);

	count = blood * 0.5 + armor * 0.5;
	if (count < 10)
		count = 10;

	cl.faceanimtime = cl.time + 0.2; // but sbar face into pain frame

	if (cls.demoseeking)
		return;

	cl.cshifts[CSHIFT_DAMAGE].percent += 3 * count;
	if (cl.cshifts[CSHIFT_DAMAGE].percent < 0)
		cl.cshifts[CSHIFT_DAMAGE].percent = 0;
	if (cl.cshifts[CSHIFT_DAMAGE].percent > 150)
		cl.cshifts[CSHIFT_DAMAGE].percent = 150;

	if (armor > blood)
	{
		cl.cshifts[CSHIFT_DAMAGE].destcolor[0] = 200;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[1] = 100;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[2] = 100;
	}
	else if (armor)
	{
		cl.cshifts[CSHIFT_DAMAGE].destcolor[0] = 220;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[1] = 50;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[2] = 50;
	}
	else
	{
		cl.cshifts[CSHIFT_DAMAGE].destcolor[0] = 255;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[1] = 0;
		cl.cshifts[CSHIFT_DAMAGE].destcolor[2] = 0;
	}

	//
	// calculate view angle kicks
	//
	ent = &cl.entities[cl.viewentity];

	VectorSubtract (from, ent->origin, from);
	VectorNormalize (from);

	AngleVectors (ent->angles, forward, right, up);

	side = DotProduct (from, right);
	cl.v_dmg_roll = count * side * v_kickroll.value;

	side = DotProduct (from, forward);
	cl.v_dmg_pitch = count * side * v_kickpitch.value;

	cl.v_dmg_time = v_kicktime.value;
}

/*
==================
V_cshift_f
==================
*/
void V_cshift_f (void)
{
	cl.cshift_empty.destcolor[0] = atoi (Cmd_Argv (1));
	cl.cshift_empty.destcolor[1] = atoi (Cmd_Argv (2));
	cl.cshift_empty.destcolor[2] = atoi (Cmd_Argv (3));
	cl.cshift_empty.percent = atoi (Cmd_Argv (4));
}

/*
==================
V_BonusFlash_f

When you run over an item, the server sends this command
==================
*/
void V_BonusFlash_f (void)
{
	cl.cshifts[CSHIFT_BONUS].destcolor[0] = 215;
	cl.cshifts[CSHIFT_BONUS].destcolor[1] = 186;
	cl.cshifts[CSHIFT_BONUS].destcolor[2] = 69;
	cl.cshifts[CSHIFT_BONUS].percent = 50;
}

/*
=============
V_SetContentsColor

Underwater, lava, etc each has a color shift
=============
*/
void V_SetContentsColor (int contents)
{
	switch (contents)
	{
	case CONTENTS_EMPTY:
	case CONTENTS_SOLID:
	case CONTENTS_SKY:								   // johnfitz -- no blend in sky
		cl.cshifts[CSHIFT_CONTENTS] = cl.cshift_empty; // modifiable by server using v_cshift command
		break;
	case CONTENTS_LAVA:
		cl.cshifts[CSHIFT_CONTENTS] = cshift_lava;
		break;
	case CONTENTS_SLIME:
		cl.cshifts[CSHIFT_CONTENTS] = cshift_slime;
		break;
	default:
		cl.cshifts[CSHIFT_CONTENTS] = cshift_water;
	}
}

/*
=============
V_CalcPowerupCshift
=============
*/
void V_CalcPowerupCshift (void)
{
	if (cl.items & IT_QUAD)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 0;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 0;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 255;
		cl.cshifts[CSHIFT_POWERUP].percent = 30;
	}
	else if (cl.items & IT_SUIT)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 0;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 255;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 0;
		cl.cshifts[CSHIFT_POWERUP].percent = 20;
	}
	else if (cl.items & IT_INVISIBILITY)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 100;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 100;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 100;
		cl.cshifts[CSHIFT_POWERUP].percent = 100;
	}
	else if (cl.items & IT_INVULNERABILITY)
	{
		cl.cshifts[CSHIFT_POWERUP].destcolor[0] = 255;
		cl.cshifts[CSHIFT_POWERUP].destcolor[1] = 255;
		cl.cshifts[CSHIFT_POWERUP].destcolor[2] = 0;
		cl.cshifts[CSHIFT_POWERUP].percent = 30;
	}
	else
		cl.cshifts[CSHIFT_POWERUP].percent = 0;
}

/*
=============
V_CalcBlend
=============
*/
void V_CalcBlend (void)
{
	float	r, g, b, a, a2;
	int		j;
	cvar_t *cshiftpercent_cvars[NUM_CSHIFTS] = {&gl_cshiftpercent_contents, &gl_cshiftpercent_damage, &gl_cshiftpercent_bonus, &gl_cshiftpercent_powerup};

	r = 0;
	g = 0;
	b = 0;
	a = 0;

	for (j = 0; j < NUM_CSHIFTS; j++)
	{
		if (!gl_cshiftpercent.value)
			continue;

		// johnfitz -- only apply leaf contents color shifts during intermission
		if (cl.intermission && j != CSHIFT_CONTENTS)
			continue;
		// johnfitz

		a2 = ((cl.cshifts[j].percent * gl_cshiftpercent.value) / 100.0) / 255.0;
		// QuakeSpasm -- also scale by the specific gl_cshiftpercent_* cvar
		a2 *= (cshiftpercent_cvars[j]->value / 100.0);
		// QuakeSpasm
		if (!a2)
			continue;
		a = a + a2 * (1 - a);
		a2 = a2 / a;
		r = r * (1 - a2) + cl.cshifts[j].destcolor[0] * a2;
		g = g * (1 - a2) + cl.cshifts[j].destcolor[1] * a2;
		b = b * (1 - a2) + cl.cshifts[j].destcolor[2] * a2;
	}

	v_blend[0] = CLAMP (0.0f, r, 255.0f);
	v_blend[1] = CLAMP (0.0f, g, 255.0f);
	v_blend[2] = CLAMP (0.0f, b, 255.0f);
	v_blend[3] = CLAMP (0.0f, a * 255.0f, 255.0f);
}

/*
=============
V_UpdateBlend -- johnfitz -- V_UpdatePalette cleaned up and renamed
=============
*/
static void V_UpdateBlend (void)
{
	int		 i, j;
	qboolean blend_changed;

	V_CalcPowerupCshift ();

	blend_changed = false;

	for (i = 0; i < NUM_CSHIFTS; i++)
	{
		if (cl.cshifts[i].percent != cl.prev_cshifts[i].percent)
		{
			blend_changed = true;
			cl.prev_cshifts[i].percent = cl.cshifts[i].percent;
		}
		for (j = 0; j < 3; j++)
			if (cl.cshifts[i].destcolor[j] != cl.prev_cshifts[i].destcolor[j])
			{
				blend_changed = true;
				cl.prev_cshifts[i].destcolor[j] = cl.cshifts[i].destcolor[j];
			}
	}

	// drop the damage value
	cl.cshifts[CSHIFT_DAMAGE].percent -= host_frametime * 150;
	if (cl.cshifts[CSHIFT_DAMAGE].percent <= 0)
		cl.cshifts[CSHIFT_DAMAGE].percent = 0;

	// drop the bonus value
	cl.cshifts[CSHIFT_BONUS].percent -= host_frametime * 100;
	if (cl.cshifts[CSHIFT_BONUS].percent <= 0)
		cl.cshifts[CSHIFT_BONUS].percent = 0;

	if (blend_changed)
		V_CalcBlend ();
}

/*
==============================================================================

	VIEW RENDERING

==============================================================================
*/

float angledelta (float a)
{
	a = anglemod (a);
	if (a > 180)
		a -= 360;
	return a;
}

/*
==================
CalcGunAngle
==================
*/
void CalcGunAngle (void)
{
	float		 yaw, pitch, move;
	static float oldyaw = 0;
	static float oldpitch = 0;

	yaw = r_refdef.viewangles[YAW];
	pitch = -r_refdef.viewangles[PITCH];

	yaw = angledelta (yaw - r_refdef.viewangles[YAW]) * 0.4;
	if (yaw > 10)
		yaw = 10;
	if (yaw < -10)
		yaw = -10;
	pitch = angledelta (-pitch - r_refdef.viewangles[PITCH]) * 0.4;
	if (pitch > 10)
		pitch = 10;
	if (pitch < -10)
		pitch = -10;
	move = host_frametime * 20;
	if (yaw > oldyaw)
	{
		if (oldyaw + move < yaw)
			yaw = oldyaw + move;
	}
	else
	{
		if (oldyaw - move > yaw)
			yaw = oldyaw - move;
	}

	if (pitch > oldpitch)
	{
		if (oldpitch + move < pitch)
			pitch = oldpitch + move;
	}
	else
	{
		if (oldpitch - move > pitch)
			pitch = oldpitch - move;
	}

	oldyaw = yaw;
	oldpitch = pitch;

	cl.viewent.angles[YAW] = r_refdef.viewangles[YAW] + yaw;
	cl.viewent.angles[PITCH] = -(r_refdef.viewangles[PITCH] + pitch);

	cl.viewent.angles[ROLL] -= v_idlescale.value * sin (cl.time * v_iroll_cycle.value) * v_iroll_level.value;
	cl.viewent.angles[PITCH] -= v_idlescale.value * sin (cl.time * v_ipitch_cycle.value) * v_ipitch_level.value;
	cl.viewent.angles[YAW] -= v_idlescale.value * sin (cl.time * v_iyaw_cycle.value) * v_iyaw_level.value;
}

/*
==============
V_BoundOffsets
==============
*/
void V_BoundOffsets (void)
{
	entity_t *ent;

	ent = &cl.entities[cl.viewentity];
	float min_z = 2.0f;
	float max_z = 512.0f - 2.0f;


	// absolutely bound refresh reletive to entity clipping hull
	// so the view can never be inside a solid wall

	if (r_refdef.vieworg[0] < ent->origin[0] - 14)
		r_refdef.vieworg[0] = ent->origin[0] - 14;
	else if (r_refdef.vieworg[0] > ent->origin[0] + 14)
		r_refdef.vieworg[0] = ent->origin[0] + 14;
	if (r_refdef.vieworg[1] < ent->origin[1] - 14)
		r_refdef.vieworg[1] = ent->origin[1] - 14;
	else if (r_refdef.vieworg[1] > ent->origin[1] + 14)
		r_refdef.vieworg[1] = ent->origin[1] + 14;
	if (r_refdef.vieworg[2] < ent->origin[2] + min_z)
		r_refdef.vieworg[2] = ent->origin[2] + min_z;
	else if (r_refdef.vieworg[2] > ent->origin[2] + max_z)
		r_refdef.vieworg[2] = ent->origin[2] + max_z;

}

/*
==============
V_AddIdle

Idle swaying
==============
*/
void V_AddIdle (void)
{
	r_refdef.viewangles[ROLL] += v_idlescale.value * sin (cl.time * v_iroll_cycle.value) * v_iroll_level.value;
	r_refdef.viewangles[PITCH] += v_idlescale.value * sin (cl.time * v_ipitch_cycle.value) * v_ipitch_level.value;
	r_refdef.viewangles[YAW] += v_idlescale.value * sin (cl.time * v_iyaw_cycle.value) * v_iyaw_level.value;
}

/*
==============
V_CalcViewRoll

Roll is induced by movement and damage
==============
*/
void V_CalcViewRoll (void)
{
	float side;

	side = V_CalcRoll (cl.entities[cl.viewentity].angles, cl.velocity);
	r_refdef.viewangles[ROLL] += side;

	if (cl.v_dmg_time > 0)
	{
		r_refdef.viewangles[ROLL] += cl.v_dmg_time / v_kicktime.value * cl.v_dmg_roll;
		r_refdef.viewangles[PITCH] += cl.v_dmg_time / v_kicktime.value * cl.v_dmg_pitch;
		cl.v_dmg_time -= host_frametime;
	}

	if (cl.stats[STAT_HEALTH] <= 0)
	{
		r_refdef.viewangles[ROLL] = 80; // dead view angle
		return;
	}
}

/*
==================
V_CalcIntermissionRefdef

==================
*/
void V_CalcIntermissionRefdef (void)
{
	entity_t *ent, *view;
	float	  old;

	// ent is the player model (visible when out of body)
	ent = &cl.entities[cl.viewentity];
	// view is the weapon model (only visible from inside body)
	view = &cl.viewent;

	VectorCopy (ent->origin, r_refdef.vieworg);
	VectorCopy (ent->angles, r_refdef.viewangles);
	view->model = NULL;
	InvalidateTraceLineCache ();

	// allways idle in intermission
	old = v_idlescale.value;
	v_idlescale.value = 1;
	V_AddIdle ();
	v_idlescale.value = old;
}

/* How high the eye is, as it is drawn: the height the server gives, come to
 * at a pace and not at once, so that crouching and standing are seen to
 * happen. A change too great to be either, or one after a gap, is at once. */
cvar_t v_crouch_speed = {"v_crouch_speed", "110", CVAR_ARCHIVE}; /* units a second; 0 for at once */
cvar_t v_lean_roll = {"v_lean_roll", "8", CVAR_ARCHIVE};		   /* degrees the view tilts at a full lean to the side */

static float V_EyeHeight (void)
{
	static float  shown;
	static double then;
	const float	  wanted = (float)cl.stats[STAT_VIEWHEIGHT];
	const double  passed = cl.time - then;
	then = cl.time;
	if (!(v_crouch_speed.value > 0) || passed < 0 || passed > 0.5 || fabsf (wanted - shown) > 48) shown = wanted;
	else
	{
		const float step = v_crouch_speed.value * (float)passed;
		shown = wanted > shown ? q_min (wanted, shown + step) : q_max (wanted, shown - step);
	}
	return shown;
}

/* How far the eye is from where it would be for the player's leaning, and
 * how far the view tilts. On this machine's own server it is what the
 * server has, which is where the player's shots come from. On another's it
 * is reckoned here, from what the mouse has asked for and what is in the way. */
static void V_Lean (const vec3_t origin, float eye, vec3_t offset, float *roll)
{
	float lean[2] = {0, 0};
	offset[0] = offset[1] = offset[2] = 0;
	*roll = 0;
	if (cl.stats[STAT_HEALTH] <= 0 || cl.intermission || chase_active.value) return;
	if (!(sv.active && SV_Stance_View (cl.viewentity, offset, lean)))
	{
		static float  mine[2];
		static double then;
		const double  passed = cl.time - then;
		then = cl.time;
		Stance_Lean (mine, cl_lean_want, passed > 0 && passed < 0.5 ? (float)passed : 0, 0.15f);
		lean[0] = mine[0];
		lean[1] = mine[1];
		vec3_t level = {0, cl.viewangles[YAW], 0}, forward, right, up, from, to, met;
		AngleVectors (level, forward, right, up);
		Stance_LeanOffset (lean, right, 16, 10, 14, offset);
		const float length = VectorLength (offset);
		if (length > 0.01f)
		{
			VectorCopy (origin, from);
			from[2] += eye;
			VectorAdd (from, offset, to);
			TraceLine (from, to, met);
			VectorSubtract (met, from, met);
			const float clear = VectorLength (met);
			if (clear < length) VectorScale (offset, q_max (0.0f, clear - 6) / length, offset);
		}
	}
	*roll = lean[0] * v_lean_roll.value;
}

/*
==================
V_CalcRefdef
==================
*/
void V_CalcRefdef (void)
{
	entity_t		  *ent, *view;
	int				   i;
	vec3_t			   forward, right, up;
	vec3_t			   angles;
	float			   bob;
	view_motion_pose_t motion;
	view_weapon_pose_t spring;
	static float	   oldz = 0;
	static vec3_t	   punch = {0, 0, 0}; // johnfitz -- v_gunkick
	float			   delta;			  // johnfitz -- v_gunkick

	V_DriftPitch ();

	// ent is the player model (visible when out of body)
	ent = &cl.entities[cl.viewentity];
	// view is the weapon model (only visible from inside body)
	view = &cl.viewent;

	// transform the view offset by the model's matrix to get the offset from
	// model origin for the view
	ent->angles[YAW] = cl.viewangles[YAW];		// the model should face the view dir
	ent->angles[PITCH] = -cl.viewangles[PITCH]; // the model should face the view dir

	V_CalcMotion (&motion, &spring);
	bob = v_bodymotion.value ? motion.bob : V_CalcBob ();
	SCR_SetFovKick (spring.fov);

	// refresh position
	const float eye = V_EyeHeight ();
	vec3_t		lean;
	float		lean_roll = 0;
	V_Lean (ent->origin, eye, lean, &lean_roll);
	VectorCopy (ent->origin, r_refdef.vieworg);
	r_refdef.vieworg[2] += eye + bob + motion.view_up;

	// never let it sit exactly on a node line, because a water plane can
	// dissapear when viewed with the eye exactly on it.
	// the server protocol only specifies to 1/16 pixel, so add 1/32 in each axis
	r_refdef.vieworg[0] += 1.0 / 32;
	r_refdef.vieworg[1] += 1.0 / 32;
	r_refdef.vieworg[2] += 1.0 / 32;

	VectorCopy (cl.viewangles, r_refdef.viewangles);
	V_CalcViewRoll ();
	V_AddIdle ();
	if (cl.stats[STAT_HEALTH] > 0) // V_CalcViewRoll fixes the dead view angle
	{
		r_refdef.viewangles[PITCH] += motion.view_pitch + spring.view_pitch;
		r_refdef.viewangles[YAW] += motion.view_yaw;
		r_refdef.viewangles[ROLL] += motion.view_roll + spring.view_roll + lean_roll;
	}

	// offsets
	angles[PITCH] = -ent->angles[PITCH]; // because entity pitches are actually backward
	angles[YAW] = ent->angles[YAW];
	angles[ROLL] = ent->angles[ROLL];

	AngleVectors (angles, forward, right, up);

	if (cl.maxclients <= 1) // johnfitz -- moved cheat-protection here from V_RenderView
		for (i = 0; i < 3; i++)
			r_refdef.vieworg[i] += scr_ofsx.value * forward[i] + scr_ofsy.value * right[i] + scr_ofsz.value * up[i];

	for (i = 0; i < 3; i++)
		r_refdef.vieworg[i] += motion.view_right * right[i];

	V_BoundOffsets ();

	// leaning takes the eye further than that, as far as the server lets it go
	VectorAdd (r_refdef.vieworg, lean, r_refdef.vieworg);

	// set up gun position
	VectorCopy (cl.viewangles, view->angles);

	CalcGunAngle ();

	// the weapon already inherits the view's pitch and yaw; entity pitch is backward
	view->angles[PITCH] -= motion.gun_pitch + spring.gun_pitch;
	view->angles[YAW] += motion.gun_yaw + spring.gun_yaw;
	view->angles[ROLL] += motion.gun_roll + spring.gun_roll + lean_roll;

	VectorCopy (ent->origin, view->origin);
	VectorAdd (view->origin, lean, view->origin);
	view->origin[2] += eye;

	for (i = 0; i < 3; i++)
		view->origin[i] += forward[i] * (bob * 0.4 + spring.gun_forward) + right[i] * (motion.view_right + motion.gun_right + spring.gun_right);
	view->origin[2] += bob + motion.view_up + motion.gun_up + spring.gun_up;

	// johnfitz -- removed all gun position fudging code (was used to keep gun from getting covered by sbar)
	// MarkV -- restored this with r_viewmodel_quake cvar
	if (r_viewmodel_quake.value)
	{
		if (scr_viewsize.value == 110)
			view->origin[2] += 1;
		else if (scr_viewsize.value == 100)
			view->origin[2] += 2;
		else if (scr_viewsize.value == 90)
			view->origin[2] += 1;
		else if (scr_viewsize.value == 80)
			view->origin[2] += 0.5;
	}

	view->lerp.frame_finish_time = ent->lerp.frame_finish_time;

	// the weapon's frames come from stats, so its change detection lives here
	// ericw -- model check is done after the upper 8 bits of cl.stats[STAT_WEAPON] are filled in (broke on large maps like zendar.bsp)
	if (view->model != cl.model_precache[cl.stats[STAT_WEAPON]])
	{
		// don't lerp animation across model changes
		view->frame = cl.stats[STAT_WEAPONFRAME];
		view->lerp.prev_frame = view->frame;
		view->lerp.frame_change_time = 0;
		view->lerp.snap_frames = 0;
	}
	else if (view->frame != cl.stats[STAT_WEAPONFRAME])
	{
		if (view->lerp.snap_frames > 0)
		{
			view->lerp.snap_frames--;
			view->lerp.prev_frame = cl.stats[STAT_WEAPONFRAME];
		}
		else
			view->lerp.prev_frame = view->frame;
		view->frame = cl.stats[STAT_WEAPONFRAME];
		view->lerp.frame_change_time = cl.mtime[0];
		view->lerp.frame_duration = (view->lerp.frame_finish_time > cl.mtime[0]) ? view->lerp.frame_finish_time - cl.mtime[0] : 0.1;
	}

	view->model = cl.model_precache[cl.stats[STAT_WEAPON]];
	view->netstate.colormap = 0;

	// johnfitz -- v_gunkick
	if (v_gunkick.value == 1) // original quake kick
		VectorAdd (r_refdef.viewangles, cl.punchangle, r_refdef.viewangles);
	if (v_gunkick.value == 2) // lerped kick
	{
		for (i = 0; i < 3; i++)
			if (punch[i] != v_punchangles[0][i])
			{
				double interval = v_punchangles_times[0] - v_punchangles_times[1];
				if (interval > 0.1)
					interval = 0.1;

				// speed determined by how far we need to lerp in 1/10th of a second
				delta = (v_punchangles[0][i] - v_punchangles[1][i]) * host_frametime / interval;

				if (delta > 0)
					punch[i] = q_min (punch[i] + delta, v_punchangles[0][i]);
				else if (delta < 0)
					punch[i] = q_max (punch[i] + delta, v_punchangles[0][i]);
			}

		VectorAdd (r_refdef.viewangles, punch, r_refdef.viewangles);
	}
	// johnfitz

	// smooth out stair step ups
	if (!noclip_anglehack && cl.onground && ent->origin[2] - oldz > 0) // johnfitz -- added exception for noclip
	// FIXME: noclip_anglehack is set on the server, so in a nonlocal game this won't work.
	{
		float steptime;

		steptime = cl.time - cl.oldtime;
		if (steptime < 0)
			// FIXME	I_Error ("steptime < 0");
			steptime = 0;

		oldz += steptime * 80;
		if (oldz > ent->origin[2])
			oldz = ent->origin[2];
		if (ent->origin[2] - oldz > 12)
			oldz = ent->origin[2] - 12;
		r_refdef.vieworg[2] += oldz - ent->origin[2];
		view->origin[2] += oldz - ent->origin[2];
	}
	else
		oldz = ent->origin[2];

	/* The flashlight goes with the view as it is drawn, before a chase
	 * camera takes the view elsewhere. */
	CL_PlaceFlashlight (r_refdef.vieworg, r_refdef.viewangles, bob, motion.view_right + motion.gun_right);

	if (chase_active.value)
		Chase_UpdateForDrawing (); // johnfitz
}

/*
==================
V_RestoreAngles

Resets the viewentity angles to the last values received from the server
(undoing the manual adjustments performed by V_CalcRefdef)
==================
*/
void V_RestoreAngles (void)
{
	entity_t *ent = &cl.entities[cl.viewentity];
	VectorCopy (ent->msg_angles[0], ent->angles);
}

/*
=============
V_SetupFrame
=============
*/
void V_SetupFrame (void)
{
	V_UpdateBlend ();
	if (!con_forcedup)
	{
		if (cl.intermission)
			V_CalcIntermissionRefdef ();
		else if (!cl.paused /* && (cl.maxclients > 1 || key_dest == key_game) */)
			V_CalcRefdef ();
		Faceposer_View ();
	}
}

/*
==================
V_RenderView

The player's clipping box goes from (-16 -16 -24) to (16 16 32) from
the entity origin (the server may make it narrower: sv_player_width),
so any view position inside that will be valid
==================
*/
extern vrect_t scr_vrect;

void V_RenderView (
	qboolean use_tasks, task_handle_t begin_rendering_task, task_handle_t setup_frame_task, task_handle_t draw_done_task, task_handle_t draw_gui_task)
{
	if (con_forcedup || EditorUI_IsActive () || ModelEditor_IsActive ())
	{
		R_ClearDebugEntityInfo ();
		render_warp = false;
		return;
	}

	if (needs_relink)
	{
		if (use_tasks)
			Sys_Error ("V_RenderView: entities needed relink in main draw");
		CL_RelinkEntities ();
	}

	R_RenderView (use_tasks, begin_rendering_task, setup_frame_task, draw_done_task, draw_gui_task);
	return;
}

/*
==============================================================================

	INIT

==============================================================================
*/

/*
=============
V_Init
=============
*/
void V_Init (void)
{
	Cmd_AddCommand ("v_cshift", V_cshift_f);
	Cmd_AddCommand ("bf", V_BonusFlash_f);
	Cmd_AddCommand ("centerview", V_StartPitchDrift);

	Cvar_RegisterVariable (&v_centermove);
	Cvar_RegisterVariable (&v_centerspeed);

	Cvar_RegisterVariable (&v_iyaw_cycle);
	Cvar_RegisterVariable (&v_iroll_cycle);
	Cvar_RegisterVariable (&v_ipitch_cycle);
	Cvar_RegisterVariable (&v_iyaw_level);
	Cvar_RegisterVariable (&v_iroll_level);
	Cvar_RegisterVariable (&v_ipitch_level);

	Cvar_RegisterVariable (&v_idlescale);
	Cvar_RegisterVariable (&crosshair);
	Cvar_RegisterVariable (&crosshair_def);
	Cvar_RegisterVariable (&crosshair_size);
	Cvar_RegisterVariable (&crosshair_color);
	Cvar_RegisterVariable (&crosshair_alpha);
	Cvar_RegisterVariable (&gl_cshiftpercent);
	Cvar_RegisterVariable (&gl_cshiftpercent_contents); // QuakeSpasm
	Cvar_RegisterVariable (&gl_cshiftpercent_damage);	// QuakeSpasm
	Cvar_RegisterVariable (&gl_cshiftpercent_bonus);	// QuakeSpasm
	Cvar_RegisterVariable (&gl_cshiftpercent_powerup);	// QuakeSpasm

	Cvar_RegisterVariable (&scr_ofsx);
	Cvar_RegisterVariable (&scr_ofsy);
	Cvar_RegisterVariable (&scr_ofsz);
	Cvar_RegisterVariable (&cl_rollspeed);
	Cvar_RegisterVariable (&cl_rollangle);
	Cvar_RegisterVariable (&cl_bob);
	Cvar_RegisterVariable (&cl_bobcycle);
	Cvar_RegisterVariable (&cl_bobup);
	Cvar_RegisterVariable (&v_bob_intensity);
	Cvar_RegisterVariable (&v_bob_frequency);

	Cvar_RegisterVariable (&v_bodymotion);
	Cvar_RegisterVariable (&v_breath);
	Cvar_RegisterVariable (&v_gait);
	Cvar_RegisterVariable (&v_gait_pitch);
	Cvar_RegisterVariable (&v_gait_yaw);
	Cvar_RegisterVariable (&v_gait_roll);
	Cvar_RegisterVariable (&v_gait_sway);
	Cvar_RegisterVariable (&v_exertion_rise);
	Cvar_RegisterVariable (&v_exertion_recover);
	Cvar_RegisterVariable (&v_weapon_spring);
	Cvar_RegisterVariable (&v_weapon_sway);
	Cvar_RegisterVariable (&v_weapon_recoil);
	Cvar_RegisterVariable (&v_weapon_fovkick);
	V_ResetMotion ();

	Cvar_RegisterVariable (&v_kicktime);
	Cvar_RegisterVariable (&v_kickroll);
	Cvar_RegisterVariable (&v_kickpitch);
	Cvar_RegisterVariable (&v_gunkick); // johnfitz
	Cvar_RegisterVariable (&v_crouch_speed);
	Cvar_RegisterVariable (&v_lean_roll);

	Cvar_RegisterVariable (&v_autopitch);

	Cvar_RegisterVariable (&r_viewmodel_quake); // MarkV
	Cvar_RegisterVariable (&r_viewmodel_minlight);
	Cvar_RegisterVariable (&r_viewmodel_eye_light);
}
