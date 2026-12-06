/* Smoke: what a rocket leaves behind it and an explosion sends up, as a
 * volume that is stepped off the main thread and drawn through. And the
 * clouds of a map's sky, as another. */
#include "quakedef.h"
#include "tasks.h"
#include "atomics.h"
#include "volume_sim.h"
#include "volume_clouds.h"
#include "r_volume.h"
#include "radiance_runtime.h"

#define SMOKE_CELL	8.0f /* units a cell */
#define SMOKE_PUFFS 256	 /* the most puffs kept from one step to the next */
#define SMOKE_FIRE_AT 0.9f /* how warm smoke is before it is fire */

/* 0 for the particles Quake has always had. */
cvar_t r_smoke = {"r_smoke", "1", CVAR_ARCHIVE};
/* How much of it there is: 1 as made, 2 for twice as much. */
cvar_t r_smoke_amount = {"r_smoke_amount", "1", CVAR_ARCHIVE};
/* Seconds in which it thins to about a third. */
cvar_t r_smoke_time = {"r_smoke_time", "5", CVAR_ARCHIVE};
/* How many times a second it is stepped. */
cvar_t r_smoke_rate = {"r_smoke_rate", "30", CVAR_ARCHIVE};
/* The most blocks of it, each 64 units a side. */
cvar_t r_smoke_blocks = {"r_smoke_blocks", "768", CVAR_ARCHIVE};
/* How fast what is as warm as 1 is sent upward, in units a second squared. */
cvar_t r_smoke_rise = {"r_smoke_rise", "150", CVAR_ARCHIVE};
/* How uneven its curls make it: 0 for smooth, 0.8 for ragged. */
cvar_t r_smoke_curls = {"r_smoke_curls", "0.5", CVAR_ARCHIVE};
/* How much of the light a unit of it stops where it is as thick as 1. */
cvar_t r_smoke_stops = {"r_smoke_stops", "0.08", CVAR_ARCHIVE};
/* How bright the fire in it is: 1 as made. */
cvar_t r_smoke_fire = {"r_smoke_fire", "1", CVAR_ARCHIVE};
/* How far the light of its fire reaches, beside what it would: 1 as made, 0 for fire that lights nothing. */
cvar_t r_smoke_light = {"r_smoke_light", "1", CVAR_ARCHIVE};
/* How many cells between two looks along a line of sight: less is finer and slower. */
cvar_t r_smoke_stride = {"r_smoke_stride", "0.75", CVAR_ARCHIVE};

/* Grain for smoke and clouds in 8-bit colour: how much each point of the
 * screen is made lighter or darker than the next, at most, as a share of
 * full brightness. A smooth shade of smoke has few colours of the palette to
 * be drawn with and comes out in bands; with grain the bands are broken up.
 * 0 for none. In full colour there are no bands and there is no grain. */
cvar_t r_volume_noise = {"r_volume_noise", "0.06", CVAR_ARCHIVE};
extern cvar_t vid_palettize;

float CL_Volume_Noise (void)
{
	return vid_palettize.value != 0 ? CLAMP (0.0f, r_volume_noise.value, 1.0f) : 0.0f;
}

typedef struct
{
	float at[3], radius, thick, warm, going[3], burst;
} smoke_puff_t;

static struct
{
	volume_t	   *volume;
	r_volume_t	   *shown;
	qmodel_t	   *world; /* the map it is in */
	uint32_t		most;
	smoke_puff_t	puffs[SMOKE_PUFFS];
	uint32_t		puff_count;
	atomic_uint32_t stepping; /* a step is being taken on another thread */
	task_handle_t	task;
	float			step;
	double			next; /* when the next step is due, by the client's clock */
	double			step_ms, steps;
} smoke;

/* What stops smoke: whatever of the map is not air. Asked on the thread
 * that steps, of a map that is not let go while it does. */
static bool CL_Smoke_Solid (void *user, const float point[3])
{
	qmodel_t *world = (qmodel_t *)user;
	vec3_t	  at = {point[0], point[1], point[2]};
	return Mod_PointInLeaf (at, world)->contents != CONTENTS_EMPTY;
}

/* The light of the map at a place, as a share of full for each colour. A
 * place in a wall has the light of the nearest air to it. */
static void CL_Smoke_Light (const float at[3], float light[3])
{
	static const float nearby[7][3] = {{0, 0, 0}, {0, 0, 24}, {0, 0, -24}, {24, 0, 0}, {-24, 0, 0}, {0, 24, 0}, {0, -24, 0}};
	light[0] = light[1] = light[2] = 0;
	for (int i = 0; i < 7; ++i)
	{
		vec3_t where = {at[0] + nearby[i][0], at[1] + nearby[i][1], at[2] + nearby[i][2]};
		if (Mod_PointInLeaf (where, cl.worldmodel)->contents != CONTENTS_EMPTY) continue;
		lightcache_t none;
		vec3_t		 color;
		memset (&none, 0, sizeof (none));
		R_LightPoint (where, 0.f, &none, &color);
		/* A map made darker is darker for what is in it too; 200 is full, as for a model. */
		const float gain = (R_RadianceActive () ? R_RadianceWorldGain () : 1.0f) / 200.0f;
		for (int k = 0; k < 3; ++k)
			light[k] = color[k] * gain;
		return;
	}
}

static void CL_Smoke_StepTask (void *unused)
{
	const double start = Sys_DoubleTime ();
	Volume_Step (smoke.volume, smoke.step);
	smoke.step_ms += (Sys_DoubleTime () - start) * 1000.0;
	smoke.steps += 1;
	Atomic_StoreUInt32 (&smoke.stepping, 0);
}

/* No step is being taken when this returns. */
static void CL_Smoke_Wait (void)
{
	if (Atomic_LoadUInt32 (&smoke.stepping)) Task_Join (smoke.task, TASK_TIMEOUT_INFINITE);
}

void CL_Smoke_Stop (void)
{
	CL_Smoke_Wait ();
	if (smoke.volume) Volume_Clear (smoke.volume);
	R_Volume_Clear (smoke.shown);
	smoke.puff_count = 0;
	smoke.world = NULL;
}

qboolean CL_Smoke_Replaces (void)
{
	return r_smoke.value > 0 && cl.worldmodel && cls.signon == SIGNONS;
}

/* The volume for this map, made anew when the map or its size has changed. */
static qboolean CL_Smoke_Ready (void)
{
	if (!CL_Smoke_Replaces ()) return false;
	const uint32_t most = (uint32_t)CLAMP (16.0f, r_smoke_blocks.value, 4096.0f);
	if (smoke.volume && smoke.world == cl.worldmodel && smoke.most == most) return true;
	CL_Smoke_Stop ();
	Volume_Free (smoke.volume);
	volume_settings_t settings;
	memset (&settings, 0, sizeof (settings));
	settings.cell = SMOKE_CELL;
	settings.most = most;
	settings.rise = r_smoke_rise.value;
	settings.fade = r_smoke_time.value;
	settings.cool = 1.0f;
	settings.hottest = 2.0f;
	settings.drag = 1.5f;
	settings.swirl = 2.5f;
	settings.rounds = 16;
	settings.thin = 0.004f;
	settings.keep = 0.75f;
	settings.fastest = 220;
	settings.solid = CL_Smoke_Solid;
	settings.user = cl.worldmodel;
	smoke.volume = Volume_Create (&settings);
	if (!smoke.shown)
	{
		const int cells[3] = {256, 256, 128};
		smoke.shown = R_Volume_Create (cells, SMOKE_CELL, false);
	}
	smoke.world = cl.worldmodel;
	smoke.most = most;
	smoke.next = 0;
	return smoke.volume && smoke.shown;
}

void CL_Smoke_Puff (const vec3_t at, float radius, float thick, float warm, const vec3_t going, float burst)
{
	if (!CL_Smoke_Ready () || smoke.puff_count >= SMOKE_PUFFS || !(r_smoke_amount.value > 0)) return;
	smoke_puff_t *puff = &smoke.puffs[smoke.puff_count++];
	VectorCopy (at, puff->at);
	puff->radius = radius;
	puff->thick = thick * r_smoke_amount.value;
	puff->warm = warm;
	puff->burst = burst;
	if (going) VectorCopy (going, puff->going);
	else
		puff->going[0] = puff->going[1] = puff->going[2] = 0;
}

/* What something that flies burning leaves behind it between two places:
 * a rocket, or a grenade, which smokes less and is not as hot. */
void CL_Smoke_Trail (const vec3_t start, const vec3_t end, qboolean rocket)
{
	if (!CL_Smoke_Ready ()) return;
	vec3_t along;
	VectorSubtract (end, start, along);
	const float length = VectorNormalize (along);
	if (!(length > 0.01f) || length > 2048) return;
	/* A puff every twelve units or so, each with as much as its share of the way. */
	const int	puffs = (int)ceilf (length / 12.0f);
	const float share = length / (float)puffs / 12.0f;
	for (int i = 0; i < puffs; ++i)
	{
		const float part = ((float)i + 0.5f) / (float)puffs;
		vec3_t		at, going;
		VectorMA (start, part * length, along, at);
		/* It is left going back the way the thing came from, a little, and any way at all. */
		for (int k = 0; k < 3; ++k)
			going[k] = -along[k] * (rocket ? 25.0f : 8.0f) + (float)((rand () & 255) - 128) * (10.0f / 128.0f);
		CL_Smoke_Puff (at, rocket ? 7.0f : 6.0f, (rocket ? 5.0f : 3.0f) * share, rocket ? 0.6f : 0.35f, going, 6);
	}
}

/* What an explosion sends up: a ball of it, hot, thrown outward. */
void CL_Smoke_Explosion (const vec3_t at)
{
	/* One explosion is told of more than once: the game says there is one, and the thing that blew up turns into
	 * the picture of one. It is one ball of fire. */
	static struct
	{
		vec3_t at;
		double when;
	} lately[8];
	static int next;
	for (int i = 0; i < 8; ++i)
	{
		vec3_t apart;
		VectorSubtract (at, lately[i].at, apart);
		if (lately[i].when && cl.time >= lately[i].when && cl.time - lately[i].when < 0.2 && VectorLength (apart) < 56) return;
	}
	if (!CL_Smoke_Replaces ()) return;
	VectorCopy (at, lately[next].at);
	lately[next].when = cl.time > 0 ? cl.time : 1e-6;
	next = (next + 1) & 7;

	vec3_t up = {0, 0, 30};
	/* The ball of fire: far hotter than it need be to be fire, since it thins as it spreads and has to be fire still
	 * a second on; and thrown outward. */
	CL_Smoke_Puff (at, 34, 0.7f, 9.0f, up, 110);
	/* It is not a ball: lumps of it go their own ways. */
	for (int i = 0; i < 4; ++i)
	{
		vec3_t off, lump, going;
		for (int k = 0; k < 3; ++k)
			off[k] = (float)((rand () & 255) - 128) / 128.0f;
		off[2] = fabsf (off[2]) * 0.6f; /* up and outward, not into the floor */
		VectorMA (at, 18, off, lump);
		VectorScale (off, 120, going);
		going[2] += 40;
		CL_Smoke_Puff (lump, 16 + (float)(rand () & 7), 0.5f, 6.0f, going, 70);
	}
	/* And smoke about it, further out and not as hot. */
	CL_Smoke_Puff (at, 56, 0.2f, 0.5f, up, 60);
}

/* Fire gives light. Where the smoke is warm enough to be fire, a light is put, as strong as there is fire and
 * the colour of it, and goes with the fire as it rises and cools: for as long as an explosion burns it lights
 * what is about it, the smoke it makes and the walls. Asked while no step is being taken. */
#define SMOKE_LIGHT_KEY 0x7f000010 /* outside entity numbers, the map's lights and the flashlight's */
#define SMOKE_LIGHTS	4

static void CL_Smoke_Lights (float seconds)
{
	if (!(r_smoke_light.value > 0)) return;
	volume_glow_t glows[12];
	uint32_t	  count = Volume_Glows (smoke.volume, SMOKE_FIRE_AT, glows, 12);
	/* Fire that is one fire is one light: blocks of it near each other are put together, the lesser into the greater. */
	for (uint32_t i = 0; i < count; ++i)
		for (uint32_t j = i + 1; j < count;)
		{
			vec3_t apart;
			VectorSubtract (glows[i].at, glows[j].at, apart);
			if (VectorLength (apart) > 110)
			{
				++j;
				continue;
			}
			const float sum = glows[i].heat + glows[j].heat;
			for (int k = 0; k < 3; ++k)
				glows[i].at[k] = (glows[i].at[k] * glows[i].heat + glows[j].at[k] * glows[j].heat) / sum;
			glows[i].heat = sum;
			glows[i].warmest = q_max (glows[i].warmest, glows[j].warmest);
			glows[j] = glows[--count];
		}
	int lights = 0;
	for (uint32_t i = 0; i < count && lights < SMOKE_LIGHTS; ++i)
	{
		/* Too little fire to light anything: what a gun lets out, the last of a ball of it. */
		if (glows[i].heat < 3000) continue;
		dlight_t   *dl = CL_AllocDlight (SMOKE_LIGHT_KEY + lights++);
		const float hot = CLAMP (0.0f, (glows[i].warmest - SMOKE_FIRE_AT) / 2.0f, 1.0f);
		VectorCopy (glows[i].at, dl->origin);
		/* It reaches as far as there is fire: the cube root of how much. A whole explosion's reaches 300 units. */
		dl->radius = q_min (5.5f * cbrtf (glows[i].heat) * r_smoke_light.value, 420.0f);
		dl->color[0] = 1.0f;
		dl->color[1] = 0.45f + 0.4f * hot;
		dl->color[2] = 0.12f + 0.5f * hot;
		/* Until a step or two on: the next showing puts it where the fire then is. */
		dl->die = cl.time + seconds * 2.5f;
	}
}

/* What a shot knocks out of a wall. */
void CL_Smoke_Dust (const vec3_t at, int count)
{
	CL_Smoke_Puff (at, 5, 0.08f * (float)q_min (count, 40), 0.05f, NULL, 12);
}

/* Clouds: 0 for the two layers of a map's sky as they always were. */
cvar_t r_clouds = {"r_clouds", "1", CVAR_ARCHIVE};
/* How much of the sky is under cloud, 0 to 1. */
cvar_t r_clouds_cover = {"r_clouds_cover", "0.45", CVAR_ARCHIVE};
/* How fast the wind carries them, in their cells a second. */
cvar_t r_clouds_wind = {"r_clouds_wind", "0.6", CVAR_ARCHIVE};
/* How many looks along a line of sight: less is coarser and faster. */
cvar_t r_clouds_looks = {"r_clouds_looks", "40", CVAR_ARCHIVE};

#define CLOUDS_STEP	 0.5f /* seconds between two steps of the sky */
#define CLOUDS_UNDER 20.0f /* how many cells above the eye the underside of the clouds is */

static struct
{
	clouds_t	   *sky;
	r_volume_t	   *shown;
	qboolean		begun;	  /* the sky it began with is shown */
	atomic_uint32_t stepping; /* a step is being taken on another thread */
	task_handle_t	task;
	double			next;	/* when the next step is due, by the client's clock */
	double			wanted; /* when the sky last drew them */
	double			step_ms, steps;
	/* How much of the sun comes through them to the eye: when they were last shown, and a step on from then. */
	float  through[2];
	double through_at;
} clouds;

/* The sun is high and off to one side. */
static const float cloud_sun[3] = {0.45f, 0.30f, 0.84f};

/* How far the wind has carried the clouds at a time, in their cells: they come round. */
static void CL_Clouds_Drift (double time, float drift[2])
{
	drift[0] = (float)fmod (time * r_clouds_wind.value * 0.92, CLOUDS_ACROSS);
	drift[1] = (float)fmod (time * r_clouds_wind.value * 0.39, CLOUDS_ACROSS);
}

/* How much of the sun comes through the clouds to the eye at a time: what
 * is in the way of it, added up along the line to it. Asked while no step is
 * being taken. */
static float CL_Clouds_Through (const volume_t *volume, double time)
{
	float drift[2], thick = 0;
	CL_Clouds_Drift (time, drift);
	const float enter = CLOUDS_UNDER / cloud_sun[2], leave = (CLOUDS_UNDER + CLOUDS_HIGH) / cloud_sun[2], stride = (leave - enter) / 24;
	for (int i = 0; i < 24; ++i)
	{
		const float t = enter + ((float)i + 0.5f) * stride;
		const float at[3] = {drift[0] + cloud_sun[0] * t, drift[1] + cloud_sun[1] * t, cloud_sun[2] * t - CLOUDS_UNDER};
		thick += Volume_Thick (volume, at) * stride;
	}
	return expf (-0.16f * thick);
}

/* Which way the sun is, and how much of it comes through the clouds, while
 * the sky is being drawn with clouds in it. */
qboolean CL_Clouds_Sun (vec3_t toward, float *through)
{
	if (!CL_Clouds_Ready () || realtime - clouds.wanted > 0.5) return false;
	VectorCopy (cloud_sun, toward);
	const float along = (float)CLAMP (0.0, (cl.time - clouds.through_at) / CLOUDS_STEP, 1.0);
	*through = clouds.through[0] + (clouds.through[1] - clouds.through[0]) * along;
	return true;
}

static void CL_Clouds_StepTask (void *unused)
{
	const double start = Sys_DoubleTime ();
	Clouds_Step (clouds.sky, CLOUDS_STEP);
	clouds.step_ms += (Sys_DoubleTime () - start) * 1000.0;
	clouds.steps += 1;
	Atomic_StoreUInt32 (&clouds.stepping, 0);
}

qboolean CL_Clouds_Ready (void)
{
	return r_clouds.value > 0 && clouds.begun && R_Volume_Shown (clouds.shown) > 0;
}

/* Each frame: the sky is made when there is first a map, and stepped twice
 * a second on another thread for as long as it is being looked at. */
void CL_Clouds_Run (void)
{
	if (!(r_clouds.value > 0) || !cl.worldmodel || cls.signon != SIGNONS) return;
	if (Atomic_LoadUInt32 (&clouds.stepping)) return;
	if (!clouds.sky)
	{
		clouds.sky = Clouds_Create (r_clouds_cover.value);
		const int cells[3] = {CLOUDS_ACROSS, CLOUDS_ACROSS, CLOUDS_HIGH};
		clouds.shown = R_Volume_Create (cells, 1.0f, true);
	}
	if (!clouds.sky || !clouds.shown) return;
	volume_t *volume = Clouds_Volume (clouds.sky);
	if (!clouds.begun)
	{
		/* Shown twice over: there is nothing before the first for the sky to come from. */
		R_Volume_Show (clouds.shown, volume, vec3_origin, CLOUDS_STEP, NULL);
		R_Volume_Show (clouds.shown, volume, vec3_origin, CLOUDS_STEP, NULL);
		clouds.begun = true;
		clouds.next = cl.time;
		clouds.through[0] = clouds.through[1] = CL_Clouds_Through (volume, cl.time);
		clouds.through_at = cl.time;
		return;
	}
	/* Under a roof the sky waits. */
	if (realtime - clouds.wanted > 3.0) return;
	if (cl.time < clouds.next - 5.0) clouds.next = 0; /* the clock went back */
	if (cl.time < clouds.next) return;
	R_Volume_Show (clouds.shown, volume, vec3_origin, CLOUDS_STEP, NULL);
	clouds.through[0] = CL_Clouds_Through (volume, cl.time);
	clouds.through[1] = CL_Clouds_Through (volume, cl.time + CLOUDS_STEP);
	clouds.through_at = cl.time;
	Clouds_Cover (clouds.sky, r_clouds_cover.value);
	clouds.next = q_max (clouds.next + CLOUDS_STEP, cl.time);
	Atomic_StoreUInt32 (&clouds.stepping, 1);
	clouds.task = Task_AllocateAssignFuncAndSubmit (CL_Clouds_StepTask, NULL, 0);
}

/* As the shader has it. */
typedef struct
{
	float cells[4], slab[4], drift[4], sun[4], bright[4], dark[4], detail[4], behind[4];
} cloud_uniforms_t;

void CL_Clouds_Bind (cb_context_t *cbx, const float flat[3], const float behind[3])
{
	VkDescriptorSet sets[2], uniform_set;
	float			along;
	if (!R_Volume_Textures (clouds.shown, &sets[0], &sets[1], &along)) return;
	clouds.wanted = realtime;
	VkBuffer		  buffer;
	uint32_t		  offset;
	cloud_uniforms_t *u = (cloud_uniforms_t *)R_UniformAllocate (sizeof (*u), &buffer, &offset, &uniform_set);
	memset (u, 0, sizeof (*u));
	u->cells[0] = u->cells[1] = 1.0f / CLOUDS_ACROSS;
	u->cells[2] = 1.0f / CLOUDS_HIGH;
	u->cells[3] = along;
	u->slab[0] = CLOUDS_UNDER;
	u->slab[1] = CLOUDS_HIGH;
	u->slab[2] = CLAMP (8.0f, r_clouds_looks.value, 96.0f);
	u->slab[3] = (float)fmod (cl.time, 4096.0);
	/* The wind has carried them so far, and they come round. */
	CL_Clouds_Drift (cl.time, u->drift);
	u->drift[2] = 0.05f;
	u->drift[3] = 260;
	VectorCopy (cloud_sun, u->sun);
	u->sun[3] = 1.0f;
	/* They are the colour the map's own clouds are, lighter in the sun and darker in their own shade. */
	for (int k = 0; k < 3; ++k)
	{
		u->bright[k] = flat[k] * 1.9f + 0.1f;
		u->dark[k] = flat[k] * 0.4f;
		/* The sky behind them is the colour the far layer of the map's sky was, and darker: that layer was clouds too. */
		u->behind[k] = behind[k] * 0.6f;
	}
	u->behind[3] = CL_Volume_Noise ();
	u->bright[3] = 0.16f;
	u->dark[3] = 0.45f;
	u->detail[0] = 1.0f / 24;
	u->detail[1] = 3.1f;
	u->detail[2] = 0.04f;
	u->detail[3] = 0.2f;
	const VkPipelineLayout layout = vulkan_globals.sky_cloud_pipeline_layout.handle;
	vulkan_globals.vk_cmd_bind_descriptor_sets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 2, sets, 0, NULL);
	vulkan_globals.vk_cmd_bind_descriptor_sets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 3, 1, &uniform_set, 1, &offset);
}

/* What a gun lets out of its muzzle when it is fired: a puff, warm, going
 * the way the gun points. */
void CL_Smoke_Muzzle (const vec3_t at, const vec3_t forward, float much)
{
	vec3_t going;
	VectorScale (forward, 50, going);
	going[2] += 8;
	CL_Smoke_Puff (at, 5, 10 * much, 8, going, 10);
}

static void CL_Smoke_Stats_f (void)
{
	if (clouds.sky)
		Con_Printf (
			"Clouds: %.0f%% of the sky under cloud, %.1f ms a step over %.0f steps%s\n",
			Atomic_LoadUInt32 (&clouds.stepping) ? 0.0 : (double)Clouds_Covered (clouds.sky) * 100.0, clouds.steps > 0 ? clouds.step_ms / clouds.steps : 0.0, clouds.steps,
			Atomic_LoadUInt32 (&clouds.stepping) ? ", stepping now" : "");
	Con_Printf (
		"Smoke: %u blocks of %u, %u shown, %.2f ms a step over %.0f steps%s\n", smoke.volume && !Atomic_LoadUInt32 (&smoke.stepping) ? Volume_BlockCount (smoke.volume) : 0,
		smoke.most, R_Volume_Shown (smoke.shown), smoke.steps > 0 ? smoke.step_ms / smoke.steps : 0.0, smoke.steps, Atomic_LoadUInt32 (&smoke.stepping) ? ", stepping now" : "");
}

/* Each frame: when the last step is done and the next is due, what the step
 * made is what is shown, the puffs made since are put in, and the next step
 * is begun on another thread. */
void CL_Smoke_Run (void)
{
	if (!CL_Smoke_Replaces ())
	{
		if (smoke.world) CL_Smoke_Stop ();
		return;
	}
	if (Atomic_LoadUInt32 (&smoke.stepping)) return;
	if (cl.time < smoke.next - 1.0) smoke.next = 0; /* the clock went back */
	if (cl.time < smoke.next) return;
	if (!CL_Smoke_Ready ()) return;
	if (!smoke.puff_count && !Volume_BlockCount (smoke.volume) && !R_Volume_Shown (smoke.shown)) return;

	const float step = 1.0f / CLAMP (5.0f, r_smoke_rate.value, 120.0f);
	R_Volume_Show (smoke.shown, smoke.volume, r_refdef.vieworg, step, CL_Smoke_Light);
	CL_Smoke_Lights (step);
	for (uint32_t i = 0; i < smoke.puff_count; ++i)
	{
		const smoke_puff_t *puff = &smoke.puffs[i];
		Volume_Emit (smoke.volume, puff->at, puff->radius, puff->thick, puff->warm, puff->going, puff->burst);
	}
	smoke.puff_count = 0;
	volume_settings_t *settings = Volume_Settings (smoke.volume);
	settings->rise = r_smoke_rise.value;
	settings->fade = r_smoke_time.value;
	smoke.step = step;
	/* No further behind than a step: a frame that took long does not have it catch up. */
	smoke.next = q_max (smoke.next + step, cl.time);
	Atomic_StoreUInt32 (&smoke.stepping, 1);
	smoke.task = Task_AllocateAssignFuncAndSubmit (CL_Smoke_StepTask, NULL, 0);
}

/* Drawn where the soft particles are, over what has been drawn. */
void CL_Smoke_Draw (cb_context_t *cbx)
{
	if (!(r_smoke.value > 0) || !R_Volume_Shown (smoke.shown)) return;
	r_volume_look_t look;
	memset (&look, 0, sizeof (look));
	look.stuff[0] = 0.52f;
	look.stuff[1] = 0.51f;
	look.stuff[2] = 0.50f;
	look.stops = q_max (r_smoke_stops.value, 0.0f);
	look.glow[0] = 1.0f;
	look.glow[1] = 0.55f;
	look.glow[2] = 0.16f;
	look.glows_at = SMOKE_FIRE_AT;
	look.fire_stops = 0.05f;
	look.fire_bright = q_max (r_smoke_fire.value, 0.0f);
	look.curl = 72;
	look.eaten = r_smoke_curls.value;
	look.drift = 10;
	look.finer = 2.7f;
	look.least = 0.015f;
	look.shade = 1.0f;
	look.onward = 0.35f;
	look.stride = r_smoke_stride.value;
	look.grain = CL_Volume_Noise ();
	R_Volume_Draw (cbx, smoke.shown, &look);
}

void CL_Smoke_Init (void)
{
	Cvar_RegisterVariable (&r_smoke);
	Cvar_RegisterVariable (&r_smoke_amount);
	Cvar_RegisterVariable (&r_smoke_time);
	Cvar_RegisterVariable (&r_smoke_rate);
	Cvar_RegisterVariable (&r_smoke_blocks);
	Cvar_RegisterVariable (&r_smoke_rise);
	Cvar_RegisterVariable (&r_smoke_curls);
	Cvar_RegisterVariable (&r_smoke_stops);
	Cvar_RegisterVariable (&r_smoke_stride);
	Cvar_RegisterVariable (&r_smoke_fire);
	Cvar_RegisterVariable (&r_smoke_light);
	Cvar_RegisterVariable (&r_clouds);
	Cvar_RegisterVariable (&r_clouds_cover);
	Cvar_RegisterVariable (&r_clouds_wind);
	Cvar_RegisterVariable (&r_clouds_looks);
	Cvar_RegisterVariable (&r_volume_noise);
	Cmd_AddCommand ("smoke_stats", CL_Smoke_Stats_f);
}
