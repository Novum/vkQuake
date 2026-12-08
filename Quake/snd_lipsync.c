/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
Lip sync in the game: a voice sound with a .lipsync beside it moves the face
of the entity that says it.

When a sound starts on an entity, its sidecar is looked for once
(sound/vo/foo.wav -> sound/vo/foo.lipsync) and kept. While the sound plays,
the time into it is the time since it was started, plus how far the mixer
was ahead of the speakers then, so the mouth moves with what is heard and
not with what is mixed. The renderer asks for an entity's morph weights as
it draws an .mdx: the curves are sampled by the names of the model's morphs.
A line stopped, or a sound of another kind on the same channel, lets the
face go back to rest over a moment rather than at once.

It needs the sound system to be running, as sounds do (S_PrecacheSound gives nothing back
without it), but not a speaker to hear: SDL's dummy audio driver will do.
See docs/lipsync.md.
*/
#include "quakedef.h"
#include "lipsync.h"
#include "mdx.h"

#define LIPSYNC_CACHE	512 /* sounds looked for */
#define LIPSYNC_VOICES	64	/* entities talking at once */
#define LIPSYNC_FADE	0.15 /* seconds to rest when a line is cut off */
#define LIPSYNC_LINGER	0.25 /* seconds a finished line is kept, for its last keys */

static cvar_t r_lipsync = {"r_lipsync", "1", CVAR_ARCHIVE};
static cvar_t r_lipsync_scale = {"r_lipsync_scale", "1", CVAR_ARCHIVE};
static cvar_t r_lipsync_offset = {"r_lipsync_offset", "0", CVAR_ARCHIVE};

static struct
{
	char	   sound[MAX_QPATH];
	lipsync_t *ls; /* NULL: looked for and not there, or refused */
} cache[LIPSYNC_CACHE];
static int cache_count;

typedef struct
{
	int				 entnum, entchannel;
	const lipsync_t *ls;
	double			 start; /* realtime the line is heard from */
	double			 stop;	/* realtime it was cut off, or 0 */
} voice_t;
static voice_t voices[LIPSYNC_VOICES];

/* The Faceposer's face, over whatever the entity is saying (faceposer.c). */
static struct
{
	int				 entnum;
	const lipsync_t *ls;
	float			 seconds;
} preview;

/* The last line each entity started, for `faceposer` with no sound given. */
#define LIPSYNC_LAST 64
static struct
{
	int	 entnum;
	char sound[MAX_QPATH];
} last_lines[LIPSYNC_LAST];
static int last_next;

void Lipsync_Preview (int entnum, const struct lipsync_s *ls, float seconds)
{
	preview.entnum = ls ? entnum : 0;
	preview.ls = ls;
	preview.seconds = seconds;
}

const char *Lipsync_LastLine (int entnum)
{
	for (int i = 0; i < LIPSYNC_LAST; ++i)
		if (last_lines[i].entnum == entnum && last_lines[i].sound[0])
			return last_lines[i].sound;
	return NULL;
}

static void Lipsync_NoteLine (int entnum, const char *sound)
{
	int at = -1;
	for (int i = 0; i < LIPSYNC_LAST && at < 0; ++i)
		if (last_lines[i].entnum == entnum)
			at = i;
	if (at < 0)
		at = last_next, last_next = (last_next + 1) % LIPSYNC_LAST;
	last_lines[at].entnum = entnum;
	q_strlcpy (last_lines[at].sound, sound, sizeof (last_lines[at].sound));
}

static lipsync_t *Lipsync_Load (const char *sound)
{
	for (int i = 0; i < cache_count; ++i)
		if (!strcmp (cache[i].sound, sound)) return cache[i].ls;

	char base[MAX_QPATH], path[MAX_QPATH];
	COM_StripExtension (sound, base, sizeof (base));
	q_snprintf (path, sizeof (path), "sound/%s.lipsync", base);
	lipsync_t	*ls = NULL;
	unsigned int path_id;
	byte		*data = COM_LoadFile (path, &path_id);
	if (data)
	{
		char why[256];
		ls = Lipsync_Read (data, (size_t)com_filesize, why, sizeof (why));
		if (!ls) Con_Warning ("%s: %s\n", path, why);
		Mem_Free (data);
	}
	if (cache_count == LIPSYNC_CACHE)
	{
		/* full: forget the oldest that nobody is saying */
		int drop = 0;
		for (; drop < cache_count; ++drop)
		{
			qboolean used = false;
			for (int v = 0; v < LIPSYNC_VOICES; ++v)
				used |= voices[v].ls && voices[v].ls == cache[drop].ls;
			if (!used) break;
		}
		if (drop == cache_count) return ls; /* every one in use: this one is not kept */
		Lipsync_Free (cache[drop].ls);
		memmove (&cache[drop], &cache[drop + 1], sizeof (cache[0]) * (size_t)(cache_count - drop - 1));
		--cache_count;
	}
	q_strlcpy (cache[cache_count].sound, sound, sizeof (cache[cache_count].sound));
	cache[cache_count++].ls = ls;
	return ls;
}

/* A sound's sidecar (read once, kept), or NULL: for the captions, which want what it says whether or not faces move. */
const struct lipsync_s *Lipsync_Get (const char *sound)
{
	return Lipsync_Load (sound);
}

static voice_t *Lipsync_Voice (int entnum)
{
	for (int i = 0; i < LIPSYNC_VOICES; ++i)
		if (voices[i].ls && voices[i].entnum == entnum) return &voices[i];
	return NULL;
}

void Lipsync_SoundStarted (int entnum, int entchannel, const char *sound, float delay)
{
	if (entnum <= 0 || !sound || !sound[0]) return;
	voice_t *v = Lipsync_Voice (entnum);
	if (!r_lipsync.value)
		return;
	const lipsync_t *ls = Lipsync_Load (sound);
	if (!ls)
	{
		/* another sound on the channel the line is on takes its place, as in the mixer */
		if (v && entchannel != 0 && v->entchannel == entchannel && !v->stop) v->stop = realtime;
		return;
	}
	Lipsync_NoteLine (entnum, sound);
	if (!v)
	{
		double oldest = DBL_MAX;
		for (int i = 0; i < LIPSYNC_VOICES; ++i)
		{
			if (!voices[i].ls)
			{
				v = &voices[i];
				break;
			}
			if (voices[i].start < oldest) oldest = voices[i].start, v = &voices[i];
		}
	}
	v->entnum = entnum;
	v->entchannel = entchannel;
	v->ls = ls;
	v->start = realtime + delay;
	v->stop = 0;
}

void Lipsync_SoundStopped (int entnum, int entchannel)
{
	voice_t *v = Lipsync_Voice (entnum);
	if (v && v->entchannel == entchannel && !v->stop) v->stop = realtime;
}

void Lipsync_StopAll (void)
{
	memset (voices, 0, sizeof (voices));
}

/* Drops every sidecar looked for, so lines baked again are read again. */
static void Lipsync_Reload_f (void)
{
	Lipsync_StopAll ();
	for (int i = 0; i < cache_count; ++i)
		Lipsync_Free (cache[i].ls);
	cache_count = 0;
	Con_Printf ("lip sync sidecars will be read again\n");
}

/* r_lipsync_scale times what fades a line (1 while it plays, down to 0 as it is cut off): what every weight of the
 * line is multiplied by, for a line played in the game and for the Faceposer's preview alike. Nothing clamps it. */
static float Lipsync_WeightScale (float fade)
{
	return fade * r_lipsync_scale.value;
}

/* Of each shape a line moves, how far the line has the face (fade, as it is cut off), into cover; NULL is none. */
static void Lipsync_Cover (const lipsync_t *ls, const int *map, float fade, int count, float *cover)
{
	if (!cover) return;
	for (int c = 0; c < ls->numcurves; ++c)
		if (map[c] >= 0 && map[c] < count && cover[map[c]] < fade) cover[map[c]] = fade;
}

/* The face weights an entity's lines give it now, added to weights (one for each morph of the model), and, if cover
 * is not NULL, how far the line has each shape it moves, 0 to 1, for what is under it (an animation clip's face).
 * False when the entity is not talking. */
qboolean Lipsync_MorphLayer (int entnum, const mdx_model_t *mdx, float *weights, float *cover)
{
	if (!mdx || !mdx->nummorphs)
		return false;
	if (preview.ls && preview.entnum == entnum)
	{
		int	 local[256];
		int *map = preview.ls->numcurves <= 256 ? local : (int *)malloc (sizeof (int) * (size_t)preview.ls->numcurves);
		if (!map)
			return false;
		const int bound = Lipsync_Bind (preview.ls, (const char (*)[LIPSYNC_NAME])mdx->morph_names, mdx->nummorphs, map);
		if (bound)
		{
			/* as loud as the game plays it: r_lipsync_scale (the timeline's curves stay the file's, unscaled) */
			Lipsync_AddWeights (preview.ls, map, preview.seconds, Lipsync_WeightScale (1.0f), weights);
			Lipsync_Cover (preview.ls, map, 1.0f, mdx->nummorphs, cover);
		}
		if (map != local)
			free (map);
		return bound > 0;
	}
	if (!r_lipsync.value)
		return false;
	const voice_t *v = Lipsync_Voice (entnum);
	if (!v) return false;
	const double t = realtime - v->start + r_lipsync_offset.value;
	if (t < 0.0) return false;
	float fade = 1.0f;
	if (v->stop)
	{
		fade = 1.0f - (float)((realtime - v->stop) / LIPSYNC_FADE);
		if (fade <= 0.0f) return false;
	}
	if (t > v->ls->duration + LIPSYNC_LINGER) return false;
	int	 local[256];
	int *map = v->ls->numcurves <= 256 ? local : (int *)malloc (sizeof (int) * (size_t)v->ls->numcurves);
	if (!map) return false;
	const int bound = Lipsync_Bind (v->ls, (const char (*)[LIPSYNC_NAME])mdx->morph_names, mdx->nummorphs, map);
	if (bound)
	{
		Lipsync_AddWeights (v->ls, map, (float)t, Lipsync_WeightScale (fade), weights);
		/* a line lingering past its end hands the face back over the linger */
		float hold = fade;
		if (t > v->ls->duration) hold *= 1.0f - (float)((t - v->ls->duration) / LIPSYNC_LINGER);
		Lipsync_Cover (v->ls, map, hold, mdx->nummorphs, cover);
	}
	if (map != local) free (map);
	return bound > 0;
}

qboolean Lipsync_MorphWeights (int entnum, const mdx_model_t *mdx, float *weights)
{
	return Lipsync_MorphLayer (entnum, mdx, weights, NULL);
}

/* Finished lines are let go of once a frame. */
void Lipsync_Frame (void)
{
	for (int i = 0; i < LIPSYNC_VOICES; ++i)
	{
		voice_t *v = &voices[i];
		if (!v->ls) continue;
		if ((v->stop && realtime - v->stop > LIPSYNC_FADE) || realtime - v->start > v->ls->duration + LIPSYNC_LINGER) v->ls = NULL;
	}
}

/* float lipsync_length (string sample): how long a sound's lip sync lasts in seconds, 0 if it has none */
float Lipsync_Length (const char *sound)
{
	const lipsync_t *ls = Lipsync_Load (sound);
	return ls ? ls->duration : 0.0f;
}

void PF_lipsync_length (void)
{
	G_FLOAT (OFS_RETURN) = Lipsync_Length (G_STRING (OFS_PARM0));
}

static void Lipsync_Info_f (void)
{
	int talking = 0;
	for (int i = 0; i < LIPSYNC_VOICES; ++i)
	{
		const voice_t *v = &voices[i];
		if (!v->ls) continue;
		Con_Printf ("entity %d channel %d: %s, %.2f of %.2f s%s\n", v->entnum, v->entchannel, v->ls->sound, realtime - v->start, v->ls->duration,
			v->stop ? ", stopping" : "");
		++talking;
	}
	int found = 0;
	for (int i = 0; i < cache_count; ++i)
		found += cache[i].ls != NULL;
	Con_Printf ("%d talking; %d sounds looked at, %d with lip sync\n", talking, cache_count, found);
}

/* lipsync_play <entity number> <sound>: says a line from an entity, as game code's sound () on its voice channel would */
static void Lipsync_Play_f (void)
{
	if (Cmd_Argc () != 3)
	{
		Con_Printf ("lipsync_play <entity number> <sound>\n");
		return;
	}
	const int ent = atoi (Cmd_Argv (1));
	if (cls.state != ca_connected || ent <= 0 || ent >= cl.num_entities)
	{
		Con_Printf ("lipsync_play: no entity %d\n", ent);
		return;
	}
	sfx_t *sfx = S_PrecacheSound (Cmd_Argv (2));
	if (!sfx)
	{
		Con_Printf ("lipsync_play: no sound %s\n", Cmd_Argv (2));
		return;
	}
	S_StartSound (ent, 2 /* CHAN_VOICE */, sfx, cl.entities[ent].origin, 1.0f, 1.0f /* ATTN_NORM */);
}

void Lipsync_Init (void)
{
	Cvar_RegisterVariable (&r_lipsync);
	Cvar_RegisterVariable (&r_lipsync_scale);
	Cvar_RegisterVariable (&r_lipsync_offset);
	Cmd_AddCommand ("lipsync_info", Lipsync_Info_f);
	Cmd_AddCommand ("lipsync_play", Lipsync_Play_f);
	Cmd_AddCommand ("lipsync_reload", Lipsync_Reload_f);
}
