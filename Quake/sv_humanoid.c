/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The articulated humanoid in the engine: one free body standing in the
 * world, stepped each tick or by a trainer over the bridge, and read back for
 * whoever draws it. The bridge is a non-blocking TCP listener on the loopback,
 * serviced once a tick. See docs/mannequin.md. */
#include "quakedef.h"
#include "sv_humanoid.h"
#include "articulated_humanoid.h"
#include "humanoid_bridge.h"

/* Turn the humanoid on and step it each tick, so it can be watched without a
 * trainer. */
cvar_t sv_humanoid = {"sv_humanoid", "0", CVAR_NONE};
/* The port `humanoid_bridge` listens on if none is given. */
cvar_t sv_humanoid_port = {"sv_humanoid_port", "7891", CVAR_NONE};
/* A built-in gesture so the humanoid can be seen to move: 0 nothing, 1 waves
 * an arm, 2 walks in place. The trainer's actions override it. */
cvar_t sv_humanoid_demo = {"sv_humanoid_demo", "0", CVAR_NONE};

static humanoid_env_t sv_humanoid_env;
static qboolean		  sv_humanoid_placed; /* in the world and drawn */
static double		  sv_humanoid_accum;  /* seconds owed to the next auto-step */

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static int	  sv_humanoid_listen = -1;
static int	  sv_humanoid_client = -1;
static byte	  sv_humanoid_in[1 + HUMAN_ACT_DIM * 4];
static size_t sv_humanoid_in_len;
static size_t sv_humanoid_in_want;
static byte	  sv_humanoid_out[1 + HUMAN_OBS_DIM * 4 + 16];
static size_t sv_humanoid_out_len;
#endif

/* Stand the humanoid near the player, on the floor under the spot. */
static void SV_Humanoid_Place (void)
{
	float	x = 0, y = 0, z = 64, floorz = 0;
	if (sv_player && svs.maxclients >= 1 && svs.clients[0].active && svs.clients[0].edict)
	{
		x = svs.clients[0].edict->v.origin[0] + 64;
		y = svs.clients[0].edict->v.origin[1] + 48;
		vec3_t start = {x, y, svs.clients[0].edict->v.origin[2]};
		vec3_t end = {x, y, start[2] - 512};
		trace_t tr = SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NOMONSTERS, NULL);
		if (tr.fraction < 1 && !tr.allsolid) floorz = tr.endpos[2];
		else floorz = 0;
		z = floorz + 30.0f;
	}
	HumanoidEnv_Init (&sv_humanoid_env, floorz, 1.0f / 60.0f);
	const float root[3] = {x, y, z};
	Humanoid_Init (&sv_humanoid_env.humanoid, root, 0);
	sv_humanoid_env.humanoid.body.ground_z = floorz;
	sv_humanoid_accum = 0;
}

#ifndef _WIN32
static void SV_Humanoid_Bridge_Start (int port)
{
	if (sv_humanoid_listen >= 0) return;
	const int fd = socket (AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
	{
		Con_Printf ("humanoid_bridge: no socket\n");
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
		Con_Printf ("humanoid_bridge: could not listen on 127.0.0.1:%d\n", port);
		return;
	}
	sv_humanoid_listen = fd;
	Con_Printf ("humanoid_bridge listening on 127.0.0.1:%d\n", port);
}

static void SV_Humanoid_Bridge_Stop (void)
{
	if (sv_humanoid_client >= 0) close (sv_humanoid_client);
	if (sv_humanoid_listen >= 0) close (sv_humanoid_listen);
	sv_humanoid_listen = sv_humanoid_client = -1;
	sv_humanoid_in_len = sv_humanoid_in_want = sv_humanoid_out_len = 0;
}

/* Services the socket: accepts one client and does one request a tick. */
static void SV_Humanoid_Bridge_Poll (void)
{
	if (sv_humanoid_listen < 0) return;
	if (sv_humanoid_client < 0)
	{
		const int fd = accept (sv_humanoid_listen, NULL, NULL);
		if (fd < 0) return;
		fcntl (fd, F_SETFL, O_NONBLOCK);
		sv_humanoid_client = fd;
		sv_humanoid_in_len = sv_humanoid_in_want = sv_humanoid_out_len = 0;
		sv_humanoid_in_want = 1;
	}
	if (sv_humanoid_out_len > 0)
	{
		const ssize_t wrote = write (sv_humanoid_client, sv_humanoid_out, sv_humanoid_out_len);
		if (wrote > 0)
		{
			sv_humanoid_out_len -= (size_t)wrote;
			memmove (sv_humanoid_out, sv_humanoid_out + wrote, sv_humanoid_out_len);
		}
		else if (wrote < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
		{
			close (sv_humanoid_client);
			sv_humanoid_client = -1;
		}
		return;
	}
	while (sv_humanoid_in_len < sv_humanoid_in_want)
	{
		const ssize_t got = read (sv_humanoid_client, sv_humanoid_in + sv_humanoid_in_len, sv_humanoid_in_want - sv_humanoid_in_len);
		if (got > 0) sv_humanoid_in_len += (size_t)got;
		else if (got == 0)
		{
			close (sv_humanoid_client);
			sv_humanoid_client = -1;
			sv_humanoid_in_len = sv_humanoid_in_want = 0;
			return;
		}
		else
		{
			if (errno == EAGAIN || errno == EWOULDBLOCK) return;
			close (sv_humanoid_client);
			sv_humanoid_client = -1;
			return;
		}
		if (sv_humanoid_in_len == 1)
			sv_humanoid_in_want = sv_humanoid_in[0] == HUMANOID_BRIDGE_STEP ? HumanoidBridge_StepRequestSize () : 1;
	}
	size_t rsp_len = 0;
	HumanoidBridge_Handle (&sv_humanoid_env, sv_humanoid_in, sv_humanoid_in_len, sv_humanoid_out, sizeof (sv_humanoid_out), &rsp_len);
	sv_humanoid_in_len = 0;
	sv_humanoid_in_want = 1;
	if (sv_humanoid_in[0] == HUMANOID_BRIDGE_CLOSE)
	{
		close (sv_humanoid_client);
		sv_humanoid_client = -1;
		return;
	}
	if (rsp_len)
	{
		const ssize_t wrote = write (sv_humanoid_client, sv_humanoid_out, rsp_len);
		if (wrote > 0 && (size_t)wrote < rsp_len)
		{
			memmove (sv_humanoid_out, sv_humanoid_out + wrote, rsp_len - (size_t)wrote);
			sv_humanoid_out_len = rsp_len - (size_t)wrote;
		}
		else if (wrote < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			sv_humanoid_out_len = rsp_len;
		else if (wrote < 0)
		{
			close (sv_humanoid_client);
			sv_humanoid_client = -1;
		}
	}
}
#endif /* !_WIN32 */

static void SV_Humanoid_Bridge_f (void)
{
#ifdef _WIN32
	Con_Printf ("humanoid_bridge is not supported on Windows\n");
#else
	if (sv_humanoid_listen >= 0)
	{
		Con_Printf ("humanoid_bridge already listening\n");
		return;
	}
	const int port = Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) : (int)sv_humanoid_port.value;
	SV_Humanoid_Bridge_Start (port);
#endif
}

/* The action index of a link's first value. */
static int SV_Humanoid_ActionOffset (int link)
{
	const art_linkdef_t *def = Humanoid_Definition ();
	int					 k = 0;
	for (int i = 1; i < link; ++i)
	{
		if (def[i].joint_type == ART_SPHERICAL) k += 3;
		else if (def[i].joint_type == ART_REVOLUTE) k += 1;
	}
	return k;
}

static void SV_Humanoid_SetSpherical (float *action, int link, const float axis[3], float angle)
{
	const int k = SV_Humanoid_ActionOffset (link);
	action[k + 0] = axis[0] * angle;
	action[k + 1] = axis[1] * angle;
	action[k + 2] = axis[2] * angle;
}

/* A gesture set from a clock, so the humanoid can be watched moving without a
 * trainer. */
static void SV_Humanoid_Demo (humanoid_t *h, double time)
{
	const int mode = (int)sv_humanoid_demo.value;
	if (!h || mode <= 0) return;
	float action[HUMAN_ACT_DIM];
	memset (action, 0, sizeof (action));
	const float phase = (float)time * 2.0f * 3.14159265f * 0.6f;
	const float swing = sinf (phase) * 0.6f;
	const float axis_x[3] = {1, 0, 0}, axis_y[3] = {0, 1, 0};
	if (mode >= 2)
	{
		/* Walk in place: the hips swing forward and back, the arms opposite. */
		SV_Humanoid_SetSpherical (action, HUMAN_THIGH_L, axis_y, swing);
		SV_Humanoid_SetSpherical (action, HUMAN_THIGH_R, axis_y, -swing);
		SV_Humanoid_SetSpherical (action, HUMAN_UPPERARM_L, axis_y, -swing);
		SV_Humanoid_SetSpherical (action, HUMAN_UPPERARM_R, axis_y, swing);
	}
	else
		SV_Humanoid_SetSpherical (action, HUMAN_UPPERARM_L, axis_x, swing);
	Humanoid_SetActions (h, action);
}

void SV_Humanoid_Init (void)
{
	Cvar_RegisterVariable (&sv_humanoid);
	Cvar_RegisterVariable (&sv_humanoid_port);
	Cvar_RegisterVariable (&sv_humanoid_demo);
	Cmd_AddCommand ("humanoid_bridge", SV_Humanoid_Bridge_f);
}

void SV_Humanoid_Reset (void)
{
#ifndef _WIN32
	SV_Humanoid_Bridge_Stop ();
#endif
	sv_humanoid_placed = false;
	sv_humanoid_accum = 0;
}

void SV_Humanoid_Tick (double frametime)
{
	if (!sv.active || qcvm != &sv.qcvm || !(frametime > 0)) return;
	const qboolean want = sv_humanoid.value > 0
#ifndef _WIN32
		|| sv_humanoid_listen >= 0
#endif
		;
	if (want && !sv_humanoid_placed)
	{
		SV_Humanoid_Place ();
		sv_humanoid_placed = true;
	}
#ifndef _WIN32
	if (sv_humanoid_listen >= 0) SV_Humanoid_Bridge_Poll ();
#endif
	if (sv_humanoid.value > 0 && sv_humanoid_placed)
	{
#ifndef _WIN32
		if (sv_humanoid_client >= 0) return;
#endif
		sv_humanoid_accum += frametime;
		if (sv_humanoid_demo.value > 0) SV_Humanoid_Demo (&sv_humanoid_env.humanoid, qcvm->time);
		int steps = 0;
		while (sv_humanoid_accum >= sv_humanoid_env.control_dt && steps < 8)
		{
			float obs[HUMAN_OBS_DIM];
			bool  done;
			HumanoidEnv_Advance (&sv_humanoid_env, obs, &done);
			(void)obs;
			(void)done;
			sv_humanoid_accum -= sv_humanoid_env.control_dt;
			++steps;
		}
		if (sv_humanoid_accum >= sv_humanoid_env.control_dt) sv_humanoid_accum = 0;
	}
}

qboolean SV_Humanoid_Active (void)
{
	return sv_humanoid_placed && sv.active;
}

int SV_Humanoid_LinkCount (void)
{
	return HUMAN_LINKS;
}

int SV_Humanoid_LinkParent (int link)
{
	if (link < 0 || link >= HUMAN_LINKS) return -1;
	return Humanoid_Definition ()[link].parent;
}

void SV_Humanoid_LinkPosition (int link, vec3_t out)
{
	if (!out || link < 0 || link >= HUMAN_LINKS) return;
	float pos[3], quat[4];
	Humanoid_LinkTransform (&sv_humanoid_env.humanoid, link, pos, quat);
	VectorCopy (pos, out);
}
