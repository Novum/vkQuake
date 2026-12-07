/* Quake texture-source adapter for the radiance material atlas. Include
 * quakedef.h before this header for texture_t, gltexture_t and entity_t. */
#ifndef QUIVER_RADIANCE_MATERIALS_QUAKE_H
#define QUIVER_RADIANCE_MATERIALS_QUAKE_H
#include "radiance_material_atlas.h"

typedef struct
{
	const texture_t *brush;
	const gltexture_t *albedo, *emission;
	int brush_frame;
	bool sky;
	/* How much of its material's light it gives (texture_t emission_scale): 0 or 1 for all of it. Faces a map
	 * gives another multiple of the same picture's light are another material. */
	float emission_scale;
	/* Survives compaction, so a skin keeps its atlas rectangle and ID when no
	 * entity uses it. Excluded from material identity. */
	bool pinned;
} radiance_quake_material_t;

typedef struct radiance_quake_materials_s
{
	radiance_quake_material_t *entries;
	size_t count, capacity;
	int brush_frame;
	struct radiance_quake_atlas_cache_s *atlas_cache;
} radiance_quake_materials_t;

/* Optional: the transmission word of a texture's material (layers_flags[3] of
 * its record; OpenPBR_TransmissionWord). NULL leaves every material opaque. */
extern uint32_t (*radiance_quake_material_transmission) (const gltexture_t *texture);
/* Optional: the light a texture's material gives of itself, linear RGB
 * (OpenPBR_TextureEmission: emission_color times emission_luminance). It
 * lights the scene where the material has no fullbright picture; a picture
 * wins, as it always has. NULL: only pictures give light. */
extern qboolean (*radiance_quake_material_emission) (const gltexture_t *texture, float emission[3]);

void RadianceQuakeMaterials_Init (radiance_quake_materials_t *materials);
void RadianceQuakeMaterials_Clear (radiance_quake_materials_t *materials);
/* Set this before extracting a brush entity; world geometry uses frame 0.
 * Like R_TextureAnimation, all nonzero values select the same alternate. */
bool RadianceQuakeMaterials_Pin (radiance_quake_materials_t *materials, const gltexture_t *albedo, const gltexture_t *emission);
/* Returns whether any pin was released. */
bool RadianceQuakeMaterials_ClearPins (radiance_quake_materials_t *materials);
void RadianceQuakeMaterials_SetBrushFrame (radiance_quake_materials_t *materials, int frame);
/* Scene extraction callbacks. IDs are stable until Clear or an explicit
 * scene compaction; UINT32_MAX means unavailable and requires fallback. */
uint32_t RadianceQuakeMaterials_Brush (const texture_t *texture, void *user);
uint32_t RadianceQuakeMaterials_Alias (const entity_t *entity, uint32_t surface,
	const gltexture_t *texture, const gltexture_t *fullbright, void *user);
/* Changes when a brush animation, skin, texture reload, fullbright setting or
 * a material's transmission or emission changes. A caller can avoid rebuilding unchanged CPU/GPU atlas snapshots. */
uint64_t RadianceQuakeMaterials_Revision (const radiance_quake_materials_t *materials);
/* Current albedo/emission images for bindless sampling; either may be NULL. */
void RadianceQuakeMaterials_Views (const radiance_quake_material_t *entry,
	const gltexture_t **albedo, const gltexture_t **emission);
/* Loads real gltexture source data and builds a transactional, bounded atlas.
 * max_layers[p] is the layer budget of page p, each bounded by
 * VkPhysicalDeviceLimits::maxImageArrayLayers; materials spill into later
 * pages when one fills. Images that cannot be read or represented cause
 * false, not synthetic colors. */
bool RadianceQuakeMaterials_BuildAtlas (const radiance_quake_materials_t *materials,
	radiance_material_atlas_t *atlas, uint32_t max_dimension,
	const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes);
/* Pack primary and alternate brush animation frames once. Ordinary selection
 * changes update only the logical material records, preserving atlas pixels.
 * Checks inactive texture revisions on every call. Inventory growth reuses
 * unchanged decoded texels from the old atlas and loads only new/reloaded
 * records. Compaction may keep unused
 * packed pixels until the next inventory rebuild. Failure preserves the prior
 * atlas/cache; Clear releases the registry-owned cache. */
bool RadianceQuakeMaterials_UpdateAtlas (radiance_quake_materials_t *materials,
	radiance_material_atlas_t *atlas, uint32_t max_dimension,
	const uint32_t max_layers[RC_ATLAS_PAGES], bool compress, size_t max_bytes, bool *pixels_changed);
/* Bindless path: builds material records and per-material average emission
 * without packing an atlas. One source image is decoded at a time. */
bool RadianceQuakeMaterials_PrepareBindless (const radiance_quake_materials_t *materials,
	radiance_material_t *records, size_t record_capacity, double (*colors)[3], size_t color_capacity,
	uint32_t max_dimension, size_t max_bytes, size_t *count_out);

#endif
