/* CPU-retained alias geometry for radiance scene extraction. */
#ifndef RADIANCE_ALIAS_H
#define RADIANCE_ALIAS_H
#include "radiance_scene.h"

typedef struct rc_alias_mesh_s rc_alias_mesh_t;
typedef enum { RC_ALIAS_MDL, RC_ALIAS_MD3, RC_ALIAS_SKINNED_STATIC, RC_ALIAS_SKINNED } rc_alias_format_t;

/* Copy the exact packed GPU pose and UV data while model loading owns it.
 * xyz_stride must be at least 3*sizeof(uint16_t), uv_stride >= 2*sizeof(float).
 * Returns NULL on invalid input or allocation failure. */
rc_alias_mesh_t *RCAlias_Create (rc_alias_format_t format, uint32_t num_vertices, uint32_t num_poses,
	uint32_t num_indices, const void *xyz, size_t xyz_stride, const void *uv, size_t uv_stride,
	const uint16_t *indices, const float scale[3], const float scale_origin[3]);
/* Retain one MD5 pose from the exact renderer vertex stream (88-byte four-
 * influence or144-byte eight-influence layout, with optional stride padding).
 * joint_rows contains num_joints absolute frame0 row-major3x4 matrices.
 * The packed bytes are normalized for the translation term only: joint-local
 * xyz are already weighted and must not be multiplied by those bytes again.
 * UVs/indices/float positions become owned; no animation matrices are kept.
 * Caller must reject animated headers before invoking this static factory. */
rc_alias_mesh_t *RCAlias_CreateSkinnedStatic (uint32_t num_vertices, uint32_t num_indices,
    const void *vertices, size_t vertex_stride, uint32_t num_influences, uint32_t num_joints,
    const float *joint_rows, const uint16_t *indices);
/* Retain an MD5 mesh that moves: the same vertex stream as the static
 * factory reads, kept as it is before any pose. Each vertex keeps the joints
 * it hangs from, its place in each joint's space already weighted, and its
 * weights as the renderer normalizes them. No joint matrices are kept: the
 * pose is given when the mesh is appended. NULL on invalid input, a joint
 * index past num_joints, or allocation failure. */
rc_alias_mesh_t *RCAlias_CreateSkinned (uint32_t num_vertices, uint32_t num_indices,
    const void *vertices, size_t vertex_stride, uint32_t num_influences, uint32_t num_joints,
    const uint16_t *indices);
/* Whether a mesh is one that is skinned to a pose when it is appended. */
bool RCAlias_IsSkinned (const rc_alias_mesh_t *mesh);
void RCAlias_Destroy (rc_alias_mesh_t *mesh);
/* Unique allocation generation, even if an allocator reuses the address. */
uint64_t RCAlias_Revision (const rc_alias_mesh_t *mesh);
size_t RCAlias_Bytes (const rc_alias_mesh_t *mesh);
uint32_t RCAlias_TriangleCount (const rc_alias_mesh_t *mesh);
/* Requested CPU bytes for all live retained alias meshes, including headers. */
uint64_t RCAlias_TotalBytes (void);

/* Append interpolated, world-transformed triangles; matrix is column-major.
 * Returns false without publishing a partial mesh on error. */
bool RCAlias_Append (rc_scene_t *scene, const rc_alias_mesh_t *mesh, uint32_t pose1, uint32_t pose2,
	float blend, const float matrix[16], uint32_t material, uint32_t flags, uint32_t surface, uint32_t instance);

/* Append a skinned mesh in a pose between two: joints1 and joints2 are each
 * num_joints absolute row-major 3x4 matrices, as the renderer's joint buffer
 * has them, and the vertices are skinned by each and then blended, as the
 * vertex shader does. num_joints must be what the mesh was retained with.
 * Returns false without publishing a partial mesh on error. */
bool RCAlias_AppendSkinned (rc_scene_t *scene, const rc_alias_mesh_t *mesh, const float *joints1, const float *joints2,
	uint32_t num_joints, float blend, const float matrix[16], uint32_t material, uint32_t flags, uint32_t surface, uint32_t instance);

/* Append a mesh of any kind with each vertex where it is said to be, in the
 * model's space: positions holds three floats for each of num_vertices, which
 * must be as many as the mesh has. For a shape the mesh does not keep, such
 * as a face moved by morph targets; the mesh gives the triangles and their
 * texture coordinates. Returns false without publishing a partial mesh on error. */
uint32_t RCAlias_VertexCount (const rc_alias_mesh_t *mesh);
bool RCAlias_AppendPositions (rc_scene_t *scene, const rc_alias_mesh_t *mesh, const float *positions, uint32_t num_vertices,
	const float matrix[16], uint32_t material, uint32_t flags, uint32_t surface, uint32_t instance);

#endif
