/* The bridge: a mannequin in a world of one floor. See mannequin_bridge.h. */
#include "mannequin_bridge.h"

#include <math.h>
#include <string.h>

/* A floor at `floor_height`, flat. */
typedef struct
{
	float height;
} mannequin_floor_t;

static bool MannequinEnv_Floor (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	mannequin_floor_t *floor = user;
	(void)particle;
	if (!(from[2] >= floor->height && to[2] < floor->height)) return false;
	const float best = (from[2] - floor->height) / (from[2] - to[2]);
	if (best > 1) return false;
	*fraction = best;
	normal[0] = normal[1] = 0;
	normal[2] = 1;
	return true;
}

void MannequinEnv_Init (mannequin_env_t *env, float floor_height, float control_dt)
{
	if (!env) return;
	memset (env, 0, sizeof (*env));
	env->floor_height = floor_height;
	env->control_dt = control_dt > 0 ? control_dt : 1.0f / 60.0f;
	env->fall_height = 12.0f;
	const float root[3] = {0, 0, env->floor_height + 28.5f};
	Mannequin_Init (&env->mannequin, root, 0);
}

void MannequinEnv_Reset (mannequin_env_t *env)
{
	if (!env) return;
	env->fallen = false;
	const float root[3] = {0, 0, env->floor_height + 28.5f};
	Mannequin_Init (&env->mannequin, root, 0);
}

bool MannequinEnv_Step (mannequin_env_t *env, const float *action, float *obs, bool *done)
{
	if (!env || !action || !obs || !done) return false;
	if (!Mannequin_SetAction (&env->mannequin, action)) return false;
	return MannequinEnv_Advance (env, obs, done);
}

bool MannequinEnv_Advance (mannequin_env_t *env, float *obs, bool *done)
{
	if (!env || !obs || !done) return false;
	mannequin_floor_t floor = {env->floor_height};
	phys_trace_fn	trace = env->trace_fn ? env->trace_fn : MannequinEnv_Floor;
	void		   *user = env->trace_fn ? env->trace_user : &floor;
	Mannequin_Step (&env->mannequin, env->control_dt, trace, user);
	Mannequin_Observe (&env->mannequin, obs);
	const float *pelvis = env->mannequin.ragdoll.particles[MANNEQUIN_PELVIS].position;
	if (!env->fallen) env->fallen = pelvis[2] < env->fall_height;
	*done = env->fallen;
	return true;
}

const mannequin_t *MannequinEnv_Mannequin (const mannequin_env_t *env)
{
	return env ? &env->mannequin : NULL;
}

/* ---- the byte protocol, little-endian ---- */

static void WriteU32 (uint8_t *out, uint32_t v)
{
	out[0] = (uint8_t)(v);
	out[1] = (uint8_t)(v >> 8);
	out[2] = (uint8_t)(v >> 16);
	out[3] = (uint8_t)(v >> 24);
}

static void WriteFloat (uint8_t *out, float v)
{
	uint32_t u;
	memcpy (&u, &v, sizeof (u));
	WriteU32 (out, u);
}

static bool ReadFloat (const uint8_t *in, size_t len, float *v)
{
	if (len < 4) return false;
	uint32_t u = (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
	memcpy (v, &u, sizeof (u));
	return true;
}

size_t MannequinBridge_InfoResponseSize (void)
{
	return 3 * 4 + 2 * 4; /* three u32, two floats */
}

size_t MannequinBridge_StepRequestSize (void)
{
	return 1 + MANNEQUIN_ACT_DIM * 4;
}

size_t MannequinBridge_StepResponseSize (void)
{
	return MANNEQUIN_OBS_DIM * 4 + 1;
}

bool MannequinBridge_Handle (mannequin_env_t *env, const uint8_t *req, size_t req_len, uint8_t *rsp, size_t rsp_cap, size_t *rsp_len)
{
	if (rsp_len) *rsp_len = 0;
	if (!env || !req || req_len < 1 || !rsp || !rsp_cap) return false;
	switch (req[0])
	{
	case MANNEQUIN_BRIDGE_INFO:
		if (rsp_cap < MannequinBridge_InfoResponseSize ()) return false;
		WriteU32 (rsp, MANNEQUIN_OBS_DIM);
		WriteU32 (rsp + 4, MANNEQUIN_ACT_DIM);
		WriteU32 (rsp + 8, MANNEQUIN_JOINTS);
		WriteFloat (rsp + 12, env->control_dt);
		WriteFloat (rsp + 16, env->floor_height);
		*rsp_len = MannequinBridge_InfoResponseSize ();
		return true;
	case MANNEQUIN_BRIDGE_RESET:
		if (rsp_cap < 1) return false;
		MannequinEnv_Reset (env);
		rsp[0] = 1;
		*rsp_len = 1;
		return true;
	case MANNEQUIN_BRIDGE_STEP:
	{
		if (req_len < MannequinBridge_StepRequestSize () || rsp_cap < MannequinBridge_StepResponseSize ()) return false;
		float action[MANNEQUIN_ACT_DIM];
		for (int i = 0; i < MANNEQUIN_ACT_DIM; ++i)
			if (!ReadFloat (req + 1 + (size_t)i * 4, 4, &action[i])) return false;
		float obs[MANNEQUIN_OBS_DIM];
		bool  done = false;
		if (!MannequinEnv_Step (env, action, obs, &done)) return false;
		for (int i = 0; i < MANNEQUIN_OBS_DIM; ++i)
			WriteFloat (rsp + (size_t)i * 4, obs[i]);
		rsp[MANNEQUIN_OBS_DIM * 4] = done ? 1 : 0;
		*rsp_len = MannequinBridge_StepResponseSize ();
		return true;
	}
	case MANNEQUIN_BRIDGE_CLOSE:
		if (rsp_cap < 1) return false;
		rsp[0] = 1;
		*rsp_len = 1;
		return true;
	default:
		return false;
	}
}
