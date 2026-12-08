#include "quakedef.h"
#include "cl_anim.h"
#include "radiance_scene_alias.h"
#include "radiance_alias.h"
#include "mdx_morph.h"

extern cvar_t gl_fullbrights;
extern gltexture_t *playertextures[MAX_SCOREBOARD];

static bool RCScene_AliasHeaderSupported (const aliashdr_t *hdr)
{
	if (!hdr || !hdr->radiance_mesh) return false;
	if (hdr->poseverttype == PV_QUAKE1 || hdr->poseverttype == PV_QUAKE3) return true;
	if ((hdr->poseverttype != PV_MD5 && hdr->poseverttype != PV_MD5_8) || hdr->numjoints <= 0) return false;
	/* A skeletal alias that moves is retained as it is before any pose, and
	 * is skinned to the pose it is in when the scene is made. One that does
	 * not move retains its one skinned frame. */
	if (RCAlias_IsSkinned (hdr->radiance_mesh)) return true;
	return hdr->numframes == 1 && hdr->numposes == 1;
}

/* The joints a skeletal alias that moves is to be skinned with: its body's,
 * if it is a ragdoll, which are in the world already; or two poses of its
 * animation. False if it has no skeleton to take them from, or a pose that
 * is not there. */
static bool RCScene_AliasJoints (const entity_t *entity, const aliashdr_t *mainhdr, uint32_t pose1, uint32_t pose2,
	const float **joints1, const float **joints2, bool *in_world)
{
	const alias_skeleton_t *skeleton = mainhdr ? mainhdr->skeleton : NULL;
	if (!skeleton || !skeleton->poses || skeleton->numjoints <= 0) return false;
	const jointpose_t *body = CL_RagdollPose (entity, skeleton->numjoints);
	*in_world = body != NULL;
	if (body)
	{
		*joints1 = *joints2 = body->mat;
		return true;
	}
	/* an entity playing animation clips: the joints they put it in, in the model's space (cl_anim.c) */
	const jointpose_t *played = CL_AnimPose (entity, skeleton->numjoints);
	if (played)
	{
		*joints1 = *joints2 = played->mat;
		return true;
	}
	if (pose1 >= (uint32_t)skeleton->numposes || pose2 >= (uint32_t)skeleton->numposes) return false;
	*joints1 = skeleton->poses[(size_t)pose1 * skeleton->numjoints].mat;
	*joints2 = skeleton->poses[(size_t)pose2 * skeleton->numjoints].mat;
	return true;
}

/* The face an .mdx entity's line gives it now (snd_lipsync.c): a weight for each of its morphs, or NULL when it has no
 * morphs or is not talking. The lighting's copy of the face is moved as the drawn one is (r_alias.c): left as it was
 * loaded, an open jaw is drawn inside the shut one the rays meet, and is in its shadow. The caller frees it. */
static float *RCScene_AliasFace (const entity_t *entity, const aliashdr_t *mainhdr)
{
	const mdx_model_t *mdx = mainhdr ? mainhdr->mdx : NULL;
	if (!mdx || mdx->nummorphs <= 0 || !cl.entities || entity < cl.entities || entity >= cl.entities + cl.num_entities) return NULL;
	float *weights = calloc ((size_t)mdx->nummorphs, sizeof (*weights));
	if (weights && !Lipsync_MorphWeights ((int)(entity - cl.entities), mdx, weights)) { free (weights); weights = NULL; }
	return weights;
}

/* One surface of such a face: its vertices as loaded, moved by the morphs (mdx_morph.c), skinned by the two poses and
 * between them as the vertex shader does it, and appended with the triangles the surface keeps. */
static bool RCScene_AppendFace (rc_scene_t *scene, const entity_t *entity, const aliashdr_t *mainhdr, const aliashdr_t *hdr, uint32_t surface,
	const float *face, uint32_t pose1, uint32_t pose2, float blend, const float matrix[16], uint32_t material, uint32_t flags, uint32_t instance)
{
	static const float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	const alias_skeleton_t *skeleton = mainhdr->skeleton;
	const float *joints1, *joints2;
	bool		 in_world;
	if (hdr->numverts <= 0 || RCAlias_VertexCount (hdr->radiance_mesh) != (uint32_t)hdr->numverts ||
		!RCScene_AliasJoints (entity, mainhdr, pose1, pose2, &joints1, &joints2, &in_world) || skeleton->numjoints != hdr->numjoints) return false;
	const bool				  eight = hdr->poseverttype == PV_MD5_8;
	const mdx_vertex_layout_t layout =
		eight ? (mdx_vertex_layout_t){sizeof (md5vert8_t), offsetof (md5vert8_t, xyz), offsetof (md5vert8_t, norm), offsetof (md5vert8_t, joint_weights),
									  offsetof (md5vert8_t, joint_indices), offsetof (md5vert8_t, joint_position_x), offsetof (md5vert8_t, joint_position_y),
									  offsetof (md5vert8_t, joint_position_z), NUM_JOINT_INFLUENCES_8_WEIGHT}
			  : (mdx_vertex_layout_t){sizeof (md5vert_t), offsetof (md5vert_t, xyz), offsetof (md5vert_t, norm), offsetof (md5vert_t, joint_weights),
									  offsetof (md5vert_t, joint_indices), offsetof (md5vert_t, joint_position_x), offsetof (md5vert_t, joint_position_y),
									  offsetof (md5vert_t, joint_position_z), NUM_JOINT_INFLUENCES_4_WEIGHT};
	const size_t bytes = (size_t)hdr->numverts * layout.stride;
	byte		*vertices = malloc (bytes);
	float		*positions = malloc ((size_t)hdr->numverts * 3 * sizeof (float));
	bool		 made = vertices && positions;
	if (made)
	{
		memcpy (vertices, hdr->mdx_vertexes, bytes);
		MDX_MorphSkinned (mainhdr->mdx, (int)surface, face, &layout, vertices, hdr->numverts, (const float (*)[12])skeleton->inverse_bind, skeleton->numjoints);
	}
	for (int i = 0; made && i < hdr->numverts; ++i)
	{
		const byte	*vertex = vertices + (size_t)i * layout.stride, *weights = vertex + layout.joint_weights, *indices = vertex + layout.joint_indices;
		const float *x = (const float *)(vertex + layout.joint_x), *y = (const float *)(vertex + layout.joint_y), *z = (const float *)(vertex + layout.joint_z);
		float		 sum = 0, in_pose[2][3] = {{0, 0, 0}, {0, 0, 0}};
		for (int j = 0; j < layout.influences; ++j) sum += weights[j];
		for (int j = 0; made && j < layout.influences; ++j)
		{
			if (indices[j] >= skeleton->numjoints) { made = false; break; }
			const float share = sum > 0 ? weights[j] / sum : 0;
			for (int pose = 0; pose < 2; ++pose)
			{
				const float *joint = (pose ? joints2 : joints1) + (size_t)indices[j] * 12;
				for (int axis = 0; axis < 3; ++axis)
					in_pose[pose][axis] += joint[axis * 4] * x[j] + joint[axis * 4 + 1] * y[j] + joint[axis * 4 + 2] * z[j] + joint[axis * 4 + 3] * share;
			}
		}
		for (int axis = 0; axis < 3; ++axis) positions[(size_t)i * 3 + axis] = in_pose[0][axis] * (1.0f - blend) + in_pose[1][axis] * blend;
	}
	made = made && RCAlias_AppendPositions (scene, hdr->radiance_mesh, positions, (uint32_t)hdr->numverts, in_world ? world : matrix, material, flags, surface, instance);
	free (vertices); free (positions);
	return made;
}

static uint64_t RCScene_AliasHash (uint64_t hash, const void *data, size_t size)
{
	const unsigned char *bytes = data;
	while (size--) { hash ^= *bytes++; hash *= UINT64_C (1099511628211); }
	return hash;
}

uint64_t RCScene_AliasRevision (const entity_t *entity)
{
	uint64_t hash = UINT64_C (1469598103934665603);
	if (!entity || !entity->model || entity->model->type != mod_alias) return 0;
	aliashdr_t *model = entity->compiled_instance ? Mod_Extradata_Exact (entity->model, entity->skinnum) : Mod_Extradata_CheckSkin (entity->model, entity->skinnum);
	if (!model) return 0;
	lerpdata_t pose = {0};
	R_SetupAliasFrame (entity, model, &pose);
	R_GetEntityLerpedTransform (entity, pose.origin, pose.angles);
	/* Toggling fullbrights changes the material atlas and supported emission
	 * sources. Schedule each cached alias to refresh along with that change. */
	const bool fullbright_enabled = gl_fullbrights.value != 0;
	hash = RCScene_AliasHash (hash, &fullbright_enabled, sizeof (fullbright_enabled));
	hash = RCScene_AliasHash (hash, &pose.pose1, sizeof (pose.pose1));
	hash = RCScene_AliasHash (hash, &pose.pose2, sizeof (pose.pose2));
	hash = RCScene_AliasHash (hash, &pose.blend, sizeof (pose.blend));
	hash = RCScene_AliasHash (hash, pose.origin, sizeof (pose.origin));
	hash = RCScene_AliasHash (hash, pose.angles, sizeof (pose.angles));
	/* A ragdoll is where its body's joints are, whatever frame the entity says. */
	if (model->skeleton && model->skeleton->numjoints > 0)
	{
		const jointpose_t *body = CL_RagdollPose (entity, model->skeleton->numjoints);
		if (!body) body = CL_AnimPose (entity, model->skeleton->numjoints);
		if (body) hash = RCScene_AliasHash (hash, body, (size_t)model->skeleton->numjoints * sizeof (*body));
	}
	/* A face that moves is another shape: in steps of a 128th, so that one that has all but stopped is not made again. */
	float *face = RCScene_AliasFace (entity, model);
	if (face)
	{
		for (int i = 0; i < model->mdx->nummorphs; ++i)
		{
			const int step = (int)lroundf (face[i] * 128.0f);
			hash = RCScene_AliasHash (hash, &step, sizeof (step));
		}
		free (face);
	}
	const unsigned animation = entity->compiled_instance ? 0 : (unsigned)((int)(cl.time * 10) & (MAX_FRAMEGROUPS - 1));
	for (const aliashdr_t *surface = model; surface; surface = surface->nextsurface)
	{
		const uint64_t retained_revision = RCAlias_Revision (surface->radiance_mesh);
		hash = RCScene_AliasHash (hash, &retained_revision, sizeof (retained_revision));
		int skin = entity->skinnum;
		if (skin < 0 || skin >= surface->numskins) skin = 0;
		if (surface->numskins < 1) continue;
		const gltexture_t *base = surface->gltextures[skin][animation];
		const gltexture_t *emission = surface->fbtextures[skin][animation];
		hash = RCScene_AliasHash (hash, &base, sizeof (base));
		hash = RCScene_AliasHash (hash, &emission, sizeof (emission));
	}
	/* Match the player color substitution performed by the material callback. */
	const bool translated = entity->colormap != vid.colormap && !gl_nocolors.value;
	hash = RCScene_AliasHash (hash, &translated, sizeof (translated));
	if (translated && cl.entities && cl.maxclients > 0)
	{
		uintptr_t address = (uintptr_t)entity, first = (uintptr_t)&cl.entities[1], last = (uintptr_t)&cl.entities[cl.maxclients];
		if (address >= first && address <= last && (address - first) % sizeof (*entity) == 0)
		{
			size_t player = (address - first) / sizeof (*entity);
			if (player < MAX_SCOREBOARD) hash = RCScene_AliasHash (hash, &playertextures[player], sizeof (playertextures[player]));
		}
	}
	return hash;
}

static bool RCScene_AliasSourceAvailable (const gltexture_t *texture)
{
	return texture && texture->source_width && texture->source_height &&
		(texture->source_file[0] || texture->source_offset) &&
		(texture->source_format == SRC_INDEXED || texture->source_format == SRC_INDEXED_PALETTE || texture->source_format == SRC_RGBA);
}

bool RCScene_AliasSupported (const entity_t *entity)
{
	if (!entity || !entity->model || entity->model->type != mod_alias) return false;
	aliashdr_t *hdr = entity->compiled_instance ? Mod_Extradata_Exact (entity->model, entity->skinnum) : Mod_Extradata_CheckSkin (entity->model, entity->skinnum);
	if (!hdr) return false;
	unsigned animation = entity->compiled_instance ? 0 : (unsigned)((int)(cl.time * 10) & 3);
	const aliashdr_t *mainhdr = hdr;
	for (; hdr; hdr = hdr->nextsurface)
	{
		if (!RCScene_AliasHeaderSupported (hdr) || hdr->numskins < 1) return false;
		/* One that moves is skinned with the skeleton the model keeps: without it there is nothing to skin with. */
		if (RCAlias_IsSkinned (hdr->radiance_mesh) &&
			(!mainhdr->skeleton || !mainhdr->skeleton->poses || mainhdr->skeleton->numjoints != hdr->numjoints)) return false;
		int skin = entity->skinnum;
		if (skin < 0 || skin >= hdr->numskins) skin = 0;
		const gltexture_t *base = hdr->gltextures[skin][animation];
		const gltexture_t *emission = hdr->fbtextures[skin][animation];
		if (!RCScene_AliasSourceAvailable (base) || (gl_fullbrights.value && emission && !RCScene_AliasSourceAvailable (emission))) return false;
	}
	return true;
}

bool RCScene_AliasPersistent (const entity_t *entity)
{
	if (!RCScene_AliasSupported (entity)) return false;
	const bool compiled = entity->compiled_instance != NULL;
	const aliashdr_t *hdr = entity->compiled_instance ? Mod_Extradata_Exact (entity->model, entity->skinnum) : Mod_Extradata_CheckSkin (entity->model, entity->skinnum);
	uint64_t triangles = 0;
	/* A face that can move is made again whenever it does: it is not kept with what never changes. */
	if (hdr && hdr->mdx && hdr->mdx->nummorphs > 0) return false;
	for (; hdr; hdr = hdr->nextsurface)
	{
		if (hdr->numframes != 1 || hdr->numposes != 1) return false;
		if (!compiled && ((hdr->poseverttype != PV_MD5 && hdr->poseverttype != PV_MD5_8) || hdr->numjoints < 1)) return false;
		triangles += RCAlias_TriangleCount (hdr->radiance_mesh);
	}
	/* Keep small moving replacements/projectiles in the mutable partition.
	 * Transform changes still invalidate a persistent model's cached base. */
	return compiled || triangles >= 4096;
}

bool RCScene_AppendCompiledWorld (rc_scene_t *scene, const qmodel_t *world,
	rc_scene_alias_material_fn material, void *user)
{
	if (!scene || !world || !material) return false;
	const qsm_data_t *data = world->static_models;
	if (!data) return true;
	const uint32_t original = scene->triangle_count;
	for (uint32_t i=0;i<data->instance_count;++i)
	{
		const qsm_instance_t *instance = &data->instances[i];
		if (!isfinite(instance->modelscale) || instance->modelscale<=0 || instance->modelscale>1024) goto failed;
		qmodel_t *model = Mod_ForName(instance->model,false);
		aliashdr_t *header = model && model->type==mod_alias ? Mod_Extradata_Exact(model,(int)instance->skin) : NULL;
		if (!header) goto failed;
		for (const aliashdr_t *surface=header;surface;surface=surface->nextsurface)
		{
			if (!RCScene_AliasHeaderSupported(surface) || surface->numframes!=1 || surface->numposes!=1 || surface->numskins<1 ||
				instance->skin>=(uint32_t)surface->numskins ||
				!RCScene_AliasSourceAvailable(surface->gltextures[instance->skin][0])) goto failed;
			const gltexture_t *fullbright=surface->fbtextures[instance->skin][0];
			if (gl_fullbrights.value && fullbright && !RCScene_AliasSourceAvailable(fullbright)) goto failed;
		}
		entity_t entity={0};entity.model=model;entity.skinnum=(int)instance->skin;
		entity.colormap=vid.colormap;entity.compiled_instance=instance;entity.modelscale_override=instance->modelscale;
		entity.netstate.scale=ENTSCALE_DEFAULT;
		float matrix[16];IdentityMatrix(matrix);
		vec3_t origin,angles;VectorCopy(instance->origin,origin);VectorCopy(instance->angles,angles);
		R_RotateForEntityScale(matrix,origin,angles,instance->modelscale);
		uint32_t start=scene->triangle_count;
		if (!RCScene_AppendAlias(scene,&entity,matrix,0,0,0,0,i+1,material,user)) goto failed;
		if (scene->triangle_count-start != instance->triangle_count) goto failed;
		for(uint32_t t=start;t<scene->triangle_count;++t)scene->triangles[t].metadata[1]&=~RC_SCENE_DYNAMIC;
	}
	return true;
failed:
	scene->triangle_count=original;
	return false;
}

void RCScene_DetachAliasHeader (aliashdr_t *hdr)
{
	if (!hdr) return;
	RCAlias_Destroy (hdr->radiance_mesh);
	hdr->radiance_mesh = NULL;
}

void RCScene_DetachAliasModel (qmodel_t *model)
{
	if (!model || model->type != mod_alias) return;
	for (int type = 0; type < PV_SIZE; ++type)
		for (aliashdr_t *hdr = (aliashdr_t *)model->extradata[type]; hdr; hdr = hdr->nextsurface)
			RCScene_DetachAliasHeader (hdr);
}

bool RCScene_AppendAlias (rc_scene_t *scene, const entity_t *entity, const float matrix[16],
	uint32_t pose1, uint32_t pose2, float blend, unsigned animation, uint32_t instance,
	rc_scene_alias_material_fn material, void *user)
{
	if (!scene || !entity || !entity->model || entity->model->type != mod_alias || !matrix || !material) return false;
	aliashdr_t *mainhdr = entity->compiled_instance ? Mod_Extradata_Exact (entity->model, entity->skinnum) : Mod_Extradata_CheckSkin (entity->model, entity->skinnum);
	if (!mainhdr) return false;
	/* Preflight every surface so unsupported enhanced models are rejected as a
	 * whole rather than leaving a partial occluder in the scene. */
	for (aliashdr_t *hdr = mainhdr; hdr; hdr = hdr->nextsurface)
		if (!RCScene_AliasHeaderSupported (hdr)) return false;
	uint32_t original = scene->triangle_count, surface = 0;
	float	*face = RCScene_AliasFace (entity, mainhdr);
	for (aliashdr_t *hdr = mainhdr; hdr; hdr = hdr->nextsurface, ++surface)
	{
		int skin = entity->skinnum;
		if (skin < 0 || skin >= hdr->numskins) skin = 0;
		if (hdr->numskins < 1) goto failed;
		const gltexture_t *texture = hdr->gltextures[skin][animation % MAX_FRAMEGROUPS];
		const gltexture_t *fullbright = hdr->fbtextures[skin][animation % MAX_FRAMEGROUPS];
		uint32_t material_id = material (entity, surface, texture, fullbright, user);
		if (material_id == UINT32_MAX) goto failed;
		uint32_t flags = RC_SCENE_DYNAMIC;
		if ((entity->model->flags & MF_HOLEY) || (texture && (texture->flags & TEXPREF_ALPHAPIXELS))) flags |= RC_SCENE_CUTOUT;
		if (fullbright) flags |= RC_SCENE_EMISSIVE;
		if (texture && rc_scene_texture_transmits && rc_scene_texture_transmits (texture)) flags |= RC_SCENE_TRANSMISSIVE;
		if (texture && rc_scene_texture_shadowless && rc_scene_texture_shadowless (texture)) flags |= RC_SCENE_NO_SHADOW;
		if (face && hdr->mdx_vertexes && MDX_SurfaceMoves (mainhdr->mdx, (int)surface, face))
		{
			if (!RCScene_AppendFace (scene, entity, mainhdr, hdr, surface, face, pose1, pose2, blend, matrix, material_id, flags, instance)) goto failed;
		}
		else if (RCAlias_IsSkinned (hdr->radiance_mesh))
		{
			const float *joints1, *joints2;
			bool		 in_world;
			if (!RCScene_AliasJoints (entity, mainhdr, pose1, pose2, &joints1, &joints2, &in_world) || mainhdr->skeleton->numjoints != hdr->numjoints) goto failed;
			/* A ragdoll's joints are in the world already: its model is not turned or moved to where the entity is. */
			float world[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
			if (!RCAlias_AppendSkinned (scene, hdr->radiance_mesh, joints1, joints2, (uint32_t)hdr->numjoints, blend, in_world ? world : matrix, material_id, flags, surface,
					instance))
				goto failed;
		}
		else if (!RCAlias_Append (scene, hdr->radiance_mesh, pose1, pose2, blend, matrix, material_id, flags, surface, instance)) goto failed;
	}
	free (face);
	return true;
failed:
	free (face);
	scene->triangle_count = original;
	return false;
}

bool RCScene_AppendAliasLerped (rc_scene_t *scene, const entity_t *entity, uint32_t instance,
	rc_scene_alias_material_fn material, void *user)
{
	if (!entity || !entity->model || entity->model->type != mod_alias) return false;
	aliashdr_t *hdr = entity->compiled_instance ? Mod_Extradata_Exact (entity->model, entity->skinnum) : Mod_Extradata_CheckSkin (entity->model, entity->skinnum);
	if (!RCScene_AliasHeaderSupported (hdr)) return false;
	lerpdata_t lerp = {0};
	R_SetupAliasFrame (entity, hdr, &lerp);
	R_GetEntityLerpedTransform (entity, lerp.origin, lerp.angles);
	if (lerp.pose1 < 0 || lerp.pose2 < 0) return false;
	float matrix[16]; IdentityMatrix (matrix);
	R_RotateForEntityScale (matrix, lerp.origin, lerp.angles, R_EntityModelScale (entity));
	float stretch[3];
	if (R_EntityStretch (entity, stretch)) R_StretchMatrix (matrix, stretch, lerp.origin);
	return RCScene_AppendAlias (scene, entity, matrix, (uint32_t)lerp.pose1, (uint32_t)lerp.pose2,
		lerp.blend, (unsigned)((int)(cl.time * 10) & 3), instance, material, user);
}

/* This snapshot is restricted to the renderer's local static-model ECS fast
 * path. Preserve the ordinary bounded scene for material and software rays. */
static uint32_t RCScene_ECSBatchMaterial (const entity_t *entity, uint32_t surface,
    const gltexture_t *texture, const gltexture_t *fullbright, void *user)
{
    (void)entity; (void)surface; (void)texture; (void)fullbright; (void)user;
    return 0; /* shadow-only geometry has no material lookup */
}

void RCScene_ECSBatchInit (rc_scene_ecs_batch_t *batch)
{
    if (batch) memset (batch, 0, sizeof (*batch));
}

void RCScene_ECSBatchClear (rc_scene_ecs_batch_t *batch)
{
    if (!batch) return;
    RCScene_Clear (&batch->mesh);
    free (batch->origins);
    free (batch->stretches);
    memset (batch, 0, sizeof (*batch));
}

static bool RCScene_ECSBatchEligible (const entity_t *e, const qmodel_t *model)
{
    if (e->model != model || e->skinnum != 0 || e->frame != 0 || e->netstate.scale != ENTSCALE_DEFAULT ||
        (e->alpha != ENTALPHA_DEFAULT && ENTALPHA_DECODE (e->alpha) < 1.0f)) return false;
    for (int axis = 0; axis < 3; ++axis)
        if (!isfinite (e->origin[axis]) || e->angles[axis] != 0.0f) return false;
    return true;
}

bool RCScene_ECSBatchPrepare (rc_scene_ecs_batch_t *batch, const entity_t *entities,
    uint32_t count, rc_scene_rt_batch_t *snapshot)
{
    if (snapshot) memset (snapshot, 0, sizeof (*snapshot));
    if (!batch || !snapshot || !entities || !count) return false;
    const qmodel_t *model = entities[0].model;
    if (!model || model->needload || model->type != mod_alias || (model->flags & MF_HOLEY)) return false;
    aliashdr_t *hdr = Mod_Extradata_CheckSkin ((qmodel_t *)model, 0);
    if (!hdr || hdr->poseverttype != PV_QUAKE1 || hdr->numposes != 1 || hdr->numframes != 1 ||
        hdr->nextsurface || hdr->numskins < 1 || !hdr->radiance_mesh) return false;
    /* Batch instances block light outright: no cutouts, nothing transmissive. */
    for (unsigned i = 0; i < MAX_FRAMEGROUPS; ++i)
        if (hdr->gltextures[0][i] && ((hdr->gltextures[0][i]->flags & TEXPREF_ALPHAPIXELS) ||
            (rc_scene_texture_transmits && rc_scene_texture_transmits (hdr->gltextures[0][i])) ||
            (rc_scene_texture_shadowless && rc_scene_texture_shadowless (hdr->gltextures[0][i])))) return false;
    /* An instance that cannot share the mesh stays with the bounded selection,
     * so one rotated or translucent entity never disables the whole batch. */
    const entity_t *first = NULL;
    for (uint32_t i = 0; i < count && !first; ++i)
        if (RCScene_ECSBatchEligible (&entities[i], model)) first = &entities[i];
    if (!first) return false;
    if (batch->model != model || batch->header != hdr || batch->mesh_identity != hdr->radiance_mesh || batch->retained_revision != RCAlias_Revision (hdr->radiance_mesh) || !batch->mesh.triangle_count)
    {
        rc_scene_t mesh; RCScene_Init (&mesh);
        float matrix[16]; IdentityMatrix (matrix);
        if (!RCScene_AppendAlias (&mesh, first, matrix, 0, 0, 0, 0, 0, RCScene_ECSBatchMaterial, NULL) ||
            !mesh.triangle_count) { RCScene_Clear (&mesh); return false; }
        RCScene_Clear (&batch->mesh); batch->mesh = mesh;
        batch->model = model; batch->header = hdr; batch->mesh_identity = hdr->radiance_mesh;
        batch->retained_revision = RCAlias_Revision (hdr->radiance_mesh);
        if (++batch->mesh_revision == 0) ++batch->mesh_revision;
    }
    if (count > batch->capacity)
    {
        if ((uint64_t)count * sizeof (*batch->origins) > SIZE_MAX) return false;
        void *storage = realloc (batch->origins, (size_t)count * sizeof (*batch->origins));
        if (storage) batch->origins = storage;
        void *stretches = realloc (batch->stretches, (size_t)count * sizeof (*batch->stretches));
        if (stretches) batch->stretches = stretches;
        if (!storage || !stretches) return false;
        batch->capacity = count;
    }
    uint32_t eligible = 0;
    bool stretched = false;
    for (uint32_t i = 0; i < count; ++i)
        if (RCScene_ECSBatchEligible (&entities[i], model))
        {
            memcpy (batch->origins[eligible], entities[i].origin, sizeof (batch->origins[0]));
            stretched |= R_EntityStretch (&entities[i], batch->stretches[eligible]) != false;
            ++eligible;
        }
    *snapshot = (rc_scene_rt_batch_t){batch->mesh.triangles, batch->mesh.triangle_count,
        (const float (*)[3])batch->origins, eligible, batch->mesh_revision,
        stretched ? (const float (*)[3])batch->stretches : NULL};
    return true;
}
