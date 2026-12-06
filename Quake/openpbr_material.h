/* OpenPBR Surface material parameters: defaults, the .openpbr text format and
 * the record the shaders read. No engine or Vulkan dependencies. */
#ifndef QUIVER_OPENPBR_MATERIAL_H
#define QUIVER_OPENPBR_MATERIAL_H
#include <stdbool.h>
#include <stdint.h>

/* Room for "textures/<map>/<material>_normal": a material's name may be 255
 * characters with folders (texture_names.h), a map's 63. */
#define OPENPBR_PATH_LENGTH 352

/* Field names are the OpenPBR Surface 1.1 parameter names. base_color defaults
 * to white instead of 0.8: it multiplies the surface's own texture. */
typedef struct openpbr_params_s
{
	float base_weight, base_color[3], base_diffuse_roughness, base_metalness;
	float specular_weight, specular_color[3], specular_roughness, specular_ior, specular_roughness_anisotropy;
	float transmission_weight, transmission_color[3], transmission_depth, transmission_scatter[3];
	float transmission_scatter_anisotropy, transmission_dispersion_scale, transmission_dispersion_abbe_number;
	float subsurface_weight, subsurface_color[3], subsurface_radius, subsurface_radius_scale[3], subsurface_scatter_anisotropy;
	float fuzz_weight, fuzz_color[3], fuzz_roughness;
	float coat_weight, coat_color[3], coat_roughness, coat_roughness_anisotropy, coat_ior, coat_darkening;
	float thin_film_weight, thin_film_thickness, thin_film_ior;
	float emission_luminance, emission_color[3];
	float geometry_opacity, geometry_thin_walled;
	/* Not OpenPBR parameters: how this renderer reads the material's maps. */
	float normal_scale, normal_directx, occlusion_strength;
	/* Parallax occlusion: how far the height map displaces the surface, in
	 * repeats of the picture, and the map's height in the alpha of orm_map. */
	float height_scale;
	/* Nor this: 0 for a surface that light passes as if it were not there, a decal or a painted overlay
	 * lying on another surface. It is still drawn and still lit. */
	float casts_shadow;
	char normal_map[OPENPBR_PATH_LENGTH]; /* tangent-space geometry_normal */
	char orm_map[OPENPBR_PATH_LENGTH];	  /* R occlusion, G specular_roughness, B base_metalness */
	char height_map[OPENPBR_PATH_LENGTH]; /* displacement; packed into orm_map's alpha */
	/* Nor this: what the surface is made of for sound, "brick", "wood", "cloth": a word the sound code knows
	 * (snd_spatial.h). Nothing in it for a surface that does not say. Kept as a path is, and as long. */
	char acoustic[OPENPBR_PATH_LENGTH];
} openpbr_params_t;

enum
{
	OPENPBR_FLAG_ENABLED = 1u,
	OPENPBR_FLAG_NORMAL_MAP = 2u,
	OPENPBR_FLAG_ORM_MAP = 4u,
	OPENPBR_FLAG_NORMAL_DIRECTX = 8u,
	OPENPBR_FLAG_HEIGHT_MAP = 16u,
};

/* std140 OpenPBRMaterial block of Shaders/openpbr_surface.glsl. */
typedef struct openpbr_gpu_s
{
	float base_color_weight[4];
	float base_specular[4];
	float specular_color_ior[4];
	float coat[4];
	float coat_color_anisotropy[4];
	float fuzz_color_weight[4];
	float fuzz_film[4];
	float emission[4];
	float subsurface[4];
	float shading[4];
	uint32_t flags[4];
	float transmission[4];		   /* rgb transmission_color, a transmission_weight */
	float transmission_scatter[4]; /* x transmission_scatter_anisotropy */
	float reserved[3][4];
} openpbr_gpu_t;
_Static_assert (sizeof (openpbr_gpu_t) == 256, "OpenPBR material record layout");

void OpenPBR_Defaults (openpbr_params_t *params);
/* One "name value..." assignment. False for an unknown name or a bad value;
 * the parameters are then unchanged. Numbers are clamped to the valid range. */
bool OpenPBR_SetParam (openpbr_params_t *params, const char *name, const char *values);
/* Text of a .openpbr file: one assignment per line, // and # start comments.
 * Lines that do not parse are reported through warn (1-based line) and skipped.
 * Returns the number of such lines. */
int OpenPBR_Parse (openpbr_params_t *params, const char *text, void (*warn) (int line, const char *text, void *user), void *user);
/* Writes "name value" lines for every parameter that differs from its default. */
int OpenPBR_Format (const openpbr_params_t *params, char *out, int size);
/* flags: OPENPBR_FLAG_*; the map flags must match the textures actually bound. */
void OpenPBR_Pack (const openpbr_params_t *params, uint32_t flags, float ambient_specular, float parallax_steps,
	float parallax_shadow_radiance, openpbr_gpu_t *out);
/* What the ray-traced scene knows of a material, where no map can be sampled:
 * bits 0-23 the colour of light crossing the surface (8 bits a channel, to be
 * multiplied by the surface's texture), bits 24-31 the share of its diffuse
 * reflection given up to transmission: what crosses, and what the sheet's own
 * colour stops of what it scatters back. Zero is an opaque material. With
 * metal_map the metalness comes from a map, and the surface is taken for a
 * dielectric: a map that makes a transmissive material a metal is unusual. */
uint32_t OpenPBR_TransmissionWord (const openpbr_params_t *params, bool metal_map);
/* True when light crosses a surface of the material at all. */
static inline bool OpenPBR_WordTransmits (uint32_t word) { return (word & 0xffffffu) != 0; }
/* Material paths (without ".openpbr") to try for a texture manager name, most
 * specific first:
 *   "maps/e1m1.bsp:wall"      -> textures/e1m1/wall, textures/wall
 *   "textures/e1m1/wall"      -> textures/e1m1/wall, textures/wall
 *   "progs/ogre.mdl:frame0"   -> progs/ogre.mdl_0
 *   "progs/sponza_00_00"      -> progs/sponza_00_00
 * '*' in a name becomes '#', as for replacement textures. Returns the count. */
int OpenPBR_TextureCandidates (const char *texture_name, char out[2][2 * OPENPBR_PATH_LENGTH]);
/* True for names of maps and masks, which never get a material of their own. */
bool OpenPBR_IsAuxiliaryTexture (const char *texture_name);
#endif
