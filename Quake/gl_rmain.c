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
// r_main.c

#include "quakedef.h"
#include "sv_mannequin.h"
#include "sv_humanoid.h"
#include "r_ssao.h"
#include "r_godrays.h"
#include "r_kru.h"
#include "radiance_receiver_capture.h"
#include "radiance_receiver_model.h"
#include "radiance_receiver_frame.h"
#include "radiance_receiver_stage.h"
#include "radiance_receiver_live.h"
#include "radiance_receiver_experimental.h"
#include "radiance_matrix.h"
#include "tasks.h"
#include "atomics.h"
#include "radiance_runtime.h"

int r_visframecount; // bumped when going to a new PVS
int r_framecount;	 // used for dlight push checking

mplane_t frustum[4];

qboolean render_warp;

// johnfitz -- rendering statistics
atomic_uint32_t rs_brushpolys, rs_aliaspolys, rs_skypolys, rs_particles, rs_fogpolys;
atomic_uint32_t rs_dynamiclightmaps, rs_brushpasses, rs_aliaspasses;
uint32_t		rs_cputime_us, rs_gputime_us;
uint32_t		rs_gpuwaittime_us, rs_gpuwaitaccum_us;
double			rs_frame_starttime;
char			rs_display_lines[3][40];
int				rs_display_numlines;

//
// view origin
//
vec3_t vup;
vec3_t vpn;
vec3_t vright;
vec3_t r_origin;

float r_fovx, r_fovy; // johnfitz -- rendering fov may be different becuase of r_waterwarp

//
// screen size info
//
refdef_t r_refdef;

mleaf_t *r_viewleaf, *r_oldviewleaf;

int d_lightstylevalue[MAX_LIGHTSTYLES]; // 8.8 fraction of base light value

cvar_t r_drawentities = {"r_drawentities", "1", CVAR_NONE};
cvar_t r_drawviewmodel = {"r_drawviewmodel", "1", CVAR_NONE};
cvar_t scr_speeds = {"scr_speeds", "0", CVAR_NONE};
cvar_t r_pos = {"r_pos", "0", CVAR_NONE};
cvar_t r_fullbright = {"r_fullbright", "0", CVAR_NONE};
cvar_t r_lightmap = {"r_lightmap", "0", CVAR_NONE};
/* Debug: take a screenshot after this many rendered frames, once. 0 is off. */
cvar_t r_screenshot_after = {"r_screenshot_after", "0", CVAR_NONE};
cvar_t r_wateralpha = {"r_wateralpha", "1", CVAR_ARCHIVE_GAME};
cvar_t r_oit = {"r_oit", "1", CVAR_ARCHIVE};
cvar_t r_dynamic = {"r_dynamic", "1", CVAR_ARCHIVE};
cvar_t r_novis = {"r_novis", "0", CVAR_ARCHIVE};
#if defined(USE_SIMD)
cvar_t r_simd = {"r_simd", "1", CVAR_ARCHIVE};
#endif
cvar_t r_alphasort = {"r_alphasort", "1", CVAR_ARCHIVE};

cvar_t gl_finish = {"gl_finish", "0", CVAR_NONE};
cvar_t gl_polyblend = {"gl_polyblend", "1", CVAR_NONE};
cvar_t gl_nocolors = {"gl_nocolors", "0", CVAR_NONE};

// johnfitz -- new cvars
cvar_t r_clearcolor = {"r_clearcolor", "2", CVAR_ARCHIVE};
cvar_t r_fastclear = {"r_fastclear", "1", CVAR_ARCHIVE};
cvar_t r_flatlightstyles = {"r_flatlightstyles", "0", CVAR_NONE};
cvar_t r_lerplightstyles = {"r_lerplightstyles", "1", CVAR_ARCHIVE_GAME}; // 0=off; 1=skip abrupt transitions; 2=always lerp
cvar_t gl_fullbrights = {"gl_fullbrights", "1", CVAR_ARCHIVE_GAME};
cvar_t gl_farclip = {"gl_farclip", "16384", CVAR_ARCHIVE};
cvar_t r_oldskyleaf = {"r_oldskyleaf", "0", CVAR_NONE};
cvar_t r_drawworld = {"r_drawworld", "1", CVAR_NONE};
cvar_t r_showtris = {"r_showtris", "0", CVAR_NONE};
cvar_t r_showskel = {"r_showskel", "0", CVAR_NONE};
cvar_t r_showbboxes = {"r_showbboxes", "0", CVAR_NONE};
cvar_t r_showbboxes_think = {"r_showbboxes_think", "0", CVAR_NONE};	  // 0=show all; 1=thinkers only; -1=non-thinkers only
cvar_t r_showbboxes_health = {"r_showbboxes_health", "0", CVAR_NONE}; // 0=show all; 1=healthy only; -1=non-healthy only
cvar_t r_showbboxes_links = {"r_showbboxes_links", "3", CVAR_NONE};	  // 0=off; 1=outgoing only; 2=incoming only; 3=incoming+outgoing
cvar_t r_showbboxes_targets = {"r_showbboxes_targets", "1", CVAR_NONE};
cvar_t r_showfields = {"r_showfields", "0", CVAR_NONE};
cvar_t r_showfields_align = {"r_showfields_align", "1", CVAR_ARCHIVE}; // 0=entity pos; 1=bottom-right
cvar_t r_lerpmodels = {"r_lerpmodels", "1", CVAR_ARCHIVE_GAME};
cvar_t r_lerpmove = {"r_lerpmove", "1", CVAR_ARCHIVE_GAME};
cvar_t r_lerpturn = {"r_lerpturn", "1", CVAR_ARCHIVE_GAME};
cvar_t r_nolerp_list = {
	"r_nolerp_list",
	"progs/flame.mdl,progs/flame2.mdl,progs/braztall.mdl,progs/brazshrt.mdl,progs/longtrch.mdl,progs/flame_pyre.mdl,progs/v_saw.mdl,progs/"
	"v_xfist.mdl,progs/h2stuff/newfire.mdl",
	CVAR_NONE};

extern cvar_t r_vfog;
// johnfitz

cvar_t gl_zfix = {"gl_zfix", "1", CVAR_ARCHIVE}; // QuakeSpasm z-fighting fix

cvar_t r_lavaalpha = {"r_lavaalpha", "0", CVAR_NONE};
cvar_t r_telealpha = {"r_telealpha", "0", CVAR_NONE};
cvar_t r_slimealpha = {"r_slimealpha", "0", CVAR_NONE};

float map_wateralpha, map_lavaalpha, map_telealpha, map_slimealpha;
float map_fallbackalpha;

qboolean r_drawworld_cheatsafe, r_fullbright_cheatsafe, r_lightmap_cheatsafe; // johnfitz

cvar_t r_gpulightmapupdate = {"r_gpulightmapupdate", "1", CVAR_NONE};
cvar_t r_rtshadows = {"r_rtshadows", "2", CVAR_ARCHIVE};

cvar_t r_tasks = {"r_tasks", "1", CVAR_NONE};

cvar_t			r_indirect = {"r_indirect", "0", CVAR_NONE};
extern qboolean indirect_ready;

extern SDL_Mutex *draw_qcvm_mutex;

static atomic_uint32_t next_visedict;

/*
=================
R_CullBox -- johnfitz -- replaced with new function from lordhavoc

Returns true if the box is completely outside the frustum
=================
*/
qboolean R_CullBox (vec3_t emins, vec3_t emaxs)
{
	int		  i;
	mplane_t *p;
	byte	  signbits;
	float	  vec[3];
	for (i = 0; i < 4; i++)
	{
		p = frustum + i;
		signbits = p->signbits;
		vec[0] = ((signbits & 1) ? emins : emaxs)[0];
		vec[1] = ((signbits & 2) ? emins : emaxs)[1];
		vec[2] = ((signbits & 4) ? emins : emaxs)[2];
		if (p->normal[0] * vec[0] + p->normal[1] * vec[1] + p->normal[2] * vec[2] < p->dist)
			return true;
	}
	return false;
}
/*
===============
R_CullModelForEntity -- johnfitz -- uses correct bounds based on rotation
===============
*/
qboolean R_CullModelForEntity (entity_t *e)
{
	if (e->compiled_bounds_valid) return R_CullBox (e->compiled_mins, e->compiled_maxs);
	vec3_t mins, maxs;
	vec_t  scalefactor, *minbounds, *maxbounds;

	if (e->angles[0] || e->angles[2]) // pitch or roll
	{
		minbounds = e->model->rmins;
		maxbounds = e->model->rmaxs;
	}
	else if (e->angles[1]) // yaw
	{
		minbounds = e->model->ymins;
		maxbounds = e->model->ymaxs;
	}
	else // no rotation
	{
		minbounds = e->model->mins;
		maxbounds = e->model->maxs;
	}

	scalefactor = R_EntityModelScale (e);
	float stretch[3];
	if (R_EntityStretch (e, stretch))
	{
		for (int axis = 0; axis < 3; ++axis)
		{
			mins[axis] = e->origin[axis] + scalefactor * stretch[axis] * minbounds[axis];
			maxs[axis] = e->origin[axis] + scalefactor * stretch[axis] * maxbounds[axis];
		}
	}
	else if (scalefactor != 1.0f)
	{
		VectorMA (e->origin, scalefactor, minbounds, mins);
		VectorMA (e->origin, scalefactor, maxbounds, maxs);
	}
	else
	{
		VectorAdd (e->origin, minbounds, mins);
		VectorAdd (e->origin, maxbounds, maxs);
	}

	return R_CullBox (mins, maxs);
}

/*
===============
R_RotateForEntity -- johnfitz -- modified to take origin and angles instead of pointer to entity
===============
*/
void R_RotateForEntityScale (float matrix[16], vec3_t origin, vec3_t angles, float scalefactor)
{
	float translation_matrix[16];
	TranslationMatrix (translation_matrix, origin[0], origin[1], origin[2]);
	MatrixMultiply (matrix, translation_matrix);

	float rotation_matrix[16];
	RotationMatrix (rotation_matrix, DEG2RAD (angles[1]), 0, 0, 1);
	MatrixMultiply (matrix, rotation_matrix);
	RotationMatrix (rotation_matrix, DEG2RAD (-angles[0]), 0, 1, 0);
	MatrixMultiply (matrix, rotation_matrix);
	RotationMatrix (rotation_matrix, DEG2RAD (angles[2]), 1, 0, 0);
	MatrixMultiply (matrix, rotation_matrix);

	if (scalefactor != 1.0f)
	{
		float mscale_matrix[16];
		ScaleMatrix (mscale_matrix, scalefactor, scalefactor, scalefactor);
		MatrixMultiply (matrix, mscale_matrix);
	}
}

void R_RotateForEntity (float matrix[16], vec3_t origin, vec3_t angles, unsigned char scale)
{
	R_RotateForEntityScale (matrix, origin, angles, ENTSCALE_DECODE (scale));
}

//==============================================================================
//
// SETUP FRAME
//
//==============================================================================

int SignbitsForPlane (mplane_t *out)
{
	int bits, j;

	// for fast box on planeside test

	bits = 0;
	for (j = 0; j < 3; j++)
	{
		if (out->normal[j] < 0)
			bits |= 1 << j;
	}
	return bits;
}

/*
===============
TurnVector -- johnfitz

turn forward towards side on the plane defined by forward and side
if angle = 90, the result will be equal to side
assumes side and forward are perpendicular, and normalized
to turn away from side, use a negative angle
===============
*/
#define DEG2RAD(a) ((a) * M_PI_DIV_180)
static void TurnVector (vec3_t out, const vec3_t forward, const vec3_t side, float angle)
{
	float scale_forward, scale_side;

	scale_forward = cos (DEG2RAD (angle));
	scale_side = sin (DEG2RAD (angle));

	out[0] = scale_forward * forward[0] + scale_side * side[0];
	out[1] = scale_forward * forward[1] + scale_side * side[1];
	out[2] = scale_forward * forward[2] + scale_side * side[2];
}

/*
===============
R_SetFrustum -- johnfitz -- rewritten
===============
*/
void R_SetFrustum (float fovx, float fovy)
{
	int i;

	TurnVector (frustum[0].normal, vpn, vright, fovx / 2 - 90); // right plane
	TurnVector (frustum[1].normal, vpn, vright, 90 - fovx / 2); // left plane
	TurnVector (frustum[2].normal, vpn, vup, 90 - fovy / 2);	// bottom plane
	TurnVector (frustum[3].normal, vpn, vup, fovy / 2 - 90);	// top plane

	for (i = 0; i < 4; i++)
	{
		frustum[i].type = PLANE_ANYZ;
		frustum[i].dist = DotProduct (r_origin, frustum[i].normal); // FIXME: shouldn't this always be zero?
		frustum[i].signbits = SignbitsForPlane (&frustum[i]);
	}
}

/*
=============
GL_FrustumMatrix
=============
*/
#define NEARCLIP 4
static void GL_FrustumMatrix (float matrix[16], float fovx, float fovy)
{
	const float w = 1.0f / tanf (fovx * 0.5f);
	const float h = 1.0f / tanf (fovy * 0.5f);

	// reduce near clip distance at high FOV's to avoid seeing through walls
	const float d = 12.f * q_min (w, h);
	const float n = CLAMP (0.5f, d, NEARCLIP);

	memset (matrix, 0, 16 * sizeof (float));

	// First column
	matrix[0 * 4 + 0] = w;

	// Second column
	matrix[1 * 4 + 1] = -h;

	// Third column
	matrix[2 * 4 + 2] = 0.0f;
	matrix[2 * 4 + 3] = -1.0f;

	// Fourth column
	matrix[3 * 4 + 2] = n;
}

/*
=============
R_SetupMatrices
=============
*/
static void R_SetupMatrices ()
{
	// Projection matrix
	GL_FrustumMatrix (vulkan_globals.projection_matrix, DEG2RAD (r_fovx), DEG2RAD (r_fovy));

	// View matrix
	float rotation_matrix[16];
	RotationMatrix (vulkan_globals.view_matrix, -M_PI / 2.0f, 1.0f, 0.0f, 0.0f);
	RotationMatrix (rotation_matrix, M_PI / 2.0f, 0.0f, 0.0f, 1.0f);
	MatrixMultiply (vulkan_globals.view_matrix, rotation_matrix);
	RotationMatrix (rotation_matrix, DEG2RAD (-r_refdef.viewangles[2]), 1.0f, 0.0f, 0.0f);
	MatrixMultiply (vulkan_globals.view_matrix, rotation_matrix);
	RotationMatrix (rotation_matrix, DEG2RAD (-r_refdef.viewangles[0]), 0.0f, 1.0f, 0.0f);
	MatrixMultiply (vulkan_globals.view_matrix, rotation_matrix);
	RotationMatrix (rotation_matrix, DEG2RAD (-r_refdef.viewangles[1]), 0.0f, 0.0f, 1.0f);
	MatrixMultiply (vulkan_globals.view_matrix, rotation_matrix);

	float translation_matrix[16];
	TranslationMatrix (translation_matrix, -r_refdef.vieworg[0], -r_refdef.vieworg[1], -r_refdef.vieworg[2]);
	MatrixMultiply (vulkan_globals.view_matrix, translation_matrix);

	// View projection matrix
	memcpy (vulkan_globals.view_projection_matrix, vulkan_globals.projection_matrix, 16 * sizeof (float));
	MatrixMultiply (vulkan_globals.view_projection_matrix, vulkan_globals.view_matrix);
}

/*
=============
R_SetupContext
=============
*/
vrect_t r_scene_vrect;

typedef struct
{
	qmodel_t *world;
	uint32_t serial;
	vec3_t origin;
	vec3_t forward;
	float unjittered[16];
	kru_camera_t frame;
	bool indirect;
} kru_camera_sample_t;

/* View setup can overlap recording the previous frame. That frame's end
 * task completes before draw_done can advance the counter a second time. */
static kru_camera_sample_t kru_cameras[DOUBLE_BUFFERED];

#define KRU_OBJECT_LIMIT 4096u
#define KRU_OBJECT_HASH_SIZE (2u * KRU_OBJECT_LIMIT)

typedef struct
{
	const entity_t *entity;
	const void *geometry;
	const qmodel_t *model;
	uint32_t generation;
	int pose[2];
	float blend;
	float model_to_world[16];
	float current_to_previous[16];
	bool motion_valid;
} kru_object_state_t;

typedef struct
{
	SDL_SpinLock lock;
	uint32_t object_count;
	uint32_t hash[KRU_OBJECT_HASH_SIZE];
	kru_object_state_t objects[KRU_OBJECT_LIMIT];
	uint32_t draw_count;
	struct { uint32_t object, token; } draws[R_KRU_MAX_OBJECT_MOTIONS];
} kru_object_frame_t;

static kru_object_frame_t kru_objects[DOUBLE_BUFFERED];

#if !defined(USE_SDL3)
#define SDL_LockSpinlock SDL_AtomicLock
#define SDL_UnlockSpinlock SDL_AtomicUnlock
#endif

const kru_camera_t *R_KRU_GetCamera (uint32_t frame)
{
	const kru_camera_sample_t *camera = &kru_cameras[frame % DOUBLE_BUFFERED];
	return camera->world && camera->serial == frame ? &camera->frame : NULL;
}

/* Call when render tasks have drained, for example on resource teardown. */
void R_KRU_InvalidateCamera (void)
{
	memset (kru_cameras, 0, sizeof (kru_cameras));
}

static uint32_t R_KRU_ObjectBucket (const kru_object_frame_t *frame, const entity_t *entity, const void *geometry)
{
	uint32_t hash = (uint32_t)(((uintptr_t)entity >> 3) ^ ((uintptr_t)geometry >> 4));
	hash = (hash ^ (hash >> 16)) * 0x7feb352du;
	uint32_t bucket = (hash ^ (hash >> 15)) & (KRU_OBJECT_HASH_SIZE - 1u);
	while (frame->hash[bucket])
	{
		const kru_object_state_t *object = &frame->objects[frame->hash[bucket] - 1u];
		if (object->entity == entity && object->geometry == geometry) break;
		bucket = (bucket + 1u) & (KRU_OBJECT_HASH_SIZE - 1u);
	}
	return bucket;
}

uint32_t R_KRU_TrackObject (const entity_t *entity, const void *geometry, const float transform[16], int pose_a, int pose_b, float blend)
{
	const uint32_t serial = (uint32_t)r_framecount;
	const kru_camera_t *camera = R_KRU_GetCamera (serial);
	if (!camera) return 0;
	if (pose_a == pose_b) blend = 0;

	kru_object_frame_t *frame = &kru_objects[serial % DOUBLE_BUFFERED];
	SDL_LockSpinlock (&frame->lock);
	const uint32_t bucket = R_KRU_ObjectBucket (frame, entity, geometry);
	uint32_t index = frame->hash[bucket];
	if (!index && frame->object_count < KRU_OBJECT_LIMIT)
	{
		index = ++frame->object_count;
		frame->hash[bucket] = index;
		kru_object_state_t *state = &frame->objects[index - 1u];
		state->entity = entity;
		state->geometry = geometry;
		state->model = entity->model;
		state->generation = entity->render_generation;
		state->pose[0] = pose_a;
		state->pose[1] = pose_b;
		state->blend = blend;
		state->motion_valid = false;
		memcpy (state->model_to_world, transform, sizeof (state->model_to_world));
		if (camera->previous_valid)
		{
			const kru_object_frame_t *previous = &kru_objects[(serial - 1u) % DOUBLE_BUFFERED];
			const uint32_t old_index = previous->hash[R_KRU_ObjectBucket (previous, entity, geometry)];
			if (old_index)
			{
				const kru_object_state_t *old = &previous->objects[old_index - 1u];
				float world_to_model[16], inverse_view_projection[16];
				if (state->generation == old->generation && state->model == old->model && pose_a == old->pose[0] && pose_b == old->pose[1] &&
					blend == old->blend && Radiance_InvertMatrix (transform, world_to_model))
				{
					float previous_model[16];
					memcpy (previous_model, old->model_to_world, sizeof (previous_model));
					memcpy (inverse_view_projection, camera->inverse_view_projection, sizeof (inverse_view_projection));
					memcpy (state->current_to_previous, camera->previous_view_projection, sizeof (state->current_to_previous));
					MatrixMultiply (state->current_to_previous, previous_model);
					MatrixMultiply (state->current_to_previous, world_to_model);
					MatrixMultiply (state->current_to_previous, inverse_view_projection);
					state->motion_valid = true;
				}
			}
		}
	}
	SDL_UnlockSpinlock (&frame->lock);
	return index;
}

void R_KRU_RecordObjectDraw (uint32_t object, uint32_t token)
{
	if (!object) return;
	kru_object_frame_t *frame = &kru_objects[(uint32_t)r_framecount % DOUBLE_BUFFERED];
	SDL_LockSpinlock (&frame->lock);
	if (frame->objects[object - 1u].motion_valid && frame->draw_count < R_KRU_MAX_OBJECT_MOTIONS)
	{
		frame->draws[frame->draw_count].object = object;
		frame->draws[frame->draw_count++].token = token;
	}
	SDL_UnlockSpinlock (&frame->lock);
}

static float R_KRU_Halton (uint32_t index, uint32_t base)
{
	float value = 0.0f, scale = 1.0f;
	for (; index; index /= base)
	{
		scale /= (float)base;
		value += scale * (float)(index % base);
	}
	return value;
}

static void R_KRU_SetupCamera (void)
{
	const uint32_t serial = (uint32_t)r_framecount;
	kru_camera_sample_t *camera = &kru_cameras[serial % DOUBLE_BUFFERED];
	camera->world = NULL;
	if (!R_KRU_Active () || render_warp || r_scene_vrect.width <= 0 || r_scene_vrect.height <= 0)
		return;

	const kru_camera_sample_t *previous = &kru_cameras[(serial - 1u) % DOUBLE_BUFFERED];
	const int32_t viewport[4] = {r_scene_vrect.x, r_scene_vrect.y, r_scene_vrect.width, r_scene_vrect.height};
	vec3_t travel;
	VectorSubtract (r_refdef.vieworg, previous->origin, travel);
	const bool continuous = serial > 0 && previous->serial == serial - 1u && previous->world == cl.worldmodel &&
		!memcmp (previous->frame.viewport, viewport, sizeof (viewport)) && DotProduct (travel, travel) <= 128.0f * 128.0f &&
		DotProduct (previous->forward, vpn) > 0.5f;

	const uint32_t phase = serial % 16u + 1u;
	const float jitter[2] = {R_KRU_Halton (phase, 2) - 0.5f, R_KRU_Halton (phase, 3) - 0.5f};
	const float clip_x = 2.0f * jitter[0] / viewport[2], clip_y = 2.0f * jitter[1] / viewport[3];
	float view_projection[16];
	memcpy (view_projection, vulkan_globals.view_projection_matrix, sizeof (view_projection));
	for (int column = 0; column < 16; column += 4)
	{
		view_projection[column] += clip_x * view_projection[column + 3];
		view_projection[column + 1] += clip_y * view_projection[column + 3];
	}
	if (!Radiance_InvertMatrix (view_projection, camera->frame.inverse_view_projection))
		return;

	camera->world = cl.worldmodel;
	camera->serial = serial;
	camera->indirect = indirect;
	memcpy (camera->frame.viewport, viewport, sizeof (viewport));
	VectorCopy (r_refdef.vieworg, camera->origin);
	VectorCopy (vpn, camera->forward);
	memcpy (camera->unjittered, vulkan_globals.view_projection_matrix, sizeof (camera->unjittered));
	memcpy (camera->frame.previous_view_projection, continuous ? previous->unjittered : camera->unjittered, sizeof (camera->unjittered));
	memcpy (camera->frame.jitter, jitter, sizeof (jitter));
	camera->frame.near_plane = vulkan_globals.projection_matrix[14];
	camera->frame.previous_valid = continuous;
	camera->frame.stationary = continuous && !memcmp (camera->unjittered, previous->unjittered, sizeof (camera->unjittered));
	/* No drawing task uses this slot until the camera setup is complete. */
	kru_object_frame_t *objects = &kru_objects[serial % DOUBLE_BUFFERED];
	memset (objects->hash, 0, sizeof (objects->hash));
	objects->object_count = 0;
	objects->draw_count = 0;

	/* The reverse-Z projection has clip.w=-view.z. Changing these entries
	 * adds the same pixel offset used above for the combined transform. */
	vulkan_globals.projection_matrix[8] -= clip_x;
	vulkan_globals.projection_matrix[9] -= clip_y;
	memcpy (vulkan_globals.view_projection_matrix, view_projection, sizeof (view_projection));
}

static void R_SceneViewport (cb_context_t *cbx, float min_depth)
{
	const VkViewport viewport = {r_scene_vrect.x, r_scene_vrect.y, r_scene_vrect.width, r_scene_vrect.height, min_depth, 1.0f};
	vkCmdSetViewport (cbx->cb, 0, 1, &viewport);
}

static void R_SetupContext (cb_context_t *cbx)
{
	cbx->receiver_world_capture = NULL;
	cbx->receiver_brush_capture = NULL;
	cbx->receiver_brush_context = NULL;
	cbx->receiver_mvp = NULL;
	cbx->receiver_instance_base = 0;
	cbx->kru_object = 0;
	R_SceneViewport (cbx, 0.0f);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), vulkan_globals.view_projection_matrix);
}

static void R_PrepareDebugEntityInfo (void);

/*
===============
R_SetupViewBeforeMark
===============
*/
static void R_SetupViewBeforeMark (void *unused)
{
	// Map both edges so the scene viewport and AO use exactly the same pixels.
	const int view_y = vid.height - glheight + r_refdef.vrect.y;
	r_scene_vrect.x = r_refdef.vrect.x * vid.render_width / vid.width;
	r_scene_vrect.y = view_y * vid.render_height / vid.height;
	r_scene_vrect.width = (r_refdef.vrect.x + r_refdef.vrect.width) * vid.render_width / vid.width - r_scene_vrect.x;
	r_scene_vrect.height = (view_y + r_refdef.vrect.height) * vid.render_height / vid.height - r_scene_vrect.y;

	// must happen here: in indirect mode draw_world only depends on this task, latching
	// bmodel_instances_index any later would race the read in R_DrawIndirectBrushes
	if (indirect)
		R_ClearBModelInstanceClaims ();

	// Need to do those early because we now update dynamic light maps during R_MarkSurfaces
	if (!r_gpulightmapupdate.value)
		R_PushDlights ();
	R_AnimateLight ();

	// build the transformation matrix for the given view angles
	VectorCopy (r_refdef.vieworg, r_origin);
	AngleVectors (r_refdef.viewangles, vpn, vright, vup);

	// current viewleaf
	r_oldviewleaf = r_viewleaf;
	r_viewleaf = Mod_PointInLeaf (r_origin, cl.worldmodel);

	V_SetContentsColor (r_viewleaf->contents);
	V_CalcBlend ();

	// johnfitz -- calculate r_fovx and r_fovy here
	r_fovx = r_refdef.fov_x;
	r_fovy = r_refdef.fov_y;
	render_warp = false;

	if (r_waterwarp.value)
	{
		int		 contents = r_viewleaf->contents;
		qboolean forced = M_ForcedUnderwater ();
		double	 warp_time = forced ? realtime : cl.time;
		if (contents == CONTENTS_WATER || contents == CONTENTS_SLIME || contents == CONTENTS_LAVA || cl.forceunderwater || forced)
		{
			if (r_waterwarp.value == 1)
				render_warp = true;
			else
			{
				// variance is a percentage of width, where width = 2 * tan(fov / 2) otherwise the effect is too dramatic at high FOV and too subtle at low FOV.
				// what a mess!
				r_fovx = atan (tan (DEG2RAD (r_refdef.fov_x) / 2) * (0.97 + sin (warp_time * 1.5) * 0.03)) * 2 / M_PI_DIV_180;
				r_fovy = atan (tan (DEG2RAD (r_refdef.fov_y) / 2) * (1.03 - sin (warp_time * 1.5) * 0.03)) * 2 / M_PI_DIV_180;
			}
		}
	}
	// johnfitz

	R_SetFrustum (r_fovx, r_fovy); // johnfitz -- use r_fov* vars
	R_SetupMatrices ();
	R_KRU_SetupCamera ();
	R_PrepareDebugEntityInfo ();

	// johnfitz -- cheat-protect some draw modes
	r_fullbright_cheatsafe = false;
	r_lightmap_cheatsafe = false;
	r_drawworld_cheatsafe = true;
	if (cl.maxclients == 1)
	{
		if (!r_drawworld.value)
			r_drawworld_cheatsafe = false;
		if (r_lightmap.value)
			r_lightmap_cheatsafe = true;
		else if (r_fullbright.value)
			r_fullbright_cheatsafe = true;
	}
	if (!cl.worldmodel->lightdata)
	{
		r_fullbright_cheatsafe = true;
		r_lightmap_cheatsafe = false;
	}
	// johnfitz
}

//==============================================================================
//
// RENDER VIEW
//
//==============================================================================

/*
=============
R_IsEntityTransparent
=============
*/
static qboolean R_IsEntityTransparent (entity_t *e, qboolean *opaque_with_transparent_water)
{
	qboolean transparent = ENTALPHA_DECODE (e->alpha) != 1;
	*opaque_with_transparent_water =
		(!transparent && e->model->type == mod_brush && e->model->used_specials & SURF_DRAWTURB && e->alpha == ENTALPHA_DEFAULT &&
		 ((e->model->used_specials & SURF_DRAWLAVA && GL_WaterAlphaForTextureType (TEXTYPE_LAVA) != 1) ||
		  (e->model->used_specials & SURF_DRAWTELE && GL_WaterAlphaForTextureType (TEXTYPE_TELE) != 1) ||
		  (e->model->used_specials & SURF_DRAWSLIME && GL_WaterAlphaForTextureType (TEXTYPE_SLIME) != 1) ||
		  (e->model->used_specials & SURF_DRAWWATER && GL_WaterAlphaForTextureType (TEXTYPE_WATER) != 1)));
	return transparent;
}

/*
=============
R_DrawEntitiesOnList

alphapass 0 for opaque, 1 for transparent overwater, 2 for transpatent underwater
=============
*/
void R_DrawEntitiesOnList (cb_context_t *cbx, int alphapass, int chain, qboolean use_tasks) // johnfitz -- added parameter
{
	int i = -1;

	if (!r_drawentities.value)
		return;

	int brushpolys = 0;
	int brushpasses = 0;
	int aliaspolys = 0;
	int aliaspasses = 0;

	const int		 total = !alphapass ? cl_numvisedicts : alphapass == 1 ? cl_numvisedicts_alpha_overwater : cl_numvisedicts_alpha_underwater;
	entity_t **const list = !alphapass ? cl_visedicts : alphapass == 1 ? cl_visedicts_alpha : cl_visedicts_alpha + cl_numvisedicts_alpha_overwater;

	R_BeginDebugUtilsLabel (cbx, alphapass ? "Entities Alpha Pass" : "Entities");
	// johnfitz -- sprites are not a special case
	while (true)
	{
		if (use_tasks)
			i = Atomic_IncrementUInt32 (&next_visedict);
		else
			i += 1;

		if (i >= total)
			break;

		entity_t *currententity = list[i];

		qboolean opaque_with_transparent_water;
		qboolean transparent = R_IsEntityTransparent (currententity, &opaque_with_transparent_water);

		// johnfitz -- if alphapass is true, draw only alpha entites this time
		// if alphapass is false, draw only nonalpha entities this time
		if (transparent != !!alphapass && !opaque_with_transparent_water)
			continue;

		// johnfitz -- chasecam
		if (currententity == &cl.entities[cl.viewentity])
			currententity->angles[0] *= 0.3;
		// johnfitz

		// spike -- this would be more efficient elsewhere, but its more correct here.
		if (currententity->eflags & EFLAGS_EXTERIORMODEL)
			continue;

		switch (currententity->model->type)
		{
		case mod_alias:
			R_DrawAliasModel (cbx, currententity, &aliaspolys);
			++aliaspasses;
			break;
		case mod_brush:
			R_DrawBrushModel (
				cbx, currententity, chain, &brushpolys, alphapass && R_UseAlphaSort (), !alphapass && opaque_with_transparent_water,
				alphapass && opaque_with_transparent_water);
			++brushpasses;
			break;
		case mod_sprite:
			R_DrawSpriteModel (cbx, currententity);
			break;
		}
	}
	R_EndDebugUtilsLabel (cbx);

	Atomic_AddUInt32 (&rs_brushpolys, brushpolys);
	Atomic_AddUInt32 (&rs_brushpasses, brushpasses);
	Atomic_AddUInt32 (&rs_aliaspolys, aliaspolys);
	Atomic_AddUInt32 (&rs_aliaspasses, aliaspasses);
}

/*
=============
R_DrawViewModel -- johnfitz -- gutted
=============
*/
void R_DrawViewModel (cb_context_t *cbx)
{
	if (!r_drawviewmodel.value || !r_drawentities.value || chase_active.value || scr_viewsize.value >= 130)
		return;

	if (cl.items & IT_INVISIBILITY || cl.stats[STAT_HEALTH] <= 0)
		return;

	entity_t *currententity = &cl.viewent;
	if (!currententity->model)
		return;

	// johnfitz -- this fixes a crash
	if (currententity->model->type != mod_alias)
		return;
	// johnfitz

	R_BeginDebugUtilsLabel (cbx, "View Model");

	// hack the depth range to prevent view model from poking into walls
	R_SceneViewport (cbx, 0.7f);

	int aliaspolys = 0;
	R_DrawAliasModel (cbx, currententity, &aliaspolys);
	Atomic_AddUInt32 (&rs_aliaspolys, aliaspolys);
	Atomic_IncrementUInt32 (&rs_aliaspasses);

	R_SceneViewport (cbx, 0.0f);

	R_EndDebugUtilsLabel (cbx);
}

/*
================
R_FillDebugVertex
================
*/
static void R_FillDebugVertex (basicvertex_t *vertex, const vec3_t position, uint32_t color)
{
	VectorCopy (position, vertex->position);
	vertex->texcoord[0] = vertex->texcoord[1] = 0.0f;
	vertex->color[0] = (byte)(color >> 24);
	vertex->color[1] = (byte)(color >> 16);
	vertex->color[2] = (byte)(color >> 8);
	vertex->color[3] = (byte)color;
}

/*
================
R_EmitWirePoint -- johnfitz -- draws a wireframe cross shape for point entities
================
*/
static void R_EmitWirePoint (cb_context_t *cbx, const vec3_t origin, uint32_t color)
{
	VkBuffer	   vertex_buffer;
	VkDeviceSize   vertex_buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (6 * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);
	const float	   size = 8.0f;
	vec3_t		   positions[6];

	VectorCopy (origin, positions[0]);
	VectorCopy (origin, positions[1]);
	VectorCopy (origin, positions[2]);
	VectorCopy (origin, positions[3]);
	VectorCopy (origin, positions[4]);
	VectorCopy (origin, positions[5]);
	positions[0][0] -= size;
	positions[1][0] += size;
	positions[2][1] -= size;
	positions[3][1] += size;
	positions[4][2] -= size;
	positions[5][2] += size;

	for (int i = 0; i < countof (positions); i++)
		R_FillDebugVertex (&vertices[i], positions[i], color);

	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
	vulkan_globals.vk_cmd_draw (cbx->cb, 6, 1, 0, 0);
}

/*
================
R_EmitWireBox -- johnfitz -- draws one axis aligned bounding box
================
*/
static void
R_EmitWireBox (cb_context_t *cbx, const vec3_t mins, const vec3_t maxs, VkBuffer box_index_buffer, VkDeviceSize box_index_buffer_offset, uint32_t color)
{
	VkBuffer	   vertex_buffer;
	VkDeviceSize   vertex_buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (8 * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);

	for (int i = 0; i < 8; ++i)
	{
		vertices[i].position[0] = ((i % 2) < 1) ? mins[0] : maxs[0];
		vertices[i].position[1] = ((i % 4) < 2) ? mins[1] : maxs[1];
		vertices[i].position[2] = ((i % 8) < 4) ? mins[2] : maxs[2];
		vertices[i].texcoord[0] = vertices[i].texcoord[1] = 0.0f;
		vertices[i].color[0] = (byte)(color >> 24);
		vertices[i].color[1] = (byte)(color >> 16);
		vertices[i].color[2] = (byte)(color >> 8);
		vertices[i].color[3] = (byte)color;
	}

	vulkan_globals.vk_cmd_bind_index_buffer (cbx->cb, box_index_buffer, box_index_buffer_offset, VK_INDEX_TYPE_UINT16);
	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
	vulkan_globals.vk_cmd_draw_indexed (cbx->cb, 24, 1, 0, 0, 0);
}

static uint16_t box_indices[24] = {0, 1, 2, 3, 4, 5, 6, 7, 0, 4, 1, 5, 2, 6, 3, 7, 0, 2, 1, 3, 4, 6, 5, 7};

/*
================
R_RayVsBox
================
*/
static qboolean R_RayVsBox (const vec3_t org, const vec3_t rcpdelta, const vec3_t mins, const vec3_t maxs, float *frac)
{
	float enter, exit;

	if (frac)
		*frac = 1.0f;

	enter = 0.0f;
	exit = 1.0f;

	for (int i = 0; i < 3; i++)
	{
		const float t0 = (mins[i] - org[i]) * rcpdelta[i];
		const float t1 = (maxs[i] - org[i]) * rcpdelta[i];
		const float tmin = q_min (t0, t1);
		const float tmax = q_max (t0, t1);
		enter = q_max (enter, tmin);
		exit = q_min (exit, tmax);
	}

	if (enter > exit)
		return false;

	if (frac)
		*frac = enter;

	return true;
}

/*
================
R_EmitArrow
================
*/
static void R_EmitArrow (cb_context_t *cbx, const vec3_t from, const vec3_t to, uint32_t color)
{
	VkBuffer	   vertex_buffer;
	VkDeviceSize   vertex_buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (6 * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);
	float		   frac, len;
	vec3_t		   center, dir, side, tmp;
	vec3_t		   positions[6];

	VectorCopy (from, positions[0]);
	VectorCopy (to, positions[1]);

	VectorSubtract (to, from, dir);
	len = VectorNormalize (dir);
	if (len < 1e-2f)
	{
		VectorCopy (vup, dir);
		VectorCopy (vright, side);
	}
	else
	{
		VectorSubtract (from, r_origin, tmp);
		CrossProduct (dir, tmp, side);
		VectorNormalize (side);
	}

	frac = (float)(realtime - floor (realtime));
	for (int i = 0; i < 3; i++)
		center[i] = from[i] + (to[i] - from[i]) * frac;

	VectorMA (center, 8.0f, side, tmp);
	VectorMA (tmp, -8.0f, dir, tmp);
	VectorCopy (tmp, positions[2]);
	VectorCopy (center, positions[3]);

	VectorMA (tmp, -16.0f, side, tmp);
	VectorCopy (tmp, positions[4]);
	VectorCopy (center, positions[5]);

	for (int i = 0; i < countof (positions); i++)
		R_FillDebugVertex (&vertices[i], positions[i], color);

	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
	vulkan_globals.vk_cmd_draw (cbx->cb, 6, 1, 0, 0);
}

/*
================
R_EdictCenter
================
*/
static void R_EdictCenter (const edict_t *ed, vec3_t center)
{
	VectorCopy (ed->v.origin, center);
	if (!VectorCompare (ed->v.mins, ed->v.maxs))
	{
		VectorMA (center, 0.5f, ed->v.mins, center);
		VectorMA (center, 0.5f, ed->v.maxs, center);
	}
}

/*
================
R_EmitEdictLink
================
*/
static void R_EmitEdictLink (cb_context_t *cbx, const edict_t *from, const edict_t *to, showbboxflags_t flags)
{
	vec3_t vec_from, vec_to;

	if (!flags)
		return;

	R_EdictCenter (from, vec_from);
	R_EdictCenter (to, vec_to);

	if (flags == SHOWBBOX_LINK_BOTH)
	{
		VkBuffer	   vertex_buffer;
		VkDeviceSize   vertex_buffer_offset;
		basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (2 * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);

		R_FillDebugVertex (&vertices[0], vec_from, 0x7f7f3f7fu);
		R_FillDebugVertex (&vertices[1], vec_to, 0x7f7f3f7fu);

		vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
		vulkan_globals.vk_cmd_draw (cbx->cb, 2, 1, 0, 0);
	}
	else if (flags == SHOWBBOX_LINK_OUTGOING)
		R_EmitArrow (cbx, vec_from, vec_to, 0x7f7f3f3fu);
	else if (flags == SHOWBBOX_LINK_INCOMING)
		R_EmitArrow (cbx, vec_to, vec_from, 0x7f3f3f7fu);
}

/*
================
R_ShowBoundingBoxesFilter

r_showbboxes_filter "artifact,=trigger_secret"
================
 */
char	*r_showbboxes_filter_strings = NULL;
qboolean r_showbboxes_filter_byindex = false;

static qboolean R_ShowBoundingBoxesFilter (edict_t *ed)
{
	char		entnum[16] = "";
	const char *classname = NULL;
	const char *filter_p = r_showbboxes_filter_strings;

	if (!r_showbboxes_filter_strings || !r_showbboxes_filter_strings[0])
		return true;

	if (r_showbboxes_filter_byindex)
		q_snprintf (entnum, sizeof (entnum), "%d", NUM_FOR_EDICT (ed));

	if (ed->v.classname)
		classname = PR_GetString (ed->v.classname);

	for (filter_p = r_showbboxes_filter_strings; *filter_p; filter_p += strlen (filter_p) + 1)
	{
		if (*filter_p == '#')
		{
			if (!strcmp (entnum, filter_p + 1))
				return true;
			continue;
		}

		if (!classname)
			continue;

		if (*filter_p == '=')
		{
			if (!strcmp (classname, filter_p + 1))
				return true;
			continue;
		}

		if (strstr (classname, filter_p) != NULL)
			return true;
	}

	return false;
}

static edict_t **bbox_edicts = NULL;
edict_t		   **bbox_linked = NULL;
static edict_t	*bbox_focused = NULL;

void R_ClearDebugEntityInfo (void)
{
	VEC_CLEAR (bbox_edicts);
	VEC_CLEAR (bbox_linked);
	bbox_focused = NULL;
}

/*
================
R_AddHighlightedEntity
================
*/
static void R_AddHighlightedEntity (edict_t *ed, showbboxflags_t flags)
{
	if (ed->showbboxframe != r_framecount)
	{
		ed->showbboxframe = r_framecount;
		ed->showbboxflags = SHOWBBOX_LINK_NONE;
		VEC_PUSH (bbox_edicts, ed);
	}

	if (!(ed->showbboxflags & flags) && (int)r_showbboxes_links.value & flags)
	{
		VEC_PUSH (bbox_linked, ed);
		ed->showbboxflags |= flags;
	}
}

/*
================
R_PrepareDebugEntityInfo

Find entities and links used by r_showbboxes/r_showfields. This runs before the
parallel draw tasks so the 3D debug pass and GUI overlay read stable state.
================
*/
static void R_PrepareDebugEntityInfo (void)
{
	extern edict_t *sv_player;
	vec3_t			mins, maxs, rcpdelta;
	edict_t		   *ed;
	byte		   *pvs;
	int				i, j, mode;
	float			dist, bestdist;

	R_ClearDebugEntityInfo ();

	mode = abs ((int)r_showbboxes.value);
	if ((!mode && !r_showfields.value) || cl.maxclients > 1 || !r_drawentities.value || !sv.active)
		return;

	SDL_LockMutex (draw_qcvm_mutex);
	PR_SwitchQCVM (&sv.qcvm);

	if (mode >= 2 || mode == 0)
	{
		vec3_t org;
		VectorAdd (sv_player->v.origin, sv_player->v.view_ofs, org);
		pvs = SV_FatPVS (org, qcvm->worldmodel);
	}
	else
	{
		pvs = NULL;
	}

	for (i = 0; i < 3; i++)
		rcpdelta[i] = 1.0f / (gl_farclip.value * vpn[i]);

	bestdist = FLT_MAX;
	for (i = 1, ed = NEXT_EDICT (qcvm->edicts); i < qcvm->num_edicts; i++, ed = NEXT_EDICT (ed))
	{
		if (ed == sv_player || ed->free)
			continue;

		if (r_showbboxes_think.value && (ed->v.nextthink <= 0) == (r_showbboxes_think.value > 0))
			continue;

		if (r_showbboxes_health.value && (ed->v.health <= 0) == (r_showbboxes_health.value > 0))
			continue;

		for (j = 0; j < 3; j++)
		{
			const float extend = VectorCompare (ed->v.mins, ed->v.maxs) ? 8.0f : 0.0f;
			mins[j] = ed->v.origin[j] + ed->v.mins[j] - extend;
			maxs[j] = ed->v.origin[j] + ed->v.maxs[j] + extend;
		}

		if (R_CullBox (mins, maxs))
			continue;

		if (!R_ShowBoundingBoxesFilter (ed))
			continue;

		if (pvs)
		{
			qboolean inpvs = ed->num_leafs ? SV_EdictInPVS (ed, pvs) : SV_BoxInPVS (ed->v.absmin, ed->v.absmax, pvs, qcvm->worldmodel);
			if (!inpvs)
				continue;
		}

		if (R_RayVsBox (r_origin, rcpdelta, mins, maxs, &dist) && dist > 0.0f && dist < bestdist)
		{
			bestdist = dist;
			bbox_focused = ed;
		}

		R_AddHighlightedEntity (ed, SHOWBBOX_LINK_NONE);
	}

	if (bbox_focused)
		VEC_PUSH (bbox_linked, bbox_focused);

	if (bbox_focused && r_showbboxes_links.value)
	{
		if ((int)r_showbboxes_links.value & SHOWBBOX_LINK_OUTGOING)
		{
			for (i = 0; i < qcvm->numentityfields; i++)
			{
				eval_t *val = (eval_t *)((char *)&bbox_focused->v + qcvm->entityfieldofs[i]);
				if (qcvm->entityfieldofs[i] == offsetof (entvars_t, chain) || !val->edict)
					continue;
				ed = PROG_TO_EDICT (val->edict);
				if (ed == bbox_focused || ed->free || ed == sv_player)
					continue;
				R_AddHighlightedEntity (ed, SHOWBBOX_LINK_OUTGOING);
			}
		}

		if ((int)r_showbboxes_links.value & SHOWBBOX_LINK_INCOMING || r_showbboxes_targets.value)
		{
			const char *focus_target = PR_GetString (bbox_focused->v.target);
			const char *focus_targetname = PR_GetString (bbox_focused->v.targetname);

			for (i = 1, ed = NEXT_EDICT (qcvm->edicts); i < qcvm->num_edicts; i++, ed = NEXT_EDICT (ed))
			{
				if (ed == sv_player || ed->free || ed == bbox_focused)
					continue;

				if (r_showbboxes_targets.value && (*focus_target || *focus_targetname))
				{
					const char *target = PR_GetString (ed->v.target);
					const char *targetname = PR_GetString (ed->v.targetname);

					if (*focus_targetname && !strcmp (focus_targetname, target))
						R_AddHighlightedEntity (ed, SHOWBBOX_LINK_INCOMING);
					if (*focus_target && !strcmp (focus_target, targetname))
						R_AddHighlightedEntity (ed, SHOWBBOX_LINK_OUTGOING);
				}

				if ((int)r_showbboxes_links.value & SHOWBBOX_LINK_INCOMING)
				{
					for (j = 0; j < qcvm->numentityfields; j++)
					{
						eval_t *val = (eval_t *)((char *)&ed->v + qcvm->entityfieldofs[j]);
						if (qcvm->entityfieldofs[j] == offsetof (entvars_t, chain) || !val->edict)
							continue;
						if (PROG_TO_EDICT (val->edict) == bbox_focused)
							R_AddHighlightedEntity (ed, SHOWBBOX_LINK_INCOMING);
					}
				}
			}
		}
	}

	PR_SwitchQCVM (NULL);
	SDL_UnlockMutex (draw_qcvm_mutex);
}

/*
================
R_ShowBoundingBoxes -- johnfitz

draw bounding boxes -- the server-side boxes, not the renderer cullboxes
================
*/
static void R_ShowBoundingBoxes (cb_context_t *cbx)
{
	vec3_t	 mins, maxs, center;
	edict_t *ed;
	int		 i, j, pass, mode;
	uint32_t color;

	mode = abs ((int)r_showbboxes.value);
	if ((!mode && !r_showfields.value) || VEC_SIZE (bbox_edicts) == 0)
		return;

	R_BeginDebugUtilsLabel (cbx, "show bboxes");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.debug_lines_pipeline[cbx->pipeline_variant]);

	VkBuffer	 box_index_buffer;
	VkDeviceSize box_index_buffer_offset;
	uint16_t	*indices = (uint16_t *)R_IndexAllocate (24 * sizeof (uint16_t), &box_index_buffer, &box_index_buffer_offset);
	memcpy (indices, box_indices, 24 * sizeof (uint16_t));

	if (bbox_focused && r_showbboxes_links.value)
		for (j = 0; j < (int)VEC_SIZE (bbox_linked); j++)
			R_EmitEdictLink (cbx, bbox_focused, bbox_linked[j], bbox_linked[j]->showbboxflags);

	for (pass = 0; pass < 2; pass++) // two passes (0 = lines, 1 = text) to avoid switching pipelines for every edict and so that the text is on top
	{
		if (pass == 1 && r_showbboxes.value < 0)
			continue;
		for (i = 0; i < (int)VEC_SIZE (bbox_edicts); i++)
		{
			ed = bbox_edicts[i];
			if (ed == bbox_focused)
				color = 0xffffffffu;
			else if (ed->showbboxflags)
				color = 0xaaaaaaaau;
			else if (r_showbboxes.value > 0.0f)
			{
				int modelindex = (int)ed->v.modelindex;
				color = 0x7f800080u;
				if (modelindex >= 0 && modelindex < MAX_MODELS && sv.models[modelindex])
				{
					switch (sv.models[modelindex]->type)
					{
					case mod_brush:
						color = 0x7fff8080u;
						break;
					case mod_alias:
						color = 0x7f408080u;
						break;
					case mod_sprite:
						color = 0x7f4040ffu;
						break;
					default:
						break;
					}
				}
				if (ed->v.health > 0)
					color = 0x7f0000ffu;
			}
			else if (r_showbboxes.value < 0.0f)
				color = 0x7fffffffu;
			else
				color = 0x5f7f7f7fu;

			if (ed->v.mins[0] == ed->v.maxs[0] && ed->v.mins[1] == ed->v.maxs[1] && ed->v.mins[2] == ed->v.maxs[2])
			{
				// point entity
				if (pass == 0)
				{
					R_EmitWirePoint (cbx, ed->v.origin, color);
				}
				else
				{
					VectorCopy (ed->v.origin, center);
					center[2] += 16; // show a bit above
				}
			}
			else
			{
				// box entity
				VectorAdd (ed->v.mins, ed->v.origin, mins);
				VectorAdd (ed->v.maxs, ed->v.origin, maxs);
				if (pass == 0)
				{
					R_EmitWireBox (cbx, mins, maxs, box_index_buffer, box_index_buffer_offset, color);
				}
				else
				{
					VectorAdd (mins, maxs, center);
					for (int axis = 0; axis < 3; axis++)
						center[axis] /= 2;
				}
			}

			if (pass == 1)
			{
				char text[16];
				q_snprintf (text, sizeof (text), "%i", i);
				for (char *c = text; *c; c++)
					*c |= 0x80; // the lines are already white so gold is more legible
				Draw_String_3D (cbx, center, 8, text);
			}
		}
	}

	R_EndDebugUtilsLabel (cbx);
}

/*
===============
R_ShowMannequin

The free mannequin the server is running: its bones as a stick figure, drawn
in the world for whoever is there to see it.
===============
*/
static void R_ShowMannequin (cb_context_t *cbx)
{
	if (!SV_Mannequin_Active ()) return;
	R_BeginDebugUtilsLabel (cbx, "mannequin");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.debug_lines_pipeline[cbx->pipeline_variant]);
	const int joints = SV_Mannequin_JointCount ();
	for (int j = 1; j < joints; ++j)
	{
		const int	parent = SV_Mannequin_JointParent (j);
		vec3_t		a, b;
		if (parent < 0) continue;
		SV_Mannequin_JointPosition (parent, a);
		SV_Mannequin_JointPosition (j, b);
		VkBuffer	   vertex_buffer;
		VkDeviceSize   vertex_buffer_offset;
		basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (2 * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);
		R_FillDebugVertex (&vertices[0], a, 0xff7fbf3fu);
		R_FillDebugVertex (&vertices[1], b, 0xff7fbf3fu);
		vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
		vulkan_globals.vk_cmd_draw (cbx->cb, 2, 1, 0, 0);
	}
	R_EndDebugUtilsLabel (cbx);
}

/*
===============
R_ShowHumanoid

The articulated humanoid the server is running: its links as a stick figure,
drawn in the world for whoever is there to see it.
===============
*/
static void R_ShowHumanoid (cb_context_t *cbx)
{
	if (!SV_Humanoid_Active ()) return;
	R_BeginDebugUtilsLabel (cbx, "humanoid");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.debug_lines_pipeline[cbx->pipeline_variant]);
	const int links = SV_Humanoid_LinkCount ();
	for (int j = 1; j < links; ++j)
	{
		const int	parent = SV_Humanoid_LinkParent (j);
		vec3_t		a, b;
		if (parent < 0) continue;
		SV_Humanoid_LinkPosition (parent, a);
		SV_Humanoid_LinkPosition (j, b);
		VkBuffer	   vertex_buffer;
		VkDeviceSize   vertex_buffer_offset;
		basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (2 * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);
		R_FillDebugVertex (&vertices[0], a, 0xffff7f3fu);
		R_FillDebugVertex (&vertices[1], b, 0xffff7f3fu);
		vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
		vulkan_globals.vk_cmd_draw (cbx->cb, 2, 1, 0, 0);
	}
	R_EndDebugUtilsLabel (cbx);
}

/*
===============
R_ShowPointFile
===============
*/
static void R_ShowPointFile (cb_context_t *cbx)
{
	size_t i;

	if (VEC_SIZE (r_pointfile) == 0)
		return;

	R_BeginDebugUtilsLabel (cbx, "pointfile");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.debug_lines_pipeline[cbx->pipeline_variant]);
	for (i = 1; i < VEC_SIZE (r_pointfile); i++)
		R_EmitArrow (cbx, r_pointfile[i - 1], r_pointfile[i], 0xff3f3f7fu);
	R_EndDebugUtilsLabel (cbx);
}

/*
================
R_ShowTris -- johnfitz
================
 */
void R_ShowTris (cb_context_t *cbx)
{
	extern cvar_t r_particles;
	int			  i;

	if (r_showtris.value < 1 || r_showtris.value > 2 || cl.maxclients > 1 || !vulkan_globals.non_solid_fill)
		return;

	R_BeginDebugUtilsLabel (cbx, "show tris");
	if (indirect)
		R_DrawIndirectBrushes_ShowTris (cbx);
	else if (r_drawworld.value)
		R_DrawWorld_ShowTris (cbx);

	if (r_drawentities.value)
	{
		for (i = 0; i < cl_numvisedicts; i++)
		{
			entity_t *currententity = cl_visedicts[i];

			if (currententity == &cl.entities[cl.viewentity]) // chasecam
				currententity->angles[0] *= 0.3;

			switch (currententity->model->type)
			{
			case mod_brush:
				R_DrawBrushModel_ShowTris (cbx, currententity);
				break;
			case mod_alias:
				R_DrawAliasModel_ShowTris (cbx, currententity);
				break;
			case mod_sprite:
				R_DrawSpriteModel_ShowTris (cbx, currententity);
				break;
			default:
				break;
			}
		}

		// viewmodel
		entity_t *currententity = &cl.viewent;
		if (r_drawviewmodel.value && !chase_active.value && cl.stats[STAT_HEALTH] > 0 && !(cl.items & IT_INVISIBILITY) && currententity->model &&
			currententity->model->type == mod_alias && scr_viewsize.value < 130)
		{
			R_DrawAliasModel_ShowTris (cbx, currententity);
		}
	}

	if (r_particles.value)
	{
		R_DrawParticles_ShowTris (cbx);
		PScript_DrawParticles_ShowTris (cbx);
	}

	R_EndDebugUtilsLabel (cbx);
}

/*
================
R_ShowSkeletons
================
*/
static void R_ShowSkeletons (cb_context_t *cbx)
{
	if (!r_showskel.value || cl.maxclients > 1 || !r_drawentities.value)
		return;

	R_BeginDebugUtilsLabel (cbx, "show skeletons");
	for (int i = 0; i < cl_numvisedicts; i++)
	{
		entity_t *currententity = cl_visedicts[i];
		if (currententity->model->type == mod_alias)
			R_DrawAliasModel_ShowSkel (cbx, currententity);
	}
	R_EndDebugUtilsLabel (cbx);
}

/* Each world recorder owns one capture; the primary consumes it only after
 * draw_done has joined the workers. The reduced path is optional and falls
 * back to the ordinary world commands whenever staging fails. */
/* World workers, one brush-entity capture per entity worker, then opaque world liquids. */
#define RC_EXPERIMENTAL_WATER_SLOT (NUM_WORLD_CBX + NUM_ENTITIES_CBX)

_Static_assert (sizeof (kru_object_motion_t) == 80 && offsetof (kru_object_motion_t, token) == 64, "KRU object shader layout");

static int R_KRU_CompareObjectMotions (const void *left, const void *right)
{
	const kru_object_motion_t *a = left, *b = right;
	return (a->token > b->token) - (a->token < b->token);
}

uint32_t R_KRU_CopyObjectMotions (uint32_t serial, kru_object_motion_t *out, uint32_t capacity, uint32_t *first_dynamic_token)
{
	const kru_camera_sample_t *camera = &kru_cameras[serial % DOUBLE_BUFFERED];
	if (first_dynamic_token)
		/* Indirect batches can contain instanced brush models, so none of
		 * their world tokens prove that the corresponding surface is static. */
		*first_dynamic_token = camera->indirect ? 1u : 1u + NUM_WORLD_CBX * RC_EXPERIMENTAL_CAPTURE_CAPACITY;
	if (!out || !R_KRU_GetCamera (serial) || !RCReceiverFrame_Active (serial)) return 0;

	const kru_object_frame_t *frame = &kru_objects[serial % DOUBLE_BUFFERED];
	const uint32_t count = q_min (frame->draw_count, capacity);
	for (uint32_t i = 0; i < count; ++i)
	{
		out[i] = (kru_object_motion_t){.token = frame->draws[i].token};
		memcpy (out[i].current_to_previous, frame->objects[frame->draws[i].object - 1u].current_to_previous, sizeof (out[i].current_to_previous));
	}
	qsort (out, count, sizeof (*out), R_KRU_CompareObjectMotions);
	return count;
}

#define RC_EXPERIMENTAL_CAPTURE_WORKERS (RC_EXPERIMENTAL_WATER_SLOT + 1)
static rc_receiver_world_capture_t rc_capture_workers[RC_EXPERIMENTAL_CAPTURE_WORKERS];
static rc_receiver_world_draw_t rc_capture_draws[RC_EXPERIMENTAL_CAPTURE_WORKERS][RC_EXPERIMENTAL_CAPTURE_CAPACITY];
static rc_receiver_forward_material_t rc_capture_materials[RC_EXPERIMENTAL_CAPTURE_WORKERS][RC_EXPERIMENTAL_CAPTURE_CAPACITY];
static rc_receiver_world_draw_t rc_capture_combined_draws[RC_EXPERIMENTAL_CAPTURE_WORKERS * RC_EXPERIMENTAL_CAPTURE_CAPACITY];
static rc_receiver_forward_material_t rc_capture_combined_materials[RC_EXPERIMENTAL_CAPTURE_WORKERS * RC_EXPERIMENTAL_CAPTURE_CAPACITY];
#define RC_EXPERIMENTAL_MODEL_CAPACITY 2048
static rc_receiver_model_capture_t rc_model_workers[NUM_ENTITIES_CBX];
static rc_receiver_model_draw_t rc_model_draws[NUM_ENTITIES_CBX][RC_EXPERIMENTAL_MODEL_CAPACITY];
static rc_receiver_model_draw_t rc_model_combined[NUM_ENTITIES_CBX * RC_EXPERIMENTAL_MODEL_CAPACITY];
static rc_receiver_model_snapshot_t rc_model_snapshot;
static uint32_t rc_model_capture_count;
static bool rc_capture_requested;
static uint32_t rc_capture_count;
static uint32_t rc_brush_capture_count, rc_brush_draw_count, rc_water_draw_count;
static bool rc_water_capture;
static uint64_t rc_capture_serial;
typedef struct {
	rc_receiver_params_t params;
	uint32_t width,height;
	bool texture_filter,checkerboard,smooth_indirect;
	float shadow_parameters[4];
	float shadow_filter_radius;
} rc_experimental_view_t;
static rc_experimental_view_t rc_capture_view;
static bool RCExperimentalCaptureView (rc_experimental_view_t *out)
{
	if (!out || vid.render_width<=0 || vid.render_height<=0 ||
		r_scene_vrect.x<0 || r_scene_vrect.y<0 || r_scene_vrect.width<=0 || r_scene_vrect.height<=0 ||
		(uint64_t)r_scene_vrect.x+(uint32_t)r_scene_vrect.width>(uint32_t)vid.render_width ||
		(uint64_t)r_scene_vrect.y+(uint32_t)r_scene_vrect.height>(uint32_t)vid.render_height) return false;
	rc_experimental_view_t pending={.width=(uint32_t)vid.render_width,.height=(uint32_t)vid.render_height,
		.params={.viewport={r_scene_vrect.x,r_scene_vrect.y,r_scene_vrect.width,r_scene_vrect.height},
			.samples=R_ReceiverDepthSamples()|(r_radiance_depth_aa.value>0?256u:0u),.plane_tolerance=.01f,.normal_cosine=.99f,.divisor=R_RadianceResolutionDivisor ()}};
	rc_receiver_params_t *params=&pending.params;
	if (!Radiance_InvertMatrix(vulkan_globals.view_projection_matrix,params->inverse_view_projection)) return false;
	params->ndc_transform[0]=2.0f/params->viewport[2]; params->ndc_transform[1]=2.0f/params->viewport[3];
	params->ndc_transform[2]=-1.0f-params->viewport[0]*params->ndc_transform[0];
	params->ndc_transform[3]=-1.0f-params->viewport[1]*params->ndc_transform[1];
	pending.texture_filter=r_radiance_receiver_filter.value>0;
	pending.checkerboard=r_radiance_checkerboard.value>0 && params->divisor>1;
	/* Split cascades have their own indirect blur, in their own world spacing;
	 * it shares the filter passes but not the probe field's strength. */
	const float split_blur=R_RadianceSplitBlur();
	pending.smooth_indirect=pending.texture_filter &&
		(!isfinite(r_radiance_bounce_gain.value) || r_radiance_bounce_gain.value>0) &&
		((isfinite(r_radiance_probe_gaussian.value) && r_radiance_probe_gaussian.value>0) || split_blur>0);
	R_RadianceShadowParameters(pending.shadow_parameters);
	pending.shadow_filter_radius=R_RadianceShadowFilterRadius();
	const float gaussian=split_blur>0?split_blur:r_radiance_probe_gaussian.value,shadow=pending.shadow_parameters[3];
	if(!(gaussian>0 && gaussian<1) && !(shadow>0 && shadow<1)) params->samples|=RC_RECEIVER_WHOLE_STRENGTH;
	if(r_radiance_receiver_diagnostics.value>0) params->samples|=RC_RECEIVER_KEEP_RESOLVED;
	*out=pending; return true;
}
static void RCExperimentalCaptureBegin (void *data)
{
	bool task_mode = *(const bool *)data;
	rc_capture_requested = (R_RadianceResolutionDivisor () > 1 || r_radiance_deferred.value > 0) && !(indirect && R_MeshletsDrawWorld ()) && R_RadianceActive ();
	memset (&rc_capture_view, 0, sizeof (rc_capture_view));
	RCReceiverModelCapture_Reset ();
	memset (&rc_model_snapshot, 0, sizeof (rc_model_snapshot));
	rc_model_capture_count = task_mode ? NUM_ENTITIES_CBX : 1;
	rc_brush_capture_count = 0; rc_brush_draw_count = 0; rc_water_draw_count = 0; rc_water_capture = false;
	static bool setup_reported;
	if (!setup_reported) { Con_Printf ("RC experimental capture setup: indirect=%d enabled=%d\n", indirect, rc_capture_requested); setup_reported=true; }
	rc_capture_count = task_mode ? NUM_WORLD_CBX : 1;
	rc_capture_serial = (uint64_t)(uint32_t)r_framecount;
	if (!rc_capture_requested) return;
	/* Next-frame view setup may overlap this frame's end-recording task.
	 * Keep the reconstruction camera identical to the captured draw MVPs. */
	if (!RCExperimentalCaptureView (&rc_capture_view)) { rc_capture_requested=false; return; }
	for (uint32_t i = 0; i < rc_capture_count; ++i)
	{
		rc_capture_workers[i] = (rc_receiver_world_capture_t){.frame_serial=rc_capture_serial,
			.draws=rc_capture_draws[i], .materials=rc_capture_materials[i],
			.capacity=RC_EXPERIMENTAL_CAPTURE_CAPACITY, .first_token=1+i*RC_EXPERIMENTAL_CAPTURE_CAPACITY};
		if (!RCReceiverCapture_Install (i, &rc_capture_workers[i])) { rc_capture_requested=false; RCReceiverCapture_Reset(); return; }
	}
	if (r_radiance_deferred.value > 0 && r_radiance_receiver_filter.value > 0)
		for (uint32_t i = 0; i < rc_model_capture_count; ++i)
		{
			rc_model_workers[i] = (rc_receiver_model_capture_t){.frame_serial=rc_capture_serial,
				.draws=rc_model_draws[i], .capacity=RC_EXPERIMENTAL_MODEL_CAPACITY,
				.first_token=1+RC_EXPERIMENTAL_CAPTURE_WORKERS*RC_EXPERIMENTAL_CAPTURE_CAPACITY+i*RC_EXPERIMENTAL_MODEL_CAPACITY};
			if (!RCReceiverModelCapture_Install (i, &rc_model_workers[i]))
			{ RCReceiverModelCapture_Reset (); break; }
		}
	for (uint32_t i = 0; i < rc_model_capture_count; ++i)
	{
		const uint32_t slot = NUM_WORLD_CBX + i;
		rc_capture_workers[slot] = (rc_receiver_world_capture_t){.frame_serial=rc_capture_serial,
			.draws=rc_capture_draws[slot], .materials=rc_capture_materials[slot], .capacity=RC_EXPERIMENTAL_CAPTURE_CAPACITY,
			/* Staging requires every world-stream token to precede every model token. */
			.first_token=1+slot*RC_EXPERIMENTAL_CAPTURE_CAPACITY};
		if (!RCReceiverCapture_Install (slot, &rc_capture_workers[slot])) { rc_capture_requested=false; RCReceiverCapture_Reset (); return; }
		++rc_brush_capture_count;
	}
	rc_capture_workers[RC_EXPERIMENTAL_WATER_SLOT] = (rc_receiver_world_capture_t){.frame_serial=rc_capture_serial,
		.draws=rc_capture_draws[RC_EXPERIMENTAL_WATER_SLOT], .materials=rc_capture_materials[RC_EXPERIMENTAL_WATER_SLOT],
		.capacity=RC_EXPERIMENTAL_CAPTURE_CAPACITY, .first_token=1+RC_EXPERIMENTAL_WATER_SLOT*RC_EXPERIMENTAL_CAPTURE_CAPACITY};
	if (!RCReceiverCapture_Install (RC_EXPERIMENTAL_WATER_SLOT, &rc_capture_workers[RC_EXPERIMENTAL_WATER_SLOT]))
	{ rc_capture_requested=false; RCReceiverCapture_Reset (); return; }
	rc_water_capture = true;
}
void RCExperimentalCaptureFinish (VkCommandBuffer primary, VkRenderPass pass, VkFramebuffer framebuffer, uint32_t subpass,
	VkRenderPass model_pass, VkFramebuffer model_framebuffer, uint32_t model_subpass)
{
	static bool reported;
	static unsigned failures_reported;
	if (!rc_capture_requested || rc_capture_serial != RCReceiverFrame_CompletedSerial ((uint32_t)r_framecount)) return;
	rc_receiver_world_capture_t *parts[RC_EXPERIMENTAL_CAPTURE_WORKERS]={0};
	for (uint32_t i=0;i<rc_capture_count;i++) parts[i]=&rc_capture_workers[i];
	uint32_t part_count=rc_capture_count+rc_brush_capture_count;
	for (uint32_t i=0;i<rc_brush_capture_count;++i) {
		parts[rc_capture_count+i]=&rc_capture_workers[NUM_WORLD_CBX+i];
		rc_brush_draw_count+=rc_capture_workers[NUM_WORLD_CBX+i].count;
	}
	if (rc_water_capture) {
		parts[part_count++]=&rc_capture_workers[RC_EXPERIMENTAL_WATER_SLOT];
		rc_water_draw_count=rc_capture_workers[RC_EXPERIMENTAL_WATER_SLOT].count;
		rc_brush_draw_count+=rc_water_draw_count;
	}
	rc_receiver_world_snapshot_t snapshot={0};
	bool ok=RCReceiverCapture_Collect(&snapshot,rc_capture_serial,rc_capture_combined_draws,rc_capture_combined_materials,
		RC_EXPERIMENTAL_CAPTURE_WORKERS * RC_EXPERIMENTAL_CAPTURE_CAPACITY,parts,part_count);
	bool empty_world=true;
	for (uint32_t i=0;i<part_count;++i) empty_world &= !parts[i]->failed && !parts[i]->count;
	if (empty_world) { snapshot=(rc_receiver_world_snapshot_t){.frame_serial=rc_capture_serial,.draws=rc_capture_combined_draws}; ok=true; }
	rc_receiver_model_capture_t *model_parts[NUM_ENTITIES_CBX];
	bool has_model_capture=r_radiance_deferred.value>0 && r_radiance_receiver_filter.value>0;
	for (uint32_t i=0;i<rc_model_capture_count;++i) {
		model_parts[i]=RCReceiverModelCapture_Acquire(i,rc_capture_serial);
		if (!model_parts[i]) has_model_capture=false;
	}
	if (has_model_capture && !RCReceiverModelCapture_Collect(&rc_model_snapshot,rc_capture_serial,rc_model_combined,
		NUM_ENTITIES_CBX*RC_EXPERIMENTAL_MODEL_CAPACITY,model_parts,rc_model_capture_count)) ok=false;
	if (ok && !reported) { Con_Printf ("RC experimental world capture: collected %u direct draw batches, workers=%u\n", snapshot.count, rc_capture_count); reported=true; }
	else if (!ok && failures_reported < 3) {
		Con_Printf ("RC experimental world capture unavailable: frame=%llu workers=%u", (unsigned long long)rc_capture_serial, rc_capture_count);
		for (uint32_t i=0;i<part_count;i++) Con_Printf (" [%u:%u%s]", i, parts[i]->count, parts[i]->failed ? " failed" : "");
		Con_Printf ("\n"); ++failures_reported;
	}
	const uint32_t eligible_models=RCReceiverModel_EligibleCount(&rc_model_snapshot);
	if (ok && (snapshot.count || eligible_models) && primary && pass && framebuffer && subpass==0)
	{
		const uint32_t slot=GL_RenderFrameSlot();
		rc_experimental_bindings_t bindings;
		const int32_t *view=rc_capture_view.params.viewport;
		VkCommandPool pool=VK_NULL_HANDLE;
		rc_receiver_params_t params=rc_capture_view.params;
		bool view_ok=rc_capture_view.width>0 && rc_capture_view.height>0;
		bool bindings_ok=view_ok && R_RadianceExperimentalBindings(slot,&bindings);
		bool prepared=bindings_ok && R_ReceiverExperimentalPrepare(slot,pass,rc_capture_view.width,rc_capture_view.height,&bindings,view,params.divisor,
			rc_capture_view.texture_filter,rc_capture_view.shadow_parameters[0]>0,&pool);
		static unsigned preflight_reports;
		if(preflight_reports<4) { Con_Printf("RC experimental preflight: slot=%u view=%d bindings=%d provider=%d\n",slot,view_ok,bindings_ok,prepared); ++preflight_reports; }
		if (prepared)
		{
			rc_receiver_slot_t *s=RCReceiverLive_Get(slot);
			const bool texture_filter=rc_capture_view.texture_filter;
			const bool checkerboard=rc_capture_view.checkerboard;
			const float *shadow_parameters=rc_capture_view.shadow_parameters;
			const bool smooth_indirect=rc_capture_view.smooth_indirect;
			const bool smooth_shadows=texture_filter && shadow_parameters[0]>0 && shadow_parameters[3]>0 && rc_capture_view.shadow_filter_radius>0;
			VkDescriptorSet receiver_set=s->resources.light.device ? s->resources.light.forward :
				checkerboard || smooth_indirect || smooth_shadows ? s->resources.descriptors.forward_resolved : s->resources.descriptors.forward;
			for(uint32_t i=0;i<snapshot.count;++i)rc_capture_combined_materials[i].reuse_set=receiver_set;
			VkViewport viewport={(float)view[0],(float)view[1],(float)view[2],(float)view[3],0,1};
			VkRect2D scissor={{0,0},{rc_capture_view.width,rc_capture_view.height}};
			rc_receiver_alternate_part_t part={.snapshot=&snapshot,.materials=rc_capture_combined_materials};
			uint32_t world_first_query=0;
			VkQueryPool world_timestamps=GL_GPUStageWorldQueries(&world_first_query);
			bool alternate=!snapshot.count || RCReceiverAlternates_Create(&s->alternates,vulkan_globals.device,pool,rc_capture_serial,pass,framebuffer,subpass,
				s->resources.layouts.forward,s->resources.forward,&viewport,&scissor,&part,1,world_timestamps,world_first_query);
			/* Unsafe receiver blocks take the full-resolution fallback in the forward shader. */
			uint32_t receiver_first_query=0;
			VkQueryPool receiver_timestamps=GL_GPUReceiverStageQueries(&receiver_first_query);
			bool models_ready=!eligible_models;
			if (eligible_models && model_pass && model_framebuffer && R_ReceiverExperimentalModelsPrepare(slot,model_pass,model_subpass))
				models_ready=RCReceiverModelAlternates_Create(&s->model_alternates,vulkan_globals.device,pool,rc_capture_serial,
					model_pass,model_framebuffer,model_subpass,&s->resources.models,&rc_model_snapshot,receiver_set,bindings.cascade_set,
					&viewport,&scissor,world_timestamps,world_first_query+3);
			bool staged=alternate && models_ready && RCReceiverResources_StageFrameModels(&s->resources,rc_capture_serial,primary,bindings.cascade_set,bindings.lighting_set,
					&params,0.0f,&snapshot,rc_capture_combined_materials,&s->alternates,true,true,texture_filter,checkerboard,smooth_indirect,smooth_shadows,shadow_parameters[0]>0,
					receiver_timestamps,receiver_first_query,smooth_shadows?shadow_parameters[3]:0,smooth_shadows?rc_capture_view.shadow_filter_radius:0,
					eligible_models?&rc_model_snapshot:NULL,eligible_models?&s->model_alternates:NULL);
			static unsigned gate_reports;
			if(gate_reports<4) { Con_Printf("RC experimental frame: alternate=%d staged=%d\n",alternate,staged); ++gate_reports; }
			if (staged) {
				static bool staged_reported;
				if(!staged_reported){Con_Printf("RC experimental half-resolution frame staged\n");staged_reported=true;}
			}
		}
	}
	rc_capture_requested=false;
}


/* Brush entities join the world replay, so they share its outcome. */
bool RCExperimentalSubmitBrushes (bool world_reused)
{
	R_RadianceRecordBrushReceiverUse (rc_brush_draw_count, rc_water_draw_count, world_reused);
	return world_reused;
}

/* Select only the captured model stream at its actual entity pass. A failed
 * model/prepass/compute stage leaves every original fallback command intact. */
bool RCExperimentalSubmitModels (VkCommandBuffer primary, uint64_t serial,
	VkRenderPass pass, VkFramebuffer framebuffer, uint32_t subpass)
{
	const rc_receiver_slot_t *slot=RCReceiverLive_Get(GL_RenderFrameSlot());
	const rc_receiver_model_alternates_t *a=slot?&slot->model_alternates:NULL;
	uint32_t draws=0; uint64_t triangles=0;
	if(rc_model_snapshot.frame_serial==serial)
		for (uint32_t i=0;i<rc_model_snapshot.count;++i) if(rc_model_snapshot.draws[i].reuse_eligible)
		{ ++draws; triangles+=rc_model_snapshot.draws[i].index_count/3; }
	bool reused=primary && draws && RCReceiverFrame_Active(serial) && a && a->count &&
		a->serial==serial && a->pass==pass && a->framebuffer==framebuffer && a->subpass==subpass;
	if (reused) vkCmdExecuteCommands(primary,a->count,a->buffers);
	R_RadianceRecordModelReceiverUse(draws,triangles>UINT32_MAX?UINT32_MAX:(uint32_t)triangles,reused);
	return reused;
}

/*
================
R_DrawWorldTask
================
*/
static void R_DrawWorldTask (int index, void *use_tasks)
{
	cb_context_t *cbx = &vulkan_globals.secondary_cb_contexts[SCBX_WORLD][index];
	R_SetupContext (cbx);
	Fog_EnableGFog (cbx);
	/* Direct and indirect world draws both feed this snapshot. Mesh shader
	 * batches cannot be replayed, so capture is off while they are active. */
	cbx->receiver_world_capture = RCReceiverCapture_Acquire ((uint32_t)index, (uint64_t)(uint32_t)r_framecount);
	if (indirect)
		R_DrawIndirectBrushes (cbx, false, false, false, use_tasks ? index : -1);
	else
		R_DrawWorld (cbx, index);
	cbx->receiver_world_capture = NULL;
}

/*
================
R_DrawSkyTask
================
*/
static void R_DrawSkyTask (void *unused)
{
	cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_SKY];
	R_SetupContext (cbx);
	Fog_EnableGFog (cbx);
	/* Opaque liquids replay through the world stream like brush entities, so
	 * this draw is their native fallback rather than part of the sky stream. */
	cb_context_t *liquids = &vulkan_globals.secondary_cb_contexts[SCBX_RECEIVER_BRUSHES][NUM_ENTITIES_CBX];
	R_SetupContext (liquids);
	Fog_EnableGFog (liquids);
	rc_receiver_world_capture_t *capture = RCReceiverCapture_Acquire (RC_EXPERIMENTAL_WATER_SLOT, (uint64_t)(uint32_t)r_framecount);
	if (capture)
	{
		liquids->receiver_world_capture = capture;
		R_DrawWorld_Water (liquids, false);
		liquids->receiver_world_capture = NULL;
	}
	else
		R_DrawWorld_Water (cbx, false); // draw opaque water before sky (more likely to occlude)
	Sky_DrawSky (cbx);
}

/*
================
R_DrawWaterTask
================
*/
static void R_DrawWaterTask (void *unused)
{
	cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_WATER];
	R_SetupContext (cbx);
	Fog_EnableGFog (cbx);
	R_DrawWorld_Water (cbx, true); // transparent worldmodel water only

	if (R_UseMBOIT ())
	{
		cbx = vulkan_globals.secondary_cb_contexts[SCBX_MBOIT_COMPOSITE_WATER];
		R_SetupContext (cbx);
		Fog_EnableGFog (cbx);
		R_DrawWorld_Water (cbx, true);
	}
}

/*
================
R_SortAlphaEntitiesTask
================
*/
static void R_SortAlphaEntitiesTask (void *unused)
{
	typedef struct
	{
		int		 visedict;
		unsigned sortkey;
	} transp_sort;
	const qboolean sort_alpha = R_UseAlphaSort ();
	cl_numvisedicts_alpha_overwater = cl_numvisedicts_alpha_underwater = 0;
	TEMP_ALLOC_COND (transp_sort, edicts, cl_numvisedicts * 2, sort_alpha);
	int sort_bins[3][128];
	if (sort_alpha)
		memset (sort_bins, 0, sizeof (sort_bins));
	for (int i = 0; i < cl_numvisedicts; ++i)
	{
		entity_t *currententity = cl_visedicts[i];

		qboolean opaque_with_transparent_water;
		qboolean transparent = R_IsEntityTransparent (currententity, &opaque_with_transparent_water);

		if (!transparent && !opaque_with_transparent_water)
			continue;
		if (currententity->eflags & EFLAGS_EXTERIORMODEL)
			continue;
		// box culling here is not safe (R_DrawAliasModel updates lerp information)

		if (!sort_alpha)
		{
			cl_visedicts_alpha[cl_numvisedicts_alpha_overwater++] = cl_visedicts[i];
			continue;
		}

		vec3_t		center;
		const float scalefactor = R_EntityModelScale (currententity);
		float		dist_squared = 0;
		for (int j = 0; j < 3; ++j)
		{
			const float mins = currententity->compiled_bounds_valid ? currententity->compiled_mins[j] :
				currententity->origin[j] + scalefactor * currententity->model->mins[j];
			const float maxs = currententity->compiled_bounds_valid ? currententity->compiled_maxs[j] :
				currententity->origin[j] + scalefactor * currententity->model->maxs[j];
			center[j] = (mins + maxs) / 2;
			const float dist = q_max (0.0f, q_max (mins - r_refdef.vieworg[j], r_refdef.vieworg[j] - maxs));
			dist_squared += dist * dist;
		}
		int contents;
		if (currententity->contentscache < 0 && memcmp (currententity->contentscache_origin, center, sizeof (vec3_t)) == 0)
		{
			contents = currententity->contentscache;
		}
		else
		{
			currententity->contentscache = contents = Mod_PointInLeaf (center, cl.worldmodel)->contents;
			memcpy (currententity->contentscache_origin, center, sizeof (vec3_t));
		}
		const qboolean underwater = contents == CONTENTS_WATER || contents == CONTENTS_SLIME || contents == CONTENTS_LAVA;
		const unsigned dist = sqrtf (dist_squared) * 2.0f;
		const unsigned sortkey = !underwater << 20 | q_min (dist, (1 << 20) - 1);
		sort_bins[2][(sortkey >> 14)] += 1;
		sort_bins[1][(sortkey >> 7) % 128] += 1;
		sort_bins[0][(sortkey >> 0) % 128] += 1;
		transp_sort *const edict = &edicts[cl_numvisedicts_alpha_overwater + cl_numvisedicts_alpha_underwater];
		edict->visedict = i;
		edict->sortkey = sortkey;
		if (underwater)
			++cl_numvisedicts_alpha_underwater;
		else
			++cl_numvisedicts_alpha_overwater;
	}

	if (!sort_alpha)
		return;

	const int highest = cl_numvisedicts_alpha_underwater + cl_numvisedicts_alpha_overwater - 1;
	for (int pass = 0; pass < 3; ++pass)
	{
		transp_sort *from = pass % 2 ? edicts + cl_numvisedicts : edicts;
		transp_sort *to = pass % 2 ? edicts : edicts + cl_numvisedicts;
		for (int i = 1; i < 128; ++i)
			sort_bins[pass][i] += sort_bins[pass][i - 1];
		for (int i = highest; i >= 0; --i)
		{
			int key = (from[i].sortkey >> 7 * pass) % 128;
			sort_bins[pass][key] -= 1;
			if (pass < 2)
				to[sort_bins[pass][key]] = from[i];
			else
				cl_visedicts_alpha[highest - sort_bins[pass][key]] = cl_visedicts[from[i].visedict];
		}
	}

	TEMP_FREE (edicts);
}

/*
================
R_DrawEntitiesTask
================
*/
static void R_DrawEntitiesTask (int index, void *use_tasks)
{
	cb_context_t *cbx = &vulkan_globals.secondary_cb_contexts[SCBX_ENTITIES][index];
	R_SetupContext (cbx);
	Fog_EnableGFog (cbx); // johnfitz
	cb_context_t *models = &vulkan_globals.secondary_cb_contexts[SCBX_MODELS][index];
	R_SetupContext (models); Fog_EnableGFog (models);
	cbx->receiver_model_capture = RCReceiverModelCapture_Acquire ((uint32_t)index, (uint64_t)(uint32_t)r_framecount);
	cbx->receiver_model_context = cbx->receiver_model_capture ? models : NULL;
	cb_context_t *brushes = &vulkan_globals.secondary_cb_contexts[SCBX_RECEIVER_BRUSHES][index];
	R_SetupContext (brushes); Fog_EnableGFog (brushes);
	cbx->receiver_brush_capture = RCReceiverCapture_Acquire (NUM_WORLD_CBX + (uint32_t)index, (uint64_t)(uint32_t)r_framecount);
	cbx->receiver_brush_context = cbx->receiver_brush_capture ? brushes : NULL;
	R_DrawEntitiesOnList (cbx, false, index + chain_model_0, use_tasks ? true : false);
	R_DrawECSVisualBatch (cbx, use_tasks ? index : 0, use_tasks ? NUM_ENTITIES_CBX : 1);
	cbx->receiver_model_capture = NULL; cbx->receiver_model_context = NULL;
	cbx->receiver_brush_capture = NULL; cbx->receiver_brush_context = NULL;
}

/* The particle count is known only after setup. Assign the dependent indexed
 * task while its setup/layout dependency still holds it off the work queue. */
static void R_SetupParticleWorkTask (void *payload)
{
	const task_handle_t update = *(const task_handle_t *)payload;
	PScript_UpdateParticlesSetupTask (NULL);
	Task_AssignIndexedFunc (update, PScript_UpdateParticlesTask, PScript_ParticleTaskCount (), NULL, 0);
	Task_Submit (update);
}

static void R_LayoutParticleWorkTask (void *payload)
{
	const task_handle_t emit = *(const task_handle_t *)payload;
	PScript_LayoutParticlesTask (NULL);
	Task_AssignIndexedFunc (emit, PScript_EmitParticlesTask, PScript_ParticleTaskCount (), NULL, 0);
	Task_Submit (emit);
}

/*
================
R_DrawAlphaEntitiesTask
================
*/
static void R_DrawAlphaEntitiesTask (int index, void *use_tasks)
{
	const int	   contents = r_viewleaf->contents;
	const qboolean underwater = R_UseAlphaSort () && (contents == CONTENTS_WATER || contents == CONTENTS_SLIME || contents == CONTENTS_LAVA);
	for (int i = use_tasks ? index : 0; i <= (use_tasks ? index : 1); ++i)
	{
		cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[i ? SCBX_ALPHA_ENTITIES : SCBX_ALPHA_ENTITIES_ACROSS_WATER];
		R_SetupContext (cbx);
		Fog_EnableGFog (cbx);
		R_DrawEntitiesOnList (cbx, underwater ? 1 + i : 2 - i, i ? chain_alpha_model : chain_alpha_model_across_water, false);

		if (R_UseMBOIT ())
		{
			cbx = vulkan_globals.secondary_cb_contexts[i ? SCBX_MBOIT_COMPOSITE_ALPHA_ENTITIES : SCBX_MBOIT_COMPOSITE_ALPHA_ENTITIES_ACROSS_WATER];
			R_SetupContext (cbx);
			Fog_EnableGFog (cbx);
			R_DrawEntitiesOnList (cbx, underwater ? 1 + i : 2 - i, i ? chain_alpha_model : chain_alpha_model_across_water, false);
		}
	}
}

/*
================
R_DrawParticlesTask
================
*/
static void R_DrawParticlesTask (void *unused)
{
	cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_PARTICLES];
	R_SetupContext (cbx);
	Fog_EnableGFog (cbx); // johnfitz
	R_DrawParticles (cbx);

	if (R_UseMBOIT ())
	{
		// MBOIT needs all transparent geometry a second time in the composite pass
		cb_context_t *composite_cbx = vulkan_globals.secondary_cb_contexts[SCBX_MBOIT_COMPOSITE_PARTICLES];
		R_SetupContext (composite_cbx);
		Fog_EnableGFog (composite_cbx);
		R_DrawParticles (composite_cbx);
	}
	cb_context_t *fte_blend_cbx = vulkan_globals.secondary_cb_contexts[SCBX_FTE_PARTICLES_BLEND];
	R_SceneViewport (fte_blend_cbx, 0.0f);
	/* The sun's light in the air is under what is in the air with it. */
	R_GodRays_Draw (fte_blend_cbx);
	PScript_DrawParticles (fte_blend_cbx);
	/* Smoke is over all of it: it is the last thing in the air to be drawn. */
	CL_Smoke_Draw (fte_blend_cbx);
	/* And what the lens makes of the lights is over the smoke. */
	R_Flare_Draw (fte_blend_cbx);
	/* Last of all, how far each point is: for the lens. */
	R_Post_DrawDepth (fte_blend_cbx);
}

/*
================
R_DrawViewModelTask
================
*/
static void R_DrawViewModelTask (void *unused)
{
	cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_VIEW_MODEL];
	R_SetupContext (cbx);
	R_DrawViewModel (cbx); // johnfitz -- moved here from R_RenderView
	R_ShowTris (cbx);	   // johnfitz
	R_ShowSkeletons (cbx);
	R_ShowBoundingBoxes (cbx); // johnfitz
	R_ShowMannequin (cbx);
	R_ShowHumanoid (cbx);
	R_ShowPointFile (cbx);
}

/*
================
R_PrintStats
================
*/
static void R_PrintStats (void)
{
	// johnfitz -- modified scr_speeds output
	double		 lms = r_gpulightmapupdate.value
						   ? (double)Atomic_LoadUInt32 (&rs_dynamiclightmaps) / (LMBLOCK_HEIGHT / LM_CULL_BLOCK_H * LMBLOCK_WIDTH / LM_CULL_BLOCK_W)
						   : Atomic_LoadUInt32 (&rs_dynamiclightmaps);
	const double cpu_ms = (double)rs_cputime_us / 1000.0;
	const double gpu_ms = (double)rs_gputime_us / 1000.0;
	const double gpu_wait_ms = (double)rs_gpuwaittime_us / 1000.0;
	rs_display_numlines = 0;
	if (r_pos.value)
		Con_Printf (
			"x %i y %i z %i (pitch %i yaw %i roll %i)\n", (int)cl.entities[cl.viewentity].origin[0], (int)cl.entities[cl.viewentity].origin[1],
			(int)cl.entities[cl.viewentity].origin[2], (int)cl.viewangles[PITCH], (int)cl.viewangles[YAW], (int)cl.viewangles[ROLL]);
	else if (scr_speeds.value)
	{
		q_snprintf (rs_display_lines[0], sizeof (rs_display_lines[0]), "cpu%6.2f gpu%6.2f wait%6.2f ms", cpu_ms, gpu_ms, gpu_wait_ms);
		if (scr_speeds.value == 2)
		{
			q_snprintf (
				rs_display_lines[1], sizeof (rs_display_lines[1]), "%4u/%u wpoly %4u/%u epoly", rs_brushpolys, rs_brushpasses, rs_aliaspolys, rs_aliaspasses);
			q_snprintf (rs_display_lines[2], sizeof (rs_display_lines[2]), "%5.3g lmap %4u skypoly", lms, rs_skypolys);
			rs_display_numlines = 3;
		}
		else
		{
			q_snprintf (rs_display_lines[1], sizeof (rs_display_lines[1]), "%4u wpoly %4u epoly %5.3g lmap", rs_brushpolys, rs_aliaspolys, lms);
			rs_display_numlines = 2;
		}
	}
	// johnfitz
}

/*
================
R_RenderView
================
*/
void R_RenderView (
	qboolean use_tasks, task_handle_t begin_rendering_task, task_handle_t setup_frame_task, task_handle_t draw_done_task, task_handle_t draw_gui_task)
{
	static qboolean stats_ready;

	indirect = r_indirect.value && indirect_ready && r_gpulightmapupdate.value && !scr_speeds.value;

	if (!cl.worldmodel)
		Sys_Error ("R_RenderView: NULL worldmodel");
	R_PrepareMeshlets ();

	if (scr_speeds.value)
		rs_frame_starttime = Sys_DoubleTime ();

	if (use_tasks && (r_pos.value || stats_ready))
		R_PrintStats (); // stats and frame times of the last completed frame

	if (scr_speeds.value)
	{
		// johnfitz -- rendering statistics
		Atomic_StoreUInt32 (&rs_brushpolys, 0u);
		Atomic_StoreUInt32 (&rs_aliaspolys, 0u);
		Atomic_StoreUInt32 (&rs_skypolys, 0u);
		Atomic_StoreUInt32 (&rs_particles, 0u);
		Atomic_StoreUInt32 (&rs_fogpolys, 0u);
		Atomic_StoreUInt32 (&rs_dynamiclightmaps, 0u);
		Atomic_StoreUInt32 (&rs_aliaspasses, 0u);
		Atomic_StoreUInt32 (&rs_brushpasses, 0u);
		stats_ready = true;
	}
	else
		stats_ready = false;

	if (use_tasks)
	{
		task_handle_t before_mark = Task_AllocateAndAssignFunc (R_SetupViewBeforeMark, NULL, 0);
		Task_AddDependency (setup_frame_task, before_mark);
		if (draw_gui_task != INVALID_TASK_HANDLE)
			Task_AddDependency (before_mark, draw_gui_task);

		task_handle_t store_efrags = INVALID_TASK_HANDLE;
		task_handle_t cull_surfaces = INVALID_TASK_HANDLE;
		task_handle_t chain_surfaces = INVALID_TASK_HANDLE;
		R_MarkSurfaces (use_tasks, before_mark, &store_efrags, &cull_surfaces, &chain_surfaces);

		task_handle_t update_warp_textures = Task_AllocateAndAssignFunc ((task_func_t)R_UpdateWarpTextures, NULL, 0);
		Task_AddDependency (cull_surfaces, update_warp_textures);
		Task_AddDependency (begin_rendering_task, update_warp_textures);
		Task_AddDependency (update_warp_textures, draw_done_task);

		task_handle_t draw_world_task = Task_AllocateAndAssignIndexedFunc (R_DrawWorldTask, NUM_WORLD_CBX, &use_tasks, sizeof (use_tasks));
		task_handle_t capture_task = INVALID_TASK_HANDLE;
		if (r_radiance.value > 0 && (R_RadianceResolutionDivisor () > 1 || r_radiance_deferred.value > 0)) {
			bool task_mode = true;
			capture_task = Task_AllocateAndAssignFunc (RCExperimentalCaptureBegin, &task_mode, sizeof (task_mode));
			Task_AddDependency (begin_rendering_task, capture_task);
			Task_AddDependency (capture_task, draw_world_task);
		}
		if (indirect)
			Task_AddDependency (before_mark, draw_world_task);
		else
			Task_AddDependency (chain_surfaces, draw_world_task);
		Task_AddDependency (begin_rendering_task, draw_world_task);
		Task_AddDependency (draw_world_task, draw_done_task);

		task_handle_t sort_transparents = Task_AllocateAndAssignFunc (R_SortAlphaEntitiesTask, NULL, 0);
		Task_AddDependency (store_efrags, sort_transparents);

		task_handle_t draw_sky_task = Task_AllocateAndAssignFunc (R_DrawSkyTask, NULL, 0);
		Task_AddDependency (store_efrags, draw_sky_task);
		Task_AddDependency (chain_surfaces, draw_sky_task);
		Task_AddDependency (begin_rendering_task, draw_sky_task);
		if (capture_task != INVALID_TASK_HANDLE) Task_AddDependency (capture_task, draw_sky_task);
		Task_AddDependency (draw_sky_task, draw_done_task);

		task_handle_t draw_water_task = Task_AllocateAndAssignFunc (R_DrawWaterTask, NULL, 0);
		Task_AddDependency (chain_surfaces, draw_water_task);
		Task_AddDependency (begin_rendering_task, draw_water_task);
		Task_AddDependency (draw_water_task, draw_done_task);

		task_handle_t draw_view_model_task = Task_AllocateAndAssignFunc (R_DrawViewModelTask, NULL, 0);
		Task_AddDependency (before_mark, draw_view_model_task);
		Task_AddDependency (begin_rendering_task, draw_view_model_task);
		Task_AddDependency (draw_view_model_task, draw_done_task);

		Atomic_StoreUInt32 (&next_visedict, 0u);
		if (r_ssao.value > 0 && !vulkan_globals.ssao_broken)
		{
			task_handle_t draw_ssao_task = Task_AllocateAndAssignFunc (R_DrawSSAOTask, NULL, 0);
			Task_AddDependency (before_mark, draw_ssao_task);
			Task_AddDependency (begin_rendering_task, draw_ssao_task);
			Task_AddDependency (draw_ssao_task, draw_done_task);
			Task_Submit (draw_ssao_task);
		}

		task_handle_t draw_entities_task = Task_AllocateAndAssignIndexedFunc (R_DrawEntitiesTask, NUM_ENTITIES_CBX, &use_tasks, sizeof (use_tasks));
		Task_AddDependency (store_efrags, draw_entities_task);
		Task_AddDependency (begin_rendering_task, draw_entities_task);
		if (capture_task != INVALID_TASK_HANDLE) Task_AddDependency (capture_task, draw_entities_task);

		task_handle_t draw_alpha_entities_task = Task_AllocateAndAssignIndexedFunc (R_DrawAlphaEntitiesTask, 2, &use_tasks, sizeof (use_tasks));
		Task_AddDependency (sort_transparents, draw_alpha_entities_task);
		Task_AddDependency (begin_rendering_task, draw_alpha_entities_task);

		// dlights queued by last frame's deferred effect spawns; must run before
		// anything reads cl_dlights and before layout refills the queues
		task_handle_t flush_dlights_task = Task_AllocateAndAssignFunc (PScript_FlushDlightsTask, NULL, 0);
		Task_AddDependency (flush_dlights_task, draw_view_model_task);
		Task_AddDependency (flush_dlights_task, draw_entities_task);
		Task_AddDependency (flush_dlights_task, draw_alpha_entities_task);

		/* Publish one immutable radiance frame after slot reuse and scene/light
		 * collection, before any draw worker can select its pipeline. */
		task_handle_t prepare_radiance = INVALID_TASK_HANDLE;
		if (r_radiance.value > 0)
		{
			prepare_radiance = Task_AllocateAndAssignFunc (GL_RadiancePrepareTask, NULL, 0);
			Task_AddDependency (begin_rendering_task, prepare_radiance);
			Task_AddDependency (before_mark, prepare_radiance);
			Task_AddDependency (store_efrags, prepare_radiance);
			Task_AddDependency (flush_dlights_task, prepare_radiance);
			/* Capture eligibility reads this frame's published Radiance state. */
			if (capture_task != INVALID_TASK_HANDLE)
				Task_AddDependency (prepare_radiance, capture_task);
			Task_AddDependency (prepare_radiance, draw_world_task);
			Task_AddDependency (prepare_radiance, draw_water_task);
			Task_AddDependency (prepare_radiance, draw_sky_task);
			Task_AddDependency (prepare_radiance, draw_view_model_task);
			Task_AddDependency (prepare_radiance, draw_entities_task);
			Task_AddDependency (prepare_radiance, draw_alpha_entities_task);
			/* Creation and material extraction touch renderer-wide pipeline and
			 * texture state, so finish them before other recording or updates. */
			Task_AddDependency (prepare_radiance, update_warp_textures);
			Task_AddDependency (prepare_radiance, sort_transparents);
			if (draw_gui_task != INVALID_TASK_HANDLE)
				Task_AddDependency (prepare_radiance, draw_gui_task);
		}

		/* Frustum, light state, and this frame's fenced GPU buffers must all be
		 * ready before preparing instance data. Draws only consume that data
		 * after preparation has completed. */
		task_handle_t prepare_ecs_gpu = INVALID_TASK_HANDLE;
		task_handle_t fill_ecs_gpu = INVALID_TASK_HANDLE;
		if (R_ECSGPUShouldPrepare ())
		{
			prepare_ecs_gpu = Task_AllocateAndAssignFunc (R_PrepareECSVisualGPU, NULL, 0);
			fill_ecs_gpu = Task_AllocateAndAssignIndexedFunc (R_FillECSVisualGPU, NUM_ENTITIES_CBX, NULL, 0);
			Task_AddDependency (before_mark, prepare_ecs_gpu);
			Task_AddDependency (store_efrags, prepare_ecs_gpu);
			Task_AddDependency (begin_rendering_task, prepare_ecs_gpu);
			Task_AddDependency (flush_dlights_task, prepare_ecs_gpu);
			Task_AddDependency (prepare_ecs_gpu, fill_ecs_gpu);
			Task_AddDependency (fill_ecs_gpu, draw_entities_task);
		}

		task_handle_t update_particles_task = Task_Allocate ();
		task_handle_t update_particles_setup_task = Task_AllocateAndAssignFunc (R_SetupParticleWorkTask, &update_particles_task, sizeof (update_particles_task));
		Task_AddDependency (before_mark, update_particles_setup_task);

		Task_AddDependency (update_particles_setup_task, update_particles_task);

		// layout is the first task that writes the double buffered vertex/index buffers, it
		// must wait for begin_rendering so the GPU is done reading them from two frames ago
		task_handle_t emit_particles_task = Task_Allocate ();
		task_handle_t layout_particles_task = Task_AllocateAndAssignFunc (R_LayoutParticleWorkTask, &emit_particles_task, sizeof (emit_particles_task));
		Task_AddDependency (update_particles_task, layout_particles_task);
		Task_AddDependency (begin_rendering_task, layout_particles_task);
		Task_AddDependency (flush_dlights_task, layout_particles_task);

		Task_AddDependency (layout_particles_task, emit_particles_task);

		task_handle_t draw_particles_task = Task_AllocateAndAssignFunc (R_DrawParticlesTask, NULL, 0);
		Task_AddDependency (before_mark, draw_particles_task);
		Task_AddDependency (emit_particles_task, draw_particles_task);
		Task_AddDependency (begin_rendering_task, draw_particles_task);
		/* The sun in the air asks the radiance scene where the sun reaches: it
		 * must be prepared, as it is for the world, before it is drawn. */
		if (prepare_radiance != INVALID_TASK_HANDLE)
			Task_AddDependency (prepare_radiance, draw_particles_task);
		Task_AddDependency (draw_particles_task, draw_done_task);

		task_handle_t build_tlas_task = Task_AllocateAndAssignFunc (R_BuildTopLevelAccelerationStructure, NULL, 0);
		Task_AddDependency (store_efrags, build_tlas_task);
		Task_AddDependency (begin_rendering_task, build_tlas_task);
		Task_AddDependency (build_tlas_task, draw_done_task);

		task_handle_t update_lightmaps_task = Task_AllocateAndAssignFunc (R_UpdateLightmapsAndIndirect, NULL, 0);
		Task_AddDependency (cull_surfaces, update_lightmaps_task);
		Task_AddDependency (draw_entities_task, update_lightmaps_task);
		Task_AddDependency (draw_alpha_entities_task, update_lightmaps_task);
		Task_AddDependency (flush_dlights_task, update_lightmaps_task);
		Task_AddDependency (update_lightmaps_task, draw_done_task);

		if (r_showtris.value)
		{
			if (!indirect)
				Task_AddDependency (chain_surfaces, draw_view_model_task);

			Task_AddDependency (draw_entities_task, draw_view_model_task);		 // not dependent, but mutually exclusive
			Task_AddDependency (draw_alpha_entities_task, draw_view_model_task); // not dependent, but mutually exclusive

			Task_AddDependency (draw_particles_task, draw_view_model_task); // only scriptable particles are dependent
		}

		task_handle_t tasks[] = {
			before_mark,		   store_efrags,		  update_warp_textures, draw_world_task,		  sort_transparents,  draw_sky_task,
			draw_water_task,	   draw_view_model_task,  draw_entities_task,	draw_alpha_entities_task, flush_dlights_task, update_particles_setup_task,
			layout_particles_task, draw_particles_task, build_tlas_task, update_lightmaps_task};
		Tasks_Submit ((sizeof (tasks) / sizeof (task_handle_t)), tasks);
		if (capture_task != INVALID_TASK_HANDLE) Task_Submit (capture_task);
		if (prepare_radiance != INVALID_TASK_HANDLE)
			Task_Submit (prepare_radiance);
		if (prepare_ecs_gpu != INVALID_TASK_HANDLE)
		{
			Task_Submit (prepare_ecs_gpu);
			Task_Submit (fill_ecs_gpu);
		}
		if (cull_surfaces != chain_surfaces)
		{
			Task_Submit (cull_surfaces);
			Task_Submit (chain_surfaces);
		}
	}
	else
	{
		R_DisableECSVisualGPU ();
		R_ECSGPUReset ();
		R_SetupViewBeforeMark (NULL);
		R_MarkSurfaces (use_tasks, INVALID_TASK_HANDLE, NULL, NULL, NULL); // johnfitz -- create texture chains from PVS
		PScript_FlushDlightsTask (NULL);
		if (r_radiance.value > 0)
			GL_RadiancePrepareTask (NULL);
		R_UpdateWarpTextures (NULL);
		if (r_radiance.value > 0 && (R_RadianceResolutionDivisor () > 1 || r_radiance_deferred.value > 0)) { bool task_mode=false; RCExperimentalCaptureBegin (&task_mode); }
		R_DrawWorldTask (0, NULL);
		R_DrawSkyTask (NULL);
		R_DrawWaterTask (NULL);
		R_DrawEntitiesTask (0, NULL);
		if (r_ssao.value > 0 && !vulkan_globals.ssao_broken)
			R_DrawSSAOTask (NULL);
		R_SortAlphaEntitiesTask (NULL);
		R_DrawAlphaEntitiesTask (0, NULL);
		PScript_UpdateParticlesSetupTask (NULL);
		for (int pi = 0; pi < q_max (Tasks_NumWorkers (), 1); pi++)
			PScript_UpdateParticlesTask (pi, NULL);
		PScript_LayoutParticlesTask (NULL);
		for (int pi = 0; pi < q_max (Tasks_NumWorkers (), 1); pi++)
			PScript_EmitParticlesTask (pi, NULL);
		R_DrawParticlesTask (NULL);
		R_DrawViewModelTask (NULL);
		if (r_gpulightmapupdate.value)
		{
			R_BuildTopLevelAccelerationStructure (NULL);
			R_UpdateLightmapsAndIndirect (NULL);
		}
		R_PrintStats ();
	}
	if (r_screenshot_after.value > 0)
	{
		static int frames;
		if (++frames >= (int)r_screenshot_after.value)
		{
			frames = 0;
			Cvar_SetValueQuick (&r_screenshot_after, 0);
			Cbuf_AddText ("screenshot\n");
		}
	}
}
