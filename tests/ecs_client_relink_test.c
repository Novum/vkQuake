/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise production relinking with synthetic network state and stubs for
 * rendering and particles. This does not parse packets or render images. */
#include "cl_main.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

server_t   sv;
viddef_t   vid;
cvar_t	   r_lerpmove, r_lerpturn, r_lerpmodels, chase_active;
float	   host_netinterval;
int		   r_trace_line_cache_counter;
static int freed, allocated, effect_order[16], effect_count;
static uint32_t visual_fixture_count;
static qmodel_t visual_fixture_model;
static qboolean visual_batch_supported;
static uint64_t visual_fixture_revision = 1;
static int visual_snapshot_copies;
static float visual_fixture_offset;
/* Blood: so many drops, each an entity of the fixture's. */
static uint32_t blood_fixture_count;
static entity_t blood_fixture_entities[CL_BLOOD_MOST];
void CL_Blood_Init (void) {}
refdef_t r_refdef;
static int muzzle_fires, muzzle_smokes;
static float muzzle_much;
void R_MuzzleFire (vec3_t org, vec3_t dir, int count) { ++muzzle_fires; }
void CL_Smoke_Muzzle (const vec3_t at, const vec3_t forward, float much) { ++muzzle_smokes; muzzle_much = much; }
static qboolean smoke_replaces;
static int explosions;
static vec3_t exploded_where;
void CL_Smoke_Explosion (const vec3_t at) { ++explosions; VectorCopy (at, exploded_where); }
qboolean CL_Smoke_Replaces (void) { return smoke_replaces; }
uint32_t CL_Blood_Count (void) { return blood_fixture_count; }
entity_t *CL_Blood_Entity (uint32_t place) { return place < blood_fixture_count * 2 && !(place & 1) ? &blood_fixture_entities[place] : NULL; }
uint64_t SV_ECSStressVisualRevision (void) { return visual_fixture_revision; }
qboolean R_ECSVisualBatchSupported (qmodel_t *model)
{
	assert (model == &visual_fixture_model);
	return visual_batch_supported;
}
static float visual_fixture_size[3];
uint32_t SV_ECSStressVisualSnapshot (vec3_t *positions, vec3_t *sizes, uint32_t capacity)
{
	if (positions) ++visual_snapshot_copies;
	for (uint32_t i = 0; positions && i < capacity && i < visual_fixture_count; ++i)
	{
		positions[i][0] = (float)i + visual_fixture_offset;
		positions[i][1] = 2;
		positions[i][2] = 3;
		/* Every other marker has the box, when there is one. */
		for (int axis = 0; sizes && axis < 3; ++axis) sizes[i][axis] = i & 1 ? visual_fixture_size[axis] : 0;
	}
	return visual_fixture_count;
}
qmodel_t *Mod_ForName (const char *name, qboolean crash)
{
	(void)crash;
	assert (!strcmp (name, "progs/quiver_ripple.mdl"));
	return &visual_fixture_model;
}
void Con_Warning (const char *fmt, ...) { (void)fmt; }
void *Mem_Alloc (size_t n) { void *p = calloc (1, n); assert (p); return p; }
void Mem_Free (const void *p) { free ((void *)p); }
void	  *Mem_Realloc (void *p, size_t n)
{
	void *r = realloc (p, n);
	assert (r);
	return r;
}
void SCR_UpdateZoom (void) {}
void R_FreeEntityBLAS (entity_t *e)
{
	(void)e;
	freed++;
}
void R_AllocateEntityBLAS (entity_t *e)
{
	(void)e;
	allocated++;
}
void R_UpdateEntityDlights (void) {}
/* The server's ragdolls: entity 2 has a body of three joints when asked for. */
static jointpose_t ragdoll_fixture[3], ragdoll_fixture_before[3];
static int		   ragdoll_fixture_joints;
const jointpose_t *SV_Ragdoll_Pose (int entity, int *numjoints, const jointpose_t **before)
{
	if (entity != 2 || !ragdoll_fixture_joints) return NULL;
	*numjoints = ragdoll_fixture_joints;
	if (before) *before = ragdoll_fixture_before;
	return ragdoll_fixture;
}
void Cvar_SetValueQuick (cvar_t *var, const float value) { var->value = value; }
void R_RocketTrail (vec3_t a, vec3_t b, int t)
{
	(void)a;
	(void)b;
	(void)t;
}
void R_EntityParticles (entity_t *e)
{
	effect_order[effect_count++] = (int)(e - cl.entities);
}
int32_t COM_Rand (void)
{
	return 7;
}
int PScript_ParticleTrail (vec3_t a, vec3_t b, int t, float f, int k, vec3_t axis[3], struct trailstate_s **s)
{
	(void)a;
	(void)b;
	(void)t;
	(void)f;
	(void)k;
	(void)axis;
	(void)s;
	return 0;
}
int PScript_RunParticleEffectState (vec3_t a, vec3_t b, float f, int t, struct trailstate_s **s)
{
	(void)a;
	(void)b;
	(void)f;
	(void)t;
	(void)s;
	return 0;
}
int PScript_EntParticleTrail (vec3_t a, entity_t *e, const char *n)
{
	(void)a;
	(void)e;
	(void)n;
	return 0;
}
FUNC_NORETURN void Host_Error (const char *fmt, ...)
{
	(void)fmt;
	abort ();
}

int main (void)
{
	cl.max_edicts = 8;
	cl.num_entities = 6;
	cl.entities = calloc (cl.max_edicts, sizeof (*cl.entities));
	assert (cl.entities);
	cl_network_world = ECS_CreateWorld (cl.max_edicts);
	assert (cl_network_world);
	cl_network_binding_type = ECS_Register (cl_network_world, sizeof (cl_network_binding_t));
	assert (cl_network_binding_type != ECS_INVALID_COMPONENT);
	for (int i = 5; i >= 0; --i)
		CL_ECSBindNetworkEntity (i);
	qmodel_t model = {0};
	model.traileffect = model.emiteffect = -1;
	cl.mtime[0] = 10;
	cl.mtime[1] = 9.9;
	cl.time = 10;
	cl.oldtime = 9.95;
	cls.timedemo = true;
	for (int i = 1; i < 6; ++i)
	{
		cl.entities[i].model = &model;
		cl.entities[i].msgtime = 10;
	}
	cl.entities[1].msgtime = 9; /* dropped entity */
	cl.entities[2].effects = EF_BRIGHTFIELD;
	cl.entities[3].effects = EF_BRIGHTFIELD;
	cl.entities[3].netstate.tagentity = 2; /* valid parent */
	cl.entities[4].effects = EF_BRIGHTLIGHT;
	cl.entities[4].alpha = 128;			   /* translucent, but must stay in visibility list */
	cl.entities[5].netstate.tagentity = 7; /* unknown parent */
	CL_RelinkEntities ();
	assert (freed == 1 && cl.entities[1].model == NULL && r_trace_line_cache_counter == 1);
	assert (cl_numvisedicts == 3 && allocated == 3);
	assert (cl_visedicts[0] == &cl.entities[2] && cl_visedicts[1] == &cl.entities[3] && cl_visedicts[2] == &cl.entities[4]);
	assert (effect_count == 2 && effect_order[0] == 2 && effect_order[1] == 3);
	assert (cl.entities[4].alpha == 128);
	int light_found = 0;
	for (int i = 0; i < MAX_DLIGHTS; i++)
		if (cl_dlights[i].key == 4 && cl_dlights[i].radius > 0)
			light_found = 1;
	assert (light_found);
	/* An entity returning after an omitted update must reappear in slot order. */
	cl.entities[1].model = &model;
	cl.entities[1].msgtime = 10;
	cl.entities[1].forcelink = true;
	cl.entities[1].msg_origins[0][0] = 22;
	CL_RelinkEntities ();
	assert (cl_numvisedicts == 4 && cl_visedicts[0] == &cl.entities[1] && cl.entities[1].origin[0] == 22);
	/* A backward demo jump resets frame/origin interpolation history. */
	cl.time = 9;
	cl.oldtime = 10;
	cl.mtime[0] = 9;
	cl.mtime[1] = 8.9;
	for (int i = 1; i < 6; i++)
		cl.entities[i].msgtime = 9;
	cl.entities[2].frame = 7;
	cl.entities[2].lerp.prev_frame = 42;
	cl.entities[2].lerp.snap_frames = 2;
	cl.entities[2].msg_origins[0][0] = 5;
	uint32_t before_rewind_generation = cl.entities[2].render_generation;
	CL_RelinkEntities ();
	assert (cl.entities[2].lerp.prev_frame == 7 && cl.entities[2].lerp.snap_frames == 0 && cl.entities[2].lerp.prev_origin[0] == 5);
	assert (cl.entities[2].render_generation == before_rewind_generation + 1u);
	/* A complete local snapshot is added in one frame, including its last ID;
	 * it is cleared when the local server is not running. */
	qsocket_t local_socket = {0};
	sv.active = true; cls.demoplayback = false; cls.signon = SIGNONS; cls.netcon = &local_socket;
	visual_fixture_count = 32768;
	CL_RelinkEntities ();
	assert (cl_ecs_visual_count == 32768 && cl_maxvisedicts >= cl_numvisedicts);
	assert (cl_ecs_visual_entities[32767].origin[0] == 32767);
	assert (cl_ecs_visual_entities[32767].netstate.scale == ENTSCALE_DEFAULT);
	assert (cl_visedicts[cl_numvisedicts - 1] == &cl_ecs_visual_entities[32767]);
	entity_t *batch = NULL;
	assert (CL_ECSVisualBatch (&batch) == 0 && batch == NULL);
	visual_batch_supported = true;
	CL_RelinkEntities ();
	assert (cl_ecs_visual_count == 32768 && cl_numvisedicts < 32768);
	assert (CL_ECSVisualBatch (&batch) == 32768 && batch == cl_ecs_visual_entities);
	assert (batch[32767].origin[0] == 32767 && batch[32767].netstate.scale == ENTSCALE_DEFAULT);
	/* A marker with no box is the model as it is. One with a box is the
	 * model stretched to it, along each axis by its own amount. */
	assert (batch[1].stretch[0] == 0 && batch[1].stretch[1] == 0 && batch[1].stretch[2] == 0);
	for (int axis = 0; axis < 3; ++axis) { visual_fixture_model.mins[axis] = -1; visual_fixture_model.maxs[axis] = 1; }
	visual_fixture_size[0] = 16; visual_fixture_size[1] = 24; visual_fixture_size[2] = 64;
	++visual_fixture_revision;
	CL_RelinkEntities ();
	assert (batch[1].stretch[0] == 8 && batch[1].stretch[1] == 12 && batch[1].stretch[2] == 32 && batch[32767].stretch[2] == 32);
	assert (batch[0].stretch[0] == 0 && batch[0].stretch[1] == 0 && batch[0].stretch[2] == 0 && batch[2].stretch[2] == 0);
	float stretch[3];
	assert (R_EntityStretch (&batch[1], stretch) && stretch[0] == 8 && stretch[1] == 12 && stretch[2] == 32);
	assert (!R_EntityStretch (&batch[0], stretch) && stretch[0] == 1 && stretch[1] == 1 && stretch[2] == 1);
	/* A box the model has no size along cannot be stretched to. */
	visual_fixture_model.maxs[1] = -1;
	++visual_fixture_revision;
	CL_RelinkEntities ();
	assert (batch[1].stretch[0] == 0 && batch[1].stretch[2] == 0);
	visual_fixture_model.maxs[1] = 1;
	visual_fixture_size[0] = visual_fixture_size[1] = visual_fixture_size[2] = 0;
	++visual_fixture_revision;
	CL_RelinkEntities ();
	assert (batch[1].stretch[0] == 0);
	int copies = visual_snapshot_copies;
	CL_RelinkEntities ();
	assert (visual_snapshot_copies == copies); /* no server tick: reuse snapshot */
	visual_fixture_offset = 7; ++visual_fixture_revision;
	CL_RelinkEntities ();
	assert (visual_snapshot_copies == copies + 1 && batch[32767].origin[0] == 32774);
	visual_batch_supported = false;
	local_socket.driver = 1;
	CL_RelinkEntities ();
	assert (cl_ecs_visual_count == 0);
	local_socket.driver = 0;
	sv.active = false;
	CL_RelinkEntities ();
	assert (cl_ecs_visual_count == 0 && cl_numvisedicts < 32768);
	/* A ragdoll on this machine's own server: the client copies the entity's
	 * joints each relink, and gives them to whoever asks with the right
	 * number of joints, for a model that has as many. */
	{
		sv.active = true; cls.demoplayback = false; cls.signon = SIGNONS; cls.netcon = &local_socket; local_socket.driver = 0;
		CL_RelinkEntities ();
		assert (cl.entities[2].ragdoll_joints == 0 && !CL_RagdollPose (&cl.entities[2], 3) && !CL_RagdollPose (NULL, 3));
		ragdoll_fixture_joints = 3;
		for (int j = 0; j < 3; ++j) ragdoll_fixture[j].mat[3] = (float)(10 + j);
		CL_RelinkEntities ();
		const jointpose_t *copied = CL_RagdollPose (&cl.entities[2], 3);
		assert (cl.entities[2].ragdoll_joints == 3 && copied && copied != ragdoll_fixture && copied[0].mat[3] == 10 && copied[2].mat[3] == 12);
		assert (!CL_RagdollPose (&cl.entities[2], 4) && !CL_RagdollPose (&cl.entities[1], 3));
		/* The copy is this frame's: the server's own may change under it. */
		ragdoll_fixture[2].mat[3] = 99;
		assert (CL_RagdollPose (&cl.entities[2], 3)[2].mat[3] == 12);
		CL_RelinkEntities ();
		assert (CL_RagdollPose (&cl.entities[2], 3)[2].mat[3] == 99);
		/* Between two of the server's ticks the body is drawn between its
		 * two poses, as far along as the frame is between the ticks: half
		 * way, a joint that went from 40 to 60 is at 50. On the tick, or
		 * with the client drawing no further back than the server is, it
		 * is the last pose. */
		{
			const float netinterval = host_netinterval;
			const qboolean timedemo = cls.timedemo;
			cls.timedemo = false;
			const double time = cl.time, newest = cl.mtime[0], older = cl.mtime[1];
			for (int j = 0; j < 3; ++j)
			{
				ragdoll_fixture_before[j].mat[3] = 40;
				ragdoll_fixture[j].mat[3] = 60;
				ragdoll_fixture_before[j].mat[0] = 1;
				ragdoll_fixture[j].mat[0] = 0.5f;
			}
			host_netinterval = 1.0f / 72;
			cl.time = older + (newest - older) * 0.5;
			CL_RelinkEntities ();
			assert (fabsf (CL_RagdollPose (&cl.entities[2], 3)[1].mat[3] - 50) < 1e-3f && fabsf (CL_RagdollPose (&cl.entities[2], 3)[1].mat[0] - 0.75f) < 1e-4f);
			cl.time = older + (newest - older) * 0.25;
			CL_RelinkEntities ();
			assert (fabsf (CL_RagdollPose (&cl.entities[2], 3)[2].mat[3] - 45) < 1e-3f);
			cl.time = newest;
			CL_RelinkEntities ();
			assert (CL_RagdollPose (&cl.entities[2], 3)[0].mat[3] == 60);
			host_netinterval = 0;
			cl.time = older + (newest - older) * 0.5;
			CL_RelinkEntities ();
			assert (CL_RagdollPose (&cl.entities[2], 3)[0].mat[3] == 60);
			host_netinterval = netinterval;
			cl.time = time;
			cls.timedemo = timedemo;
			for (int j = 0; j < 3; ++j) ragdoll_fixture_before[j] = ragdoll_fixture[j];
		}
		/* Not over a network: another machine's client is sent no joints. */
		local_socket.driver = 1;
		CL_RelinkEntities ();
		assert (cl.entities[2].ragdoll_joints == 0 && !CL_RagdollPose (&cl.entities[2], 3));
		local_socket.driver = 0;
		ragdoll_fixture_joints = 0;
		CL_RelinkEntities ();
		assert (!CL_RagdollPose (&cl.entities[2], 3));
		sv.active = false;
	}
	/* With smoke that is a volume, an explosion is fire in the smoke: the picture of one the game puts there is
	 * not drawn as well. Without, it is drawn as it always was; and no other picture is ever left out. */
	{
		qmodel_t	   *model = cl.entities[2].model;
		const modtype_t type = model->type;
		char			name[sizeof (model->name)];
		memcpy (name, model->name, sizeof (name));
		int drawn[4], sharing = 0;
		const int frame = cl.entities[2].frame;
		cl.entities[2].frame = 0; /* the first of the picture's frames, as when a thing has just turned into it */
		cl.entities[2].exploded_at = 0;
		explosions = 0;
		for (int which = 0; which < 4; ++which)
		{
			model->type = mod_sprite;
			snprintf (model->name, sizeof (model->name), "%s", which < 2 ? "progs/s_explod.spr" : "progs/s_bubble.spr");
			smoke_replaces = which == 0 || which == 2;
			CL_RelinkEntities ();
			drawn[which] = 0;
			for (int i = 0; i < cl_numvisedicts; ++i)
				if (cl_visedicts[i] == &cl.entities[2]) ++drawn[which];
			/* Every entity here has the one model: as many of them are the picture as are drawn with it. */
			if (which == 1)
				for (int i = 0; i < cl_numvisedicts; ++i)
					if (cl_visedicts[i]->model == model) ++sharing;
		}
		assert (drawn[0] == 0 && drawn[1] == 1 && drawn[2] == 1 && drawn[3] == 1);
		/* A thing that turns into the picture of an explosion is one: a barrel that is shot sends nothing else to
		 * say so. There is fire where it is, once, however many frames the picture would have been drawn for and
		 * whichever of its frames it has got to; and there is none when smoke is not a volume, or for another picture. */
		assert (sharing >= 1 && explosions == sharing);
		snprintf (model->name, sizeof (model->name), "progs/s_explod.spr");
		smoke_replaces = true;
		for (int again = 0; again < 5; ++again)
		{
			cl.entities[2].frame = again;
			CL_RelinkEntities ();
		}
		assert (explosions == sharing);
		/* The next thing to blow up in its place, a second on, is another, and is where that thing is. */
		cl.entities[2].frame = 0;
		cl.entities[2].exploded_at -= 1.0;
		CL_RelinkEntities ();
		CL_RelinkEntities ();
		assert (explosions == sharing + 1 && exploded_where[0] == cl.entities[2].origin[0] && exploded_where[1] == cl.entities[2].origin[1]);
		cl.entities[2].frame = frame;
		for (int i = 0; i < cl.num_entities; ++i)
			cl.entities[i].exploded_at = 0;
		smoke_replaces = false;
		model->type = type;
		memcpy (model->name, name, sizeof (name));
		CL_RelinkEntities ();
	}
	/* A gun that is fired lets out fire and smoke once for the update its
	 * flash came in, however many frames the flash is drawn for, and again
	 * for the next update that has a flash in it. */
	{
		const int	 fires = muzzle_fires, smokes = muzzle_smokes, effects = cl.entities[2].effects, weapon = cl.stats[STAT_ACTIVEWEAPON];
		const double newest = cl.mtime[0], older = cl.mtime[1];
		cl.stats[STAT_ACTIVEWEAPON] = IT_SUPER_SHOTGUN;
		CL_RelinkEntities ();
		assert (muzzle_fires == fires && muzzle_smokes == smokes); /* no flash, no smoke */
		cl.entities[2].effects |= EF_MUZZLEFLASH;
		CL_RelinkEntities ();
		CL_RelinkEntities ();
		CL_RelinkEntities ();
		assert (muzzle_fires == fires + 1 && muzzle_smokes == smokes + 1 && muzzle_much > 0);
		cl.mtime[1] = cl.mtime[0];
		cl.mtime[0] += 0.1;
		for (int i = 0; i < cl.num_entities; ++i)
			if (cl.entities[i].msgtime == newest) cl.entities[i].msgtime = cl.mtime[0];
		CL_RelinkEntities ();
		CL_RelinkEntities ();
		assert (muzzle_fires == fires + 2 && muzzle_smokes == smokes + 2);
		/* What throws lightning lets out none, in the player's own hand. */
		if (cl.viewentity == 2)
		{
			cl.stats[STAT_ACTIVEWEAPON] = IT_LIGHTNING;
			cl.entities[2].smoked_msgtime = 0;
			CL_RelinkEntities ();
			assert (muzzle_smokes == smokes + 2);
		}
		for (int i = 0; i < cl.num_entities; ++i)
			if (cl.entities[i].msgtime == cl.mtime[0]) cl.entities[i].msgtime = newest;
		cl.mtime[0] = newest;
		cl.mtime[1] = older;
		cl.entities[2].effects = effects;
		cl.stats[STAT_ACTIVEWEAPON] = weapon;
	}
	/* Blood. Each drop there is is an entity among those to be drawn, after
	 * the rest; a place with no drop in it is not; and with no blood there
	 * is nothing more to draw than there was. */
	{
		CL_RelinkEntities ();
		const int before = cl_numvisedicts;
		blood_fixture_count = 3; /* in places 0, 2 and 4 */
		CL_RelinkEntities ();
		assert (cl_numvisedicts == before + 3 && cl_maxvisedicts >= cl_numvisedicts);
		for (int n = 0; n < 3; ++n)
			assert (cl_visedicts[before + n] == &blood_fixture_entities[n * 2]);
		blood_fixture_count = 0;
		CL_RelinkEntities ();
		assert (cl_numvisedicts == before);
	}
	/* The flashlight. Off, there is no such light. On, the relink makes a
	 * spotlight at the view entity's eye, 6 to the right and 6 below, that
	 * looks where the player looks. */
	{
		cl.viewentity = 1; cl.viewheight = 22; cl.intermission = 0;
		cl.entities[1].msg_origins[0][0] = 64; cl.entities[1].msg_origins[0][1] = 32; cl.entities[1].msg_origins[0][2] = 24;
		VectorCopy (cl.entities[1].msg_origins[0], cl.entities[1].msg_origins[1]);
		cl.viewangles[0] = cl.viewangles[1] = cl.viewangles[2] = 0;
		/* The settings as the engine registers them. */
		cl_flashlight_radius.value = 1024; cl_flashlight_cone.value = 30; cl_flashlight_intensity.value = 10;
		cl_flashlight_bob.value = 1; cl_flashlight_waver.value = 0.75f;
		const dlight_t *light = NULL;
#define FLASHLIGHT() (light = NULL); for (int n = 0; n < MAX_DLIGHTS; ++n) if (cl_dlights[n].key == CL_FLASHLIGHT_KEY && cl_dlights[n].die >= cl.time) light = &cl_dlights[n]
		CL_RelinkEntities (); FLASHLIGHT ();
		assert (!light);
		CL_Flashlight_f (); assert (cl_flashlight.value == 1);
		CL_RelinkEntities (); FLASHLIGHT ();
		const vec_t *at = cl.entities[1].origin;
		assert (light && light->cone_dir[0] == 1 && fabsf (light->cone_dir[1]) < 1e-6f && fabsf (light->cone_dir[2]) < 1e-6f);
		assert (fabsf (light->origin[0] - at[0]) < 1e-4f && fabsf (light->origin[1] - (at[1] - 6)) < 1e-4f && fabsf (light->origin[2] - (at[2] + 22 - 6)) < 1e-4f);
		assert (fabsf (light->cone_cos - cosf (DEG2RAD (30))) < 1e-6f && light->radius == 1024 && light->kex_intensity == 10 && light->die > cl.time);
		/* Placed from the drawn view it is beside that eye instead, and the
		 * beam goes further than the view does: down as the body dips (a
		 * rise of -2 is a dip) and to the side the weight shifts to. With
		 * no waver and no swing it looks exactly where the view looks. */
		vec3_t eye = {10, 20, 30}, angles = {0, 90, 0};
		cl_flashlight_waver.value = 0; cl_flashlight_bob.value = 0;
		CL_PlaceFlashlight (eye, angles, -2, 0.35f); FLASHLIGHT ();
		assert (light && fabsf (light->cone_dir[0]) < 1e-6f && fabsf (light->cone_dir[1] - 1) < 1e-6f && fabsf (light->cone_dir[2]) < 1e-6f);
		assert (fabsf (light->origin[0] - 16) < 1e-4f && fabsf (light->origin[1] - 20) < 1e-4f && fabsf (light->origin[2] - 24) < 1e-4f);
		cl_flashlight_bob.value = 1;
		CL_PlaceFlashlight (eye, angles, -2, 0.35f); FLASHLIGHT ();
		/* 1 degree down and 0.525 to the right, which from facing +y is toward +x. */
		assert (fabsf (light->cone_dir[2] + sinf (DEG2RAD (1))) < 1e-5f && fabsf (light->cone_dir[0] - cosf (DEG2RAD (1)) * sinf (DEG2RAD (0.525f))) < 1e-5f);
		assert (fabsf (light->origin[0] - 16) < 1e-4f && fabsf (light->origin[2] - 24) < 1e-4f);
		cl_flashlight_bob.value = 2;
		CL_PlaceFlashlight (eye, angles, 1, 0); FLASHLIGHT ();
		assert (fabsf (light->cone_dir[2] - sinf (DEG2RAD (1))) < 1e-5f && fabsf (light->cone_dir[0]) < 1e-5f);
		/* The waver moves the beam with time, never further than it is set
		 * to in either direction, and comes to rest nowhere. */
		cl_flashlight_bob.value = 0; cl_flashlight_waver.value = 2;
		float furthest = 0, least = 10;
		for (int n = 0; n < 4000; ++n)
		{
			cl.time = 100 + n * 0.013;
			cl_dlights[light - cl_dlights].die = cl.time + 1; /* it is this frame's still */
			CL_PlaceFlashlight (eye, angles, 0, 0);
			const float degrees = 180.0f / (float)M_PI;
			const float pitch = degrees * asinf (-light->cone_dir[2]), yaw = degrees * atan2f (light->cone_dir[0], light->cone_dir[1]);
			furthest = q_max (furthest, q_max (fabsf (pitch), fabsf (yaw)));
			least = q_min (least, q_max (fabsf (pitch), fabsf (yaw)));
			assert (fabsf (light->origin[0] - 16) < 1e-4f);
		}
		assert (furthest > 1.5f && furthest <= 2.0001f && least < 0.3f);
		cl_flashlight_waver.value = 0.75f; cl_flashlight_bob.value = 1;
		/* The light lasts no longer than a frame: this is the frame over.
		 * (The relink sets the client's time itself, from the messages.) */
#define NEXT_FRAME() for (int n = 0; n < MAX_DLIGHTS; ++n) if (cl_dlights[n].key == CL_FLASHLIGHT_KEY) cl_dlights[n].die = -1
		/* Switched off, the light is gone with the next relink, and placing it does nothing. */
		NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT (); assert (light);
		CL_Flashlight_f (); assert (cl_flashlight.value == 0);
		NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT ();
		assert (!light);
		CL_PlaceFlashlight (eye, angles, 0, 0); FLASHLIGHT ();
		assert (!light);
		/* Nor is there one during an intermission, or before the game has begun. */
		CL_Flashlight_f ();
		cl.intermission = 1; NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT (); assert (!light);
		cl.intermission = 0; cls.signon = 0; NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT (); assert (!light);
		cls.signon = SIGNONS; NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT (); assert (light);
		CL_Flashlight_f ();
		/* The beam. With no hotspot and no corona it is one cone lit evenly,
		 * as above. With them it is three lights, widest first, each
		 * lighting all within its edge: the spill at a fifth of the whole,
		 * the corona bringing it to half, the hotspot to all of it. */
		{
			cl_flashlight_part_t parts[CL_FLASHLIGHT_PARTS];
			assert (CL_FlashlightBeam (30, 0, 0, 0.2f, 0.5f, 10, parts) == 1 && parts[0].degrees == 30 && parts[0].intensity == 10 && parts[0].color[2] == 0.85f);
			assert (CL_FlashlightBeam (30, 6, 13, 0.2f, 0.5f, 10, parts) == 3);
			assert (parts[0].degrees == 30 && parts[1].degrees == 13 && parts[2].degrees == 6);
			assert (fabsf (parts[0].intensity - 2) < 1e-5f && fabsf (parts[1].intensity - 3) < 1e-5f && fabsf (parts[2].intensity - 5) < 1e-5f);
			/* the spill is cool, the corona warm, the middle near white */
			assert (parts[0].color[2] > parts[0].color[0] && parts[1].color[0] > parts[1].color[2] + 0.2f && parts[2].color[2] > 0.9f && parts[2].color[0] == 1);
			/* A hotspot alone, or a corona alone, is the bright middle of two. */
			assert (CL_FlashlightBeam (30, 6, 0, 0.2f, 0.5f, 10, parts) == 2 && parts[1].degrees == 6 && fabsf (parts[1].intensity - 8) < 1e-5f);
			assert (CL_FlashlightBeam (30, 0, 13, 0.2f, 0.5f, 10, parts) == 2 && parts[1].degrees == 13 && fabsf (parts[1].intensity - 8) < 1e-5f);
			/* One no narrower than what is round it is not there; a corona no
			 * brighter than the spill is not; and shares that are no shares
			 * are put right. */
			assert (CL_FlashlightBeam (30, 40, 50, 0.2f, 0.5f, 10, parts) == 1 && CL_FlashlightBeam (30, 13, 13, 0.2f, 0.5f, 10, parts) == 2 && parts[1].degrees == 13);
			assert (CL_FlashlightBeam (30, 6, 13, 0.6f, 0.5f, 10, parts) == 2 && parts[1].degrees == 6 && fabsf (parts[0].intensity - 6) < 1e-5f && fabsf (parts[1].intensity - 4) < 1e-5f);
			assert (CL_FlashlightBeam (30, 6, 13, -3, 9, 10, parts) == 2 && fabsf (parts[0].intensity - 0.1f) < 1e-5f && fabsf (parts[1].intensity - 9.9f) < 1e-4f && parts[1].degrees == 13);
			assert (CL_FlashlightBeam (30, NAN, NAN, 0.2f, 0.5f, 10, parts) == 1);
			float whole = 0;
			const int count = CL_FlashlightBeam (30, 6, 13, 0.35f, 0.7f, 10, parts);
			for (int n = 0; n < count; ++n) whole += parts[n].intensity;
			assert (count == 3 && fabsf (whole - 10) < 1e-4f);
		}
		/* On, with a hotspot and a corona: three lights in one place that
		 * look one way, and placing the flashlight places them all. Off,
		 * all three are gone. */
		{
			cl_flashlight_hotspot.value = 6; cl_flashlight_corona.value = 13; cl_flashlight_spill.value = 0.2f; cl_flashlight_corona_light.value = 0.5f;
			CL_Flashlight_f (); assert (cl_flashlight.value == 1);
			NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT ();
			const dlight_t *beam[CL_FLASHLIGHT_PARTS] = {NULL, NULL, NULL};
			int lit = 0;
#define BEAM() lit = 0; for (int n = 0; n < MAX_DLIGHTS; ++n) for (int part = 0; part < CL_FLASHLIGHT_PARTS; ++part) if (cl_dlights[n].key == CL_FLASHLIGHT_KEY + part && cl_dlights[n].die >= cl.time) { beam[part] = &cl_dlights[n]; ++lit; }
			BEAM ();
			assert (lit == 3 && light == beam[0] && fabsf (beam[0]->kex_intensity - 2) < 1e-5f && fabsf (beam[1]->kex_intensity - 3) < 1e-5f && fabsf (beam[2]->kex_intensity - 5) < 1e-5f);
			assert (fabsf (beam[0]->cone_cos - cosf (DEG2RAD (30))) < 1e-6f && fabsf (beam[1]->cone_cos - cosf (DEG2RAD (13))) < 1e-6f && fabsf (beam[2]->cone_cos - cosf (DEG2RAD (6))) < 1e-6f);
			for (int part = 1; part < 3; ++part)
				assert (VectorCompare (beam[part]->origin, beam[0]->origin) && VectorCompare (beam[part]->cone_dir, beam[0]->cone_dir) && beam[part]->radius == 1024);
			vec3_t elsewhere = {-40, 70, 12}, turned = {10, 200, 0};
			CL_PlaceFlashlight (elsewhere, turned, 1, 0.2f);
			BEAM ();
			assert (lit == 3 && fabsf (beam[0]->origin[2] - 12) < 8 && fabsf (beam[0]->origin[0] + 40) < 8);
			for (int part = 1; part < 3; ++part)
				assert (VectorCompare (beam[part]->origin, beam[0]->origin) && VectorCompare (beam[part]->cone_dir, beam[0]->cone_dir));
			CL_Flashlight_f ();
			NEXT_FRAME ();
			for (int n = 0; n < MAX_DLIGHTS; ++n) if (cl_dlights[n].key > CL_FLASHLIGHT_KEY && cl_dlights[n].key < CL_FLASHLIGHT_KEY + CL_FLASHLIGHT_PARTS) cl_dlights[n].die = -1;
			CL_RelinkEntities (); BEAM ();
			assert (lit == 0);
			cl_flashlight_hotspot.value = cl_flashlight_corona.value = 0;
#undef BEAM
		}
		/* The battery. One that lasts 40 seconds is half gone after 20 on,
		 * and has filled by a quarter after 2 off if it fills in 8; it is
		 * never under empty or over full; and a battery of no length never
		 * runs down. */
		assert (fabsf (CL_FlashlightDrain (1, true, 20, 40, 8) - 0.5f) < 1e-6f && fabsf (CL_FlashlightDrain (0.5f, false, 2, 40, 8) - 0.75f) < 1e-6f);
		assert (CL_FlashlightDrain (0.1f, true, 20, 40, 8) == 0 && CL_FlashlightDrain (0.9f, false, 20, 40, 8) == 1 && CL_FlashlightDrain (0.2f, false, 1, 40, 0) == 1);
		assert (CL_FlashlightDrain (0.3f, true, 100, 0, 8) == 1 && CL_FlashlightDrain (0.3f, true, 0, 40, 8) == 0.3f && CL_FlashlightDrain (0.3f, true, NAN, 40, 8) == 0.3f);
		/* It is as bright as it is set to be until a fifth is left, and
		 * then fails, never brighter than it was and never quite out. */
		assert (CL_FlashlightBrightness (1, 3) == 1 && CL_FlashlightBrightness (0.2f, 3) == 1);
		float dimmest = 1, brightest = 0;
		for (int n = 0; n < 500; ++n)
		{
			const float low = CL_FlashlightBrightness (0.02f, n * 0.013), mid = CL_FlashlightBrightness (0.15f, n * 0.013);
			assert (low > 0.05f && low < 0.4f && mid > low && mid < 1);
			dimmest = q_min (dimmest, low);
			brightest = q_max (brightest, low);
		}
		assert (brightest - dimmest > 0.1f); /* it gutters */
		/* On, with a battery of 2 seconds: the relink runs it down by the
		 * client's clock, the light dims, and it goes out when it is flat.
		 * Flat, it will not come on; it fills while it is off. */
		cl_flashlight_battery.value = 2; cl_flashlight_recharge.value = 4;
		cl_flashlight_charge = 1;
		cl.mtime[0] = 20; cl.mtime[1] = 19.9;
		NEXT_FRAME (); CL_RelinkEntities ();
		CL_Flashlight_f (); assert (cl_flashlight.value == 1);
		cl.mtime[0] = 20.1; cl.mtime[1] = 20; NEXT_FRAME (); CL_RelinkEntities (); FLASHLIGHT ();
		const double first = cl.time;
		assert (light && light->kex_intensity == 10 && cl_flashlight_charge <= 1);
		for (int n = 1; n <= 18; ++n)
		{
			cl.mtime[1] = cl.mtime[0]; cl.mtime[0] += 0.1;
			NEXT_FRAME (); CL_RelinkEntities ();
		}
		FLASHLIGHT ();
		assert (cl.time > first + 1.5 && cl.time < first + 1.95);
		assert (light && light->kex_intensity < 9 && light->kex_intensity > 1 && cl_flashlight_charge > 0 && cl_flashlight_charge < 0.2f && cl_flashlight.value == 1);
		for (int n = 0; n < 4; ++n)
		{
			cl.mtime[1] = cl.mtime[0]; cl.mtime[0] += 0.1;
			NEXT_FRAME (); CL_RelinkEntities ();
		}
		FLASHLIGHT ();
		assert (!light && cl_flashlight.value == 0 && cl_flashlight_charge < CL_FLASHLIGHT_LEAST);
		CL_Flashlight_f (); assert (cl_flashlight.value == 0);
		for (int n = 0; n < 10; ++n)
		{
			cl.mtime[1] = cl.mtime[0]; cl.mtime[0] += 0.1;
			NEXT_FRAME (); CL_RelinkEntities ();
		}
		assert (cl_flashlight_charge > 0.2f && cl_flashlight_charge < 0.35f && CL_FlashlightCharge () == cl_flashlight_charge);
		CL_Flashlight_f (); assert (cl_flashlight.value == 1);
		CL_Flashlight_f ();
		cl_flashlight_battery.value = 0; cl_flashlight_charge = 1;
#undef NEXT_FRAME
#undef FLASHLIGHT
	}
	CL_FreeECSVisuals ();
	ECS_DestroyWorld (cl_network_world);
	free (cl.entities);
	free (cl_visedicts);
	free (cl_visedicts_alpha);
	puts ("PASS: client ECS relink loss, attachment, effects, alpha, rewind");
	return 0;
}
