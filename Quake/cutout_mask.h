/* What a cutout texture's alpha test keeps, for collision. No engine
 * dependencies.
 *
 * A cutout ('{' texture, or a material with an opacity picture) is drawn
 * alpha-tested, and Shaders/cutout.glsl is the test: where the texture is
 * magnified, the alpha of the four texels around a point is blended
 * (bilinearly, the texture repeating), and the point is kept where that is
 * at least CUTOUT_KEEP. Collision asks the same question of the same
 * texels, so what is seen is what is hit. (Further away the renderer uses
 * the mipmapped alpha instead, whose levels keep the share of texels that
 * pass; collision always asks as if up close, where things are touched.)
 *
 * A mask keeps each texel's alpha, for a point's question, and a table of
 * how many texels are kept in every rectangle, so that a box's question,
 * whether anything at all is kept in its outline, costs four lookups.
 */
#ifndef QUIVER_CUTOUT_MASK_H
#define QUIVER_CUTOUT_MASK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The same as CUTOUT_KEEP in Shaders/cutout.glsl. */
#define CUTOUT_MASK_KEEP 0.666f
/* The most texels a side the table of a box's question is kept at: a
 * larger picture's table counts blocks of texels, and a block is kept
 * where any texel in it is. */
#define CUTOUT_MASK_TABLE_MAX 512

typedef struct cutout_mask_s cutout_mask_t;

/* From `width` by `height` alpha values, `stride` bytes apart (4 for the
 * alpha of RGBA pixels, 1 for alpha alone), a row at a time, the row at
 * v = 0 first. NULL if out of memory or there are none. */
cutout_mask_t *CutoutMask_Build (const uint8_t *alpha, size_t stride, int width, int height);
void		   CutoutMask_Free (cutout_mask_t *mask);
int			   CutoutMask_Width (const cutout_mask_t *mask);
int			   CutoutMask_Height (const cutout_mask_t *mask);
/* Whether anything of the texture is thrown away, and whether anything is
 * kept. One with no holes is as solid as any other texture. */
bool CutoutMask_HasHoles (const cutout_mask_t *mask);
bool CutoutMask_HasKept (const cutout_mask_t *mask);
/* The blended alpha at (u, v), u and v as the shader has them: 1 is a whole
 * repeat of the texture. */
float CutoutMask_Alpha (const cutout_mask_t *mask, float u, float v);
/* Whether the point (u, v) is kept. */
bool CutoutMask_Keeps (const cutout_mask_t *mask, float u, float v);
/* Whether anything in the rectangle from (u0, v0) to (u1, v1) may be kept.
 * Never false where a point in it is kept; it may be true for a rectangle
 * that only comes within a texel of something kept. */
bool CutoutMask_KeepsAny (const cutout_mask_t *mask, float u0, float v0, float u1, float v1);
#endif
