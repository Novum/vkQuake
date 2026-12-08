/* OpenPBR Surface materials for the Radiance renderer (r_openpbr).
 *
 * A material is a text file "<texture path>.openpbr" (see openpbr_material.h
 * and docs/openpbr.md). Each texture resolves its material once, when the
 * texture is created; a draw binds that material's descriptor set after the
 * sets of its pipeline layout. Textures without a file use the default
 * material, which keeps the legacy Lambert shading unless
 * r_openpbr_default_specular gives every surface a specular lobe. */
#ifndef QUIVER_OPENPBR_H
#define QUIVER_OPENPBR_H

struct gltexture_s;

void OpenPBR_Init (void); /* cvars and commands */

/* The pictures the material file beside a world texture names, for a texture
 * with no picture of its own name. path is the texture's file path without an
 * extension ("textures/walls/fence"). The material file the renderer reads
 * for it decides: a .mtlx or USD layer gives its base-colour picture, and
 * its opacity picture and channel when it has one ("" otherwise), as game
 * paths without extensions. False when that file names no base colour, or is
 * an .openpbr file. Reads files only: safe on any thread. */
qboolean OpenPBR_MaterialPictures (const char *path, char *colour, size_t colour_size, char *opacity, size_t opacity_size, int *opacity_channel);
/* Write the opacity picture's channel into an RGBA picture's alpha, stretched
 * to its size. holes, when not NULL, says whether any texel is then less than
 * half opaque. False, with the picture as it was, when the opacity picture
 * cannot be read. */
qboolean OpenPBR_ApplyOpacity (byte *pixels, int width, int height, const char *opacity, int channel, unsigned int min_path_id, qboolean *holes);
/* Device objects; the pipeline layouts of the Radiance forward passes append
 * OpenPBR_SetLayout, so create these before any of them. */
void OpenPBR_CreateDeviceObjects (void);
void OpenPBR_DestroyDeviceObjects (void);
/* After the texture manager's placeholder textures exist. */
void OpenPBR_InitTextures (void);
/* VK_NULL_HANDLE when the device cannot bind the extra set. */
VkDescriptorSetLayout OpenPBR_SetLayout (void);
/* Samples r_openpbr when every pipeline is about to be created. */
void OpenPBR_LatchPipelines (void);
/* For code that builds pipelines: true selects the OpenPBR shader variants.
 * Once asked, a change of r_openpbr rebuilds the renderer's pipelines. */
qboolean OpenPBR_PipelineVariants (void);
/* For draws: the bound pipelines read a material set. */
qboolean OpenPBR_Active (void);

/* Texture manager hooks. Assign runs where the texture was created. */
void OpenPBR_AssignTexture (struct gltexture_s *texture);
/* Samplers or image views changed: rewrite every material set. */
void OpenPBR_RefreshDescriptors (void);
/* The normal and ORM maps of a texture's material, NULL for each it has none of. Thread safe. */
void OpenPBR_TextureMaps (const struct gltexture_s *texture, struct gltexture_s *maps[2]);
/* The images of maps changed (texture streaming): materials whose maps did get new sets. Between frames only. */
void OpenPBR_MapsChanged (void);

/* For reading a model's files again when they change (model_reload.c). The files material `index` (a texture's
 * openpbr) is read from: its material file, then the pictures it names, by their names without an extension (picture
 * true). The callback must not call back into this file. */
void OpenPBR_MaterialFiles (int index, void (*found) (const char *path, qboolean picture, void *user), void *user);
/* Read material `index` again from its file, as openpbr_reload does every one. Between frames only. */
qboolean OpenPBR_ReloadMaterial (int index);

/* Never VK_NULL_HANDLE once OpenPBR_InitTextures has run. Thread safe. */
VkDescriptorSet OpenPBR_TextureSet (const struct gltexture_s *texture);
/* The same for a face that gives `scale` times its material's light (texture_t emission_scale): its material
 * with the emission_luminance multiplied, made by the first draw that asks for it. Thread safe. */
VkDescriptorSet OpenPBR_TextureSetScaled (const struct gltexture_s *texture, float scale);

/* For the ray-traced scene: OpenPBR_TransmissionWord of the texture's
 * material, zero while materials are not in use. */
uint32_t OpenPBR_TextureTransmission (const struct gltexture_s *texture);
/* Whether light crosses the texture's surfaces at all. */
qboolean OpenPBR_TextureTransmits (const struct gltexture_s *texture);
/* The material says the surface casts no shadow (casts_shadow 0). */
qboolean OpenPBR_TextureShadowless (const struct gltexture_s *texture);
/* Changes when some material starts or stops letting light through: geometry
 * extracted before then carries stale flags. */
unsigned OpenPBR_TransmissionEpoch (void);
/* The light the texture's material gives of itself, its emission_luminance
 * times its emission_color: false, and nothing written, for one that gives
 * none or while materials are not in use. */
qboolean OpenPBR_TextureEmission (const struct gltexture_s *texture, float emission[3]);
/* What the texture's material multiplies its picture by, its base_weight times
 * its base_color: false, and nothing written, for a texture with no material
 * or while materials are not in use. */
qboolean OpenPBR_TextureBaseColor (const struct gltexture_s *texture, float color[3]);
/* Changes whenever a material is written: which surfaces give light may
 * have changed. */
unsigned OpenPBR_EmissionEpoch (void);
/* For sound: what the texture's material file says of it, whether r_openpbr is on or not. False for a texture with no
 * file. `said` is the file's `acoustic` word, empty if it has none; and for a file that does not say, whether light
 * crosses the surface, which sound then does too, and how much of it is metal where no map says where. */
qboolean OpenPBR_TextureAcoustic (const struct gltexture_s *texture, char said[32], qboolean *crossed, float *metal);
#endif
