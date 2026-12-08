/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2011 O. Sezer <sezero@users.sourceforge.net>
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

// snd_dma.c -- main control for any streaming sound output device

#include "quakedef.h"
#include "snd_codec.h"
#include "bgmusic.h"
#include "snd_spatial.h"
#include "tasks.h"
#include "q_ctype.h"
#include "openpbr.h"

static void S_Play (void);
static void S_PlayVol (void);
static void S_SoundList (void);
static void S_Update_ (void);
void		S_StopAllSounds (qboolean clear, qboolean keep_statics);
static void S_StopAllSoundsC (void);

void S_SetUnderwaterIntensity (float intensity);

// =======================================================================
// Internal sound data & structures
// =======================================================================

channel_t snd_channels[MAX_CHANNELS];
int		  total_channels;

static int		snd_blocked = 0;
static qboolean snd_initialized = false;

static dma_t	sn;
volatile dma_t *shm = NULL;

vec3_t listener_origin;
vec3_t listener_forward;
vec3_t listener_right;
vec3_t listener_up;

#define sound_nominal_clip_dist 1000.0

int soundtime;	 // sample PAIRS
int paintedtime; // sample PAIRS

int					  s_rawend;
portable_samplepair_t s_rawsamples[MAX_RAW_SAMPLES];

// allocate twice the max sounds to be able to cache enough
// and cleanup the oldest sounds.
// TODO: do someting better, like models ?
static sfx_t known_sfx[MAX_SOUNDS * 2];
static int	 num_sfx;

static sfx_t *ambient_sfx[NUM_AMBIENTS];

static qboolean sound_started = false;

SDL_Mutex *snd_mutex;

cvar_t bgmvolume = {"bgmvolume", "1", CVAR_ARCHIVE_GAME};
cvar_t sfxvolume = {"volume", "0.7", CVAR_ARCHIVE_GAME};

cvar_t precache = {"precache", "1", CVAR_NONE};
cvar_t loadas8bit = {"loadas8bit", "0", CVAR_NONE};

cvar_t sndspeed = {"sndspeed", "11025", CVAR_NONE};
cvar_t snd_mixspeed = {"snd_mixspeed", "44100", CVAR_NONE};

cvar_t snd_waterfx = {"snd_waterfx", "1", CVAR_ARCHIVE_GAME};

cvar_t snd_pauselooping = {"snd_pauselooping", "1", CVAR_ARCHIVE_GAME};

#if defined(_WIN32)
#define SND_FILTERQUALITY_DEFAULT "5"
#else
#define SND_FILTERQUALITY_DEFAULT "1"
#endif

cvar_t snd_filterquality = {"snd_filterquality", SND_FILTERQUALITY_DEFAULT, CVAR_NONE};

static cvar_t nosound = {"nosound", "0", CVAR_NONE};
static cvar_t ambient_level = {"ambient_level", "0.3", CVAR_NONE};
static cvar_t ambient_fade = {"ambient_fade", "100", CVAR_NONE};
static cvar_t snd_noextraupdate = {"snd_noextraupdate", "0", CVAR_NONE};
static cvar_t snd_show = {"snd_show", "0", CVAR_NONE};
static cvar_t _snd_mixahead = {"_snd_mixahead", "0.1", CVAR_ARCHIVE};

/* Sound as two ears hear it, by Steam Audio, where the engine is built with it: each sound from where it is, past what is in
 * its way, in the room the listener stands in. 0 for sound as it always was. See docs/steam-audio.md. */
static cvar_t snd_steamaudio = {"snd_steamaudio", "1", CVAR_ARCHIVE};
/* How much of what is in a sound's way counts, 0 to 1. At 1 a sound behind a wall is only what gets through the wall. */
static cvar_t snd_steamaudio_occlusion = {"snd_steamaudio_occlusion", "0.8", CVAR_ARCHIVE};
/* How loud the room's ringing is beside the sounds themselves. 0 for none. */
static cvar_t snd_steamaudio_reverb = {"snd_steamaudio_reverb", "0.25", CVAR_ARCHIVE};

float snd_channel_gain[MAX_CHANNELS];
byte  snd_channel_placed[MAX_CHANNELS];
byte  snd_channel_began[MAX_CHANNELS];


/*
=======================================================================
Sound that has a place: Steam Audio (snd_spatial.h), where the engine is
built with it. Each sound is heard from where it is by two ears, the map
is in its way, and the room the listener stands in rings.
=======================================================================
*/
static char		placed_world[MAX_QPATH]; /* the map the world was made of, or none */
static int		placed_world_faces, placed_world_checked;
static int		placed_made_of[SND_SPATIAL_MATERIALS]; /* how many faces of the world are of each material */
static char		placed_unknown_said[32];			   /* an `acoustic` word some material file has that names nothing */
static unsigned placed_materials_seen;				   /* the material files as they were when the world was made */
static const qmodel_t *placed_shapes[SND_SPATIAL_SHAPES]; /* the parts of the map that move, each given as a shape once */
static int			   placed_shape_count, placed_movers;
static double	placed_materials_changed, placed_simulated, placed_room_asked;

static void S_PlacedRoomTask (void *unused)
{
	(void)unused;
	SndSpatial_ReverbWork ();
}

/* Waits for the room's ringing to be found, if it is being: the world is not to change under that. */
static void S_PlacedWait (void)
{
	while (SndSpatial_ReverbWorking ())
		SDL_Delay (1);
}

/* What a surface is made of, for sound. Its material file says, if it has one with an `acoustic` word in it. Failing that,
 * a material that lets light through is cloth, and lets sound through; one that is metal all over is metal; and failing
 * those it goes by what the texture is called, which the maps of the game name well enough and a model's skins do not. */
static byte S_PlacedMaterial (const gltexture_t *texture, const char *name)
{
	char	 said[32] = "";
	qboolean crossed = false;
	float	 metal = 0;
	if (OpenPBR_TextureAcoustic (texture, said, &crossed, &metal))
	{
		const int named = SndSpatial_MaterialNamed (said);
		if (named >= 0) return (byte)named;
		if (said[0] && !placed_unknown_said[0]) q_strlcpy (placed_unknown_said, said, sizeof (placed_unknown_said));
		if (crossed) return SND_SPATIAL_CLOTH;
		if (metal >= 0.5f) return SND_SPATIAL_METAL;
	}
	char   lower[32];
	size_t length = 0;
	for (; name && name[length] && length < sizeof (lower) - 1; ++length)
		lower[length] = (char)q_tolower ((unsigned char)name[length]);
	lower[length] = 0;
	if (strstr (lower, "met") || strstr (lower, "tech") || strstr (lower, "door") || strstr (lower, "plat")) return SND_SPATIAL_METAL;
	if (strstr (lower, "wood") || strstr (lower, "wiz") || strstr (lower, "crate")) return SND_SPATIAL_WOOD;
	if (strstr (lower, "rock") || strstr (lower, "stone") || strstr (lower, "cliff") || strstr (lower, "ground")) return SND_SPATIAL_ROCK;
	if (strstr (lower, "brick") || strstr (lower, "city") || strstr (lower, "wall")) return SND_SPATIAL_BRICK;
	return SND_SPATIAL_GENERIC;
}

/* The world sound is in: the map's own faces, but for its sky and its water, each a fan of triangles; and the triangles of
 * the models that stand in the map as part of it and stop what runs into them, a level that is a model among them. Each
 * of what it is made of. */
static void S_PlacedWorld (qmodel_t *world)
{
	S_PlacedWait ();
	placed_world[0] = 0;
	placed_world_faces = 0;
	placed_shape_count = placed_movers = 0;
	placed_unknown_said[0] = 0;
	memset (placed_made_of, 0, sizeof (placed_made_of));
	if (!world || world->type != mod_brush || world->numvertexes < 3 || world->nummodelsurfaces < 1)
	{
		SndSpatial_World (NULL, 0, NULL, NULL, 0);
		return;
	}
	const qsm_data_t *statics = world->static_models;
	int				  count = 0, standing = 0;
	for (int i = 0; i < world->nummodelsurfaces; ++i)
	{
		const msurface_t *surface = &world->surfaces[world->firstmodelsurface + i];
		if (!(surface->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) && surface->numedges >= 3) count += surface->numedges - 2;
	}
	for (uint32_t i = 0; statics && statics->triangles && i < statics->instance_count; ++i)
	{
		const qsm_instance_t *instance = &statics->instances[i];
		if ((instance->flags & QSM_COLLISION) && instance->first_triangle <= statics->triangle_count && instance->triangle_count <= statics->triangle_count - instance->first_triangle)
			standing += (int)instance->triangle_count;
	}
	const int corner_count = world->numvertexes + standing * 3;
	float (*corners)[3] = (float (*)[3])Mem_Alloc ((size_t)corner_count * sizeof (*corners));
	int (*faces)[3] = (int (*)[3])Mem_Alloc ((size_t)q_max (count + standing, 1) * sizeof (*faces));
	byte *materials = (byte *)Mem_Alloc ((size_t)q_max (count + standing, 1));
	for (int i = 0; i < world->numvertexes; ++i)
		VectorCopy (world->vertexes[i].position, corners[i]);
	int made = 0;
	for (int i = 0; i < world->nummodelsurfaces; ++i)
	{
		const msurface_t *surface = &world->surfaces[world->firstmodelsurface + i];
		if ((surface->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) || surface->numedges < 3) continue;
		const texture_t *texture = surface->texinfo ? surface->texinfo->texture : NULL;
		const byte		 material = S_PlacedMaterial (texture ? texture->gltexture : NULL, texture ? texture->name : NULL);
		int				 fan[3] = {0, 0, 0};
		for (int k = 0; k < surface->numedges; ++k)
		{
			const int edge = world->surfedges[surface->firstedge + k];
			const int corner = (int)(edge > 0 ? world->edges[edge].v[0] : world->edges[-edge].v[1]);
			if (k == 0) fan[0] = corner;
			else if (k == 1)
				fan[1] = corner;
			else
			{
				/* A map's faces go clockwise seen from in front, and the world wants them the other way. */
				faces[made][0] = fan[0];
				faces[made][1] = corner;
				faces[made][2] = fan[1];
				materials[made++] = material;
				++placed_made_of[material];
				fan[1] = corner;
			}
		}
	}
	int corner = world->numvertexes;
	for (uint32_t i = 0; statics && statics->triangles && i < statics->instance_count; ++i)
	{
		const qsm_instance_t *instance = &statics->instances[i];
		if (!(instance->flags & QSM_COLLISION) || instance->first_triangle > statics->triangle_count || instance->triangle_count > statics->triangle_count - instance->first_triangle)
			continue;
		/* The model's triangles were laid down a surface at a time, in the order its surfaces come: so which surface, and
		 * so which skin, a triangle is of can be counted off. A model that no longer has as many is all of its first skin. */
		qmodel_t		 *model = Mod_ForName (instance->model, false);
		const aliashdr_t *header = model && model->type == mod_alias ? (const aliashdr_t *)Mod_Extradata_Exact (model, (int)instance->skin) : NULL;
		uint32_t		  expected = 0;
		for (const aliashdr_t *surface = header; surface; surface = surface->nextsurface)
			expected += surface->numindexes > 0 ? (uint32_t)(surface->numindexes / 3) : 0;
		const qboolean	  counted = header && expected == instance->triangle_count;
		const aliashdr_t *surface = header;
		uint32_t		  left_in_surface = 0;
		byte			  material = SND_SPATIAL_GENERIC;
		qboolean		  material_known = false;
		for (uint32_t t = 0; t < instance->triangle_count; ++t)
		{
			while (counted && surface && !left_in_surface)
			{
				left_in_surface = surface->numindexes > 0 ? (uint32_t)(surface->numindexes / 3) : 0;
				material_known = false;
				if (!left_in_surface) surface = surface->nextsurface;
			}
			if (!material_known)
			{
				const aliashdr_t   *of = counted && surface ? surface : header;
				const gltexture_t  *skin = of && of->numskins > 0 ? of->gltextures[instance->skin < (uint32_t)of->numskins ? instance->skin : 0][0] : NULL;
				material = S_PlacedMaterial (skin, skin ? skin->name : instance->model);
				material_known = true;
			}
			const qsm_triangle_t *triangle = &statics->triangles[instance->first_triangle + t];
			for (int k = 0; k < 3; ++k)
			{
				VectorCopy (triangle->position[k], corners[corner + k]);
				faces[made][k] = corner + k;
			}
			materials[made++] = material;
			++placed_made_of[material];
			corner += 3;
			if (counted && left_in_surface && !--left_in_surface) surface = surface->nextsurface;
		}
	}
	if (SndSpatial_World ((const float (*)[3])corners, corner, (const int (*)[3])faces, materials, made))
	{
		q_strlcpy (placed_world, world->name, sizeof (placed_world));
		placed_world_faces = made;
	}
	Mem_Free (corners);
	Mem_Free (faces);
	Mem_Free (materials);
}

/* The shape of a part of the map that moves, a door, a lift: given to the sound world the first time it is met, its faces
 * about its own origin as the map has them. Less than 0 if it cannot be. */
static int S_PlacedShape (const qmodel_t *model)
{
	for (int i = 0; i < placed_shape_count; ++i)
		if (placed_shapes[i] == model) return i;
	if (placed_shape_count >= SND_SPATIAL_SHAPES || model->nummodelsurfaces < 1) return -1;
	int count = 0;
	for (int i = 0; i < model->nummodelsurfaces; ++i)
	{
		const msurface_t *surface = &model->surfaces[model->firstmodelsurface + i];
		if (!(surface->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) && surface->numedges >= 3) count += surface->numedges - 2;
	}
	if (!count) return -1;
	float (*corners)[3] = (float (*)[3])Mem_Alloc ((size_t)count * 3 * sizeof (*corners));
	int (*faces)[3] = (int (*)[3])Mem_Alloc ((size_t)count * sizeof (*faces));
	byte *materials = (byte *)Mem_Alloc ((size_t)count);
	int	  made = 0;
	for (int i = 0; i < model->nummodelsurfaces; ++i)
	{
		const msurface_t *surface = &model->surfaces[model->firstmodelsurface + i];
		if ((surface->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) || surface->numedges < 3) continue;
		const texture_t *texture = surface->texinfo ? surface->texinfo->texture : NULL;
		const byte		 material = S_PlacedMaterial (texture ? texture->gltexture : NULL, texture ? texture->name : NULL);
		const float		*first = NULL, *last = NULL;
		for (int k = 0; k < surface->numedges; ++k)
		{
			const int	 edge = model->surfedges[surface->firstedge + k];
			const float *at = model->vertexes[edge > 0 ? model->edges[edge].v[0] : model->edges[-edge].v[1]].position;
			if (k == 0) first = at;
			else if (k >= 2)
			{
				VectorCopy (first, corners[made * 3]);
				VectorCopy (at, corners[made * 3 + 1]);
				VectorCopy (last, corners[made * 3 + 2]);
				for (int c = 0; c < 3; ++c)
					faces[made][c] = made * 3 + c;
				materials[made++] = material;
			}
			last = at;
		}
	}
	const int shape = placed_shape_count;
	const qboolean given = SndSpatial_Shape (shape, (const float (*)[3])corners, made * 3, (const int (*)[3])faces, materials, made);
	Mem_Free (corners);
	Mem_Free (faces);
	Mem_Free (materials);
	if (!given) return -1;
	placed_shapes[placed_shape_count++] = model;
	return shape;
}

/* What moves in the map is put where it is: every door, lift and wall the client knows of that is a part of the map, as it
 * is drawn. One the client no longer knows of is gone from the sound world too. Not while the room's ringing is being
 * found: the world is not to change under that, and this waits for the next time. */
static void S_PlacedMovers (void)
{
	if (!placed_world[0] || SndSpatial_ReverbWorking () || !cl.entities) return;
	for (int i = 1; i < cl.num_entities; ++i)
	{
		const entity_t *ent = &cl.entities[i];
		/* A part of the map is a model called by a star and a number. One that is not drawn at all is not there. */
		if (!ent->model || ent->model->type != mod_brush || ent->model->name[0] != '*' || ent->alpha == ENTALPHA_ZERO) continue;
		const int shape = S_PlacedShape (ent->model);
		if (shape < 0) continue;
		/* A part of the map is turned as its angles say, with none of the quirk a monster's pitch has. */
		vec3_t forward, right, up, left;
		AngleVectors ((float *)ent->angles, forward, right, up);
		VectorScale (right, -1, left);
		SndSpatial_MoverPlace (i, shape, ent->origin, forward, left, up);
	}
	const int placed = SndSpatial_MoversPlaced ();
	if (placed >= 0) placed_movers = placed;
}

/* Each frame, before anything is mixed: begun or ended as it is asked for, told where the listener is and what map it is in,
 * and set to finding what is in each sound's way and how the room rings. */
static void S_PlacedUpdate (void)
{
	const qboolean wanted = snd_steamaudio.value > 0 && SndSpatial_Available () && shm && shm->channels == 2;
	if (wanted != SndSpatial_Running ())
	{
		S_PlacedWait ();
		if (wanted)
		{
			if (SndSpatial_Start (shm->speed)) Con_Printf ("Steam Audio: sounds have places, at %d Hz\n", shm->speed);
			else
			{
				Con_Printf ("Steam Audio could not be begun; sound is as it always was\n");
				Cvar_SetValueQuick (&snd_steamaudio, 0);
			}
		}
		else
			SndSpatial_Stop ();
		placed_world[0] = 0;
		placed_world_faces = 0;
		placed_simulated = placed_room_asked = 0;
	}
	if (!SndSpatial_Running ()) return;

	const snd_spatial_settings_t settings = {CLAMP (0.0f, snd_steamaudio_occlusion.value, 1.0f), CLAMP (0.0f, snd_steamaudio_reverb.value, 4.0f), 0.0254f /* a unit is an inch, near enough */};
	SndSpatial_Settings (&settings);

	/* The world is the map the client is in. A map is known by its name and how much there is of it: the same place in
	 * memory holds one map after another. */
	qmodel_t *world = cls.state == ca_connected && cls.signon == SIGNONS ? cl.worldmodel : NULL;
	if (world && world->needload) world = NULL;
	const int faces = world ? world->nummodelsurfaces + world->numvertexes + (world->static_models ? (int)world->static_models->triangle_count : 0) : 0;
	/* A material file written since, in the editor or by hand: what things are made of may have changed. The world is made
	 * again once the files have been left alone for a second, and not for every one of them as a map loads. */
	if (OpenPBR_EmissionEpoch () != placed_materials_seen)
	{
		placed_materials_seen = OpenPBR_EmissionEpoch ();
		placed_materials_changed = realtime;
	}
	const qboolean stale = placed_materials_changed > 0 && (realtime - placed_materials_changed > 1.0 || realtime < placed_materials_changed);
	if (world ? (strcmp (placed_world, world->name) != 0 || placed_world_checked != faces || stale) : placed_world[0] != 0)
	{
		S_PlacedWorld (world);
		placed_world_checked = world && placed_world[0] ? faces : 0;
		placed_materials_changed = 0;
	}

	SndSpatial_Listener (listener_origin, listener_forward, listener_right, listener_up);
	/* What is in the way of each sound is found thirty times a second, and how the room rings four times, on another thread. */
	if (realtime - placed_simulated > 1.0 / 30.0 || realtime < placed_simulated)
	{
		S_PlacedMovers ();
		SndSpatial_Simulate ();
		placed_simulated = realtime;
	}
	if ((realtime - placed_room_asked > 0.25 || realtime < placed_room_asked) && SndSpatial_ReverbBegin ())
	{
		placed_room_asked = realtime;
		Task_AllocateAssignFuncAndSubmit (S_PlacedRoomTask, NULL, 0);
	}
}

static void S_PlacedStats_f (void)
{
	if (!SndSpatial_Available ())
	{
		Con_Printf ("This engine was built without Steam Audio\n");
		return;
	}
	if (!SndSpatial_Running ())
	{
		Con_Printf ("Steam Audio is not running (snd_steamaudio %g)\n", snd_steamaudio.value);
		return;
	}
	int	  voices;
	float clear, ringing[3];
	SndSpatial_Stats (&voices, &clear, ringing);
	Con_Printf ("Steam Audio: %d sounds have a place of %d at most; the world is %s, %d faces; the last sound looked at is %.0f%% in the clear; the room rings %.2f, %.2f and %.2f seconds, low notes to high\n",
		voices, SND_SPATIAL_VOICES, placed_world[0] ? placed_world : "none", placed_world_faces, clear * 100, ringing[0], ringing[1], ringing[2]);
	Con_Printf ("  %d doors, lifts and other parts of the map that move are in it, of %d shapes\n", placed_movers, placed_shape_count);
	static const char *const names[SND_SPATIAL_MATERIALS] = {"generic", "brick", "concrete", "ceramic", "gravel", "carpet", "glass", "plaster", "wood", "metal", "rock", "cloth"};
	for (int i = 0; i < SND_SPATIAL_MATERIALS; ++i)
		if (placed_made_of[i]) Con_Printf ("  %d faces of %s\n", placed_made_of[i], names[i]);
	if (placed_unknown_said[0]) Con_Printf ("  a material file says it is \"%s\", which is none of these\n", placed_unknown_said);
}

static void S_SoundInfo_f (void)
{
	if (!sound_started || !shm)
	{
		Con_Printf ("sound system not started\n");
		return;
	}

	Con_Printf ("%d bit, %s, %d Hz\n", shm->samplebits, (shm->channels == 2) ? "stereo" : "mono", shm->speed);
	Con_Printf ("%5d samples\n", shm->samples);
	Con_Printf ("%5d samplepos\n", shm->samplepos);
	Con_Printf ("%5d submission_chunk\n", shm->submission_chunk);
	Con_Printf ("%5d total_channels\n", total_channels);
	Con_Printf ("%p dma buffer\n", shm->buffer);
}

static void SND_Callback_sfxvolume (cvar_t *var)
{
	SND_InitScaletable ();
}

static void SND_Callback_snd_filterquality (cvar_t *var)
{
	if (snd_filterquality.value < 1 || snd_filterquality.value > 5)
	{
		Con_Printf ("snd_filterquality must be between 1 and 5\n");
		Cvar_SetQuick (&snd_filterquality, SND_FILTERQUALITY_DEFAULT);
	}
}

/*
================
S_Startup
================
*/
void S_Startup (void)
{
	if (!snd_initialized)
		return;

	sound_started = SNDDMA_Init (&sn);

	if (!sound_started)
	{
		Con_Printf ("Failed initializing sound\n");
	}
	else
	{
		Con_Printf ("Audio: %d bit, %s, %d Hz\n", shm->samplebits, (shm->channels == 2) ? "stereo" : "mono", shm->speed);
	}
}

/*
================
S_Init
================
*/
void S_Init (void)
{
	int i;

	if (snd_initialized)
	{
		Con_Printf ("Sound is already initialized\n");
		return;
	}

	snd_mutex = SDL_CreateMutex ();
	Lipsync_Init ();
	Caption_Init ();

	Cvar_RegisterVariable (&nosound);
	Cvar_RegisterVariable (&sfxvolume);
	Cvar_RegisterVariable (&precache);
	Cvar_RegisterVariable (&loadas8bit);
	Cvar_RegisterVariable (&bgmvolume);
	Cvar_RegisterVariable (&ambient_level);
	Cvar_RegisterVariable (&ambient_fade);
	Cvar_RegisterVariable (&snd_noextraupdate);
	Cvar_RegisterVariable (&snd_show);
	Cvar_RegisterVariable (&_snd_mixahead);
	Cvar_RegisterVariable (&sndspeed);
	Cvar_RegisterVariable (&snd_mixspeed);
	Cvar_RegisterVariable (&snd_filterquality);
	Cvar_RegisterVariable (&snd_waterfx);
	Cvar_RegisterVariable (&snd_pauselooping);
	Cvar_RegisterVariable (&snd_steamaudio);
	Cvar_RegisterVariable (&snd_steamaudio_occlusion);
	Cvar_RegisterVariable (&snd_steamaudio_reverb);

	if (safemode || COM_CheckParm ("-nosound"))
		return;

	Con_Printf ("\nSound Initialization\n");

	Cmd_AddCommand ("play", S_Play);
	Cmd_AddCommand ("playvol", S_PlayVol);
	Cmd_AddCommand ("stopsound", S_StopAllSoundsC);
	Cmd_AddCommand ("soundlist", S_SoundList);
	Cmd_AddCommand ("soundinfo", S_SoundInfo_f);
	Cmd_AddCommand ("steamaudio_stats", S_PlacedStats_f);

	i = COM_CheckParm ("-sndspeed");
	if (i && i < com_argc - 1)
	{
		Cvar_SetQuick (&sndspeed, com_argv[i + 1]);
	}

	i = COM_CheckParm ("-mixspeed");
	if (i && i < com_argc - 1)
	{
		Cvar_SetQuick (&snd_mixspeed, com_argv[i + 1]);
	}

	Cvar_SetCallback (&sfxvolume, SND_Callback_sfxvolume);
	Cvar_SetCallback (&snd_filterquality, &SND_Callback_snd_filterquality);

	SND_InitScaletable ();
	num_sfx = 0;

	snd_initialized = true;

	S_Startup ();
	if (sound_started == 0)
		return;

	// provides a tick sound until washed clean
	//	if (shm->buffer)
	//		shm->buffer[4] = shm->buffer[5] = 0x7f;	// force a pop for debugging

	ambient_sfx[AMBIENT_WATER] = S_PrecacheSound ("ambience/water1.wav");
	ambient_sfx[AMBIENT_SKY] = S_PrecacheSound ("ambience/wind2.wav");

	S_CodecInit ();

	S_StopAllSounds (true, false);
}

// =======================================================================
// Shutdown sound engine
// =======================================================================
void S_Shutdown (void)
{
	if (!sound_started)
		return;

	S_PlacedWait ();
	SndSpatial_Stop ();

	sound_started = 0;
	snd_blocked = 0;

	S_CodecShutdown ();

	SNDDMA_Shutdown ();
	shm = NULL;
}

// =======================================================================
// Load a sound
// =======================================================================

static void S_FlushOldestSounds (void)
{
	assert (num_sfx == countof (known_sfx));

	for (int i = 0; i < MAX_SOUNDS; ++i)
	{
		SAFE_FREE (known_sfx[i].cache);
	}

	// move [MAX_SOUNDS ; 2* MAX_SOUNDS - 1] into [0 ; MAX_SOUNDS - 1]
	memmove ((void *)&known_sfx[0], (const void *)&known_sfx[MAX_SOUNDS], MAX_SOUNDS * sizeof (sfx_t));

	num_sfx = MAX_SOUNDS;
}
/*
==================
S_FindName

==================
*/
static sfx_t *S_FindName (const char *name)
{
	int	   i;
	sfx_t *sfx;

	if (!name)
		Sys_Error ("S_FindName: NULL");

	if (strlen (name) >= MAX_QPATH)
		Sys_Error ("Sound name too long: %s", name);

	// see if already loaded
	for (i = 0; i < num_sfx; i++)
	{
		if (!strcmp (known_sfx[i].name, name))
		{
			return &known_sfx[i];
		}
	}

	if (num_sfx == countof (known_sfx))
	{
		// clear oldest, i.e the first MAX_SOUNDS sounds, and slide the second part (most recent) into place.
		S_FlushOldestSounds ();
		assert (num_sfx == MAX_SOUNDS);
		i = MAX_SOUNDS;
	}

	sfx = &known_sfx[i];
	q_strlcpy (sfx->name, name, sizeof (sfx->name));

	num_sfx++;

	return sfx;
}

/*
==================
S_TouchSound

==================
*/
void S_TouchSound (const char *name)
{
	if (!sound_started)
		return;
	S_FindName (name);
}

/*
==================
S_PrecacheSound

==================
*/
sfx_t *S_PrecacheSound (const char *name)
{
	sfx_t *sfx;

	if (!sound_started || nosound.value)
		return NULL;

	sfx = S_FindName (name);

	// cache it in
	if (precache.value)
		S_LoadSound (sfx);

	return sfx;
}

//=============================================================================

/*
=================
SND_PickChannel

picks a channel based on priorities, empty slots, number of channels
=================
*/
channel_t *SND_PickChannel (int entnum, int entchannel)
{
	int ch_idx;
	int first_to_die;
	int life_left;

	// Check for replacement sound, or find the best one to replace
	first_to_die = -1;
	life_left = 0x7fffffff;
	for (ch_idx = NUM_AMBIENTS; ch_idx < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; ch_idx++)
	{
		if (entchannel != 0 // channel 0 never overrides
			&& snd_channels[ch_idx].entnum == entnum && (snd_channels[ch_idx].entchannel == entchannel || entchannel == -1))
		{ // always override sound from same entity
			first_to_die = ch_idx;
			break;
		}

		// don't let monster sounds override player sounds
		if (snd_channels[ch_idx].entnum == cl.viewentity && entnum != cl.viewentity && snd_channels[ch_idx].sfx)
			continue;

		if (snd_channels[ch_idx].end - paintedtime < life_left)
		{
			life_left = snd_channels[ch_idx].end - paintedtime;
			first_to_die = ch_idx;
		}
	}

	if (first_to_die == -1)
		return NULL;

	if (snd_channels[first_to_die].sfx)
		snd_channels[first_to_die].sfx = NULL;

	return &snd_channels[first_to_die];
}

/*
=================
SND_Spatialize

spatializes a channel
=================
*/
void SND_Spatialize (channel_t *ch)
{
	vec_t  dot;
	vec_t  dist;
	vec_t  lscale, rscale, scale;
	vec3_t source_vec;

	const ptrdiff_t slot = ch - snd_channels;
	const qboolean	counted = slot >= 0 && slot < MAX_CHANNELS;

	// anything coming from the view entity will always be full volume
	if (ch->entnum == cl.viewentity)
	{
		ch->leftvol = ch->master_vol;
		ch->rightvol = ch->master_vol;
		if (counted)
		{
			snd_channel_gain[slot] = (float)ch->master_vol * (1.0f / 255.0f);
			snd_channel_placed[slot] = 0;
		}
		return;
	}

	// calculate stereo seperation and distance attenuation
	VectorSubtract (ch->origin, listener_origin, source_vec);
	dist = VectorNormalize (source_vec) * ch->dist_mult;
	dot = DotProduct (listener_right, source_vec);
	// for the mixer that gives it a place: as loud as it is this far off, before either ear
	if (counted)
	{
		snd_channel_gain[slot] = dist < 1.0 ? (float)ch->master_vol * (1.0f / 255.0f) * (float)(1.0 - dist) : 0.0f;
		snd_channel_placed[slot] = 1;
	}

	if (shm->channels == 1)
	{
		rscale = 1.0;
		lscale = 1.0;
	}
	else
	{
		rscale = 1.0 + dot;
		lscale = 1.0 - dot;
	}

	// add in distance effect
	scale = (1.0 - dist) * rscale;
	ch->rightvol = (int)(ch->master_vol * scale);
	if (ch->rightvol < 0)
		ch->rightvol = 0;

	scale = (1.0 - dist) * lscale;
	ch->leftvol = (int)(ch->master_vol * scale);
	if (ch->leftvol < 0)
		ch->leftvol = 0;
}

/*
=======================================================================
Start a sound effect
fvol is in 0.0-1.0f
=======================================================================
*/
void S_StartSound (int entnum, int entchannel, sfx_t *sfx, vec3_t origin, float fvol, float attenuation)
{
	channel_t  *target_chan, *check;
	sfxcache_t *sc;
	int			ch_idx;
	int			skip;
	/* what the captions are told once the mixer is let go of (they read files): nothing, that the channel's sound is
	 * gone, or that this one is heard, with its length */
	enum { CAPTION_NOTHING, CAPTION_REPLACED, CAPTION_HEARD } caption = CAPTION_NOTHING;
	float caption_length = 0.0f;
	const float ahead = (sound_started && shm && paintedtime > soundtime) ? (float)(paintedtime - soundtime) / (float)shm->speed : 0.0f;

	/* the face moves even when nothing is heard (no sound device, too far away): the mixer is ahead of the speakers by
	 * what it has mixed and they have not played */
	if (sfx && !nosound.value)
		Lipsync_SoundStarted (entnum, entchannel, sfx->name, ahead);

	SDL_LockMutex (snd_mutex);
	if (!sound_started || !sfx || nosound.value)
		goto unlock_mutex;

	// pick a channel to play on
	target_chan = SND_PickChannel (entnum, entchannel);
	if (!target_chan)
		goto unlock_mutex;
	caption = CAPTION_REPLACED;

	// spatialize
	memset (target_chan, 0, sizeof (*target_chan));
	VectorCopy (origin, target_chan->origin);
	target_chan->dist_mult = attenuation / sound_nominal_clip_dist;
	target_chan->master_vol = (int)(fvol * 255);
	target_chan->entnum = entnum;
	target_chan->entchannel = entchannel;
	SND_Spatialize (target_chan);

	if (!target_chan->leftvol && !target_chan->rightvol)
		goto unlock_mutex;

	// new channel
	sc = S_LoadSound (sfx);
	if (!sc)
	{
		target_chan->sfx = NULL;
		goto unlock_mutex; // couldn't load the sound's data
	}

	caption = CAPTION_HEARD;
	caption_length = shm->speed > 0 ? (float)sc->length / (float)shm->speed : 0.0f;
	target_chan->sfx = sfx;
	target_chan->pos = 0.0;
	target_chan->end = paintedtime + sc->length;
	snd_channel_began[target_chan - snd_channels] = 1;

	// if an identical sound has also been started this frame, offset the pos
	// a bit to keep it from just making the first one louder
	check = &snd_channels[NUM_AMBIENTS];
	for (ch_idx = NUM_AMBIENTS; ch_idx < NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS; ch_idx++, check++)
	{
		if (check == target_chan)
			continue;
		if (check->sfx == sfx && !check->pos)
		{
			/*
			skip = COM_Rand () % (int)(0.1 * shm->speed);
			if (skip >= target_chan->end)
				skip = target_chan->end - 1;
			*/
			/* LordHavoc: fixed skip calculations */
			skip = 0.1 * shm->speed; /* 0.1 * sc->speed */
			if (skip > sc->length)
				skip = sc->length;
			if (skip > 0)
				skip = COM_Rand () % skip;
			target_chan->pos += skip;
			target_chan->end -= skip;
			break;
		}
	}

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
	if (caption == CAPTION_HEARD) Caption_SoundStarted (entnum, entchannel, sfx->name, ahead, caption_length);
	else if (caption == CAPTION_REPLACED) Caption_SoundStopped (entnum, entchannel);
}

float S_StartSoundAt (int entnum, int entchannel, sfx_t *sfx, vec3_t origin, float fvol, float attenuation, float offset)
{
	float latency = 0.0f;
	SDL_LockMutex (snd_mutex);
	if (!sound_started || !sfx || nosound.value || !shm)
		goto unlock_mutex;
	latency = paintedtime > soundtime ? (float)(paintedtime - soundtime) / (float)shm->speed : 0.0f;
	channel_t *target_chan = SND_PickChannel (entnum, entchannel);
	if (!target_chan)
		goto unlock_mutex;
	memset (target_chan, 0, sizeof (*target_chan));
	VectorCopy (origin, target_chan->origin);
	target_chan->dist_mult = attenuation / sound_nominal_clip_dist;
	target_chan->master_vol = (int)(fvol * 255);
	target_chan->entnum = entnum;
	target_chan->entchannel = entchannel;
	SND_Spatialize (target_chan);
	sfxcache_t *sc = S_LoadSound (sfx);
	if (!sc)
	{
		target_chan->sfx = NULL;
		goto unlock_mutex;
	}
	int skip = (int)(offset * (float)sc->speed);
	if (skip < 0)
		skip = 0;
	if (skip >= sc->length)
		skip = sc->length - 1;
	target_chan->sfx = sfx;
	target_chan->pos = skip;
	target_chan->end = paintedtime + sc->length - skip;
	snd_channel_began[target_chan - snd_channels] = 1;
unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
	return latency;
}

void S_StopSound (int entnum, int entchannel)
{
	int i;

	Lipsync_SoundStopped (entnum, entchannel);
	Caption_SoundStopped (entnum, entchannel);
	SDL_LockMutex (snd_mutex);

	for (i = 0; i < MAX_DYNAMIC_CHANNELS; i++)
	{
		if (snd_channels[i].entnum == entnum && snd_channels[i].entchannel == entchannel)
		{
			snd_channels[i].end = 0;
			snd_channels[i].sfx = NULL;
			goto unlock_mutex;
		}
	}

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

void S_StopAllSounds (qboolean clear, qboolean keep_statics)
{
	int i;

	Lipsync_StopAll ();
	Caption_StopAll ();
	if (!snd_initialized)
		return;

	SDL_LockMutex (snd_mutex);
	if (!sound_started)
		goto unlock_mutex;

	if (!keep_statics)
		total_channels = MAX_DYNAMIC_CHANNELS + NUM_AMBIENTS; // no statics

	for (i = 0; i < MAX_CHANNELS; i++)
	{
		if (!keep_statics || snd_channels[i].entnum || !snd_channels[i].sfx || !S_LoadSound (snd_channels[i].sfx) ||
			S_LoadSound (snd_channels[i].sfx)->loopstart == -1)
			memset (&snd_channels[i], 0, sizeof (channel_t));
		else
		{
			snd_channels[i].pos = 0;
			snd_channels[i].end = paintedtime + S_LoadSound (snd_channels[i].sfx)->length;
		}
	}

	if (clear)
		S_ClearBuffer ();

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

static void S_StopAllSoundsC (void)
{
	S_StopAllSounds (true, false);
}

void S_ClearBuffer (void)
{
	int clear;

	SDL_LockMutex (snd_mutex);

	if (!sound_started || !shm)
		goto unlock_mutex;

	S_ClearFilteredLevels ();

	SNDDMA_LockBuffer ();
	if (!shm->buffer)
		goto unlock_mutex;

	s_rawend = 0;

	if (shm->samplebits == 8 && !shm->signed8)
		clear = 0x80;
	else
		clear = 0;

	memset (shm->buffer, clear, shm->samples * shm->samplebits / 8);

	SNDDMA_Submit ();

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

/*
=================
S_StaticSound
vol is in 0-255
=================
*/
void S_StaticSound (sfx_t *sfx, vec3_t origin, int vol, float attenuation)
{
	channel_t  *ss;
	sfxcache_t *sc;

	if (!sfx)
		return;

	SDL_LockMutex (snd_mutex);

	if (total_channels == MAX_CHANNELS)
	{
		Con_Printf ("total_channels == MAX_CHANNELS\n");
		goto unlock_mutex;
	}

	ss = &snd_channels[total_channels];
	snd_channel_began[total_channels] = 1;
	total_channels++;

	sc = S_LoadSound (sfx);
	if (!sc)
		goto unlock_mutex;

	if (sc->loopstart == -1)
	{
		Con_Printf ("Sound %s not looped\n", sfx->name);
		goto unlock_mutex;
	}

	ss->sfx = sfx;
	VectorCopy (origin, ss->origin);
	ss->master_vol = vol;
	ss->dist_mult = (attenuation / 64) / sound_nominal_clip_dist;
	ss->end = paintedtime + sc->length;

	SND_Spatialize (ss);

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

//=============================================================================

/*
===================
S_UnderwaterIntensityForContents
===================
*/
static float S_UnderwaterIntensityForContents (int contents)
{
	switch (contents)
	{
	case CONTENTS_WATER:
	case CONTENTS_SLIME:
	case CONTENTS_LAVA:
		return 1.f;
	default:
		return 0.f;
	}
}

/*
===================
S_UpdateAmbientSounds
===================
*/
static void S_UpdateAmbientSounds (void)
{
	mleaf_t		*l;
	int			 ambient_channel;
	channel_t	*chan;
	static float vol, levels[NUM_AMBIENTS]; // Spike: fixing ambient levels not changing at high enough framerates due to integer precison.

	SDL_LockMutex (snd_mutex);

	// no ambients when disconnected
	if (cls.state != ca_connected || cls.signon != SIGNONS)
	{
		S_SetUnderwaterIntensity (0.f);
		goto unlock_mutex;
	}
	// calc ambient sound levels
	if (!cl.worldmodel || cl.worldmodel->needload)
		goto unlock_mutex;

	l = Mod_PointInLeaf (listener_origin, cl.worldmodel);
	if (cl.forceunderwater)
		S_SetUnderwaterIntensity (1.f);
	else
		S_SetUnderwaterIntensity (l ? S_UnderwaterIntensityForContents (l->contents) : 0.f);
	if (!l || !ambient_level.value)
	{
		for (ambient_channel = 0; ambient_channel < NUM_AMBIENTS; ambient_channel++)
			snd_channels[ambient_channel].sfx = NULL;
		goto unlock_mutex;
	}

	for (ambient_channel = 0; ambient_channel < NUM_AMBIENTS; ambient_channel++)
	{
		chan = &snd_channels[ambient_channel];
		chan->sfx = ambient_sfx[ambient_channel];

		vol = (int)(ambient_level.value * l->ambient_sound_level[ambient_channel]);
		if (vol < 8)
			vol = 0;

		// don't adjust volume too fast
		if (levels[ambient_channel] < vol)
		{
			levels[ambient_channel] += (host_frametime * ambient_fade.value);
			if (levels[ambient_channel] > vol)
				levels[ambient_channel] = vol;
		}
		else if (chan->master_vol > vol)
		{
			levels[ambient_channel] -= (host_frametime * ambient_fade.value);
			if (levels[ambient_channel] < vol)
				levels[ambient_channel] = vol;
		}

		chan->leftvol = chan->rightvol = chan->master_vol = levels[ambient_channel];
	}

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

/*
===================
S_RawSamples		(from QuakeII)

Streaming music support. Byte swapping
of data must be handled by the codec.
Expects data in signed 16 bit, or unsigned
8 bit format.
===================
*/
void S_RawSamples (int samples, int rate, int width, int channels, byte *data, float volume)
{
	int	  i;
	int	  src, dst;
	float scale;
	int	  intVolume;

	if (s_rawend < paintedtime)
		s_rawend = paintedtime;

	scale = (float)rate / shm->speed;
	intVolume = (int)(256 * volume);

	if (channels == 2 && width == 2)
	{
		for (i = 0;; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			s_rawsamples[dst].left = ((short *)data)[src * 2] * intVolume;
			s_rawsamples[dst].right = ((short *)data)[src * 2 + 1] * intVolume;
		}
	}
	else if (channels == 1 && width == 2)
	{
		for (i = 0;; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			s_rawsamples[dst].left = ((short *)data)[src] * intVolume;
			s_rawsamples[dst].right = ((short *)data)[src] * intVolume;
		}
	}
	else if (channels == 2 && width == 1)
	{
		intVolume *= 256;

		for (i = 0;; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			//	s_rawsamples [dst].left = ((signed char *) data)[src * 2] * intVolume;
			//	s_rawsamples [dst].right = ((signed char *) data)[src * 2 + 1] * intVolume;
			s_rawsamples[dst].left = (((byte *)data)[src * 2] - 128) * intVolume;
			s_rawsamples[dst].right = (((byte *)data)[src * 2 + 1] - 128) * intVolume;
		}
	}
	else if (channels == 1 && width == 1)
	{
		intVolume *= 256;

		for (i = 0;; i++)
		{
			src = i * scale;
			if (src >= samples)
				break;
			dst = s_rawend & (MAX_RAW_SAMPLES - 1);
			s_rawend++;
			//	s_rawsamples [dst].left = ((signed char *) data)[src] * intVolume;
			//	s_rawsamples [dst].right = ((signed char *) data)[src] * intVolume;
			s_rawsamples[dst].left = (((byte *)data)[src] - 128) * intVolume;
			s_rawsamples[dst].right = (((byte *)data)[src] - 128) * intVolume;
		}
	}
}

/*
============
S_Update

Called once each time through the main loop
============
*/
void S_Update (vec3_t origin, vec3_t forward, vec3_t right, vec3_t up)
{
	int		   i, j;
	int		   total;
	channel_t *ch;
	channel_t *combine;

	Lipsync_Frame ();
	SDL_LockMutex (snd_mutex);
	if (!sound_started || (snd_blocked > 0))
		goto unlock_mutex;

	VectorCopy (origin, listener_origin);
	VectorCopy (forward, listener_forward);
	VectorCopy (right, listener_right);
	VectorCopy (up, listener_up);

	S_PlacedUpdate ();

	// update general area ambient sound sources
	S_UpdateAmbientSounds ();

	combine = NULL;

	// update spatialization for static and dynamic sounds
	ch = snd_channels + NUM_AMBIENTS;
	for (i = NUM_AMBIENTS; i < total_channels; i++, ch++)
	{
		if (!ch->sfx)
			continue;
		SND_Spatialize (ch); // respatialize channel
		if (!ch->leftvol && !ch->rightvol)
			continue;

		// try to combine static sounds with a previous channel of the same
		// sound effect so we don't mix five torches every frame

		// each torch is heard from where it is when sounds have places, and not as one torch louder
		if (i >= MAX_DYNAMIC_CHANNELS + NUM_AMBIENTS && !SndSpatial_Running ())
		{
			// see if it can just use the last one
			if (combine && combine->sfx == ch->sfx)
			{
				combine->leftvol += ch->leftvol;
				combine->rightvol += ch->rightvol;
				ch->leftvol = ch->rightvol = 0;
				continue;
			}
			// search for one
			combine = snd_channels + MAX_DYNAMIC_CHANNELS + NUM_AMBIENTS;
			for (j = MAX_DYNAMIC_CHANNELS + NUM_AMBIENTS; j < i; j++, combine++)
			{
				if (combine->sfx == ch->sfx)
					break;
			}

			if (j == total_channels)
			{
				combine = NULL;
			}
			else
			{
				if (combine != ch)
				{
					combine->leftvol += ch->leftvol;
					combine->rightvol += ch->rightvol;
					ch->leftvol = ch->rightvol = 0;
				}
				continue;
			}
		}
	}

	//
	// debugging output
	//
	if (snd_show.value)
	{
		total = 0;
		ch = snd_channels;
		for (i = 0; i < total_channels; i++, ch++)
		{
			if (ch->sfx && (ch->leftvol || ch->rightvol))
			{
				//	Con_Printf ("%3i %3i %s\n", ch->leftvol, ch->rightvol, ch->sfx->name);
				total++;
			}
		}

		Con_Printf ("----(%i)----\n", total);
	}

	// add raw data from streamed samples
	//	BGM_Update();	// moved to the main loop just before S_Update ()

	// mix some sound
	S_Update_ ();

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

static void GetSoundtime (void)
{
	int		   samplepos;
	static int buffers;
	static int oldsamplepos;
	int		   fullsamples;

	fullsamples = shm->samples / shm->channels;

	// it is possible to miscount buffers if it has wrapped twice between
	// calls to S_Update.  Oh well.
	samplepos = SNDDMA_GetDMAPos ();

	if (samplepos < oldsamplepos)
	{
		buffers++; // buffer wrapped

		if (paintedtime > 0x40000000)
		{ // time to chop things off to avoid 32 bit limits
			buffers = 0;
			paintedtime = fullsamples;
			S_StopAllSounds (true, true);
		}
	}
	oldsamplepos = samplepos;

	soundtime = buffers * fullsamples + samplepos / shm->channels;
}

void S_ExtraUpdate (void)
{
	if (snd_noextraupdate.value)
		return; // don't pollute timings
	S_Update_ ();
}

static void S_Update_ (void)
{
	unsigned int endtime;
	int			 samps;

	if (!snd_initialized)
		return;

	SDL_LockMutex (snd_mutex);

	if (!sound_started || (snd_blocked > 0))
		goto unlock_mutex;

	SNDDMA_LockBuffer ();
	if (!shm->buffer)
		goto unlock_mutex;

	// Updates DMA time
	GetSoundtime ();

	// check to make sure that we haven't overshot
	if (paintedtime < soundtime)
	{
		//	Con_Printf ("S_Update_ : overflow\n");
		paintedtime = soundtime;
	}

	// mix ahead of current position
	endtime = soundtime + (unsigned int)(_snd_mixahead.value * shm->speed);
	samps = shm->samples >> (shm->channels - 1);
	endtime = q_min (endtime, (unsigned int)(soundtime + samps));

	S_PaintChannels (endtime);

	SNDDMA_Submit ();

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

void S_BlockSound (void)
{
	SDL_LockMutex (snd_mutex);
	/* FIXME: do we really need the blocking at the
	 * driver level?
	 */
	if (sound_started && snd_blocked == 0) /* ++snd_blocked == 1 */
	{
		snd_blocked = 1;
		S_ClearBuffer ();
		if (shm)
			SNDDMA_BlockSound ();
	}
	SDL_UnlockMutex (snd_mutex);
}

void S_UnblockSound (void)
{
	SDL_LockMutex (snd_mutex);

	if (!sound_started || !snd_blocked)
		goto unlock_mutex;
	if (snd_blocked == 1) /* --snd_blocked == 0 */
	{
		snd_blocked = 0;
		SNDDMA_UnblockSound ();
		S_ClearBuffer ();
	}

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

/*
===============================================================================
S_ClearAll
===============================================================================
*/
void S_ClearAll (void)
{
	SDL_LockMutex (snd_mutex);

	for (int i = 0; i < num_sfx; ++i)
	{
		SAFE_FREE (known_sfx[i].cache);
	}

	SDL_UnlockMutex (snd_mutex);
}

/*
===============================================================================

console functions

===============================================================================
*/

static void S_Play (void)
{
	static int hash = 345;
	int		   i;
	char	   name[256];
	sfx_t	  *sfx;

	i = 1;
	while (i < Cmd_Argc ())
	{
		q_strlcpy (name, Cmd_Argv (i), sizeof (name));
		if (!strrchr (Cmd_Argv (i), '.'))
		{
			q_strlcat (name, ".wav", sizeof (name));
		}
		sfx = S_PrecacheSound (name);
		S_StartSound (hash++, 0, sfx, listener_origin, 1.0, 1.0);
		i++;
	}
}

static void S_PlayVol (void)
{
	static int hash = 543;
	int		   i;
	float	   vol;
	char	   name[256];
	sfx_t	  *sfx;

	i = 1;
	while (i < Cmd_Argc ())
	{
		q_strlcpy (name, Cmd_Argv (i), sizeof (name));
		if (!strrchr (Cmd_Argv (i), '.'))
		{
			q_strlcat (name, ".wav", sizeof (name));
		}
		sfx = S_PrecacheSound (name);
		vol = atof (Cmd_Argv (i + 1));
		S_StartSound (hash++, 0, sfx, listener_origin, vol, 1.0);
		i += 2;
	}
}

static void S_SoundList (void)
{
	int			i;
	sfx_t	   *sfx;
	sfxcache_t *sc;
	int			size;

	size_t total = 0;
	for (sfx = known_sfx, i = 0; i < num_sfx; i++, sfx++)
	{
		sc = (sfxcache_t *)sfx->cache;
		if (!sc)
			continue;
		size = sc->length * sc->width * (sc->stereo + 1);
		total += size;
		if (sc->loopstart >= 0)
			Con_SafePrintf ("L"); // johnfitz -- was Con_Printf
		else
			Con_SafePrintf (" ");											  // johnfitz -- was Con_Printf
		Con_SafePrintf ("(%2db) %9i : %s\n", sc->width * 8, size, sfx->name); // johnfitz -- was Con_Printf
	}
	Con_Printf ("%i sounds, %lu bytes\n", num_sfx, (unsigned long)total); // johnfitz -- added count
}

void S_LocalSound (const char *name)
{
	sfx_t *sfx;

	SDL_LockMutex (snd_mutex);

	if (nosound.value)
		goto unlock_mutex;
	if (!sound_started)
		goto unlock_mutex;

	sfx = S_PrecacheSound (name);
	if (!sfx)
	{
		Con_Printf ("S_LocalSound: can't cache %s\n", name);
		goto unlock_mutex;
	}
	S_StartSound (cl.viewentity, -1, sfx, vec3_origin, 1, 1);

unlock_mutex:
	SDL_UnlockMutex (snd_mutex);
}

void S_ClearPrecache (void) {}

void S_BeginPrecaching (void) {}

void S_EndPrecaching (void) {}
