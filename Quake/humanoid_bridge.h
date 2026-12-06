/* The bridge between the engine and a trainer for the articulated humanoid:
 * a humanoid on a flat floor, stepped on command and described over the same
 * byte protocol as the mannequin bridge, with the humanoid's own sizes. No
 * engine dependencies. See docs/mannequin.md.
 *
 * One request, one response, little-endian:
 *
 *   request  byte 0x00 : "INFO"  -> response: u32 obs_dim, u32 act_dim,
 *                              u32 link_count, float control_dt, float floor
 *   request  byte 0x01 : "RESET" -> response: byte 0x01
 *   request  byte 0x02 : "STEP", then HUMAN_ACT_DIM floats (joint targets)
 *                              -> response: HUMAN_OBS_DIM floats, then a byte,
 *                              1 if the humanoid has fallen
 *   request  byte 0x03 : "CLOSE" -> response: byte 0x01
 */
#ifndef QUIVER_HUMANOID_BRIDGE_H
#define QUIVER_HUMANOID_BRIDGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "articulated_humanoid.h"

enum
{
	HUMANOID_BRIDGE_INFO = 0x00,
	HUMANOID_BRIDGE_RESET = 0x01,
	HUMANOID_BRIDGE_STEP = 0x02,
	HUMANOID_BRIDGE_CLOSE = 0x03
};

typedef struct
{
	humanoid_t humanoid;
	float	   floor_height; /* z of the floor */
	float	   control_dt;	 /* seconds one step covers, substepped inside */
	float	   fall_height;	 /* a pelvis this low is fallen */
	bool	   fallen;
} humanoid_env_t;

/* A humanoid standing on a floor, stepped at `control_dt` a step. */
void HumanoidEnv_Init (humanoid_env_t *env, float floor_height, float control_dt);
/* Back to the bind pose, upright at the middle of the floor. */
void HumanoidEnv_Reset (humanoid_env_t *env);
/* One step: takes the action, moves the humanoid, and writes the observation
 * and whether it has fallen. */
bool HumanoidEnv_Step (humanoid_env_t *env, const float *action, float *obs, bool *done);
/* One step with the targets as they are. */
bool HumanoidEnv_Advance (humanoid_env_t *env, float *obs, bool *done);
/* The humanoid, to read a link or draw it. */
const humanoid_t *HumanoidEnv_Humanoid (const humanoid_env_t *env);

/* Handles one request and writes the response. Returns false for a request
 * that is not a whole message; `rsp_len` is then 0. */
bool HumanoidBridge_Handle (humanoid_env_t *env, const uint8_t *req, size_t req_len, uint8_t *rsp, size_t rsp_cap, size_t *rsp_len);

size_t HumanoidBridge_InfoResponseSize (void);
size_t HumanoidBridge_StepRequestSize (void);
size_t HumanoidBridge_StepResponseSize (void);
#endif
