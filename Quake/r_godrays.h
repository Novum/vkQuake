/* God rays: the sun's light scattered toward the eye along each line of sight
 * through a thin fog, and shaded by the world as it is traced. Drawn over the
 * scene, under the smoke, as the last of the air. */
#ifndef QUIVER_R_GODRAYS_H
#define QUIVER_R_GODRAYS_H

#include "glquake.h"

void R_GodRays_Init (void);
/* Over what has been drawn, where the smoke is drawn, and before it. */
void R_GodRays_Draw (cb_context_t *cbx);
/* The renderer's resources are going: forget the pipelines built against them. */
void R_GodRays_Shutdown (void);

/* Built in gl_rmisc.c, where the render pass bindings and pipeline helpers
 * are: the pipelines need the scene's descriptor set layout, which only exists
 * once the ray-traced scene is up. */
bool R_CreateGodRayPipelines (VkDescriptorSetLayout scene_layout);
void R_DestroyGodRayPipelines (void);

#endif
