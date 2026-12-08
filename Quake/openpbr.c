#include "quakedef.h"
#include "openpbr.h"
#include "openpbr_material.h"
#include "materialx.h"
#include "usd_material.h"
#include <ctype.h>

extern cvar_t vid_anisotropic;

/* Material 0 is the default; a texture's openpbr index is 0 until a file is
 * found. Records are never removed, so an index stays valid for the session:
 * a full table falls back to the default instead of refusing a texture. */
#define OPENPBR_MAX_MATERIALS 2048
/* Sets beyond one a material: a material whose maps changed image gets another set, and the one it had is given out
 * again only when no frame can be drawing with it any more. */
#define OPENPBR_SPARE_SETS 512
#define OPENPBR_SET_REST_FRAMES 3

cvar_t r_openpbr = {"r_openpbr", "0", CVAR_ARCHIVE};
cvar_t r_openpbr_default_specular = {"r_openpbr_default_specular", "0", CVAR_ARCHIVE};
cvar_t r_openpbr_default_roughness = {"r_openpbr_default_roughness", "0.5", CVAR_ARCHIVE};
cvar_t r_openpbr_ambient_specular = {"r_openpbr_ambient_specular", "1", CVAR_ARCHIVE};
cvar_t r_openpbr_parallax = {"r_openpbr_parallax", "1", CVAR_ARCHIVE};
cvar_t r_openpbr_parallax_steps = {"r_openpbr_parallax_steps", "16", CVAR_ARCHIVE};
cvar_t r_openpbr_parallax_shadow_radiance = {"r_openpbr_parallax_shadow_radiance", "0.5", CVAR_ARCHIVE};

typedef struct openpbr_material_s
{
	char			 path[2 * OPENPBR_PATH_LENGTH]; /* without ".openpbr" */
	openpbr_params_t params;
	gltexture_t		*normal_map, *orm_map;
	VkDescriptorSet	 set;
	VkImageView		 written_views[2]; /* what the set's two map bindings were last written with */
	qboolean		 enabled;
	uint32_t		 transmission; /* OpenPBR_TransmissionWord, zero unless enabled */
	qboolean		 shadowless;   /* casts_shadow is off, false unless enabled */
	/* A material of its own file: base 0. A multiple of another's light, for the faces a map gives one: that
	 * material, whose file and maps it shares, and the multiple of its emission_luminance (OpenPBR_Derive). */
	int				 base;
	float			 emission_scale;
} openpbr_material_t;

static openpbr_material_t materials[OPENPBR_MAX_MATERIALS];
static int				  num_materials;
static SDL_Mutex		 *openpbr_mutex;
static VkDescriptorSetLayout openpbr_layout;
static VkDescriptorPool		 openpbr_pool;
static VkBuffer				 openpbr_buffer;
static VkDeviceMemory		 openpbr_memory;
static openpbr_gpu_t		*openpbr_records;
static qboolean				 openpbr_latched, openpbr_textures_ready;
/* A pipeline was built from the latched value since the last latch. */
static qboolean				 openpbr_consulted;
static unsigned				 openpbr_transmission_epoch;
static unsigned				 openpbr_emission_epoch; /* goes up whenever a material is written: one may have begun or stopped giving light */
static struct
{
	VkDescriptorSet set;
	int				frame; /* host_framecount when it was replaced */
} openpbr_resting[OPENPBR_SPARE_SETS];
static int openpbr_resting_first, openpbr_resting_count;

VkDescriptorSetLayout OpenPBR_SetLayout (void)
{
	return openpbr_layout;
}

qboolean OpenPBR_Active (void)
{
	return openpbr_latched && openpbr_layout && openpbr_textures_ready;
}

qboolean OpenPBR_PipelineVariants (void)
{
	openpbr_consulted = true;
	return OpenPBR_Active ();
}

void OpenPBR_LatchPipelines (void)
{
	openpbr_latched = r_openpbr.value > 0 && openpbr_layout != VK_NULL_HANDLE;
	openpbr_consulted = false;
}

static void OpenPBR_WriteRecord (int index)
{
	openpbr_material_t *m = &materials[index];
	const uint32_t transmission = m->enabled ? OpenPBR_TransmissionWord (&m->params, m->orm_map != NULL) : 0;
	if (OpenPBR_WordTransmits (transmission) != OpenPBR_WordTransmits (m->transmission)) ++openpbr_transmission_epoch;
	m->transmission = transmission;
	/* What blocks light is part of the extracted geometry as much as what tints it: the same epoch tells of both. */
	const qboolean shadowless = m->enabled && m->params.casts_shadow < 0.5f;
	if (shadowless != m->shadowless) ++openpbr_transmission_epoch;
	m->shadowless = shadowless;
	++openpbr_emission_epoch;
	if (!openpbr_records) return;
	uint32_t flags = (m->enabled ? OPENPBR_FLAG_ENABLED : 0) | (m->normal_map ? OPENPBR_FLAG_NORMAL_MAP : 0) |
		(m->orm_map ? OPENPBR_FLAG_ORM_MAP : 0) | (m->params.height_map[0] ? OPENPBR_FLAG_HEIGHT_MAP : 0);
	openpbr_gpu_t record;
	const float steps = r_openpbr_parallax.value > 0 ? r_openpbr_parallax_steps.value : 0;
	const float shadow_radiance = r_openpbr_parallax.value > 0 ? r_openpbr_parallax_shadow_radiance.value : 0;
	OpenPBR_Pack (&m->params, flags, r_openpbr_ambient_specular.value, steps, shadow_radiance, &record);
	/* Frames in flight read this record; a torn update only shows for a frame. */
	memcpy (&openpbr_records[index], &record, sizeof (record));
}

static void OpenPBR_WriteSet (int index)
{
	openpbr_material_t *m = &materials[index];
	if (!m->set || !whitetexture) return;
	const VkSampler sampler = vid_anisotropic.value ? vulkan_globals.linear_aniso_sampler_lod_bias : vulkan_globals.linear_sampler_lod_bias;
	VkDescriptorBufferInfo buffer = {openpbr_buffer, (VkDeviceSize)index * sizeof (openpbr_gpu_t), sizeof (openpbr_gpu_t)};
	VkDescriptorImageInfo  images[2] = {
		 {sampler, (m->normal_map ? m->normal_map : whitetexture)->image_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		 {sampler, (m->orm_map ? m->orm_map : whitetexture)->image_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
	m->written_views[0] = images[0].imageView;
	m->written_views[1] = images[1].imageView;
	VkWriteDescriptorSet writes[2] = {
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = m->set, .dstBinding = 0, .descriptorCount = 1,
		 .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &buffer},
		{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = m->set, .dstBinding = 1, .descriptorCount = 2,
		 .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = images}};
	vkUpdateDescriptorSets (vulkan_globals.device, 2, writes, 0, NULL);
}

static qboolean OpenPBR_AllocateSet (int index)
{
	if (materials[index].set) return true;
	if (!openpbr_pool || !openpbr_layout) return false;
	/* One that was replaced long enough ago before a new one. */
	if (openpbr_resting_count && host_framecount - openpbr_resting[openpbr_resting_first].frame >= OPENPBR_SET_REST_FRAMES)
	{
		materials[index].set = openpbr_resting[openpbr_resting_first].set;
		openpbr_resting_first = (openpbr_resting_first + 1) % OPENPBR_SPARE_SETS;
		--openpbr_resting_count;
		return true;
	}
	VkDescriptorSetAllocateInfo info = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = openpbr_pool, .descriptorSetCount = 1, .pSetLayouts = &openpbr_layout};
	return vkAllocateDescriptorSets (vulkan_globals.device, &info, &materials[index].set) == VK_SUCCESS;
}

/* A map never belongs to a model: several models can share one material. */
static gltexture_t *OpenPBR_LoadMap (const char *path)
{
	if (!path[0]) return NULL;
	/* A material written out for every surface names a file of its own with the same contents: those are one image. */
	gltexture_t *shared = TexMgr_LoadImageFile (NULL, path, path, 0, TEXPREF_MIPMAP | TEXPREF_PERSIST | TEXPREF_OVERWRITE);
	if (shared) return shared;
	int			   width, height;
	enum srcformat format = SRC_RGBA;
	byte		  *data = Image_LoadImage (path, &width, &height, &format, 0);
	if (!data)
	{
		Con_Warning ("OpenPBR: map \"%s\" not found\n", path);
		return NULL;
	}
	gltexture_t *texture = TexMgr_LoadImage (NULL, path, width, height, format, data, path, 0, TEXPREF_MIPMAP | TEXPREF_PERSIST | TEXPREF_OVERWRITE);
	Mem_Free (data);
	return texture;
}

/* The renderer has one packed ORM sampler; MaterialX and USD exports usually
 * keep occlusion, roughness and metalness in separate pictures, each value in
 * one channel. Pack them here, using the shader's constant for a channel that
 * has no picture. */
typedef struct
{
	const char *path;
	int			channel; /* 0 red to 3 alpha */
} openpbr_source_t;
typedef struct
{
	byte		  *pixels;
	int			   width, height, channel;
	enum srcformat format;
} openpbr_picture_t;

static qboolean OpenPBR_LoadPicture (openpbr_source_t source, openpbr_picture_t *picture)
{
	memset (picture, 0, sizeof (*picture));
	if (!source.path || !source.path[0]) return false;
	picture->format = SRC_RGBA;
	picture->channel = CLAMP (0, source.channel, 3);
	picture->pixels = Image_LoadImage (source.path, &picture->width, &picture->height, &picture->format, 0);
	if (picture->pixels && picture->format != SRC_RGBA)
	{
		Con_Warning ("OpenPBR: map \"%s\" is not 8-bit RGBA and is not packed\n", source.path);
		Mem_Free (picture->pixels);
		picture->pixels = NULL;
	}
	else if (!picture->pixels) Con_Warning ("OpenPBR: map \"%s\" not found\n", source.path);
	return picture->pixels != NULL;
}

/* A picture's channel at a pixel of a picture of another size, 0..255; fallback when there is no picture. */
static byte OpenPBR_PictureSample (const openpbr_picture_t *picture, int x, int y, int out_width, int out_height, byte fallback)
{
	if (!picture->pixels || picture->width < 1 || picture->height < 1) return fallback;
	const int sx = out_width > 1 ? (int)((long long)x * picture->width / out_width) : 0;
	const int sy = out_height > 1 ? (int)((long long)y * picture->height / out_height) : 0;
	return picture->pixels[((size_t)sy * picture->width + (size_t)sx) * 4 + picture->channel];
}

/* Pack the maps the model needs into the one ORM sampler: occlusion,
 * roughness and metalness in RGB, and the parallax height in alpha. An ORM
 * picture fills the channels no picture of their own covers. */
static gltexture_t *OpenPBR_LoadPackedMaps (int index, const char *orm_path, openpbr_source_t occlusion_source,
	openpbr_source_t roughness_source, openpbr_source_t metalness_source, openpbr_source_t height_source)
{
	const qboolean has_orm = orm_path && orm_path[0];
	const qboolean has_own = (occlusion_source.path && occlusion_source.path[0]) || (roughness_source.path && roughness_source.path[0]) ||
		(metalness_source.path && metalness_source.path[0]) || (height_source.path && height_source.path[0]);
	if (!has_orm && !has_own) return NULL;
	if (has_orm && !has_own) return OpenPBR_LoadMap (orm_path);
	openpbr_picture_t orm, occlusion, roughness, metalness, height;
	OpenPBR_LoadPicture ((openpbr_source_t){orm_path, 0}, &orm);
	OpenPBR_LoadPicture (occlusion_source, &occlusion);
	OpenPBR_LoadPicture (roughness_source, &roughness);
	OpenPBR_LoadPicture (metalness_source, &metalness);
	OpenPBR_LoadPicture (height_source, &height);
	/* The packed picture is as large as the first there is. */
	const openpbr_picture_t *pictures[] = {&orm, &roughness, &metalness, &occlusion, &height};
	int width = 0, height_pixels = 0;
	for (size_t i = 0; i < countof (pictures) && !width; ++i)
		if (pictures[i]->pixels) { width = pictures[i]->width; height_pixels = pictures[i]->height; }
	byte *packed = width ? malloc ((size_t)width * (size_t)height_pixels * 4) : NULL;
	gltexture_t *texture = NULL;
	if (packed)
	{
		for (int y = 0; y < height_pixels; ++y) for (int x = 0; x < width; ++x)
		{
			byte *pixel = packed + ((size_t)y * width + (size_t)x) * 4;
			for (int c = 0; c < 3; ++c)
			{
				const openpbr_picture_t *own = c == 0 ? &occlusion : c == 1 ? &roughness : &metalness;
				orm.channel = c;
				pixel[c] = own->pixels ? OpenPBR_PictureSample (own, x, y, width, height_pixels, 255) :
					OpenPBR_PictureSample (&orm, x, y, width, height_pixels, 255);
			}
			pixel[3] = OpenPBR_PictureSample (&height, x, y, width, height_pixels, 255);
		}
		char name[64];
		q_snprintf (name, sizeof (name), "openpbr_maps_%d", index);
		texture = TexMgr_LoadImage (NULL, name, width, height_pixels, SRC_RGBA, packed, name, 0, TEXPREF_MIPMAP | TEXPREF_PERSIST | TEXPREF_OVERWRITE);
	}
	for (size_t i = 0; i < countof (pictures); ++i) Mem_Free (pictures[i]->pixels);
	free (packed);
	return texture;
}
static void OpenPBR_ParseWarning (int line, const char *text, void *user)
{
	Con_Warning ("OpenPBR: %s.openpbr line %d ignored: %s\n", (const char *)user, line, text);
}

/* The default material: legacy shading, or the cvars' dielectric specular. */
static void OpenPBR_UpdateDefault (void)
{
	openpbr_material_t *m = &materials[0];
	OpenPBR_Defaults (&m->params);
	m->enabled = r_openpbr_default_specular.value > 0;
	m->params.specular_weight = CLAMP (0.0f, r_openpbr_default_specular.value, 1.0f);
	m->params.specular_roughness = CLAMP (0.0f, r_openpbr_default_roughness.value, 1.0f);
	OpenPBR_WriteRecord (0);
}

/* A multiple of a material's light is that material with its emission_luminance multiplied, and its maps.
 * It is written anew whenever the material is. Caller holds the mutex. */
static void OpenPBR_Derive (int index)
{
	openpbr_material_t		  *m = &materials[index];
	const openpbr_material_t *b = &materials[m->base];
	m->params = b->params;
	m->params.emission_luminance *= m->emission_scale;
	m->normal_map = b->normal_map;
	m->orm_map = b->orm_map;
	m->enabled = b->enabled;
	OpenPBR_WriteRecord (index);
	OpenPBR_WriteSet (index);
}
static void OpenPBR_DeriveFrom (int base)
{
	if (base <= 0) return;
	for (int i = 1; i < num_materials; ++i)
		if (materials[i].base == base) OpenPBR_Derive (i);
}

/* Reads materials[index].path. False leaves the record untouched. */
static qboolean OpenPBR_LoadFile (int index)
{
	openpbr_material_t *m = &materials[index];
	if (m->base)
	{
		OpenPBR_Derive (index);
		return true;
	}
	char				file[2 * OPENPBR_PATH_LENGTH + 16];
	q_snprintf (file, sizeof (file), "%s.openpbr", m->path);
	char *text = (char *)COM_LoadFile (file, NULL);
	/* Otherwise a MaterialX document or a USD layer of the same name. */
	static const char *const others[] = {"mtlx", "usda", "usdc", "usd"};
	const char *kind = NULL;
	for (size_t i = 0; i < countof (others) && !text; ++i)
	{
		q_snprintf (file, sizeof (file), "%s.%s", m->path, others[i]);
		if ((text = (char *)COM_LoadFile (file, NULL))) kind = others[i];
	}
	if (!text) return false;
	const size_t length = (size_t)com_filesize;
	materialx_maps_t maps = {0};
	if (kind && !strcmp (kind, "mtlx"))
	{
		if (!MaterialX_Parse (text, strlen (text), m->path, &m->params, &maps, NULL, NULL))
		{ Mem_Free (text); return false; }
	}
	else if (kind)
	{
		char error[256];
		if (!UsdMaterial_Parse (text, length, file, &m->params, &maps, error, sizeof (error)))
		{
			Con_Warning ("OpenPBR: %s: %s\n", file, error);
			Mem_Free (text);
			return false;
		}
	}
	else
	{
		OpenPBR_Defaults (&m->params);
		OpenPBR_Parse (&m->params, text, OpenPBR_ParseWarning, m->path);
	}
	Mem_Free (text);
	m->enabled = true;
	m->normal_map = OpenPBR_LoadMap (m->params.normal_map);
	const openpbr_source_t none = {NULL, 0};
	m->orm_map = kind ?
		OpenPBR_LoadPackedMaps (index, NULL, (openpbr_source_t){maps.occlusion, maps.occlusion_channel},
			(openpbr_source_t){maps.roughness, maps.roughness_channel}, (openpbr_source_t){maps.metalness, maps.metalness_channel},
			(openpbr_source_t){maps.displacement, maps.displacement_channel}) :
		OpenPBR_LoadPackedMaps (index, m->params.orm_map, none, none, none, (openpbr_source_t){m->params.height_map, 0});
	OpenPBR_WriteRecord (index);
	OpenPBR_WriteSet (index);
	OpenPBR_DeriveFrom (index);
	return true;
}

/* A MaterialX export is often named after the set, while the colour image
 * carries a _Color or _Diffuse suffix. Try the set's own name too. */
static qboolean OpenPBR_ColorStem (const char *path, char *out, size_t size)
{
	static const char *const suffixes[] = {"_color", "_colour", "_diffuse", "_diff", "_albedo", "_basecolor", "_base_color", "_col"};
	const char *slash = strrchr (path, '/');
	const char *leaf = slash ? slash + 1 : path;
	const size_t leaf_length = strlen (leaf);
	for (size_t i = 0; i < sizeof (suffixes) / sizeof (suffixes[0]); ++i)
	{
		const size_t suffix = strlen (suffixes[i]);
		if (leaf_length <= suffix) continue;
		bool same = true;
		for (size_t j = 0; j < suffix && same; ++j)
			same = tolower ((unsigned char)leaf[leaf_length - suffix + j]) == suffixes[i][j];
		if (!same) continue;
		const size_t length = leaf_length - suffix, prefix = slash ? (size_t)(leaf - path) : 0;
		if (prefix + length >= size) return false;
		memcpy (out, path, prefix + length); out[prefix + length] = 0;
		return true;
	}
	return false;
}
static qboolean OpenPBR_HasFile (const char *path)
{
	char file[2 * OPENPBR_PATH_LENGTH + 16];
	q_snprintf (file, sizeof (file), "%s.openpbr", path);
	if (COM_FileExists (file, NULL)) return true;
	static const char *const others[] = {"mtlx", "usda", "usdc", "usd"};
	for (size_t i = 0; i < countof (others); ++i)
	{
		q_snprintf (file, sizeof (file), "%s.%s", path, others[i]);
		if (COM_FileExists (file, NULL)) return true;
	}
	return false;
}
qboolean OpenPBR_ApplyOpacity (byte *pixels, int width, int height, const char *opacity, int channel, unsigned int min_path_id, qboolean *holes)
{
	int			   mask_width, mask_height;
	enum srcformat format = SRC_RGBA;
	qboolean	   any = false;
	if (holes)
		*holes = false;
	byte *mask = Image_LoadImage (opacity, &mask_width, &mask_height, &format, min_path_id);
	const qboolean read = mask && format == SRC_RGBA && mask_width > 0 && mask_height > 0;
	if (read)
	{
		const int c = CLAMP (0, channel, 3);
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++)
			{
				const size_t sx = (size_t)((long long)x * mask_width / width), sy = (size_t)((long long)y * mask_height / height);
				const byte	 alpha = mask[(sy * mask_width + sx) * 4 + c];
				pixels[((size_t)y * width + x) * 4 + 3] = alpha;
				any |= alpha < 128;
			}
	}
	Mem_Free (mask);
	if (holes)
		*holes = any;
	return read;
}
qboolean OpenPBR_MaterialPictures (const char *path, char *colour, size_t colour_size, char *opacity, size_t opacity_size, int *opacity_channel)
{
	static const char *const kinds[] = {"openpbr", "mtlx", "usda", "usdc", "usd"};
	if (!path || !colour || !colour_size || !opacity || !opacity_size || !opacity_channel) return false;
	colour[0] = opacity[0] = 0;
	*opacity_channel = 0;
	for (size_t i = 0; i < countof (kinds); ++i)
	{
		char file[2 * OPENPBR_PATH_LENGTH + 16];
		q_snprintf (file, sizeof (file), "%s.%s", path, kinds[i]);
		if (i == 0)
		{
			if (COM_FileExists (file, NULL)) return false;
			continue;
		}
		char *text = (char *)COM_LoadFile (file, NULL);
		if (!text) continue;
		const size_t		length = (size_t)com_filesize;
		openpbr_params_t	params;
		materialx_maps_t	maps;
		const qboolean		parsed = i == 1 ? MaterialX_Parse (text, strlen (text), path, &params, &maps, NULL, NULL)
										  : UsdMaterial_Parse (text, length, file, &params, &maps, NULL, 0);
		Mem_Free (text);
		/* The first file there is the material, read or not, as OpenPBR_LoadFile has it. */
		if (!parsed || !maps.base_color[0]) return false;
		q_strlcpy (colour, maps.base_color, colour_size);
		q_strlcpy (opacity, maps.opacity, opacity_size);
		*opacity_channel = maps.opacity_channel;
		return true;
	}
	return false;
}

/* Caller holds the mutex. 0 when no file exists for the path. */
static int OpenPBR_FindOrLoad (const char *path)
{
	char actual[2 * OPENPBR_PATH_LENGTH];
	q_strlcpy (actual, path, sizeof (actual));
	if (!OpenPBR_HasFile (actual))
	{
		char stem[2 * OPENPBR_PATH_LENGTH];
		if (!OpenPBR_ColorStem (actual, stem, sizeof (stem)) || !OpenPBR_HasFile (stem)) return 0;
		q_strlcpy (actual, stem, sizeof (actual));
	}
	for (int i = 1; i < num_materials; ++i)
		if (!strcmp (materials[i].path, actual)) return i;
	if (num_materials >= OPENPBR_MAX_MATERIALS)
	{
		Con_Warning ("OpenPBR: material table full, \"%s\" uses the default\n", actual);
		return 0;
	}
	const int index = num_materials;
	openpbr_material_t *m = &materials[index];
	memset (m, 0, sizeof (*m));
	q_strlcpy (m->path, actual, sizeof (m->path));
	if (!OpenPBR_AllocateSet (index) || !OpenPBR_LoadFile (index))
	{
		/* Keep the set for the next material that takes this slot. */
		VkDescriptorSet set = m->set;
		memset (m, 0, sizeof (*m));
		m->set = set;
		return 0;
	}
	++num_materials;
	Con_DPrintf ("OpenPBR: loaded %s\n", path);
	return index;
}

void OpenPBR_AssignTexture (gltexture_t *texture)
{
	if (!texture) return;
	texture->openpbr = 0;
	/* Only surfaces of models carry materials: no pics, lightmaps or masks. */
	if (!openpbr_textures_ready || !texture->owner || texture->source_format == SRC_LIGHTMAP ||
		(texture->flags & (TEXPREF_WARPIMAGE | TEXPREF_FULLBRIGHT)) || OpenPBR_IsAuxiliaryTexture (texture->name))
		return;
	char candidates[2][2 * OPENPBR_PATH_LENGTH];
	const int count = OpenPBR_TextureCandidates (texture->name, candidates);
	SDL_LockMutex (openpbr_mutex);
	for (int i = 0; i < count && !texture->openpbr; ++i)
		texture->openpbr = (unsigned short)OpenPBR_FindOrLoad (candidates[i]);
	SDL_UnlockMutex (openpbr_mutex);
}

VkDescriptorSet OpenPBR_TextureSet (const gltexture_t *texture)
{
	const unsigned index = texture ? texture->openpbr : 0;
	/* A slot is published only after its set is written. */
	return materials[index < (unsigned)num_materials ? index : 0].set;
}

VkDescriptorSet OpenPBR_TextureSetScaled (const gltexture_t *texture, float scale)
{
	const unsigned base = texture ? texture->openpbr : 0;
	if (!base || base >= (unsigned)num_materials || scale == 1.0f || !(scale > 0) || !isfinite (scale) || !openpbr_textures_ready)
		return OpenPBR_TextureSet (texture);
	SDL_LockMutex (openpbr_mutex);
	int found = 0;
	for (int i = 1; i < num_materials && !found; ++i)
		if (materials[i].base == (int)base && materials[i].emission_scale == scale) found = i;
	/* The first draw of such a face makes its material, as a texture's own is made where the texture is. */
	if (!found && !materials[base].base && num_materials < OPENPBR_MAX_MATERIALS)
	{
		const int			index = num_materials;
		openpbr_material_t *m = &materials[index];
		memset (m, 0, sizeof (*m));
		q_snprintf (m->path, sizeof (m->path), "%s@%g", materials[base].path, scale);
		m->base = (int)base;
		m->emission_scale = scale;
		if (OpenPBR_AllocateSet (index))
		{
			OpenPBR_Derive (index);
			++num_materials;
			found = index;
		}
	}
	SDL_UnlockMutex (openpbr_mutex);
	return found ? materials[found].set : OpenPBR_TextureSet (texture);
}

uint32_t OpenPBR_TextureTransmission (const gltexture_t *texture)
{
	if (!texture || !OpenPBR_Active ()) return 0;
	const unsigned index = texture->openpbr;
	return index < (unsigned)num_materials ? materials[index].transmission : 0;
}

qboolean OpenPBR_TextureTransmits (const gltexture_t *texture)
{
	return OpenPBR_WordTransmits (OpenPBR_TextureTransmission (texture));
}

qboolean OpenPBR_TextureShadowless (const gltexture_t *texture)
{
	if (!texture || !OpenPBR_Active ()) return false;
	const unsigned index = texture->openpbr;
	return index < (unsigned)num_materials ? materials[index].shadowless : false;
}

unsigned OpenPBR_TransmissionEpoch (void)
{
	return openpbr_transmission_epoch;
}

qboolean OpenPBR_TextureBaseColor (const gltexture_t *texture, float color[3])
{
	if (!texture || !OpenPBR_Active ()) return false;
	const unsigned index = texture->openpbr;
	if (index >= (unsigned)num_materials || !materials[index].enabled) return false;
	const openpbr_params_t *params = &materials[index].params;
	for (int k = 0; k < 3; ++k)
		color[k] = params->base_weight * params->base_color[k];
	return true;
}

qboolean OpenPBR_TextureEmission (const gltexture_t *texture, float emission[3])
{
	if (!texture || !OpenPBR_Active ()) return false;
	const unsigned index = texture->openpbr;
	if (index >= (unsigned)num_materials || !materials[index].enabled) return false;
	const openpbr_params_t *params = &materials[index].params;
	if (!(params->emission_luminance > 0)) return false;
	for (int k = 0; k < 3; ++k)
		emission[k] = params->emission_luminance * params->emission_color[k];
	return emission[0] > 0 || emission[1] > 0 || emission[2] > 0;
}

unsigned OpenPBR_EmissionEpoch (void)
{
	return openpbr_emission_epoch;
}

qboolean OpenPBR_TextureAcoustic (const gltexture_t *texture, char said[32], qboolean *crossed, float *metal)
{
	if (!texture) return false;
	const unsigned index = texture->openpbr;
	if (!index || index >= (unsigned)num_materials || !materials[index].enabled) return false;
	const openpbr_params_t *params = &materials[index].params;
	if (said) q_strlcpy (said, params->acoustic, 32);
	if (crossed) *crossed = params->transmission_weight > 0;
	if (metal) *metal = materials[index].orm_map || params->orm_map[0] ? 0.0f : params->base_metalness;
	return true;
}

void OpenPBR_TextureMaps (const gltexture_t *texture, gltexture_t *maps[2])
{
	const unsigned index = texture ? texture->openpbr : 0;
	maps[0] = maps[1] = NULL;
	if (!index || index >= (unsigned)num_materials) return;
	maps[0] = materials[index].normal_map;
	maps[1] = materials[index].orm_map;
}

void OpenPBR_MapsChanged (void)
{
	if (!openpbr_textures_ready) return;
	SDL_LockMutex (openpbr_mutex);
	for (int i = 1; i < num_materials; ++i)
	{
		openpbr_material_t *m = &materials[i];
		if (!m->set || !whitetexture) continue;
		if ((m->normal_map ? m->normal_map : whitetexture)->image_view == m->written_views[0] &&
			(m->orm_map ? m->orm_map : whitetexture)->image_view == m->written_views[1])
			continue;
		/* The frame before this one may still be drawing with the set: it is left as it is, and the material gets
		 * another. Only without one to be had is it rewritten where it is, as a reload does. */
		const VkDescriptorSet old = m->set;
		m->set = VK_NULL_HANDLE;
		if (openpbr_resting_count < OPENPBR_SPARE_SETS && OpenPBR_AllocateSet (i))
		{
			const int slot = (openpbr_resting_first + openpbr_resting_count++) % OPENPBR_SPARE_SETS;
			openpbr_resting[slot].set = old;
			openpbr_resting[slot].frame = host_framecount;
		}
		else
			m->set = old;
		OpenPBR_WriteSet (i);
	}
	SDL_UnlockMutex (openpbr_mutex);
}

void OpenPBR_RefreshDescriptors (void)
{
	if (!openpbr_textures_ready) return;
	SDL_LockMutex (openpbr_mutex);
	for (int i = 0; i < num_materials; ++i)
		OpenPBR_WriteSet (i);
	SDL_UnlockMutex (openpbr_mutex);
}

void OpenPBR_InitTextures (void)
{
	if (!openpbr_layout || openpbr_textures_ready) return;
	SDL_LockMutex (openpbr_mutex);
	memset (&materials[0], 0, sizeof (materials[0]));
	if (OpenPBR_AllocateSet (0))
	{
		num_materials = 1;
		OpenPBR_UpdateDefault ();
		OpenPBR_WriteSet (0);
		openpbr_textures_ready = true;
	}
	else
		Con_Warning ("OpenPBR: no descriptor set for the default material; r_openpbr is unavailable\n");
	SDL_UnlockMutex (openpbr_mutex);
}

void OpenPBR_CreateDeviceObjects (void)
{
	if (openpbr_layout) return;
	if (!openpbr_mutex) openpbr_mutex = SDL_CreateMutex ();
	VkPhysicalDeviceProperties properties;
	vkGetPhysicalDeviceProperties (GL_RadiancePhysicalDevice (), &properties);
	/* The receiver forward layouts already use seven sets. */
	if (properties.limits.maxBoundDescriptorSets < 8) return;
	const VkDevice device = vulkan_globals.device;
	VkDescriptorSetLayoutBinding bindings[3] = {
		{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
		{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
		{2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
	VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = bindings};
	VkDescriptorPoolSize sizes[2] = {
		{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, OPENPBR_MAX_MATERIALS + OPENPBR_SPARE_SETS},
		{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * (OPENPBR_MAX_MATERIALS + OPENPBR_SPARE_SETS)}};
	VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
											.maxSets = OPENPBR_MAX_MATERIALS + OPENPBR_SPARE_SETS,
											.poolSizeCount = 2,
											.pPoolSizes = sizes};
	VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof (openpbr_gpu_t) * OPENPBR_MAX_MATERIALS,
									  .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
	void *mapped = NULL;
	if (vkCreateDescriptorSetLayout (device, &layout_info, NULL, &openpbr_layout) != VK_SUCCESS ||
		vkCreateDescriptorPool (device, &pool_info, NULL, &openpbr_pool) != VK_SUCCESS ||
		vkCreateBuffer (device, &buffer_info, NULL, &openpbr_buffer) != VK_SUCCESS)
		goto fail;
	VkMemoryRequirements requirements;
	vkGetBufferMemoryRequirements (device, openpbr_buffer, &requirements);
	VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size,
		.memoryTypeIndex = GL_MemoryTypeFromProperties (
			requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
	if (vkAllocateMemory (device, &allocate, NULL, &openpbr_memory) != VK_SUCCESS ||
		vkBindBufferMemory (device, openpbr_buffer, openpbr_memory, 0) != VK_SUCCESS ||
		vkMapMemory (device, openpbr_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
		goto fail;
	openpbr_records = (openpbr_gpu_t *)mapped;
	memset (openpbr_records, 0, sizeof (openpbr_gpu_t) * OPENPBR_MAX_MATERIALS);
	GL_SetObjectName ((uint64_t)openpbr_layout, VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, "OpenPBR material");
	GL_SetObjectName ((uint64_t)openpbr_buffer, VK_OBJECT_TYPE_BUFFER, "OpenPBR materials");
	return;
fail:
	Con_Warning ("OpenPBR: could not create device objects; r_openpbr is unavailable\n");
	OpenPBR_DestroyDeviceObjects ();
}

void OpenPBR_DestroyDeviceObjects (void)
{
	const VkDevice device = vulkan_globals.device;
	openpbr_textures_ready = false; openpbr_latched = false;
	openpbr_records = NULL;
	num_materials = 0;
	memset (materials, 0, sizeof (materials));
	openpbr_resting_first = openpbr_resting_count = 0;
	if (openpbr_buffer) vkDestroyBuffer (device, openpbr_buffer, NULL);
	if (openpbr_memory) vkFreeMemory (device, openpbr_memory, NULL);
	if (openpbr_pool) vkDestroyDescriptorPool (device, openpbr_pool, NULL);
	if (openpbr_layout) vkDestroyDescriptorSetLayout (device, openpbr_layout, NULL);
	openpbr_buffer = VK_NULL_HANDLE; openpbr_memory = VK_NULL_HANDLE; openpbr_pool = VK_NULL_HANDLE; openpbr_layout = VK_NULL_HANDLE;
}

/*
================================================================================

	CVARS AND COMMANDS

================================================================================
*/

static void OpenPBR_Changed_f (cvar_t *var)
{
	/* The shader variants are chosen when pipelines are built. */
	if (!openpbr_layout)
	{
		if (var->value > 0 && host_initialized) Con_Printf ("r_openpbr: this device cannot bind the material descriptor set\n");
		return;
	}
	if ((var->value > 0) == openpbr_latched) return;
	/* Nothing compiled from the old value yet: no pipeline needs replacing. */
	if (!openpbr_consulted) OpenPBR_LatchPipelines ();
	else Cbuf_AddText ("openpbr_apply\n");
}

static void OpenPBR_DefaultChanged_f (cvar_t *var)
{
	(void)var;
	if (!openpbr_textures_ready) return;
	SDL_LockMutex (openpbr_mutex);
	OpenPBR_UpdateDefault ();
	SDL_UnlockMutex (openpbr_mutex);
}

static void OpenPBR_AmbientChanged_f (cvar_t *var)
{
	(void)var;
	if (!openpbr_textures_ready) return;
	SDL_LockMutex (openpbr_mutex);
	for (int i = 0; i < num_materials; ++i)
		OpenPBR_WriteRecord (i);
	SDL_UnlockMutex (openpbr_mutex);
}

static void OpenPBR_Apply_f (void)
{
	if ((r_openpbr.value > 0) == openpbr_latched) return;
	if (!openpbr_consulted) { OpenPBR_LatchPipelines (); return; }
	/* Rebuilds every pipeline; OpenPBR_LatchPipelines runs on the way. */
	VID_Restart (false);
	Con_Printf ("OpenPBR materials %s\n", OpenPBR_Active () ? "enabled" : "disabled");
}

static int OpenPBR_FindByName (const char *name)
{
	if (!strcmp (name, "*") || !q_strcasecmp (name, "default")) return 0;
	for (int i = 1; i < num_materials; ++i)
		if (!q_strcasecmp (materials[i].path, name)) return i;
	/* Otherwise the only material whose path ends with the name. */
	int found = -1;
	const size_t length = strlen (name);
	for (int i = 1; i < num_materials; ++i)
	{
		const size_t path = strlen (materials[i].path);
		if (path >= length && !q_strcasecmp (materials[i].path + path - length, name))
		{
			if (found >= 0) return -1;
			found = i;
		}
	}
	return found;
}

static void OpenPBR_List_f (void)
{
	Con_Printf ("r_openpbr %d (%s), %d material file%s\n", (int)r_openpbr.value, OpenPBR_Active () ? "active" : "inactive", q_max (num_materials - 1, 0),
				num_materials == 2 ? "" : "s");
	for (int i = 1; i < num_materials; ++i)
		Con_Printf ("  %s%s%s\n", materials[i].path, materials[i].normal_map ? " [normal]" : "", materials[i].orm_map ? " [orm]" : "");
	if (Cmd_Argc () > 1)
	{
		const int index = OpenPBR_FindByName (Cmd_Argv (1));
		if (index < 0) { Con_Printf ("No single material matches \"%s\"\n", Cmd_Argv (1)); return; }
		char text[4096];
		OpenPBR_Format (&materials[index].params, text, sizeof (text));
		Con_Printf ("%s:\n%s", index ? materials[index].path : "default", text[0] ? text : "(all parameters at their defaults)\n");
	}
}

/* openpbr_set <material|*> <parameter> <value...>: a live edit, not saved. */
static void OpenPBR_Set_f (void)
{
	if (Cmd_Argc () < 4)
	{
		Con_Printf ("usage: openpbr_set <material|default> <parameter> <value...>\n");
		return;
	}
	if (!openpbr_textures_ready) return;
	SDL_LockMutex (openpbr_mutex);
	const int index = OpenPBR_FindByName (Cmd_Argv (1));
	char	  values[256] = "";
	for (int i = 3; i < Cmd_Argc (); ++i)
	{
		q_strlcat (values, Cmd_Argv (i), sizeof (values));
		q_strlcat (values, " ", sizeof (values));
	}
	if (index < 0)
		Con_Printf ("No single material matches \"%s\"; see openpbr_list\n", Cmd_Argv (1));
	else if (!strcmp (Cmd_Argv (2), "normal_map") || !strcmp (Cmd_Argv (2), "orm_map"))
		Con_Printf ("Maps come from the material file; edit it and run openpbr_reload\n");
	else if (!OpenPBR_SetParam (&materials[index].params, Cmd_Argv (2), values))
		Con_Printf ("Unknown parameter or bad value: %s %s\n", Cmd_Argv (2), values);
	else
	{
		materials[index].enabled = true;
		OpenPBR_WriteRecord (index);
		OpenPBR_DeriveFrom (index);
	}
	SDL_UnlockMutex (openpbr_mutex);
}

/* Re-reads every loaded file, then looks again for files of textures that had
 * none. Maps are rebound, so nothing may be rendering with the old sets. */
void OpenPBR_MaterialFiles (int index, void (*found) (const char *path, qboolean picture, void *user), void *user)
{
	if (!found || !openpbr_mutex) return;
	SDL_LockMutex (openpbr_mutex);
	if (index > 0 && index < num_materials)
	{
		const openpbr_material_t *m = &materials[materials[index].base > 0 ? materials[index].base : index];
		static const char *const kinds[] = {"openpbr", "mtlx", "usda", "usdc", "usd"};
		char file[2 * OPENPBR_PATH_LENGTH + 16];
		for (size_t i = 0; i < countof (kinds); ++i)
		{
			q_snprintf (file, sizeof (file), "%s.%s", m->path, kinds[i]);
			if (COM_FileExists (file, NULL))
			{
				found (file, false, user);
				break;
			}
		}
		const char *const pictures[] = {m->params.normal_map, m->params.orm_map, m->params.height_map};
		for (size_t i = 0; i < countof (pictures); ++i)
			if (pictures[i][0]) found (pictures[i], true, user);
		/* A MaterialX or USD material's maps are its own pictures: what was loaded for them says which. */
		const gltexture_t *const maps[] = {m->normal_map, m->orm_map};
		for (size_t i = 0; i < countof (maps); ++i)
			if (maps[i] && maps[i]->source_file[0]) found (maps[i]->source_file, true, user);
	}
	SDL_UnlockMutex (openpbr_mutex);
}

qboolean OpenPBR_ReloadMaterial (int index)
{
	if (!openpbr_textures_ready || index <= 0) return false;
	GL_WaitForDeviceIdle ();
	SDL_LockMutex (openpbr_mutex);
	qboolean reloaded = false;
	if (index < num_materials)
	{
		const int base = materials[index].base > 0 ? materials[index].base : index;
		reloaded = OpenPBR_LoadFile (base); /* and the multiples of its light (OpenPBR_DeriveFrom) */
	}
	SDL_UnlockMutex (openpbr_mutex);
	return reloaded;
}

static void OpenPBR_Reload_f (void)
{
	if (!openpbr_textures_ready) return;
	GL_WaitForDeviceIdle ();
	SDL_LockMutex (openpbr_mutex);
	int reloaded = 0;
	for (int i = 1; i < num_materials; ++i)
		reloaded += OpenPBR_LoadFile (i) ? 1 : 0;
	OpenPBR_UpdateDefault ();
	SDL_UnlockMutex (openpbr_mutex);
	const int before = num_materials;
	TexMgr_AssignOpenPBR ();
	Con_Printf ("OpenPBR: %d material%s reloaded, %d new\n", reloaded, reloaded == 1 ? "" : "s", num_materials - before);
}

void OpenPBR_Init (void)
{
	Cvar_RegisterVariable (&r_openpbr);
	Cvar_SetCallback (&r_openpbr, OpenPBR_Changed_f);
	Cvar_RegisterVariable (&r_openpbr_default_specular);
	Cvar_SetCallback (&r_openpbr_default_specular, OpenPBR_DefaultChanged_f);
	Cvar_RegisterVariable (&r_openpbr_default_roughness);
	Cvar_SetCallback (&r_openpbr_default_roughness, OpenPBR_DefaultChanged_f);
	Cvar_RegisterVariable (&r_openpbr_ambient_specular);
	Cvar_RegisterVariable (&r_openpbr_parallax);
	Cvar_RegisterVariable (&r_openpbr_parallax_steps);
	Cvar_RegisterVariable (&r_openpbr_parallax_shadow_radiance);
	Cvar_SetCallback (&r_openpbr_parallax, OpenPBR_AmbientChanged_f);
	Cvar_SetCallback (&r_openpbr_parallax_steps, OpenPBR_AmbientChanged_f);
	Cvar_SetCallback (&r_openpbr_parallax_shadow_radiance, OpenPBR_AmbientChanged_f);
	Cvar_SetCallback (&r_openpbr_ambient_specular, OpenPBR_AmbientChanged_f);
	Cmd_AddCommand ("openpbr_apply", OpenPBR_Apply_f);
	Cmd_AddCommand ("openpbr_list", OpenPBR_List_f);
	Cmd_AddCommand ("openpbr_set", OpenPBR_Set_f);
	Cmd_AddCommand ("openpbr_reload", OpenPBR_Reload_f);
}
