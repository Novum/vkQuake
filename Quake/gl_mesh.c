/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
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
// gl_mesh.c: triangle model functions

#include "quakedef.h"
#include "cl_anim.h"
#include "gl_heap.h"
#include "radiance_alias.h"
#include "radiance_scene_alias.h"
#include "mdx.h"

/*
=================================================================

ALIAS MODEL DISPLAY LIST GENERATION

=================================================================
*/

// Heap
#define MESH_HEAP_SIZE_MB	16
#define MESH_HEAP_PAGE_SIZE 4096
#define MESH_HEAP_NAME		"Mesh heap"

extern cvar_t r_lerpmodels;
extern cvar_t r_rtshadows;

static glheap_t	 *mesh_buffer_heap;
static SDL_Mutex *mesh_mutex;

typedef struct
{
	VkBuffer				  buffer;
	VkDescriptorSet			  descriptor_set;
	glheapallocation_t		 *allocation;
	VkDescriptorSet			  desc_set;
	vulkan_desc_set_layout_t *desc_set_layout;
} buffer_garbage_t;

typedef struct
{
	VkAccelerationStructureKHR blas;
	VkBuffer				   buffer;
	glheapallocation_t		  *allocation;
} blas_garbage_t;

static int				 current_garbage_index;
static int				 num_garbage_buffers[2];
static buffer_garbage_t *buffer_garbage[2];
static int				 num_garbage_blas[2];
static blas_garbage_t	*blas_garbage[2];

/*
================
AddBufferGarbage
================
*/
static void AddBufferGarbage (
	VkBuffer buffer, VkDescriptorSet descriptor_set, glheapallocation_t *allocation, const VkDescriptorSet desc_set, vulkan_desc_set_layout_t *desc_set_layout)
{
	SDL_LockMutex (mesh_mutex);

	int *num_garbage = &num_garbage_buffers[current_garbage_index];
	int	 old_num_garbage = *num_garbage;
	*num_garbage += 1;
	if (buffer_garbage[current_garbage_index] == NULL)
		buffer_garbage[current_garbage_index] = Mem_Alloc (sizeof (buffer_garbage_t) * (*num_garbage));
	else
		buffer_garbage[current_garbage_index] = Mem_Realloc (buffer_garbage[current_garbage_index], sizeof (buffer_garbage_t) * (*num_garbage));
	buffer_garbage_t *garbage = &buffer_garbage[current_garbage_index][old_num_garbage];
	garbage->buffer = buffer;
	garbage->descriptor_set = descriptor_set;
	garbage->allocation = allocation;
	garbage->desc_set = desc_set;
	garbage->desc_set_layout = desc_set_layout;
	SDL_UnlockMutex (mesh_mutex);
}

/*
================
AddBLASGarbage
================
*/
static void AddBLASGarbage (VkAccelerationStructureKHR blas, VkBuffer buffer, glheapallocation_t *allocation)
{
	SDL_LockMutex (mesh_mutex);

	int *num_garbage = &num_garbage_blas[current_garbage_index];
	int	 old_num_garbage = *num_garbage;
	*num_garbage += 1;
	if (blas_garbage[current_garbage_index] == NULL)
		blas_garbage[current_garbage_index] = Mem_Alloc (sizeof (blas_garbage_t) * (*num_garbage));
	else
		blas_garbage[current_garbage_index] = Mem_Realloc (blas_garbage[current_garbage_index], sizeof (blas_garbage_t) * (*num_garbage));
	blas_garbage_t *g = &blas_garbage[current_garbage_index][old_num_garbage];
	g->blas = blas;
	g->buffer = buffer;
	g->allocation = allocation;
	SDL_UnlockMutex (mesh_mutex);
}

/*
================
R_InitMeshHeap
================
*/
void R_InitMeshHeap (void)
{
	mesh_mutex = SDL_CreateMutex ();

	// Allocate index buffer & upload to GPU
	ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
	buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buffer_create_info.size = 16;
	buffer_create_info.usage =
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (vulkan_globals.ray_query)
		buffer_create_info.usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR;
	VkBuffer dummy_buffer;
	VkResult err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &dummy_buffer);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateBuffer failed with code %i", (int)err);

	VkMemoryRequirements memory_requirements;
	vkGetBufferMemoryRequirements (vulkan_globals.device, dummy_buffer, &memory_requirements);

	const uint32_t memory_type_index = GL_MemoryTypeFromProperties (memory_requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
	VkDeviceSize   heap_size = MESH_HEAP_SIZE_MB * (VkDeviceSize)1024 * (VkDeviceSize)1024;
	mesh_buffer_heap = GL_HeapCreate (heap_size, MESH_HEAP_PAGE_SIZE, memory_type_index, VULKAN_MEMORY_TYPE_DEVICE, vulkan_globals.ray_query, MESH_HEAP_NAME);

	vkDestroyBuffer (vulkan_globals.device, dummy_buffer, NULL);
}

/*
================
R_GetMeshHeapStats
================
*/
glheapstats_t R_GetMeshHeapStats (void)
{
	SDL_LockMutex (mesh_mutex);
	glheapstats_t stats = *GL_HeapGetStats (mesh_buffer_heap);
	SDL_UnlockMutex (mesh_mutex);
	return stats;
}

/*
================
R_CollectMeshBufferGarbage
================
*/
void R_CollectMeshBufferGarbage (void)
{
	SDL_LockMutex (mesh_mutex);

	current_garbage_index = (current_garbage_index + 1) % 2;

	if (num_garbage_buffers[current_garbage_index] > 0)
	{
		for (int i = 0; i < num_garbage_buffers[current_garbage_index]; ++i)
		{
			buffer_garbage_t *garbage = &buffer_garbage[current_garbage_index][i];
			vkDestroyBuffer (vulkan_globals.device, garbage->buffer, NULL);
			GL_HeapFree (mesh_buffer_heap, garbage->allocation, &num_vulkan_mesh_allocations);
			if (garbage->desc_set != VK_NULL_HANDLE)
				R_FreeDescriptorSet (garbage->desc_set, garbage->desc_set_layout);
		}
		Mem_Free (buffer_garbage[current_garbage_index]);
		buffer_garbage[current_garbage_index] = NULL;
		num_garbage_buffers[current_garbage_index] = 0;
	}

	if (num_garbage_blas[current_garbage_index] > 0)
	{
		for (int i = 0; i < num_garbage_blas[current_garbage_index]; ++i)
		{
			blas_garbage_t *blas_g = &blas_garbage[current_garbage_index][i];
			vulkan_globals.vk_destroy_acceleration_structure (vulkan_globals.device, blas_g->blas, NULL);
			vkDestroyBuffer (vulkan_globals.device, blas_g->buffer, NULL);
			GL_HeapFree (mesh_buffer_heap, blas_g->allocation, &num_vulkan_mesh_allocations);
		}
		Mem_Free (blas_garbage[current_garbage_index]);
		blas_garbage[current_garbage_index] = NULL;
		num_garbage_blas[current_garbage_index] = 0;
	}
	SDL_UnlockMutex (mesh_mutex);
}

/*
================
GL_MakeAliasModelDisplayLists
Original code by MH from RMQEngine
================
*/
static uint32_t AliasMeshHash (const void *const p)
{
	aliasmesh_t *mesh = (aliasmesh_t *)p;
	uint32_t	 vertindex = mesh->vertindex;
	return HashCombine (HashInt32 (&vertindex), HashCombine (HashFloat (&mesh->st[0]), HashFloat (&mesh->st[1])));
}

void GL_MakeAliasModelDisplayLists (qmodel_t *m, aliashdr_t *paliashdr)
{
	assert (paliashdr->poseverttype == PV_QUAKE1);

	Con_DPrintf2 ("meshing %s...\n", m->name);

	// first, copy the verts onto the hunk
	TEMP_ALLOC_ZEROED (trivertx_t, verts, paliashdr->numposes * paliashdr->numverts);

	for (int i = 0; i < paliashdr->numposes; i++)
		for (int j = 0; j < paliashdr->numverts; j++)
			verts[i * paliashdr->numverts + j] = poseverts[i][j];

	// there can never be more than this number of verts
	const int maxverts_vbo = paliashdr->numtris * 3;
	TEMP_ALLOC_ZEROED (aliasmesh_t, desc, maxverts_vbo);
	// there will always be this number of indexes
	TEMP_ALLOC_ZEROED (unsigned short, indexes, maxverts_vbo);

	hash_map_t *vertex_to_index_map = HashMap_Create (aliasmesh_t, unsigned short, &AliasMeshHash, NULL);
	HashMap_Reserve (vertex_to_index_map, maxverts_vbo);

	ZEROED_STRUCT (aliasmesh_t, mesh);
	for (int i = 0; i < paliashdr->numtris; i++)
	{
		for (int j = 0; j < 3; j++)
		{
			// index into hdr->vertexes
			unsigned short vertindex = triangles[i].vertindex[j];

			// basic s/t coords
			int s = stverts[vertindex].s;
			int t = stverts[vertindex].t;

			// check for back side and adjust texcoord s
			if (!triangles[i].facesfront && stverts[vertindex].onseam)
				s += paliashdr->skinwidth / 2;

			mesh.st[0] = s;
			mesh.st[1] = t;
			mesh.vertindex = vertindex;

			// Check if this vert already exists
			unsigned short	index;
			unsigned short *found_index;
			if ((found_index = HashMap_Lookup (unsigned short, vertex_to_index_map, &mesh)))
				index = *found_index;
			else
			{
				// doesn't exist; emit a new vert and index
				index = paliashdr->numverts_vbo;
				HashMap_Insert (vertex_to_index_map, &mesh, &index);
				desc[paliashdr->numverts_vbo].vertindex = vertindex;
				desc[paliashdr->numverts_vbo].st[0] = s;
				desc[paliashdr->numverts_vbo++].st[1] = t;
			}

			indexes[paliashdr->numindexes++] = index;
		}
	}

	HashMap_Destroy (vertex_to_index_map);

	// upload immediately
	paliashdr->poseverttype = PV_QUAKE1;
	GLMesh_UploadBuffers (m, paliashdr, indexes, (byte *)verts, desc, NULL, NULL, 0);

	TEMP_FREE (indexes);
	TEMP_FREE (desc);
	TEMP_FREE (verts);
}

#define NUMVERTEXNORMALS 162
extern float r_avertexnormals[NUMVERTEXNORMALS][3];

/*
================
GLMesh_DeleteMeshBuffers
================
*/
void GLMesh_DeleteMeshBuffers (aliashdr_t *mainhdr)
{
	// Delete all surfaces:
	for (aliashdr_t *hdr = mainhdr; hdr != NULL; hdr = hdr->nextsurface)
	{
		RCScene_DetachAliasHeader (hdr);
		/* The skeleton goes with the buffers: both are remade when the model is
		 * loaded again, and a server with no screen has only this to free. A
		 * model's surfaces share one, which is the first's. */
		if (hdr == mainhdr)
		{
			SAFE_FREE (hdr->skeleton);
			MDX_Free (hdr->mdx); /* so is an .mdx's own data */
			hdr->mdx = NULL;
		}
		else
			hdr->skeleton = NULL;
		SAFE_FREE (hdr->mdx_vertexes);
		if (hdr->vertex_buffer == VK_NULL_HANDLE)
			continue; /* Other MD3/MD5 surfaces may still own resources. */

		if (in_update_screen)
		{
			AddBufferGarbage (hdr->vertex_buffer, VK_NULL_HANDLE, hdr->vertex_allocation, VK_NULL_HANDLE, NULL);
			AddBufferGarbage (hdr->index_buffer, VK_NULL_HANDLE, hdr->index_allocation, VK_NULL_HANDLE, NULL);
			if (hdr->skeleton_index_buffer != VK_NULL_HANDLE)
				AddBufferGarbage (hdr->skeleton_index_buffer, VK_NULL_HANDLE, hdr->skeleton_index_allocation, VK_NULL_HANDLE, NULL);
			if (hdr->joints_buffer != VK_NULL_HANDLE)
				AddBufferGarbage (hdr->joints_buffer, VK_NULL_HANDLE, hdr->joints_allocation, hdr->joints_set, &vulkan_globals.joints_buffer_set_layout);
		}
		else
		{
			GL_WaitForDeviceIdle ();
			SDL_LockMutex (mesh_mutex);

			vkDestroyBuffer (vulkan_globals.device, hdr->vertex_buffer, NULL);
			GL_HeapFree (mesh_buffer_heap, hdr->vertex_allocation, &num_vulkan_mesh_allocations);

			vkDestroyBuffer (vulkan_globals.device, hdr->index_buffer, NULL);
			GL_HeapFree (mesh_buffer_heap, hdr->index_allocation, &num_vulkan_mesh_allocations);

			if (hdr->skeleton_index_buffer != VK_NULL_HANDLE)
			{
				vkDestroyBuffer (vulkan_globals.device, hdr->skeleton_index_buffer, NULL);
				GL_HeapFree (mesh_buffer_heap, hdr->skeleton_index_allocation, &num_vulkan_mesh_allocations);
			}

			if (hdr->joints_buffer != VK_NULL_HANDLE)
			{
				vkDestroyBuffer (vulkan_globals.device, hdr->joints_buffer, NULL);
				GL_HeapFree (mesh_buffer_heap, hdr->joints_allocation, &num_vulkan_mesh_allocations);
				R_FreeDescriptorSet (hdr->joints_set, &vulkan_globals.joints_buffer_set_layout);
			}
			SDL_UnlockMutex (mesh_mutex);
		}

		hdr->vertex_buffer = VK_NULL_HANDLE;
		hdr->vertex_allocation = NULL;
		hdr->index_buffer = VK_NULL_HANDLE;
		hdr->index_allocation = NULL;
		hdr->skeleton_index_buffer = VK_NULL_HANDLE;
		hdr->skeleton_index_allocation = NULL;
		hdr->joints_buffer = VK_NULL_HANDLE;
		hdr->joints_allocation = NULL;
		hdr->joints_set = VK_NULL_HANDLE;
		for (int i = 0; i < MAX_SKINS; ++i)
			SAFE_FREE (hdr->texels[i]);
	}
}

/*
================
GLMesh_RetainMD5

The MD5 surface's shape kept on the CPU (hdr->radiance_mesh). A server with no
screen keeps only a one-frame surface's (static_only): a compiled static
model's collision is made again from it when the model is read again
(model_reload.c).
================
*/
static void GLMesh_RetainMD5 (qmodel_t *mod, aliashdr_t *hdr, unsigned short *indexes, byte *vertexes, jointpose_t *joints, qboolean static_only)
{
	RCAlias_Destroy (hdr->radiance_mesh);
	hdr->radiance_mesh = NULL;
	/* One skeletal frame is immutable, but its skinned position need not
	 * equal the bind-pose xyz. Match the packed renderer weights and the
	 * absolute frame-zero joints while their upload data is available. */
	if (hdr->numframes == 1 && hdr->numposes == 1 && hdr->numjoints > 0 && joints)
	{
		const bool eight_weights = hdr->poseverttype == PV_MD5_8;
		hdr->radiance_mesh = RCAlias_CreateSkinnedStatic ((uint32_t)hdr->numverts_vbo,
			(uint32_t)hdr->numindexes, vertexes, eight_weights ? sizeof (md5vert8_t) : sizeof (md5vert_t),
			eight_weights ? NUM_JOINT_INFLUENCES_8_WEIGHT : NUM_JOINT_INFLUENCES_4_WEIGHT,
			(uint32_t)hdr->numjoints, joints[0].mat, indexes);
		if (!hdr->radiance_mesh)
			Con_DPrintf ("Radiance: could not retain static MD5 geometry for %s\n", mod->name);
	}
	/* One that moves is kept as it is before any pose, and skinned to the
	 * pose it is in when the scene is made: a monster casts a shadow. */
	else if (hdr->numjoints > 0 && !static_only)
	{
		const bool eight_weights = hdr->poseverttype == PV_MD5_8;
		hdr->radiance_mesh = RCAlias_CreateSkinned ((uint32_t)hdr->numverts_vbo, (uint32_t)hdr->numindexes, vertexes,
			eight_weights ? sizeof (md5vert8_t) : sizeof (md5vert_t), eight_weights ? NUM_JOINT_INFLUENCES_8_WEIGHT : NUM_JOINT_INFLUENCES_4_WEIGHT,
			(uint32_t)hdr->numjoints, indexes);
		if (!hdr->radiance_mesh)
			Con_DPrintf ("Radiance: could not retain MD5 geometry for %s\n", mod->name);
	}
}

/*
================
GLMesh_UploadBuffers : Upload data for a single aliashdr_t *hdr (not it's nextsurfaces)
================
*/
void GLMesh_UploadBuffers (
	qmodel_t *mod, aliashdr_t *hdr, unsigned short *indexes, byte *vertexes, aliasmesh_t *desc, jointpose_t *joints, unsigned short *skeleton_indexes,
	int num_skeleton_indexes)
{
	int		 numindexes = 0;
	int		 numverts = 0;
	VkResult err;
	if (!hdr)
		return;

	// count how much space we're going to need.
	int totalvbosize = 0;

	switch (hdr->poseverttype)
	{
	case PV_QUAKE1:
	{
		numverts = hdr->numverts_vbo;
		totalvbosize += (numverts * hdr->numposes * (int)sizeof (meshxyz_t)); // ericw -- what RMQEngine called nummeshframes is called numposes in QuakeSpasm
		numindexes = hdr->numindexes;
	}
	break;
	case PV_QUAKE3:
	{
		numverts = hdr->numverts_vbo;
		totalvbosize += (numverts * hdr->numframes * (int)sizeof (meshxyz_t)); // ericw -- what RMQEngine called nummeshframes is called numposes in QuakeSpasm
		numindexes = hdr->numindexes;
	}
	break;
	case PV_MD5:
	{
		assert (hdr->numposes == 1);
		totalvbosize += hdr->numverts_vbo * (int)sizeof (md5vert_t);
		numverts = hdr->numverts_vbo;
		numindexes = hdr->numindexes;
	}
	break;
	case PV_MD5_8:
	{
		assert (hdr->numposes == 1);
		totalvbosize += hdr->numverts_vbo * (int)sizeof (md5vert8_t);
		numverts = hdr->numverts_vbo;
		numindexes = hdr->numindexes;
	}
	break;
	default:
		assert (false);
	}

	// MD5: the frames' poses and one block with the inverse bind pose (Mod_LoadMD5MeshModel)
	const size_t totaljointssize = (hdr->numframes + 1) * hdr->numjoints * sizeof (jointpose_t);

	if (hdr->poseverttype == PV_QUAKE1 || hdr->poseverttype == PV_QUAKE3)
	{
		// reserve room from ST data starting at vbostofs.
		hdr->vbostofs = totalvbosize;
		totalvbosize += (numverts * sizeof (meshst_t));
	}

	if (isDedicated)
	{
		if ((hdr->poseverttype == PV_MD5 || hdr->poseverttype == PV_MD5_8) && numindexes)
			GLMesh_RetainMD5 (mod, hdr, indexes, vertexes, joints, true);
		return;
	}
	if (!numindexes)
		return;
	if (!totalvbosize)
		return;
	hdr->num_skeleton_indexes = num_skeleton_indexes;

	{
		const size_t totalindexsize = numindexes * sizeof (unsigned short);

		// Allocate index buffer & upload to GPU
		ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
		buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		buffer_create_info.size = totalindexsize;
		buffer_create_info.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		if (vulkan_globals.ray_query)
			buffer_create_info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
		err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &hdr->index_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateBuffer failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)hdr->index_buffer, VK_OBJECT_TYPE_BUFFER, mod->name);

		VkMemoryRequirements memory_requirements;
		vkGetBufferMemoryRequirements (vulkan_globals.device, hdr->index_buffer, &memory_requirements);

		SDL_LockMutex (mesh_mutex);
		hdr->index_allocation = GL_HeapAllocate (mesh_buffer_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_mesh_allocations);
		SDL_UnlockMutex (mesh_mutex);
		err = vkBindBufferMemory (
			vulkan_globals.device, hdr->index_buffer, GL_HeapGetAllocationMemory (hdr->index_allocation), GL_HeapGetAllocationOffset (hdr->index_allocation));
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);

		R_StagingUploadBuffer (hdr->index_buffer, totalindexsize, (byte *)indexes);

		// Get device address for ray tracing
		if (vulkan_globals.ray_query)
		{
			ZEROED_STRUCT (VkBufferDeviceAddressInfoKHR, address_info);
			address_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO_KHR;
			address_info.buffer = hdr->index_buffer;
			hdr->index_buffer_address = vulkan_globals.vk_get_buffer_device_address (vulkan_globals.device, &address_info);
		}
	}

	if (skeleton_indexes && num_skeleton_indexes > 0)
	{
		const size_t totalindexsize = (size_t)num_skeleton_indexes * sizeof (*skeleton_indexes);

		ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
		buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		buffer_create_info.size = totalindexsize;
		buffer_create_info.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &hdr->skeleton_index_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateBuffer failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)hdr->skeleton_index_buffer, VK_OBJECT_TYPE_BUFFER, mod->name);

		VkMemoryRequirements memory_requirements;
		vkGetBufferMemoryRequirements (vulkan_globals.device, hdr->skeleton_index_buffer, &memory_requirements);

		SDL_LockMutex (mesh_mutex);
		hdr->skeleton_index_allocation =
			GL_HeapAllocate (mesh_buffer_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_mesh_allocations);
		SDL_UnlockMutex (mesh_mutex);
		err = vkBindBufferMemory (
			vulkan_globals.device, hdr->skeleton_index_buffer, GL_HeapGetAllocationMemory (hdr->skeleton_index_allocation),
			GL_HeapGetAllocationOffset (hdr->skeleton_index_allocation));
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);

		R_StagingUploadBuffer (hdr->skeleton_index_buffer, totalindexsize, (byte *)skeleton_indexes);
	}

	// create the vertex buffer (empty)
	TEMP_ALLOC (byte, vbodata, totalvbosize);

	// fill in the vertices of the buffer
	size_t vertofs = 0;

	switch (hdr->poseverttype)
	{
	case PV_QUAKE1:
		for (int f = 0; f < hdr->numposes; f++) // ericw -- what RMQEngine called nummeshframes is called numposes in QuakeSpasm
		{
			meshxyz_t		 *xyz = (meshxyz_t *)vbodata + vertofs;
			const trivertx_t *tv = (trivertx_t *)vertexes + (hdr->numverts * f);
			vertofs += hdr->numverts_vbo;

			for (int v = 0; v < hdr->numverts_vbo; v++)
			{
				trivertx_t trivert = tv[desc[v].vertindex];
				// MDL is [0-255] => remapped on unsigned 16bit [0; 65535] seen as [0,1] coords in the vertex shader
				// to be compatible with the MD3 range
				xyz[v].xyz[0] = (int)trivert.v[0] * 257;
				xyz[v].xyz[1] = (int)trivert.v[1] * 257;
				xyz[v].xyz[2] = (int)trivert.v[2] * 257;
				xyz[v].xyz[3] = 1; // need w 1 for 4 byte vertex compression

				// map the normal coordinates in [-1..1] to [-127..127] and store in an unsigned char.
				// this introduces some error (less than 0.004), but the normals were very coarse
				// to begin with
				xyz[v].normal[0] = 127 * r_avertexnormals[trivert.lightnormalindex][0];
				xyz[v].normal[1] = 127 * r_avertexnormals[trivert.lightnormalindex][1];
				xyz[v].normal[2] = 127 * r_avertexnormals[trivert.lightnormalindex][2];
				xyz[v].normal[3] = 0; // unused; for 4-byte alignment
			}
		}
		break;
	case PV_QUAKE3:
		for (int f = 0; f < hdr->numframes; f++) // ericw -- what RMQEngine called nummeshframes is called numposes in QuakeSpasm
		{
			meshxyz_t			 *xyz = (meshxyz_t *)vbodata + vertofs;
			const md3XyzNormal_t *tv = (md3XyzNormal_t *)vertexes + (hdr->numverts * f);
			vertofs += hdr->numverts_vbo;

			float lat, lng;

			for (int v = 0; v < hdr->numverts_vbo; v++, tv++)
			{
				// MD3 is SIGNED 16bit => remapped on unsigned 16bit seen as [0,1] coords in the vertex shader
				xyz[v].xyz[0] = (int)tv->xyz[0] + 32768;
				xyz[v].xyz[1] = (int)tv->xyz[1] + 32768;
				xyz[v].xyz[2] = (int)tv->xyz[2] + 32768;
				xyz[v].xyz[3] = 1; // need w 1 for 4 byte vertex compression

				// map the normal coordinates in [-1..1] to [-127..127] and store in an unsigned char.
				// this introduces some error (less than 0.004), but the normals were very coarse
				// to begin with
				lat = (float)tv->latlong[0] * (2 * M_PI) * (1.0 / 255.0);
				lng = (float)tv->latlong[1] * (2 * M_PI) * (1.0 / 255.0);
				xyz[v].normal[0] = 127 * cos (lng) * sin (lat);
				xyz[v].normal[1] = 127 * sin (lng) * sin (lat);
				xyz[v].normal[2] = 127 * cos (lat);
				xyz[v].normal[3] = 0; // unused; for 4-byte alignment
			}
		}
		break;
	case PV_MD5:
	case PV_MD5_8:
		memcpy (vbodata, vertexes, totalvbosize);
		// vertexes is already the concat of the hdr surface vertices, triangles, ST, and normals
		// already baked in.
		break;
	default:
		assert (false);
	}

	// fill in the ST coords at the end of the buffer for MDL and MD3:
	if (hdr->poseverttype == PV_QUAKE1)
	{
		assert (hdr->nextsurface == NULL);

		meshst_t *st = (meshst_t *)(vbodata + hdr->vbostofs);
		for (int f = 0; f < hdr->numverts_vbo; f++)
		{
			st[f].st[0] = ((float)desc[f].st[0] + 0.5f) / (float)hdr->skinwidth;
			st[f].st[1] = ((float)desc[f].st[1] + 0.5f) / (float)hdr->skinheight;
		}
	}
	else if (hdr->poseverttype == PV_QUAKE3)
	{
		meshst_t *st = (meshst_t *)(vbodata + hdr->vbostofs);
		for (int f = 0; f < hdr->numverts_vbo; f++)
		{
			// md3 has floating-point skin coords. use the values directly.
			st[f].st[0] = desc[f].st[0];
			st[f].st[1] = desc[f].st[1];
		}
	}

	/* Preserve the exact decoded pose and UV stream for optional radiance
	 * occluders. Failure leaves ordinary rendering usable. */
	if (hdr->poseverttype == PV_QUAKE1 || hdr->poseverttype == PV_QUAKE3)
	{
		const uint32_t poses = hdr->poseverttype == PV_QUAKE1 ? (uint32_t)hdr->numposes : (uint32_t)hdr->numframes;
		RCAlias_Destroy (hdr->radiance_mesh);
		hdr->radiance_mesh = RCAlias_Create (hdr->poseverttype == PV_QUAKE1 ? RC_ALIAS_MDL : RC_ALIAS_MD3,
			(uint32_t)hdr->numverts_vbo, poses, (uint32_t)hdr->numindexes, vbodata, sizeof (meshxyz_t),
			vbodata + hdr->vbostofs, sizeof (meshst_t), indexes, hdr->scale, hdr->scale_origin);
		if (!hdr->radiance_mesh)
			Con_DPrintf ("Radiance: could not retain alias geometry for %s\n", mod->name);
	}
	else if (hdr->poseverttype == PV_MD5 || hdr->poseverttype == PV_MD5_8)
		GLMesh_RetainMD5 (mod, hdr, indexes, vertexes, joints, false);

	// Allocate vertex buffer & upload to GPU
	{
		ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
		buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		buffer_create_info.size = totalvbosize;
		buffer_create_info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		if (vulkan_globals.ray_query)
			buffer_create_info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &hdr->vertex_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateBuffer failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)hdr->vertex_buffer, VK_OBJECT_TYPE_BUFFER, mod->name);

		VkMemoryRequirements memory_requirements;
		vkGetBufferMemoryRequirements (vulkan_globals.device, hdr->vertex_buffer, &memory_requirements);

		SDL_LockMutex (mesh_mutex);
		hdr->vertex_allocation = GL_HeapAllocate (mesh_buffer_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_mesh_allocations);
		SDL_UnlockMutex (mesh_mutex);
		err = vkBindBufferMemory (
			vulkan_globals.device, hdr->vertex_buffer, GL_HeapGetAllocationMemory (hdr->vertex_allocation),
			GL_HeapGetAllocationOffset (hdr->vertex_allocation));
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);

		R_StagingUploadBuffer (hdr->vertex_buffer, totalvbosize, vbodata);

		// Get device address for ray tracing
		if (vulkan_globals.ray_query)
		{
			ZEROED_STRUCT (VkBufferDeviceAddressInfoKHR, address_info);
			address_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO_KHR;
			address_info.buffer = hdr->vertex_buffer;
			hdr->vertex_buffer_address = vulkan_globals.vk_get_buffer_device_address (vulkan_globals.device, &address_info);
		}
	}

	// Allocate joints buffer & upload to GPU
	if (joints)
	{
		ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
		buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		buffer_create_info.size = totaljointssize;
		buffer_create_info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		if (vulkan_globals.ray_query)
			buffer_create_info.usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
		err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &hdr->joints_buffer);
		if (err != VK_SUCCESS)
			Sys_Error ("vkCreateBuffer failed with code %i", (int)err);

		GL_SetObjectName ((uint64_t)hdr->joints_buffer, VK_OBJECT_TYPE_BUFFER, mod->name);

		VkMemoryRequirements memory_requirements;
		vkGetBufferMemoryRequirements (vulkan_globals.device, hdr->joints_buffer, &memory_requirements);

		SDL_LockMutex (mesh_mutex);
		hdr->joints_allocation = GL_HeapAllocate (mesh_buffer_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_mesh_allocations);
		SDL_UnlockMutex (mesh_mutex);
		err = vkBindBufferMemory (
			vulkan_globals.device, hdr->joints_buffer, GL_HeapGetAllocationMemory (hdr->joints_allocation),
			GL_HeapGetAllocationOffset (hdr->joints_allocation));
		if (err != VK_SUCCESS)
			Sys_Error ("vkBindBufferMemory failed with code %i", (int)err);

		R_StagingUploadBuffer (hdr->joints_buffer, totaljointssize, (byte *)joints);

		// Get device address for ray tracing
		if (vulkan_globals.ray_query)
		{
			ZEROED_STRUCT (VkBufferDeviceAddressInfoKHR, address_info);
			address_info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO_KHR;
			address_info.buffer = hdr->joints_buffer;
			hdr->joints_buffer_address = vulkan_globals.vk_get_buffer_device_address (vulkan_globals.device, &address_info);
		}

		hdr->joints_set = R_AllocateDescriptorSet (&vulkan_globals.joints_buffer_set_layout);

		ZEROED_STRUCT (VkDescriptorBufferInfo, buffer_info);
		buffer_info.buffer = hdr->joints_buffer;
		buffer_info.offset = 0;
		buffer_info.range = VK_WHOLE_SIZE;

		ZEROED_STRUCT (VkWriteDescriptorSet, joints_set_write);
		joints_set_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		joints_set_write.dstSet = hdr->joints_set;
		joints_set_write.dstBinding = 0;
		joints_set_write.dstArrayElement = 0;
		joints_set_write.descriptorCount = 1;
		joints_set_write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		joints_set_write.pBufferInfo = &buffer_info;

		vkUpdateDescriptorSets (vulkan_globals.device, 1, &joints_set_write, 0, NULL);
	}

	TEMP_FREE (vbodata);
}

/*
================
GLMesh_DeleteAllMeshBuffers

Delete VBOs for all loaded alias models
================
*/
void GLMesh_DeleteAllMeshBuffers (void)
{
	qmodel_t *m;

	for (int j = 1; j < MAX_MODELS; j++)
	{
		if (!(m = cl.model_precache[j]))
			break;
		if (m->type != mod_alias)
			continue;

		for (int i = 0; i < PV_SIZE; ++i)
		{
			GLMesh_DeleteMeshBuffers ((aliashdr_t *)m->extradata[i]);
		}
	}
}

/*
================
R_AllocateEntityBLAS

Allocate acceleration structure for an animated entity model.
Handles MDL (PV_QUAKE1), MD3 (PV_QUAKE3), and MD5 (PV_MD5) models.
================
*/
void R_AllocateEntityBLAS (entity_t *e)
{
	if (!vulkan_globals.ray_query || r_rtshadows.value <= 0)
		return;
	if (!e->model || e->model->type != mod_alias)
		return;

	const int modelflags = e->model->flags | ((e->effects >> 24) & 0xff);
	if (modelflags & (EF_ROCKET | EF_GRENADE | EF_TRACER | EF_TRACER2 | EF_TRACER3))
		return;

	aliashdr_t *hdr = e->compiled_instance ? Mod_Extradata_Exact (e->model, e->skinnum) : Mod_Extradata (e->model);
	if (!hdr)
		return;

	// TODO: handle multi-surface models (nextsurface chain)
	const uint32_t num_triangles = hdr->numtris;
	if (num_triangles == 0)
		return;

	// Check if the entity switched models; enhanced model reloads free all entity BLASes explicitly.
	if (e->blas_data && (e->blas_data->model != e->model))
		R_FreeEntityBLAS (e);

	if (e->blas_data)
		return;

	// Allocate BLAS data struct (after validation to avoid alloc/free cycles)
	e->blas_data = Mem_Alloc (sizeof (entity_blas_t));
	memset (e->blas_data, 0, sizeof (entity_blas_t));
	e->blas_data->needs_initial_build = true;

	// Set up geometry info for size query
	// Vertex positions will be computed into scratch memory as vec3 floats
	ZEROED_STRUCT (VkAccelerationStructureGeometryKHR, blas_geometry);
	blas_geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	blas_geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
	blas_geometry.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
	blas_geometry.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
	blas_geometry.geometry.triangles.vertexStride = sizeof (float) * 3;
	blas_geometry.geometry.triangles.maxVertex = hdr->numverts_vbo;
	blas_geometry.geometry.triangles.indexType = VK_INDEX_TYPE_UINT16;

	ZEROED_STRUCT (VkAccelerationStructureBuildGeometryInfoKHR, blas_geometry_info);
	blas_geometry_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	blas_geometry_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
	blas_geometry_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
	blas_geometry_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	blas_geometry_info.geometryCount = 1;
	blas_geometry_info.pGeometries = &blas_geometry;

	// Query acceleration structure size
	ZEROED_STRUCT (VkAccelerationStructureBuildSizesInfoKHR, blas_sizes_info);
	blas_sizes_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	vulkan_globals.vk_get_acceleration_structure_build_sizes (
		vulkan_globals.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &blas_geometry_info, &num_triangles, &blas_sizes_info);

	// Create buffer for BLAS
	ZEROED_STRUCT (VkBufferCreateInfo, buffer_create_info);
	buffer_create_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buffer_create_info.size = blas_sizes_info.accelerationStructureSize;
	buffer_create_info.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

	VkResult err = vkCreateBuffer (vulkan_globals.device, &buffer_create_info, NULL, &e->blas_data->buffer);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateBuffer failed for entity BLAS with code %i", (int)err);

	// Allocate from mesh heap
	VkMemoryRequirements memory_requirements;
	vkGetBufferMemoryRequirements (vulkan_globals.device, e->blas_data->buffer, &memory_requirements);

	SDL_LockMutex (mesh_mutex);
	e->blas_data->allocation = GL_HeapAllocate (mesh_buffer_heap, memory_requirements.size, memory_requirements.alignment, &num_vulkan_mesh_allocations);
	SDL_UnlockMutex (mesh_mutex);
	err = vkBindBufferMemory (
		vulkan_globals.device, e->blas_data->buffer, GL_HeapGetAllocationMemory (e->blas_data->allocation),
		GL_HeapGetAllocationOffset (e->blas_data->allocation));
	if (err != VK_SUCCESS)
		Sys_Error ("vkBindBufferMemory failed for entity BLAS with code %i", (int)err);

	// Create acceleration structure
	ZEROED_STRUCT (VkAccelerationStructureCreateInfoKHR, acceleration_structure_create_info);
	acceleration_structure_create_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
	acceleration_structure_create_info.buffer = e->blas_data->buffer;
	acceleration_structure_create_info.size = blas_sizes_info.accelerationStructureSize;
	acceleration_structure_create_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

	err = vulkan_globals.vk_create_acceleration_structure (vulkan_globals.device, &acceleration_structure_create_info, NULL, &e->blas_data->blas);
	if (err != VK_SUCCESS)
		Sys_Error ("vkCreateAccelerationStructure failed for entity BLAS with code %i", (int)err);

	// Get device address
	ZEROED_STRUCT (VkAccelerationStructureDeviceAddressInfoKHR, address_info);
	address_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
	address_info.accelerationStructure = e->blas_data->blas;
	e->blas_data->address = vulkan_globals.vk_get_acceleration_structure_device_address (vulkan_globals.device, &address_info);

	// Store scratch sizes for per-frame rebuilds/updates
	e->blas_data->build_scratch_size = blas_sizes_info.buildScratchSize;
	e->blas_data->update_scratch_size = blas_sizes_info.updateScratchSize;

	// Track which model this BLAS was allocated for
	e->blas_data->model = e->model;
}

/*
================
R_FreeEntityBLAS

Free acceleration structure for an entity
================
*/
void R_FreeEntityBLAS (entity_t *e)
{
	if (!e || !e->blas_data)
		return;

	// Add to garbage collection - resources will be freed after GPU is done with them
	if (e->blas_data->blas != VK_NULL_HANDLE)
		AddBLASGarbage (e->blas_data->blas, e->blas_data->buffer, e->blas_data->allocation);

	Mem_Free (e->blas_data);
	e->blas_data = NULL;
}

/*
================
R_FreeAllEntityBLASes

Free all entity BLASes. Called when RT shadows are disabled.
================
*/
void R_FreeAllEntityBLASes (void)
{
	if (!cl.entities)
		return;

	for (int i = 0; i < cl.num_entities; i++)
		R_FreeEntityBLAS (&cl.entities[i]);

	for (int i = 0; i < cl.num_statics; i++)
		R_FreeEntityBLAS (cl.static_entities[i]);
}

/*
================
R_UpdateAnimatedBLASes

Update all entity BLASes with animated vertex data.
This dispatches compute shaders to interpolate/skin vertices into the
scratch buffer, then builds/updates the BLASes.
================
*/
#define MAX_PENDING_BLAS_BUILDS 256

static VkAccelerationStructureGeometryKHR			   pending_geometries[MAX_PENDING_BLAS_BUILDS];
static VkAccelerationStructureBuildGeometryInfoKHR	   pending_build_infos[MAX_PENDING_BLAS_BUILDS];
static VkAccelerationStructureBuildRangeInfoKHR		   pending_range_infos[MAX_PENDING_BLAS_BUILDS];
static const VkAccelerationStructureBuildRangeInfoKHR *pending_range_info_ptrs[MAX_PENDING_BLAS_BUILDS];

/*
================
R_FlushPendingBLASBuilds

Flushes pending BLAS builds: inserts compute->AS barrier, builds all pending AS, then inserts appropriate barrier for next phase.
================
*/
static void R_FlushPendingBLASBuilds (cb_context_t *cbx, int num_pending, qboolean more_entities)
{
	if (num_pending == 0)
		return;

	// Barrier: compute writes -> AS reads
	ZEROED_STRUCT (VkMemoryBarrier, compute_barrier);
	compute_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	compute_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	compute_barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
	vulkan_globals.vk_cmd_pipeline_barrier (
		cbx->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &compute_barrier, 0, NULL, 0, NULL);

	// Single batched AS build call
	vulkan_globals.vk_cmd_build_acceleration_structures (cbx->cb, num_pending, pending_build_infos, pending_range_info_ptrs);

	// Barrier for next phase
	ZEROED_STRUCT (VkMemoryBarrier, as_barrier);
	as_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	as_barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
	as_barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

	if (more_entities)
	{
		// Reuse scratch memory for the next compute and BLAS build batch.
		as_barrier.dstAccessMask |= VK_ACCESS_SHADER_WRITE_BIT;
		vulkan_globals.vk_cmd_pipeline_barrier (
			cbx->cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
			VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &as_barrier, 0, NULL, 0, NULL);
	}
	else
	{
		// TLAS reads the BLASes and reuses their scratch memory.
		vulkan_globals.vk_cmd_pipeline_barrier (
			cbx->cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &as_barrier, 0, NULL,
			0, NULL);
	}
}

void R_UpdateAnimatedBLASes (cb_context_t *cbx)
{
	if (!vulkan_globals.ray_query)
		return;
	if (as_scratch_buffer.buffer == VK_NULL_HANDLE)
		return;

	const VkDeviceSize scratch_alignment = vulkan_globals.physical_device_acceleration_structure_properties.minAccelerationStructureScratchOffsetAlignment;
	// 16 bytes because of device address default buffer_reference_align
	const VkDeviceSize buffer_alignment = q_max (vulkan_globals.device_properties.limits.minStorageBufferOffsetAlignment, 16);
	const int		   total_entities = cl.num_entities + cl.num_statics;

	// Pre-pass: find max scratch size needed across all entities and resize if necessary
	{
		VkDeviceSize max_scratch_needed = 0;
		for (int i = 0; i < total_entities; ++i)
		{
			entity_t *e = (i < cl.num_entities) ? &cl.entities[i] : cl.static_entities[i - cl.num_entities];
			if (!e->model || e->model->needload || e->model->type != mod_alias || !e->blas_data || e->blas_data->blas == VK_NULL_HANDLE)
				continue;
			if ((e->alpha != ENTALPHA_DEFAULT) && (ENTALPHA_DECODE (e->alpha) < 1.0f))
				continue;
			aliashdr_t *hdr = e->compiled_instance ? Mod_Extradata_Exact (e->model, e->skinnum) : Mod_Extradata (e->model);
			if (!hdr || hdr->numverts_vbo == 0)
				continue;
			if (e->blas_data->model != e->model)
				continue;

			const VkDeviceSize vertex_size = hdr->numverts_vbo * sizeof (float) * 3;
			const VkDeviceSize as_scratch_size = e->blas_data->needs_initial_build ? e->blas_data->build_scratch_size : e->blas_data->update_scratch_size;
			const VkDeviceSize total_needed = q_align (vertex_size, scratch_alignment) + as_scratch_size;
			max_scratch_needed = q_max (max_scratch_needed, total_needed);
		}

		R_EnsureASScratchBufferSize (max_scratch_needed);
	}

	const VkDeviceSize scratch_buffer_size = as_scratch_buffer_size;
	VkDeviceSize	   scratch_offset = 0;
	int				   num_pending = 0;
	int				   entity_index = 0;

	R_BeginDebugUtilsLabel (cbx, "Update Animated BLAS");

	while (entity_index < total_entities)
	{
		// Phase 1: Compute - dispatch shaders and collect build info
		while (entity_index < total_entities && num_pending < MAX_PENDING_BLAS_BUILDS)
		{
			entity_t *e = (entity_index < cl.num_entities) ? &cl.entities[entity_index] : cl.static_entities[entity_index - cl.num_entities];
			++entity_index;

			if (!e->model || e->model->needload || e->model->type != mod_alias || !e->blas_data || e->blas_data->blas == VK_NULL_HANDLE)
				continue;

			// Skip transparent entities (same as TLAS)
			if ((e->alpha != ENTALPHA_DEFAULT) && (ENTALPHA_DECODE (e->alpha) < 1.0f))
				continue;

			aliashdr_t *hdr = e->compiled_instance ? Mod_Extradata_Exact (e->model, e->skinnum) : Mod_Extradata (e->model);
			if (!hdr || hdr->numverts_vbo == 0)
				continue;

			// Skip if BLAS was allocated for a different model/geometry (model changed but entity not visible yet)
			if (e->blas_data->model != e->model)
				continue;

			// Get lerp data for vertex interpolation
			lerpdata_t lerpdata;
			R_SetupAliasFrame (e, hdr, &lerpdata);
			int	  pose1 = lerpdata.pose1;
			int	  pose2 = lerpdata.pose2;
			float blend = lerpdata.blend;

			// Always use refit after first build. We trace few rays and full updates are expensive.
			qboolean use_update = !e->blas_data->needs_initial_build;

			const VkDeviceSize vertex_size = hdr->numverts_vbo * sizeof (float) * 3;
			const VkDeviceSize as_scratch_size = use_update ? e->blas_data->update_scratch_size : e->blas_data->build_scratch_size;

			// Check if we have space; if not, flush current batch and reset
			const VkDeviceSize vertex_offset = q_align (scratch_offset, buffer_alignment);
			const VkDeviceSize as_scratch_offset = q_align (vertex_offset + vertex_size, scratch_alignment);
			const VkDeviceSize total_needed = as_scratch_offset - scratch_offset + as_scratch_size;
			if (scratch_offset + total_needed > scratch_buffer_size)
			{
				// Need to flush - back up entity_index to retry this entity after flush
				--entity_index;
				break;
			}

			e->blas_data->needs_initial_build = false;

			VkDeviceAddress vertex_output_address = as_scratch_buffer.device_address + vertex_offset;
			VkDeviceAddress scratch_address = as_scratch_buffer.device_address + as_scratch_offset;

			// Dispatch compute shader with push constants containing buffer addresses
			if (hdr->poseverttype == PV_MD5 || hdr->poseverttype == PV_MD5_8)
			{
				// MD5 skinning
				/* A ragdoll's joints are its body's, not a pose of the animation. */
				VkDeviceAddress	   joints_address = hdr->joints_buffer_address;
				uint32_t		   joints_first[2] = {(uint32_t)(pose1 * hdr->numjoints), (uint32_t)(pose2 * hdr->numjoints)};
				const jointpose_t *body = CL_RagdollPose (e, hdr->numjoints);
				/* nor are the joints an entity's animation clips put it in (cl_anim.c) */
				if (!body) body = CL_AnimPose (e, hdr->numjoints);
				if (body)
				{
					VkDescriptorSet unused;
					VkDeviceAddress address = 0;
					uint32_t		first = 0;
					jointpose_t	   *joints = R_JointsAllocate (hdr->numjoints, &unused, &first, &address);
					if (joints && address)
					{
						memcpy (joints, body, sizeof (*joints) * (size_t)hdr->numjoints);
						joints_address = address;
						joints_first[0] = joints_first[1] = 0;
					}
				}
				skinning_push_constants_t pc = {
					.input_address = hdr->vertex_buffer_address,
					.joints_address = joints_address,
					.output_address = vertex_output_address,
					.joints_offset0 = joints_first[0],
					.joints_offset1 = joints_first[1],
					.output_offset = 0, // output starts at output_address
					.num_verts = hdr->numverts_vbo,
					.blend_factor = blend,
				};
				R_BindPipeline (
					cbx, VK_PIPELINE_BIND_POINT_COMPUTE,
					(hdr->poseverttype == PV_MD5_8) ? vulkan_globals.skinning_8_pipeline : vulkan_globals.skinning_pipeline);
				R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (pc), &pc);
			}
			else
			{
				// MDL/MD3 interpolation
				mesh_interpolate_push_constants_t pc = {
					.input_address = hdr->vertex_buffer_address,
					.output_address = vertex_output_address,
					.pose1_offset = pose1 * hdr->numverts_vbo,
					.pose2_offset = pose2 * hdr->numverts_vbo,
					.output_offset = 0, // output starts at output_address
					.num_verts = hdr->numverts_vbo,
					.blend_factor = blend,
					.flags = (hdr->poseverttype == PV_QUAKE3) ? 0x4 : 0,
				};
				R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_COMPUTE, vulkan_globals.mesh_interpolate_pipeline);
				R_PushConstants (cbx, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof (pc), &pc);
			}

			uint32_t num_groups = (hdr->numverts_vbo + 63) / 64;
			vulkan_globals.vk_cmd_dispatch (cbx->cb, num_groups, 1, 1);

			// Store build info for later
			VkAccelerationStructureGeometryKHR *geom = &pending_geometries[num_pending];
			memset (geom, 0, sizeof (*geom));
			geom->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
			geom->geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
			geom->geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
			geom->geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
			geom->geometry.triangles.vertexData.deviceAddress = vertex_output_address;
			geom->geometry.triangles.vertexStride = sizeof (float) * 3;
			geom->geometry.triangles.maxVertex = hdr->numverts_vbo;
			geom->geometry.triangles.indexType = VK_INDEX_TYPE_UINT16;
			geom->geometry.triangles.indexData.deviceAddress = hdr->index_buffer_address;

			VkAccelerationStructureBuildGeometryInfoKHR *build = &pending_build_infos[num_pending];
			memset (build, 0, sizeof (*build));
			build->sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
			build->type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
			build->flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
			if (use_update)
			{
				build->mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
				build->srcAccelerationStructure = e->blas_data->blas; // Required for UPDATE mode
			}
			else
			{
				build->mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
			}
			build->dstAccelerationStructure = e->blas_data->blas;
			build->geometryCount = 1;
			build->pGeometries = geom;
			build->scratchData.deviceAddress = scratch_address;

			VkAccelerationStructureBuildRangeInfoKHR *range = &pending_range_infos[num_pending];
			memset (range, 0, sizeof (*range));
			range->primitiveCount = hdr->numtris;
			pending_range_info_ptrs[num_pending] = range;

			++num_pending;

			scratch_offset += total_needed;
		}

		// Phase 2: Build - flush pending builds
		if (num_pending > 0)
		{
			qboolean more_entities = (entity_index < total_entities);
			R_FlushPendingBLASBuilds (cbx, num_pending, more_entities);
			num_pending = 0;
			scratch_offset = 0;
		}
	}

	R_EndDebugUtilsLabel (cbx);
}
