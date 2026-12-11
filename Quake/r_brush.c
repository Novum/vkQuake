/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers
Copyright (C) 2016 Axel Gneiting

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
// r_brush.c: brush model rendering. renamed from r_surf.c

#include "quakedef.h"
#include "r_kru.h"
#include "radiance_graphics.h"
#include "openpbr.h"
#include "radiance_receiver_capture.h"
#include "bsp_meshlet.h"
#include "meshlet_hiz.h"
#include "static_models.h"

extern cvar_t gl_fullbrights, r_drawflat, r_gpulightmapupdate, r_rtshadows;
cvar_t r_world_smooth_normals = {"r_world_smooth_normals", "1", CVAR_ARCHIVE};
cvar_t r_world_smooth_angle = {"r_world_smooth_angle", "60", CVAR_ARCHIVE};
static float *world_sharp_edges;
static size_t world_sharp_edge_count;

/* The BSPX Q_SHARP_EDGES lump: version 1, count, then count endpoint pairs
 * in world space. A damaged or absent lump leaves only angle smoothing. */
void R_LoadWorldSharpEdges (const void *bsp, size_t bytes)
{
	free (world_sharp_edges); world_sharp_edges = NULL; world_sharp_edge_count = 0;
	if (!bsp || !bytes) return;
	const void *lump = NULL; size_t lump_bytes = 0; char error[256] = "";
	if (!QSM_FindNamedBSPXLump (bsp, bytes, "Q_SHARP_EDGES", &lump, &lump_bytes, error, sizeof (error)) || !lump) return;
	if (lump_bytes < 8) { Con_Warning ("Q_SHARP_EDGES: truncated header\n"); return; }
	const unsigned char *data = lump;
	const uint32_t version = LittleLong (((const uint32_t *)data)[0]);
	const uint32_t count = LittleLong (((const uint32_t *)data)[1]);
	if (version != 1 || count > (lump_bytes - 8) / 24 || count > SIZE_MAX / (6 * sizeof (float)))
	{ Con_Warning ("Q_SHARP_EDGES: ignored a damaged lump\n"); return; }
	if (!count) return;
	float *edges = malloc ((size_t)count * 6 * sizeof (*edges));
	if (!edges) { Con_Warning ("Q_SHARP_EDGES: out of memory\n"); return; }
	for (size_t i = 0; i < (size_t)count * 6; ++i)
	{
		float value; memcpy (&value, data + 8 + i * sizeof (float), sizeof (value));
		edges[i] = LittleFloat (value);
	}
	world_sharp_edges = edges; world_sharp_edge_count = count;
}

int gl_lightmap_format;

#define SHELF_HEIGHT 256
#define SHELVES		 (LMBLOCK_HEIGHT / SHELF_HEIGHT)

#define LM_BIN_E 8
#define LM_BINS	 49

struct lightmap_s *lightmaps;
int				   lightmap_count;
int				   last_lightmap_allocated;
int				   used_columns[MAX_SANITY_LIGHTMAPS][SHELVES];
int				   lightmap_idx[LM_BINS];
int				   shelf_idx[LM_BINS];
int				   columns[LM_BINS];
int				   rows[LM_BINS];

/* Lightmap extents are usually <= 18 with the default qbsp -subdivide of 240. The check in CalcSurfaceExtents ()
   limits them to 126 x 126 on load. The lightmap packer and the blocklights array can handle up to 256 x 256. */

unsigned blocklights[256 * 256 * 3 + 1]; // johnfitz -- was 18*18, added lit support (*3) and loosened surface extents maximum

qboolean indirect = true;
qboolean indirect_ready = false;

typedef struct
{
	texture_t *texture;
	short	   lightmap_idx;
	short	   is_bmodel; // for gl_zfix
	short	   is_decal;
	int		   max_indices;
} indirectdraw_t;

#define MAX_INDIRECT_DRAWS 32768
static indirectdraw_t indirect_draws[MAX_INDIRECT_DRAWS];
static int			  used_indirect_draws = 0;
static uint32_t		  indirect_bmodel_start;

#define INDIRECT_ZBIAS 1 // suport gl_zfix for nontransformed models. Costs extra indirect drawcalls
extern cvar_t gl_zfix;

extern cvar_t vid_filter;
extern cvar_t vid_palettize;

static VkDrawIndexedIndirectCommand initial_indirect_buffer[MAX_INDIRECT_DRAWS];

#define TLAS_SIZE_MULTIPLE 1024

typedef union
{
	struct // 1st element contains this
	{
		int water_count;
		int lm_count;
	};
	atomic_uint32_t *update_warp; // next water_count elements contain this
	struct						  // last lm_count elements contain this
	{
		int		 lightmap_num;
		uint32_t lightmap_styles;
	};
} combined_brush_deps;

static combined_brush_deps *brush_deps_data;
static int					used_deps_data = 0;
#define INITIAL_BRUSH_DEPS_SIZE 16384

static vulkan_memory_t	   bmodel_memory;
VkBuffer				   bmodel_vertex_buffer;
uint32_t				   bmodel_numverts;
VkDeviceAddress			   bmodel_vertex_buffer_device_address;
VkAccelerationStructureKHR bmodel_tlas = VK_NULL_HANDLE;
static VkBuffer			   bmodel_tlas_buffer;
static size_t			   bmodel_tlas_size;
static vulkan_memory_t	   bmodel_tlas_device_memory;
static uint32_t			   bmodel_tlas_max_instances = TLAS_SIZE_MULTIPLE;
static VkBuffer			   bmodel_indices_buffer;
static VkDeviceAddress	   bmodel_indices_device_address;
static vulkan_memory_t	   bmodel_as_device_memory;

#define TLAS_GARBAGE_FRAME_COUNT 2
static VkAccelerationStructureKHR tlas_garbage[TLAS_GARBAGE_FRAME_COUNT];
static int						  tlas_garbage_index;

#define MIN_SCRATCH_BUFFER_SIZE_MB 8

// Shared scratch buffer for all AS operations (bmodel BLAS build, TLAS build, animated BLAS updates)
dynbuffer_t			   as_scratch_buffer;
static vulkan_memory_t as_scratch_memory;
uint32_t			   as_scratch_buffer_size;

/*
===============
R_EnsureASScratchBufferSize
===============
*/
void R_EnsureASScratchBufferSize (uint32_t required_size)
{
	if (required_size <= as_scratch_buffer_size)
		return;

	if (as_scratch_buffer.buffer != VK_NULL_HANDLE)
		R_AddDynamicBufferGarbage (as_scratch_memory, &as_scratch_buffer, 1, NULL);
	as_scratch_buffer_size = Q_nextPow2 (q_max (required_size, MIN_SCRATCH_BUFFER_SIZE_MB * 1024 * 1024));

	Sys_Printf ("Reallocating dynamic AS scratch buffer (%u KB)\n", as_scratch_buffer_size / 1024);

	VkResult err;

	ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
	buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buffer_create_info.size = as_scratch_buffer_size;
	buffer_create_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
							   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT_KHR;

	err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &as_scratch_buffer.buffer);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateBuffer failed with code %i", (int)err);
	GL_SetObjectName ((uint64_t)as_scratch_buffer.buffer, VK_OBJECT_TYPE_BUFFER, "AS scratch buffer");

	VkMemoryRequirements memory_requirements;
	vkGetBufferMemoryRequirements (vulkan_globals.device, as_scratch_buffer.buffer, &memory_requirements);

	ZEROED_STRUCT (VkMemoryAllocateFlagsInfo, memory_allocate_flags_info);
	memory_allocate_flags_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO_KHR;
	memory_allocate_flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

	ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
	memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memory_allocate_info.pNext = &memory_allocate_flags_info;
	memory_allocate_info.allocationSize = memory_requirements.size;
	memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	R_AllocateVulkanMemory (&as_scratch_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_dynbuf_allocations);
	GL_SetObjectName ((uint64_t)as_scratch_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "AS scratch buffer");

	err = vkBindBufferMemory (vulkan_globals.device, as_scratch_buffer.buffer, as_scratch_memory.handle, 0);
	if (err != VK_SUCCESS)
		Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);

	ZEROED_STRUCT (VkBufferDeviceAddressInfoKHR, buffer_device_address_info);
	buffer_device_address_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO_KHR;
	buffer_device_address_info.buffer = as_scratch_buffer.buffer;
	as_scratch_buffer.device_address = vulkan_globals.vk_get_buffer_device_address (vulkan_globals.device, &buffer_device_address_info);
	as_scratch_buffer.current_offset = 0;
}

/*
===============
R_FreeASScratchBuffer
===============
*/
void R_FreeASScratchBuffer (void)
{
	if (as_scratch_buffer.buffer != VK_NULL_HANDLE)
	{
		vkDestroyBuffer (vulkan_globals.device, as_scratch_buffer.buffer, NULL);
		memset (&as_scratch_buffer, 0, sizeof (as_scratch_buffer));
		R_FreeVulkanMemory (&as_scratch_memory, &num_vulkan_dynbuf_allocations);
	}
	as_scratch_buffer_size = 0;
}

/*
===============
R_CollectTLASGarbage
===============
*/
void R_CollectTLASGarbage (void)
{
	tlas_garbage_index = (tlas_garbage_index + 1) % TLAS_GARBAGE_FRAME_COUNT;
	if (tlas_garbage[tlas_garbage_index] != VK_NULL_HANDLE)
	{
		vulkan_globals.vk_destroy_acceleration_structure (vulkan_globals.device, tlas_garbage[tlas_garbage_index], NULL);
		tlas_garbage[tlas_garbage_index] = VK_NULL_HANDLE;
	}
}

/*
===============
R_AllocateTLAS
===============
*/
static void R_AllocateTLAS (void)
{
	VkResult err;

	ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
	buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buffer_create_info.size = bmodel_tlas_size;
	buffer_create_info.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

	err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &bmodel_tlas_buffer);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateBuffer failed with code %i", (int)err);
	GL_SetObjectName ((uint64_t)bmodel_tlas_buffer, VK_OBJECT_TYPE_BUFFER, "BModel TLAS");

	VkMemoryRequirements memory_requirements;
	vkGetBufferMemoryRequirements (vulkan_globals.device, bmodel_tlas_buffer, &memory_requirements);

	ZEROED_STRUCT (VkMemoryAllocateFlagsInfo, memory_allocate_flags_info);
	memory_allocate_flags_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO_KHR;
	memory_allocate_flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

	ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
	memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memory_allocate_info.pNext = &memory_allocate_flags_info;
	memory_allocate_info.allocationSize = memory_requirements.size;
	memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

	R_AllocateVulkanMemory (&bmodel_tlas_device_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_bmodel_allocations);
	GL_SetObjectName ((uint64_t)bmodel_tlas_device_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "BModel TLAS");

	err = vkBindBufferMemory (vulkan_globals.device, bmodel_tlas_buffer, bmodel_tlas_device_memory.handle, 0);
	if (err != VK_SUCCESS)
		Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);

	ZEROED_STRUCT (VkAccelerationStructureCreateInfoKHR, acceleration_structure_create_info);
	acceleration_structure_create_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
	acceleration_structure_create_info.buffer = bmodel_tlas_buffer;
	acceleration_structure_create_info.size = bmodel_tlas_size;
	acceleration_structure_create_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	err = vulkan_globals.vk_create_acceleration_structure (vulkan_globals.device, &acceleration_structure_create_info, NULL, &bmodel_tlas);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateAccelerationStructure failed with code %i", (int)err);
}

extern cvar_t r_showtris;
extern cvar_t r_simd;
typedef struct lm_compute_surface_data_s
{
	uint32_t packed_lightstyles;
	vec3_t	 normal;
	float	 dist;
	uint32_t packed_light_st;
	uint32_t packed_tex_edgecount;
	uint32_t vbo_offset;
	vec4_t	 vecs[2];
} lm_compute_surface_data_t;
COMPILE_TIME_ASSERT (lm_compute_surface_data_t, sizeof (lm_compute_surface_data_t) == 64);

// keep in sync with bmodel_instance_t in globals.inc
typedef struct bmodel_instance_s
{
	vec4_t transform[3];  // model to world, transposed rows
	vec4_t local_vieworg; // view origin in model space, for backface culling
} bmodel_instance_t;
COMPILE_TIME_ASSERT (bmodel_instance_t, sizeof (bmodel_instance_t) == 64);

typedef struct lm_compute_light_s
{
	vec3_t origin;
	float  radius;
	vec3_t color;
	float  minlight; // < 0: rerelease dynamiclight with intensity -minlight, using the KEX falloff
	vec3_t cone_dir;
	float  cone_cos; // cos of the spotlight apex angle, <= -1: not a spotlight
} lm_compute_light_t;
COMPILE_TIME_ASSERT (lm_compute_light_t, sizeof (lm_compute_light_t) == 48);

#define WORKGROUP_BOUNDS_BUFFER_SIZE ((LMBLOCK_WIDTH / 8) * (LMBLOCK_HEIGHT / 8) * sizeof (lm_compute_workgroup_bounds_t))

vulkan_memory_t			   frame_upload_buffers_memory;
static vulkan_memory_t	   surface_data_buffer_memory;
static vulkan_memory_t	   surface_submodels_buffer_memory;
static vulkan_memory_t	   workgroup_bounds_buffer_memory;
static vulkan_memory_t	   indirect_buffer_memory;
static vulkan_memory_t	   indirect_index_buffer_memory;
static vulkan_memory_t	   dyn_visibility_buffer_memory;
static VkBuffer			   surface_data_buffer;
static VkBuffer			   surface_submodels_buffer;
static int				   num_surfaces;
static VkBuffer			   indirect_buffer;
static VkBuffer			   indirect_index_buffer;
static VkBuffer			   dyn_visibility_buffer;
static uint32_t			   dyn_visibility_offset; // for double-buffering
static unsigned char	  *dyn_visibility_view;
static VkBuffer			   lightstyles_scales_buffer;
static VkBuffer			   lights_buffer;
static VkBuffer			   submodel_transforms_buffer;
static float			  *lightstyles_scales_buffer_mapped;
static lm_compute_light_t *lights_buffer_mapped;
static float			  *submodel_transforms_buffer_mapped;
static vulkan_memory_t	   vertex_submodels_buffer_memory;
static VkBuffer			   vertex_submodels_buffer;
static VkBuffer			   bmodel_instances_buffer;
static bmodel_instance_t  *bmodel_instances_buffer_mapped;

// The first entity drawing a submodel through the indirect path each frame claims its instance slot,
// additional entities sharing the submodel fall back to per-entity drawing
static atomic_uint64_t bmodel_instance_claims[MAX_MODELS];

// current_compute_buffer_index flips mid frame, latch the instance buffer half while the frame is set up
static int bmodel_instances_index;

// Movable brush submodels ('*' models) have their lightmap texels lit in entity space: per surface the submodel
// index selects a per-frame model to world transform that is also used to cull dlights per workgroup on the GPU
static int num_worldmodel_submodels;

static int current_compute_buffer_index;

// Map-local read-only cluster bounds and contiguous run/index source data.
typedef struct
{
	float	 mins[3];
	uint32_t material;
	float	 maxs[4];
	uint32_t first_index, num_indices, first_run, num_runs;
} gpu_meshlet_t;
typedef struct
{
	VkBuffer		buffer;
	vulkan_memory_t memory;
	VkDescriptorSet set;
	uint32_t		clusters, indices, runs, batches;
	double			build_ms;
	qboolean		attempted, active;
	qboolean		independent, hiz_prepared, hiz_active, counter_pass;
	const char	   *reason;
#if defined(VK_EXT_mesh_shader)
	VkBuffer mesh_buffer;
	vulkan_memory_t mesh_memory;
	VkDescriptorSet mesh_sets[DOUBLE_BUFFERED];
	uint32_t *mesh_first, *mesh_count;
	uint32_t mesh_eligible, indexed_clusters, mesh_batches, mesh_partial_batches;
	qboolean mesh_attempted, mesh_active, mesh_depth, task_active;
#endif
} meshlet_world_t;
static meshlet_world_t meshlet_world;
cvar_t				   r_meshlets = {"r_meshlets", "0", CVAR_ARCHIVE};
cvar_t				   r_meshlet_task = {"r_meshlet_task", "0", CVAR_NONE};
cvar_t				   r_meshlet_occlusion = {"r_meshlet_occlusion", "1", CVAR_NONE};
cvar_t				   r_meshlet_occlusion_stats = {"r_meshlet_occlusion_stats", "0", CVAR_NONE};

#if defined(VK_EXT_mesh_shader)
static void R_FreeMeshGeometry (void)
{
	for (int i = 0; i < DOUBLE_BUFFERED; ++i)
	{
		if (meshlet_world.mesh_sets[i])
			vkFreeDescriptorSets (vulkan_globals.device, vulkan_globals.descriptor_pool, 1, &meshlet_world.mesh_sets[i]);
		meshlet_world.mesh_sets[i] = VK_NULL_HANDLE;
	}
	R_FreeBuffer (meshlet_world.mesh_buffer, &meshlet_world.mesh_memory, &num_vulkan_bmodel_allocations);
	meshlet_world.mesh_buffer = VK_NULL_HANDLE;
	free (meshlet_world.mesh_first);
	free (meshlet_world.mesh_count);
	meshlet_world.mesh_first = meshlet_world.mesh_count = NULL;
	meshlet_world.mesh_eligible = 0;
	meshlet_world.mesh_batches = meshlet_world.mesh_partial_batches = 0;
}
#endif

static void R_FreeMeshlets (void)
{
#if defined(VK_EXT_mesh_shader)
	R_FreeMeshGeometry ();
#endif
	MLHiZ_Reset ();
	if (meshlet_world.set)
		vkFreeDescriptorSets (vulkan_globals.device, vulkan_globals.descriptor_pool, 1, &meshlet_world.set);
	R_FreeBuffer (meshlet_world.buffer, &meshlet_world.memory, &num_vulkan_bmodel_allocations);
	memset (&meshlet_world, 0, sizeof (meshlet_world));
}

void R_ShutdownMeshlets (void)
{
	if (meshlet_world.buffer)
	{
		GL_WaitForDeviceIdle ();
		R_FreeMeshlets ();
	}
	MLHiZ_Shutdown ();
}

// This optional cache must not make a playable map fail when memory is tight.
static qboolean R_TryMeshletBuffer (VkDeviceSize bytes, VkBuffer *out_buffer, vulkan_memory_t *out_memory)
{
	VkDevice device = vulkan_globals.device;
	ZEROED_STRUCT (VkBufferCreateInfo, buffer_info);
	buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buffer_info.size = bytes;
	buffer_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VkBuffer buffer;
	if (vkCreateBuffer (device, &buffer_info, NULL, &buffer) != VK_SUCCESS)
		return false;
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements (device, buffer, &req);
	ZEROED_STRUCT (VkMemoryAllocateInfo, alloc);
	alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc.allocationSize = req.size;
	alloc.memoryTypeIndex = GL_MemoryTypeFromProperties (req.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VkDeviceMemory memory;
	if (vkAllocateMemory (device, &alloc, NULL, &memory) != VK_SUCCESS)
	{
		vkDestroyBuffer (device, buffer, NULL);
		return false;
	}
	if (vkBindBufferMemory (device, buffer, memory, 0) != VK_SUCCESS)
	{
		vkDestroyBuffer (device, buffer, NULL);
		vkFreeMemory (device, memory, NULL);
		return false;
	}
	*out_buffer = buffer;
	*out_memory = (vulkan_memory_t){memory, (size_t)req.size, VULKAN_MEMORY_TYPE_DEVICE};
	Atomic_IncrementUInt32 (&num_vulkan_bmodel_allocations);
	Atomic_AddUInt64 (&total_device_vulkan_allocation_size, req.size);
	GL_SetObjectName ((uint64_t)buffer, VK_OBJECT_TYPE_BUFFER, "BSP meshlets");
	return true;
}

#if defined(VK_EXT_mesh_shader)
static qboolean R_MeshMaterialEligible (uint32_t material)
{
	if (material >= (uint32_t)used_indirect_draws || indirect_draws[material].is_bmodel)
		return false;
	texture_t *texture = indirect_draws[material].texture;
	return texture && texture->type == TEXTYPE_DEFAULT &&
		!texture->anim_total && !texture->anim_next && !texture->alternate_anims;
}

#endif

static const char *R_UploadMeshletBake (const bsp_meshlet_bake_t *bake)
{
	COMPILE_TIME_ASSERT (
		meshlet_gpu_abi,
		sizeof (gpu_meshlet_t) == 48 && offsetof (gpu_meshlet_t, material) == 12 && offsetof (gpu_meshlet_t, maxs) == 16 && sizeof (bsp_meshlet_run_t) == 12);
	if (!bake->num_meshlets || used_indirect_draws <= 0)
		return "empty static world";

	const VkDeviceSize headers = (VkDeviceSize)bake->num_meshlets * sizeof (gpu_meshlet_t);
	const VkDeviceSize run_bytes = (VkDeviceSize)bake->num_runs * sizeof (bsp_meshlet_run_t);
	const VkDeviceSize index_bytes = (VkDeviceSize)bake->num_indices * sizeof (uint32_t);
	const VkDeviceSize source_bytes = run_bytes + index_bytes;
	const VkDeviceSize alignment = q_max (16, vulkan_globals.device_properties.limits.minStorageBufferOffsetAlignment);
	const VkDeviceSize source_offset = (headers + alignment - 1) & ~(alignment - 1);
	const VkDeviceSize total = source_offset + source_bytes;
	const uint32_t max_range = vulkan_globals.device_properties.limits.maxStorageBufferRange;
	const uint32_t last = (uint32_t)used_indirect_draws - 1;
	const VkDeviceSize output_bytes = ((VkDeviceSize)initial_indirect_buffer[last].firstIndex + indirect_draws[last].max_indices) * sizeof (uint32_t);
	if (source_bytes > max_range || headers > max_range || output_bytes > max_range ||
		(VkDeviceSize)num_surfaces * sizeof (lm_compute_surface_data_t) > max_range || (VkDeviceSize)dyn_visibility_offset * 2 > max_range)
		return "meshlet buffer exceeds device storage range";
	if (total > 128 * 1024 * 1024)
		return "meshlet cache exceeds 128 MiB budget";
	byte *upload = calloc (1, (size_t)total);
	if (!upload)
		return "meshlet staging allocation unavailable";
	gpu_meshlet_t *clusters = (gpu_meshlet_t *)upload;
	uint32_t previous_material = UINT32_MAX;
	uint32_t indexed_clusters = 0;
	for (uint32_t i = 0; i < bake->num_meshlets; ++i)
	{
		const bsp_meshlet_t *m = &bake->meshlets[i];
		if (m->num_runs > 32 || m->material >= (uint32_t)used_indirect_draws)
		{
			free (upload);
			return "unsupported meshlet layout";
		}
		if (previous_material != m->material)
		{
			previous_material = m->material;
			++meshlet_world.batches;
		}
#if defined(VK_EXT_mesh_shader)
		if (!R_MeshMaterialEligible (m->material))
#endif
			++indexed_clusters;
	}
	uint32_t indexed_cursor = 0, mesh_cursor = indexed_clusters;
	for (uint32_t i = 0; i < bake->num_meshlets; ++i)
	{
		const bsp_meshlet_t *m = &bake->meshlets[i];
		qboolean mesh_eligible = false;
#if defined(VK_EXT_mesh_shader)
		mesh_eligible = R_MeshMaterialEligible (m->material);
#endif
		gpu_meshlet_t *out = &clusters[mesh_eligible ? mesh_cursor++ : indexed_cursor++];
		VectorCopy (m->mins, out->mins);
		VectorCopy (m->maxs, out->maxs);
		out->maxs[3] = mesh_eligible;
		out->first_index = m->first_index;
		out->num_indices = m->index_count;
		out->first_run = m->first_run;
		out->num_runs = m->num_runs;
		out->material = m->material;
	}
	assert (indexed_cursor == indexed_clusters && mesh_cursor == bake->num_meshlets);
#if defined(VK_EXT_mesh_shader)
	meshlet_world.indexed_clusters = indexed_clusters;
#endif
	memcpy (upload + source_offset, bake->runs, (size_t)run_bytes);
	memcpy (upload + source_offset + run_bytes, bake->indices, (size_t)index_bytes);
	if (!R_TryMeshletBuffer (total, &meshlet_world.buffer, &meshlet_world.memory))
	{
		free (upload);
		return "meshlet device allocation unavailable";
	}
	VkDescriptorSetAllocateInfo ds_alloc = {
		VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, vulkan_globals.descriptor_pool, 1, &vulkan_globals.indirect_compute_set_layout.handle};
	if (vkAllocateDescriptorSets (vulkan_globals.device, &ds_alloc, &meshlet_world.set) != VK_SUCCESS)
	{
		free (upload);
		R_FreeMeshlets ();
		return "meshlet descriptors unavailable";
	}
	R_StagingUploadBuffer (meshlet_world.buffer, (size_t)total, upload);
	free (upload);
	VkDescriptorBufferInfo db[6] = {
		{indirect_buffer, 0, used_indirect_draws * sizeof (VkDrawIndexedIndirectCommand)},
		{meshlet_world.buffer, 0, headers},
		{dyn_visibility_buffer, 0, VK_WHOLE_SIZE},
		{meshlet_world.buffer, source_offset, source_bytes},
		{surface_data_buffer, 0, num_surfaces * sizeof (lm_compute_surface_data_t)},
		{indirect_index_buffer, 0, output_bytes}};
	ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, writes, 6);
	for (int i = 0; i < 6; ++i)
	{
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = meshlet_world.set;
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[i].pBufferInfo = &db[i];
	}
	vkUpdateDescriptorSets (vulkan_globals.device, 6, writes, 0, NULL);
	meshlet_world.clusters = bake->num_meshlets;
	meshlet_world.indices = bake->num_indices;
	meshlet_world.runs = bake->num_runs;
	return NULL;
}

static void R_BakeMeshlets (void)
{
	const double	start = Sys_DoubleTime ();
	const qmodel_t *world = cl.worldmodel;
	const char	   *failure = "world layout is not eligible";
	bool			static_prefix = !world->firstmodelsurface && world->nummodelsurfaces > 0 && world->nummodelsurfaces <= world->numsurfaces;
	// The bake and its occluders assume identity transforms for this prefix.
	// Leave maps which share these faces with a movable inline model on stock.
	for (int i = 1; static_prefix && i < world->numsubmodels; ++i)
		static_prefix = world->submodels[i].firstface >= world->nummodelsurfaces;
	if (static_prefix)
	{
		bsp_meshlet_face_t *faces = calloc ((size_t)world->nummodelsurfaces, sizeof (*faces));
		if (faces)
		{
			for (int i = 0; i < world->nummodelsurfaces; ++i)
			{
				const msurface_t *s = &world->surfaces[i];
				faces[i] = (bsp_meshlet_face_t){(uint32_t)i, s->indirect_idx, s->vbo_firstvert, s->numedges, s->polys->verts[0], VERTEXSIZE * sizeof (float)};
			}
			bsp_meshlet_bake_t bake;
			if (BSPMeshlet_Build (faces, (size_t)world->nummodelsurfaces, &bake))
			{
				failure = R_UploadMeshletBake (&bake);
				BSPMeshlet_Free (&bake);
			}
			else
				failure = "could not partition static BSP geometry";
			free (faces);
		}
		else
			failure = "meshlet face allocation unavailable";
	}
	meshlet_world.attempted = true;
	meshlet_world.reason = failure;
	meshlet_world.build_ms = (Sys_DoubleTime () - start) * 1000.0;
	if (failure)
		Con_Warning ("BSP meshlets: %s; using stock renderer\n", failure);
	else
		Con_DPrintf ("Baked %u BSP meshlets in %.3f ms\n", meshlet_world.clusters, meshlet_world.build_ms);
}

#if defined(VK_EXT_mesh_shader)
// Rebuild the same deterministic bake when switching from mode 1 or 2
// after map load. The original index/run buffers remain available for every
// non-mesh pass and for immediate fallback.
static qboolean R_MeshPipelinesAvailable (void)
{
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		for (int fullbright = 0; fullbright < 2; ++fullbright)
			for (int quantized = 0; quantized < 2; ++quantized)
				if (!vulkan_globals.world_mesh_pipelines[variant][fullbright + quantized * 8].handle)
					return false;
	return true;
}

static qboolean R_TaskPipelinesAvailable (void)
{
	if (!vulkan_globals.task_shader || !vulkan_globals.world_task_ready || !vulkan_globals.task_shader_max_workgroups)
		return false;
	for (int variant = 0; variant < MAIN_RENDER_PASS_VARIANT_COUNT; ++variant)
		for (int fullbright = 0; fullbright < 2; ++fullbright)
			for (int quantized = 0; quantized < 2; ++quantized)
				if (!vulkan_globals.world_task_pipelines[variant][fullbright + quantized * 8].handle)
					return false;
	return true;
}

static void R_BakeMeshGeometry (void)
{
	meshlet_world.mesh_attempted = true;
	if (!vulkan_globals.mesh_shader || !vulkan_globals.world_mesh_ready || !vulkan_globals.world_mesh_set_layout.handle ||
		!vulkan_globals.world_mesh_pipeline_layout.handle || !MLHiZ_BufferForSlot (0) || !MLHiZ_BufferForSlot (1))
		return;
	const qmodel_t *world = cl.worldmodel;
	bsp_meshlet_face_t *faces = calloc ((size_t)world->nummodelsurfaces, sizeof (*faces));
	if (!faces)
		return;
	for (int i = 0; i < world->nummodelsurfaces; ++i)
	{
		const msurface_t *surface = &world->surfaces[i];
		faces[i] = (bsp_meshlet_face_t){(uint32_t)i, surface->indirect_idx, surface->vbo_firstvert, surface->numedges,
			surface->polys->verts[0], VERTEXSIZE * sizeof (float)};
	}
	bsp_meshlet_bake_t bake;
	bool baked = BSPMeshlet_Build (faces, (size_t)world->nummodelsurfaces, &bake);
	free (faces);
	if (!baked)
		return;
	bsp_meshlet_mesh_data_t packed = {0};
	if (bake.num_meshlets != meshlet_world.clusters || !BSPMeshlet_BuildMeshData (&bake, &packed))
		goto done;
	const VkDeviceSize bytes = (VkDeviceSize)packed.num_words * sizeof (uint32_t);
	const VkDeviceSize vertex_bytes = (VkDeviceSize)bmodel_numverts * VERTEXSIZE * sizeof (float);
	const VkDeviceSize surface_bytes = (VkDeviceSize)num_surfaces * sizeof (lm_compute_surface_data_t);
	if (!bytes || bytes > vulkan_globals.device_properties.limits.maxStorageBufferRange ||
		vertex_bytes > vulkan_globals.device_properties.limits.maxStorageBufferRange ||
		surface_bytes > vulkan_globals.device_properties.limits.maxStorageBufferRange || bytes > 128 * 1024 * 1024)
		goto done;
	meshlet_world.mesh_first = calloc ((size_t)used_indirect_draws, sizeof (uint32_t));
	meshlet_world.mesh_count = calloc ((size_t)used_indirect_draws, sizeof (uint32_t));
	if (!meshlet_world.mesh_first || !meshlet_world.mesh_count ||
		!R_TryMeshletBuffer (bytes, &meshlet_world.mesh_buffer, &meshlet_world.mesh_memory))
		goto fail;
	for (uint32_t i = 0; i < bake.num_meshlets; ++i)
	{
		uint32_t material = bake.meshlets[i].material;
		if (!R_MeshMaterialEligible (material))
			continue;
		if (!meshlet_world.mesh_count[material])
			meshlet_world.mesh_first[material] = i;
		++meshlet_world.mesh_count[material];
		++meshlet_world.mesh_eligible;
	}
	if (!meshlet_world.mesh_eligible)
		goto fail;
	for (int material = 0; material < used_indirect_draws; ++material)
		if (meshlet_world.mesh_count[material])
		{
			++meshlet_world.mesh_batches;
			meshlet_world.mesh_partial_batches += (meshlet_world.mesh_count[material] % 32u) != 0;
		}
	for (int slot = 0; slot < DOUBLE_BUFFERED; ++slot)
	{
		VkDescriptorSetAllocateInfo alloc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, vulkan_globals.descriptor_pool, 1,
			&vulkan_globals.world_mesh_set_layout.handle};
		if (vkAllocateDescriptorSets (vulkan_globals.device, &alloc, &meshlet_world.mesh_sets[slot]) != VK_SUCCESS)
			goto fail;
		VkDescriptorBufferInfo buffers[4] = {
			{meshlet_world.mesh_buffer, 0, bytes}, {bmodel_vertex_buffer, 0, vertex_bytes},
			{surface_data_buffer, 0, surface_bytes}, {MLHiZ_BufferForSlot ((uint32_t)slot), 0, VK_WHOLE_SIZE}};
		VkWriteDescriptorSet writes[4] = {{0}};
		for (int i = 0; i < 4; ++i)
		{
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstSet = meshlet_world.mesh_sets[slot];
			writes[i].dstBinding = i;
			writes[i].descriptorCount = 1;
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[i].pBufferInfo = &buffers[i];
		}
		vkUpdateDescriptorSets (vulkan_globals.device, 4, writes, 0, NULL);
	}
	R_StagingUploadBuffer (meshlet_world.mesh_buffer, (size_t)bytes, (const byte *)packed.words);
	goto done;
fail:
	R_FreeMeshGeometry ();
done:
	BSPMeshlet_FreeMeshData (&packed);
	BSPMeshlet_Free (&bake);
}
#endif

static void R_PrepareMeshletOccluders (void)
{
	// A map can start on the stock or hybrid backend. Build the conservative
	// occluder pool only once, on the owning thread, when independence is used.
	if (!meshlet_world.hiz_prepared && meshlet_world.set && r_meshlets.value >= 2 && (r_meshlets.value >= 3 || r_meshlet_occlusion.value || r_meshlet_occlusion_stats.value) &&
		vulkan_globals.meshlet_hiz_pipeline.handle)
	{
		MLHiZ_Bake (cl.worldmodel);
		meshlet_world.hiz_prepared = true;
	}
}

// Snapshot the mode on the main thread before any draw/compute workers start.
void R_PrepareMeshlets (void)
{
	meshlet_world.active = false;
	meshlet_world.independent = false;
	meshlet_world.hiz_active = false;
	meshlet_world.counter_pass = false;
#if defined(VK_EXT_mesh_shader)
	meshlet_world.mesh_active = false;
	meshlet_world.mesh_depth = false;
	meshlet_world.task_active = false;
#endif
	if (!r_meshlets.value || !indirect || !vulkan_globals.meshlet_cull_pipeline.handle || !cl.worldmodel)
		return;
	if (!meshlet_world.attempted)
	{
		GL_SynchronizeEndRenderingTask ();
		R_BakeMeshlets ();
	}
	meshlet_world.active = meshlet_world.set != VK_NULL_HANDLE;
	meshlet_world.independent = meshlet_world.active && r_meshlets.value >= 2;
	if (meshlet_world.independent)
		R_PrepareMeshletOccluders ();
#if defined(VK_EXT_mesh_shader)
	if (meshlet_world.independent && r_meshlets.value >= 3 && !meshlet_world.mesh_attempted)
	{
		GL_SynchronizeEndRenderingTask ();
		R_BakeMeshGeometry ();
	}
	if (meshlet_world.independent && r_meshlets.value >= 3 && !r_showtris.value && meshlet_world.mesh_sets[0] &&
		meshlet_world.mesh_sets[1] && R_MeshPipelinesAvailable () && vulkan_globals.mesh_shader_max_workgroups)
	{
		meshlet_world.mesh_active = true;
		meshlet_world.task_active = r_meshlet_task.value && R_TaskPipelinesAvailable ();
		meshlet_world.mesh_depth = r_meshlet_occlusion.value && MLHiZ_OccluderCount () != 0;
	}
#endif
}

/* Called after radiance preparation and before world/indirect draw workers.
 * Failed or disabled preparation leaves the selected classic path intact. */
void R_SetMeshletRadianceFrame (bool active)
{
#if defined(VK_EXT_mesh_shader)
	if (active)
	{
		meshlet_world.mesh_active = false;
		meshlet_world.task_active = false;
		meshlet_world.mesh_depth = false;
	}
#else
	(void)active;
#endif
}

qboolean R_MeshletsIndependent (void)
{
	return meshlet_world.independent;
}

void R_MeshletStats_f (void)
{
	GL_SynchronizeEndRenderingTask ();
	Con_Printf (
		"Meshlet renderer: active %u requested %u indirect %u\n", (unsigned)(meshlet_world.active && cls.state == ca_connected),
		r_meshlets.value >= 3 ? 3u : (r_meshlets.value >= 2 ? 2u : (unsigned)(r_meshlets.value != 0)), (unsigned)indirect);
	Con_Printf (
		"Meshlet bake: %u meshlets, %u triangles, %u source runs, %u material batches, %zu bytes, %.3f ms\n", meshlet_world.clusters, meshlet_world.indices / 3,
		meshlet_world.runs, meshlet_world.batches, meshlet_world.memory.size, meshlet_world.build_ms);
	const qboolean active = meshlet_world.active && cls.state == ca_connected;
	Con_Printf (
		"Meshlet visibility: %s occlusion %u occluders %u of %u candidates\n", active ? (meshlet_world.independent ? "independent" : "hybrid") : "stock",
		(unsigned)(active && meshlet_world.hiz_active), active && meshlet_world.hiz_active ? MLHiZ_ActiveOccluders () : 0, MLHiZ_OccluderCount ());
	uint32_t counts[5] = {0};
	const bool available = active && meshlet_world.counter_pass && MLHiZ_GetStats (counts);
	Con_Printf (
		"Meshlet culling: available %d tested %u frustum %u occluded %u visible %u triangles %u\n", (int)available, counts[0], counts[1], counts[2], counts[3],
		counts[4]);
#if defined(VK_EXT_mesh_shader)
	Con_Printf ("Mesh shader: active %u eligible %u\n", (unsigned)(meshlet_world.mesh_active && cls.state == ca_connected),
		meshlet_world.mesh_eligible);
	Con_Printf ("Task shader: active %u\n", (unsigned)(meshlet_world.task_active && cls.state == ca_connected));
	Con_Printf ("Mesh shader batches: %u partial task batches %u\n", meshlet_world.mesh_batches, meshlet_world.mesh_partial_batches);
#endif
	if (r_meshlets.value && !meshlet_world.active)
		Con_Printf (
			"Stock fallback: %s\n", meshlet_world.reason ? meshlet_world.reason
									: !indirect			 ? "indirect BSP path inactive"
														 : "meshlet pipeline unavailable");
}

static void R_DispatchMeshlets (cb_context_t *cbx, uint32_t vis_offset)
{
	const bool want_depth = meshlet_world.independent && r_meshlet_occlusion.value;
	const bool want_stats = meshlet_world.independent && r_meshlet_occlusion_stats.value;
	bool use_hierarchy = false;
	if ((want_depth || want_stats) && vulkan_globals.meshlet_hiz_pipeline.handle)
	{
		use_hierarchy = MLHiZ_Record (cbx, want_depth, want_stats);
		if (!use_hierarchy && want_depth && want_stats)
			use_hierarchy = MLHiZ_Record (cbx, false, true); // Diagnostics without any guaranteed occluder.
	}
#if defined(VK_EXT_mesh_shader)
	if (meshlet_world.mesh_active && meshlet_world.mesh_depth)
	{
		if (!use_hierarchy)
			use_hierarchy = MLHiZ_Record (cbx, false, false);
		if (!use_hierarchy)
		{
			// Each active mesh set holds this frame slot's live Hi-Z buffer.
			// If normal recording cannot run, clear it explicitly so the mesh
			// shader sees an entirely uncovered hierarchy.
			VkBuffer depth = MLHiZ_BufferForSlot (GL_RenderFrameSlot ());
			assert (depth != VK_NULL_HANDLE);
			vkCmdFillBuffer (cbx->cb, depth, 0, ML_HIZ_WORDS * sizeof (uint32_t), 0);
		}
		VkMemoryBarrier barrier = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT};
		VkPipelineStageFlags dst_stages = VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT;
		if (meshlet_world.task_active)
			dst_stages |= VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT;
		vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
			dst_stages, 0, 1, &barrier, 0, NULL, 0, NULL);
	}
#endif
	meshlet_world.hiz_active = use_hierarchy && want_depth && MLHiZ_ActiveOccluders () != 0;
	meshlet_world.counter_pass = use_hierarchy && want_stats;
	vulkan_pipeline_t *pipeline = use_hierarchy ? &vulkan_globals.meshlet_hiz_pipeline : &vulkan_globals.meshlet_cull_pipeline;
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
	VkDescriptorSet sets[2] = {meshlet_world.set, use_hierarchy ? MLHiZ_Set () : VK_NULL_HANDLE};
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout.handle, 0, use_hierarchy ? 2 : 1, sets, 0, NULL);
	struct
	{
		float	 planes[4][4], vieworg[3];
		uint32_t vis_offset, first, index_word, flags;
		float	 pixel_guard;
	} pc;
	COMPILE_TIME_ASSERT (meshlet_cull_push_size, sizeof (pc) == 96);
	if (meshlet_world.independent)
		memcpy (pc.planes, vulkan_globals.view_projection_matrix, sizeof (pc.planes));
	else
		for (int p = 0; p < 4; ++p)
		{
			VectorCopy (frustum[p].normal, pc.planes[p]);
			pc.planes[p][3] = frustum[p].dist;
		}
	VectorCopy (r_refdef.vieworg, pc.vieworg);
	pc.vis_offset = vis_offset;
	// Without valid depth resources, mode 2 still culls independently. The
	// fallback never silently reverts to BSP visibility.
	if (use_hierarchy)
		pc.flags = (uint32_t)meshlet_world.hiz_active | ((uint32_t)meshlet_world.counter_pass << 1);
	else
		pc.flags = !meshlet_world.independent;
#if defined(VK_EXT_mesh_shader)
	if (meshlet_world.mesh_active)
		pc.flags |= use_hierarchy ? 4u : 2u;
#endif
	pc.pixel_guard = 1.0f / (float)q_max (1, q_min (r_scene_vrect.width, r_scene_vrect.height));
	pc.index_word = meshlet_world.runs * 3u;
	const uint32_t max_groups = vulkan_globals.device_properties.limits.maxComputeWorkGroupCount[0];
	uint32_t dispatch_clusters = meshlet_world.clusters;
#if defined(VK_EXT_mesh_shader)
	if (meshlet_world.mesh_active)
		dispatch_clusters = meshlet_world.indexed_clusters;
#endif
	for (pc.first = 0; pc.first < dispatch_clusters;)
	{
		const uint32_t groups = q_min (dispatch_clusters - pc.first, max_groups);
		R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (pc), &pc);
		vkCmdDispatch (cbx->cb, groups, 1, 1);
		pc.first += groups;
	}
	if (meshlet_world.counter_pass)
		MLHiZ_FinishStats (cbx);
}

static qmodel_t *bmodel_blas_models[MAX_MODELS];
static int		 bmodel_num_blas;

// A model may occupy more than one precache slot; build its shared surfaces only once.
static qmodel_t *GL_UniqueBrushModel (int index)
{
	qmodel_t *model = cl.model_precache[index];
	if (!model || model->type != mod_brush)
		return NULL;
	for (int i = 1; i < index; i++)
		if (cl.model_precache[i] == model)
			return NULL;
	return model;
}

/*
================
SizeToBin
================
*/
static int SizeToBin (int size)
{
	size -= 1;
	if (size < LM_BIN_E * 2 + 1)
		return size;
	int bc = Q_log2 (size / LM_BIN_E);
	return (size >> bc) + LM_BIN_E * bc + 1;
}

/*
================
BinToSize
================
*/
static int BinToSize (int bin)
{
	if (bin < LM_BIN_E * 2 + 1)
		return bin + 1;
	bin -= 1;
	int bc = bin / LM_BIN_E - 1;
	return (bin % LM_BIN_E + LM_BIN_E + 1) << bc;
}

/*
================
R_AllocDepsData
================
*/
static int R_AllocDepsData (combined_brush_deps *items)
{
	static int last = 0;
	int		   item_count = items[0].water_count + items[0].lm_count;

	if (last < used_deps_data && !memcmp (items, &brush_deps_data[last], sizeof (combined_brush_deps)) &&
		!memcmp (items + 1, &brush_deps_data[last + 1], item_count * sizeof (combined_brush_deps)))
		return last;

	if (used_deps_data == 0)
		brush_deps_data = Mem_Alloc (INITIAL_BRUSH_DEPS_SIZE * sizeof (combined_brush_deps));

	for (int i = 0; i <= item_count; i++)
	{
		if (used_deps_data >= INITIAL_BRUSH_DEPS_SIZE && !(used_deps_data & (used_deps_data - 1)))
			brush_deps_data = Mem_Realloc (brush_deps_data, used_deps_data * 2 * sizeof (combined_brush_deps));
		brush_deps_data[used_deps_data] = items[i];
		++used_deps_data;
	}
	return (last = used_deps_data - item_count - 1);
}

/*
================
R_CalcDeps
================
*/
static void R_CalcDeps (qmodel_t *model, mleaf_t *leaf)
{
	combined_brush_deps deps[1 + 256 + MAX_SANITY_LIGHTMAPS];
	deps[0].water_count = 0;
	deps[0].lm_count = 0;
	const int num_surfs = model ? model->nummodelsurfaces : leaf->nummarksurfaces;

	for (int i = 0; i < num_surfs; i++)
	{
		msurface_t *psurf = model ? &model->surfaces[model->firstmodelsurface] + i : &cl.worldmodel->surfaces[leaf->firstmarksurface[i]];
		texture_t  *t = psurf->texinfo->texture;
		if (t->name[0] == '*' || t->name[0] == '!')
		{
			qboolean found = false;
			for (int j = 1; j < 1 + deps[0].water_count; j++)
				if (deps[j].update_warp == &t->update_warp)
				{
					found = true;
					break;
				}
			if (!found)
			{
				++deps[0].water_count;
				if (deps[0].water_count > 256)
					Sys_Error ("A single bmodel / world leaf is using more than 256 different water textures");
				if (sizeof (atomic_uint32_t *) < sizeof (combined_brush_deps)) // make sure the padding is 0 in 32-bit builds
					memset (&deps[deps[0].water_count], 0, sizeof (combined_brush_deps));
				deps[deps[0].water_count].update_warp = &t->update_warp;
			}
		}
	}

	for (int i = 0; i < num_surfs; i++)
	{
		msurface_t *psurf = model ? &model->surfaces[model->firstmodelsurface] + i : &cl.worldmodel->surfaces[leaf->firstmarksurface[i]];
		if (psurf->lightmaptexturenum >= 0)
		{
			qboolean found = false;
			for (int j = 1 + deps[0].water_count; j < 1 + deps[0].water_count + deps[0].lm_count; j++)
				if (deps[j].lightmap_num == psurf->lightmaptexturenum)
				{
					deps[j].lightmap_styles |= psurf->styles_bitmap;
					found = true;
					break;
				}
			if (!found)
			{
				++deps[0].lm_count;
				deps[deps[0].water_count + deps[0].lm_count].lightmap_num = psurf->lightmaptexturenum;
				deps[deps[0].water_count + deps[0].lm_count].lightmap_styles = psurf->styles_bitmap;
			}
		}
	}

	if (model)
		model->combined_deps = R_AllocDepsData (deps);
	else
		leaf->combined_deps = R_AllocDepsData (deps);
}

// Independent static geometry still needs animated lightstyles and liquid textures
// even when none of its BSP leaves are in the entity PVS.
static uint32_t world_lightmap_styles[MAX_SANITY_LIGHTMAPS];

void R_MarkIndependentWorldDeps (void)
{
	const int worker = Tasks_GetWorkerIndex ();
	for (int i = 0; i < lightmap_count; ++i)
		lightmaps[i].modified[worker] |= world_lightmap_styles[i];
	for (int i = cl.worldmodel->texofs[TEXTYPE_FIRSTLIQUID]; i < cl.worldmodel->texofs[TEXTYPE_LASTLIQUID + 1]; ++i)
	{
		texture_t *texture = cl.worldmodel->textures[cl.worldmodel->usedtextures[i]];
		Atomic_StoreUInt32_Relaxed (&texture->update_warp, true);
	}
}

/*
================
R_MarkDeps
================
*/
void R_MarkDeps (int combined_deps, int worker_index)
{
	combined_brush_deps *deps = &brush_deps_data[combined_deps];
	int					 water_count = deps->water_count;
	int					 lm_count = deps->lm_count;
	int					 i;
	for (i = 0; i < water_count; ++i)
		Atomic_StoreUInt32_Relaxed ((++deps)->update_warp, true);
	for (i = 0, ++deps; i < lm_count; ++i, ++deps)
		lightmaps[deps->lightmap_num].modified[worker_index] |= deps->lightmap_styles;
}

/*
===============
R_TextureAnimation -- johnfitz -- added "frame" param to eliminate use of "currententity" global

Returns the proper texture for a given time and base texture
===============
*/
texture_t *R_TextureAnimation (texture_t *base, int frame)
{
	int relative;
	int count;

	if (frame)
		if (base->alternate_anims)
			base = base->alternate_anims;

	if (!base->anim_total)
		return base;

	relative = (int)(cl.time * 10) % base->anim_total;

	count = 0;
	while (base->anim_min > relative || base->anim_max <= relative)
	{
		base = base->anim_next;
		if (!base)
			Sys_Error ("R_TextureAnimation: broken cycle");
		if (++count > 100)
			Sys_Error ("R_TextureAnimation: infinite cycle");
	}

	return base;
}

/*
================
DrawGLPoly
================
*/
void DrawGLPoly (cb_context_t *cbx, glpoly_t *p, float color[3], float alpha)
{
	const int numverts = p->numverts;
	const int numtriangles = (numverts - 2);
	const int numindices = numtriangles * 3;

	VkBuffer	 vertex_buffer;
	VkDeviceSize vertex_buffer_offset;

	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (numverts * sizeof (basicvertex_t), &vertex_buffer, &vertex_buffer_offset);

	float *v;
	int	   i;
	int	   current_index = 0;

	v = p->verts[0];
	for (i = 0; i < numverts; ++i, v += VERTEXSIZE)
	{
		vertices[i].position[0] = v[0];
		vertices[i].position[1] = v[1];
		vertices[i].position[2] = v[2];
		vertices[i].texcoord[0] = v[3];
		vertices[i].texcoord[1] = v[4];
		vertices[i].color[0] = color[0] * 255.0f;
		vertices[i].color[1] = color[1] * 255.0f;
		vertices[i].color[2] = color[2] * 255.0f;
		vertices[i].color[3] = alpha * 255.0f;
	}

	// I don't know the maximum poly size quake maps can have, so just in case fall back to dynamic allocations
	// TODO: Find out if it's necessary
	if (numindices > FAN_INDEX_BUFFER_SIZE)
	{
		VkBuffer	 index_buffer;
		VkDeviceSize index_buffer_offset;

		uint16_t *indices = (uint16_t *)R_IndexAllocate (numindices * sizeof (uint16_t), &index_buffer, &index_buffer_offset);
		for (i = 0; i < numtriangles; ++i)
		{
			indices[current_index++] = 0;
			indices[current_index++] = 1 + i;
			indices[current_index++] = 2 + i;
		}
		vulkan_globals.vk_cmd_bind_index_buffer (cbx->cb, index_buffer, index_buffer_offset, VK_INDEX_TYPE_UINT16);
	}
	else
		vulkan_globals.vk_cmd_bind_index_buffer (cbx->cb, vulkan_globals.fan_index_buffer, 0, VK_INDEX_TYPE_UINT16);

	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &vertex_buffer, &vertex_buffer_offset);
	vulkan_globals.vk_cmd_draw_indexed (cbx->cb, numindices, 1, 0, 0, 0);
}

/*
=============================================================

	BRUSH MODELS

=============================================================
*/

/*
================
R_RecursiveNode
================
*/
static void R_RecursiveNode (
	mnode_t *node, qmodel_t *model, vec3_t modelorg, int chain, int *brushpolys, int *surfs_visited, int worker_index, qboolean water_transparent_only)
{
	if (node->contents >= 0)
	{
		mplane_t *plane = node->plane;
		float	  dot = (plane->type < 3 ? modelorg[plane->type] : DotProduct (modelorg, plane->normal)) - plane->dist;

		// recurse down the children, front side first (chained surfaces are drawn in reverse order)
		R_RecursiveNode (node->children[dot < 0], model, modelorg, chain, brushpolys, surfs_visited, worker_index, water_transparent_only);

		msurface_t *surf = model->surfaces + node->firstsurface;
		for (int i = node->numsurfaces; i > 0; --i, surf++)
			if (((surf->flags & SURF_PLANEBACK && dot < -BACKFACE_EPSILON) || (!(surf->flags & SURF_PLANEBACK) && dot > BACKFACE_EPSILON)) &&
				(!water_transparent_only || (surf->flags & SURF_DRAWTURB && GL_WaterAlphaForSurface (surf) != 1)))
			{
				R_ChainSurface (surf, chain);
				++(*brushpolys);
				if (!r_gpulightmapupdate.value)
					R_RenderDynamicLightmaps (surf);
				else if (surf->lightmaptexturenum >= 0)
					lightmaps[surf->lightmaptexturenum].modified[worker_index] |= surf->styles_bitmap;
			}
		*surfs_visited += node->numsurfaces;

		R_RecursiveNode (node->children[dot >= 0], model, modelorg, chain, brushpolys, surfs_visited, worker_index, water_transparent_only);
	}
}

/*
=================
R_ClearBModelInstanceClaims
=================
*/
void R_ClearBModelInstanceClaims (void)
{
	bmodel_instances_index = current_compute_buffer_index;
	memset ((void *)bmodel_instance_claims, 0, num_worldmodel_submodels * sizeof (bmodel_instance_claims[0]));
}

/*
=================
R_ClaimBModelInstance
=================
*/
static qboolean R_ClaimBModelInstance (entity_t *e, int submodel)
{
	uint64_t expected = 0;
	if (Atomic_CompareExchangeUInt64 (&bmodel_instance_claims[submodel], &expected, (uint64_t)(uintptr_t)e))
		return true;
	return expected == (uint64_t)(uintptr_t)e;
}

/*
=================
R_IndirectBrush
=================
*/
qboolean R_IndirectBrush (entity_t *e)
{
	assert (e->model->type == mod_brush);
	const qboolean transparent_entity = ENTALPHA_DECODE (e->alpha) != 1.0f;
	const qboolean has_water = brush_deps_data[e->model->combined_deps].water_count != 0;
	// the indirect path only knows global water alpha, so entities with fixed alpha need per-entity drawing
	const qboolean fixed_alpha_water = e->alpha != ENTALPHA_DEFAULT && has_water;
	// without OIT, water needs the stable draw order of the texture chains even in indirect mode
	const qboolean alpha_sorted = !R_UseOIT () && (transparent_entity || has_water);
	if (!indirect || transparent_entity || fixed_alpha_water || alpha_sorted || (e->frame != 0) || (e->model->name[0] != '*'))
		return false;
	const qboolean transformed =
		e->origin[0] || e->origin[1] || e->origin[2] || e->angles[0] || e->angles[1] || e->angles[2] || (R_EntityModelScale (e) != 1.0f);
	// sky surfaces are drawn with pipelines that don't apply instance transforms
	if (transformed && (e->model->used_specials & SURF_DRAWSKY))
		return false;
	const int submodel = atoi (e->model->name + 1);
	if ((submodel <= 0) || (submodel >= num_worldmodel_submodels))
		return !transformed;
	return R_ClaimBModelInstance (e, submodel);
}

/*
=================
R_DrawBrushModel
=================
*/
void R_DrawBrushModel (cb_context_t *cbx, entity_t *e, int chain, int *brushpolys, qboolean sort, qboolean water_opaque_only, qboolean water_transparent_only)
{
	int			i, k;
	msurface_t *psurf;
	float		dot;
	mplane_t   *pplane;
	qmodel_t   *clmodel;
	vec3_t		modelorg;

	if (R_CullModelForEntity (e))
		return;

	clmodel = e->model;

	if (!water_opaque_only && !water_transparent_only && R_IndirectBrush (e))
	{
		const int submodel = atoi (clmodel->name + 1);
		if ((submodel > 0) && (submodel < num_worldmodel_submodels))
		{
			bmodel_instance_t *instance = bmodel_instances_buffer_mapped + ((size_t)bmodel_instances_index * MAX_MODELS) + submodel;

			vec3_t e_angles;
			VectorCopy (e->angles, e_angles);
			e_angles[0] = -e_angles[0]; // stupid quake bug
			float model_matrix[16];
			IdentityMatrix (model_matrix);
			R_RotateForEntityScale (model_matrix, e->origin, e_angles, R_EntityModelScale (e));
			for (int row = 0; row < 3; ++row)
				for (int col = 0; col < 4; ++col)
					instance->transform[row][col] = model_matrix[(col * 4) + row];

			// same backface culling origin as the per-entity path below: rotated into model space, unscaled
			VectorSubtract (r_refdef.vieworg, e->origin, modelorg);
			if (e->angles[0] || e->angles[1] || e->angles[2])
			{
				vec3_t temp;
				vec3_t forward, right, up;

				VectorCopy (modelorg, temp);
				AngleVectors (e->angles, forward, right, up);
				modelorg[0] = DotProduct (temp, forward);
				modelorg[1] = -DotProduct (temp, right);
				modelorg[2] = DotProduct (temp, up);
			}
			VectorCopy (modelorg, instance->local_vieworg);
			instance->local_vieworg[3] = e->is_static;
		}

		// indirect mark
		int				 start = clmodel->firstmodelsurface;
		int				 end = start + clmodel->nummodelsurfaces;
		int				 startword = start / 32;
		int				 endword = end / 32;
		atomic_uint32_t *surfvis = (atomic_uint32_t *)cl.worldmodel->surfvis;
		if (startword == endword)
			Atomic_OrUInt32 (&surfvis[startword], (1u << end % 32) - (1u << start % 32));
		else
		{
			uint32_t supress_warning = (1u << start % 32);
			Atomic_OrUInt32 (&surfvis[startword], (1ull << 32) - supress_warning);
			for (i = startword + 1; i < endword; i++)
				Atomic_StoreUInt32 (&surfvis[i], 0xFFFFFFFF);
			if (end % 32)
				Atomic_OrUInt32 (&surfvis[endword], (1u << end % 32) - 1);
		}
		R_MarkDeps (clmodel->combined_deps, Tasks_GetWorkerIndex ());
		return;
	}

	VectorSubtract (r_refdef.vieworg, e->origin, modelorg);
	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		vec3_t temp;
		vec3_t forward, right, up;

		VectorCopy (modelorg, temp);
		AngleVectors (e->angles, forward, right, up);
		modelorg[0] = DotProduct (temp, forward);
		modelorg[1] = -DotProduct (temp, right);
		modelorg[2] = DotProduct (temp, up);
	}

	psurf = &clmodel->surfaces[clmodel->firstmodelsurface];

	// calculate dynamic lighting for bmodel if it's not an
	// instanced model
	if (!r_gpulightmapupdate.value && clmodel->firstmodelsurface != 0)
	{
		for (k = 0; k < MAX_DLIGHTS; k++)
		{
			if ((cl_dlights[k].die < cl.time) || (!cl_dlights[k].radius))
				continue;

			// transform the light into entity space, the surfaces and nodes of moved brush models are in model space
			dlight_t local_light = cl_dlights[k];
			VectorSubtract (local_light.origin, e->origin, local_light.origin);
			if (e->angles[0] || e->angles[1] || e->angles[2])
			{
				vec3_t temp;
				vec3_t forward, right, up;

				VectorCopy (local_light.origin, temp);
				AngleVectors (e->angles, forward, right, up);
				local_light.origin[0] = DotProduct (temp, forward);
				local_light.origin[1] = -DotProduct (temp, right);
				local_light.origin[2] = DotProduct (temp, up);
			}
			VectorCopy (local_light.origin, lightmap_dlight_origins[k]); // for R_AddDynamicLights
			R_MarkLights (&local_light, k, clmodel->nodes + clmodel->hulls[0].firstclipnode);
		}
	}

	vec3_t e_angles;
	VectorCopy (e->angles, e_angles);
	e_angles[0] = -e_angles[0]; // stupid quake bug
	float model_matrix[16];
	IdentityMatrix (model_matrix);
	R_RotateForEntityScale (model_matrix, e->origin, e_angles, R_EntityModelScale (e));

	float mvp[16];
	memcpy (mvp, vulkan_globals.view_projection_matrix, 16 * sizeof (float));
	MatrixMultiply (mvp, model_matrix);

	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), mvp);
	/* Each surface adds at most one batch, so a full capture leaves this entity
	 * native instead of failing the whole frame's receiver. */
	cb_context_t *surface_cbx = cbx;
	rc_receiver_world_capture_t *brush_capture = cbx->receiver_brush_capture;
	if (brush_capture && cbx->receiver_brush_context && !sort && !water_transparent_only && e->alpha == ENTALPHA_DEFAULT &&
		brush_capture->count + (uint32_t)clmodel->nummodelsurfaces <= brush_capture->capacity)
	{
		surface_cbx = cbx->receiver_brush_context;
		surface_cbx->receiver_world_capture = brush_capture;
		surface_cbx->receiver_mvp = mvp;
		surface_cbx->kru_object = R_KRU_TrackObject (e, clmodel, model_matrix, 0, 0, 0);
		R_PushConstants (surface_cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), mvp);
	}
	R_ClearTextureChains (clmodel, chain);
	const int worker_index = Tasks_GetWorkerIndex ();
	if (sort && !clmodel->bogus_tree)
	{
		mnode_t *head = &clmodel->nodes[clmodel->hulls[0].firstclipnode];
		int		 surfs_visited = 0;
		R_RecursiveNode (head, clmodel, modelorg, chain, brushpolys, &surfs_visited, worker_index, water_transparent_only);
		if (surfs_visited != clmodel->nummodelsurfaces)
		{
			Con_DPrintf ("model %s nummodelsurfaces %d != node tree numsurfaces sum %d\n", clmodel->name, clmodel->nummodelsurfaces, surfs_visited);
			clmodel->bogus_tree = true;
			R_ClearTextureChains (clmodel, chain);
		}
	}
	if (!sort || clmodel->bogus_tree)
		for (i = 0; i < clmodel->nummodelsurfaces; i++, psurf++)
		{
			if (water_opaque_only && psurf->flags & SURF_DRAWTURB && GL_WaterAlphaForSurface (psurf) != 1)
				continue;
			if (water_transparent_only && (!(psurf->flags & SURF_DRAWTURB) || GL_WaterAlphaForSurface (psurf) == 1))
				continue;
			pplane = psurf->plane;
			dot = DotProduct (modelorg, pplane->normal) - pplane->dist;
			if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) || (!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
			{
				R_ChainSurface (psurf, chain);
				++(*brushpolys);
				if (!r_gpulightmapupdate.value)
					R_RenderDynamicLightmaps (psurf);
				else if (psurf->lightmaptexturenum >= 0)
					lightmaps[psurf->lightmaptexturenum].modified[worker_index] |= psurf->styles_bitmap;
			}
		}

	if (!water_transparent_only)
		R_DrawTextureChains (surface_cbx, clmodel, e, chain);
	if (surface_cbx != cbx)
	{
		surface_cbx->receiver_world_capture = NULL;
		surface_cbx->receiver_mvp = NULL;
		surface_cbx->kru_object = 0;
		R_PushConstants (surface_cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), vulkan_globals.view_projection_matrix);
	}
	if (clmodel->used_specials & SURF_DRAWTURB)
		R_DrawTextureChains_Water (cbx, clmodel, e, chain, water_opaque_only, water_transparent_only);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), vulkan_globals.view_projection_matrix);
}

/*
=================
R_DrawBrushModel_ShowTris -- johnfitz
=================
*/
void R_DrawBrushModel_ShowTris (cb_context_t *cbx, entity_t *e)
{
	int			i;
	msurface_t *psurf;
	float		dot;
	mplane_t   *pplane;
	qmodel_t   *clmodel;
	float		color[] = {1.0f, 1.0f, 1.0f};
	const float alpha = 1.0f;
	vec3_t		modelorg;

	if (R_CullModelForEntity (e) || R_IndirectBrush (e))
		return;

	clmodel = e->model;

	VectorSubtract (r_refdef.vieworg, e->origin, modelorg);
	if (e->angles[0] || e->angles[1] || e->angles[2])
	{
		vec3_t temp;
		vec3_t forward, right, up;

		VectorCopy (modelorg, temp);
		AngleVectors (e->angles, forward, right, up);
		modelorg[0] = DotProduct (temp, forward);
		modelorg[1] = -DotProduct (temp, right);
		modelorg[2] = DotProduct (temp, up);
	}

	psurf = &clmodel->surfaces[clmodel->firstmodelsurface];

	e->angles[0] = -e->angles[0]; // stupid quake bug
	float model_matrix[16];
	IdentityMatrix (model_matrix);
	R_RotateForEntityScale (model_matrix, e->origin, e->angles, R_EntityModelScale (e));
	e->angles[0] = -e->angles[0]; // stupid quake bug

	float mvp[16];
	memcpy (mvp, vulkan_globals.view_projection_matrix, 16 * sizeof (float));
	MatrixMultiply (mvp, model_matrix);

	if (r_showtris.value == 1)
		R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.showtris_pipeline[cbx->pipeline_variant]);
	else
		R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.showtris_depth_test_pipeline[cbx->pipeline_variant]);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), mvp);

	//
	// draw it
	//
	for (i = 0; i < clmodel->nummodelsurfaces; i++, psurf++)
	{
		pplane = psurf->plane;
		dot = DotProduct (modelorg, pplane->normal) - pplane->dist;
		if (((psurf->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) || (!(psurf->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON)))
		{
			DrawGLPoly (cbx, psurf->polys, color, alpha);
		}
	}

	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), vulkan_globals.view_projection_matrix);
}

#if defined(VK_EXT_mesh_shader)
static void R_DrawMeshletBatch (cb_context_t *cbx, int material, texture_t *texture)
{
	const int fullbright = gl_fullbrights.value && texture->fullbright && !r_lightmap_cheatsafe;
	const int quantized = vid_filter.value != 0 && vid_palettize.value != 0;
	const int pipeline_index = fullbright + quantized * 8;
	const int lm_index = indirect_draws[material].lightmap_idx;
	gltexture_t *lightmap = (r_fullbright_cheatsafe || lm_index < 0) ? greylightmap : lightmaps[lm_index].texture;
	VkDescriptorSet textures[3] = {
		(r_lightmap_cheatsafe ? greytexture : texture->gltexture)->descriptor_set,
		lightmap->descriptor_set,
		(fullbright ? texture->fullbright : nulltexture)->descriptor_set};
	vulkan_pipeline_t pipeline = meshlet_world.task_active ? vulkan_globals.world_task_pipelines[cbx->pipeline_variant][pipeline_index]
																 : vulkan_globals.world_mesh_pipelines[cbx->pipeline_variant][pipeline_index];
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	vkCmdSetDepthBias (cbx->cb, 0.0f, 0.0f, 0.0f);
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout.handle, 0, 3, textures, 0, NULL);
	VkDescriptorSet mesh_set = meshlet_world.mesh_sets[GL_RenderFrameSlot ()];
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout.handle, 4, 1, &mesh_set, 0, NULL);

	typedef struct
	{
		float mvp[16], fog[4], alpha;
		uint32_t instance_base, first, flags;
		float pixel_guard;
		uint32_t batch_count, padding[2];
		float vieworg[3], reserved;
	} mesh_push_t;
	mesh_push_t pc = {0};
	COMPILE_TIME_ASSERT (world_mesh_push_constants, sizeof (mesh_push_t) == 128 && offsetof (mesh_push_t, first) == 88 && offsetof (mesh_push_t, batch_count) == 100 && offsetof (mesh_push_t, vieworg) == 112);
	memcpy (pc.mvp, vulkan_globals.view_projection_matrix, sizeof (pc.mvp));
	Fog_GetColor (pc.fog);
	for (int i = 0; i < 3; ++i)
		pc.fog[i] = CLAMP (0.0f, pc.fog[i], 1.0f);
	pc.fog[3] = Fog_GetDensity () / 64.0f;
	pc.alpha = 1.0f;
	pc.flags = meshlet_world.mesh_depth ? 1u : 0u;
	pc.pixel_guard = 1.0f / (float)q_max (1, q_min (r_scene_vrect.width, r_scene_vrect.height));
	VectorCopy (r_refdef.vieworg, pc.vieworg);
	const uint32_t end = meshlet_world.mesh_first[material] + meshlet_world.mesh_count[material];
	const VkShaderStageFlags stages = pipeline.layout.push_constant_range.stageFlags;
	for (pc.first = meshlet_world.mesh_first[material]; pc.first < end;)
	{
		uint32_t count, groups;
		if (meshlet_world.task_active)
		{
			const uint32_t max_groups = q_min (vulkan_globals.task_shader_max_workgroups, UINT32_MAX / 32u);
			count = q_min (end - pc.first, max_groups * 32u);
			groups = 1u + (count - 1u) / 32u;
		}
		else
		{
			count = q_min (end - pc.first, vulkan_globals.mesh_shader_max_workgroups);
			groups = count;
		}
		pc.batch_count = count;
		vkCmdPushConstants (cbx->cb, pipeline.layout.handle, stages, 0, sizeof (pc), &pc);
		vulkan_globals.vk_cmd_draw_mesh_tasks (cbx->cb, groups, 1, 1);
		pc.first += count;
	}
}
#endif

/*
=============
R_DrawIndirectBrushes
=============
*/
void R_DrawIndirectBrushes (cb_context_t *cbx, qboolean draw_water, qboolean transparent_water, qboolean draw_sky, int index)
{
	assert (!draw_water || !draw_sky);

	R_BeginDebugUtilsLabel (cbx, "Indirect Brushes");

	VkDeviceSize offset = 0;
	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &bmodel_vertex_buffer, &offset);
	vulkan_globals.vk_cmd_bind_index_buffer (cbx->cb, indirect_index_buffer, 0, VK_INDEX_TYPE_UINT32);

	if (!draw_sky)
	{
		vulkan_globals.vk_cmd_bind_descriptor_sets (
			cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 2, 1, &nulltexture->descriptor_set, 0, NULL);
		if (r_lightmap_cheatsafe)
			vulkan_globals.vk_cmd_bind_descriptor_sets (
				cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 0, 1, &greytexture->descriptor_set, 0, NULL);
		vulkan_globals.vk_cmd_bind_descriptor_sets (
			cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 4, 1, &vulkan_globals.bmodel_instances_desc_set, 0, NULL);
		const uint32_t instance_base = ((uint32_t)bmodel_instances_index * MAX_MODELS) + 1;
		R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 21 * sizeof (float), sizeof (uint32_t), &instance_base);
	}

	gltexture_t *lastfullbright = NULL;
	gltexture_t *lastlightmap = NULL;
	gltexture_t *lasttexture = NULL;
	float		 last_alpha = FLT_MAX;
	float		 last_constant_factor = FLT_MAX;
#if defined(VK_EXT_mesh_shader)
	qboolean was_mesh = false;
#endif

	int part_size = (used_indirect_draws + NUM_WORLD_CBX - 1) / NUM_WORLD_CBX;
	int start = index < 0 ? 0 : part_size * index;
	int end = index < 0 ? used_indirect_draws : q_min (part_size * (index + 1), used_indirect_draws);

	for (int i = start; i < end; i++)
	{
		texture_t	*t = indirect_draws[i].texture;
		texture_t	*texture = R_TextureAnimation (t, 0);
		gltexture_t *gl_texture = draw_water ? texture->warpimage : texture->gltexture;

		if (!draw_sky && !gl_texture)
			continue;
		if (draw_water != TEXTYPE_ISLIQUID (texture->type))
			continue;
		if (draw_sky != (texture->type == TEXTYPE_SKY))
			continue;

#if defined(VK_EXT_mesh_shader)
		if (meshlet_world.mesh_active && r_drawworld_cheatsafe && !draw_water && !draw_sky && meshlet_world.mesh_count[i])
		{
			R_DrawMeshletBatch (cbx, i, texture);
			was_mesh = true;
			continue;
		}
		if (was_mesh)
		{
			// Switching incompatible pipeline layouts resets push constants and
			// descriptor bindings. Restore the indexed world state.
			R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipelines[cbx->pipeline_variant][0]);
			R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), vulkan_globals.view_projection_matrix);
			Fog_EnableGFog (cbx);
			const uint32_t instance_base = ((uint32_t)bmodel_instances_index * MAX_MODELS) + 1;
			R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 21 * sizeof (float), sizeof (instance_base), &instance_base);
			vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle,
				4, 1, &vulkan_globals.bmodel_instances_desc_set, 0, NULL);
			vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle,
				2, 1, &nulltexture->descriptor_set, 0, NULL);
			if (r_lightmap_cheatsafe)
				vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle,
					0, 1, &greytexture->descriptor_set, 0, NULL);
			lasttexture = lastfullbright = lastlightmap = NULL;
			last_constant_factor = FLT_MAX;
			was_mesh = false;
		}
#endif
		if (!draw_sky && !r_lightmap_cheatsafe && lasttexture != gl_texture)
		{
			vulkan_globals.vk_cmd_bind_descriptor_sets (
				cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 0, 1, &gl_texture->descriptor_set, 0, NULL);
			lasttexture = gl_texture;
		}

		float alpha = 1.0f;
		if (draw_water)
		{
			alpha = GL_WaterAlphaForTextureType (texture->type);

			if ((alpha < 1.0f) != transparent_water)
				continue;

			if (alpha != last_alpha)
			{
				R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 20 * sizeof (float), 1 * sizeof (float), &alpha);
				last_alpha = alpha;
			}
		}

		qboolean	 fullbright_enabled = false;
		gltexture_t *fullbright;
		if (!draw_sky && gl_fullbrights.value && (fullbright = R_TextureAnimation (t, 0)->fullbright) && !r_lightmap_cheatsafe)
		{
			fullbright_enabled = true;
			if (lastfullbright != fullbright)
			{
				vulkan_globals.vk_cmd_bind_descriptor_sets (
					cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 2, 1, &fullbright->descriptor_set, 0, NULL);
				lastfullbright = fullbright;
			}
		}

		if (!draw_sky)
		{
			const qboolean alpha_test = texture->type == TEXTYPE_CUTOUT ||
				(texture->gltexture && (texture->gltexture->flags & TEXPREF_ALPHACUTOUT));
			const qboolean alpha_blend = alpha < 1.0f;
			int			   pipeline_index =
				(fullbright_enabled ? 1 : 0) + (alpha_test ? 2 : 0) + (alpha_blend ? 4 : 0) + (vid_filter.value != 0 && vid_palettize.value != 0 ? 8 : 0);
			vulkan_pipeline_t pipeline = R_PipelineForSubpassType (
				cbx->subpass_type, vulkan_globals.world_pipelines[cbx->pipeline_variant][pipeline_index], vulkan_globals.world_wboit_pipelines[pipeline_index],
				vulkan_globals.world_mboit_moment_pipelines[pipeline_index], vulkan_globals.world_mboit_composite_pipelines[pipeline_index]);
			const rc_graphics_t *radiance = RCGraphics_Frame ();
			if (radiance)
				pipeline = RCGraphics_WorldPipeline (radiance, cbx->subpass_type, cbx->pipeline_variant, pipeline_index);
			R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
			const VkDescriptorSet openpbr_set =
				OpenPBR_TextureSetScaled ((draw_water || r_lightmap_cheatsafe) ? NULL : gl_texture, Mod_TextureEmissionScale (texture));
			if (radiance)
			{
				RCGraphics_BindFrame (cbx);
				RCGraphics_BindMaterial (cbx, openpbr_set);
			}
			if (draw_water)
			{
				/* Lava keeps Quake's unlit warp appearance while still using
				 * the Radiance pipeline and its ordinary transparency paths. */
				const uint32_t liquid_instance_base = (((uint32_t)bmodel_instances_index * MAX_MODELS) + 1) |
					((radiance && texture->type == TEXTYPE_LAVA) ? UINT32_C (0x80000000) : 0);
				R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 21 * sizeof (float), sizeof (liquid_instance_base), &liquid_instance_base);
			}

			const qboolean is_decal = indirect_draws[i].is_decal;
			qboolean	   use_zbias = INDIRECT_ZBIAS && gl_zfix.value && indirect_draws[i].is_bmodel && !is_decal;
			float		   constant_factor = 0.0f, slope_factor = 0.0f;
			if (use_zbias)
			{
				if (vulkan_globals.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT || vulkan_globals.depth_format == VK_FORMAT_D32_SFLOAT)
				{
					constant_factor = -4.f;
					slope_factor = -0.125f;
				}
				else
				{
					constant_factor = -1.f;
					slope_factor = -0.25f;
				}
			}
			if (last_constant_factor != constant_factor)
			{
				vkCmdSetDepthBias (cbx->cb, constant_factor, 0.0f, slope_factor);
				last_constant_factor = constant_factor;
			}

			const int	 lm_idx = indirect_draws[i].lightmap_idx;
			gltexture_t *lightmap_texture = (r_fullbright_cheatsafe || lm_idx < 0) ? greylightmap : lightmaps[lm_idx].texture;
			if (lastlightmap != lightmap_texture)
			{
				vulkan_globals.vk_cmd_bind_descriptor_sets (
					cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 1, 1, &lightmap_texture->descriptor_set, 0, NULL);
				lastlightmap = lightmap_texture;
			}

			/* The receiver replays this same GPU-built command in its prepass and
			 * forward draw, so both see one triangle order within the frame. */
			if (cbx->receiver_world_capture && !alpha_blend)
			{
				rc_receiver_world_draw_t draw = {0};
				rc_receiver_forward_material_t material = {0};
				draw.vertex_buffer = bmodel_vertex_buffer;
				draw.index_buffer = indirect_index_buffer;
				draw.index_type = VK_INDEX_TYPE_UINT32;
				draw.indirect_buffer = indirect_buffer;
				draw.indirect_offset = i * sizeof (VkDrawIndexedIndirectCommand);
				draw.diffuse_set = r_lightmap_cheatsafe ? greytexture->descriptor_set : gl_texture->descriptor_set;
				draw.instance_set = vulkan_globals.bmodel_instances_desc_set;
				draw.camera_set = RCGraphics_FrameDescriptor ();
				draw.alpha_test = alpha_test;
				draw.instance_base = (((uint32_t)bmodel_instances_index * MAX_MODELS) + 1) |
					((draw_water && radiance && texture->type == TEXTYPE_LAVA) ? UINT32_C (0x80000000) : 0);
				draw.depth_bias_constant = constant_factor;
				draw.depth_bias_slope = slope_factor;
				memcpy (draw.mvp, vulkan_globals.view_projection_matrix, sizeof (draw.mvp));
				material.lightmap_set = lightmap_texture->descriptor_set;
				material.fullbright_set = fullbright_enabled ? fullbright->descriptor_set : nulltexture->descriptor_set;
				material.fullbright = fullbright_enabled;
				material.openpbr_set = OpenPBR_Active () ? openpbr_set : VK_NULL_HANDLE;
				float fog[4];
				Fog_GetColor (fog);
				for (int c = 0; c < 3; ++c)
					material.fog_color[c] = CLAMP (0.0f, fog[c], 1.0f);
				material.fog_density = Fog_GetDensity () / 64.0f;
				material.alpha = 1.0f;
				RCReceiverCapture_Add (cbx->receiver_world_capture, &draw, &material);
			}
		}

		vulkan_globals.vk_cmd_draw_indexed_indirect (cbx->cb, indirect_buffer, i * sizeof (VkDrawIndexedIndirectCommand), 1, 0);
	}

	R_EndDebugUtilsLabel (cbx);
}

/*
=============
R_MeshletsDrawWorld

Mesh-shader batches have no indexed command for the receiver to replay.
=============
*/
qboolean R_MeshletsDrawWorld (void)
{
	return meshlet_world.mesh_active;
}

/*
=============
R_DrawIndirectBrushes_ShowTris
=============
*/
void R_DrawIndirectBrushes_ShowTris (cb_context_t *cbx)
{
	R_BindPipeline (
		cbx, VK_PIPELINE_BIND_POINT_GRAPHICS,
		r_showtris.value == 1 ? vulkan_globals.showtris_indirect_pipeline[cbx->pipeline_variant]
							  : vulkan_globals.showtris_indirect_depth_test_pipeline[cbx->pipeline_variant]);

	vulkan_globals.vk_cmd_bind_descriptor_sets (
		cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.world_pipeline_layout.handle, 4, 1, &vulkan_globals.bmodel_instances_desc_set, 0, NULL);
	const uint32_t instance_base = ((uint32_t)bmodel_instances_index * MAX_MODELS) + 1;
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 21 * sizeof (float), sizeof (uint32_t), &instance_base);

	VkDeviceSize offset = 0;
	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &bmodel_vertex_buffer, &offset);
	vulkan_globals.vk_cmd_bind_index_buffer (cbx->cb, indirect_index_buffer, 0, VK_INDEX_TYPE_UINT32);

	if (vulkan_globals.multi_draw_indirect)
		vulkan_globals.vk_cmd_draw_indexed_indirect (cbx->cb, indirect_buffer, 0, used_indirect_draws, sizeof (VkDrawIndexedIndirectCommand));
	else
		for (int i = 0; i < used_indirect_draws; i++)
			vulkan_globals.vk_cmd_draw_indexed_indirect (cbx->cb, indirect_buffer, i * sizeof (VkDrawIndexedIndirectCommand), 1, 0);
}

/*
=============================================================

	LIGHTMAPS

=============================================================
*/

/*
================
R_RenderDynamicLightmaps
called during rendering
================
*/
void R_RenderDynamicLightmaps (msurface_t *fa)
{
	byte	 *base;
	int		  maps;
	glRect_t *theRect;
	int		  smax, tmax;

	if (fa->flags & SURF_DRAWTILED) // johnfitz -- not a lightmapped surface
		return;

	// check for lightmap modification
	for (maps = 0; maps < MAXLIGHTMAPS && fa->styles[maps] != 255; maps++)
		if (d_lightstylevalue[fa->styles[maps]] != fa->cached_light[maps])
			goto dynamic;

	if (fa->dlightframe == r_framecount // dynamic this frame
		|| fa->cached_dlight)			// dynamic previously
	{
	dynamic:
		if (r_dynamic.value)
		{
			struct lightmap_s *lm = &lightmaps[fa->lightmaptexturenum];
			lm->modified[Tasks_GetWorkerIndex ()] = true;
			theRect = &lm->rectchange;
			if (fa->light_t < theRect->t)
			{
				if (theRect->h)
					theRect->h += theRect->t - fa->light_t;
				theRect->t = fa->light_t;
			}
			if (fa->light_s < theRect->l)
			{
				if (theRect->w)
					theRect->w += theRect->l - fa->light_s;
				theRect->l = fa->light_s;
			}
			smax = (fa->extents[0] >> 4) + 1;
			tmax = (fa->extents[1] >> 4) + 1;
			if ((theRect->w + theRect->l) < (fa->light_s + smax))
				theRect->w = (fa->light_s - theRect->l) + smax;
			if ((theRect->h + theRect->t) < (fa->light_t + tmax))
				theRect->h = (fa->light_t - theRect->t) + tmax;
			base = lm->data;
			base += fa->light_t * LMBLOCK_WIDTH * LIGHTMAP_BYTES + fa->light_s * LIGHTMAP_BYTES;
			R_BuildLightMap (fa, base, LMBLOCK_WIDTH * LIGHTMAP_BYTES);
		}
	}
}

/*
========================
AllocBlock -- returns a texture number and the position inside it
========================
*/
static int AllocBlock (int w, int h, int *x, int *y)
{
	int i, j, k, l;
	int texnum;

	for (texnum = last_lightmap_allocated; texnum < MAX_SANITY_LIGHTMAPS; texnum++)
	{
		if (texnum == lightmap_count)
		{
			lightmap_count++;
			lightmaps = (struct lightmap_s *)Mem_Realloc (lightmaps, sizeof (*lightmaps) * lightmap_count);
			memset (&lightmaps[texnum], 0, sizeof (lightmaps[texnum]));
			lightmaps[texnum].data = (byte *)Mem_Alloc (LIGHTMAP_BYTES * LMBLOCK_WIDTH * LMBLOCK_HEIGHT);
			for (i = 0; i < MAXLIGHTMAPS * 3 / 4; ++i)
				lightmaps[texnum].lightstyle_data[i] = (byte *)Mem_Alloc (LIGHTMAP_BYTES * LMBLOCK_WIDTH * LMBLOCK_HEIGHT);
			lightmaps[texnum].surface_indices = (uint32_t *)Mem_Alloc (sizeof (uint32_t) * LMBLOCK_WIDTH * LMBLOCK_HEIGHT);
			memset (lightmaps[texnum].surface_indices, 0xFF, 4 * LMBLOCK_WIDTH * LMBLOCK_HEIGHT);
			lightmaps[texnum].workgroup_bounds = (lm_compute_workgroup_bounds_t *)Mem_Alloc (WORKGROUP_BOUNDS_BUFFER_SIZE);
			for (i = 0; i < (LMBLOCK_WIDTH / 8) * (LMBLOCK_HEIGHT / 8); ++i)
			{
				for (j = 0; j < 3; ++j)
				{
					lightmaps[texnum].workgroup_bounds[i].mins[j] = FLT_MAX;
					lightmaps[texnum].workgroup_bounds[i].maxs[j] = -FLT_MAX;
				}
				lightmaps[texnum].workgroup_bounds[i].submodel = LM_WORKGROUP_SUBMODEL_EMPTY;
			}
			for (l = 0; l < LMBLOCK_HEIGHT / LM_CULL_BLOCK_H; l++)
				for (k = 0; k < LMBLOCK_WIDTH / LM_CULL_BLOCK_W; k++)
					for (j = 0; j < 3; ++j)
					{
						lightmaps[texnum].global_bounds[l][k].mins[j] = FLT_MAX;
						lightmaps[texnum].global_bounds[l][k].maxs[j] = -FLT_MAX;
					}
			memset (lightmaps[texnum].cached_light, -1, sizeof (lightmaps[texnum].cached_light));
			memset (used_columns[texnum], 0, sizeof (used_columns[texnum]));
			last_lightmap_allocated = texnum;
		}

		i = SizeToBin (w);
		if (columns[i] < 0 || rows[i] + h - shelf_idx[i] * SHELF_HEIGHT > SHELF_HEIGHT) // need another shelf
		{
			while (used_columns[lightmap_idx[i]][shelf_idx[i]] + BinToSize (i) > LMBLOCK_WIDTH)
			{
				if (++shelf_idx[i] < SHELVES)
					continue;
				shelf_idx[i] = 0;
				if (++lightmap_idx[i] == lightmap_count)
					break;
			}
			if (lightmap_idx[i] == lightmap_count) // need another lightmap
				continue;

			columns[i] = used_columns[lightmap_idx[i]][shelf_idx[i]];
			used_columns[lightmap_idx[i]][shelf_idx[i]] += BinToSize (i);
			rows[i] = shelf_idx[i] * SHELF_HEIGHT;
		}
		*x = columns[i];
		*y = rows[i];
		rows[i] += h;
		return lightmap_idx[i];
	}

	Sys_Error ("AllocBlock: full");
	return 0; // johnfitz -- shut up compiler
}

mvertex_t *r_pcurrentvertbase;
qmodel_t  *currentmodel;

int nColinElim;

/*
===============
R_AssignSurfaceIndex
===============
*/
static void R_AssignSurfaceIndex (msurface_t *surf, uint32_t index, uint32_t *surface_indices, int stride)
{
	int width = (surf->extents[0] >> 4) + 1;
	int height = (surf->extents[1] >> 4) + 1;

	stride -= width;
	while (height-- > 0)
	{
		int i;
		for (i = 0; i < width; i++)
		{
			*surface_indices++ = index;
		}
		surface_indices += stride;
	}
}

/*
===============
R_FillLightstyleTexture
===============
*/
static void R_FillLightstyleTextures (msurface_t *surf, byte **lightstyles, int stride)
{
	int	  smax, tmax;
	byte *lightmap;
	int	  maps;

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	lightmap = surf->samples;

	// add all the lightmaps
	if (lightmap)
	{
		for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; ++maps)
		{
			for (int s = 0; s < smax; s += CLAMP (1, smax - s - 1, 8))
				for (int t = 0; t < tmax; t += CLAMP (1, tmax - t - 1, 8))
					lightmaps[surf->lightmaptexturenum]
						.used_lightstyles[(surf->light_t + t) / LM_CULL_BLOCK_H][(surf->light_s + s) / LM_CULL_BLOCK_W][surf->styles[maps]] = true;
			if (maps % 4 != 3)
			{
				byte *outptr = lightstyles[maps / 4 * 3 + maps % 4];
				int	  height = tmax;
				while (height-- > 0)
				{
					int i;
					for (i = 0; i < smax; i++)
					{
						*outptr++ = *lightmap++;
						*outptr++ = *lightmap++;
						*outptr++ = *lightmap++;
						*outptr++ = 0;
					}
					outptr += stride - smax * LIGHTMAP_BYTES;
				}
			}
			else
			{
				for (int height = 0; height < tmax; ++height)
					for (int i = 0; i < smax; i++)
					{
						lightstyles[maps / 4 + 0][i * 4 + 3 + stride * height] = *lightmap++;
						lightstyles[maps / 4 + 1][i * 4 + 3 + stride * height] = *lightmap++;
						lightstyles[maps / 4 + 2][i * 4 + 3 + stride * height] = *lightmap++;
					}
			}
		}
	}
}

/*
===============
R_AssignWorkgroupBounds

FIXME: This doesn't account for moving bmodels
===============
*/
static void R_AssignWorkgroupBounds (msurface_t *surf, int submodel)
{
	struct lightmap_s			  *lm = &lightmaps[surf->lightmaptexturenum];
	lm_compute_workgroup_bounds_t *bounds = lm->workgroup_bounds;
	lm_compute_workgroup_bounds_t *global = &lm->global_bounds[0][0];
	const int					   smax = (surf->extents[0] >> 4) + 1;
	const int					   tmax = (surf->extents[1] >> 4) + 1;

	lm_compute_workgroup_bounds_t surf_bounds;
	for (int i = 0; i < 3; ++i)
	{
		surf_bounds.mins[i] = FLT_MAX;
		surf_bounds.maxs[i] = -FLT_MAX;
	}

	float *v = surf->polys->verts[0];
	for (int i = 0; i < surf->polys->numverts; ++i, v += VERTEXSIZE)
	{
		for (int j = 0; j < 3; ++j)
		{
			if (v[j] < surf_bounds.mins[j])
				surf_bounds.mins[j] = v[j];
			if (v[j] > surf_bounds.maxs[j])
				surf_bounds.maxs[j] = v[j];
		}
	}

	for (int s = 0; s < smax; s += CLAMP (1, smax - s - 1, 8))
	{
		for (int t = 0; t < tmax; t += CLAMP (1, tmax - t - 1, 8))
		{
			const int					   workgroup_x = (surf->light_s + s) / 8;
			const int					   workgroup_y = (surf->light_t + t) / 8;
			lm_compute_workgroup_bounds_t *workgroup_bounds = bounds + workgroup_x + (workgroup_y * (LMBLOCK_WIDTH / 8));
			const int					   cullblock_x = (surf->light_s + s) / LM_CULL_BLOCK_W;
			const int					   cullblock_y = (surf->light_t + t) / LM_CULL_BLOCK_H;
			lm_compute_workgroup_bounds_t *global_bounds = global + cullblock_x + (cullblock_y * (LMBLOCK_WIDTH / LM_CULL_BLOCK_W));
			// submodel surfaces have model space bounds that the shader transforms with the current entity transform,
			// a workgroup spanning more than one coordinate space can't be culled with a single AABB
			if ((workgroup_bounds->submodel == LM_WORKGROUP_SUBMODEL_EMPTY) || (workgroup_bounds->submodel == (uint32_t)submodel))
				workgroup_bounds->submodel = submodel;
			else
				workgroup_bounds->submodel = LM_WORKGROUP_SUBMODEL_MIXED;
			for (int i = 0; i < 3; ++i)
			{
				if (surf_bounds.mins[i] < workgroup_bounds->mins[i])
					workgroup_bounds->mins[i] = surf_bounds.mins[i];
				if (surf_bounds.maxs[i] > workgroup_bounds->maxs[i])
					workgroup_bounds->maxs[i] = surf_bounds.maxs[i];
			}
			if (submodel == 0)
			{
				for (int i = 0; i < 3; ++i)
				{
					if (surf_bounds.mins[i] < global_bounds->mins[i])
						global_bounds->mins[i] = surf_bounds.mins[i];
					if (surf_bounds.maxs[i] > global_bounds->maxs[i])
						global_bounds->maxs[i] = surf_bounds.maxs[i];
				}
			}
			else
				lm->block_has_submodels[cullblock_y][cullblock_x] = true;
		}
	}
}

/*
================
UpdateIndirectStructs
================
*/
typedef struct
{
	texture_t *texture;
	uint32_t   lightmap_idx;
	uint32_t   is_bmodel;
} indirectdraw_key_t;

static uint32_t IndirectDrawHash (const void *const value)
{
	const indirectdraw_key_t *key = value;
	return HashCombine (HashPtr (&key->texture), HashCombine (HashInt32 (&key->lightmap_idx), HashInt32 (&key->is_bmodel)));
}

static qboolean IndirectDrawEqual (const void *const a, const void *const b)
{
	const indirectdraw_key_t *ka = a;
	const indirectdraw_key_t *kb = b;
	return ka->texture == kb->texture && ka->lightmap_idx == kb->lightmap_idx && ka->is_bmodel == kb->is_bmodel;
}

static void UpdateIndirectStructs (msurface_t *surf, qboolean is_bmodel, hash_map_t *draw_map)
{
	static int	   last;
	int			   i;
	const qboolean split_decal = is_bmodel && surf->texinfo->texture->type == TEXTYPE_CUTOUT;
	const int	   num_draws = split_decal ? 2 : 1;
	if (last < used_indirect_draws && indirect_draws[last].lightmap_idx == surf->lightmaptexturenum && indirect_draws[last].texture == surf->texinfo->texture &&
		indirect_draws[last].is_bmodel == is_bmodel && !indirect_draws[last].is_decal)
	{
		surf->indirect_idx = last;
		for (i = 0; i < num_draws; ++i)
			indirect_draws[last + i].max_indices += 3 * (surf->numedges - 2);
		return;
	}
	const indirectdraw_key_t key = {surf->texinfo->texture, surf->lightmaptexturenum, is_bmodel};
	const int				*index = HashMap_Lookup (int, draw_map, &key);
	if (index)
	{
		surf->indirect_idx = last = *index;
		for (i = 0; i < num_draws; ++i)
			indirect_draws[last + i].max_indices += 3 * (surf->numedges - 2);
		return;
	}
	if (used_indirect_draws + num_draws > MAX_INDIRECT_DRAWS)
	{
		indirect_ready = false;
		return;
	}
	surf->indirect_idx = last = used_indirect_draws;
	// Only the base draw is indexed; a cutout bmodel's decal draw follows it.
	HashMap_Insert (draw_map, &key, &last);
	for (i = 0; i < num_draws; ++i)
	{
		indirectdraw_t *draw = &indirect_draws[used_indirect_draws++];
		draw->texture = surf->texinfo->texture;
		draw->lightmap_idx = surf->lightmaptexturenum;
		draw->is_bmodel = is_bmodel;
		draw->is_decal = split_decal && i == 1;
		draw->max_indices = 3 * (surf->numedges - 2);
	}
}

/*
================
PrepareIndirectDraws
================
*/
static void PrepareIndirectDraws ()
{
	int total_indices = 0;
	for (int i = 0; i < used_indirect_draws; i++)
	{
		initial_indirect_buffer[i].indexCount = 0;
		initial_indirect_buffer[i].instanceCount = 1;
		initial_indirect_buffer[i].firstIndex = total_indices;
		initial_indirect_buffer[i].vertexOffset = 0;
		initial_indirect_buffer[i].firstInstance = 0;
		total_indices += indirect_draws[i].max_indices;
	}
}

/*
========================
GL_CreateSurfaceLightmap
========================
*/
static void GL_CreateSurfaceLightmap (msurface_t *surf, uint32_t surface_index)
{
	int		  i;
	byte	 *base;
	byte	 *lightstyles[MAXLIGHTMAPS * 3 / 4];
	uint32_t *surface_indices;

	assert (!(surf->flags & SURF_DRAWTILED));

	base = lightmaps[surf->lightmaptexturenum].data;
	base += (surf->light_t * LMBLOCK_WIDTH + surf->light_s) * LIGHTMAP_BYTES;
	R_BuildLightMap (surf, base, LMBLOCK_WIDTH * LIGHTMAP_BYTES);

	surface_indices = lightmaps[surf->lightmaptexturenum].surface_indices;
	surface_indices += (surf->light_t * LMBLOCK_WIDTH + surf->light_s);
	R_AssignSurfaceIndex (surf, surface_index, surface_indices, LMBLOCK_WIDTH);

	for (i = 0; i < MAXLIGHTMAPS * 3 / 4; ++i)
	{
		lightstyles[i] = lightmaps[surf->lightmaptexturenum].lightstyle_data[i];
		lightstyles[i] += (surf->light_t * LMBLOCK_WIDTH + surf->light_s) * LIGHTMAP_BYTES;
	}
	R_FillLightstyleTextures (surf, lightstyles, LMBLOCK_WIDTH * LIGHTMAP_BYTES);
}

/*
================
BuildSurfaceDisplayList -- called at level load time
================
*/
static void BuildSurfaceDisplayList (msurface_t *fa)
{
	int		  i, lindex, lnumverts;
	medge_t	 *pedges, *r_pedge;
	float	 *vec;
	float	  s, t, s0, t0, sdiv, tdiv;
	glpoly_t *poly;
	float	 *poly_vert;

	// reconstruct the polygon
	pedges = currentmodel->edges;
	lnumverts = fa->numedges;

	//
	// draw texture
	//
	poly = fa->polys;
	if (!poly)
	{
		poly = (glpoly_t *)Mem_Alloc (sizeof (glpoly_t) + (lnumverts - 4) * VERTEXSIZE * sizeof (float));
		fa->polys = poly;
	}
	poly->numverts = lnumverts;

	if (fa->flags & SURF_DRAWTURB)
	{
		// match Mod_PolyForUnlitSurface
		s0 = t0 = 0.f;
		sdiv = tdiv = 128.f;
	}
	else
	{
		s0 = fa->texinfo->vecs[0][3];
		t0 = fa->texinfo->vecs[1][3];
		sdiv = fa->texinfo->texture->width;
		tdiv = fa->texinfo->texture->height;
	}

	for (i = 0; i < lnumverts; i++)
	{
		lindex = currentmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			r_pedge = &pedges[lindex];
			vec = r_pcurrentvertbase[r_pedge->v[0]].position;
		}
		else
		{
			r_pedge = &pedges[-lindex];
			vec = r_pcurrentvertbase[r_pedge->v[1]].position;
		}
		s = DotProduct (vec, fa->texinfo->vecs[0]) + s0;
		s /= sdiv;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + t0;
		t /= tdiv;

		poly_vert = &poly->verts[0][0] + (i * VERTEXSIZE);
		VectorCopy (vec, poly_vert);
		poly_vert[3] = s;
		poly_vert[4] = t;

		// Q64 RERELEASE texture shift
		if (fa->texinfo->texture->shift > 0)
		{
			poly_vert[3] /= (2 * fa->texinfo->texture->shift);
			poly_vert[4] /= (2 * fa->texinfo->texture->shift);
		}

		//
		// lightmap texture coordinates
		//
		s = DotProduct (vec, fa->texinfo->vecs[0]) + fa->texinfo->vecs[0][3];
		s -= fa->texturemins[0];
		s += fa->light_s * 16;
		s += 8;
		s /= LMBLOCK_WIDTH * 16; // fa->texinfo->texture->width;

		t = DotProduct (vec, fa->texinfo->vecs[1]) + fa->texinfo->vecs[1][3];
		t -= fa->texturemins[1];
		t += fa->light_t * 16;
		t += 8;
		t /= LMBLOCK_HEIGHT * 16; // fa->texinfo->texture->height;

		poly_vert[5] = s;
		poly_vert[6] = t;
	}

	// johnfitz -- removed gl_keeptjunctions code

	poly->numverts = lnumverts;
}

/*
==================
R_AllocateLightmapComputeBuffers
==================
*/
void R_AllocateLightmapComputeBuffers ()
{
	size_t lightstyles_buffer_size = MAX_LIGHTSTYLES * sizeof (float) * 2;
	size_t lights_buffer_size = MAX_DLIGHTS * 2 * sizeof (lm_compute_light_t) * 2;
	size_t submodel_transforms_buffer_size = MAX_MODELS * 12 * sizeof (float) * 2;
	size_t bmodel_instances_buffer_size = MAX_MODELS * sizeof (bmodel_instance_t) * 2;

	Sys_Printf ("Allocating lightstyles buffer (%u KB)\n", (int)lightstyles_buffer_size / 1024);
	Sys_Printf ("Allocating lights buffer (%u KB)\n", (int)lights_buffer_size / 1024);
	Sys_Printf ("Allocating submodel transforms buffer (%u KB)\n", (int)submodel_transforms_buffer_size / 1024);
	Sys_Printf ("Allocating bmodel instances buffer (%u KB)\n", (int)bmodel_instances_buffer_size / 1024);

	buffer_create_info_t buffer_create_infos[4] = {
		{&lightstyles_scales_buffer, lightstyles_buffer_size, 0, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, (void **)&lightstyles_scales_buffer_mapped, NULL,
		 "Lightstyle scales"},
		{&lights_buffer, lights_buffer_size, 0, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, (void **)&lights_buffer_mapped, NULL, "Lights"},
		{&submodel_transforms_buffer, submodel_transforms_buffer_size, 0, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, (void **)&submodel_transforms_buffer_mapped, NULL,
		 "Submodel transforms"},
		{&bmodel_instances_buffer, bmodel_instances_buffer_size, 0, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, (void **)&bmodel_instances_buffer_mapped, NULL,
		 "BModel instances"},
	};
	R_CreateBuffers (
		countof (buffer_create_infos), buffer_create_infos, &frame_upload_buffers_memory, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
		VK_MEMORY_PROPERTY_HOST_CACHED_BIT, &num_vulkan_bmodel_allocations, "Frame upload buffers");
}

/*
==================
GL_AllocateSurfaceDataBuffer
==================
*/
static lm_compute_surface_data_t *GL_AllocateSurfaceDataBuffer ()
{
	size_t buffer_size = num_surfaces * sizeof (lm_compute_surface_data_t);

	R_FreeBuffer (surface_data_buffer, &surface_data_buffer_memory, &num_vulkan_bmodel_allocations);

	Sys_Printf ("Allocating lightmap compute surface data (%u KB)\n", (int)buffer_size / 1024);
	R_CreateBuffer (
		&surface_data_buffer, &surface_data_buffer_memory, buffer_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_bmodel_allocations, NULL, "Lightmap compute surface data");

	VkCommandBuffer			   command_buffer;
	VkBuffer				   staging_buffer;
	int						   staging_offset;
	lm_compute_surface_data_t *staging_mem = (lm_compute_surface_data_t *)R_StagingAllocate (buffer_size, 1, &command_buffer, &staging_buffer, &staging_offset);

	VkBufferCopy region;
	region.srcOffset = staging_offset;
	region.dstOffset = 0;
	region.size = buffer_size;
	vkCmdCopyBuffer (command_buffer, staging_buffer, surface_data_buffer, 1, &region);

	return staging_mem;
}

/*
==================
GL_AllocateSurfaceSubmodelsBuffer
==================
*/
static void GL_AllocateSurfaceSubmodelsBuffer ()
{
	size_t buffer_size = num_surfaces * sizeof (uint32_t);

	R_FreeBuffer (surface_submodels_buffer, &surface_submodels_buffer_memory, &num_vulkan_bmodel_allocations);

	Sys_Printf ("Allocating surface submodel indices (%u KB)\n", (int)buffer_size / 1024);
	R_CreateBuffer (
		&surface_submodels_buffer, &surface_submodels_buffer_memory, buffer_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_bmodel_allocations, NULL, "Surface submodel indices");
}

/*
==================
GL_AllocateIndirectBuffer
==================
*/
static VkDrawIndexedIndirectCommand *GL_AllocateIndirectBuffer (int num_used_indirect_draws)
{
	size_t buffer_size = num_used_indirect_draws * sizeof (VkDrawIndexedIndirectCommand);

	R_FreeBuffer (indirect_buffer, &indirect_buffer_memory, &num_vulkan_bmodel_allocations);

	Sys_Printf ("Allocating indirect draw data (%u KB, %d draws)\n", (int)buffer_size / 1024, num_used_indirect_draws);
	R_CreateBuffer (
		&indirect_buffer, &indirect_buffer_memory, buffer_size,
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0,
		&num_vulkan_bmodel_allocations, NULL, "Indirect draw data");

	VkCommandBuffer				  command_buffer;
	VkBuffer					  staging_buffer;
	int							  staging_offset;
	VkDrawIndexedIndirectCommand *staging_mem =
		(VkDrawIndexedIndirectCommand *)R_StagingAllocate (buffer_size, 1, &command_buffer, &staging_buffer, &staging_offset);

	VkBufferCopy region;
	region.srcOffset = staging_offset;
	region.dstOffset = 0;
	region.size = buffer_size;
	vkCmdCopyBuffer (command_buffer, staging_buffer, indirect_buffer, 1, &region);

	return staging_mem;
}

/*
==================
GL_AllocateWorkgroupBoundsBuffers
==================
*/
static void GL_AllocateWorkgroupBoundsBuffers ()
{
	VkResult err;

	if (workgroup_bounds_buffer_memory.handle != VK_NULL_HANDLE)
	{
		R_FreeVulkanMemory (&workgroup_bounds_buffer_memory, &num_vulkan_bmodel_allocations);
	}

	for (int i = 0; i < lightmap_count; i++)
	{
		ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
		buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		buffer_create_info.size = WORKGROUP_BOUNDS_BUFFER_SIZE;
		buffer_create_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

		err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &lightmaps[i].workgroup_bounds_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateBuffer failed with code %i", (int)err);
		GL_SetObjectName ((uint64_t)lightmaps[i].workgroup_bounds_buffer, VK_OBJECT_TYPE_BUFFER, "Workgroup bounds buffer");
	}

	int aligned_size = 0;
	if (lightmap_count > 0)
	{
		VkMemoryRequirements memory_requirements;
		vkGetBufferMemoryRequirements (vulkan_globals.device, lightmaps[0].workgroup_bounds_buffer, &memory_requirements);

		aligned_size = q_align (memory_requirements.size, memory_requirements.alignment);

		ZEROED_STRUCT (VkMemoryAllocateInfo, memory_allocate_info);
		memory_allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		memory_allocate_info.allocationSize = lightmap_count * aligned_size;
		memory_allocate_info.memoryTypeIndex = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);

		R_AllocateVulkanMemory (&workgroup_bounds_buffer_memory, &memory_allocate_info, VULKAN_MEMORY_TYPE_DEVICE, &num_vulkan_bmodel_allocations);
		GL_SetObjectName ((uint64_t)workgroup_bounds_buffer_memory.handle, VK_OBJECT_TYPE_DEVICE_MEMORY, "Workgroup bounds memory");
	}

	for (int i = 0; i < lightmap_count; i++)
	{
		err = vkBindBufferMemory (vulkan_globals.device, lightmaps[i].workgroup_bounds_buffer, workgroup_bounds_buffer_memory.handle, aligned_size * i);
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);
	}
}

/*
===============
R_InitIndirectIndexBuffer
===============
*/
static void R_InitIndirectIndexBuffer (uint32_t size)
{
	R_FreeBuffer (indirect_index_buffer, &indirect_index_buffer_memory, &num_vulkan_bmodel_allocations);

	Sys_Printf ("Allocating indirect IBs (%u KB)\n", size / 1024);
	R_CreateBuffer (
		&indirect_index_buffer, &indirect_index_buffer_memory, size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_bmodel_allocations, NULL, "Indirect indices");
}

/*
===============
R_InitVisibilityBuffers (one bit per surface)
===============
*/
static void R_InitVisibilityBuffers (uint32_t size)
{
	R_FreeBuffer (dyn_visibility_buffer, &dyn_visibility_buffer_memory, &num_vulkan_bmodel_allocations);

	// Keep the two mapped frame slots in disjoint noncoherent atoms.
	const uint32_t alignment = q_max (256, vulkan_globals.device_properties.limits.nonCoherentAtomSize);
	size = (size + alignment - 1) / alignment * alignment * 2;

	Sys_Printf ("Allocating visibility buffers (%u KB)\n", size / 1024);
	R_CreateBuffer (
		&dyn_visibility_buffer, &dyn_visibility_buffer_memory, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
		VK_MEMORY_PROPERTY_HOST_CACHED_BIT, &num_vulkan_bmodel_allocations, NULL, "Dynamic visibility");

	void	*data;
	VkResult err = vkMapMemory (vulkan_globals.device, dyn_visibility_buffer_memory.handle, 0, size, 0, &data);
	if (err != VK_SUCCESS)
		Sys_Error ("vkMapMemory failed with code %i", (int)err);

	dyn_visibility_view = (unsigned char *)data;
	dyn_visibility_offset = size / 2;
}

/*
===============
R_UploadVisibility
===============
*/
static void R_UploadVisibility (const qmodel_t *world)
{
	// The independent static draw never reads BSP visibility. Only upload
	// words that the stock brush-entity dispatch can address, including its
	// first word if it is shared with the last static world surface.
	const uint32_t first_surface = meshlet_world.independent ? (uint32_t)world->nummodelsurfaces : 0;
	if (first_surface >= (uint32_t)world->numsurfaces)
		return;
	const uint32_t	   start = (first_surface / 32) * sizeof (uint32_t);
	const uint32_t	   end = ((world->numsurfaces + 31) / 32) * sizeof (uint32_t);
	const uint32_t	   slot = current_compute_buffer_index * dyn_visibility_offset;
	const VkDeviceSize atom = vulkan_globals.device_properties.limits.nonCoherentAtomSize;

	Atomic_ReadBarrier ();
	memcpy (dyn_visibility_view + slot + start, world->surfvis + start, end - start);
	ZEROED_STRUCT (VkMappedMemoryRange, range);
	range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
	range.memory = dyn_visibility_buffer_memory.handle;
	range.offset = slot + (start & ~(atom - 1));
	range.size = slot + ((end + atom - 1) & ~(atom - 1)) - range.offset;
	vkFlushMappedMemoryRanges (vulkan_globals.device, 1, &range);
}

/*
===============
GL_SortSurfaces

Sorts surfs by number of used lightstyles, submodel and 3D position, then allocates lm blocks in that order and sets image bounds.
Grouping the surfaces of each movable submodel keeps them out of the lightmap compute workgroups of world surfaces so dlights
can be culled with a single coordinate space per workgroup
===============
*/
typedef struct
{
	msurface_t *surf;
	uint64_t	sortkey;
} surf_sort;

static int prepare_3d_interleave (int x) // bin x..xabcdefghij --> 0000a00b00c00d00e00f00g00h00i00j
{
	x = (x | (x << 16)) & 0x030000FF;
	x = (x | (x << 8)) & 0x0300F00F;
	x = (x | (x << 4)) & 0x030C30C3;
	x = (x | (x << 2)) & 0x09249249;
	return x;
}

static void GL_SortSurfaces (void)
{
	int			i;
	unsigned	j;
	msurface_t *surf;
	TEMP_ALLOC (surf_sort, surfs, num_surfaces * 2);
	int used_surfs = 0;
	int sort_bins[6][256];
	memset (sort_bins, 0, sizeof (sort_bins));
	float scale_x = 500.0f / q_max (1.0f, q_max (fabsf (cl.worldmodel->mins[0]), fabsf (cl.worldmodel->maxs[0])));
	float scale_y = 500.0f / q_max (1.0f, q_max (fabsf (cl.worldmodel->mins[1]), fabsf (cl.worldmodel->maxs[1])));
	float scale_z = 500.0f / q_max (1.0f, q_max (fabsf (cl.worldmodel->mins[2]), fabsf (cl.worldmodel->maxs[2])));
	int	  current_submodel = 0;
	for (j = 1; j < MAX_MODELS; j++)
	{
		qmodel_t *m = GL_UniqueBrushModel (j);
		if (!m || m->name[0] == '*')
			continue;
		for (i = 0; i < m->numsurfaces; i++)
		{
			int submodel = 0;
			if (j == 1) // the worldmodel surface array also contains all movable submodel surfaces
			{
				while (((current_submodel + 1) < m->numsubmodels) && (i >= m->submodels[current_submodel + 1].firstface))
					++current_submodel;
				submodel = q_min (current_submodel, 0xFFFF);
			}
			surf = &m->surfaces[i];
			if (!(surf->flags & SURF_DRAWTILED))
			{
				int		 lindex = m->surfedges[surf->firstedge];
				float	*vec;
				medge_t *pedges, *r_pedge;
				pedges = m->edges;

				if (lindex > 0)
				{
					r_pedge = &pedges[lindex];
					vec = m->vertexes[r_pedge->v[0]].position;
				}
				else
				{
					r_pedge = &pedges[-lindex];
					vec = m->vertexes[r_pedge->v[1]].position;
				}

				int x = prepare_3d_interleave (((int)(vec[0] * scale_x)) + (1 << 9));
				int y = prepare_3d_interleave (((int)(vec[1] * scale_y)) + (1 << 9));
				int z = prepare_3d_interleave (((int)(vec[2] * scale_z)) + (1 << 9));

				unsigned last_lightstyle;
				for (last_lightstyle = 0; last_lightstyle < 3; last_lightstyle++) // saturate at 3, not 4
					if (surf->styles[last_lightstyle] == 0xFF)
						break;
				surfs[used_surfs].surf = surf;
				uint64_t sortkey = ((uint64_t)(3 - last_lightstyle) << 46) | ((uint64_t)submodel << 30) | (uint64_t)(z | y << 1 | x << 2);
				surfs[used_surfs++].sortkey = sortkey;
				for (int pass = 0; pass < 6; ++pass)
					sort_bins[pass][(sortkey >> (8 * pass)) % 256] += 1;
			}
		}
	}
	for (int pass = 0; pass < 6; ++pass)
	{
		surf_sort *from = pass % 2 ? surfs + num_surfaces : surfs;
		surf_sort *to = pass % 2 ? surfs : surfs + num_surfaces;
		for (i = 1; i < 256; ++i)
			sort_bins[pass][i] += sort_bins[pass][i - 1];
		for (i = used_surfs - 1; i >= 0; --i)
		{
			int key = (from[i].sortkey >> (8 * pass)) % 256;
			sort_bins[pass][key] -= 1;
			to[sort_bins[pass][key]] = from[i];
		}
	}
	for (i = 0; i < used_surfs; ++i)
	{
		surf = surfs[i].surf;
		surf->lightmaptexturenum = AllocBlock ((surf->extents[0] >> 4) + 1, (surf->extents[1] >> 4) + 1, &surf->light_s, &surf->light_t);
		for (j = 0; j < (3 - (unsigned)(surfs[i].sortkey >> 46)) + 1; j++)
		{
			unsigned short *w = &lightmaps[surf->lightmaptexturenum].lightstyle_rectused[j].w;
			unsigned short *h = &lightmaps[surf->lightmaptexturenum].lightstyle_rectused[j].h;
			*w = q_max (*w, (surf->extents[0] >> 4) + 1 + surf->light_s);
			*h = q_max (*h, (surf->extents[1] >> 4) + 1 + surf->light_t);
		}
	}
	TEMP_FREE (surfs);
}

/*
==================
GL_BuildLightmaps

Builds the lightmap texture
with all the surfaces from all brush models
==================
*/
void GL_BuildLightmaps (void)
{
	int						   i, j;
	uint32_t				   surface_index = 0;
	lm_compute_surface_data_t *surface_data;
	msurface_t				  *surf;

	GL_WaitForDeviceIdle ();

	// Texture objects have already been freed by the caller or Mod_ClearAll.
	for (i = 0; i < lightmap_count; i++)
	{
		Mem_Free (lightmaps[i].data);
		R_FreeDescriptorSet (lightmaps[i].descriptor_set, &vulkan_globals.lightmap_compute_set_layout);
		if (lightmaps[i].workgroup_bounds_buffer != VK_NULL_HANDLE)
			vkDestroyBuffer (vulkan_globals.device, lightmaps[i].workgroup_bounds_buffer, NULL);
	}

	Mem_Free (lightmaps);
	lightmaps = NULL;
	last_lightmap_allocated = 0;
	lightmap_count = 0;
	num_surfaces = 0;
	memset (columns, -1, sizeof (columns));
	memset (lightmap_idx, 0, sizeof (lightmap_idx));
	memset (shelf_idx, 0, sizeof (shelf_idx));
	used_indirect_draws = 0;
	indirect_ready = true;
	indirect_bmodel_start = INT_MAX;
	used_deps_data = 0;
	Mem_Free (brush_deps_data);

	num_worldmodel_submodels = q_min (cl.model_precache[1]->numsubmodels, MAX_MODELS);

	for (i = 1; i < MAX_MODELS; ++i)
	{
		qmodel_t *m = GL_UniqueBrushModel (i);
		if (!m)
			continue;
		if (m->name[0] == '*')
		{
			indirect_bmodel_start = q_min (indirect_bmodel_start, m->firstmodelsurface);
			continue;
		}
		num_surfaces += m->numsurfaces; // note: allocates unused space for SURF_DRAWTILED surfs
	}

	GL_SortSurfaces ();

	GL_AllocateSurfaceSubmodelsBuffer ();
	TEMP_ALLOC_ZEROED (uint32_t, surface_submodels, num_surfaces);

	surface_data = GL_AllocateSurfaceDataBuffer ();
	hash_map_t *draw_map = HashMap_Create (indirectdraw_key_t, int, &IndirectDrawHash, &IndirectDrawEqual);

	R_StagingBeginCopy ();
	unsigned int varray_index = 0;
	int			 current_submodel = 0;
	for (j = 1; j < MAX_MODELS; j++)
	{
		qmodel_t *m = GL_UniqueBrushModel (j);
		if (!m || m->name[0] == '*')
			continue;
		r_pcurrentvertbase = m->vertexes;
		currentmodel = m;
		for (i = 0; i < m->numsurfaces; i++)
		{
			int submodel = 0;
			if (j == 1) // the worldmodel surface array also contains all movable submodel surfaces
			{
				while (((current_submodel + 1) < m->numsubmodels) && (i >= m->submodels[current_submodel + 1].firstface))
					++current_submodel;
				if (current_submodel < num_worldmodel_submodels)
					submodel = current_submodel;
			}
			surf = &m->surfaces[i];
			surface_submodels[surface_index] = submodel | ((surf->texinfo->texture->type == TEXTYPE_CUTOUT) ? 0x80000000u : 0u);
			if (!(surf->flags & SURF_DRAWTILED))
			{
				const qboolean no_dlights = j > 1;
				GL_CreateSurfaceLightmap (surf, surface_index | 0x80000000 * no_dlights);
				BuildSurfaceDisplayList (surf);
				if (!no_dlights)
					R_AssignWorkgroupBounds (surf, submodel);
			}
			if (indirect_ready)
				UpdateIndirectStructs (surf, INDIRECT_ZBIAS && surface_index >= indirect_bmodel_start, draw_map);

			lm_compute_surface_data_t *surf_data = &surface_data[surface_index];
			surf_data->packed_lightstyles = ((uint32_t)(surf->styles[0]) << 0) | ((uint32_t)(surf->styles[1]) << 8) | ((uint32_t)(surf->styles[2]) << 16) |
											((uint32_t)(surf->styles[3]) << 24);
			for (int k = 0; k < 3; ++k)
				surf_data->normal[k] = surf->plane->normal[k];
			surf_data->dist = surf->plane->dist;
			surf_data->packed_light_st = ((surf->light_s) & 0xFFFF) | (((surf->light_t) & 0xFFFF) << 16);
			surf_data->packed_tex_edgecount = surf->indirect_idx | !!(surf->flags & SURF_PLANEBACK) << 15 | surf->numedges << 16;
			surf->vbo_firstvert = varray_index;
			surf_data->vbo_offset = surf->vbo_firstvert;
			if (surf->numedges > 65535)
				indirect_ready = false;
			varray_index += surf->numedges;

			Vector4Copy (surf->texinfo->vecs[0], surf_data->vecs[0]);
			Vector4Copy (surf->texinfo->vecs[1], surf_data->vecs[1]);
			surf_data->vecs[0][3] -= surf->texturemins[0];
			surf_data->vecs[1][3] -= surf->texturemins[1];

			surface_index += 1;
		}
	}

	R_StagingEndCopy ();

	R_StagingUploadBuffer (surface_submodels_buffer, num_surfaces * sizeof (uint32_t), (byte *)surface_submodels);
	TEMP_FREE (surface_submodels);
	HashMap_Destroy (draw_map);
}

/*
==================
GL_SetupIndirectDraws
==================
*/
void GL_SetupIndirectDraws ()
{

	if (!indirect_ready)
	{
		Con_Warning ("map exceeds indirect dispatch limits\n");
		return;
	}

	PrepareIndirectDraws ();
	VkDrawIndexedIndirectCommand *hw_indirect_buffer = GL_AllocateIndirectBuffer (used_indirect_draws);
	R_StagingBeginCopy ();
	memcpy (hw_indirect_buffer, initial_indirect_buffer, used_indirect_draws * sizeof (VkDrawIndexedIndirectCommand));
	R_StagingEndCopy ();

	R_InitIndirectIndexBuffer ((initial_indirect_buffer[used_indirect_draws - 1].firstIndex + indirect_draws[used_indirect_draws - 1].max_indices) * 4);
	R_InitVisibilityBuffers ((cl.worldmodel->numsurfaces + 31) / 8);

	if (vulkan_globals.indirect_compute_desc_set != VK_NULL_HANDLE)
		R_FreeDescriptorSet (vulkan_globals.indirect_compute_desc_set, &vulkan_globals.indirect_compute_set_layout);
	vulkan_globals.indirect_compute_desc_set = R_AllocateDescriptorSet (&vulkan_globals.indirect_compute_set_layout);

	ZEROED_STRUCT (VkDescriptorBufferInfo, indirect_draw_buffer_info);
	indirect_draw_buffer_info.buffer = indirect_buffer;
	indirect_draw_buffer_info.offset = 0;
	indirect_draw_buffer_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT (VkDescriptorBufferInfo, surfaces_buffer_info);
	surfaces_buffer_info.buffer = surface_data_buffer;
	surfaces_buffer_info.offset = 0;
	surfaces_buffer_info.range = num_surfaces * sizeof (lm_compute_surface_data_t);

	ZEROED_STRUCT (VkDescriptorBufferInfo, visibility_buffer_info);
	visibility_buffer_info.buffer = dyn_visibility_buffer;
	visibility_buffer_info.offset = 0;
	visibility_buffer_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT (VkDescriptorBufferInfo, index_buffer_info);
	index_buffer_info.buffer = indirect_index_buffer;
	index_buffer_info.offset = 0;
	index_buffer_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT (VkDescriptorBufferInfo, indirect_surface_submodels_buffer_info);
	indirect_surface_submodels_buffer_info.buffer = surface_submodels_buffer;
	indirect_surface_submodels_buffer_info.offset = 0;
	indirect_surface_submodels_buffer_info.range = num_surfaces * sizeof (uint32_t);

	ZEROED_STRUCT (VkDescriptorBufferInfo, bmodel_instances_buffer_info);
	bmodel_instances_buffer_info.buffer = bmodel_instances_buffer;
	bmodel_instances_buffer_info.offset = 0;
	bmodel_instances_buffer_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, indirect_d, 6);

	indirect_d[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	indirect_d[0].dstBinding = 0;
	indirect_d[0].dstArrayElement = 0;
	indirect_d[0].descriptorCount = 1;
	indirect_d[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	indirect_d[0].dstSet = vulkan_globals.indirect_compute_desc_set;
	indirect_d[0].pBufferInfo = &indirect_draw_buffer_info;

	indirect_d[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	indirect_d[1].dstBinding = 1;
	indirect_d[1].dstArrayElement = 0;
	indirect_d[1].descriptorCount = 1;
	indirect_d[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	indirect_d[1].dstSet = vulkan_globals.indirect_compute_desc_set;
	indirect_d[1].pBufferInfo = &surfaces_buffer_info;

	indirect_d[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	indirect_d[2].dstBinding = 2;
	indirect_d[2].dstArrayElement = 0;
	indirect_d[2].descriptorCount = 1;
	indirect_d[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	indirect_d[2].dstSet = vulkan_globals.indirect_compute_desc_set;
	indirect_d[2].pBufferInfo = &visibility_buffer_info;

	indirect_d[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	indirect_d[3].dstBinding = 3;
	indirect_d[3].dstArrayElement = 0;
	indirect_d[3].descriptorCount = 1;
	indirect_d[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	indirect_d[3].dstSet = vulkan_globals.indirect_compute_desc_set;
	indirect_d[3].pBufferInfo = &index_buffer_info;

	indirect_d[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	indirect_d[4].dstBinding = 4;
	indirect_d[4].dstArrayElement = 0;
	indirect_d[4].descriptorCount = 1;
	indirect_d[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	indirect_d[4].dstSet = vulkan_globals.indirect_compute_desc_set;
	indirect_d[4].pBufferInfo = &indirect_surface_submodels_buffer_info;

	indirect_d[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	indirect_d[5].dstBinding = 5;
	indirect_d[5].dstArrayElement = 0;
	indirect_d[5].descriptorCount = 1;
	indirect_d[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	indirect_d[5].dstSet = vulkan_globals.indirect_compute_desc_set;
	indirect_d[5].pBufferInfo = &bmodel_instances_buffer_info;

	vkUpdateDescriptorSets (vulkan_globals.device, countof (indirect_d), indirect_d, 0, NULL);

	memset (world_lightmap_styles, 0, sizeof (world_lightmap_styles));
	for (int i = 0; i < cl.worldmodel->nummodelsurfaces; ++i)
	{
		const msurface_t *surf = &cl.worldmodel->surfaces[cl.worldmodel->firstmodelsurface + i];
		if (surf->lightmaptexturenum >= 0)
			world_lightmap_styles[surf->lightmaptexturenum] |= surf->styles_bitmap;
	}
	for (int i = 0; i < cl.worldmodel->numleafs; i++)
		R_CalcDeps (NULL, &cl.worldmodel->leafs[i + 1]); // worldmodel->leafs is 1-based

	for (int j = 2; j < MAX_MODELS; j++)
	{
		qmodel_t *m = GL_UniqueBrushModel (j);
		if (!m)
			continue;
		if (m->name[0] == '*')
			R_CalcDeps (m, NULL);
	}
}

/*
==================
GL_UpdateLightmapDescriptorSets
==================
*/
void GL_UpdateLightmapDescriptorSets (void)
{
	GL_WaitForDeviceIdle ();

	vulkan_desc_set_layout_t *set_layout = &vulkan_globals.lightmap_compute_set_layout;

	if (lightmap_count && !lightmaps[0].texture->target_image_view)
		return;

	for (int i = 0; i < lightmap_count; i++)
	{
		struct lightmap_s *lm = &lightmaps[i];
		if (lm->descriptor_set)
			R_FreeDescriptorSet (lm->descriptor_set, set_layout);
		lm->descriptor_set = R_AllocateDescriptorSet (set_layout);
		GL_SetObjectName ((uint64_t)lm->descriptor_set, VK_OBJECT_TYPE_DESCRIPTOR_SET, va ("lightmap%07i compute desc set", i));

		ZEROED_STRUCT (VkDescriptorImageInfo, output_image_info);
		output_image_info.imageView = lm->texture->target_image_view;
		output_image_info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

		ZEROED_STRUCT (VkDescriptorImageInfo, surface_indices_image_info);
		surface_indices_image_info.imageView = lm->surface_indices_texture->image_view;
		surface_indices_image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

		ZEROED_STRUCT_ARRAY (VkDescriptorImageInfo, lightmap_images_infos, MAXLIGHTMAPS * 3 / 4);
		for (int j = 0; j < MAXLIGHTMAPS * 3 / 4; ++j)
		{
			lightmap_images_infos[j].imageView = lm->lightstyle_textures[j]->image_view;
			lightmap_images_infos[j].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}

		ZEROED_STRUCT (VkDescriptorBufferInfo, surfaces_data_buffer_info);
		surfaces_data_buffer_info.buffer = surface_data_buffer;
		surfaces_data_buffer_info.offset = 0;
		surfaces_data_buffer_info.range = num_surfaces * sizeof (lm_compute_surface_data_t);

		ZEROED_STRUCT (VkDescriptorBufferInfo, workgroup_bounds_buffer_info);
		workgroup_bounds_buffer_info.buffer = lm->workgroup_bounds_buffer;
		workgroup_bounds_buffer_info.offset = 0;
		workgroup_bounds_buffer_info.range = (LMBLOCK_WIDTH / 8) * (LMBLOCK_HEIGHT / 8) * sizeof (lm_compute_workgroup_bounds_t);

		ZEROED_STRUCT (VkDescriptorBufferInfo, lightstyle_scales_buffer_info);
		lightstyle_scales_buffer_info.buffer = lightstyles_scales_buffer;
		lightstyle_scales_buffer_info.offset = 0;
		lightstyle_scales_buffer_info.range = MAX_LIGHTSTYLES * sizeof (float);

		ZEROED_STRUCT (VkDescriptorBufferInfo, lights_buffer_info);
		lights_buffer_info.buffer = lights_buffer;
		lights_buffer_info.offset = 0;
		lights_buffer_info.range = MAX_DLIGHTS * 2 * sizeof (lm_compute_light_t);

		ZEROED_STRUCT (VkDescriptorBufferInfo, world_vertex_buffer_info);
		world_vertex_buffer_info.buffer = bmodel_vertex_buffer;
		world_vertex_buffer_info.offset = 0;
		world_vertex_buffer_info.range = VK_WHOLE_SIZE;

		ZEROED_STRUCT (VkDescriptorBufferInfo, surface_submodels_buffer_info);
		surface_submodels_buffer_info.buffer = surface_submodels_buffer;
		surface_submodels_buffer_info.offset = 0;
		surface_submodels_buffer_info.range = num_surfaces * sizeof (uint32_t);

		ZEROED_STRUCT (VkDescriptorBufferInfo, submodel_transforms_buffer_info);
		submodel_transforms_buffer_info.buffer = submodel_transforms_buffer;
		submodel_transforms_buffer_info.offset = 0;
		submodel_transforms_buffer_info.range = VK_WHOLE_SIZE;

		int num_writes = 0;
		ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, writes, 10);
		writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[0].dstBinding = num_writes++;
		writes[0].dstArrayElement = 0;
		writes[0].descriptorCount = 1;
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		writes[0].dstSet = lm->descriptor_set;
		writes[0].pImageInfo = &output_image_info;

		writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[1].dstBinding = num_writes++;
		writes[1].dstArrayElement = 0;
		writes[1].descriptorCount = 1;
		writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		writes[1].dstSet = lm->descriptor_set;
		writes[1].pImageInfo = &surface_indices_image_info;

		writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[2].dstBinding = num_writes++;
		writes[2].dstArrayElement = 0;
		writes[2].descriptorCount = MAXLIGHTMAPS * 3 / 4;
		writes[2].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		writes[2].dstSet = lm->descriptor_set;
		writes[2].pImageInfo = lightmap_images_infos;

		writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[3].dstBinding = num_writes++;
		writes[3].dstArrayElement = 0;
		writes[3].descriptorCount = 1;
		writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[3].dstSet = lm->descriptor_set;
		writes[3].pBufferInfo = &surfaces_data_buffer_info;

		writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[4].dstBinding = num_writes++;
		writes[4].dstArrayElement = 0;
		writes[4].descriptorCount = 1;
		writes[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[4].dstSet = lm->descriptor_set;
		writes[4].pBufferInfo = &workgroup_bounds_buffer_info;

		writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[5].dstBinding = num_writes++;
		writes[5].dstArrayElement = 0;
		writes[5].descriptorCount = 1;
		writes[5].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		writes[5].dstSet = lm->descriptor_set;
		writes[5].pBufferInfo = &lightstyle_scales_buffer_info;

		writes[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[6].dstBinding = num_writes++;
		writes[6].dstArrayElement = 0;
		writes[6].descriptorCount = 1;
		writes[6].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		writes[6].dstSet = lm->descriptor_set;
		writes[6].pBufferInfo = &lights_buffer_info;

		writes[7].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[7].dstBinding = num_writes++;
		writes[7].dstArrayElement = 0;
		writes[7].descriptorCount = 1;
		writes[7].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[7].dstSet = lm->descriptor_set;
		writes[7].pBufferInfo = &world_vertex_buffer_info;

		writes[8].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[8].dstBinding = num_writes++;
		writes[8].dstArrayElement = 0;
		writes[8].descriptorCount = 1;
		writes[8].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[8].dstSet = lm->descriptor_set;
		writes[8].pBufferInfo = &surface_submodels_buffer_info;

		writes[9].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[9].dstBinding = num_writes++;
		writes[9].dstArrayElement = 0;
		writes[9].descriptorCount = 1;
		writes[9].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[9].dstSet = lm->descriptor_set;
		writes[9].pBufferInfo = &submodel_transforms_buffer_info;

		vkUpdateDescriptorSets (vulkan_globals.device, num_writes, writes, 0, NULL);
	}
}

/*
==================
GL_SetupLightmapCompute
==================
*/
void GL_SetupLightmapCompute (void)
{
	GL_AllocateWorkgroupBoundsBuffers ();

	//
	// upload all lightmaps that were filled
	//
	for (int i = 0; i < lightmap_count; i++)
	{
		struct lightmap_s *lm = &lightmaps[i];
		for (int j = 0; j < TASKS_MAX_WORKERS; ++j)
			lm->modified[j] = 0;
		lm->rectchange.l = LMBLOCK_WIDTH;
		lm->rectchange.t = LMBLOCK_HEIGHT;
		lm->rectchange.w = 0;
		lm->rectchange.h = 0;

		char name[32];
		q_snprintf (name, sizeof (name), "lightmap_%07i", i);

		lm->texture = TexMgr_LoadImage (
			cl.worldmodel, name, LMBLOCK_WIDTH, LMBLOCK_HEIGHT, SRC_LIGHTMAP, lm->data, "", (src_offset_t)lm->data, TEXPREF_LINEAR | TEXPREF_NOPICMIP);
		for (int j = 0; j < MAXLIGHTMAPS * 3 / 4; ++j)
		{
			q_snprintf (name, sizeof (name), "lightstyle%d_%07i", j, i);
			int size_w = lightmaps[i].lightstyle_rectused[j + 1].w;
			int size_h = lightmaps[i].lightstyle_rectused[j + 1].h;
			if (LMBLOCK_WIDTH - size_w < 16) // don't bother
				size_w = LMBLOCK_WIDTH;
			if (size_h == 0)
				lm->lightstyle_textures[j] = nulltexture;
			else
			{
				if (size_w < LMBLOCK_WIDTH) // this is not common and is easier than handling variable strides in TexMgr_LoadImage
					for (int row = 1; row < size_h; row++)
						memmove (lm->lightstyle_data[j] + size_w * row * 4, lm->lightstyle_data[j] + LMBLOCK_WIDTH * row * 4, size_w * 4);
				lm->lightstyle_textures[j] = TexMgr_LoadImage (
					cl.worldmodel, name, size_w, size_h, SRC_RGBA, lm->lightstyle_data[j], "", (src_offset_t)lm->data, TEXPREF_NEAREST | TEXPREF_NOPICMIP);
			}
			SAFE_FREE (lm->lightstyle_data[j]);
		}

		unsigned short *size_w = &lightmaps[i].lightstyle_rectused[0].w;
		unsigned short *size_h = &lightmaps[i].lightstyle_rectused[0].h;
		*size_w = (*size_w + 7) / 8 * 8;
		*size_h = (*size_h + 7) / 8 * 8;
		if (*size_w < LMBLOCK_WIDTH) // this is not common and is easier than handling variable strides in TexMgr_LoadImage
			for (int row = 1; row < *size_h; row++)
				memmove (lm->surface_indices + *size_w * row, lm->surface_indices + LMBLOCK_WIDTH * row, *size_w * 4);
		q_snprintf (name, sizeof (name), "surfindices_%07i", i);
		lm->surface_indices_texture = TexMgr_LoadImage (
			cl.worldmodel, name, *size_w, *size_h, SRC_SURF_INDICES, (byte *)lm->surface_indices, "", (src_offset_t)lm->surface_indices,
			TEXPREF_NEAREST | TEXPREF_NOPICMIP);
		SAFE_FREE (lm->surface_indices);

		for (int y = 0; y < LMBLOCK_HEIGHT / LM_CULL_BLOCK_H; y++)
			for (int x = 0; x < LMBLOCK_WIDTH / LM_CULL_BLOCK_W; x++)
				for (int l = 0; l < MAX_LIGHTSTYLES; l++)
					if (lightmaps[i].used_lightstyles[y][x][l])
						lightmaps[i].used_lightstyles[y][x][lightmaps[i].num_used_lightstyles[y][x]++] = l;
	}

	for (int i = 0; i < lightmap_count; i++)
	{
		struct lightmap_s *lm = &lightmaps[i];

		VkCommandBuffer command_buffer;
		VkBuffer		staging_buffer;
		int				staging_offset;
		byte		   *bounds_staging = R_StagingAllocate (WORKGROUP_BOUNDS_BUFFER_SIZE, 1, &command_buffer, &staging_buffer, &staging_offset);

		VkBufferCopy region;
		region.srcOffset = staging_offset;
		region.dstOffset = 0;
		region.size = WORKGROUP_BOUNDS_BUFFER_SIZE;
		vkCmdCopyBuffer (command_buffer, staging_buffer, lm->workgroup_bounds_buffer, 1, &region);

		R_StagingBeginCopy ();
		memcpy (bounds_staging, lm->workgroup_bounds, WORKGROUP_BOUNDS_BUFFER_SIZE);
		lm_compute_workgroup_bounds_t *staged_bounds = (lm_compute_workgroup_bounds_t *)bounds_staging;
		for (int j = 0; j < (LMBLOCK_WIDTH / 8) * (LMBLOCK_HEIGHT / 8); ++j)
			if (staged_bounds[j].submodel == LM_WORKGROUP_SUBMODEL_EMPTY)
				staged_bounds[j].submodel = 0; // empty workgroups cull like static world space
		R_StagingEndCopy ();
		SAFE_FREE (lm->workgroup_bounds);
	}

	// johnfitz -- warn about exceeding old limits
	// GLQuake limit was 64 textures of 128x128. Estimate how many 128x128 textures we would need
	// given that we are using lightmap_count of LMBLOCK_WIDTH x LMBLOCK_HEIGHT
	int i = lightmap_count * ((LMBLOCK_WIDTH / 128) * (LMBLOCK_HEIGHT / 128));
	if (i > 64)
		Con_DWarning ("%i lightmaps exceeds standard limit of 64.\n", i);
	// johnfitz
}

/*
=============================================================

	VBO support

=============================================================
*/

/*
==================
GL_DeleteBModelVertexBuffer
==================
*/
void GL_DeleteBModelVertexBuffer (void)
{
	GL_WaitForDeviceIdle ();
	R_FreeBuffer (bmodel_vertex_buffer, &bmodel_memory, &num_vulkan_bmodel_allocations);
	R_FreeBuffer (vertex_submodels_buffer, &vertex_submodels_buffer_memory, &num_vulkan_bmodel_allocations);
}

/*
==================
GL_DeleteBModelAccelerationStructures
==================
*/
void GL_DeleteBModelAccelerationStructures (void)
{
	if (bmodel_tlas == VK_NULL_HANDLE)
		return;

	GL_WaitForDeviceIdle ();
	TEMP_ALLOC (VkBuffer, buffers, 1 + MAX_MODELS);
	int num_buffers = 0;
	buffers[num_buffers++] = bmodel_indices_buffer;
	for (int i = 0; i < bmodel_num_blas; ++i)
	{
		qmodel_t *m = bmodel_blas_models[i];
		if (m->blas != VK_NULL_HANDLE)
		{
			vulkan_globals.vk_destroy_acceleration_structure (vulkan_globals.device, m->blas, NULL);
			buffers[num_buffers++] = m->buffer;
			m->blas = VK_NULL_HANDLE;
			m->buffer = VK_NULL_HANDLE;
			m->address = 0;
		}
		assert (m->buffer == VK_NULL_HANDLE);
		assert (m->address == 0);
	}
	R_FreeBuffers (num_buffers, buffers, &bmodel_as_device_memory, &num_vulkan_bmodel_allocations);

	vulkan_globals.vk_destroy_acceleration_structure (vulkan_globals.device, bmodel_tlas, NULL);
	vkDestroyBuffer (vulkan_globals.device, bmodel_tlas_buffer, NULL);
	R_FreeVulkanMemory (&bmodel_tlas_device_memory, &num_vulkan_bmodel_allocations);

	bmodel_tlas = VK_NULL_HANDLE;
	bmodel_tlas_buffer = VK_NULL_HANDLE;
	bmodel_tlas_size = 0;
	bmodel_indices_buffer = VK_NULL_HANDLE;
	bmodel_indices_device_address = 0;
	bmodel_num_blas = 0;
	TEMP_FREE (buffers);
}

/* Smooth the per-vertex normals already written into the world vertex
 * array. BSP vertices are not shared between faces, so faces that meet at a
 * position are found by a position hash. The angle keeps creases hard: only
 * faces within the threshold of the vertex's own face contribute. */
static uint32_t normal_position_key (const float p[3], int axis)
{
	const int value = (int)lrintf (p[axis] * 16.0f);
	return ((uint32_t)value) ^ 0x80000000u;
}
static void normal_edge_key (const float a[3], const float b[3], uint32_t keys[6])
{
	uint32_t first[3] = {normal_position_key (a, 0), normal_position_key (a, 1), normal_position_key (a, 2)};
	uint32_t second[3] = {normal_position_key (b, 0), normal_position_key (b, 1), normal_position_key (b, 2)};
	bool swap = false;
	for (int i = 0; i < 3 && !swap; ++i)
		if (first[i] != second[i]) swap = first[i] > second[i];
	if (swap) for (int i = 0; i < 3; ++i) { uint32_t t = first[i]; first[i] = second[i]; second[i] = t; }
	memcpy (keys, first, sizeof (first)); memcpy (keys + 3, second, sizeof (second));
}
static bool normal_point_on_segment (const float p[3], const float a[3], const float b[3])
{
	double ab[3], ap[3];
	for (int i = 0; i < 3; ++i) { ab[i] = (double)b[i] - a[i]; ap[i] = (double)p[i] - a[i]; }
	const double length2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
	if (length2 < 1e-12) return ap[0] * ap[0] + ap[1] * ap[1] + ap[2] * ap[2] < 1e-4;
	const double t = (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / length2;
	if (t < -1e-4 || t > 1.0001) return false;
	const double px = ap[0] - t * ab[0], py = ap[1] - t * ab[1], pz = ap[2] - t * ab[2];
	return px * px + py * py + pz * pz <= 1e-4;
}
/* QBSP can split a stored edge at a T-junction. Treat any BSP edge lying
 * wholly on a sharp segment as sharp too. */
static bool normal_edge_on_sharp (const float a[3], const float b[3])
{
	for (size_t i = 0; i < world_sharp_edge_count; ++i)
	{
		const float *first = &world_sharp_edges[i * 6], *second = &world_sharp_edges[i * 6 + 3];
		if (normal_point_on_segment (a, first, second) && normal_point_on_segment (b, first, second)) return true;
	}
	return false;
}
static size_t normal_edge_hash (const uint32_t keys[6], size_t mask)
{
	size_t hash = 1469598103934665603ull;
	for (int i = 0; i < 6; ++i) { hash ^= keys[i]; hash *= 1099511628211ull; }
	return hash & mask;
}
static void R_SmoothBModelNormals (float *varray, const uint32_t *neighbor0, const uint32_t *neighbor1)
{
	if (!varray || !bmodel_numverts || r_world_smooth_normals.value <= 0) return;
	float angle = r_world_smooth_angle.value;
	if (!isfinite (angle) || angle <= 0) return;
	if (angle > 179.9f) angle = 179.9f;
	const float cosine = cos (DEG2RAD (angle));
	const size_t count = (size_t)bmodel_numverts;
	uint32_t *next = malloc (count * sizeof (*next));
	float *source = malloc (count * 3 * sizeof (*source));
	if (!next || !source) { free (next); free (source); return; }
	for (size_t i = 0; i < count; ++i)
	{
		const float *n = &varray[i * VERTEXSIZE + 7];
		memcpy (&source[i * 3], n, 3 * sizeof (float));
		next[i] = UINT32_MAX;
	}
	size_t hash_size = 1;
	while (hash_size < count * 2) hash_size <<= 1;
	typedef struct { uint32_t x, y, z; uint32_t first; } normal_bucket_t;
	normal_bucket_t *buckets = malloc (hash_size * sizeof (*buckets));
	if (!buckets) { free (next); free (source); return; }
	for (size_t i = 0; i < hash_size; ++i) { buckets[i].first = UINT32_MAX; buckets[i].x = buckets[i].y = buckets[i].z = 0; }
	for (size_t i = 0; i < count; ++i)
	{
		const float *p = &varray[i * VERTEXSIZE];
		uint32_t x, y, z; memcpy (&x, &p[0], sizeof (x)); memcpy (&y, &p[1], sizeof (y)); memcpy (&z, &p[2], sizeof (z));
		size_t at = ((size_t)x * 73856093u ^ (size_t)y * 19349663u ^ (size_t)z * 83492791u) & (hash_size - 1);
		for (;;)
		{
			normal_bucket_t *b = &buckets[at];
			if (b->first == UINT32_MAX) { b->x = x; b->y = y; b->z = z; b->first = (uint32_t)i; break; }
			if (b->x == x && b->y == y && b->z == z) { next[i] = b->first; b->first = (uint32_t)i; break; }
			at = (at + 1) & (hash_size - 1);
		}
	}
	size_t sharp_size = 0;
	uint32_t *sharp_keys = NULL;
	unsigned char *sharp_used = NULL;
	if (world_sharp_edge_count)
	{
		sharp_size = 1;
		while (sharp_size < world_sharp_edge_count * 2) sharp_size <<= 1;
		sharp_keys = calloc (sharp_size * 6, sizeof (*sharp_keys));
		sharp_used = calloc (sharp_size, sizeof (*sharp_used));
		if (sharp_keys && sharp_used)
		{
			for (size_t i = 0; i < world_sharp_edge_count; ++i)
			{
				uint32_t keys[6]; normal_edge_key (&world_sharp_edges[i * 6], &world_sharp_edges[i * 6 + 3], keys);
				size_t at = normal_edge_hash (keys, sharp_size - 1);
				while (sharp_used[at]) at = (at + 1) & (sharp_size - 1);
				sharp_used[at] = 1; memcpy (sharp_keys + at * 6, keys, sizeof (keys));
			}
		}
		else { free (sharp_keys); free (sharp_used); sharp_keys = NULL; sharp_used = NULL; sharp_size = 0; }
	}
	for (size_t i = 0; i < count; ++i)
	{
		const float *p = &varray[i * VERTEXSIZE];
		uint32_t x, y, z; memcpy (&x, &p[0], sizeof (x)); memcpy (&y, &p[1], sizeof (y)); memcpy (&z, &p[2], sizeof (z));
		size_t at = ((size_t)x * 73856093u ^ (size_t)y * 19349663u ^ (size_t)z * 83492791u) & (hash_size - 1);
		while (buckets[at].x != x || buckets[at].y != y || buckets[at].z != z) at = (at + 1) & (hash_size - 1);
		const float *own = &source[i * 3];
		bool incident_sharp[2] = {false, false};
		uint32_t incident_neighbor[2] = {UINT32_MAX, UINT32_MAX};
		if (sharp_size && neighbor0 && neighbor1 && neighbor0[i] != UINT32_MAX && neighbor1[i] != UINT32_MAX)
		{
			incident_neighbor[0] = neighbor0[i]; incident_neighbor[1] = neighbor1[i];
			for (int a = 0; a < 2; ++a)
			{
				uint32_t keys[6];
				normal_edge_key (&varray[(size_t)i * VERTEXSIZE], &varray[(size_t)incident_neighbor[a] * VERTEXSIZE], keys);
				size_t slot = normal_edge_hash (keys, sharp_size - 1);
				while (sharp_used[slot]) { if (!memcmp (sharp_keys + slot * 6, keys, sizeof (keys))) { incident_sharp[a] = true; break; } slot = (slot + 1) & (sharp_size - 1); }
				if (!incident_sharp[a]) incident_sharp[a] = normal_edge_on_sharp (&varray[(size_t)i * VERTEXSIZE], &varray[(size_t)incident_neighbor[a] * VERTEXSIZE]);
			}
		}
		float sum[3] = {0, 0, 0};
		for (uint32_t j = buckets[at].first; j != UINT32_MAX; j = next[j])
		{
			const float *other = &source[(size_t)j * 3];
			if (own[0] * other[0] + own[1] * other[1] + own[2] * other[2] < cosine) continue;
			bool sharp = false;
			if ((incident_sharp[0] || incident_sharp[1]) && neighbor0 && neighbor1 && neighbor0[j] != UINT32_MAX && neighbor1[j] != UINT32_MAX)
			{
				const uint32_t nj[2] = {neighbor0[j], neighbor1[j]};
				for (int a = 0; a < 2 && !sharp; ++a) if (incident_sharp[a])
					for (int b = 0; b < 2 && !sharp; ++b)
						sharp = !memcmp (&varray[(size_t)incident_neighbor[a] * VERTEXSIZE],
							&varray[(size_t)nj[b] * VERTEXSIZE], 3 * sizeof (float));
			}
			if (sharp) continue;
			sum[0] += other[0]; sum[1] += other[1]; sum[2] += other[2];
		}
		float length = sqrtf (sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
		if (length < 1e-8f) { memcpy (&varray[i * VERTEXSIZE + 7], own, 3 * sizeof (float)); continue; }
		varray[i * VERTEXSIZE + 7] = sum[0] / length;
		varray[i * VERTEXSIZE + 8] = sum[1] / length;
		varray[i * VERTEXSIZE + 9] = sum[2] / length;
	}
	free (buckets); free (next); free (source); free (sharp_keys); free (sharp_used);
}
/*
==================
GL_BuildBModelVertexBuffer

Deletes gl_bmodel_vbo if it already exists, then rebuilds it with all
surfaces from world + all brush models
==================
*/
void GL_BuildBModelVertexBuffer (void)
{
	unsigned int varray_bytes;
	int			 i, j;
	qmodel_t	*m;

	// count all verts in all models
	bmodel_numverts = 0;
	for (j = 1; j < MAX_MODELS; j++)
	{
		m = GL_UniqueBrushModel (j);
		if (!m || m->name[0] == '*')
			continue;

		for (i = 0; i < m->numsurfaces; i++)
		{
			bmodel_numverts += m->surfaces[i].numedges;
		}
	}

	// build vertex array
	varray_bytes = VERTEXSIZE * sizeof (float) * bmodel_numverts;
	TEMP_ALLOC_ZEROED (float, varray, varray_bytes / sizeof (float));
	TEMP_ALLOC_ZEROED (uint32_t, vertex_submodels, bmodel_numverts);
	uint32_t *neighbor0 = malloc ((size_t)(bmodel_numverts ? bmodel_numverts : 1) * sizeof (*neighbor0));
	uint32_t *neighbor1 = malloc ((size_t)(bmodel_numverts ? bmodel_numverts : 1) * sizeof (*neighbor1));
	if (neighbor0) for (int i = 0; i < bmodel_numverts; ++i) neighbor0[i] = UINT32_MAX;
	if (neighbor1) for (int i = 0; i < bmodel_numverts; ++i) neighbor1[i] = UINT32_MAX;

	int current_submodel = 0;
	for (j = 1; j < MAX_MODELS; j++)
	{
		m = GL_UniqueBrushModel (j);
		if (!m || m->name[0] == '*')
			continue;

		for (i = 0; i < m->numsurfaces; i++)
		{
			msurface_t *s = &m->surfaces[i];
			memcpy (&varray[VERTEXSIZE * s->vbo_firstvert], s->polys->verts, VERTEXSIZE * sizeof (float) * s->numedges);
			float face[3]; VectorCopy (s->plane->normal, face);
			if (s->flags & SURF_PLANEBACK) VectorSubtract (vec3_origin, face, face);
			for (int v = 0; v < s->numedges; ++v)
			{
				const int index = s->vbo_firstvert + v;
				float *normal = &varray[VERTEXSIZE * index + 7];
				normal[0] = face[0]; normal[1] = face[1]; normal[2] = face[2];
				if (neighbor0 && neighbor1)
				{
					neighbor0[index] = (uint32_t)(s->vbo_firstvert + (v + s->numedges - 1) % s->numedges);
					neighbor1[index] = (uint32_t)(s->vbo_firstvert + (v + 1) % s->numedges);
				}
			}

			uint32_t submodel = 0;
			if (j == 1) // the worldmodel surface array also contains all movable submodel surfaces
			{
				while (((current_submodel + 1) < m->numsubmodels) && (i >= m->submodels[current_submodel + 1].firstface))
					++current_submodel;
				if (current_submodel < num_worldmodel_submodels)
					submodel = current_submodel;
			}
			for (int v = 0; v < s->numedges; v++)
				vertex_submodels[s->vbo_firstvert + v] = submodel;
		}
	}

	R_SmoothBModelNormals (varray, neighbor0, neighbor1);
	free (neighbor0); free (neighbor1);
	VkImageUsageFlags usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	if (vulkan_globals.ray_query)
		usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

	// Allocate & upload to GPU
	R_CreateBuffer (
		&bmodel_vertex_buffer, &bmodel_memory, varray_bytes, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_bmodel_allocations,
		&bmodel_vertex_buffer_device_address, "BModel vertices");
	R_StagingUploadBuffer (bmodel_vertex_buffer, varray_bytes, (byte *)varray);

	R_CreateBuffer (
		&vertex_submodels_buffer, &vertex_submodels_buffer_memory, bmodel_numverts * sizeof (uint32_t),
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_bmodel_allocations, NULL,
		"BModel vertex submodels");
	R_StagingUploadBuffer (vertex_submodels_buffer, bmodel_numverts * sizeof (uint32_t), (byte *)vertex_submodels);
	TEMP_FREE (vertex_submodels);
	TEMP_FREE (varray);

	if (vulkan_globals.bmodel_instances_desc_set != VK_NULL_HANDLE)
		R_FreeDescriptorSet (vulkan_globals.bmodel_instances_desc_set, &vulkan_globals.bmodel_instances_set_layout);
	vulkan_globals.bmodel_instances_desc_set = R_AllocateDescriptorSet (&vulkan_globals.bmodel_instances_set_layout);

	ZEROED_STRUCT (VkDescriptorBufferInfo, vertex_submodels_buffer_info);
	vertex_submodels_buffer_info.buffer = vertex_submodels_buffer;
	vertex_submodels_buffer_info.offset = 0;
	vertex_submodels_buffer_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT (VkDescriptorBufferInfo, bmodel_instances_buffer_info);
	bmodel_instances_buffer_info.buffer = bmodel_instances_buffer;
	bmodel_instances_buffer_info.offset = 0;
	bmodel_instances_buffer_info.range = VK_WHOLE_SIZE;

	ZEROED_STRUCT_ARRAY (VkWriteDescriptorSet, instance_writes, 2);
	instance_writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	instance_writes[0].dstBinding = 0;
	instance_writes[0].dstArrayElement = 0;
	instance_writes[0].descriptorCount = 1;
	instance_writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	instance_writes[0].dstSet = vulkan_globals.bmodel_instances_desc_set;
	instance_writes[0].pBufferInfo = &vertex_submodels_buffer_info;
	instance_writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	instance_writes[1].dstBinding = 1;
	instance_writes[1].dstArrayElement = 0;
	instance_writes[1].descriptorCount = 1;
	instance_writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	instance_writes[1].dstSet = vulkan_globals.bmodel_instances_desc_set;
	instance_writes[1].pBufferInfo = &bmodel_instances_buffer_info;
	vkUpdateDescriptorSets (vulkan_globals.device, countof (instance_writes), instance_writes, 0, NULL);
}

/*
==================
GL_BuildBModelAccelerationStructures
==================
*/
void GL_BuildBModelAccelerationStructures (void)
{
	VkResult err;

	if (!vulkan_globals.ray_query || !r_rtshadows.value || (bmodel_tlas != VK_NULL_HANDLE))
		return;

	// count all tris in all models
	uint32_t total_num_triangles = 0;
	TEMP_ALLOC_ZEROED (uint32_t, blas_num_tris, MAX_MODELS);
	TEMP_ALLOC_ZEROED (VkAccelerationStructureGeometryKHR, blas_geometries, MAX_MODELS);
	TEMP_ALLOC_ZEROED (VkAccelerationStructureBuildGeometryInfoKHR, blas_geometry_infos, MAX_MODELS);
	TEMP_ALLOC_ZEROED (VkAccelerationStructureBuildSizesInfoKHR, blas_sizes_infos, MAX_MODELS);
	TEMP_ALLOC_ZEROED (qmodel_t *, blas_models, MAX_MODELS);
	TEMP_ALLOC_ZEROED (buffer_create_info_t, buffer_create_infos, 1 + MAX_MODELS);

	size_t scratch_buffer_size = 0;
	int	   num_blas = 0;
	for (int j = 1; j < MAX_MODELS; j++)
	{
		qmodel_t *m = GL_UniqueBrushModel (j);
		if (!m)
			continue;
		if (m->flags & MF_HOLEY)
			continue;

		for (int i = m->firstmodelsurface; i < m->firstmodelsurface + m->nummodelsurfaces; i++)
		{
			msurface_t *s = &m->surfaces[i];
			if ((s->flags & ~SURF_PLANEBACK) != 0)
				continue;
			total_num_triangles += m->surfaces[i].numedges - 2;
			blas_num_tris[num_blas] += m->surfaces[i].numedges - 2;
		}
		if (blas_num_tris[num_blas] == 0)
			continue;

		blas_models[num_blas] = m;

		VkAccelerationStructureGeometryKHR *blas_geometry = &blas_geometries[num_blas];
		blas_geometry->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		blas_geometry->geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
		blas_geometry->geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
		blas_geometry->geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
		blas_geometry->geometry.triangles.vertexStride = VERTEXSIZE * sizeof (float);
		blas_geometry->geometry.triangles.maxVertex = bmodel_numverts;
		blas_geometry->geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;

		VkAccelerationStructureBuildGeometryInfoKHR *blas_geometry_info = &blas_geometry_infos[num_blas];
		blas_geometry_info->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		blas_geometry_info->type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		blas_geometry_info->flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		blas_geometry_info->mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		blas_geometry_info->geometryCount = 1;
		blas_geometry_info->pGeometries = blas_geometry;

		VkAccelerationStructureBuildSizesInfoKHR *blas_build_sizes_info = &blas_sizes_infos[num_blas];
		blas_build_sizes_info->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		vulkan_globals.vk_get_acceleration_structure_build_sizes (
			vulkan_globals.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, blas_geometry_info, &blas_num_tris[num_blas], blas_build_sizes_info);

		scratch_buffer_size = q_max (scratch_buffer_size, blas_build_sizes_info->buildScratchSize);
		++num_blas;
	}

	if (num_blas == 0)
	{
		TEMP_FREE (blas_num_tris);
		TEMP_FREE (blas_geometries);
		TEMP_FREE (blas_geometry_infos);
		TEMP_FREE (blas_sizes_infos);
		TEMP_FREE (blas_models);
		TEMP_FREE (buffer_create_infos);
		return;
	}

	// Query TLAS sizes for initial instance count
	{
		ZEROED_STRUCT (VkAccelerationStructureGeometryKHR, tlas_geometry);
		tlas_geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		tlas_geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
		tlas_geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;

		ZEROED_STRUCT (VkAccelerationStructureBuildGeometryInfoKHR, tlas_geometry_info);
		tlas_geometry_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		tlas_geometry_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
		tlas_geometry_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
		tlas_geometry_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		tlas_geometry_info.geometryCount = 1;
		tlas_geometry_info.pGeometries = &tlas_geometry;

		ZEROED_STRUCT (VkAccelerationStructureBuildSizesInfoKHR, tlas_build_sizes_info);
		tlas_build_sizes_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		vulkan_globals.vk_get_acceleration_structure_build_sizes (
			vulkan_globals.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlas_geometry_info, &bmodel_tlas_max_instances, &tlas_build_sizes_info);

		scratch_buffer_size = q_max (scratch_buffer_size, tlas_build_sizes_info.buildScratchSize);
		bmodel_tlas_size = tlas_build_sizes_info.accelerationStructureSize;
	}

	const size_t indices_size = total_num_triangles * 3 * sizeof (uint32_t);

	buffer_create_infos[0].buffer = &bmodel_indices_buffer;
	buffer_create_infos[0].size = indices_size;
	buffer_create_infos[0].usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	buffer_create_infos[0].address = &bmodel_indices_device_address;
	buffer_create_infos[0].name = "BModel indices";

	for (int i = 0; i < num_blas; ++i)
	{
		buffer_create_info_t *create_info = &buffer_create_infos[1 + i];
		create_info->buffer = &blas_models[i]->buffer;
		create_info->size = blas_sizes_infos[i].accelerationStructureSize;
		create_info->usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		create_info->name = "BModel BLAS";
	}

	const size_t total_as_device_size = R_CreateBuffers (
		1 + num_blas, buffer_create_infos, &bmodel_as_device_memory, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &num_vulkan_bmodel_allocations, "BModel AS");

	Sys_Printf ("Allocating acceleration structure data (%u KB)\n", (int)(total_as_device_size / 1024ull));

	R_AllocateTLAS ();

	R_EnsureASScratchBufferSize (scratch_buffer_size);

	VkBuffer		staging_buffer;
	VkCommandBuffer command_buffer;
	int				staging_offset;
	unsigned char  *staging_memory = R_StagingAllocate (indices_size, 1, &command_buffer, &staging_buffer, &staging_offset);

	{
		ZEROED_STRUCT (VkBufferCopy, region);
		region.srcOffset = staging_offset;
		region.dstOffset = 0;
		region.size = indices_size;
		vkCmdCopyBuffer (command_buffer, staging_buffer, bmodel_indices_buffer, 1, &region);

		ZEROED_STRUCT (VkMemoryBarrier, memory_barrier);
		memory_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		memory_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		memory_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vulkan_globals.vk_cmd_pipeline_barrier (
			command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &memory_barrier, 0, NULL, 0, NULL);
	}

	size_t scratch_offset = 0;
	size_t indices_offsets = 0;
	for (int i = 0; i < num_blas; ++i)
	{
		scratch_offset =
			q_align (scratch_offset, vulkan_globals.physical_device_acceleration_structure_properties.minAccelerationStructureScratchOffsetAlignment);

		if ((scratch_offset + blas_sizes_infos[i].buildScratchSize) > scratch_buffer_size)
		{
			ZEROED_STRUCT (VkMemoryBarrier, memory_barrier);
			memory_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			memory_barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
			memory_barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
			vulkan_globals.vk_cmd_pipeline_barrier (
				command_buffer, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1,
				&memory_barrier, 0, NULL, 0, NULL);
			scratch_offset = 0;
		}

		ZEROED_STRUCT (VkAccelerationStructureCreateInfoKHR, acceleration_structure_create_info);
		acceleration_structure_create_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		acceleration_structure_create_info.buffer = blas_models[i]->buffer;
		acceleration_structure_create_info.size = blas_sizes_infos[i].accelerationStructureSize;
		acceleration_structure_create_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		err = vulkan_globals.vk_create_acceleration_structure (vulkan_globals.device, &acceleration_structure_create_info, NULL, &blas_models[i]->blas);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateAccelerationStructure failed with code %i", (int)err);

		ZEROED_STRUCT (VkAccelerationStructureDeviceAddressInfoKHR, address_info);
		address_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		address_info.accelerationStructure = blas_models[i]->blas;
		blas_models[i]->address = vulkan_globals.vk_get_acceleration_structure_device_address (vulkan_globals.device, &address_info);

		ZEROED_STRUCT (VkAccelerationStructureBuildRangeInfoKHR, build_range_info);
		build_range_info.primitiveCount = blas_num_tris[i];
		VkAccelerationStructureBuildGeometryInfoKHR *blas_geometry_info = &blas_geometry_infos[i];
		blas_geometry_info->dstAccelerationStructure = blas_models[i]->blas;
		blas_geometry_info->scratchData.deviceAddress = as_scratch_buffer.device_address + scratch_offset;
		VkAccelerationStructureGeometryKHR *blas_geometry = &blas_geometries[i];
		blas_geometry->geometry.triangles.vertexData.deviceAddress = bmodel_vertex_buffer_device_address;
		blas_geometry->geometry.triangles.indexData.deviceAddress = bmodel_indices_device_address + indices_offsets;
		const VkAccelerationStructureBuildRangeInfoKHR *build_range_info_ptr = &build_range_info;
		vulkan_globals.vk_cmd_build_acceleration_structures (command_buffer, 1, blas_geometry_info, &build_range_info_ptr);

		scratch_offset += blas_sizes_infos[i].buildScratchSize;
		indices_offsets += blas_num_tris[i] * 3 * sizeof (uint32_t);
	}

	{
		ZEROED_STRUCT (VkMemoryBarrier, memory_barrier);
		memory_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
		memory_barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		memory_barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
		vulkan_globals.vk_cmd_pipeline_barrier (
			command_buffer, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1,
			&memory_barrier, 0, NULL, 0, NULL);
	}

	TEMP_FREE (blas_num_tris);
	TEMP_FREE (blas_geometries);
	TEMP_FREE (blas_geometry_infos);
	TEMP_FREE (blas_sizes_infos);
	bmodel_num_blas = num_blas;
	memcpy (bmodel_blas_models, blas_models, num_blas * sizeof (*blas_models));
	TEMP_FREE (blas_models);
	TEMP_FREE (buffer_create_infos);

	uint32_t *indices = (uint32_t *)staging_memory;
	uint32_t  current_index = 0;
	R_StagingBeginCopy ();

	for (int j = 1; j < MAX_MODELS; j++)
	{
		qmodel_t *m = GL_UniqueBrushModel (j);
		if (!m)
			continue;
		if (m->flags & MF_HOLEY)
			continue;

		for (int i = m->firstmodelsurface; i < m->firstmodelsurface + m->nummodelsurfaces; i++)
		{
			msurface_t *s = &m->surfaces[i];
			if ((s->flags & ~SURF_PLANEBACK) != 0)
				continue;

			for (int k = 2; k < s->numedges; ++k)
			{
				indices[current_index++] = s->vbo_firstvert;
				indices[current_index++] = s->vbo_firstvert + k - 1;
				indices[current_index++] = s->vbo_firstvert + k;
			}
		}
	}
	R_StagingEndCopy ();
}

void R_RebuildBrushModels (qboolean newmap)
{
	GL_WaitForDeviceIdle ();
	R_FreeMeshlets ();
	GL_DeleteBModelAccelerationStructures ();
	GL_DeleteBModelVertexBuffer ();

	// Mod_ClearAll already freed these textures on a map change, but not on a late precache.
	if (!newmap)
	{
		for (int i = 0; i < lightmap_count; i++)
		{
			TexMgr_FreeTexture (lightmaps[i].texture);
			TexMgr_FreeTexture (lightmaps[i].surface_indices_texture);
			for (int j = 0; j < MAXLIGHTMAPS * 3 / 4; j++)
				if (lightmaps[i].lightstyle_textures[j] != nulltexture)
					TexMgr_FreeTexture (lightmaps[i].lightstyle_textures[j]);
		}
	}

	GL_BuildLightmaps ();
	GL_BuildBModelVertexBuffer ();
	GL_BuildBModelAccelerationStructures ();
	GL_SetupIndirectDraws ();
	if (r_meshlets.value && indirect_ready && vulkan_globals.meshlet_cull_pipeline.handle)
	{
		R_BakeMeshlets ();
		R_PrepareMeshletOccluders ();
	}
	GL_SetupLightmapCompute ();
	GL_UpdateLightmapDescriptorSets ();
}

/*
=============
R_BuildTopLevelAccelerationStructure
=============
*/
void R_BuildTopLevelAccelerationStructure (void *unused)
{
	if (bmodel_tlas == VK_NULL_HANDLE)
		return;

	cb_context_t *cbx = &vulkan_globals.primary_cb_contexts[PCBX_BUILD_ACCELERATION_STRUCTURES];

	/* Animated BLAS and TLAS builds share the same scratch allocation across
	 * frame slots. Queue order alone does not make a previous frame's writes
	 * available to this frame's build or allow the scratch range to be reused. */
	const VkMemoryBarrier scratch_reuse = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
	vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
		VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &scratch_reuse, 0, NULL, 0, NULL);

	// Update animated entity BLASes first
	R_UpdateAnimatedBLASes (cbx);

	R_BeginDebugUtilsLabel (cbx, "Build TLAS");

	int num_instances = 0;
	for (int i = 0; i < cl.num_entities + cl.num_statics; ++i)
	{
		entity_t *e = (i < cl.num_entities) ? &cl.entities[i] : cl.static_entities[i - cl.num_entities];
		if (!e->model || e->model->needload)
			continue;
		if ((e->alpha != ENTALPHA_DEFAULT) && (ENTALPHA_DECODE (e->alpha) < 1.0f))
			continue;

		// Brush models use model BLAS, alias models use entity BLAS
		if (e->model->type == mod_brush && e->model->blas != VK_NULL_HANDLE)
			++num_instances;
		else if (
			e->model->type == mod_alias && e->blas_data && e->blas_data->blas != VK_NULL_HANDLE && !e->blas_data->needs_initial_build &&
			e->blas_data->model == e->model)
			++num_instances;
	}

	VkDeviceAddress						instances_device_address;
	VkAccelerationStructureInstanceKHR *instances = (VkAccelerationStructureInstanceKHR *)R_StorageAllocate (
		num_instances * sizeof (VkAccelerationStructureInstanceKHR), NULL, NULL, &instances_device_address);

	num_instances = 0;
	for (int i = 0; i < cl.num_entities + cl.num_statics; ++i)
	{
		entity_t *e = (i < cl.num_entities) ? &cl.entities[i] : cl.static_entities[i - cl.num_entities];
		if (!e->model || e->model->needload)
			continue;
		if ((e->alpha != ENTALPHA_DEFAULT) && (ENTALPHA_DECODE (e->alpha) < 1.0f))
			continue;

		VkDeviceAddress address = 0;
		qboolean		is_alias = false;

		if (e->model->type == mod_brush && e->model->blas != VK_NULL_HANDLE)
		{
			address = e->model->address;
		}
		else if (
			e->model->type == mod_alias && e->blas_data && e->blas_data->blas != VK_NULL_HANDLE && !e->blas_data->needs_initial_build &&
			e->blas_data->model == e->model)
		{
			address = e->blas_data->address;
			is_alias = true;
		}
		else
		{
			continue;
		}

		vec3_t lerped_origin, lerped_angles;
		if (is_alias)
			R_GetEntityLerpedTransform (e, lerped_origin, lerped_angles);
		else
		{
			VectorCopy (e->origin, lerped_origin);
			VectorCopy (e->angles, lerped_angles);
		}
		lerped_angles[0] = -lerped_angles[0]; // quake bug

		float model_matrix[16];
		IdentityMatrix (model_matrix);
		/* A ragdoll's joints are in the world already. */
		const qboolean ragdoll = is_alias && e->ragdoll_joints > 0 && e->model->type == mod_alias &&
								 CL_RagdollPose (e, ((const aliashdr_t *)(e->compiled_instance ? Mod_Extradata_Exact (e->model, e->skinnum) : Mod_Extradata (e->model)))->numjoints);
		if (e->model != cl.worldmodel && !ragdoll)
			R_RotateForEntityScale (model_matrix, lerped_origin, lerped_angles, R_EntityModelScale (e));

		// For alias models, apply scale_origin translation and scale
		if (is_alias)
		{
			aliashdr_t *hdr = e->compiled_instance ? Mod_Extradata_Exact (e->model, e->skinnum) : Mod_Extradata (e->model);
			if (hdr)
			{
				float translation_matrix[16];
				TranslationMatrix (translation_matrix, hdr->scale_origin[0], hdr->scale_origin[1], hdr->scale_origin[2]);
				MatrixMultiply (model_matrix, translation_matrix);

				float scale_matrix[16];
				ScaleMatrix (scale_matrix, hdr->scale[0], hdr->scale[1], hdr->scale[2]);
				MatrixMultiply (model_matrix, scale_matrix);
			}
		}

		VkAccelerationStructureInstanceKHR *instance = &instances[num_instances];
		instance->transform.matrix[0][0] = model_matrix[0];
		instance->transform.matrix[0][1] = model_matrix[4];
		instance->transform.matrix[0][2] = model_matrix[8];
		instance->transform.matrix[0][3] = model_matrix[12];
		instance->transform.matrix[1][0] = model_matrix[1];
		instance->transform.matrix[1][1] = model_matrix[5];
		instance->transform.matrix[1][2] = model_matrix[9];
		instance->transform.matrix[1][3] = model_matrix[13];
		instance->transform.matrix[2][0] = model_matrix[2];
		instance->transform.matrix[2][1] = model_matrix[6];
		instance->transform.matrix[2][2] = model_matrix[10];
		instance->transform.matrix[2][3] = model_matrix[14];
		instance->instanceCustomIndex = 0;
		instance->mask = 0xFF;
		instance->instanceShaderBindingTableRecordOffset = 0;
		instance->flags = VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR | VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		instance->accelerationStructureReference = address;

		++num_instances;
	}

	ZEROED_STRUCT (VkAccelerationStructureGeometryKHR, tlas_geometry);
	tlas_geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	tlas_geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	tlas_geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	tlas_geometry.geometry.instances.data.deviceAddress = instances_device_address;

	ZEROED_STRUCT (VkAccelerationStructureBuildGeometryInfoKHR, tlas_geometry_info);
	tlas_geometry_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	tlas_geometry_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	tlas_geometry_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
	tlas_geometry_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	tlas_geometry_info.geometryCount = 1;
	tlas_geometry_info.pGeometries = &tlas_geometry;

	// Resize TLAS if instance count exceeds current capacity
	if ((uint32_t)num_instances > bmodel_tlas_max_instances)
	{
		tlas_garbage[tlas_garbage_index] = bmodel_tlas;
		dynbuffer_t tlas_dynbuf;
		memset (&tlas_dynbuf, 0, sizeof (tlas_dynbuf));
		tlas_dynbuf.buffer = bmodel_tlas_buffer;
		R_AddDynamicBufferGarbage (bmodel_tlas_device_memory, &tlas_dynbuf, 1, NULL);

		bmodel_tlas_max_instances = ((num_instances / TLAS_SIZE_MULTIPLE) + 1) * TLAS_SIZE_MULTIPLE;

		ZEROED_STRUCT (VkAccelerationStructureBuildSizesInfoKHR, new_tlas_sizes);
		new_tlas_sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
		vulkan_globals.vk_get_acceleration_structure_build_sizes (
			vulkan_globals.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlas_geometry_info, &bmodel_tlas_max_instances, &new_tlas_sizes);
		bmodel_tlas_size = new_tlas_sizes.accelerationStructureSize;

		Sys_Printf ("Reallocating TLAS for %u instances (%u KB)\n", bmodel_tlas_max_instances, (uint32_t)(bmodel_tlas_size / 1024));
		R_AllocateTLAS ();
	}

	const uint32_t							 tlas_num_instances = num_instances;
	VkAccelerationStructureBuildSizesInfoKHR tlas_sizes;
	tlas_sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	tlas_sizes.pNext = NULL;
	vulkan_globals.vk_get_acceleration_structure_build_sizes (
		vulkan_globals.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlas_geometry_info, &tlas_num_instances, &tlas_sizes);

	R_EnsureASScratchBufferSize (tlas_sizes.buildScratchSize);

	tlas_geometry_info.dstAccelerationStructure = bmodel_tlas;
	tlas_geometry_info.scratchData.deviceAddress = as_scratch_buffer.device_address;

	ZEROED_STRUCT (VkAccelerationStructureBuildRangeInfoKHR, build_range_info);
	build_range_info.primitiveCount = num_instances;
	const VkAccelerationStructureBuildRangeInfoKHR *build_range_info_ptr = &build_range_info;
	vulkan_globals.vk_cmd_build_acceleration_structures (cbx->cb, 1, &tlas_geometry_info, &build_range_info_ptr);

	ZEROED_STRUCT (VkMemoryBarrier, memory_barrier);
	memory_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	memory_barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
	memory_barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
	vulkan_globals.vk_cmd_pipeline_barrier (
		cbx->cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memory_barrier, 0, NULL, 0, NULL);

	R_EndDebugUtilsLabel (cbx);
}

/*
=================
SoA_FillBoxLane
=================
*/
void SoA_FillBoxLane (soa_aabb_t *boxes, int index, vec3_t mins, vec3_t maxs)
{
	float *dst = boxes[index >> 3];
	index &= 7;
	dst[index + 0] = mins[0];
	dst[index + 8] = maxs[0];
	dst[index + 16] = mins[1];
	dst[index + 24] = maxs[1];
	dst[index + 32] = mins[2];
	dst[index + 40] = maxs[2];
}

/*
=================
SoA_FillPlaneLane
=================
*/
void SoA_FillPlaneLane (soa_plane_t *planes, int index, mplane_t *src, qboolean flip)
{
	float  side = flip ? -1.0f : 1.0f;
	float *dst = planes[index >> 3];
	index &= 7;
	dst[index + 0] = side * src->normal[0];
	dst[index + 8] = side * src->normal[1];
	dst[index + 16] = side * src->normal[2];
	dst[index + 24] = side * src->dist;
}

/*
===============
GL_PrepareSIMDData
===============
*/
void GL_PrepareSIMDAndParallelData (void)
{
	cl.worldmodel->surfvis = Mem_Alloc (((cl.worldmodel->numsurfaces + 31) / 8));
#ifdef USE_SIMD
	int i;

	cl.worldmodel->soa_leafbounds = Mem_Alloc (6 * sizeof (float) * ((cl.worldmodel->numleafs + 31) & ~7));
	cl.worldmodel->soa_surfplanes = Mem_Alloc (4 * sizeof (float) * ((cl.worldmodel->numsurfaces + 31) & ~7));

	for (i = 0; i < cl.worldmodel->numleafs; ++i)
	{
		mleaf_t *leaf = &cl.worldmodel->leafs[i + 1];
		SoA_FillBoxLane (cl.worldmodel->soa_leafbounds, i, leaf->minmaxs, leaf->minmaxs + 3);
	}

	for (i = 0; i < cl.worldmodel->numsurfaces; ++i)
	{
		msurface_t *surf = &cl.worldmodel->surfaces[i];
		SoA_FillPlaneLane (cl.worldmodel->soa_surfplanes, i, surf->plane, surf->flags & SURF_PLANEBACK);
	}
#endif // def USE_SIMD
}

/*
===============
R_AddDynamicLights
===============
*/
void R_AddDynamicLights (msurface_t *surf)
{
	int			lnum;
	int			sd, td;
	float		dist, rad, minlight;
	vec3_t		impact, local;
	int			s, t;
	int			i;
	int			smax, tmax;
	mtexinfo_t *tex;
	// johnfitz -- lit support via lordhavoc
	float		cred, cgreen, cblue, brightness;
	unsigned   *bl;
	// johnfitz

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	tex = surf->texinfo;

	for (lnum = 0; lnum < MAX_DLIGHTS; lnum++)
	{
		if (!(surf->dlightbits[lnum >> 5] & (1U << (lnum & 31))))
			continue; // not lit by this light

		// lightmap_dlight_origins holds the light position in the space of the model this surface belongs to
		rad = cl_dlights[lnum].radius;
		dist = DotProduct (lightmap_dlight_origins[lnum], surf->plane->normal) - surf->plane->dist;
		rad -= fabs (dist);
		minlight = cl_dlights[lnum].minlight;
		if (rad < minlight)
			continue;
		minlight = rad - minlight;

		for (i = 0; i < 3; i++)
		{
			impact[i] = lightmap_dlight_origins[lnum][i] - surf->plane->normal[i] * dist;
		}

		local[0] = DotProduct (impact, tex->vecs[0]) + tex->vecs[0][3];
		local[1] = DotProduct (impact, tex->vecs[1]) + tex->vecs[1][3];

		local[0] -= surf->texturemins[0];
		local[1] -= surf->texturemins[1];

		// johnfitz -- lit support via lordhavoc
		bl = blocklights;
		cred = cl_dlights[lnum].color[0] * 256.0f;
		cgreen = cl_dlights[lnum].color[1] * 256.0f;
		cblue = cl_dlights[lnum].color[2] * 256.0f;
		// johnfitz
		for (t = 0; t < tmax; t++)
		{
			td = local[1] - t * 16;
			if (td < 0)
				td = -td;
			for (s = 0; s < smax; s++)
			{
				sd = local[0] - s * 16;
				if (sd < 0)
					sd = -sd;
				if (sd > td)
					dist = sd + (td >> 1);
				else
					dist = td + (sd >> 1);
				if (dist < minlight)
				// johnfitz -- lit support via lordhavoc
				{
					brightness = rad - dist;
					bl[0] += (int)(brightness * cred);
					bl[1] += (int)(brightness * cgreen);
					bl[2] += (int)(brightness * cblue);
				}
				bl += 3;
				// johnfitz
			}
		}
	}
}

/*
===============
R_AccumulateLightmap

Scales 'lightmap' contents (RGB8) by 'scale' and accumulates
the result in the 'blocklights' array (RGB32)
===============
*/
void R_AccumulateLightmap (byte *lightmap, unsigned scale, int texels)
{
	unsigned *bl = blocklights;
	int		  size = texels * 3;

#if defined(USE_SIMD)
	if (use_simd && size >= 8)
	{
#if defined(USE_SSE2)
		__m128i vscale = _mm_set1_epi16 (scale);
		__m128i vlo, vhi, vdst, vsrc, v;

		while (size >= 8)
		{
			vsrc = _mm_loadl_epi64 ((const __m128i *)lightmap);

			v = _mm_unpacklo_epi8 (vsrc, _mm_setzero_si128 ());
			vlo = _mm_mullo_epi16 (v, vscale);
			vhi = _mm_mulhi_epu16 (v, vscale);

			vdst = _mm_loadu_si128 ((const __m128i *)bl);
			vdst = _mm_add_epi32 (vdst, _mm_unpacklo_epi16 (vlo, vhi));
			_mm_storeu_si128 ((__m128i *)bl, vdst);
			bl += 4;

			vdst = _mm_loadu_si128 ((const __m128i *)bl);
			vdst = _mm_add_epi32 (vdst, _mm_unpackhi_epi16 (vlo, vhi));
			_mm_storeu_si128 ((__m128i *)bl, vdst);
			bl += 4;

			lightmap += 8;
			size -= 8;
		}
#elif defined(USE_NEON)
		while (size >= 8)
		{
			uint8x8_t  lm_uint_8x8 = vld1_u8 (lightmap);
			uint16x8_t lm_uint_16x8 = vmovl_u8 (lm_uint_8x8);

			uint32x4_t lm_old_low_4x32bit = vld1q_u32 (bl);
			uint16x4_t lm_uint_low_16x4 = vget_low_u16 (lm_uint_16x8);
			uint32x4_t lm_scaled_accum_low_4x32bit = vmlal_n_u16 (lm_old_low_4x32bit, lm_uint_low_16x4, scale);
			vst1q_u32 (bl, lm_scaled_accum_low_4x32bit);
			bl += 4;

			uint32x4_t lm_old_high_4x32bit = vld1q_u32 (bl);
			uint16x4_t lm_uint_high_16x4 = vget_high_u16 (lm_uint_16x8);
			uint32x4_t lm_scaled_accum_high_4x32bit = vmlal_n_u16 (lm_old_high_4x32bit, lm_uint_high_16x4, scale);
			vst1q_u32 (bl, lm_scaled_accum_high_4x32bit);
			bl += 4;

			lightmap += 8;
			size -= 8;
		}
#endif
	}
#endif

	while (size-- > 0)
		*bl++ += *lightmap++ * scale;
}

/*
===============
R_StoreLightmap

Converts contiguous lightmap info accumulated in 'blocklights'
from RGB32 (with 8 fractional bits) to RGBA8, saturates and
stores the result in 'dest'
===============
*/
void R_StoreLightmap (byte *dest, int width, int height, int stride)
{
	unsigned *src = blocklights;

#if defined(USE_SIMD)
	if (use_simd)
	{
#if defined(USE_SSE2)
		__m128i vzero = _mm_setzero_si128 ();

		while (height-- > 0)
		{
			int i;
			for (i = 0; i < width; i++)
			{
				__m128i v = _mm_srli_epi32 (_mm_loadu_si128 ((const __m128i *)src), 8);
				v = _mm_packs_epi32 (v, vzero);
				v = _mm_packus_epi16 (v, vzero);
				((uint32_t *)dest)[i] = _mm_cvtsi128_si32 (v) | 0xff000000;
				src += 3;
			}
			dest += stride;
		}
#elif defined(USE_NEON)
		while (height-- > 0)
		{
			int i;
			for (i = 0; i < width; i++)
			{
				uint32x4_t lm_32x4 = vld1q_u32 (src);
				uint16x4_t lm_shifted_16x4 = vshrn_n_u32 (lm_32x4, 8);
				uint16x4_t lm_shifted_16x4_masked = vset_lane_u16 (0xFF, lm_shifted_16x4, 3);
				uint16x8_t lm_shifted_16x8 = vcombine_u16 (lm_shifted_16x4_masked, vcreate_u16 (0));
				uint8x8_t  lm_shifted_saturated_8x8 = vqmovn_u16 (lm_shifted_16x8);
				uint32x2_t lm_shifted_saturated_32x2 = vreinterpret_u32_u8 (lm_shifted_saturated_8x8);
				((uint32_t *)dest)[i] = vget_lane_u32 (lm_shifted_saturated_32x2, 0);
				src += 3;
			}
			dest += stride;
		}
#endif
	}
	else
#endif
	{
		stride -= width * 4;
		while (height-- > 0)
		{
			int i;
			for (i = 0; i < width; i++)
			{
				unsigned c;
				c = *src++ >> 8;
				*dest++ = q_min (c, 255);
				c = *src++ >> 8;
				*dest++ = q_min (c, 255);
				c = *src++ >> 8;
				*dest++ = q_min (c, 255);
				*dest++ = 255;
			}
			dest += stride;
		}
	}
}

/*
===============
R_BuildLightMap -- johnfitz -- revised for lit support via lordhavoc

Combine and scale multiple lightmaps into the 8.8 format in blocklights
===============
*/
void R_BuildLightMap (msurface_t *surf, byte *dest, int stride)
{
	int		 smax, tmax;
	int		 size;
	byte	*lightmap;
	unsigned scale;
	int		 maps;

	surf->cached_dlight = (surf->dlightframe == r_framecount);

	smax = (surf->extents[0] >> 4) + 1;
	tmax = (surf->extents[1] >> 4) + 1;
	size = smax * tmax;
	lightmap = surf->samples;

	if (cl.worldmodel->lightdata)
	{
		// clear to no light
		memset (&blocklights[0], 0, size * 3 * sizeof (unsigned int)); // johnfitz -- lit support via lordhavoc

		// add all the lightmaps
		if (lightmap)
		{
			for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++)
			{
				scale = d_lightstylevalue[surf->styles[maps]];
				surf->cached_light[maps] = scale; // 8.8 fraction
				// johnfitz -- lit support via lordhavoc
				R_AccumulateLightmap (lightmap, scale, size);
				lightmap += size * 3;
				// johnfitz
			}
		}

		// add all the dynamic lights
		if (surf->dlightframe == r_framecount)
			R_AddDynamicLights (surf);
	}
	else
	{
		// set to full bright if no light data
		memset (&blocklights[0], 255, size * 3 * sizeof (unsigned int)); // johnfitz -- lit support via lordhavoc
	}

	R_StoreLightmap (dest, smax, tmax, stride);
}

/*
===============
R_UploadLightmap -- johnfitz -- uploads the modified lightmap to opengl if necessary

assumes lightmap texture is already bound
===============
*/
static void R_UploadLightmap (int lmap, gltexture_t *lightmap_tex)
{
	struct lightmap_s *lm = &lightmaps[lmap];
	qboolean		   modified = false;
	for (int i = 0; i < TASKS_MAX_WORKERS; ++i)
	{
		if (lm->modified[i])
			modified = true;
		lm->modified[i] = 0;
	}
	if (!modified)
		return;

	const int staging_size = LMBLOCK_WIDTH * lm->rectchange.h * 4;

	if (staging_size == 0) // Empty copies are not valid. This can happen for a single frame when toggling r_gpulightmapupdate from 1 to 0
		return;

	VkBuffer		staging_buffer;
	VkCommandBuffer command_buffer;
	int				staging_offset;
	unsigned char  *staging_memory = R_StagingAllocate (staging_size, 4, &command_buffer, &staging_buffer, &staging_offset);

	ZEROED_STRUCT (VkBufferImageCopy, region);
	region.bufferOffset = staging_offset;
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageSubresource.mipLevel = 0;
	region.imageExtent.width = LMBLOCK_WIDTH;
	region.imageExtent.height = lm->rectchange.h;
	region.imageExtent.depth = 1;
	region.imageOffset.y = lm->rectchange.t;

	ZEROED_STRUCT (VkImageMemoryBarrier, image_memory_barrier);
	image_memory_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	image_memory_barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	image_memory_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	image_memory_barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	image_memory_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	image_memory_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	image_memory_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	image_memory_barrier.image = lightmap_tex->image;
	image_memory_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	image_memory_barrier.subresourceRange.baseMipLevel = 0;
	image_memory_barrier.subresourceRange.levelCount = 1;
	image_memory_barrier.subresourceRange.baseArrayLayer = 0;
	image_memory_barrier.subresourceRange.layerCount = 1;

	vulkan_globals.vk_cmd_pipeline_barrier (
		command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &image_memory_barrier);

	vulkan_globals.vk_cmd_copy_buffer_to_image (command_buffer, staging_buffer, lightmap_tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

	image_memory_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	image_memory_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	image_memory_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	image_memory_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	vulkan_globals.vk_cmd_pipeline_barrier (
		command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &image_memory_barrier);

	R_StagingBeginCopy ();
	byte *data = lm->data + lm->rectchange.t * LMBLOCK_WIDTH * LIGHTMAP_BYTES;
	if (vulkan_globals.color_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32)
		for (byte *p = data; p < data + staging_size; p += 4, staging_memory += 4)
			*(unsigned *)staging_memory = p[0] | p[1] << 10 | p[2] << 20;
	else
		memcpy (staging_memory, data, staging_size);
	R_StagingEndCopy ();

	lm->rectchange.l = LMBLOCK_WIDTH;
	lm->rectchange.t = LMBLOCK_HEIGHT;
	lm->rectchange.h = 0;
	lm->rectchange.w = 0;
}

/*
=============
R_FlushUpdateLightmaps
=============
*/
#define UPDATE_LIGHTMAP_BATCH_SIZE 64
void R_FlushUpdateLightmaps (
	cb_context_t *cbx, int num_batch_lightmaps, VkImageMemoryBarrier *pre_barriers, VkImageMemoryBarrier *post_barriers, int *lightmap_indexes,
	byte lightmap_regions[UPDATE_LIGHTMAP_BATCH_SIZE][LMBLOCK_HEIGHT / LM_CULL_BLOCK_H][LMBLOCK_WIDTH / LM_CULL_BLOCK_W], int current_dlights,
	int cached_dlights)
{
	vulkan_pipeline_t *pipeline =
		(r_rtshadows.value && (bmodel_tlas != VK_NULL_HANDLE)) ? &vulkan_globals.update_lightmap_rt_pipeline : &vulkan_globals.update_lightmap_pipeline;

	vkCmdPipelineBarrier (
		cbx->cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, num_batch_lightmaps, pre_barriers);
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
	if (pipeline == &vulkan_globals.update_lightmap_rt_pipeline)
	{
		ZEROED_STRUCT (VkWriteDescriptorSetAccelerationStructureKHR, tlas_info);
		tlas_info.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
		tlas_info.accelerationStructureCount = 1;
		tlas_info.pAccelerationStructures = &bmodel_tlas;

		ZEROED_STRUCT (VkWriteDescriptorSet, tlas_write);
		tlas_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		tlas_write.pNext = &tlas_info;
		tlas_write.dstBinding = 0;
		tlas_write.descriptorCount = 1;
		tlas_write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

		vulkan_globals.vk_cmd_push_descriptor_set (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout.handle, 1, 1, &tlas_write);
	}
	uint32_t offsets[2] = {
		current_compute_buffer_index * MAX_LIGHTSTYLES * sizeof (float), current_compute_buffer_index * MAX_DLIGHTS * 2 * sizeof (lm_compute_light_t)};
	for (int j = 0; j < num_batch_lightmaps; ++j)
	{
		VkDescriptorSet sets[1] = {lightmaps[lightmap_indexes[j]].descriptor_set};
		vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout.handle, 0, 1, sets, 2, offsets);
		for (int y = 0; y < LMBLOCK_HEIGHT / LM_CULL_BLOCK_H; y++)
			for (int x = 0; x < LMBLOCK_WIDTH / LM_CULL_BLOCK_W; x++)
				if (lightmap_regions[j][y][x])
				{
					int w = 1;
					int h = 1;
					int type = lightmap_regions[j][y][x];
					while (x + w < LMBLOCK_WIDTH / LM_CULL_BLOCK_W && lightmap_regions[j][y][x + w] == type)
					{
						lightmap_regions[j][y][x + w] = false;
						w += 1;
					}
					while (y + h < LMBLOCK_HEIGHT / LM_CULL_BLOCK_H && lightmap_regions[j][y + h][x] == type)
					{
						qboolean ok = true;
						for (int i = x + 1; i < x + w; i++)
							if (lightmap_regions[j][y + h][i] != type)
							{
								ok = false;
								break;
							}
						if (!ok)
							break;
						if (x > 0 && lightmap_regions[j][y + h][x - 1] == type && x + w < LMBLOCK_WIDTH / LM_CULL_BLOCK_W &&
							lightmap_regions[j][y + h][x + w] == type)
							break; // don't split if it continues both sides, (locally) turns 2 rectangles into 3
						for (int i = x; i < x + w; i++)
							lightmap_regions[j][y + h][i] = false;
						h += 1;
					}
					uint32_t push_constants[12] = {
						current_dlights,
						LMBLOCK_WIDTH,
						x * LM_CULL_BLOCK_W / 8,
						y * LM_CULL_BLOCK_H / 8,
						type == 1,
						cached_dlights,
						current_compute_buffer_index * MAX_MODELS,
						(1 - current_compute_buffer_index) * MAX_MODELS};
					memcpy (&push_constants[8], r_refdef.vieworg, 3 * sizeof (float));
					int push_size = 11 * sizeof (uint32_t);
					if (pipeline == &vulkan_globals.update_lightmap_rt_pipeline)
					{
						uint32_t shadow_samples = 1 << ((int)r_rtshadows.value + 1);
						push_constants[11] = shadow_samples;
						push_size = 12 * sizeof (uint32_t);
					}
					R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size, push_constants);
					w = q_min (lightmaps[lightmap_indexes[j]].lightstyle_rectused[0].w / 8 - x * LM_CULL_BLOCK_W / 8, w * LM_CULL_BLOCK_W / 8);
					h = q_min (lightmaps[lightmap_indexes[j]].lightstyle_rectused[0].h / 8 - y * LM_CULL_BLOCK_H / 8, h * LM_CULL_BLOCK_H / 8);
					vkCmdDispatch (cbx->cb, w, h, 1);
				}
	}

	vkCmdPipelineBarrier (
		cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, num_batch_lightmaps, post_barriers);
}

/*
=============
R_IndirectComputeDispatch
=============
*/
static void R_IndirectComputeDispatch (cb_context_t *cbx)
{
	if (!indirect)
		return;

	R_BeginDebugUtilsLabel (cbx, "Indirect Compute");

	static qboolean prior_meshlet_dispatch;
	if (meshlet_world.active || prior_meshlet_dispatch)
	{
		VkBufferMemoryBarrier reuse[2] = {
			{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL, VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
			 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, indirect_buffer, 0, VK_WHOLE_SIZE},
			{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL, VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT,
			 VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, indirect_index_buffer, 0, VK_WHOLE_SIZE}};
		vkCmdPipelineBarrier (
			cbx->cb, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 2, reuse, 0, NULL);
	}
	prior_meshlet_dispatch = meshlet_world.active;
	R_UploadVisibility (cl.worldmodel);

	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.indirect_clear_pipeline);
	VkDescriptorSet sets[1] = {vulkan_globals.indirect_compute_desc_set};
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.indirect_clear_pipeline.layout.handle, 0, 1, sets, 0, NULL);
	R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (uint32_t), &used_indirect_draws);

	vkCmdDispatch (cbx->cb, (used_indirect_draws + 63) / 64, 1, 1);

	VkMemoryBarrier memory_barrier;
	memory_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	memory_barrier.pNext = NULL;
	memory_barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	memory_barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &memory_barrier, 0, NULL, 0, NULL);

	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.indirect_draw_pipeline);
	char push_constants[7 * 4];
	memcpy (push_constants, &cl.model_precache[1]->numsurfaces, sizeof (int));
	const uint32_t first_surface = meshlet_world.active ? (uint32_t)cl.worldmodel->nummodelsurfaces : 0;
	memcpy (push_constants + 4, &first_surface, sizeof (first_surface));
	uint32_t offset = current_compute_buffer_index * dyn_visibility_offset / 4;
	memcpy (push_constants + 8, &offset, sizeof (uint32_t));
	memcpy (push_constants + 12, r_refdef.vieworg, sizeof (vec3_t));
	const uint32_t instance_base = (uint32_t)bmodel_instances_index * MAX_MODELS;
	memcpy (push_constants + 24, &instance_base, sizeof (uint32_t));
	R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, 7 * 4, push_constants);
	const uint32_t num_workgroups = ((uint32_t)cl.worldmodel->numsurfaces - first_surface + 63) / 64;
	const uint32_t max_dispatch = vulkan_globals.device_properties.limits.maxComputeWorkGroupCount[0];
	uint32_t	   start_workgroup = 0;
	while (start_workgroup < num_workgroups)
	{
		vkCmdDispatch (cbx->cb, q_min (max_dispatch, num_workgroups - start_workgroup), 1, 1);
		start_workgroup += max_dispatch;
		if (start_workgroup >= num_workgroups)
			break;
		const uint32_t start_offset = first_surface + start_workgroup * 64;
		R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 4, sizeof (uint32_t), &start_offset);
	}

	if (meshlet_world.active && r_drawworld_cheatsafe)
	{
		// Stock submodels and static meshlets can reserve from the same command.
		// Keep both reservations and all output writes ordered if both dispatch.
		if (num_workgroups != 0)
			vkCmdPipelineBarrier (cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &memory_barrier, 0, NULL, 0, NULL);
		R_DispatchMeshlets (cbx, offset);
	}

	memory_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	memory_barrier.pNext = NULL;
	memory_barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	memory_barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
	vkCmdPipelineBarrier (
		cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &memory_barrier, 0, NULL,
		0, NULL);

	R_EndDebugUtilsLabel (cbx);
}

/*
=============
R_UpdateLightmapsAndIndirect
=============
*/
// A previously invisible atlas can retain stale dynamic-light blocks even
// after the global list has become empty. Check those blocks as well as the
// folded style mask before skipping the full per-block update.
static qboolean R_IndependentLightmapUnchanged (const struct lightmap_s *lm, uint32_t modified)
{
	while (modified)
	{
		const int bit = FindFirstBitNonZero (modified);
		modified &= modified - 1;
		if (bit < 16)
		{
			if (lm->cached_light[bit] != d_lightstylevalue[bit])
				return false;
		}
		else
		{
			// Styles 16..63 are folded onto bits 16..31.
			for (int i = bit; i < MAX_LIGHTSTYLES; i += 16)
				if (lm->cached_light[i] != d_lightstylevalue[i])
					return false;
		}
	}
	static const byte no_active_lights[sizeof (lm->active_dlights)] = {0};
	return memcmp (lm->active_dlights, no_active_lights, sizeof (lm->active_dlights)) == 0;
}

void R_UpdateLightmapsAndIndirect (void *unused)
{
	cb_context_t *cbx = &vulkan_globals.primary_cb_contexts[PCBX_UPDATE_LIGHTMAPS];
	R_BeginDebugUtilsLabel (cbx, "Update Lightmaps");

	for (int i = 0; i < MAX_LIGHTSTYLES; ++i)
	{
		float *style = lightstyles_scales_buffer_mapped + i + (current_compute_buffer_index * MAX_LIGHTSTYLES);
		*style = (float)d_lightstylevalue[i] / 256.0f;
	}

	static lm_compute_light_t cached_dlights[MAX_DLIGHTS];
	static int				  num_cached_dlights;

	memcpy (
		lights_buffer_mapped + (current_compute_buffer_index * MAX_DLIGHTS * 2) + MAX_DLIGHTS, cached_dlights,
		sizeof (lm_compute_light_t) * num_cached_dlights);

	int	  num_used_dlights = 0;
	int	  used_dlights[MAX_DLIGHTS];
	float squared_radius[MAX_DLIGHTS];
	for (int i = 0; i < MAX_DLIGHTS; ++i)
	{
		lm_compute_light_t *light = &cached_dlights[num_used_dlights];
		if (!r_dynamic.value || cl_dlights[i].die < cl.time || cl_dlights[i].radius == 0.0f || (cl_dlights[i].radius < cl_dlights[i].minlight))
			continue;
		VectorCopy (cl_dlights[i].origin, light->origin);
		light->radius = cl_dlights[i].radius;
		VectorCopy (cl_dlights[i].color, light->color);
		// rerelease dynamiclights don't use minlight, so its sign packs the KEX intensity
		light->minlight = (cl_dlights[i].kex_intensity > 0.0f) ? -cl_dlights[i].kex_intensity : cl_dlights[i].minlight;
		VectorCopy (cl_dlights[i].cone_dir, light->cone_dir);
		light->cone_cos = cl_dlights[i].cone_cos;
		squared_radius[num_used_dlights] = cl_dlights[i].radius * cl_dlights[i].radius;
		used_dlights[num_used_dlights++] = i;
	}
	memcpy (lights_buffer_mapped + (current_compute_buffer_index * MAX_DLIGHTS * 2), cached_dlights, sizeof (lm_compute_light_t) * num_used_dlights);

	// Movable brush submodels are lit in entity space: upload the current model to world transform for each submodel.
	// The GPU culls dlights against the transformed workgroup bounds, the CPU only schedules updates for the cull
	// blocks containing submodel surfaces while dlights are active. The transforms are only read while dlight
	// updates are dispatched, skip all of it when no dlights are active
	const qboolean any_dlight_updates = (num_used_dlights > 0) || (num_cached_dlights > 0);
	if (any_dlight_updates)
	{
		float *transforms = submodel_transforms_buffer_mapped + ((size_t)current_compute_buffer_index * MAX_MODELS * 12);
		for (int i = 0; i < num_worldmodel_submodels; ++i)
		{
			float *transform_rows = transforms + (i * 12);
			memset (transform_rows, 0, 12 * sizeof (float));
			transform_rows[0] = transform_rows[5] = transform_rows[10] = 1.0f;
		}
		for (int i = 0; i < cl.num_entities + cl.num_statics; ++i)
		{
			entity_t *e = (i < cl.num_entities) ? &cl.entities[i] : cl.static_entities[i - cl.num_entities];
			if (!e->model || e->model->needload || (e->model->name[0] != '*') || (e->model->surfaces != cl.worldmodel->surfaces))
				continue;
			const int submodel = atoi (e->model->name + 1);
			if ((submodel <= 0) || (submodel >= num_worldmodel_submodels))
				continue;

			vec3_t angles;
			VectorCopy (e->angles, angles);
			angles[0] = -angles[0]; // stupid quake bug
			float model_matrix[16];
			IdentityMatrix (model_matrix);
			R_RotateForEntityScale (model_matrix, e->origin, angles, R_EntityModelScale (e));

			float *transform_rows = transforms + (submodel * 12);
			for (int row = 0; row < 3; ++row)
				for (int col = 0; col < 4; ++col)
					transform_rows[(row * 4) + col] = model_matrix[(col * 4) + row];
		}
	}

	int					 num_lightmaps = 0;
	int					 num_batch_lightmaps = 0;
	VkImageMemoryBarrier pre_lm_image_barriers[UPDATE_LIGHTMAP_BATCH_SIZE];
	VkImageMemoryBarrier post_lm_image_barriers[UPDATE_LIGHTMAP_BATCH_SIZE];
	int					 lightmap_indexes[UPDATE_LIGHTMAP_BATCH_SIZE];
	byte				 lightmap_regions[UPDATE_LIGHTMAP_BATCH_SIZE][LMBLOCK_HEIGHT / LM_CULL_BLOCK_H][LMBLOCK_WIDTH / LM_CULL_BLOCK_W];

	for (int lightmap_index = 0; lightmap_index < lightmap_count; ++lightmap_index)
	{
		struct lightmap_s *lm = &lightmaps[lightmap_index];
		uint32_t		   modified = 0;
		byte			   regions[LMBLOCK_HEIGHT / LM_CULL_BLOCK_H][LMBLOCK_WIDTH / LM_CULL_BLOCK_W]; // 1: dlights update only; 2: unconditional update
		memset (regions, 0, sizeof (regions));
		for (int i = 0; i < TASKS_MAX_WORKERS; ++i)
		{
			modified |= lm->modified[i];
			lm->modified[i] = 0;
		}
		if (modified == 0)
			continue;
		if (R_MeshletsIndependent () && !any_dlight_updates && R_IndependentLightmapUnchanged (lm, modified))
			continue;

		qboolean any_needs_dlight_update = false;
		uint32_t used_lightstyles = 0;
		int		 num_blocks = 0;
		for (int y = 0; y < LMBLOCK_HEIGHT / LM_CULL_BLOCK_H; y++)
			for (int x = 0; x < LMBLOCK_WIDTH / LM_CULL_BLOCK_W; x++)
			{
				qboolean needs_update = false;
				for (int i = 0; i < num_used_dlights; i++)
				{
					float sq_dist = 0.0f;
					for (int j = 0; j < 3; j++)
					{
						float v = cl_dlights[used_dlights[i]].origin[j];
						float mins = lm->global_bounds[y][x].mins[j];
						float maxs = lm->global_bounds[y][x].maxs[j];

						if (v < mins)
							sq_dist += (mins - v) * (mins - v);
						if (v > maxs)
							sq_dist += (v - maxs) * (v - maxs);

						if (sq_dist > squared_radius[i])
							break;
					}

					if (sq_dist <= squared_radius[i])
					{
						lm->active_dlights[y][x] = true;
						needs_update = true;
					}
				}
				if (any_dlight_updates && lm->block_has_submodels[y][x])
					needs_update = true;
				if (!needs_update && lm->active_dlights[y][x])
				{
					lm->active_dlights[y][x] = false;
					needs_update = true;
				}
				if (needs_update)
				{
					any_needs_dlight_update = true;
					if (lm->cached_framecount == r_framecount - 1)
						regions[y][x] = 1;
					else
						regions[y][x] = 2;
					num_blocks += 1;
				}
				if (regions[y][x] != 2)
					for (int i = 0; i < lm->num_used_lightstyles[y][x]; i++)
					{
						int l = lm->used_lightstyles[y][x][i];
						if (lm->cached_light[l] != d_lightstylevalue[l])
						{
							if (regions[y][x] == 0)
								num_blocks += 1;
							regions[y][x] = 2;
							if (!any_needs_dlight_update)
								used_lightstyles |= 1 << (l < 16 ? l : l % 16 + 16);
							else
								break;
						}
					}
			}
		if (!any_needs_dlight_update && !(used_lightstyles & modified))
			continue;
		else
		{
			for (int i = 0; i < MAX_LIGHTSTYLES; i++)
				lm->cached_light[i] = d_lightstylevalue[i];
			lm->cached_framecount = r_framecount;
			num_lightmaps += num_blocks;
		}

		int batch_index = num_batch_lightmaps++;
		lightmap_indexes[batch_index] = lightmap_index;
		memcpy (lightmap_regions[batch_index], regions, sizeof (regions));

		VkImageMemoryBarrier *pre_barrier = &pre_lm_image_barriers[batch_index];
		pre_barrier->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		pre_barrier->pNext = NULL;
		pre_barrier->srcAccessMask = 0;
		pre_barrier->dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		pre_barrier->oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		pre_barrier->newLayout = VK_IMAGE_LAYOUT_GENERAL;
		pre_barrier->srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		pre_barrier->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		pre_barrier->image = lm->texture->image;
		pre_barrier->subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		pre_barrier->subresourceRange.baseMipLevel = 0;
		pre_barrier->subresourceRange.levelCount = 1;
		pre_barrier->subresourceRange.baseArrayLayer = 0;
		pre_barrier->subresourceRange.layerCount = 1;

		VkImageMemoryBarrier *post_barrier = &post_lm_image_barriers[batch_index];
		post_barrier->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		post_barrier->pNext = NULL;
		post_barrier->srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		post_barrier->dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		post_barrier->oldLayout = VK_IMAGE_LAYOUT_GENERAL;
		post_barrier->newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		post_barrier->srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		post_barrier->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		post_barrier->image = lm->texture->image;
		post_barrier->subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		post_barrier->subresourceRange.baseMipLevel = 0;
		post_barrier->subresourceRange.levelCount = 1;
		post_barrier->subresourceRange.baseArrayLayer = 0;
		post_barrier->subresourceRange.layerCount = 1;

		if (num_batch_lightmaps == UPDATE_LIGHTMAP_BATCH_SIZE)
		{
			R_FlushUpdateLightmaps (
				cbx, num_batch_lightmaps, pre_lm_image_barriers, post_lm_image_barriers, lightmap_indexes, lightmap_regions, num_used_dlights,
				num_cached_dlights);
			num_batch_lightmaps = 0;
		}
	}

	if (num_batch_lightmaps > 0)
		R_FlushUpdateLightmaps (
			cbx, num_batch_lightmaps, pre_lm_image_barriers, post_lm_image_barriers, lightmap_indexes, lightmap_regions, num_used_dlights, num_cached_dlights);

	num_cached_dlights = num_used_dlights;

	Atomic_AddUInt32 (&rs_dynamiclightmaps, num_lightmaps);

	R_EndDebugUtilsLabel (cbx);

	R_IndirectComputeDispatch (cbx);

	current_compute_buffer_index = (current_compute_buffer_index + 1) % 2;
}

void R_UploadLightmaps (void)
{
	int lmap;
	int num_uploads = 0;

	for (lmap = 0; lmap < lightmap_count; lmap++)
	{
		qboolean modified = false;
		for (int i = 0; i < TASKS_MAX_WORKERS; ++i)
			modified = modified || lightmaps[lmap].modified[i];
		if (!modified)
			continue;

		++num_uploads;
		R_UploadLightmap (lmap, lightmaps[lmap].texture);
	}

	Atomic_AddUInt32 (&rs_dynamiclightmaps, num_uploads);
}
