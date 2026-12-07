/* Frame ownership for the optional world-space radiance renderer. */
#include "quakedef.h"
#include "radiance_runtime.h"
#include "radiance_receiver_capture.h"
#include "radiance_coordinator.h"
#include "radiance_scene_collect.h"
#include "radiance_scene_alias.h"
#include "radiance_receiver_vulkan.h"
#include "radiance_graphics.h"
#include "radiance_receiver_experimental.h"
#include "radiance_split.h"
#include "radiance_materials_quake.h"
#include "openpbr.h"

#include <float.h>
#include <math.h>
#include <string.h>

typedef struct
{
	rc_scene_collect_t scene;
	rc_scene_ecs_batch_t ecs_batch;
	radiance_coordinator_t lights;
	rc_sparse_t *sparse;
	rc_vulkan_t cascades;
	rc_receiver_vk_t receiver;
	rc_graphics_t graphics[2];
	bool graphics_attempted[2];
	rc_scheduler_t scheduler;
	rc_budget_t budget;
	rc_sparse_refresh_work_t refresh[DOUBLE_BUFFERED];
	bool refresh_reserved[DOUBLE_BUFFERED];
	radiance_light_t *previous_lights;
	float *previous_dynamic_radius;
	entity_t **occluder_candidates;
	uint32_t occluder_candidate_capacity;
	size_t previous_light_count;
	float previous_sky[8], previous_gains[4];
	uint64_t previous_atlas_revision, frame_serial;
	bool light_history, fine_grid_disabled, sky_portal, previous_sky_portals_only;
	VkQueryPool queries;
	uint64_t timestamp_mask;
	bool timestamps_written[DOUBLE_BUFFERED];
	bool pending[DOUBLE_BUFFERED], attempted[DOUBLE_BUFFERED], initialized, failed, map_dirty;
	unsigned transmission_epoch; /* OpenPBR_TransmissionEpoch of the extracted geometry */
	VkCommandBuffer commands[DOUBLE_BUFFERED];
	const qmodel_t *world;
	double gpu_ms;
	bool timing_available;
	float spacing_attempted;
	/* Near/probe-volume texture residency. near_materials holds material ids
	 * whose geometry is within near_radius of the camera; their textures are
	 * asked for at mips that fall off with distance. */
	uint32_t *near_materials;
	float *near_distance;
	uint8_t *near_mask;
	size_t near_capacity, near_count;
	float near_center[3], near_radius;
	uint64_t near_generation, near_frame;
	/* PVS shadow-ray culling (RCPVS_*), cached per map and grid. */
	struct
	{
		const qmodel_t *world;
		radiance_light_grid_t grid;
		float radius;
		bool usable;
		int leafs, bytes;               /* PVS rows cover leafs 1..leafs */
		uint8_t **cells;               /* per grid cell: union row, lazily built */
		size_t cell_count;
		int *liquids, liquid_count;    /* liquid leaf numbers (1-based) */
		uint8_t *liquid_reach;         /* per liquid leaf: row of everything a ray entering or leaving it can reach */
		int *liquid_triggers, *liquid_trigger_first; /* per liquid leaf: leafs whose visibility lets a ray enter it */
		uint64_t generation;
		size_t hidden_entries, entries;
	} pvs;
} radiance_engine_t;

static radiance_engine_t rc_engine;

bool R_RadianceGeometryCounts (uint32_t counts[4])
{
	if (!counts) return false;
	memset (counts, 0, 4 * sizeof (*counts));
	if (!R_RadianceActive () || !rc_engine.initialized || !rc_engine.scene.scene_prepared ||
		rc_engine.world != cl.worldmodel) return false;
	counts[0] = rc_engine.scene.runtime.scene.triangle_count;
	counts[1] = rc_engine.scene.runtime.static_scene.triangle_count;
	counts[2] = rc_engine.scene.runtime.base_scene.triangle_count;
	counts[3] = rc_engine.world && rc_engine.world->static_models ? rc_engine.world->static_models->triangle_count : 0;
	return true;
}

/* The scene's ray-tracing set and the layout it belongs to, for a pass that
 * traces the world itself (god-ray light shafts). False where the ray-traced
 * scene is not up this frame. */
bool R_RadianceSceneTrace (VkDescriptorSet *set, VkDescriptorSetLayout *layout)
{
	if (!set || !layout) return false;
	if (!rc_engine.initialized || !rc_engine.scene.scene_prepared ||
		rc_engine.world != cl.worldmodel || !cl.worldmodel || !rc_engine.scene.scene_gpu.hardware_layout) return false;
	const uint32_t frame = rc_engine.scene.scene_gpu.frames ? (uint32_t)GL_RenderFrameSlot () % rc_engine.scene.scene_gpu.frames : 0;
	VkDescriptorSet descriptor = RCSceneVk_Descriptor (&rc_engine.scene.scene_gpu, frame, true);
	if (!descriptor) return false;
	*set = descriptor;
	*layout = rc_engine.scene.scene_gpu.hardware_layout;
	return true;
}

/* The map's sun: the direction toward it, and its colour (brightness included),
 * from the strongest directional light. False when the map has no sun. */
qboolean R_RadianceSun (float toward[3], float color[3])
{
	if (!rc_engine.previous_lights) return false;
	const size_t count = rc_engine.previous_light_count;
	for (size_t i = 0; i < count; ++i)
	{
		const radiance_light_t *light = &rc_engine.previous_lights[i];
		if (light->metadata[0] != RADIANCE_LIGHT_DIRECTIONAL) continue;
		/* direction_cone is the way the light travels; the sun is the other way. */
		toward[0] = -light->direction_cone[0];
		toward[1] = -light->direction_cone[1];
		toward[2] = -light->direction_cone[2];
		const float strength = light->color_intensity[3];
		color[0] = light->color_intensity[0] * strength;
		color[1] = light->color_intensity[1] * strength;
		color[2] = light->color_intensity[2] * strength;
		return true;
	}
	return false;
}

bool R_RadianceExperimentalBindings(uint32_t slot, rc_experimental_bindings_t *out)
{
	const radiance_engine_t *e=&rc_engine;
	const rc_graphics_t *graphics=RCGraphics_Frame();
	if (!out || !e->initialized || slot>=DOUBLE_BUFFERED || !e->pending[slot] || !graphics) return false;
	VkDescriptorSetLayout layout=graphics->hardware ? e->receiver.hardware_layout : e->receiver.software_layout;
	rc_experimental_bindings_t result={.graphics=layout,.cascade=e->cascades.cascade_layout,.lighting=e->scene.inputs.layout,
		.cascade_set=RCGraphics_FrameDescriptor(),.lighting_set=RadianceInputs_Descriptor(&e->scene.inputs,slot),
		.hardware=graphics->hardware};
	if (!result.graphics || !result.cascade || !result.lighting || !result.cascade_set || !result.lighting_set) return false;
	*out=result; return true;
}

static void RCFrame_ClearPublication (const char *reason)
{
	RCGraphics_SetFrame (NULL, VK_NULL_HANDLE);
	R_RadianceReset (reason);
}

/* Radiance rays read materials that may never be drawn, so the texture
 * streamer's draw-size hints cannot keep them resident. Ask for the near
 * probe volume's materials explicitly each frame: the closest get full mips,
 * and the wanted size falls to the floor at the volume's edge. Rebuild the
 * material set only when the camera moves or the scene changes. */
static void RCFrame_WantNearMaterials (radiance_engine_t *e, const float camera[3])
{
	if (!e || !camera || !e->near_radius) return;
	const size_t count = e->scene.materials.count;
	const rc_scene_t *scene = &e->scene.runtime.scene;
	if (!count || count > RC_BINDLESS_MATERIALS || !scene->triangles) return;
	const float radius = e->near_radius;
	const float dx = camera[0] - e->near_center[0];
	const float dy = camera[1] - e->near_center[1];
	const float dz = camera[2] - e->near_center[2];
	const bool moved = dx * dx + dy * dy + dz * dz > radius * radius * 0.0625f;
	const bool refresh = !e->near_mask || e->near_capacity < count || e->near_generation != e->scene.generation ||
		(moved && e->frame_serial - e->near_frame >= 4);
	if (refresh)
	{
		if (e->near_capacity < count)
		{
			uint32_t *materials = realloc (e->near_materials, count * sizeof (*materials));
			if (!materials) return;
			e->near_materials = materials;
			float *distance = realloc (e->near_distance, count * sizeof (*distance));
			if (!distance) return;
			e->near_distance = distance;
			uint8_t *mask = realloc (e->near_mask, count * sizeof (*mask));
			if (!mask) return;
			e->near_mask = mask;
			e->near_capacity = count;
		}
		memset (e->near_mask, 0, count);
		for (size_t i = 0; i < count; ++i) e->near_distance[i] = FLT_MAX;
		e->near_count = 0;
		const float reach = radius;
		for (uint32_t t = 0; t < scene->triangle_count; ++t)
		{
			const rc_scene_triangle_t *triangle = &scene->triangles[t];
			if (triangle->metadata[1] & RC_SCENE_SKY) continue;
			const uint32_t material = triangle->metadata[0];
			if (material >= count) continue;
			const float cx = (triangle->position[0][0] + triangle->position[1][0] + triangle->position[2][0]) / 3.0f;
			const float cy = (triangle->position[0][1] + triangle->position[1][1] + triangle->position[2][1]) / 3.0f;
			const float cz = (triangle->position[0][2] + triangle->position[1][2] + triangle->position[2][2]) / 3.0f;
			const float ox = cx - camera[0], oy = cy - camera[1], oz = cz - camera[2];
			const float centre2 = ox * ox + oy * oy + oz * oz;
			/* A large triangle can cover the camera even when its centre is far. */
			float extent2 = 0.0f;
			for (int v = 0; v < 3; ++v)
			{
				const float vx = triangle->position[v][0] - cx, vy = triangle->position[v][1] - cy, vz = triangle->position[v][2] - cz;
				const float d2 = vx * vx + vy * vy + vz * vz;
				if (d2 > extent2) extent2 = d2;
			}
			const float extent = sqrtf (extent2);
			if (centre2 > (reach + extent) * (reach + extent)) continue;
			const float distance = sqrtf (centre2) - extent;
			const float clamped = distance > 0.0f ? distance : 0.0f;
			if (clamped < e->near_distance[material]) e->near_distance[material] = clamped;
		}
		for (size_t i = 0; i < count; ++i)
			if (e->near_distance[i] < FLT_MAX)
			{
				e->near_mask[i] = 1;
				e->near_materials[e->near_count++] = (uint32_t)i;
			}
		e->near_center[0] = camera[0]; e->near_center[1] = camera[1]; e->near_center[2] = camera[2];
		e->near_generation = e->scene.generation;
		e->near_frame = e->frame_serial;
	}
	for (size_t k = 0; k < e->near_count; ++k)
	{
		const uint32_t material = e->near_materials[k];
		const gltexture_t *albedo = NULL, *emission = NULL;
		RadianceQuakeMaterials_Views (&e->scene.materials.entries[material], &albedo, &emission);
		float falloff = 1.0f - e->near_distance[material] / radius;
		if (falloff < 0.0f) falloff = 0.0f; else if (falloff > 1.0f) falloff = 1.0f;
		if (albedo)
		{
			float texels = 64.0f + ((float)albedo->width - 64.0f) * falloff;
			if (texels < 64.0f) texels = 64.0f;
			TexMgr_Want ((gltexture_t *)albedo, texels);
		}
		if (emission)
		{
			float texels = 64.0f + ((float)emission->width - 64.0f) * falloff;
			if (texels < 64.0f) texels = 64.0f;
			TexMgr_Want ((gltexture_t *)emission, texels);
		}
	}
}

bool R_RadianceFrameApplySpacing (void)
{
	/* Called on the main thread before this frame's recording tasks exist. */
	assert (!Tasks_IsWorker ());
	radiance_engine_t *e=&rc_engine;
	if (r_radiance.value<=0 || !e->initialized || !e->sparse)
	{ e->spacing_attempted=0; return true; }
	const float requested=RC_ReceiverSpacing (r_radiance_probe_spacing.value);
	const rc_layout_t *current=RC_SparseLayout (e->sparse);
	if (current && current->levels[0].origin_spacing[3]==requested)
	{ e->spacing_attempted=0; return true; }
	/* Retrying an allocation failure every frame would stall ordinary play.
	 * Selecting the active spacing, or disabling Radiance, permits a retry. */
	if (e->spacing_attempted==requested) return false;
	e->spacing_attempted=requested;
	const uint32_t capacities[RC_CASCADE_COUNT]={512,64,8,8,8};
	rc_sparse_t *pending=RC_SparseCreate (32,2,requested,requested*2.0f,capacities);
	const rc_layout_t *layout=RC_SparseLayout (pending);
	uint32_t table_count=0;
	const uint32_t *table=RC_SparseTable (pending,&table_count);
	if (!layout || !table || layout->record_count!=e->cascades.record_count || table_count!=e->cascades.table_capacity)
	{
		RC_SparseDestroy (pending);
		Con_Printf ("Radiance: probe spacing change to %g unavailable; keeping existing probes\n",requested);
		return false;
	}
	/* Join the previous submission task and drain both GPU slots before any
	 * probe identity changes. Scene/atlas/pipelines/descriptors stay intact. */
	GL_WaitForDeviceIdle ();
	bool busy=e->cascades.recorded_commands!=VK_NULL_HANDLE;
	for (uint32_t i=0;i<DOUBLE_BUFFERED;++i) busy|=e->pending[i] || e->refresh_reserved[i];
	if (busy)
	{
		RC_SparseDestroy (pending);
		Con_Printf ("Radiance: probe spacing change deferred by unfinished recording\n");
		return false;
	}
	RCFrame_ClearPublication ("probe spacing changed");
	rc_sparse_t *previous=e->sparse;
	e->sparse=pending;
	if (layout) e->near_radius = layout->levels[0].layout[0] * layout->levels[0].origin_spacing[3] * 0.5f;
	if (!(e->near_radius > 0.0f) || !isfinite (e->near_radius)) e->near_radius = 1024.0f;
	e->near_generation = 0;
	e->cascades.needs_clear=true; /* Clear both raw and merged validity. */
	e->cascades.submitted_revision=0;
	e->cascades.submitted_dirty_mask=e->cascades.recorded_dirty_mask=0;
	e->cascades.recorded_merge_intervals=0;
	memset (e->cascades.snapshot_ready,0,sizeof(e->cascades.snapshot_ready));
	memset (e->cascades.snapshot_revision,0,sizeof(e->cascades.snapshot_revision));
	memset (e->cascades.clear_count,0,sizeof(e->cascades.clear_count));
	memset (e->cascades.work,0,sizeof(e->cascades.work));
	memset (e->refresh,0,sizeof(e->refresh));
	memset (e->timestamps_written,0,sizeof(e->timestamps_written));
	RC_SchedulerReset (&e->scheduler);
	e->light_history=false;
	e->timing_available=false;
	e->spacing_attempted=0;
	RC_SparseDestroy (previous);
	return true;
}

static void RCPVS_Free (radiance_engine_t *e);

void R_RadianceFrameShutdown (void)
{
	radiance_engine_t *e = &rc_engine;
	RCFrame_ClearPublication ("renderer resources unavailable");
	/* Caller has waited for both frame slots and the device. Graphics must go
	 * first because its pipeline layouts reference the receiver layout. */
	for (unsigned i = 0; i < 2; ++i) RCGraphics_Destroy (&e->graphics[i]);
	RCReceiverVk_Destroy (&e->receiver);
	RCVk_Destroy (&e->cascades);
	RCCollect_Destroy (&e->scene);
	RCScene_ECSBatchClear (&e->ecs_batch);
	RC_SparseDestroy (e->sparse);
	RadianceCoordinator_Clear (&e->lights);
	RCPVS_Free (e);
	RCSplit_Shutdown ();
	free (e->previous_lights);
	free (e->previous_dynamic_radius);
	free (e->occluder_candidates);
	free (e->near_materials); free (e->near_distance); free (e->near_mask);
	if (e->queries) vkDestroyQueryPool (vulkan_globals.device, e->queries, NULL);
	memset (e, 0, sizeof (*e));
}

void R_RadianceFrameNewMap (void)
{
	rc_engine.map_dirty = true;
	RCFrame_ClearPublication ("map resources not ready");
}

/* PVS shadow-ray culling. A light-grid entry is marked hidden when no leaf a
 * shadow ray could end in (the light's ray-endpoint box: soft-shadow radius or
 * emitter rectangle plus margin) is potentially visible from any leaf a ray in
 * that cell could start in. Shaders then skip its rays; it still scores for
 * soft-shadow selection, so images do not change.
 * Shadow rays pass through liquids, but maps vised without transparent water
 * treat liquid boundaries as closed. The cell union is therefore closed over
 * liquid leaves: a ray that can reach a leaf touching a liquid leaf can enter
 * it and continue to anything visible from it or from its other neighbours.
 * Touching is a bounding-box test, a superset of real adjacency. Maps with
 * world fence textures (rays pass cutout texels, vis treats them as solid)
 * and maps without vis data are not culled. */
static void RCPVS_Free (radiance_engine_t *e)
{
	if (e->pvs.cells) for (size_t i = 0; i < e->pvs.cell_count; ++i) free (e->pvs.cells[i]);
	free (e->pvs.cells); free (e->pvs.liquids); free (e->pvs.liquid_reach);
	free (e->pvs.liquid_triggers); free (e->pvs.liquid_trigger_first);
	uint64_t generation = e->pvs.generation;
	memset (&e->pvs, 0, sizeof (e->pvs));
	e->pvs.generation = generation;
}

static bool RCPVS_Liquid (int contents)
{
	return contents == CONTENTS_WATER || contents == CONTENTS_SLIME || contents == CONTENTS_LAVA;
}

/* Non-solid world leafs (1-based numbers) overlapping a box; false on overflow. */
static bool RCPVS_BoxLeafs (mnode_t *node, float mins[3], float maxs[3], int *out, int *count, int capacity)
{
	while (node->contents >= 0)
	{
		int side = BOX_ON_PLANE_SIDE (mins, maxs, node->plane);
		if (side == 3 && !RCPVS_BoxLeafs (node->children[0], mins, maxs, out, count, capacity)) return false;
		node = node->children[side == 2 ? 1 : (side == 1 ? 0 : 1)];
	}
	const mleaf_t *leaf = (const mleaf_t *)node;
	if (leaf->contents == CONTENTS_SOLID) return true;
	int number = (int)(leaf - cl.worldmodel->leafs);
	if (number < 1 || number > cl.worldmodel->numleafs) return true;
	if (*count == capacity) return false;
	out[(*count)++] = number;
	return true;
}

static void RCPVS_OrLeaf (radiance_engine_t *e, uint8_t *row, int number)
{
	const uint8_t *vis = Mod_LeafPVS (&cl.worldmodel->leafs[number], cl.worldmodel);
	for (int i = 0; i < e->pvs.bytes; ++i) row[i] |= vis[i];
	row[(number - 1) >> 3] |= (uint8_t)(1u << ((number - 1) & 7));
}

static bool RCPVS_Has (const uint8_t *row, int number) { return (row[(number - 1) >> 3] >> ((number - 1) & 7)) & 1u; }

static bool RCPVS_Boxes (const mleaf_t *a, const mleaf_t *b)
{
	for (int axis = 0; axis < 3; ++axis)
		if (a->minmaxs[axis] > b->minmaxs[3 + axis] + 8.0f || b->minmaxs[axis] > a->minmaxs[3 + axis] + 8.0f) return false;
	return true;
}

static bool RCPVS_Prepare (radiance_engine_t *e, const radiance_light_grid_t *grid, float radius)
{
	qmodel_t *world = cl.worldmodel;
	if (e->pvs.world == world && e->pvs.radius == radius && !memcmp (&e->pvs.grid, grid, sizeof (*grid))) return e->pvs.usable;
	RCPVS_Free (e);
	++e->pvs.generation;
	e->pvs.world = world; e->pvs.grid = *grid; e->pvs.radius = radius;
	if (!world || !world->visdata || world->numleafs < 1) return false;
	for (int i = 0; i < world->submodels[0].numfaces; ++i)
		if (world->surfaces[world->submodels[0].firstface + i].flags & SURF_DRAWFENCE) return false;
	e->pvs.leafs = world->numleafs; e->pvs.bytes = (world->numleafs + 31) / 8;
	e->pvs.cell_count = (size_t)grid->dimensions[0] * grid->dimensions[1] * grid->dimensions[2];
	e->pvs.cells = calloc (e->pvs.cell_count, sizeof (*e->pvs.cells));
	e->pvs.liquids = malloc (sizeof (int) * world->numleafs);
	if (!e->pvs.cells || !e->pvs.liquids) return false;
	for (int n = 1; n <= world->numleafs; ++n)
		if (RCPVS_Liquid (world->leafs[n].contents)) e->pvs.liquids[e->pvs.liquid_count++] = n;
	int liquids = e->pvs.liquid_count;
	e->pvs.liquid_reach = calloc ((size_t)liquids, e->pvs.bytes);
	e->pvs.liquid_trigger_first = malloc (sizeof (int) * (liquids + 1));
	if (liquids && (!e->pvs.liquid_reach || !e->pvs.liquid_trigger_first)) return false;
	size_t trigger_count = 0, trigger_capacity = 0;
	for (int w = 0; w < liquids; ++w)
	{
		const mleaf_t *water = &world->leafs[e->pvs.liquids[w]];
		uint8_t *reach = e->pvs.liquid_reach + (size_t)w * e->pvs.bytes;
		RCPVS_OrLeaf (e, reach, e->pvs.liquids[w]);
		e->pvs.liquid_trigger_first[w] = (int)trigger_count;
		for (int n = 1; n <= world->numleafs; ++n)
		{
			const mleaf_t *other = &world->leafs[n];
			if (other->contents == CONTENTS_SOLID || (n != e->pvs.liquids[w] && !RCPVS_Boxes (water, other))) continue;
			if (n != e->pvs.liquids[w]) RCPVS_OrLeaf (e, reach, n);
			if (trigger_count == trigger_capacity)
			{
				trigger_capacity = trigger_capacity ? trigger_capacity * 2 : 1024;
				int *grown = realloc (e->pvs.liquid_triggers, sizeof (int) * trigger_capacity);
				if (!grown) return false;
				e->pvs.liquid_triggers = grown;
			}
			e->pvs.liquid_triggers[trigger_count++] = n;
		}
	}
	if (liquids) e->pvs.liquid_trigger_first[liquids] = (int)trigger_count;
	e->pvs.usable = true;
	return true;
}

static const uint8_t *RCPVS_Cell (radiance_engine_t *e, size_t cell)
{
	if (e->pvs.cells[cell]) return e->pvs.cells[cell];
	const radiance_light_grid_t *g = &e->pvs.grid;
	uint32_t c[3] = {(uint32_t)(cell % g->dimensions[0]), (uint32_t)(cell / g->dimensions[0] % g->dimensions[1]),
		(uint32_t)(cell / ((size_t)g->dimensions[0] * g->dimensions[1]))};
	float mins[3], maxs[3];
	/* One unit covers the 0.05 ray-start offset and cell rounding. */
	for (int a = 0; a < 3; ++a)
	{
		mins[a] = g->origin[a] + c[a] * g->cell_size[a] - 1.0f;
		maxs[a] = g->origin[a] + (c[a] + 1) * g->cell_size[a] + 1.0f;
	}
	uint8_t *row = calloc (1, e->pvs.bytes);
	if (!row) return NULL;
	int leafs[1024], count = 0;
	if (!RCPVS_BoxLeafs (cl.worldmodel->nodes, mins, maxs, leafs, &count, 1024)) memset (row, 0xff, e->pvs.bytes);
	else for (int i = 0; i < count; ++i) RCPVS_OrLeaf (e, row, leafs[i]);
	/* Liquid closure; each liquid leaf is applied at most once. */
	uint8_t *applied = calloc (1, (size_t)e->pvs.liquid_count + 1);
	if (!applied) { free (row); return NULL; }
	for (bool changed = true; changed;)
	{
		changed = false;
		for (int w = 0; w < e->pvs.liquid_count; ++w)
		{
			if (applied[w]) continue;
			bool enter = false;
			for (int t = e->pvs.liquid_trigger_first[w]; t < e->pvs.liquid_trigger_first[w + 1] && !enter; ++t)
				enter = RCPVS_Has (row, e->pvs.liquid_triggers[t]);
			if (!enter) continue;
			const uint8_t *reach = e->pvs.liquid_reach + (size_t)w * e->pvs.bytes;
			for (int i = 0; i < e->pvs.bytes; ++i) row[i] |= reach[i];
			applied[w] = 1; changed = true;
		}
	}
	free (applied);
	e->pvs.cells[cell] = row;
	return row;
}

static void RCPVS_Filter (void *user, const radiance_light_grid_t *grid, const radiance_light_t *lights, size_t light_count,
	const uint32_t *offsets, uint32_t *indices, uint8_t *hidden)
{
	radiance_engine_t *e = user;
	e->pvs.hidden_entries = e->pvs.entries = 0;
	if (!e->pvs.usable || memcmp (&e->pvs.grid, grid, sizeof (*grid))) return;
	size_t cells = e->pvs.cell_count;
	e->pvs.entries = offsets[cells];
	/* Endpoint leafs of every light; lists of 64 or more are never hidden. */
	enum { ENDPOINT_LEAFS = 64 };
	int *endpoints = malloc (sizeof (int) * ENDPOINT_LEAFS * light_count);
	uint8_t *counts = malloc (light_count ? light_count : 1);
	if (!endpoints || !counts) { free (endpoints); free (counts); return; }
	for (size_t i = 0; i < light_count; ++i)
	{
		const radiance_light_t *l = &lights[i];
		counts[i] = 0xff;
		float r;
		if (l->metadata[0] == RADIANCE_LIGHT_DIRECTIONAL) continue;
		if (l->metadata[0] == RADIANCE_LIGHT_EMISSIVE)
			r = fmaxf (l->area_axis[3], 0.0f) + fmaxf (l->direction_cone[3], 0.0f) + 0.5f;
		else r = e->pvs.radius + 0.5f;
		if (!isfinite (r) || !isfinite (l->position_radius[0]) || !isfinite (l->position_radius[1]) || !isfinite (l->position_radius[2])) continue;
		float mins[3], maxs[3];
		for (int a = 0; a < 3; ++a) { mins[a] = l->position_radius[a] - r; maxs[a] = l->position_radius[a] + r; }
		int count = 0;
		if (RCPVS_BoxLeafs (cl.worldmodel->nodes, mins, maxs, endpoints + i * ENDPOINT_LEAFS, &count, ENDPOINT_LEAFS - 1) && count > 0)
			counts[i] = (uint8_t)count;
	}
	for (size_t cell = 0; cell < cells; ++cell)
	{
		const uint8_t *row = NULL;
		for (uint32_t j = offsets[cell]; j < offsets[cell + 1]; ++j)
		{
			uint32_t light = indices[j] & ~RADIANCE_GRID_HIDDEN;
			if (light >= light_count || counts[light] == 0xff) continue;
			if (!row && !(row = RCPVS_Cell (e, cell))) break;
			bool visible = false;
			for (int k = 0; k < counts[light] && !visible; ++k) visible = RCPVS_Has (row, endpoints[light * ENDPOINT_LEAFS + k]);
			if (visible) continue;
			indices[j] = light | RADIANCE_GRID_HIDDEN;
			hidden[light] = 1;
			++e->pvs.hidden_entries;
		}
	}
	free (endpoints); free (counts);
}

static bool RCPVS_VerifyAccept (const rc_scene_hit_t *hit, void *user)
{
	(void)user;
	if (hit->flags & RC_SCENE_SKY) return true;
	return !(hit->flags & (RC_SCENE_LIQUID | RC_SCENE_CUTOUT)); /* cutouts as open: finds more */
}

/* Debug: cast CPU reference rays from static-scene surface points in each
 * cell to every light marked hidden there; any unblocked ray is a wrong cull. */
void R_RadiancePVSVerify_f (void)
{
	radiance_engine_t *e = &rc_engine;
	const radiance_coordinator_t *c = &e->lights;
	const rc_scene_t *scene = &e->scene.runtime.static_scene;
	if (!c->grid_valid || !c->grid_filter || !scene->nodes) { Con_Printf ("no PVS-filtered grid\n"); return; }
	const radiance_light_grid_t *g = &c->cached_grid;
	size_t tested = 0, violations = 0;
	for (uint32_t t = 0; t < scene->triangle_count; ++t)
	{
		const rc_scene_triangle_t *tri = &scene->triangles[t];
		float e1[3], e2[3], n[3];
		for (int a = 0; a < 3; ++a) { e1[a] = tri->position[1][a] - tri->position[0][a]; e2[a] = tri->position[2][a] - tri->position[0][a]; }
		n[0] = e1[1] * e2[2] - e1[2] * e2[1]; n[1] = e1[2] * e2[0] - e1[0] * e2[2]; n[2] = e1[0] * e2[1] - e1[1] * e2[0];
		float len = sqrtf (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		/* Brush triangles wound toward their visible side only: real receivers
		 * lie on a front face, and lights behind it contribute nothing. */
		if (len < 1e-6f || (tri->metadata[1] & (RC_SCENE_SKY | RC_SCENE_LIQUID)) || !(tri->metadata[1] & RC_SCENE_ORIENTED)) continue;
		for (int a = 0; a < 3; ++a) n[a] /= len;
		static const float weights[4][3] = {{1/3.f, 1/3.f, 1/3.f}, {.8f, .1f, .1f}, {.1f, .8f, .1f}, {.1f, .1f, .8f}};
		for (int w = 0; w < 4; ++w)
		{
			float p[3]; uint32_t cell3[3] = {0, 0, 0}; bool inside = true;
			for (int a = 0; a < 3; ++a)
			{
				p[a] = weights[w][0] * tri->position[0][a] + weights[w][1] * tri->position[1][a] + weights[w][2] * tri->position[2][a];
				float f = floorf ((p[a] - g->origin[a]) / g->cell_size[a]);
				if (f < 0 || f >= g->dimensions[a]) inside = false; else cell3[a] = (uint32_t)f;
			}
			if (!inside) continue;
			size_t cell = ((size_t)cell3[2] * g->dimensions[1] + cell3[1]) * g->dimensions[0] + cell3[0];
			for (uint32_t j = c->grid_offsets[cell]; j < c->grid_offsets[cell + 1]; ++j)
			{
				if (!(c->grid_indices[j] & RADIANCE_GRID_HIDDEN)) continue;
				const radiance_light_t *l = &c->frame_lights[c->grid_indices[j] & ~RADIANCE_GRID_HIDDEN];
				float o[3], d[3], side = 0;
				for (int a = 0; a < 3; ++a) side += n[a] * (l->position_radius[a] - p[a]);
				for (int a = 0; a < 3; ++a) o[a] = p[a] + n[a] * 0.05f;
				if (side <= 0 || Mod_PointInLeaf (o, cl.worldmodel)->contents == CONTENTS_SOLID) continue;
				for (int a = 0; a < 3; ++a) d[a] = l->position_radius[a] - o[a];
				float dist = sqrtf (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
				if (dist < 0.2f) continue;
				for (int a = 0; a < 3; ++a) d[a] /= dist;
				rc_scene_hit_t hit;
				++tested;
				if (RCScene_TraceReference (scene, o, d, 0.01f, dist - 0.1f, RCPVS_VerifyAccept, NULL, &hit)) continue;
				if (violations++ < 12)
				{
					mleaf_t *pl = Mod_PointInLeaf (o, cl.worldmodel), *ll = Mod_PointInLeaf ((float *)l->position_radius, cl.worldmodel);
					Con_Printf ("unblocked: point %.1f %.1f %.1f (leaf %d contents %d) light %u type %u at %.1f %.1f %.1f (leaf %d contents %d) cell %zu\n",
						o[0], o[1], o[2], (int)(pl - cl.worldmodel->leafs), pl->contents, c->grid_indices[j] & ~RADIANCE_GRID_HIDDEN, l->metadata[0],
						l->position_radius[0], l->position_radius[1], l->position_radius[2], (int)(ll - cl.worldmodel->leafs), ll->contents, cell);
					const uint8_t *row = e->pvs.cells && cell < e->pvs.cell_count ? e->pvs.cells[cell] : NULL;
					int last = -1;
					for (float step = 0; step < dist; step += 2.0f)
					{
						float q[3] = {o[0] + d[0] * step, o[1] + d[1] * step, o[2] + d[2] * step};
						mleaf_t *ql = Mod_PointInLeaf (q, cl.worldmodel);
						int number = (int)(ql - cl.worldmodel->leafs);
						if (number == last) continue;
						last = number;
						Con_Printf ("  t=%.0f leaf %d contents %d in-union %d\n", step, number, ql->contents, row && number > 0 ? (int)RCPVS_Has (row, number) : -1);
					}
				}
			}
		}
	}
	Con_Printf ("PVS verify: %zu hidden rays tested, %zu unblocked\n", tested, violations);
}

static void RCFrame_CreateTiming (radiance_engine_t *e, VkPhysicalDevice physical)
{
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties (physical, &count, NULL);
	if (!count || vulkan_globals.gfx_queue_family_index >= count ||
		!vulkan_globals.device_properties.limits.timestampComputeAndGraphics ||
		vulkan_globals.device_properties.limits.timestampPeriod <= 0) return;
	VkQueueFamilyProperties *families = malloc ((size_t)count * sizeof (*families));
	if (!families) return;
	vkGetPhysicalDeviceQueueFamilyProperties (physical, &count, families);
	const uint32_t bits = families[vulkan_globals.gfx_queue_family_index].timestampValidBits;
	free (families);
	if (!bits) return;
	e->timestamp_mask = bits >= 64 ? UINT64_MAX : (UINT64_C (1) << bits) - 1;
	VkQueryPoolCreateInfo info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
		.queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 * DOUBLE_BUFFERED};
	if (vkCreateQueryPool (vulkan_globals.device, &info, NULL, &e->queries) != VK_SUCCESS)
		e->queries = VK_NULL_HANDLE;
}

static bool RCFrame_Create (radiance_engine_t *e)
{
	const VkPhysicalDevice physical = GL_RadiancePhysicalDevice ();
	const VkPhysicalDeviceLimits *limits = &vulkan_globals.device_properties.limits;
	const uint32_t capacities[RC_CASCADE_COUNT] = {512, 64, 8, 8, 8};
	/* Scale trace intervals with probe spacing. */
	const float probe_spacing = RC_ReceiverSpacing (r_radiance_probe_spacing.value);
	const radiance_coordinator_limits_t source_limits = {
		.max_map_lights = 16384, .max_lights = 16704,
		.max_grid_cells = 32768, .max_grid_indices = 4194304};
	/* Material atlas budget. It is a decode/pack ceiling, not a hard allocation:
	 * ordinary maps still allocate only their packed texels. */
	size_t atlas_bytes = 512u * 1024u * 1024u;
	if (isfinite (r_radiance_atlas_mb.value) && r_radiance_atlas_mb.value > 0)
	{
		const double mb = r_radiance_atlas_mb.value < 64 ? 64 : (r_radiance_atlas_mb.value > 4096 ? 4096 : r_radiance_atlas_mb.value);
		atlas_bytes = (size_t)(mb * 1024.0 * 1024.0);
	}
	if (!physical || !(e->previous_lights = malloc (source_limits.max_lights * sizeof (*e->previous_lights))) ||
		!(e->previous_dynamic_radius = calloc (source_limits.max_lights, sizeof (*e->previous_dynamic_radius))) ||
		!RadianceCoordinator_InitLights (&e->lights, &source_limits) ||
		!(e->sparse = RC_SparseCreate (32, 2, probe_spacing, probe_spacing * 2.0f, capacities)) ||
		!RCCollect_Create (&e->scene, physical, vulkan_globals.device, &vulkan_globals.memory_properties,
			/* Bound decoded sources and exact-texture atlas separately. This is
			 * a ceiling; ordinary maps still allocate only their packed texels. */
			limits, DOUBLE_BUFFERED, vulkan_globals.ray_query, atlas_bytes)) goto fail;
	rc_vk_shader_t sw = {(const uint32_t *)radiance_trace_sw_comp_spv, (size_t)radiance_trace_sw_comp_spv_size};
	rc_vk_shader_t rt = {(const uint32_t *)radiance_trace_rt_comp_spv, (size_t)radiance_trace_rt_comp_spv_size};
	rc_vk_shader_t merge = {(const uint32_t *)radiance_merge_comp_spv, (size_t)radiance_merge_comp_spv_size};
	if (!RCVk_Create (&e->cascades, vulkan_globals.device, &vulkan_globals.memory_properties, limits, e->sparse,
		DOUBLE_BUFFERED, e->scene.scene_gpu.software_layout, e->scene.scene_gpu.hardware_layout, e->scene.inputs.layout, sw, rt, merge, R_PipelineCache ()) ||
		!RCReceiverVk_Create (&e->receiver, vulkan_globals.device, &vulkan_globals.memory_properties, limits,
			DOUBLE_BUFFERED, e->scene.rt_available) ||
		!RC_BudgetInit (&e->budget, 256, 16384, 2048, 2.0)) goto fail;
	RC_SchedulerReset (&e->scheduler);
	{
		const rc_layout_t *layout = RC_SparseLayout (e->sparse);
		e->near_radius = layout ? layout->levels[0].layout[0] * layout->levels[0].origin_spacing[3] * 0.5f : 1024.0f;
		if (!(e->near_radius > 0.0f) || !isfinite (e->near_radius)) e->near_radius = 1024.0f;
	}
	RCFrame_CreateTiming (e, physical);
	e->map_dirty = true;
	e->initialized = true;
	return true;
fail:
	R_RadianceFrameShutdown ();
	e->failed = true;
	return false;
}

/* Compiling the other backend's full family of graphics pipelines can take
 * seconds. Create it only if it is selected or needed for fallback. */
static bool RCFrame_EnsureGraphics (radiance_engine_t *e, bool hardware)
{
	const unsigned index = hardware ? 1u : 0u;
	if (e->graphics[index].ready) return RCGraphics_EnsureCurrentVariant (&e->graphics[index]);
	if (e->graphics_attempted[index]) return false;
	e->graphics_attempted[index] = true;
	VkDescriptorSetLayout layout = hardware ? e->receiver.hardware_layout : e->receiver.software_layout;
	return layout && (!hardware || e->cascades.trace_hardware) && RCGraphics_Create (&e->graphics[index], layout, hardware);
}

static void RCFrame_ReadTiming (radiance_engine_t *e, uint32_t slot)
{
	if (!e->queries || !e->timestamps_written[slot]) return;
	struct { uint64_t value, available; } samples[2] = {{0}};
	VkResult result = vkGetQueryPoolResults (vulkan_globals.device, e->queries, slot * 2, 2,
		sizeof (samples), samples, sizeof (samples[0]), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
	if (result == VK_SUCCESS && samples[0].available && samples[1].available)
	{
		e->gpu_ms = (double)((samples[1].value - samples[0].value) & e->timestamp_mask) *
			vulkan_globals.device_properties.limits.timestampPeriod / 1000000.0;
		e->timing_available = isfinite (e->gpu_ms) && e->gpu_ms > 0;
		if (e->timing_available) RC_BudgetUpdate (&e->budget, e->gpu_ms);
	}
	e->timestamps_written[slot] = false;
}

/* The renderer's visible list includes every received network entity but only
 * PVS-visible static entities. Include the remaining client-known statics so
 * they can cast into visible geometry from outside the current PVS. */
static bool RCFrame_AssembleOccluders (radiance_engine_t *e, uint32_t *count)
{
	entity_t *batch = NULL;
	uint32_t batch_count = CL_ECSVisualBatch (&batch);
	if (cl.num_statics < 0 || cl_numvisedicts < 0 ||
		(batch_count && !batch) || (uint64_t)cl.num_statics + (uint64_t)cl_numvisedicts + batch_count > UINT32_MAX) return false;
	uint32_t needed = (uint32_t)cl.num_statics + (uint32_t)cl_numvisedicts + batch_count;
	if (needed > e->occluder_candidate_capacity)
	{
		uint32_t capacity = e->occluder_candidate_capacity ? e->occluder_candidate_capacity : 256;
		while (capacity < needed)
		{
			if (capacity > UINT32_MAX / 2) { capacity = needed; break; }
			capacity *= 2;
		}
		if ((uint64_t)capacity * sizeof (*e->occluder_candidates) > SIZE_MAX) return false;
		entity_t **storage = realloc (e->occluder_candidates, (size_t)capacity * sizeof (*storage));
		if (!storage) return false;
		e->occluder_candidates = storage;
		e->occluder_candidate_capacity = capacity;
	}
	return RCSceneRuntime_AssembleCandidates (e->occluder_candidates, e->occluder_candidate_capacity,
		cl.static_entities, (uint32_t)cl.num_statics, cl_visedicts, (uint32_t)cl_numvisedicts, count) &&
		RCSceneRuntime_AppendBatch (e->occluder_candidates, e->occluder_candidate_capacity, count, batch, batch_count);
}

static bool RCFrame_MarkReceivers (radiance_engine_t *e)
{
	if (!RC_SparseBeginFrame (e->sparse, r_origin) ||
		!RC_SparseMarkAABB (e->sparse, r_origin, r_origin, 0) ||
		!RC_SparseMarkAABB (e->sparse, cl.worldmodel->mins, cl.worldmodel->maxs, 2)) return false;
	for (int i = 0; i < cl_numvisedicts; ++i)
	{
		const entity_t *entity = cl_visedicts[i];
		if (!entity || !entity->model) continue;
		if (entity->compiled_bounds_valid)
		{
			if (!RC_SparseMarkAABB (e->sparse, entity->compiled_mins, entity->compiled_maxs, 1)) return false;
			continue;
		}
		float radius = 0, mins[3], maxs[3];
		for (int axis = 0; axis < 3; ++axis)
			radius = q_max (radius, q_max (fabsf (entity->model->rmins[axis]), fabsf (entity->model->rmaxs[axis])));
		radius *= entity->netstate.scale || entity->modelscale_override > 0 ? R_EntityModelScale (entity) : 1;
		for (int axis = 0; axis < 3; ++axis) { mins[axis] = entity->origin[axis] - radius; maxs[axis] = entity->origin[axis] + radius; }
		if (!RC_SparseMarkAABB (e->sparse, mins, maxs, 1)) return false;
	}
	entity_t *batch = NULL;
	uint32_t batch_count = CL_ECSVisualBatch (&batch);
	if (batch_count && batch)
	{
		float mins[3], maxs[3];
		for (int axis = 0; axis < 3; ++axis) mins[axis] = maxs[axis] = batch[0].origin[axis];
		float widest = 1;
		for (uint32_t i = 0; i < batch_count; ++i)
			for (int axis = 0; axis < 3; ++axis)
			{
				mins[axis] = q_min (mins[axis], batch[i].origin[axis]); maxs[axis] = q_max (maxs[axis], batch[i].origin[axis]);
				widest = q_max (widest, batch[i].stretch[axis]);
			}
		/* Expand for the instanced model, as the most stretched instance has
		 * it, rather than marking only origins. */
		float radius = 0;
		if (batch[0].model)
			for (int axis = 0; axis < 3; ++axis)
				radius = q_max (radius, q_max (fabsf (batch[0].model->rmins[axis]), fabsf (batch[0].model->rmaxs[axis])));
		radius *= widest;
		for (int axis = 0; axis < 3; ++axis) { mins[axis] -= radius; maxs[axis] += radius; }
		if (!RC_SparseMarkAABB (e->sparse, mins, maxs, 1)) return false;
	}
	return RC_SparseResolve (e->sparse);
}

static bool RCFrame_RequestLightRefresh (radiance_engine_t *e, const radiance_light_t *light)
{
	const uint32_t attenuation = light->metadata[3] & 7u;
	if (light->metadata[0] == RADIANCE_LIGHT_DIRECTIONAL ||
		((light->metadata[2] & RADIANCE_LIGHT_SOURCE_MAP) && (attenuation == 3u || attenuation == 4u)))
		return RC_SparseRequestRefresh (e->sparse, cl.worldmodel->mins, cl.worldmodel->maxs);
	float mins[3], maxs[3], radius = light->position_radius[3];
	if (light->metadata[0] == RADIANCE_LIGHT_EMISSIVE)
		radius += hypotf (light->area_axis[3], light->direction_cone[3]);
	if (!isfinite (radius) || radius < 0) return false;
	for (int axis = 0; axis < 3; ++axis)
	{ mins[axis] = light->position_radius[axis] - radius; maxs[axis] = light->position_radius[axis] + radius; }
	return RC_SparseRequestRefresh (e->sparse, mins, maxs);
}

static bool RCFrame_RefreshChanges (radiance_engine_t *e, const radiance_input_snapshot_t *sources,
	const rc_scene_collect_result_t *scene, const float old_mins[3], const float old_maxs[3], bool old_bounds, uint64_t old_hash)
{
	if (sources->light_count > e->lights.limits.max_lights) return false;
	if (e->light_history)
	{
		const size_t count = q_max (e->previous_light_count, sources->light_count);
		for (size_t i = 0; i < count; ++i)
		{
			const radiance_light_t *before = i < e->previous_light_count ? &e->previous_lights[i] : NULL;
			const radiance_light_t *after = i < sources->light_count ? &sources->lights[i] : NULL;
			if (before && after && !memcmp (before, after, sizeof (*before))) continue;
			if ((before && !RCFrame_RequestLightRefresh (e, before)) || (after && !RCFrame_RequestLightRefresh (e, after))) return false;
			/* Clear expedited transient radiance promptly when a source is removed
			 * or relocated; otherwise its last sampled bounce can persist for a
			 * full round-robin sweep after the light has gone. */
			const bool same_dynamic = before && after && (before->metadata[2] & RADIANCE_LIGHT_SOURCE_DYNAMIC) &&
				(after->metadata[2] & RADIANCE_LIGHT_SOURCE_DYNAMIC) &&
				!memcmp (before->position_radius, after->position_radius, 3 * sizeof (float));
			if (before && (before->metadata[2] & RADIANCE_LIGHT_SOURCE_DYNAMIC) && !same_dynamic)
			{
				/* Decay shrinks the last radius below the volume that was lit at
				 * its peak. Invalidate that whole former volume on removal. */
				radiance_light_t old = *before;
				old.position_radius[3] = q_max (old.position_radius[3], e->previous_dynamic_radius[i]);
				if (!RCFrame_RequestLightRefresh (e, &old) ||
					!RC_SparsePrioritizeExpiredInfluence (e->sparse, old.position_radius, old.position_radius[3] + 64.0f)) return false;
			}
			if (after && (after->metadata[2] & RADIANCE_LIGHT_SOURCE_DYNAMIC))
				e->previous_dynamic_radius[i] = same_dynamic ? q_max (e->previous_dynamic_radius[i], after->position_radius[3]) : after->position_radius[3];
			else e->previous_dynamic_radius[i] = 0;
			/* Short-lived effects can expire before a round-robin pass reaches
			 * visible receivers. Expedite a nearby affected fine brick, while
			 * keeping a fair share for the rest of the refresh queue. */
			if (after && (after->metadata[2] & RADIANCE_LIGHT_SOURCE_DYNAMIC) &&
				!RC_SparsePrioritizeInfluence (e->sparse, after->position_radius, after->position_radius[3] + 64.0f, r_origin)) return false;
		}
		/* Sky changes affect the whole transport field. Keeping the old valid
		 * samples during a budgeted refresh leaves disabled or recolored sky in
		 * both receiver lighting and recursive bounce, potentially for several
		 * sweeps. Start from runtime direct light instead and rebuild the field. */
		const bool sky_changed = Radiance_SkyLightingChanged (e->previous_sky, e->previous_sky_portals_only, &sources->parameters);
		if (sky_changed)
		{
			e->cascades.needs_clear = true;
			RC_SchedulerReset (&e->scheduler);
		}
		if (sky_changed || e->previous_gains[0] != sources->parameters.grid_origin[3] ||
			e->previous_gains[1] != sources->parameters.grid_inv_cell_size[3] ||
			e->previous_gains[2] != sources->parameters.bounce_parameters[0] ||
			e->previous_gains[3] != sources->parameters.bounce_parameters[1] ||
			e->previous_atlas_revision != e->scene.atlas_revision)
			if (!RC_SparseRequestRefresh (e->sparse, cl.worldmodel->mins, cl.worldmodel->maxs)) return false;
		if (scene->stats.rebuilt || scene->stats.refit)
		{
			float mins[3], maxs[3];
			uint64_t hash;
			bool bounds = RCSceneRuntime_DynamicBounds (&e->scene.runtime, mins, maxs, &hash);
			if (old_hash != hash || old_bounds != bounds)
			{
				if (old_bounds && !RC_SparseRequestRefresh (e->sparse, old_mins, old_maxs)) return false;
				if (bounds && !RC_SparseRequestRefresh (e->sparse, mins, maxs)) return false;
			}
		}
	}
	if (!e->light_history)
		for (size_t i = 0; i < sources->light_count; ++i)
			e->previous_dynamic_radius[i] = (sources->lights[i].metadata[2] & RADIANCE_LIGHT_SOURCE_DYNAMIC) ? sources->lights[i].position_radius[3] : 0;
	if (sources->light_count) memcpy (e->previous_lights, sources->lights, sources->light_count * sizeof (*sources->lights));
	e->previous_light_count = sources->light_count;
	memcpy (e->previous_sky, sources->parameters.sky_radiance, 4 * sizeof (float));
	memcpy (e->previous_sky + 4, sources->parameters.ground_radiance, 4 * sizeof (float));
	e->previous_sky_portals_only = (sources->parameters.counts[3] & 16u) != 0;
	e->previous_gains[0] = sources->parameters.grid_origin[3];
	e->previous_gains[1] = sources->parameters.grid_inv_cell_size[3];
	e->previous_gains[2] = sources->parameters.bounce_parameters[0];
	e->previous_gains[3] = sources->parameters.bounce_parameters[1];
	e->previous_atlas_revision = e->scene.atlas_revision;
	e->light_history = true;
	return true;
}

static bool RCFrame_TextureTransmits (const void *gltexture)
{
	return OpenPBR_TextureTransmits (gltexture);
}

static bool RCFrame_TextureShadowless (const void *gltexture)
{
	return OpenPBR_TextureShadowless (gltexture);
}

bool R_RadianceFramePrepare (uint32_t slot, VkFence fence, VkCommandBuffer commands)
{
	radiance_engine_t *e = &rc_engine;
	RCFrame_ClearPublication (r_radiance.value > 0 ? "frame resources not ready" : "disabled");
	if (r_radiance.value <= 0 || !cl.worldmodel || !commands || slot >= DOUBLE_BUFFERED || e->pending[slot]) return false;
	e->attempted[slot] = false;
	if (e->failed || (!e->initialized && !RCFrame_Create (e)))
	{
		RCFrame_ClearPublication ("unsupported device or radiance resource creation failed");
		return false;
	}
	RCFrame_ReadTiming (e, slot);
	/* Triangles carry whether their material lets light through. */
	if (e->transmission_epoch != OpenPBR_TransmissionEpoch ()) e->map_dirty = true;
	if (e->map_dirty || e->world != cl.worldmodel)
	{
		e->transmission_epoch = OpenPBR_TransmissionEpoch ();
		rc_scene_texture_transmits = RCFrame_TextureTransmits;
		rc_scene_texture_shadowless = RCFrame_TextureShadowless;
		radiance_quake_material_transmission = OpenPBR_TextureTransmission;
		radiance_quake_material_emission = OpenPBR_TextureEmission;
		const char *entities = cl.worldmodel->entities ? cl.worldmodel->entities : "";
		RCScene_ECSBatchClear (&e->ecs_batch);
		if (!RCCollect_SetWorld (&e->scene, cl.worldmodel) || !RadianceCoordinator_LoadMap (&e->lights, entities, strlen (entities)))
		{
			RCFrame_ClearPublication ("map scene or runtime light sources unavailable");
			return false;
		}
		RCCollect_SetSurfaceTemplates (&e->scene, e->lights.surface_templates, e->lights.surface_template_count);
		e->sky_portal = false;
        for (uint32_t i = 0; i < e->scene.runtime.static_scene.triangle_count; ++i)
            if (e->scene.runtime.static_scene.triangles[i].metadata[1] & RC_SCENE_SKY)
            { e->sky_portal = true; break; }
        e->world = cl.worldmodel; e->map_dirty = false;
		/* A new map may reuse the old world's model slot: drop PVS caches. */
		RCPVS_Free (e);
		e->fine_grid_disabled = false;
		e->light_history = false;
		e->cascades.needs_clear = true;
		RC_SchedulerReset (&e->scheduler);
		RCSplit_ForgetHistory ();
	}
	e->attempted[slot] = true;
	if (e->queries)
	{
		vkCmdResetQueryPool (commands, e->queries, slot * 2, 2);
		vkCmdWriteTimestamp (commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, e->queries, slot * 2);
	}
	radiance_light_grid_t coarse_grid = {.cell_size = {512, 512, 512}, .dimensions = {16, 16, 16}}, grid;
	for (int axis = 0; axis < 3; ++axis) coarse_grid.origin[axis] = floorf (r_origin[axis] / 512.0f) * 512.0f - 4096.0f;
	bool fine_grid = r_radiance_grid.value > 0 && !e->fine_grid_disabled && Radiance_PlanLightGrid (cl.worldmodel->mins, cl.worldmodel->maxs, &grid);
	if (!fine_grid) grid = coarse_grid;
	radiance_input_snapshot_t sources;
	rc_scene_collect_result_t scene;
	radiance_light_t emitters[256];
	radiance_emissive_stats_t emissive_stats;
	const char *failure = "radiance frame preparation failed";
	const bool profile = r_radiance_profile.value > 0;
	double cpu_time[7] = {0};
	if (profile) cpu_time[0] = Sys_DoubleTime ();
	bool want_hardware = (int)r_radiance_backend.value != 1 && RCFrame_EnsureGraphics (e, true);
	if (!want_hardware && !RCFrame_EnsureGraphics (e, false))
	{ failure = "radiance receiver pipelines unavailable"; goto fail; }
	if (profile) cpu_time[1] = Sys_DoubleTime ();
	float old_mins[3], old_maxs[3];
	uint64_t old_hash;
	bool old_bounds = RCSceneRuntime_DynamicBounds (&e->scene.runtime, old_mins, old_maxs, &old_hash);
	/* Collector tracks each selected alias pose/skin independently. */
	uint32_t occluder_count;
	if (!RCFrame_AssembleOccluders (e, &occluder_count))
	{ failure = "radiance occluder candidate allocation failed"; goto fail; }
	if (!RCCollect_PrepareScene (&e->scene, e->occluder_candidates, occluder_count, r_origin, 0,
		emitters, countof (emitters), &emissive_stats))
	{ failure = RCCollect_LastError (&e->scene); if (!failure) failure = "emissive scene preparation failed"; goto fail; }
	/* Keep the near probe volume's material textures at suitable mips. */
	RCFrame_WantNearMaterials (e, r_origin);
    if (e->scene.stats.base_content_changed) e->lights.surface_static_valid=false;
    if (!RadianceCoordinator_PrepareSurfaceLights (&e->lights, &e->scene.runtime.scene,
		RCSceneRuntime_BaseTriangleCount(&e->scene.runtime), &e->scene.materials, e->scene.geometry_generation))
	{ failure = "surface light preparation failed"; goto fail; }
	if (profile) cpu_time[2] = Sys_DoubleTime ();
	if (!RadianceCoordinator_SetGains (&e->lights, r_radiance_point_gain.value, r_radiance_emissive_gain.value))
	{ failure = "invalid radiance light gains"; goto fail; }
	if (!RadianceCoordinator_SetWorldGain (&e->lights, R_RadianceWorldGain ()))
	{ failure = "invalid radiance world gain"; goto fail; }
	if (!RadianceCoordinator_SetSkyGain (&e->lights, R_RadianceSkyGain ()))
	{ failure = "invalid radiance sky gain"; goto fail; }
	if (!RadianceCoordinator_SetSpotSoftness (&e->lights,
		isfinite (r_radiance_spot_softness.value) ? r_radiance_spot_softness.value : 0.5f))
	{ failure = "invalid radiance spotlight softness"; goto fail; }
	RadianceCoordinator_SetCooperative (&e->lights, cl.maxclients > 1 && cl.gametype == GAME_COOP);
	RadianceCoordinator_SetViewOrigin (&e->lights, r_refdef.vieworg);
	{
		float shadow[4];
		R_RadianceShadowParameters (shadow);
		/* As far as the largest source reaches: the setting's, or a light's own. */
		bool pvs = r_radiance_shadow_pvs.value > 0 && fine_grid && RCPVS_Prepare (e, &grid, fmaxf (shadow[1], e->lights.map_stats.largest_light_size));
		RadianceCoordinator_SetGridFilter (&e->lights, pvs ? RCPVS_Filter : NULL, e, e->pvs.generation);
	}
	if (!RadianceCoordinator_PrepareLightsWithEmitters (&e->lights, d_lightstylevalue, MAX_LIGHTSTYLES, cl_dlights, MAX_DLIGHTS,
		cl.time, &grid, emitters, emissive_stats.emitted_lights, &sources))
	{
		/* Dense/unbounded-light maps may exceed the index or allocation limit.
		 * Use the prior conservative grid for this map without retrying the
		 * expensive failed build every frame. */
		if (!fine_grid) { failure = "runtime light snapshot failed"; goto fail; }
		e->fine_grid_disabled = true;
		fine_grid = false; grid = coarse_grid;
		if (!RadianceCoordinator_PrepareLightsWithEmitters (&e->lights, d_lightstylevalue, MAX_LIGHTSTYLES, cl_dlights, MAX_DLIGHTS,
			cl.time, &grid, emitters, emissive_stats.emitted_lights, &sources))
		{ failure = "runtime light snapshot failed"; goto fail; }
	}
	float sky_color[3];
	/* What a sky's texture gives is held to all of it; the sky's own setting comes after that, and is not. */
	bool fallback_sky = Sky_GetRadianceColor (sky_color) &&
		Radiance_ApplyBoostedSkyFallback (&e->lights.map_stats, e->sky_portal, sky_color,
			r_radiance_sky_fallback.value * R_RadianceWorldGain (), R_RadianceSkyGain (), sources.parameters.sky_radiance);
	if (fallback_sky) sources.parameters.counts[3] |= 16u;
	sources.parameters.receiver_filter[1] = r_radiance_checkerboard.value > 0 && R_RadianceResolutionDivisor () > 1 ? 1.0f : 0.0f;
	sources.parameters.receiver_filter[2] = r_radiance_receiver_filter.value > 0 ? 1.0f : 0.0f;
	sources.parameters.receiver_filter[3] = R_RadianceShadowFilterRadius ();
	sources.parameters.receiver_filter[0] = isfinite (r_radiance_probe_gaussian.value) ? CLAMP (0.0f, r_radiance_probe_gaussian.value, 2.0f) : 0.0f;
	/* Receiver controls do not alter source history or probe transport. */
	R_RadianceShadowParameters (sources.parameters.shadow_parameters);
	{
		/* r_radiance 2: Split Radiance Cascades produce receiver indirect light
		 * (counts.w bit 256 makes the direct pass skip the probe lookup), and
		 * need no world-space Gaussian over the old probe field. When the split
		 * pass did not record — the receiver could not capture this map's
		 * geometry, or its pipelines made nothing — keep the probe lookup, or
		 * the surfaces would have no indirect light at all. */
		const bool split = r_radiance.value >= 2;
		rc_split_params_t params = {.camera = {r_refdef.vieworg[0], r_refdef.vieworg[1], r_refdef.vieworg[2]},
			.spacing = CLAMP (0.5f, r_radiance_split_spacing.value, 256.0f), .t0 = CLAMP (0.25f, r_radiance_split_t0.value, 16.0f),
			.length_scale = 4.0f, .lod_cells = CLAMP (4.0f, r_radiance_split_lod.value, 120.0f), .ray_offset = 0.1f,
			.stride = (uint32_t)CLAMP (1, (int)r_radiance_split_stride.value, 4), .frame = (uint32_t)e->frame_serial,
			.ray_cap = (uint32_t)CLAMP (0, (int)r_radiance_split_probe_rays.value, 65536),
			.sampled_lights = r_radiance_split_hit_lights.value < 1, .bounce = r_radiance_split_bounces.value >= 2,
			.history = r_radiance_split_history.value, .enabled = split};
		RCSplit_SetParams (&params);
		const bool split_live = split && RCSplit_RecordedRecent ();
		if (split_live)
		{
			sources.parameters.counts[3] |= 256u;
			sources.parameters.receiver_filter[0] = 0.0f;
			/* The receiver filter blurs split indirect in world units, so it
			 * needs the split probe spacing rather than the probe field's, and
			 * its own strength so the two paths tune independently. */
			const float blur = R_RadianceSplitBlur ();
			sources.parameters.split_parameters[0] = CLAMP (0.5f, r_radiance_split_spacing.value, 256.0f);
			sources.parameters.split_parameters[1] = blur;
		}
	}
	sources.parameters.counts[3] |= 8u;
	if (vulkan_globals.sample_count != VK_SAMPLE_COUNT_1_BIT) sources.parameters.counts[3] |= 32u;
	if (r_radiance_debug_fallback.value > 0) sources.parameters.counts[3] |= 64u;
	/* Most scenes have no local-minimum lights, so the filters can skip that field. */
	for (size_t i = 0; i < sources.light_count; ++i)
		if ((sources.lights[i].metadata[2] & 17u) == 1u && (sources.lights[i].metadata[3] & 7u) == 4u)
		{ sources.parameters.counts[3] |= 128u; break; }
	const uint32_t quality = isfinite (r_radiance_quality.value) ? (uint32_t)CLAMP (0.0f, r_radiance_quality.value, 2.0f) : 1u;
	if (r_fullbright_cheatsafe || (r_lightmap_cheatsafe && r_fullbright.value)) sources.parameters.counts[3] |= 2u;
	sources.parameters.bounce_parameters[0] = isfinite (r_radiance_bounce_gain.value) ? q_max (0.0f, r_radiance_bounce_gain.value) : 1.0f;
	sources.parameters.bounce_parameters[1] = quality == 0 ? 1.0f : 0.0f;
	/* Receiver highlight shoulder follows the postprocess contrast setting. */
	sources.parameters.bounce_parameters[2] = isfinite (vid_contrast.value) ? CLAMP (1.0f, vid_contrast.value, 2.0f) : 1.0f;
	sources.parameters.bounce_parameters[3] = vulkan_globals.scene_hdr_active ? 2.0f : r_radiance_highlight.value > 0 ? 1.0f : 0.0f;
	for (int axis = 0; axis < 3; ++axis) sources.parameters.gi_camera_fade[axis] = r_refdef.vieworg[axis];
	sources.parameters.gi_camera_fade[3] = isfinite (r_radiance_gi_distance.value) ? q_max (0.0f, r_radiance_gi_distance.value) : 0.0f;
	sources.parameters.gi_parameters[0] = isfinite (r_radiance_gi_normal_bias.value) ? CLAMP (0.0f, r_radiance_gi_normal_bias.value, 1.0f) : 0.0f;
	sources.parameters.gi_parameters[1] = isfinite (r_radiance_water_shadow_scale.value) ? CLAMP (1.0f, r_radiance_water_shadow_scale.value, 16.0f) : 1.0f;
	/* Receiver tokens identify liquid texels; floats hold these values exactly. */
	sources.parameters.gi_parameters[2] = (float)(1 + (NUM_WORLD_CBX + NUM_ENTITIES_CBX) * RC_EXPERIMENTAL_CAPTURE_CAPACITY);
	sources.parameters.gi_parameters[3] = sources.parameters.gi_parameters[2] + (float)(RC_EXPERIMENTAL_CAPTURE_CAPACITY - 1);
	sources.parameters.ambient_parameters[0] = isfinite (r_radiance_sky_ambient.value) ? q_max (r_radiance_sky_ambient.value, 0.0f) : 1.0f;
	sources.parameters.ambient_parameters[1] = isfinite (r_openpbr_reflection.value) ? q_max (r_openpbr_reflection.value, 0.0f) : 1.0f;
	sources.parameters.ambient_parameters[2] = isfinite (r_openpbr_specular_gain.value) ? q_max (r_openpbr_specular_gain.value, 0.0f) : 1.0f;
	sources.parameters.ambient_parameters[3] = isfinite (r_openpbr_emissive_reflection.value) ? q_max (r_openpbr_emissive_reflection.value, 0.0f) : 0.5f;
	sources.parameters.reflection_parameters[0] = isfinite (r_openpbr_reflection_opacity.value) ? CLAMP (0.0f, r_openpbr_reflection_opacity.value, 1.0f) : 1.0f;
	sources.parameters.reflection_parameters[1] = isfinite (r_openpbr_specular_shadows.value) ? CLAMP (0.0f, r_openpbr_specular_shadows.value, 1.0f) : 1.0f;
	sources.parameters.reflection_parameters[2] = isfinite (r_openpbr_specular_raytrace.value) ? q_max (r_openpbr_specular_raytrace.value, 0.0f) : 1.0f;
	sources.parameters.specular_parameters[0] = isfinite (r_openpbr_specular_shadow_samples.value) ? (float)CLAMP (1, (int)r_openpbr_specular_shadow_samples.value, 8) : 4.0f;
	sources.parameters.specular_parameters[1] = isfinite (r_openpbr_specular_shadow_roughness.value) ? CLAMP (0.0f, r_openpbr_specular_shadow_roughness.value, 1.0f) : 0.5f;
	sources.parameters.reflection_parameters[3] = isfinite (r_openpbr_specular_raytrace_roughness.value) ? CLAMP (0.0f, r_openpbr_specular_raytrace_roughness.value, 1.0f) : 0.45f;
	if (profile) cpu_time[3] = Sys_DoubleTime ();
	entity_t *batch_entities = NULL;
	uint32_t batch_count = CL_ECSVisualBatch (&batch_entities);
	rc_scene_rt_batch_t batch_snapshot = {0};
	const rc_scene_rt_batch_t *shadow_batch = NULL;
	if (r_radiance_batch_shadows.value > 0 && want_hardware && e->scene.rt_available && batch_count &&
		RCScene_ECSBatchPrepare (&e->ecs_batch, batch_entities, batch_count, &batch_snapshot))
		shadow_batch = &batch_snapshot;
	if (!RCCollect_RecordPreparedBatch (&e->scene, slot, fence, commands, &sources, want_hardware, shadow_batch, &scene))
	{ failure = RCCollect_LastError (&e->scene); if (!failure) failure = "scene collection or upload failed"; goto fail; }
	if (!scene.hardware && !RCFrame_EnsureGraphics (e, false))
	{ failure = "software radiance receiver pipelines unavailable"; goto fail; }
	if (profile) cpu_time[4] = Sys_DoubleTime ();
	if (!RCFrame_MarkReceivers (e)) { failure = "sparse receiver selection failed"; goto fail; }
	if (!RCFrame_RefreshChanges (e, &sources, &scene, old_mins, old_maxs, old_bounds, old_hash))
	{ failure = "radiance change tracking failed"; goto fail; }
	if (!RCVk_UpdateSparse (&e->cascades, slot, e->sparse)) { failure = "sparse GPU snapshot failed"; goto fail; }
	static const uint32_t quality_maximum[] = {4096, 16384, 32768};
	e->budget.maximum = quality_maximum[quality];
	if (e->budget.current > e->budget.maximum) e->budget.current = e->budget.maximum;
	uint32_t level, first, count;
	e->refresh_reserved[slot] = false;
	if ((e->frame_serial & 1u) && RC_SparseRefreshNext (e->sparse, e->budget.current, &e->refresh[slot]))
	{
		e->refresh_reserved[slot] = true;
		level = e->refresh[slot].level; first = e->refresh[slot].first; count = e->refresh[slot].count;
	}
	else if (!RC_SparseSchedulerNext (&e->scheduler, e->sparse, e->budget.current, &level, &first, &count))
	{ failure = "sparse cascade scheduler found no work"; goto fail; }
	if (profile) cpu_time[5] = Sys_DoubleTime ();
	if (!RCVk_Record (&e->cascades, commands, slot, scene.scene, scene.lighting, scene.hardware, level, first, count))
	{ failure = "radiance dispatch recording failed"; goto fail; }
	if (!RCReceiverVk_Update (&e->receiver, slot, &e->cascades, &e->scene.scene_gpu, &e->scene.inputs,
		vulkan_globals.view_projection_matrix)) { failure = "receiver descriptors or camera matrix failed"; goto fail; }
	VkDescriptorSet descriptor = RCReceiverVk_Descriptor (&e->receiver, slot, scene.hardware);
	if (!descriptor || !RCGraphics_SetFrame (&e->graphics[scene.hardware ? 1 : 0], descriptor))
	{ failure = "receiver pipeline publication failed"; goto fail; }
	if (profile) cpu_time[6] = Sys_DoubleTime ();
	if (e->queries) vkCmdWriteTimestamp (commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, e->queries, slot * 2 + 1);
	e->pending[slot] = true; e->commands[slot] = commands;
	++e->frame_serial;
	radiance_runtime_stats_t stats = {.active = true, .timing_available = e->timing_available,
		.atlas_revision = e->scene.atlas_revision, .atlas_repacks = e->scene.atlas_repacks, .atlas_repack_ms = e->scene.atlas_repack_ms,
		.atlas_layers = (uint32_t)e->scene.bindless_material_count, .atlas_width = 0, .atlas_height = 0, .atlas_bytes = 0,
		.near_materials = (uint32_t)e->near_count,
		.sky_fallback = fallback_sky, .sky_authored = e->lights.map_stats.sky_authored,
		.backend = scene.hardware ? RADIANCE_BACKEND_HARDWARE : RADIANCE_BACKEND_SOFTWARE,
		.probes = RC_SparseLayout (e->sparse)->probe_count, .intervals_updated = count,
		.probe_spacing = RC_SparseLayout (e->sparse)->levels[0].origin_spacing[3],
		.source_count = (uint32_t)sources.light_count, .emissive_count = (uint32_t)emissive_stats.emitted_lights,
		.omitted_emitters = (uint32_t)emissive_stats.omitted_lights, .dynamic_occluders = scene.stats.selected,
		.occluders_considered = scene.stats.considered, .occluders_limit = scene.stats.omitted_limit,
		.occluders_unsupported = scene.stats.omitted_unsupported, .occluders_transparent = scene.stats.omitted_transparent,
		.occluders_ecs_batch = CL_ECSVisualBatch (NULL),
		.gpu_ms = e->gpu_ms, .input_gpu_bytes = RadianceInputs_AllocationBytes (&e->scene.inputs)};
	entity_t *ecs_entities = NULL;
	uint32_t ecs_count = CL_ECSVisualBatch (&ecs_entities);
	stats.ecs_gi_selected = RCSceneRuntime_CountBatchSelected (&e->scene.runtime, ecs_entities, ecs_count);
	stats.ecs_gi_omitted = ecs_count - stats.ecs_gi_selected;
	stats.ecs_batch_shadow_active = scene.ecs_shadow_count > 0;
	stats.ecs_local_shadow_selected = scene.ecs_shadow_count ? scene.ecs_shadow_count : stats.ecs_gi_selected;
	stats.ecs_local_shadow_omitted = ecs_count - stats.ecs_local_shadow_selected;
	memcpy (stats.sky_radiance, sources.parameters.sky_radiance, sizeof (stats.sky_radiance));
	stats.omitted_occluders = (uint64_t)stats.occluders_limit + stats.occluders_unsupported + stats.occluders_transparent;
	stats.surface_templates = e->lights.surface_template_count;
	stats.surface_static = e->lights.surface_static_count;
	stats.surface_dynamic = e->lights.surface_dynamic_count;
	stats.surface_unmatched = e->lights.surface_unmatched_count;
	stats.scene_upload_bytes = e->scene.scene_gpu.last_upload_bytes[slot];
	if (profile)
	{
		stats.cpu_profile_available = true;
		stats.cpu_prepare_ms = (cpu_time[6] - cpu_time[0]) * 1000.0;
		stats.cpu_pipeline_ms = (cpu_time[1] - cpu_time[0]) * 1000.0;
		stats.cpu_scene_ms = (cpu_time[2] - cpu_time[1]) * 1000.0;
		stats.cpu_lights_ms = (cpu_time[3] - cpu_time[2]) * 1000.0;
		stats.cpu_upload_ms = (cpu_time[4] - cpu_time[3]) * 1000.0;
		stats.cpu_sparse_ms = (cpu_time[5] - cpu_time[4]) * 1000.0;
		stats.cpu_dispatch_ms = (cpu_time[6] - cpu_time[5]) * 1000.0;
	}
	stats.interval_budget = e->budget.current;
	stats.updated_first = first;
	stats.refresh_work = e->refresh_reserved[slot];
	stats.refresh_slot = e->refresh_reserved[slot] ? e->refresh[slot].slot : 0;
	stats.dynamic_cached = scene.stats.cached;
	stats.dynamic_updated = scene.stats.updated;
	stats.dynamic_deferred = scene.stats.deferred;
	stats.alias_update_budget = e->scene.runtime.alias_budget;
	stats.updated_level = level;
	stats.grid_fine = fine_grid;
	stats.grid_cell_size = grid.cell_size[0];
	stats.grid_cells = (uint32_t)(sources.grid_offset_count - 1);
	stats.grid_indices = (uint32_t)sources.grid_index_count;
	uint32_t camera_cell[3];
	bool camera_in_grid = true;
	for (int axis = 0; axis < 3; ++axis)
	{
		double coord = floor (((double)r_origin[axis] - grid.origin[axis]) / grid.cell_size[axis]);
		if (!isfinite (coord) || coord < 0 || coord >= grid.dimensions[axis]) { camera_in_grid = false; break; }
		camera_cell[axis] = (uint32_t)coord;
	}
	if (camera_in_grid)
	{
		const size_t cell = ((size_t)camera_cell[2] * grid.dimensions[1] + camera_cell[1]) * grid.dimensions[0] + camera_cell[0];
		stats.grid_camera_candidates = sources.grid_offsets[cell + 1] - sources.grid_offsets[cell];
	}
	stats.static_blas_upload_bytes = e->scene.rt.frame[slot].static_upload_bytes;
	stats.dynamic_blas_upload_bytes = e->scene.rt.frame[slot].dynamic_upload_bytes;
	stats.static_blas_builds = e->scene.rt.frame[slot].static_builds;
	stats.dynamic_blas_builds = e->scene.rt.frame[slot].dynamic_builds;
	stats.tlas_builds = e->scene.rt.frame[slot].tlas_builds;
	stats.dynamic_blas_updates = e->scene.rt.frame[slot].dynamic_updates;
	stats.tlas_updates = e->scene.rt.frame[slot].tlas_updates;
	stats.light_grid_builds = e->lights.grid_builds;
	for (unsigned i = 0; i < 6; ++i) stats.cascade_gpu_bytes += e->cascades.records[i].allocation_size;
	for (unsigned i = 0; i < e->cascades.frames; ++i)
	{
		stats.cascade_gpu_bytes += e->cascades.metadata[i].allocation_size + e->cascades.brick_table[i].allocation_size +
			e->cascades.active_bricks[i].allocation_size + e->receiver.inverse_view_projection[i].allocation_size;
	}
	for (unsigned i = 0; i < e->scene.scene_gpu.frames; ++i)
		for (unsigned j = 0; j < 4; ++j) stats.scene_gpu_bytes += e->scene.scene_gpu.buffers[i][j].allocation_size;
	stats.pvs_hidden = e->lights.grid_filter ? e->pvs.hidden_entries : 0;
	stats.pvs_entries = e->lights.grid_filter ? e->pvs.entries : 0;
	for (unsigned i = 0; i < e->scene.rt.frames; ++i)
	{
		const rc_scene_rt_frame_t *f = &e->scene.rt.frame[i];
		stats.acceleration_gpu_bytes += f->vertices.allocation_size + f->instance.allocation_size + f->blas_memory.allocation_size +
			f->tlas_memory.allocation_size + f->scratch.allocation_size + f->static_vertices.allocation_size + f->static_memory.allocation_size +
			f->batch_vertices.allocation_size + f->batch_memory.allocation_size;
	}
	stats.allocation_bytes = stats.input_gpu_bytes + stats.scene_gpu_bytes + stats.cascade_gpu_bytes + stats.acceleration_gpu_bytes;
	for (unsigned i = 0; i < RC_CASCADE_COUNT; ++i)
	{
		uint32_t base, active, per, overflow;
		if (RC_SparseLevelWork (e->sparse, i, &base, &active, &per, &overflow)) stats.sparse_overflow += overflow;
	}
	stats.atlas_pages = e->scene.atlas.page_count;
	for (uint32_t p = 0; p < RC_ATLAS_PAGES; ++p) stats.atlas_page_layers[p] = e->scene.atlas.page_layers[p];
	R_RadianceSetStats (&stats, NULL);
	return true;
fail:
	RCFrame_ClearPublication (failure);
	return false;
}

void R_RadianceFrameSubmitted (uint32_t slot, VkCommandBuffer commands)
{
	radiance_engine_t *e = &rc_engine;
	if (slot >= DOUBLE_BUFFERED || !e->pending[slot] || e->commands[slot] != commands) return;
	RCCollect_Submitted (&e->scene, slot);
	RCVk_MarkSubmitted (&e->cascades, commands);
	if (e->refresh_reserved[slot]) RC_SparseRefreshCommit (e->sparse, &e->refresh[slot], true);
	e->refresh_reserved[slot] = false;
	e->timestamps_written[slot] = e->queries != VK_NULL_HANDLE;
	e->pending[slot] = e->attempted[slot] = false; e->commands[slot] = VK_NULL_HANDLE;
}

void R_RadianceFrameDiscard (uint32_t slot, VkCommandBuffer commands)
{
	radiance_engine_t *e = &rc_engine;
	if (slot >= DOUBLE_BUFFERED) return;
	RCCollect_Discard (&e->scene, slot);
	RCVk_DiscardRecorded (&e->cascades, commands);
	if (e->refresh_reserved[slot]) RC_SparseRefreshCommit (e->sparse, &e->refresh[slot], false);
	e->refresh_reserved[slot] = false;
	/* Sparse slots may have changed even if recording failed before dispatch.
	 * A full queued clear prevents reused slots retaining discarded history. */
	if (e->initialized && e->attempted[slot]) { e->cascades.needs_clear = true; RC_SchedulerReset (&e->scheduler); }
	e->pending[slot] = e->attempted[slot] = false; e->commands[slot] = VK_NULL_HANDLE;
	RCGraphics_SetFrame (NULL, VK_NULL_HANDLE);
}

/* The surfaces that give light among the lights last made ready for a
 * frame: copied, as many as there is room for. Asked between frames, when
 * the list is not being made. */
size_t R_RadianceEmitters (radiance_light_t *out, size_t room)
{
	if (!out || !R_RadianceActive () || !rc_engine.initialized || rc_engine.world != cl.worldmodel || !rc_engine.lights.frame_lights) return 0;
	const radiance_coordinator_t *c = &rc_engine.lights;
	size_t						  count = 0;
	for (size_t i = c->map_count; i < c->frame_count && count < room; ++i)
		if (c->frame_lights[i].metadata[0] == RADIANCE_LIGHT_EMISSIVE) out[count++] = c->frame_lights[i];
	return count;
}
