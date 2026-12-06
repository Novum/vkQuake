/* The bridge between the engine and a trainer: a mannequin in a world of one
 * floor, stepped on command and described over a byte protocol. No engine
 * dependencies beyond the mannequin and its solver.
 *
 * A trainer drives it: it asks for the sizes, resets the mannequin, and for
 * each step sends a target pose and receives what the mannequin is. The
 * reward is the trainer's business; the bridge only says when the mannequin
 * has fallen.
 *
 * The protocol is little-endian, for a machine whose floats are IEEE 754 and
 * little-endian (x86 and ARM in practice). One request, one response:
 *
 *   request  byte 0x00 : "INFO"  -> response: u32 obs_dim, u32 act_dim,
 *                              u32 joint_count, float control_dt, float floor
 *   request  byte 0x01 : "RESET" -> response: byte 0x01
 *   request  byte 0x02 : "STEP", then MANNEQUIN_ACT_DIM floats (the target
 *                              joint quaternions) -> response: MANNEQUIN_OBS_DIM
 *                              floats, then a byte, 1 if the mannequin has fallen
 *   request  byte 0x03 : "CLOSE" -> response: byte 0x01
 *
 * Anything else, or a request too short, is refused with a zero response.
 */
#ifndef QUIVER_MANNEQUIN_BRIDGE_H
#define QUIVER_MANNEQUIN_BRIDGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mannequin.h"

enum
{
	MANNEQUIN_BRIDGE_INFO = 0x00,
	MANNEQUIN_BRIDGE_RESET = 0x01,
	MANNEQUIN_BRIDGE_STEP = 0x02,
	MANNEQUIN_BRIDGE_CLOSE = 0x03
};

typedef struct
{
	mannequin_t mannequin;
	float		floor_height; /* z of the floor */
	float		control_dt;	  /* seconds one step covers */
	float		fall_height;  /* a pelvis this low is fallen */
	bool		fallen;
	/* The world the mannequin is in. NULL steps it on a flat floor at
	 * `floor_height`; set it to trace the engine's own world instead. */
	phys_trace_fn trace_fn;
	void		 *trace_user;
} mannequin_env_t;

/* A mannequin standing on a floor, stepped at `control_dt` a step. */
void MannequinEnv_Init (mannequin_env_t *env, float floor_height, float control_dt);
/* Back to the bind pose, upright at the middle of the floor. */
void MannequinEnv_Reset (mannequin_env_t *env);
/* One step: takes the action, moves the mannequin, and writes the
 * observation and whether it has fallen. */
bool MannequinEnv_Step (mannequin_env_t *env, const float *action, float *obs, bool *done);
/* One step with the pose as it is: for a caller that sets the target itself
 * or just wants the mannequin carried on. */
bool MannequinEnv_Advance (mannequin_env_t *env, float *obs, bool *done);
/* The mannequin, to read a joint or draw it. */
const mannequin_t *MannequinEnv_Mannequin (const mannequin_env_t *env);

/* Handles one request and writes the response. Returns false for a request
 * that is not a whole message; `rsp_len` is then 0. */
bool MannequinBridge_Handle (mannequin_env_t *env, const uint8_t *req, size_t req_len, uint8_t *rsp, size_t rsp_cap, size_t *rsp_len);

/* The sizes of the framed messages, so a server can read and write whole
 * ones. */
size_t MannequinBridge_InfoResponseSize (void);
size_t MannequinBridge_StepRequestSize (void);
size_t MannequinBridge_StepResponseSize (void);
#endif
