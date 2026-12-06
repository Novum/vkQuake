/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The mannequin in the engine: one free body standing in the world, stepped
 * each tick or by a trainer over the bridge, and read back for whoever draws
 * it. The bridge is a non-blocking TCP listener on the loopback, serviced
 * once a tick. See docs/mannequin.md. */
#include "quakedef.h"
#include "sv_mannequin.h"
#include "mannequin.h"
#include "mannequin_bridge.h"

/* Turn the mannequin on and step it each tick, so it can be watched without
 * a trainer. */
cvar_t sv_mannequin = {"sv_mannequin", "0", CVAR_NONE};
/* The port `mannequin_bridge` listens on if none is given. */
cvar_t sv_mannequin_port = {"sv_mannequin_port", "7890", CVAR_NONE};
/* A built-in gesture so the mannequin can be seen to move: 0 nothing, 1 waves
 * an arm, 2 walks in place. The trainer's actions override it. */
cvar_t sv_mannequin_demo = {"sv_mannequin_demo", "0", CVAR_NONE};

static mannequin_env_t sv_mannequin_env;
static qboolean		sv_mannequin_placed; /* the mannequin is in the world and drawn */
static double		sv_mannequin_accum;  /* seconds owed to the next auto-step */

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static int	  sv_mannequin_listen = -1;
static int	  sv_mannequin_client = -1;
static byte	  sv_mannequin_in[1 + MANNEQUIN_ACT_DIM * 4];
static size_t sv_mannequin_in_len;	/* bytes of the request read so far */
static size_t sv_mannequin_in_want; /* bytes the request has */
static byte	  sv_mannequin_out[1 + MANNEQUIN_OBS_DIM * 4 + 16];
static size_t sv_mannequin_out_len; /* bytes of the response left to write */
#endif

/* The world that stops the mannequin, as it stops a point. */
static bool SV_Mannequin_Trace (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	(void)user;
	(void)particle;
	vec3_t	start = {from[0], from[1], from[2]}, end = {to[0], to[1], to[2]};
	trace_t trace = SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, NULL);
	if (trace.allsolid || trace.startsolid || !(trace.fraction < 1)) return false;
	*fraction = trace.fraction;
	VectorCopy (trace.plane.normal, normal);
	return true;
}

/* Stand the mannequin near the player, or at the world's middle on a server
 * with no one to see it. The floor puts its feet down. */
static void SV_Mannequin_Place (void)
{
	float origin[3] = {0, 0, 64};
	if (sv_player && svs.maxclients >= 1 && svs.clients[0].active && svs.clients[0].edict)
	{
		VectorCopy (svs.clients[0].edict->v.origin, origin);
		origin[0] += 48;
		origin[1] += 48;
		/* The player's origin sits ~24 units above its feet; the mannequin's
		 * root is ~26 above its own, so lift it a little or its feet begin in
		 * the floor. */
		origin[2] += 8;
	}
	MannequinEnv_Init (&sv_mannequin_env, 0, 1.0f / 60.0f);
	sv_mannequin_env.trace_fn = SV_Mannequin_Trace;
	sv_mannequin_env.trace_user = NULL;
	sv_mannequin_env.fall_height = origin[2] - 12.0f;
	Mannequin_Init (&sv_mannequin_env.mannequin, origin, 0);
	sv_mannequin_accum = 0;
}

#ifndef _WIN32
static void SV_Mannequin_Bridge_Start (int port)
{
	if (sv_mannequin_listen >= 0) return;
	const int fd = socket (AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
	{
		Con_Printf ("mannequin_bridge: no socket\n");
		return;
	}
	int one = 1;
	setsockopt (fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof (one));
	fcntl (fd, F_SETFL, O_NONBLOCK);
	struct sockaddr_in addr;
	memset (&addr, 0, sizeof (addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
	addr.sin_port = htons ((uint16_t)port);
	if (bind (fd, (struct sockaddr *)&addr, sizeof (addr)) < 0 || listen (fd, 1) < 0)
	{
		close (fd);
		Con_Printf ("mannequin_bridge: could not listen on 127.0.0.1:%d\n", port);
		return;
	}
	sv_mannequin_listen = fd;
	Con_Printf ("mannequin_bridge listening on 127.0.0.1:%d\n", port);
}

static void SV_Mannequin_Bridge_Stop (void)
{
	if (sv_mannequin_client >= 0) close (sv_mannequin_client);
	if (sv_mannequin_listen >= 0) close (sv_mannequin_listen);
	sv_mannequin_listen = sv_mannequin_client = -1;
	sv_mannequin_in_len = sv_mannequin_in_want = sv_mannequin_out_len = 0;
}

/* Services the socket: accepts one client and does one request a tick. */
static void SV_Mannequin_Bridge_Poll (void)
{
	if (sv_mannequin_listen < 0) return;
	if (sv_mannequin_client < 0)
	{
		const int fd = accept (sv_mannequin_listen, NULL, NULL);
		if (fd < 0) return; /* none, or a one-off */
		fcntl (fd, F_SETFL, O_NONBLOCK);
		sv_mannequin_client = fd;
		sv_mannequin_in_len = sv_mannequin_in_want = sv_mannequin_out_len = 0;
		sv_mannequin_in_want = 1;
	}
	/* What is left of the last response, if it would not all fit before. */
	if (sv_mannequin_out_len > 0)
	{
		const ssize_t wrote = write (sv_mannequin_client, sv_mannequin_out, sv_mannequin_out_len);
		if (wrote > 0)
		{
			sv_mannequin_out_len -= (size_t)wrote;
			memmove (sv_mannequin_out, sv_mannequin_out + wrote, sv_mannequin_out_len);
		}
		else if (wrote < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
		{
			close (sv_mannequin_client);
			sv_mannequin_client = -1;
		}
		return; /* one thing a tick */
	}
	/* Read toward a whole request. */
	while (sv_mannequin_in_len < sv_mannequin_in_want)
	{
		const ssize_t read_bytes = read (sv_mannequin_client, sv_mannequin_in + sv_mannequin_in_len, sv_mannequin_in_want - sv_mannequin_in_len);
		if (read_bytes > 0) sv_mannequin_in_len += (size_t)read_bytes;
		else if (read_bytes == 0)
		{
			close (sv_mannequin_client);
			sv_mannequin_client = -1;
			sv_mannequin_in_len = sv_mannequin_in_want = 0;
			return;
		}
		else
		{
			if (errno == EAGAIN || errno == EWOULDBLOCK) return;
			close (sv_mannequin_client);
			sv_mannequin_client = -1;
			return;
		}
		if (sv_mannequin_in_len == 1)
			sv_mannequin_in_want = sv_mannequin_in[0] == MANNEQUIN_BRIDGE_STEP ? MannequinBridge_StepRequestSize () : 1;
	}
	/* A whole request: answer it. */
	size_t rsp_len = 0;
	MannequinBridge_Handle (&sv_mannequin_env, sv_mannequin_in, sv_mannequin_in_len, sv_mannequin_out, sizeof (sv_mannequin_out), &rsp_len);
	sv_mannequin_in_len = 0;
	sv_mannequin_in_want = 1;
	if (sv_mannequin_in[0] == MANNEQUIN_BRIDGE_CLOSE)
	{
		close (sv_mannequin_client);
		sv_mannequin_client = -1;
		return;
	}
	if (rsp_len)
	{
		const ssize_t wrote = write (sv_mannequin_client, sv_mannequin_out, rsp_len);
		if (wrote > 0 && (size_t)wrote < rsp_len)
		{
			/* A rare short write: the rest goes next tick. */
			memmove (sv_mannequin_out, sv_mannequin_out + wrote, rsp_len - (size_t)wrote);
			sv_mannequin_out_len = rsp_len - (size_t)wrote;
		}
		else if (wrote < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			sv_mannequin_out_len = rsp_len; /* try again next tick */
		else if (wrote < 0)
		{
			close (sv_mannequin_client);
			sv_mannequin_client = -1;
		}
	}
}
#endif /* !_WIN32 */

static void SV_Mannequin_Bridge_f (void)
{
#ifdef _WIN32
	Con_Printf ("mannequin_bridge is not supported on Windows\n");
#else
	if (sv_mannequin_listen >= 0)
	{
		Con_Printf ("mannequin_bridge already listening\n");
		return;
	}
	const int port = Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) : (int)sv_mannequin_port.value;
	SV_Mannequin_Bridge_Start (port);
#endif
}

static void SV_Mannequin_SetQuat (float *action, int joint, const float axis[3], float angle)
{
	const float s = sinf (angle * 0.5f), c = cosf (angle * 0.5f);
	action[MANNEQUIN_ACT_JOINT (joint) + 0] = axis[0] * s;
	action[MANNEQUIN_ACT_JOINT (joint) + 1] = axis[1] * s;
	action[MANNEQUIN_ACT_JOINT (joint) + 2] = axis[2] * s;
	action[MANNEQUIN_ACT_JOINT (joint) + 3] = c;
}

/* A gesture set from a clock, so the mannequin can be watched moving without
 * a trainer. */
static void SV_Mannequin_Demo (mannequin_t *m, double time)
{
	const int mode = (int)sv_mannequin_demo.value;
	if (!m || mode <= 0) return;
	float action[MANNEQUIN_ACT_DIM];
	memset (action, 0, sizeof (action));
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
		action[MANNEQUIN_ACT_JOINT (j) + 3] = 1.0f; /* the identity */
	const float phase = (float)time * 2.0f * 3.14159265f * 0.6f;
	const float swing = sinf (phase) * 0.8f;
	const float axis_y[3] = {0, 1, 0}, axis_x[3] = {1, 0, 0};
	if (mode >= 2)
	{
		/* Walk in place: the thighs swing forward and back, the arms the
		 * other way. */
		SV_Mannequin_SetQuat (action, MANNEQUIN_THIGH_L, axis_y, swing);
		SV_Mannequin_SetQuat (action, MANNEQUIN_THIGH_R, axis_y, -swing);
		SV_Mannequin_SetQuat (action, MANNEQUIN_UPPERARM_L, axis_y, -swing);
		SV_Mannequin_SetQuat (action, MANNEQUIN_UPPERARM_R, axis_y, swing);
	}
	else
		/* Wave the left arm up and down. */
		SV_Mannequin_SetQuat (action, MANNEQUIN_UPPERARM_L, axis_x, swing);
	Mannequin_SetAction (m, action);
}

void SV_Mannequin_Init (void)
{
	Cvar_RegisterVariable (&sv_mannequin);
	Cvar_RegisterVariable (&sv_mannequin_port);
	Cvar_RegisterVariable (&sv_mannequin_demo);
	Cmd_AddCommand ("mannequin_bridge", SV_Mannequin_Bridge_f);
}

void SV_Mannequin_Reset (void)
{
#ifndef _WIN32
	SV_Mannequin_Bridge_Stop ();
#endif
	sv_mannequin_placed = false;
	sv_mannequin_accum = 0;
}

void SV_Mannequin_Tick (double frametime)
{
	if (!sv.active || qcvm != &sv.qcvm || !(frametime > 0)) return;
	const qboolean want = sv_mannequin.value > 0
#ifndef _WIN32
		|| sv_mannequin_listen >= 0
#endif
		;
	if (want && !sv_mannequin_placed)
	{
		SV_Mannequin_Place ();
		sv_mannequin_placed = true;
	}
#ifndef _WIN32
	if (sv_mannequin_listen >= 0) SV_Mannequin_Bridge_Poll ();
#endif
	/* Without a trainer on the bridge, carry it on its own so it can be
	 * watched. */
	if (sv_mannequin.value > 0 && sv_mannequin_placed)
	{
#ifndef _WIN32
		if (sv_mannequin_client >= 0) return; /* the trainer is driving it */
#endif
		sv_mannequin_accum += frametime;
		if (sv_mannequin_demo.value > 0) SV_Mannequin_Demo (&sv_mannequin_env.mannequin, qcvm->time);
		int steps = 0;
		while (sv_mannequin_accum >= sv_mannequin_env.control_dt && steps < 8)
		{
			float obs[MANNEQUIN_OBS_DIM];
			bool  done;
			MannequinEnv_Advance (&sv_mannequin_env, obs, &done);
			(void)obs;
			(void)done;
			sv_mannequin_accum -= sv_mannequin_env.control_dt;
			++steps;
		}
		if (sv_mannequin_accum >= sv_mannequin_env.control_dt) sv_mannequin_accum = 0; /* a hitch: let it go */
	}
}

qboolean SV_Mannequin_Active (void)
{
	return sv_mannequin_placed && sv.active;
}

int SV_Mannequin_JointCount (void)
{
	return MANNEQUIN_JOINTS;
}

int SV_Mannequin_JointParent (int joint)
{
	if (joint < 0 || joint >= MANNEQUIN_JOINTS) return -1;
	return Mannequin_Definition ()[joint].parent;
}

void SV_Mannequin_JointPosition (int joint, vec3_t out)
{
	if (!out || joint < 0 || joint >= MANNEQUIN_JOINTS) return;
	VectorCopy (sv_mannequin_env.mannequin.ragdoll.particles[joint].position, out);
}
