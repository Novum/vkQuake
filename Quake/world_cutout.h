/* Collision with cutouts: brushes with a '{' texture, or a material with an
 * opacity picture, that the renderer draws with holes. Where the alpha test
 * throws a pixel away, a trace goes through; where it keeps it, the trace is
 * stopped as it always was. docs/stance.md, "Cutouts", has the rules.
 *
 * Both are done after the map's own trace, and only change it where the
 * trace met a cutout's solid: a map without cutouts, and every trace that
 * meets none, is traced exactly as before. */
#ifndef QUIVER_WORLD_CUTOUT_H
#define QUIVER_WORLD_CUTOUT_H

struct cutout_world_s;
struct cutout_mask_s;
struct texture_s;
struct boxw_s;

/* A point's trace through hull 0 of a brush model, `trace` being what the
 * hull gave for it: in the model's own frame. True if it changed it. */
qboolean SV_CutoutPointTrace (qmodel_t *model, hull_t *hull, const vec3_t start, const vec3_t end, unsigned int hitcontents, trace_t *trace);
/* A box's move against a brush model entity, `trace` being what its hull
 * (and the exact box, for a box moved as it is) gave: in the world's frame,
 * as SV_ClipMoveToEntity has it. */
void SV_CutoutBoxTrace (edict_t *ent, qmodel_t *model, const vec3_t start, const vec3_t mins, const vec3_t maxs, const vec3_t end, unsigned int hitcontents, trace_t *trace);

/* For Box3D (sv_box3d.c): the holes of a brush model's pieces, `pieces`
 * being SV_BoxWorldFor's, filled in to `holes`; NULL for a model with no
 * cutouts. A body a cutout's piece makes is held by it as a box is. */
struct physb3_holes_s;
const struct physb3_holes_s *SV_CutoutHoles (qmodel_t *model, const struct boxw_s *pieces, struct physb3_holes_s *holes);
/* Whether a brush model has cutouts. */
qboolean SV_CutoutHas (qmodel_t *model);

void SV_CutoutWorldFree (struct cutout_world_s *world);
void SV_CutoutMaskFree (struct texture_s *texture);
#endif
