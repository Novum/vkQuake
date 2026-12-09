/*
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
// view_spring.h -- the weapon on a spring: it lags the view's turns, trails the
// player's movement, dips on landing and is thrown about by its own recoil,
// with the camera and the field of view kicked along. Pure maths with no engine
// dependencies; view.c feeds it client state and applies the pose to what is
// drawn only, never to the player's aim. See docs/view-motion.md.

#ifndef QUIVER_VIEW_SPRING_H
#define QUIVER_VIEW_SPRING_H

#include <stdbool.h>

// One damped spring about zero.
typedef struct view_spring_s
{
	float value;
	float velocity; // per second
} view_spring_t;

// Advances a spring toward `target` by `dt` seconds. The step is the exact
// solution, so the result does not depend on how the time is cut into frames.
// `frequency` is in cycles a second undamped; `damping` is the ratio, 1 being
// the least that does not overshoot.
void ViewSpring_Step (view_spring_t *spring, float target, float frequency, float damping, float dt);
// A blow that carries a spring at rest out to `peak` and no further. Blows add.
void ViewSpring_Kick (view_spring_t *spring, float peak, float frequency, float damping);

// What was fired, by how it kicks.
typedef enum
{
	VIEW_WEAPON_LIGHT,		  // a nail, a bolt of lightning
	VIEW_WEAPON_HEAVY,		  // a grenade, a rocket
	VIEW_WEAPON_SHOTGUN,	  // far more than it should
	VIEW_WEAPON_SUPER_SHOTGUN, // and then some
	VIEW_WEAPON_PISTOL		  // a compact duty pistol, one shot
} view_weapon_kind_t;

typedef struct view_weapon_input_s
{
	float dt;			  // seconds of client time since the previous step
	float view_pitch;	  // the player's aim, degrees
	float view_yaw;
	float forward_speed;  // the player's velocity along the view, units per second
	float right_speed;	  // and to its right
	float vertical_speed; // positive is up
	bool  on_ground;
	bool  active; // false while dead, in chase view or watching another entity
} view_weapon_input_t;

typedef struct view_weapon_params_s
{
	float sway;		// v_weapon_sway: how much the weapon lags and trails, 0 for not at all
	float recoil;	// v_weapon_recoil: how hard firing throws the weapon and the camera
	float fov_kick; // v_weapon_fovkick: how far firing closes the field of view in; below zero opens it out instead
} view_weapon_params_t;

typedef struct view_weapon_state_s
{
	view_spring_t pitch, yaw, roll;		 // the weapon against the view, degrees
	view_spring_t right, up, forward;	 // and in units
	view_spring_t view_pitch, view_roll; // the camera's own kick, degrees
	view_spring_t fov;					 // degrees added to the field of view
	float		  last_pitch, last_yaw;	 // the aim at the previous step
	float		  last_vertical_speed;
	bool		  primed; // the previous step's aim is known
	bool		  was_on_ground;
	unsigned	  shots; // counted, so that each shot throws the weapon its own way
} view_weapon_state_t;

// All offsets are relative to the weapon and camera as they would be drawn
// without this. Angles are degrees in view convention: positive pitch looks
// down, positive yaw turns left, positive roll leans right.
typedef struct view_weapon_pose_s
{
	float gun_pitch;
	float gun_yaw;
	float gun_roll;
	float gun_right;
	float gun_up;
	float gun_forward;
	float view_pitch;
	float view_roll;
	float fov;
} view_weapon_pose_t;

void ViewWeapon_Reset (view_weapon_state_t *state);
void ViewWeapon_Step (view_weapon_state_t *state, const view_weapon_params_t *params, const view_weapon_input_t *input);
void ViewWeapon_Fire (view_weapon_state_t *state, const view_weapon_params_t *params, view_weapon_kind_t kind);
void ViewWeapon_Pose (const view_weapon_state_t *state, view_weapon_pose_t *pose);

#endif
