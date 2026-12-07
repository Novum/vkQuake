/* Lens flares: what a lens makes of the bright lights in view. The sun,
 * where the sky has one; the lights the game makes as it runs, a rocket, an
 * explosion, a gun going off; the flames of the map's torches; and the
 * surfaces that give light, a lamp's face or a screen or lava. Each is
 * laid out by flare_layout.c and drawn, added to all that has been drawn. */
#include "quakedef.h"
#include "flare_layout.h"
#include "radiance_runtime.h"
#include "openpbr.h"

/* 0 for none. */
cvar_t r_lensflare = {"r_lensflare", "1", CVAR_ARCHIVE};
/* How bright they are: 1 as made, 0.5 for half. */
cvar_t r_lensflare_amount = {"r_lensflare_amount", "1", CVAR_ARCHIVE};
/* The squeeze of the lens: 1 for flares as wide as they are high, 2 for those of a lens that squeezes the picture to half its width, twice as wide. */
cvar_t r_lensflare_ratio = {"r_lensflare_ratio", "1", CVAR_ARCHIVE};
/* How much of the picture's bright part is thrown back across it, turned through the middle of the frame; and how
 * bright a thing is, as a screen is sent it, before it is. Drawn with the glow: R_Post_GhostAmount. */
cvar_t r_lensflare_ghost = {"r_lensflare_ghost", "0.3", CVAR_ARCHIVE};
cvar_t r_lensflare_ghost_threshold = {"r_lensflare_ghost_threshold", "1", CVAR_ARCHIVE};
/* How soft what is thrown back is, 0 as sharp as the picture and each 1 more half as fine; and how far it is bent as
 * a Panini picture is beside a straight one, 0 not at all and 1 fully. */
cvar_t r_lensflare_ghost_blur = {"r_lensflare_ghost_blur", "0", CVAR_ARCHIVE};
cvar_t r_lensflare_ghost_panini = {"r_lensflare_ghost_panini", "0", CVAR_ARCHIVE};

#define FLARE_MOST	10 /* the most lights that flare at once */
#define FLARE_TRIED 24 /* the most looked at for whether they are in sight */
#define FLARE_KEPT	96 /* how many lights' fading in and out is remembered */

typedef struct
{
	vec3_t at;
	float  strength;
	float  color[3];
	int	   key; /* what it is, from frame to frame */
	float  screen[2];
	qboolean sun;
} flare_light_t;

/* The surfaces that give light, as the lighting last had them: copied
 * between frames, when that list is not being made. */
#define FLARE_EMITTERS 512
static radiance_light_t flare_emitters[FLARE_EMITTERS];
static size_t			flare_emitter_count;

/* The faces of the map whose material gives light of itself (an OpenPBR
 * material with emission_luminance), for when Radiance is off: when it is on,
 * the lighting has them among its own. They are found here, by going over the
 * map's faces when the map or a material has changed. */
typedef struct
{
	vec3_t at, normal;
	float  color[3];
	float  gives; /* how bright its material is times how large it is, as the lighting counts a surface: over 256 square units */
} flare_face_t;
static flare_face_t *flare_faces;
static int			 flare_face_count, flare_face_room;
static qmodel_t		*flare_face_world;
static unsigned		 flare_face_epoch;
static double		 flare_faces_at;

static void R_Flare_FindFaces (void)
{
	flare_face_count = 0;
	flare_face_world = cl.worldmodel;
	flare_face_epoch = OpenPBR_EmissionEpoch ();
	flare_faces_at = realtime;
	if (!cl.worldmodel) return;
	for (int i = 0; i < cl.worldmodel->numsurfaces; ++i)
	{
		const msurface_t *surface = &cl.worldmodel->surfaces[i];
		if ((surface->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) || !surface->texinfo || !surface->texinfo->texture || !surface->polys || !surface->plane) continue;
		float emission[3];
		if (!OpenPBR_TextureEmission (surface->texinfo->texture->gltexture, emission)) continue;
		/* Its middle and its size: of the triangles a fan of its corners makes. */
		const glpoly_t *poly = surface->polys;
		if (poly->numverts < 3) continue;
		double area = 0, middle[3] = {0, 0, 0};
		for (int v = 1; v + 1 < poly->numverts; ++v)
		{
			vec3_t a, b, cross;
			VectorSubtract (poly->verts[v], poly->verts[0], a);
			VectorSubtract (poly->verts[v + 1], poly->verts[0], b);
			CrossProduct (a, b, cross);
			const double part = 0.5 * VectorLength (cross);
			area += part;
			for (int k = 0; k < 3; ++k)
				middle[k] += part * (poly->verts[0][k] + poly->verts[v][k] + poly->verts[v + 1][k]) / 3.0;
		}
		if (!(area > 4)) continue;
		if (flare_face_count == flare_face_room)
		{
			flare_face_room = flare_face_room ? flare_face_room * 2 : 256;
			flare_faces = (flare_face_t *)Mem_Realloc (flare_faces, (size_t)flare_face_room * sizeof (*flare_faces));
		}
		flare_face_t *face = &flare_faces[flare_face_count++];
		const float	  most = q_max (emission[0], q_max (emission[1], emission[2]));
		for (int k = 0; k < 3; ++k)
		{
			face->at[k] = (float)(middle[k] / area);
			face->normal[k] = (surface->flags & SURF_PLANEBACK) ? -surface->plane->normal[k] : surface->plane->normal[k];
			face->color[k] = emission[k] / most;
		}
		/* A face the map gives a multiple of its material's light flares that much more, past the bound too. */
		face->gives = q_min (most * (float)area / 256.0f, 16.0f) * Mod_TextureEmissionScale (surface->texinfo->texture);
	}
}

void R_Flare_Gather (void)
{
	const qboolean on = r_lensflare.value > 0 && cl.worldmodel && cls.signon == SIGNONS;
	flare_emitter_count = on ? R_RadianceEmitters (flare_emitters, FLARE_EMITTERS) : 0;
	/* With Radiance on, the lighting has these faces among its emitters: gone over here too, each would flare twice.
	 * Forgetting the map has them gone over again when they are wanted. */
	if (!on || R_RadianceActive ()) { flare_face_count = 0; flare_face_world = NULL; }
	/* Materials are written one after another as a map loads: the faces are gone over when that has settled. */
	else if ((flare_face_world != cl.worldmodel || flare_face_epoch != OpenPBR_EmissionEpoch ()) && (flare_face_world != cl.worldmodel || realtime - flare_faces_at > 0.5))
		R_Flare_FindFaces ();
}

/* What the last frame's flares were made of, for `flare_stats` to say. */
static struct
{
	int surfaces_in_view, considered, flaring;
	struct
	{
		int	  key;
		float strength, seen, screen[2];
	} lights[FLARE_MOST];
} flare_told, flare_last;

/* How much of a light was in sight when it was last drawn: a light that
 * comes round a corner comes up, and one that goes behind one goes down. */
static struct
{
	int	  key, frame;
	float seen;
} flare_kept[FLARE_KEPT];
static double flare_then;

/* Whether a line from one place to another is stopped by the map, and by
 * its sky if `sky` is set. */
static qboolean R_Flare_Stopped (const vec3_t from, const vec3_t to, qboolean sky, trace_t *trace)
{
	vec3_t start, end;
	VectorCopy (from, start);
	VectorCopy (to, end);
	memset (trace, 0, sizeof (*trace));
	trace->fraction = 1;
	trace->allsolid = true;
	VectorCopy (end, trace->endpos);
	SV_RecursiveHullCheck (cl.worldmodel->hulls, start, end, trace, CONTENTMASK_ANYSOLID | (sky ? CONTENTMASK_FROMQ1 (CONTENTS_SKY) : 0));
	return trace->startsolid || trace->fraction < 1;
}

/* How much of a light can be seen from the eye, 0 to 1: lines to it and to
 * four places about it, so that it goes behind a corner by degrees. */
static float R_Flare_Open (const flare_light_t *light)
{
	static const float about[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
	int				   open = 0;
	for (int i = 0; i < 5; ++i)
	{
		trace_t trace;
		if (light->sun)
		{
			/* The sun is seen where a line toward it ends on the sky. */
			vec3_t toward, far, beyond;
			VectorMA (light->at, about[i][0] * 0.012f, vright, toward);
			VectorMA (toward, about[i][1] * 0.012f, vup, toward);
			VectorNormalize (toward);
			VectorMA (r_refdef.vieworg, 32768, toward, far);
			if (!R_Flare_Stopped (r_refdef.vieworg, far, true, &trace) || trace.startsolid) continue;
			VectorMA (trace.endpos, 2, toward, beyond);
			if (Mod_PointInLeaf (beyond, cl.worldmodel)->contents == CONTENTS_SKY) ++open;
			continue;
		}
		vec3_t at, back;
		VectorMA (light->at, about[i][0] * 5, vright, at);
		VectorMA (at, about[i][1] * 5, vup, at);
		/* A light on a wall is not behind the wall: the line stops a little short of it. */
		VectorSubtract (r_refdef.vieworg, at, back);
		VectorNormalize (back);
		VectorMA (at, 6, back, at);
		if (!R_Flare_Stopped (r_refdef.vieworg, at, false, &trace)) ++open;
	}
	return (float)open / 5.0f;
}

/* How much of a light is drawn this frame: it goes toward how much of it is in sight, quickly. */
static float R_Flare_Seen (int key, float open, float seconds)
{
	int slot = -1, oldest = 0;
	for (int i = 0; i < FLARE_KEPT; ++i)
	{
		if (flare_kept[i].key == key && r_framecount - flare_kept[i].frame < 8) slot = i;
		if (flare_kept[i].frame < flare_kept[oldest].frame) oldest = i;
	}
	if (slot < 0)
	{
		/* One not seen before is half there at once: a flash is not waited for. */
		slot = oldest;
		flare_kept[slot].key = key;
		flare_kept[slot].seen = open * 0.5f;
	}
	flare_kept[slot].frame = r_framecount;
	flare_kept[slot].seen += (open - flare_kept[slot].seen) * q_min (1.0f, seconds * 14.0f);
	return flare_kept[slot].seen;
}

/* Where a place is on the screen, -1 to 1 each way. False for one behind the eye or well off the screen. */
static qboolean R_Flare_Project (const vec3_t at, float screen[2])
{
	const float *m = vulkan_globals.view_projection_matrix;
	float		 clip[4];
	for (int i = 0; i < 4; ++i)
		clip[i] = m[i] * at[0] + m[4 + i] * at[1] + m[8 + i] * at[2] + m[12 + i];
	if (!(clip[3] > 0.1f)) return false;
	screen[0] = clip[0] / clip[3];
	screen[1] = clip[1] / clip[3];
	return fabsf (screen[0]) < 1.35f && fabsf (screen[1]) < 1.35f;
}

static void R_Flare_Add (flare_light_t *lights, int *count, const flare_light_t *light)
{
	/* Kept in order, the strongest first; the faintest falls off the end. */
	int place = *count;
	while (place > 0 && lights[place - 1].strength < light->strength)
		--place;
	if (place >= FLARE_TRIED) return;
	const int moved = q_min (*count, FLARE_TRIED - 1) - place;
	if (moved > 0) memmove (&lights[place + 1], &lights[place], (size_t)moved * sizeof (*lights));
	lights[place] = *light;
	if (*count < FLARE_TRIED) ++*count;
}

void R_Flare_Draw (cb_context_t *cbx)
{
	if (!(r_lensflare.value > 0) || !(r_lensflare_amount.value > 0) || !cl.worldmodel || cls.signon != SIGNONS || r_refdef.vrect.width < 1 || r_refdef.vrect.height < 1) return;
	const vulkan_pipeline_t pipeline = vulkan_globals.flare_pipelines[cbx->pipeline_variant];
	if (!pipeline.handle) return;
	const float seconds = (float)CLAMP (0.0, realtime - flare_then, 0.1);
	flare_then = realtime;

	flare_light_t lights[FLARE_TRIED], light;
	int			  count = 0;
	memset (&flare_told, 0, sizeof (flare_told));
	/* The sun, where the sky has clouds that are a volume: as much of it as comes through them. */
	float through;
	memset (&light, 0, sizeof (light));
	if (CL_Clouds_Sun (light.at, &through))
	{
		vec3_t far;
		VectorMA (r_refdef.vieworg, 4096, light.at, far);
		if (R_Flare_Project (far, light.screen))
		{
			light.strength = 1.8f * through;
			light.color[0] = 1.0f;
			light.color[1] = 0.86f;
			light.color[2] = 0.68f;
			light.key = 1;
			light.sun = true;
			if (light.strength > 0.03f) R_Flare_Add (lights, &count, &light);
		}
	}
	/* The lights the game has made: not a torch in the hand, which shines the other way, nor one at the eye. */
	for (int i = 0; i < MAX_DLIGHTS; ++i)
	{
		const dlight_t *dl = &cl_dlights[i];
		if (dl->die < cl.time || !(dl->radius > 0) || dl->cone_cos > -1.0f) continue;
		vec3_t away;
		VectorSubtract (dl->origin, r_refdef.vieworg, away);
		const float far = VectorLength (away);
		if (far < 48) continue;
		memset (&light, 0, sizeof (light));
		VectorCopy (dl->origin, light.at);
		if (!R_Flare_Project (light.at, light.screen)) continue;
		const float most = q_max (dl->color[0], q_max (dl->color[1], dl->color[2]));
		light.strength = q_min (dl->radius / 260.0f, 1.6f) * q_min (most, 1.0f) / (1.0f + (far / 700.0f) * (far / 700.0f));
		/* A white light is fire, in this game: it flares the colour of fire. */
		if (dl->color[0] > 0.9f && dl->color[1] > 0.9f && dl->color[2] > 0.9f)
		{
			light.color[0] = 1.0f;
			light.color[1] = 0.72f;
			light.color[2] = 0.42f;
		}
		else
			for (int k = 0; k < 3; ++k)
				light.color[k] = most > 0 ? dl->color[k] / most : 1.0f;
		light.key = 0x10000 + i;
		if (light.strength > 0.03f) R_Flare_Add (lights, &count, &light);
	}
	/* The flames of the map's torches, which flicker. */
	for (int i = 0; i < cl.num_statics; ++i)
	{
		const entity_t *torch = cl.static_entities[i];
		if (!torch || !torch->model || !strstr (torch->model->name, "flame")) continue;
		vec3_t away;
		VectorSubtract (torch->origin, r_refdef.vieworg, away);
		const float far = VectorLength (away);
		if (far < 32 || far > 2000) continue;
		memset (&light, 0, sizeof (light));
		VectorCopy (torch->origin, light.at);
		light.at[2] += 12;
		if (!R_Flare_Project (light.at, light.screen)) continue;
		const float flicker = 0.85f + 0.15f * sinf ((float)cl.time * 13.0f + (float)i * 7.0f) * sinf ((float)cl.time * 5.3f + (float)i * 3.0f);
		light.strength = 0.45f * flicker / (1.0f + (far / 500.0f) * (far / 500.0f));
		light.color[0] = 1.0f;
		light.color[1] = 0.62f;
		light.color[2] = 0.25f;
		light.key = 0x20000 + i;
		if (light.strength > 0.03f) R_Flare_Add (lights, &count, &light);
	}
	/* The surfaces that give light: a lamp's face, a screen, lava. Each flares by how bright it is and how
	 * much of the view it takes up, seen from in front. */
	const float gain = R_RadianceWorldGain ();
	for (size_t i = 0; i < flare_emitter_count; ++i)
	{
		const radiance_light_t *emitter = &flare_emitters[i];
		const float				half_wide = emitter->area_axis[3], half_high = emitter->direction_cone[3], area = 4 * half_wide * half_high;
		if (!(area > 4) || !isfinite (area)) continue;
		vec3_t away;
		VectorSubtract (r_refdef.vieworg, emitter->position_radius, away);
		const float far = VectorLength (away);
		if (far < 48 || far > 3000) continue;
		float facing = DotProduct (away, emitter->direction_cone) / far;
		if (!(emitter->metadata[2] & RADIANCE_LIGHT_SOURCE_ONE_SIDED)) facing = fabsf (facing);
		if (!(facing > 0.05f)) continue;
		memset (&light, 0, sizeof (light));
		/* A little off its face, toward the eye's side of it. */
		VectorMA (emitter->position_radius, DotProduct (away, emitter->direction_cone) > 0 ? 2.0f : -2.0f, emitter->direction_cone, light.at);
		if (!R_Flare_Project (light.at, light.screen)) continue;
		/* How much light it gives in all, not made darker with the map: a texture of which only a lamp in the
		 * middle gives light gives little for its size, and the lamp is as bright to the eye as if it were all
		 * there was. It flares by how much of that light comes the eye's way. */
		const float gives = emitter->color_intensity[3] / (gain > 0.01f ? gain : 1.0f);
		if (!(gives > 0) || !isfinite (gives)) continue;
		light.strength = q_min (96.0f * sqrtf (gives * facing) / far, 0.9f);
		VectorCopy (emitter->color_intensity, light.color);
		light.key = 0x30000 + (((int)emitter->position_radius[0] * 3 + (int)emitter->position_radius[1] * 5 + (int)emitter->position_radius[2] * 7) & 0xffff);
		++flare_told.surfaces_in_view;
		if (light.strength > 0.03f) R_Flare_Add (lights, &count, &light);
	}
	/* The faces whose material gives light of itself: seen from in front, as the others are. */
	for (int i = 0; i < flare_face_count; ++i)
	{
		const flare_face_t *face = &flare_faces[i];
		vec3_t				away;
		VectorSubtract (r_refdef.vieworg, face->at, away);
		const float far = VectorLength (away);
		if (far < 48 || far > 3000) continue;
		const float facing = DotProduct (away, face->normal) / far;
		if (!(facing > 0.05f)) continue;
		memset (&light, 0, sizeof (light));
		VectorMA (face->at, 2, face->normal, light.at);
		if (!R_Flare_Project (light.at, light.screen)) continue;
		light.strength = q_min (96.0f * sqrtf (face->gives * facing) / far, 0.9f);
		memcpy (light.color, face->color, sizeof (light.color));
		light.key = 0x40000 + i;
		++flare_told.surfaces_in_view;
		if (light.strength > 0.03f) R_Flare_Add (lights, &count, &light);
	}
	flare_told.considered = count;
	flare_last = flare_told;
	if (!count) return;

	/* Those in sight are laid out, the strongest first, until there are as many as may be. */
	static flare_vertex_t vertices[FLARE_MOST * FLARE_VERTICES];
	uint32_t			  made = 0;
	int					  flaring = 0;
	const float			  aspect = (float)r_refdef.vrect.width / (float)r_refdef.vrect.height;
	for (int i = 0; i < count && flaring < FLARE_MOST; ++i)
	{
		const float seen = R_Flare_Seen (lights[i].key, R_Flare_Open (&lights[i]), seconds);
		if (flare_told.flaring < FLARE_MOST)
		{
			flare_told.lights[flare_told.flaring].key = lights[i].key;
			flare_told.lights[flare_told.flaring].strength = lights[i].strength;
			flare_told.lights[flare_told.flaring].seen = seen;
			memcpy (flare_told.lights[flare_told.flaring].screen, lights[i].screen, sizeof (lights[i].screen));
			++flare_told.flaring;
		}
		if (!(seen > 0.01f)) continue;
		flare_source_t source;
		source.at[0] = lights[i].screen[0];
		source.at[1] = lights[i].screen[1];
		source.strength = lights[i].strength * seen;
		memcpy (source.color, lights[i].color, sizeof (source.color));
		source.seed = (float)fmod ((double)lights[i].key * 0.61803398875, 1.0);
		const uint32_t added = Flare_Layout (&source, aspect, r_lensflare_amount.value, r_lensflare_ratio.value > 0 ? r_lensflare_ratio.value : 1.0f, vertices + made);
		made += added;
		if (added) ++flaring;
	}
	flare_last = flare_told;
	if (!made) return;

	VkBuffer	 buffer;
	VkDeviceSize offset;
	byte		*out = R_VertexAllocate ((int)(made * sizeof (flare_vertex_t)), &buffer, &offset);
	memcpy (out, vertices, made * sizeof (flare_vertex_t));
	R_BeginDebugUtilsLabel (cbx, "Lens flare");
	R_BindPipeline (cbx, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	const float constants[4] = {(float)fmod (realtime, 4096.0), CL_Volume_Noise (), 0, 0};
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, sizeof (constants), constants);
	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &buffer, &offset);
	vulkan_globals.vk_cmd_draw (cbx->cb, made, 1, 0, 0);
	R_EndDebugUtilsLabel (cbx);
}

/* What the flares of the last frame were made of: how many surfaces that give light the lighting has, how many of
 * them are in view and facing, how many lights of all kinds were strong enough to be looked at, and the strongest
 * of those with how strong each is and how much of it is in sight. */
static void R_Flare_Stats_f (void)
{
	Con_Printf ("Lens flares: %s; surfaces that give light: %u from the lighting, %d by their material; %d in view and facing; %d lights strong enough\n",
		r_lensflare.value > 0 ? "on" : "off", (unsigned)flare_emitter_count, flare_face_count, flare_last.surfaces_in_view, flare_last.considered);
	for (int i = 0; i < flare_last.flaring; ++i)
	{
		const int	key = flare_last.lights[i].key;
		const char *kind = key == 1 ? "the sun" : key >= 0x40000 ? "a face with a material that gives light" : key >= 0x30000 ? "a surface the lighting has" : key >= 0x20000 ? "a torch" : "a light of the game";
		Con_Printf ("  %s: as strong as %.2f, %.0f%% of it in sight, at %.2f %.2f on the screen\n", kind, flare_last.lights[i].strength, flare_last.lights[i].seen * 100,
			flare_last.lights[i].screen[0], flare_last.lights[i].screen[1]);
	}
	if (!flare_emitter_count && !flare_face_count)
		Con_Printf ("  No surface that gives light is known: none of the map's faces has a material with emission_luminance, and the lighting keeps none.\n");
}

void R_Flare_Init (void)
{
	Cmd_AddCommand ("flare_stats", R_Flare_Stats_f);
	Cvar_RegisterVariable (&r_lensflare);
	Cvar_RegisterVariable (&r_lensflare_amount);
	Cvar_RegisterVariable (&r_lensflare_ratio);
	Cvar_RegisterVariable (&r_lensflare_ghost);
	Cvar_RegisterVariable (&r_lensflare_ghost_threshold);
	Cvar_RegisterVariable (&r_lensflare_ghost_blur);
	Cvar_RegisterVariable (&r_lensflare_ghost_panini);
}
_Static_assert (sizeof (flare_vertex_t) == 24, "a corner of a flare is laid out as the plain vertex is");
