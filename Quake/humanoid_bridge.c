/* The bridge for the articulated humanoid. See humanoid_bridge.h. */
#include "humanoid_bridge.h"

#include <math.h>
#include <string.h>

/* The humanoid steps at `control_dt` a call; internal physics substeps keep the
 * contact stable at the 1/240 s the solver likes. */
#define HUMANOID_SUBSTEP (1.0f / 240.0f)

void HumanoidEnv_Init (humanoid_env_t *env, float floor_height, float control_dt)
{
	if (!env) return;
	memset (env, 0, sizeof (*env));
	env->floor_height = floor_height;
	env->control_dt = control_dt > 0 ? control_dt : 1.0f / 60.0f;
	env->fall_height = floor_height + 15.0f;
	const float root[3] = {0, 0, floor_height + 30.0f};
	Humanoid_Init (&env->humanoid, root, 0);
	env->humanoid.body.ground_z = floor_height;
}

void HumanoidEnv_Reset (humanoid_env_t *env)
{
	if (!env) return;
	env->fallen = false;
	const float root[3] = {0, 0, env->floor_height + 30.0f};
	Humanoid_Init (&env->humanoid, root, 0);
	env->humanoid.body.ground_z = env->floor_height;
}

bool HumanoidEnv_Step (humanoid_env_t *env, const float *action, float *obs, bool *done)
{
	if (!env || !action || !obs || !done) return false;
	Humanoid_SetActions (&env->humanoid, action);
	return HumanoidEnv_Advance (env, obs, done);
}

bool HumanoidEnv_Advance (humanoid_env_t *env, float *obs, bool *done)
{
	if (!env || !obs || !done) return false;
	int substeps = (int)(env->control_dt / HUMANOID_SUBSTEP + 0.5f);
	if (substeps < 1) substeps = 1;
	const float h = env->control_dt / substeps;
	for (int s = 0; s < substeps; ++s)
		Humanoid_Step (&env->humanoid, h);
	Humanoid_Observe (&env->humanoid, obs);
	if (!env->fallen) env->fallen = env->humanoid.body.root_pos[2] < env->fall_height;
	*done = env->fallen;
	return true;
}

const humanoid_t *HumanoidEnv_Humanoid (const humanoid_env_t *env)
{
	return env ? &env->humanoid : NULL;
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

size_t HumanoidBridge_InfoResponseSize (void)
{
	return 3 * 4 + 2 * 4; /* three u32, two floats */
}

size_t HumanoidBridge_StepRequestSize (void)
{
	return 1 + HUMAN_ACT_DIM * 4;
}

size_t HumanoidBridge_StepResponseSize (void)
{
	return HUMAN_OBS_DIM * 4 + 1;
}

bool HumanoidBridge_Handle (humanoid_env_t *env, const uint8_t *req, size_t req_len, uint8_t *rsp, size_t rsp_cap, size_t *rsp_len)
{
	if (rsp_len) *rsp_len = 0;
	if (!env || !req || req_len < 1 || !rsp || !rsp_cap) return false;
	switch (req[0])
	{
	case HUMANOID_BRIDGE_INFO:
		if (rsp_cap < HumanoidBridge_InfoResponseSize ()) return false;
		WriteU32 (rsp, HUMAN_OBS_DIM);
		WriteU32 (rsp + 4, HUMAN_ACT_DIM);
		WriteU32 (rsp + 8, HUMAN_LINKS);
		WriteFloat (rsp + 12, env->control_dt);
		WriteFloat (rsp + 16, env->floor_height);
		*rsp_len = HumanoidBridge_InfoResponseSize ();
		return true;
	case HUMANOID_BRIDGE_RESET:
		if (rsp_cap < 1) return false;
		HumanoidEnv_Reset (env);
		rsp[0] = 1;
		*rsp_len = 1;
		return true;
	case HUMANOID_BRIDGE_STEP:
	{
		if (req_len < HumanoidBridge_StepRequestSize () || rsp_cap < HumanoidBridge_StepResponseSize ()) return false;
		float action[HUMAN_ACT_DIM];
		for (int i = 0; i < HUMAN_ACT_DIM; ++i)
			if (!ReadFloat (req + 1 + (size_t)i * 4, 4, &action[i])) return false;
		float obs[HUMAN_OBS_DIM];
		bool  done = false;
		if (!HumanoidEnv_Step (env, action, obs, &done)) return false;
		for (int i = 0; i < HUMAN_OBS_DIM; ++i)
			WriteFloat (rsp + (size_t)i * 4, obs[i]);
		rsp[HUMAN_OBS_DIM * 4] = done ? 1 : 0;
		*rsp_len = HumanoidBridge_StepResponseSize ();
		return true;
	}
	case HUMANOID_BRIDGE_CLOSE:
		if (rsp_cap < 1) return false;
		rsp[0] = 1;
		*rsp_len = 1;
		return true;
	default:
		return false;
	}
}
