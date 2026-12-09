/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Faceposer. See faceposer.h and docs/faceposer.md.
 *
 * The world goes on being drawn by the renderer as ever; this draws a panel over the lower part of the screen with
 * the line's waveform, its words and phonemes and the curves of its face shapes, and has the keys and the mouse while
 * it is up. The face it shows is the entity's own, moved by snd_lipsync.c from the document as it is now
 * (Lipsync_Preview), so every change is seen at once. The document is lipsync_edit.h's; the mouth made again from
 * the phonemes is lipsync_mouth.h's.
 */
#include "quakedef.h"
#include "faceposer.h"
#include "q_ctype.h"
#include "editor_ui.h"
#include "model_editor.h"
#include "lipsync_edit.h"
#include "lipsync_mouth.h"
#include "lipsync_align.h"
#include "caption.h"
#include "platform.h"
#include "mdx.h"
#include "editor_process.h"

#define LANES_MOST	 16
#define PINNED_MOST	 16
#define NAMES_MOST	 256
#define CORNERS_MOST 24576
#define DERIVE_EVERY 0.033 /* seconds between makings of the mouth while a phoneme is dragged */

static cvar_t fp_pause = {"fp_pause", "1", CVAR_ARCHIVE};
static cvar_t fp_autoderive = {"fp_autoderive", "1", CVAR_ARCHIVE};
static cvar_t fp_lanes = {"fp_lanes", "6", CVAR_ARCHIVE};
static cvar_t fp_panel = {"fp_panel", "0.5", CVAR_ARCHIVE};
static cvar_t fp_camera = {"fp_camera", "1", CVAR_ARCHIVE};
static cvar_t fp_cam_dist = {"fp_cam_dist", "40", CVAR_ARCHIVE};
static cvar_t fp_python = {"fp_python", "python3", CVAR_ARCHIVE};
static cvar_t fp_tools = {"fp_tools", "", CVAR_ARCHIVE};
static cvar_t fp_bake_args = {"fp_bake_args", "", CVAR_ARCHIVE};
static cvar_t fp_aligner = {"fp_aligner", "auto", CVAR_ARCHIVE}; /* auto (MFA, then MMS, then even spacing), mfa, mms or even */

#define FP_NEW_RATE	  60.0f /* keys a second of a line made here from a sound (the bake's own) */
#define FP_TEXT_MOST  2048	/* bytes of a transcript typed or pasted */
#define FP_LINE_WORDS 8192	/* bytes of a line's words joined, for the tool */

enum
{
	DRAG_NONE,
	DRAG_SCRUB,
	DRAG_PAN,
	DRAG_SPAN_MOVE,
	DRAG_SPAN_EDGE,
	DRAG_KEY,
	DRAG_ORBIT,
	DRAG_LIST
};

enum
{
	SEL_NONE = -1,
	SEL_WORD = LSE_WORDS,
	SEL_PHONE = LSE_PHONES,
	SEL_KEY = 2
};

typedef struct
{
	float x, y, w, h;
} rect_t;

enum
{
	JOB_REBAKE, /* bake --phones-from: the curves again, the phonemes as they are */
	JOB_LINE,	/* bake --text: the whole line aligned, words, phonemes and curves */
	JOB_WORDS	/* align --segment: only the words that are new or changed, in the time round them */
};

typedef struct
{
	const char *label, *tip;
	void (*press) (void);
	qboolean (*lit) (void);
	rect_t r;
} button_t;

static struct
{
	qboolean	   active;
	int			   entnum;
	char		   sound[MAX_QPATH];	/* vo/foo.wav */
	char		   path[MAX_QPATH];		/* sound/vo/foo.lipsync */
	char		   ospath[MAX_OSPATH];	/* where it is saved */
	char		   wavpath[MAX_OSPATH]; /* the sound's own file, for re-baking; "" if in a pak */
	lipsync_doc_t *doc;
	lipsync_t	  *ls; /* the document as it plays */
	lse_history_t  history;
	qboolean	   dirty;
	int			   serial; /* counts changes, for what is worked out from the document */

	float		  *wave;
	int			   wave_count, wave_rate;
	lsm_voice_t	  *voice;
	lsm_settings_t settings;
	float		  *ja, *li; /* JALI axes a frame, for the overlay */
	int			   axes_frames, axes_serial;
	sfx_t		  *sfx;

	float	 playhead;
	qboolean playing, looping;
	double	 play_real;
	float	 play_from, loop_a, loop_b;

	float view_start, view_len;

	int		 sel, sel_index, sel_curve, sel_key;
	int		 drag, drag_edge, drag_index, drag_curve;
	float	 drag_t, drag_value, drag_last_t;
	int		 drag_mouse_x, drag_mouse_y;
	qboolean drag_pushed, drag_changed_phones;
	double	 last_derive;

	qboolean typing;
	char	 typed[LSE_TEXT];
	int		 type_track, type_index;

	char  pinned[PINNED_MOST][LIPSYNC_NAME];
	int	  numpinned;
	char  names[NAMES_MOST][LIPSYNC_NAME]; /* the shapes list: the file's curves, then the model's other morphs */
	float activity[NAMES_MOST];
	int	  numnames, names_serial, list_scroll;
	char  lanes[LANES_MOST][LIPSYNC_NAME];
	int	  numlanes;

	qboolean camera, saved_view;
	float	 cam_yaw, cam_pitch, cam_dist;
	vec3_t	 face; /* the face's middle, in the model's space */
	qboolean have_face;
	qboolean paused_server;

	qboolean ctrl, shift, alt;
	int		 mouse_x, mouse_y;
	qboolean type_fresh; /* the first character typed takes the place of the old text */
	double	 click_time;
	int		 click_x, click_y;
	qboolean help, confirm_close;
	char	 status[256];
	double	 status_time;

	editor_process_t *bake;
	char			  bake_in[MAX_OSPATH], bake_out[MAX_OSPATH], bake_log[2048];
	size_t			  bake_log_size;
	int				  bake_kind;   /* JOB_* */
	int				  bake_serial; /* fp.serial when it began: a whole-line answer is for the line as it was */
	unsigned		  bake_hash;   /* of the windows a JOB_WORDS was asked for: the answer is for those */
	int				  bake_words;  /* the words it is working on */
	double			  bake_time;

	qboolean fresh;		 /* a line made here from its sound: no .lipsync yet */
	char	 seed[1024]; /* what a new line is offered to start from: the .txt or .lab beside it, or its caption */
	qboolean text_entry; /* the transcript box is open */
	char	 text[FP_TEXT_MOST];

	cb_context_t  *cbx;
	float		   s; /* pixels a unit */
	draw_corner_t *corners;
	int			   numcorners;

	rect_t panel, toolbar, ruler, wavebox, track[LSE_TRACKS], axes, lanebox, list, status_box, labels;
} fp;

static void FP_Status (const char *fmt, ...) FUNC_PRINTF (1, 2);
static void FP_Status (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	q_vsnprintf (fp.status, sizeof (fp.status), fmt, args);
	va_end (args);
	fp.status_time = realtime;
	Con_DPrintf ("faceposer: %s\n", fp.status);
}

/* ---- the document ---- */

static float FP_Duration (void)
{
	return fp.doc ? LSE_Duration (fp.doc) : 0.0f;
}

static void FP_Replay (void)
{
	char	   why[256];
	lipsync_t *ls = LSE_ToLipsync (fp.doc, why, sizeof (why));
	if (!ls)
	{
		FP_Status ("cannot play the line as it is: %s", why);
		return;
	}
	Lipsync_Preview (0, NULL, 0.0f);
	Lipsync_Free (fp.ls);
	fp.ls = ls;
	++fp.serial;
}

static void FP_Derive (qboolean full, qboolean quiet)
{
	if (!fp.doc)
		return;
	char why[256];
	if (!LSM_Rederive (fp.doc, fp.voice, &fp.settings, 0.004f, full, why, sizeof (why)))
	{
		FP_Status ("the mouth was not made again: %s", why);
		return;
	}
	if (!quiet)
		FP_Status (full ? "mouth made again from the phonemes alone" : "mouth made again from the phonemes");
}

/* Before a change: undo keeps the document as it is. */
static void FP_Before (const char *what)
{
	LSE_HistoryPush (&fp.history, fp.doc, what);
	fp.confirm_close = false;
}

/* After a change: the mouth follows the phonemes, the face plays it. */
static void FP_After (qboolean phones)
{
	if (phones && fp_autoderive.value)
		FP_Derive (false, true);
	fp.dirty = true;
	FP_Replay ();
}

static void FP_Undo (void)
{
	const char *what = LSE_Undo (&fp.history, &fp.doc);
	if (!what)
	{
		FP_Status ("nothing to undo");
		return;
	}
	fp.dirty = true;
	fp.sel = SEL_NONE;
	FP_Replay ();
	FP_Status ("undid %s", what);
}

static void FP_Redo (void)
{
	const char *what = LSE_Redo (&fp.history, &fp.doc);
	if (!what)
	{
		FP_Status ("nothing to redo");
		return;
	}
	fp.dirty = true;
	fp.sel = SEL_NONE;
	FP_Replay ();
	FP_Status ("redid %s", what);
}

/* ---- opening, saving, closing ---- */

static void FP_StopAudio (void)
{
	if (fp.playing)
		S_StopSound (cl.viewentity, 7);
	fp.playing = false;
}

static void FP_CancelBake (void);

static void FP_FreeLine (void)
{
	FP_CancelBake ();
	FP_StopAudio ();
	Lipsync_Preview (0, NULL, 0.0f);
	LSE_Free (fp.doc);
	fp.doc = NULL;
	Lipsync_Free (fp.ls);
	fp.ls = NULL;
	LSE_HistoryClear (&fp.history);
	free (fp.wave);
	fp.wave = NULL;
	fp.wave_count = 0;
	LSM_FreeVoice (fp.voice);
	fp.voice = NULL;
	free (fp.ja);
	free (fp.li);
	fp.ja = fp.li = NULL;
	fp.axes_frames = 0;
	fp.dirty = false;
	fp.fresh = false;
	fp.text_entry = false;
}

/* Where the face is on the model: the middle of what its mouth shapes move. */
static void FP_FindFace (void)
{
	fp.have_face = false;
	if (fp.entnum <= 0 || fp.entnum >= cl.num_entities || !cl.entities[fp.entnum].model)
		return;
	qmodel_t *m = cl.entities[fp.entnum].model;
	if (m->type != mod_alias)
		return;
	const aliashdr_t *hdr = (const aliashdr_t *)Mod_Extradata (m);
	if (!hdr || !hdr->mdx)
		return;
	const mdx_model_t *mdx = hdr->mdx;
	double			   sum[3] = {0, 0, 0};
	int				   count = 0;
	for (int d = 0; d < mdx->numdeltas; ++d)
	{
		const mdx_delta_t *delta = &mdx->deltas[d];
		const char		  *name = mdx->morph_names[delta->morph];
		if (strncmp (name, "jaw", 3) && strncmp (name, "mouth", 5))
			continue;
		if (delta->surface >= (uint32_t)mdx->numsurfaces)
			continue;
		const mdx_surface_t *surf = &mdx->surfaces[delta->surface];
		for (uint32_t v = 0; v < delta->count; ++v)
		{
			if (delta->vertices[v] >= surf->numverts)
				continue;
			const float *p = surf->positions + 3 * delta->vertices[v];
			sum[0] += p[0], sum[1] += p[1], sum[2] += p[2];
			++count;
		}
	}
	if (!count)
		return;
	for (int i = 0; i < 3; ++i)
		fp.face[i] = (float)(sum[i] / count);
	fp.have_face = true;
}

static void FP_LoadSound (void)
{
	char path[MAX_QPATH];
	q_snprintf (path, sizeof (path), "sound/%s", fp.sound);
	unsigned int id;
	byte		*data = COM_LoadFile (path, &id);
	fp.wavpath[0] = 0;
	if (!data)
	{
		FP_Status ("%s: no sound to show or measure; the mouth is made with the axes at rest", path);
		return;
	}
	char why[128];
	if (LSM_ReadWav (data, (size_t)com_filesize, &fp.wave, &fp.wave_count, &fp.wave_rate, why, sizeof (why)))
	{
		fp.voice = LSM_Measure (fp.wave, fp.wave_count, fp.wave_rate, fp.doc->rate, (int)fp.doc->frames);
		COM_FileOSPath (path, fp.wavpath, sizeof (fp.wavpath));
	}
	else
		FP_Status ("%s: %s", path, why);
	Mem_Free (data);
}

/* Words to start a line with that has none: the .txt or .lab beside its sound (as the bake looks), else its caption. */
static qboolean FP_Seed (const char *sound, char *out, size_t size)
{
	char					 base[MAX_QPATH], path[MAX_QPATH];
	static const char *const exts[] = {".txt", ".lab"};
	COM_StripExtension (sound, base, sizeof (base));
	for (int i = 0; i < 2; ++i)
	{
		q_snprintf (path, sizeof (path), "sound/%s%s", base, exts[i]);
		unsigned int id;
		byte		*data = COM_LoadFile (path, &id);
		if (!data)
			continue;
		const size_t n = q_min ((size_t)com_filesize, size - 1);
		memcpy (out, data, n);
		out[n] = 0;
		Mem_Free (data);
		qboolean words = false;
		for (char *p = out; *p; ++p)
		{
			if ((unsigned char)*p < 32)
				*p = ' ';
			words |= q_isalpha (*p);
		}
		if (words)
			return true;
	}
	return Caption_Lookup (sound, out, size);
}

/* A document for a sound with no .lipsync: empty, as long as the sound. */
static lipsync_doc_t *FP_NewDoc (const char *sound, char *why, size_t why_size)
{
	char path[MAX_QPATH];
	q_snprintf (path, sizeof (path), "sound/%s", sound);
	unsigned int id;
	byte		*data = COM_LoadFile (path, &id);
	if (!data)
	{
		q_snprintf (why, why_size, "there is no %s either", path);
		return NULL;
	}
	float		  *x;
	int			   count, rate;
	const qboolean ok = LSM_ReadWav (data, (size_t)com_filesize, &x, &count, &rate, why, why_size);
	Mem_Free (data);
	if (!ok)
		return NULL;
	free (x);
	lipsync_doc_t *doc = LSE_New (FP_NEW_RATE, (uint32_t)ceil ((double)count / (double)rate * FP_NEW_RATE) + 1, (uint32_t)rate, sound);
	if (!doc)
	{
		q_strlcpy (why, "out of memory", why_size);
		return NULL;
	}
	LSE_SetInfo (doc, "tool", "faceposer");
	LSE_SetInfo (doc, "aligner", "none");
	return doc;
}

static qboolean FP_Load (const char *sound)
{
	char base[MAX_QPATH], path[MAX_QPATH];
	COM_StripExtension (sound, base, sizeof (base));
	q_snprintf (path, sizeof (path), "sound/%s.lipsync", base);
	unsigned int   id;
	byte		  *data = COM_LoadFile (path, &id);
	char		   why[256];
	lipsync_doc_t *doc;
	qboolean	   fresh = false;
	if (!data)
	{
		/* no file: an empty line to put the words and their phonemes in (T, then A) */
		doc = FP_NewDoc (sound, why, sizeof (why));
		if (!doc)
		{
			Con_Printf ("faceposer: no %s, and no new line can be made from the sound: %s\n", path, why);
			return false;
		}
		fresh = true;
	}
	else
	{
		doc = LSE_Read (data, (size_t)com_filesize, why, sizeof (why));
		Mem_Free (data);
		if (!doc)
		{
			Con_Printf ("faceposer: %s: %s\n", path, why);
			return false;
		}
	}
	FP_FreeLine ();
	fp.doc = doc;
	fp.fresh = fresh;
	fp.seed[0] = 0;
	if (fresh)
		FP_Seed (sound, fp.seed, sizeof (fp.seed));
	q_strlcpy (fp.sound, sound, sizeof (fp.sound));
	q_strlcpy (fp.path, path, sizeof (fp.path));
	if (!COM_FileOSPath (path, fp.ospath, sizeof (fp.ospath)))
		q_snprintf (fp.ospath, sizeof (fp.ospath), "%s/%s", com_gamedir, path);
	LSM_Settings (fp.doc, &fp.settings);
	FP_LoadSound ();
	fp.sfx = S_PrecacheSound (sound);
	fp.playhead = 0.0f;
	fp.view_start = 0.0f;
	fp.view_len = q_max (FP_Duration (), 0.5f);
	fp.sel = SEL_NONE;
	fp.drag = DRAG_NONE;
	fp.typing = false;
	fp.list_scroll = 0;
	fp.dirty = false;
	FP_Replay ();
	if (fresh)
		FP_Status (
			"%s: no .lipsync yet: an empty line, %.2f s. T types its words%s, A puts the phonemes under them, Ctrl+S saves it", path, FP_Duration (),
			fp.seed[0] ? " (the caption's are offered)" : "");
	else
		FP_Status (
			"%s: %d words, %d phonemes, %d shapes, %.2f s", path, fp.doc->numspans[LSE_WORDS], fp.doc->numspans[LSE_PHONES], fp.doc->numcurves, FP_Duration ());
	return true;
}

static qboolean FP_WriteFile (const char *ospath, const void *data, size_t size)
{
	FILE *f = fopen (ospath, "wb");
	if (!f)
		return false;
	const qboolean ok = fwrite (data, 1, size, f) == size;
	return (fclose (f) == 0) && ok;
}

static void FP_Save (void)
{
	if (!fp.doc)
		return;
	if (LSM_Stale (fp.doc) && fp_autoderive.value)
		FP_Derive (false, true);
	size_t	 size;
	char	 why[256];
	uint8_t *data = LSE_Write (fp.doc, &size, why, sizeof (why));
	if (!data)
	{
		FP_Status ("not saved: %s", why);
		return;
	}
	/* what is there now is kept beside it */
	FILE *old = fopen (fp.ospath, "rb");
	if (old)
	{
		char bak[MAX_OSPATH + 8];
		q_snprintf (bak, sizeof (bak), "%s.bak", fp.ospath);
		FILE	*b = fopen (bak, "wb");
		byte	 chunk[8192];
		size_t	 n;
		qboolean ok = b != NULL;
		while (ok && (n = fread (chunk, 1, sizeof (chunk), old)) > 0)
			ok = fwrite (chunk, 1, n, b) == n;
		fclose (old);
		if (b)
			ok &= fclose (b) == 0;
		if (!ok)
		{
			free (data);
			FP_Status ("not saved: %s could not be written", bak);
			return;
		}
	}
	else
	{
		/* a new file: the folders it goes in made first */
		char dir[MAX_OSPATH];
		q_strlcpy (dir, fp.ospath, sizeof (dir));
		for (char *c = dir + 1; *c; c++)
			if (*c == '/' || *c == '\\')
			{
				const char was = *c;
				*c = 0;
				if (Sys_FileType (dir) != FS_ENT_DIRECTORY)
					Sys_mkdir (dir);
				*c = was;
			}
	}
	if (!FP_WriteFile (fp.ospath, data, size))
	{
		free (data);
		FP_Status ("not saved: %s could not be written", fp.ospath);
		return;
	}
	free (data);
	fp.dirty = false;
	fp.fresh = false;
	fp.confirm_close = false;
	/* the game reads it again, as lipsync_reload does */
	Cbuf_AddText ("lipsync_reload\n");
	FP_Status ("saved %s (%u bytes; the old one is %s.bak)", fp.ospath, (unsigned)size, COM_SkipPath (fp.ospath));
}

static void FP_Pause (qboolean on)
{
	if (on)
	{
		if (fp_pause.value && sv.active && !sv.paused)
		{
			sv.paused = true;
			MSG_WriteByte (&sv.reliable_datagram, svc_setpause);
			MSG_WriteByte (&sv.reliable_datagram, 1);
			fp.paused_server = true;
		}
	}
	else if (fp.paused_server)
	{
		fp.paused_server = false;
		if (sv.active && sv.paused)
		{
			sv.paused = false;
			MSG_WriteByte (&sv.reliable_datagram, svc_setpause);
			MSG_WriteByte (&sv.reliable_datagram, 0);
		}
	}
}

static void FP_CancelBake (void)
{
	if (!fp.bake)
		return;
	Editor_ProcessDestroy (fp.bake);
	fp.bake = NULL;
	if (fp.bake_in[0])
		remove (fp.bake_in);
	remove (fp.bake_out);
}

static void FP_Close (void)
{
	if (!fp.active)
		return;
	FP_CancelBake ();
	FP_FreeLine ();
	fp.active = false;
	Faceposer_View ();
	FP_Pause (false);
	fp.typing = false;
	fp.drag = DRAG_NONE;
	Key_ClearStates ();
	if (cls.state == ca_connected)
		IN_Activate ();
	else
		key_dest = key_console;
}

/* The entity with an .mdx face nearest the middle of the view, or 0. */
static int FP_PickEntity (void)
{
	vec3_t forward, right, up;
	AngleVectors (r_refdef.viewangles, forward, right, up);
	int	  best = 0;
	float best_cos = 0.5f;
	for (int i = 1; i < cl.num_entities; ++i)
	{
		const entity_t *e = &cl.entities[i];
		if (i == cl.viewentity || !e->model || e->model->type != mod_alias)
			continue;
		const aliashdr_t *hdr = (const aliashdr_t *)Mod_Extradata (e->model);
		if (!hdr || !hdr->mdx || !hdr->mdx->nummorphs)
			continue;
		vec3_t to;
		VectorSubtract (e->origin, r_refdef.vieworg, to);
		const float dist = VectorNormalize (to);
		if (dist > 2048.0f)
			continue;
		const float c = DotProduct (to, forward);
		if (c > best_cos)
			best_cos = c, best = i;
	}
	return best;
}

static void FP_Open (int entnum, const char *sound)
{
	if (cls.state != ca_connected)
	{
		Con_Printf ("faceposer: not in a game; load a map with the character in it\n");
		return;
	}
	if (EditorUI_IsActive () || ModelEditor_IsActive ())
	{
		Con_Printf ("faceposer: close the editor first\n");
		return;
	}
	if (entnum <= 0)
		entnum = FP_PickEntity ();
	if (entnum <= 0 || entnum >= cl.num_entities)
	{
		Con_Printf ("faceposer: no face to pose; look at a character or give its entity number (\"entities\" lists them)\n");
		return;
	}
	if (!sound || !sound[0])
		sound = Lipsync_LastLine (entnum);
	if (!sound || !sound[0])
	{
		Con_Printf ("faceposer: entity %d has said nothing yet: give the sound, faceposer %d vo/line.wav\n", entnum, entnum);
		return;
	}
	char line[MAX_QPATH];
	q_strlcpy (line, sound, sizeof (line));
	if (fp.active && fp.dirty)
	{
		Con_Printf ("faceposer: %s has changes not saved: faceposer_save, or faceposer_close and open it again\n", fp.path);
		return;
	}
	if (!FP_Load (line))
		return;
	fp.entnum = entnum;
	S_StopSound (entnum, 2 /* CHAN_VOICE */);
	FP_FindFace ();
	if (!fp.active)
	{
		Key_ClearStates ();
		fp.active = true;
		fp.camera = fp_camera.value != 0 && fp.have_face;
		fp.cam_yaw = 0.0f;
		fp.cam_pitch = 0.0f;
		fp.cam_dist = fp_cam_dist.value > 4.0f ? fp_cam_dist.value : 40.0f;
		fp.help = false;
		fp.ctrl = fp.shift = fp.alt = false;
		FP_Pause (true);
	}
	/* opened from the console: the Faceposer has the keys once the console is put away */
	if (key_dest != key_console)
		key_dest = key_game;
	IN_Deactivate (true);
}

/* ---- playback ---- */

static void FP_Play (float from)
{
	FP_StopAudio ();
	const float dur = FP_Duration ();
	if (from >= dur - 0.01f)
		from = 0.0f;
	fp.loop_a = 0.0f, fp.loop_b = dur;
	if (fp.sel == SEL_WORD || fp.sel == SEL_PHONE)
	{
		const lse_span_t *s = &fp.doc->spans[fp.sel][fp.sel_index];
		if (fp.looping)
		{
			fp.loop_a = q_max (0.0f, s->start - 0.15f), fp.loop_b = q_min (dur, s->end + 0.15f);
			if (from < fp.loop_a || from > fp.loop_b)
				from = fp.loop_a;
		}
	}
	float latency = 0.0f;
	if (fp.sfx)
		latency = S_StartSoundAt (cl.viewentity, 7, fp.sfx, vec3_origin, 1.0f, 0.0f, from);
	fp.play_from = from;
	fp.play_real = realtime + latency;
	fp.playing = true;
}

static void FP_TogglePlay (void)
{
	if (fp.playing)
		FP_StopAudio ();
	else
		FP_Play (fp.playhead);
}

static void FP_PlayFrame (void)
{
	if (!fp.playing)
		return;
	float t = fp.play_from + (float)(realtime - fp.play_real);
	if (t < fp.play_from)
		t = fp.play_from; /* before the speakers have it */
	if (t >= fp.loop_b)
	{
		if (fp.looping)
		{
			FP_Play (fp.loop_a);
			t = fp.loop_a;
		}
		else
		{
			FP_StopAudio ();
			t = fp.loop_b;
		}
	}
	fp.playhead = t;
	/* the view follows the playhead past its edge */
	if (t > fp.view_start + fp.view_len)
		fp.view_start = q_min (t - fp.view_len * 0.1f, q_max (0.0f, FP_Duration () - fp.view_len));
	if (t < fp.view_start)
		fp.view_start = q_max (0.0f, t - fp.view_len * 0.1f);
}

/* ---- layout ---- */

static float U (float units)
{
	return units * fp.s;
}

static void FP_Layout (void)
{
	fp.s = q_max (1.0f, (float)glheight / 900.0f);
	const float frac = CLAMP (0.25f, fp_panel.value, 0.85f);
	const float top = floorf ((float)glheight * (1.0f - frac));
	fp.panel = (rect_t){0, top, (float)glwidth, (float)glheight - top};
	const float left = U (120), right = U (170), tl_w = q_max (U (100), (float)glwidth - left - right);
	float		y = top;
	fp.toolbar = (rect_t){0, y, (float)glwidth, U (26)};
	y += U (28);
	fp.ruler = (rect_t){left, y, tl_w, U (16)};
	y += U (16);
	fp.wavebox = (rect_t){left, y, tl_w, U (54)};
	y += U (56);
	fp.track[LSE_WORDS] = (rect_t){left, y, tl_w, U (22)};
	y += U (24);
	fp.track[LSE_PHONES] = (rect_t){left, y, tl_w, U (22)};
	y += U (24);
	fp.axes = (rect_t){left, y, tl_w, U (16)};
	y += U (18);
	const float bottom = (float)glheight - U (20);
	fp.lanebox = (rect_t){left, y, tl_w, q_max (U (40), bottom - y)};
	fp.labels = (rect_t){0, y, left, fp.lanebox.h};
	fp.list = (rect_t){left + tl_w, fp.ruler.y, right, bottom - fp.ruler.y};
	fp.status_box = (rect_t){0, bottom, (float)glwidth, (float)glheight - bottom};
}

static qboolean In (const rect_t *r, float x, float y)
{
	return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static float FP_TimeToX (float t)
{
	return fp.ruler.x + (t - fp.view_start) / fp.view_len * fp.ruler.w;
}

static float FP_XToTime (float x)
{
	return fp.view_start + (x - fp.ruler.x) / fp.ruler.w * fp.view_len;
}

static void FP_ClampView (void)
{
	const float dur = q_max (FP_Duration (), 0.05f);
	fp.view_len = CLAMP (0.05f, fp.view_len, dur);
	fp.view_start = CLAMP (0.0f, fp.view_start, dur - fp.view_len);
}

static void FP_Zoom (float factor, float about)
{
	const float t = FP_XToTime (about);
	fp.view_len *= factor;
	FP_ClampView ();
	fp.view_start = t - (about - fp.ruler.x) / fp.ruler.w * fp.view_len;
	FP_ClampView ();
}

/* ---- the shapes and their lanes ---- */

static float FP_Activity (int curve)
{
	const lse_curve_t *cv = &fp.doc->curves[curve];
	float			   area = 0.0f;
	for (int k = 1; k < cv->numkeys; ++k)
		area += (cv->keys[k].value + cv->keys[k - 1].value) * 0.5f * (float)(cv->keys[k].frame - cv->keys[k - 1].frame);
	return area;
}

static const mdx_model_t *FP_Model (void)
{
	if (fp.entnum <= 0 || fp.entnum >= cl.num_entities || !cl.entities[fp.entnum].model || cl.entities[fp.entnum].model->type != mod_alias)
		return NULL;
	const aliashdr_t *hdr = (const aliashdr_t *)Mod_Extradata (cl.entities[fp.entnum].model);
	return hdr ? hdr->mdx : NULL;
}

static qboolean FP_Pinned (const char *name)
{
	for (int i = 0; i < fp.numpinned; ++i)
		if (!strcmp (fp.pinned[i], name))
			return true;
	return false;
}

static void FP_TogglePin (const char *name)
{
	for (int i = 0; i < fp.numpinned; ++i)
		if (!strcmp (fp.pinned[i], name))
		{
			memmove (&fp.pinned[i], &fp.pinned[i + 1], sizeof (fp.pinned[0]) * (size_t)(fp.numpinned - i - 1));
			--fp.numpinned;
			return;
		}
	if (fp.numpinned == PINNED_MOST)
		memmove (&fp.pinned[0], &fp.pinned[1], sizeof (fp.pinned[0]) * (PINNED_MOST - 1)), --fp.numpinned;
	q_strlcpy (fp.pinned[fp.numpinned++], name, LIPSYNC_NAME);
}

static void FP_Names (void)
{
	if (fp.names_serial == fp.serial && fp.numnames)
		return;
	fp.names_serial = fp.serial;
	fp.numnames = 0;
	/* the file's curves, most active first */
	for (int i = 0; i < fp.doc->numcurves && fp.numnames < NAMES_MOST; ++i)
	{
		const float a = FP_Activity (i);
		int			at = fp.numnames;
		while (at > 0 && fp.activity[at - 1] < a)
			--at;
		memmove (&fp.names[at + 1], &fp.names[at], sizeof (fp.names[0]) * (size_t)(fp.numnames - at));
		memmove (&fp.activity[at + 1], &fp.activity[at], sizeof (fp.activity[0]) * (size_t)(fp.numnames - at));
		q_strlcpy (fp.names[at], fp.doc->curves[i].name, LIPSYNC_NAME);
		fp.activity[at] = a;
		++fp.numnames;
	}
	/* then the model's morphs the line does not move (not its visemes: curves are of FACS shapes) */
	const mdx_model_t *mdx = FP_Model ();
	for (int i = 0; mdx && i < mdx->nummorphs && fp.numnames < NAMES_MOST; ++i)
	{
		const char *name = mdx->morph_names[i];
		if (!strncmp (name, "V_", 2) || LSE_FindCurve (fp.doc, name) >= 0)
			continue;
		q_strlcpy (fp.names[fp.numnames], name, LIPSYNC_NAME);
		fp.activity[fp.numnames++] = -1.0f;
	}
	/* the lanes: pinned shapes, then the most active */
	const int most = CLAMP (1, (int)fp_lanes.value, LANES_MOST);
	fp.numlanes = 0;
	for (int i = 0; i < fp.numpinned && fp.numlanes < most; ++i)
		q_strlcpy (fp.lanes[fp.numlanes++], fp.pinned[i], LIPSYNC_NAME);
	for (int i = 0; i < fp.numnames && fp.numlanes < most; ++i)
		if (fp.activity[i] >= 0.0f && !FP_Pinned (fp.names[i]))
			q_strlcpy (fp.lanes[fp.numlanes++], fp.names[i], LIPSYNC_NAME);
}

static float FP_LaneHeight (void)
{
	return fp.numlanes ? fp.lanebox.h / (float)fp.numlanes : fp.lanebox.h;
}

static rect_t FP_Lane (int i)
{
	const float h = FP_LaneHeight ();
	return (rect_t){fp.lanebox.x, fp.lanebox.y + h * (float)i, fp.lanebox.w, h};
}

static float FP_ValueToY (const rect_t *lane, float v)
{
	return lane->y + lane->h - U (3) - v * (lane->h - U (6));
}

static float FP_YToValue (const rect_t *lane, float y)
{
	return CLAMP (0.0f, (lane->y + lane->h - U (3) - y) / (lane->h - U (6)), 1.0f);
}

/* ---- the JALI overlay ---- */

static void FP_Axes (void)
{
	if (fp.axes_serial == fp.serial && fp.ja)
		return;
	fp.axes_serial = fp.serial;
	const int n = (int)fp.doc->frames;
	if (n <= 0)
		return;
	if (fp.axes_frames != n)
	{
		free (fp.ja), free (fp.li);
		fp.ja = (float *)malloc (sizeof (float) * (size_t)n);
		fp.li = (float *)malloc (sizeof (float) * (size_t)n);
		fp.axes_frames = n;
	}
	float *mouth = (float *)malloc (sizeof (float) * (size_t)n * (size_t)LSM_NumMouth ());
	if (!fp.ja || !fp.li || !mouth || !LSM_Precise (fp.doc->spans[LSE_PHONES], fp.doc->numspans[LSE_PHONES], fp.voice, &fp.settings, n, mouth, fp.ja, fp.li))
	{
		free (fp.ja), free (fp.li);
		fp.ja = fp.li = NULL;
		fp.axes_frames = 0;
	}
	free (mouth);
}

/* ---- re-baking with the bake tool ---- */

static qboolean FP_ToolsDir (char *out, size_t size)
{
	char		try[MAX_OSPATH], probe[MAX_OSPATH + 32];
	const char *bases[3] = {fp_tools.string, NULL, NULL};
#ifdef USE_SDL3
	const char *exe = SDL_GetBasePath ();
#else
	char *exe = SDL_GetBasePath ();
#endif
	char from_exe[MAX_OSPATH] = "", from_base[MAX_OSPATH] = "";
	if (exe)
		q_snprintf (from_exe, sizeof (from_exe), "%s../Tools/lipsync", exe);
#ifndef USE_SDL3
	SDL_free (exe);
#endif
	q_snprintf (from_base, sizeof (from_base), "%s/Tools/lipsync", host_parms->basedir);
	bases[1] = from_exe, bases[2] = from_base;
	for (int i = 0; i < 3; ++i)
	{
		if (!bases[i] || !bases[i][0])
			continue;
		q_strlcpy (try, bases[i], sizeof (try));
		q_snprintf (probe, sizeof (probe), "%s/quiver_lipsync/cli.py", try);
		if (Sys_FileType (probe) & FS_ENT_FILE)
		{
			q_strlcpy (out, try, size);
			return true;
		}
	}
	return false;
}

/* A message, and the console's too: the answer of a job that ran a while is not seen by whoever asked from the console. */
static void FP_Report (const char *fmt, ...) FUNC_PRINTF (1, 2);
static void FP_Report (const char *fmt, ...)
{
	va_list args;
	va_start (args, fmt);
	q_vsnprintf (fp.status, sizeof (fp.status), fmt, args);
	va_end (args);
	fp.status_time = realtime;
	Con_Printf ("faceposer: %s\n", fp.status);
}

static const char bake_code[] = "import sys; sys.path.insert(0, sys.argv.pop(1)); from quiver_lipsync import cli; sys.exit(cli.main())";

/* The tool and the sound's file, for a job that runs the tool. */
static qboolean FP_ToolReady (char *tools, size_t size, char *why, size_t why_size)
{
	if (!FP_ToolsDir (tools, size))
	{
		q_strlcpy (why, "Tools/lipsync not found (fp_tools is the folder of it)", why_size);
		return false;
	}
	if (!fp.wavpath[0])
	{
		q_strlcpy (why, "the sound is not a file of its own (in a pak?)", why_size);
		return false;
	}
	return true;
}

static void FP_JobStarted (int kind, int words)
{
	fp.bake_log_size = 0;
	fp.bake_kind = kind;
	fp.bake_serial = fp.serial;
	fp.bake_words = words;
	fp.bake_time = realtime;
}

static void FP_Rebake (void)
{
	if (!fp.doc)
		return;
	if (fp.bake)
	{
		FP_Status ("%s is running already", fp.bake_kind == JOB_REBAKE ? "a re-bake" : "an auto-align");
		return;
	}
	char tools[MAX_OSPATH], why[256];
	if (!FP_ToolReady (tools, sizeof (tools), why, sizeof (why)))
	{
		FP_Status ("re-bake: %s", why);
		return;
	}
	q_snprintf (fp.bake_in, sizeof (fp.bake_in), "%s.faceposer-in.lipsync", fp.ospath);
	q_snprintf (fp.bake_out, sizeof (fp.bake_out), "%s.faceposer-out.lipsync", fp.ospath);
	size_t	 size;
	uint8_t *data = LSE_Write (fp.doc, &size, why, sizeof (why));
	if (!data || !FP_WriteFile (fp.bake_in, data, size))
	{
		free (data);
		FP_Status ("re-bake: could not write %s", fp.bake_in);
		return;
	}
	free (data);
	const char *argv[48];
	int			argc = 0;
	argv[argc++] = fp_python.string;
	argv[argc++] = "-c";
	argv[argc++] = bake_code;
	argv[argc++] = tools;
	argv[argc++] = "bake";
	argv[argc++] = fp.wavpath;
	argv[argc++] = "--phones-from";
	argv[argc++] = fp.bake_in;
	argv[argc++] = "-o";
	argv[argc++] = fp.bake_out;
	argv[argc++] = "--sound-name";
	argv[argc++] = fp.sound;
	argv[argc++] = "--fps";
	char fps[32];
	q_snprintf (fps, sizeof (fps), "%g", fp.doc->rate);
	argv[argc++] = fps;
	static char extra[1024];
	q_strlcpy (extra, fp_bake_args.string, sizeof (extra));
	for (char *p = strtok (extra, " \t"); p && argc < 46; p = strtok (NULL, " \t"))
		argv[argc++] = p;
	argv[argc] = NULL;
	fp.bake = Editor_ProcessStart (argv, why, sizeof (why));
	if (!fp.bake)
	{
		remove (fp.bake_in);
		FP_Status ("re-bake: %s", why);
		return;
	}
	FP_JobStarted (JOB_REBAKE, 0);
	FP_Status ("re-baking %s with the phonemes as they are...", fp.sound);
}

/* What the tool wrote, as a document (and the files it was given gone), or NULL with the reason. */
static lipsync_doc_t *FP_ReadOut (char *why, size_t why_size)
{
	FILE *f = fopen (fp.bake_out, "rb");
	byte *data = NULL;
	long  size = 0;
	if (f)
	{
		fseek (f, 0, SEEK_END);
		size = ftell (f);
		fseek (f, 0, SEEK_SET);
		data = (byte *)malloc (size > 0 ? (size_t)size : 1);
		if (data && fread (data, 1, (size_t)size, f) != (size_t)size)
			free (data), data = NULL;
		fclose (f);
	}
	if (fp.bake_in[0])
		remove (fp.bake_in);
	remove (fp.bake_out);
	q_strlcpy (why, "nothing was written", why_size);
	lipsync_doc_t *doc = data ? LSE_Read (data, (size_t)size, why, why_size) : NULL;
	free (data);
	return doc;
}

/* The curves of a bake, and what baked them, into the document; its words, phonemes, caption and the rest stay as they
 * are. A bake without Audio2Face (not installed here, say) does not take the face it made away: the line keeps its own
 * around the mouth. The caller has done FP_Before. Returns whether it kept the face. */
static qboolean FP_TakeBaked (lipsync_doc_t *baked)
{
	const char	  *was = LSE_Info (fp.doc, "expressive"), *now = LSE_Info (baked, "expressive");
	const qboolean keep_face = was && strchr (was, '+') && !(now && strchr (now, '+'));
	char		   kept_expressive[128] = "";
	if (keep_face)
		q_strlcpy (kept_expressive, was, sizeof (kept_expressive));
	if (keep_face)
		for (int i = 0; i < fp.doc->numcurves; ++i)
		{
			lse_curve_t *old = &fp.doc->curves[i];
			if (LSM_IsMouth (old->name))
				continue;
			const int j = LSE_AddCurve (baked, old->name);
			if (j < 0)
				continue;
			free (baked->curves[j].keys);
			baked->curves[j] = *old;
			old->keys = NULL;
		}
	for (int i = 0; i < fp.doc->numcurves; ++i)
		free (fp.doc->curves[i].keys);
	free (fp.doc->curves);
	fp.doc->curves = baked->curves;
	fp.doc->numcurves = baked->numcurves;
	baked->curves = NULL;
	baked->numcurves = 0;
	for (int i = 0; i < baked->numinfo; ++i)
		LSE_SetInfo (fp.doc, baked->info[i].key, baked->info[i].value);
	free (fp.doc->derived);
	fp.doc->derived = baked->derived;
	fp.doc->numderived = baked->numderived;
	baked->derived = NULL;
	baked->numderived = 0;
	if (keep_face)
		LSE_SetInfo (fp.doc, "expressive", kept_expressive);
	LSM_Settings (fp.doc, &fp.settings);
	return keep_face;
}

static void FP_RebakeFinished (void)
{
	char		   why[256];
	lipsync_doc_t *baked = FP_ReadOut (why, sizeof (why));
	if (!baked)
	{
		FP_Status ("re-bake: %s", why);
		return;
	}
	const char *now = LSE_Info (baked, "expressive");
	char		now_copy[128];
	q_strlcpy (now_copy, now ? now : "?", sizeof (now_copy));
	FP_Before ("re-bake");
	const qboolean keep_face = FP_TakeBaked (baked);
	LSE_Free (baked);
	FP_After (false);
	if (keep_face)
		FP_Status ("re-baked: the mouth; the bake had no Audio2Face (%s), so the face around it is the line's own", now_copy);
	else
		FP_Status ("re-baked: %d shapes", fp.doc->numcurves);
}

/* ---- the words of a line, and their phonemes put under them ---- */

/* Where the voice is in the sound: its first and last 10 ms with more than 35 dB below the loudest, or -1 for both. */
static void FP_Speech (float *a, float *b)
{
	*a = *b = -1.0f;
	if (!fp.wave || fp.wave_rate <= 0)
		return;
	const int hop = q_max (1, fp.wave_rate / 100), n = fp.wave_count / hop;
	if (n < 2)
		return;
	float *rms = (float *)malloc (sizeof (float) * (size_t)n);
	if (!rms)
		return;
	float peak = 0.0f;
	for (int i = 0; i < n; ++i)
	{
		double sum = 0.0;
		for (int j = 0; j < hop; ++j)
			sum += (double)fp.wave[i * hop + j] * (double)fp.wave[i * hop + j];
		rms[i] = (float)sqrt (sum / hop);
		peak = q_max (peak, rms[i]);
	}
	if (peak > 1e-4f)
	{
		const float thr = peak * 0.0178f;
		int			first = -1, last = -1;
		for (int i = 0; i < n; ++i)
			if (rms[i] > thr)
			{
				if (first < 0)
					first = i;
				last = i;
			}
		if (first >= 0)
			*a = (float)(first * hop) / (float)fp.wave_rate, *b = (float)((last + 1) * hop) / (float)fp.wave_rate;
	}
	free (rms);
}

static int FP_Unaligned (void)
{
	int n = 0;
	for (int i = 0; i < fp.doc->numspans[LSE_WORDS]; ++i)
	{
		int first, count;
		LSE_PhonesOfWord (fp.doc, i, &first, &count);
		n += fp.doc->spans[LSE_WORDS][i].unaligned || !count;
	}
	return n;
}

/* The words a line has, or what it is offered to start with: the words as typed, else the caption's. */
static void FP_LineText (char *out, size_t size)
{
	LSA_Transcript (fp.doc, out, size);
	if (!out[0])
		q_strlcpy (out, fp.seed, size);
}

/* The words of a line as the text says: those that stay stay, with their phonemes; those that are new have a guess at
 * theirs at once (the aligner, A, puts them where they are said). One step to undo. */
static qboolean FP_SetWords (const char *text)
{
	char		   why[256];
	float		   a, b;
	lipsync_doc_t *before = LSE_Clone (fp.doc);
	if (!before)
		return false;
	FP_Speech (&a, &b);
	FP_Before ("set the words");
	const int n = LSA_SetTranscript (fp.doc, text, a, b, why, sizeof (why));
	if (n < 0)
	{
		LSE_HistoryDrop (&fp.history);
		LSE_Free (before);
		FP_Status ("the words were not set: %s", why);
		return false;
	}
	LSA_Guess (fp.doc, 0);
	char line[FP_LINE_WORDS];
	LSA_Transcript (fp.doc, line, sizeof (line));
	LSE_SetInfo (fp.doc, "transcript", line);
	const qboolean same = LSE_Equal (before, fp.doc) && !n;
	LSE_Free (before);
	if (same)
	{
		LSE_HistoryDrop (&fp.history);
		FP_Status ("those are the line's words already");
		return true;
	}
	FP_After (true);
	fp.sel = SEL_NONE;
	if (n)
		FP_Status ("%d word%s new or changed: guessed phonemes for now; A puts them where they are said", n, n == 1 ? "" : "s");
	else
		FP_Status ("words taken out; the others keep their phonemes");
	return true;
}

static void FP_OpenText (void)
{
	if (!fp.doc || fp.bake)
	{
		if (fp.bake)
			FP_Status ("wait for the %s to finish", fp.bake_kind == JOB_REBAKE ? "re-bake" : "auto-align");
		return;
	}
	FP_LineText (fp.text, sizeof (fp.text));
	fp.text_entry = true;
	fp.typing = false;
	fp.drag = DRAG_NONE;
	FP_StopAudio ();
}

static unsigned FP_Hash (unsigned h, const void *p, size_t n)
{
	const unsigned char *c = (const unsigned char *)p;
	for (size_t i = 0; i < n; ++i)
		h = (h ^ c[i]) * 16777619u;
	return h;
}

/* A name for the windows as they are, with their words: an answer is only for the windows it was asked for. */
static unsigned FP_WindowsHash (const lsa_window_t *win, int n)
{
	unsigned h = 2166136261u;
	for (int k = 0; k < n; ++k)
	{
		const int q[4] = {win[k].first, win[k].count, (int)lrintf (win[k].start * 1000.0f), (int)lrintf (win[k].end * 1000.0f)};
		h = FP_Hash (h, q, sizeof (q));
		for (int i = 0; i < win[k].count; ++i)
			h = FP_Hash (h, fp.doc->spans[LSE_WORDS][win[k].first + i].text, strlen (fp.doc->spans[LSE_WORDS][win[k].first + i].text) + 1);
	}
	return h;
}

/* Starts the tool on the whole line (words as the line has them: bake --text) or on stretches of it (align --segment).
 * Returns false with the reason when it could not be run at all. */
static qboolean FP_AlignLaunch (int kind, const lsa_window_t *win, int numwin, char *why, size_t why_size)
{
	char tools[MAX_OSPATH];
	if (!FP_ToolReady (tools, sizeof (tools), why, why_size))
		return false;
	const char **argv = (const char **)calloc ((size_t)(24 + 4 * numwin), sizeof (char *));
	char	   **own = (char **)calloc ((size_t)(3 * numwin + 4), sizeof (char *));
	int			 argc = 0, nown = 0;
	if (!argv || !own)
	{
		free (argv);
		free (own);
		q_strlcpy (why, "out of memory", why_size);
		return false;
	}
	q_snprintf (fp.bake_in, sizeof (fp.bake_in), "%s", "");
	q_snprintf (fp.bake_out, sizeof (fp.bake_out), "%s.faceposer-out.lipsync", fp.ospath);
	argv[argc++] = fp_python.string;
	argv[argc++] = "-c";
	argv[argc++] = bake_code;
	argv[argc++] = tools;
	char fps[32];
	q_snprintf (fps, sizeof (fps), "%g", fp.doc->rate);
	if (kind == JOB_LINE)
	{
		char *text = (char *)malloc (FP_LINE_WORDS);
		if (text)
		{
			LSA_Transcript (fp.doc, text, FP_LINE_WORDS);
			own[nown++] = text;
		}
		argv[argc++] = "bake";
		argv[argc++] = fp.wavpath;
		argv[argc++] = "--text";
		argv[argc++] = text ? text : "";
	}
	else
	{
		argv[argc++] = "align";
		argv[argc++] = fp.wavpath;
		for (int k = 0; k < numwin; ++k)
		{
			char *a = (char *)malloc (32), *b = (char *)malloc (32), *text = (char *)malloc ((size_t)win[k].count * LSE_TEXT + 1);
			if (!a || !b || !text)
			{
				free (a), free (b), free (text);
				continue;
			}
			own[nown++] = a, own[nown++] = b, own[nown++] = text;
			q_snprintf (a, 32, "%.4f", win[k].start);
			q_snprintf (b, 32, "%.4f", win[k].end);
			LSA_WindowText (fp.doc, &win[k], text, (size_t)win[k].count * LSE_TEXT + 1);
			argv[argc++] = "--segment";
			argv[argc++] = a;
			argv[argc++] = b;
			argv[argc++] = text;
		}
	}
	argv[argc++] = "-o";
	argv[argc++] = fp.bake_out;
	argv[argc++] = "--sound-name";
	argv[argc++] = fp.sound;
	argv[argc++] = "--fps";
	argv[argc++] = fps;
	if (strcmp (fp_aligner.string, "auto") && fp_aligner.string[0])
	{
		argv[argc++] = "--aligner";
		argv[argc++] = fp_aligner.string;
	}
	static char extra[1024];
	if (kind == JOB_LINE)
	{
		q_strlcpy (extra, fp_bake_args.string, sizeof (extra));
		for (char *p = strtok (extra, " \t"); p && argc < 20 + 4 * numwin; p = strtok (NULL, " \t"))
			argv[argc++] = p;
	}
	argv[argc] = NULL;
	fp.bake = Editor_ProcessStart (argv, why, why_size);
	for (int i = 0; i < nown; ++i)
		free (own[i]);
	free (own);
	free (argv);
	return fp.bake != NULL;
}

/* No aligner to ask, or it failed: the in-engine guess (spelling rules, the phonemes spread over each word's time), for
 * the words that are new or changed, or for all of them. The mouth follows. One step to undo. */
static void FP_GuessWords (const char *why, qboolean all)
{
	FP_Before ("auto-align (guess)");
	if (all)
		for (int i = 0; i < fp.doc->numspans[LSE_WORDS]; ++i)
			fp.doc->spans[LSE_WORDS][i].unaligned = 1;
	const int n = LSA_Guess (fp.doc, 1);
	if (!n)
	{
		LSE_HistoryDrop (&fp.history);
		FP_Report ("auto-align: %s", why);
		return;
	}
	LSE_SetInfo (fp.doc, "aligner", "guess");
	FP_Derive (false, true);
	FP_After (false);
	FP_Report (
		"auto-align: %s; guessed %d word%s' phonemes in the engine instead (spelling rules, spread evenly over each word's time)", why, n, n == 1 ? "" : "s");
}

static void FP_LastLine (char *out, size_t size)
{
	const char *last = fp.bake_log;
	for (const char *p = fp.bake_log; *p; ++p)
		if (*p == '\n' && p[1])
			last = p + 1;
	q_strlcpy (out, last, size);
	for (char *p = out; *p; ++p)
		if (*p == '\n' || *p == '\r')
			*p = 0;
}

/* Which aligner the tool says it used ("aligned 1 line(s) with mms in 41.9 s"). */
static void FP_AlignerUsed (char *out, size_t size)
{
	q_strlcpy (out, "an aligner", size);
	const char *p = strstr (fp.bake_log, "aligned ");
	if (!p || !(p = strstr (p, " with ")))
		return;
	p += 6;
	size_t n = 0;
	while (p[n] && p[n] != ' ' && p[n] != '\n' && p[n] != '\r' && n + 1 < size)
		++n;
	if (n)
		memcpy (out, p, n), out[n] = 0;
}

static void FP_LineFinished (void)
{
	char		   why[256];
	lipsync_doc_t *baked = FP_ReadOut (why, sizeof (why));
	if (!baked)
	{
		FP_GuessWords (why, true);
		return;
	}
	if (fp.serial != fp.bake_serial)
	{
		LSE_Free (baked);
		FP_Report ("auto-align: the line was changed while it aligned, so the answer was not used; press A again");
		return;
	}
	char used[32];
	FP_AlignerUsed (used, sizeof (used));
	FP_Before ("auto-align");
	for (int t = 0; t < LSE_TRACKS; ++t)
	{
		free (fp.doc->spans[t]);
		fp.doc->spans[t] = baked->spans[t];
		fp.doc->numspans[t] = baked->numspans[t];
		baked->spans[t] = NULL;
		baked->numspans[t] = 0;
	}
	FP_TakeBaked (baked);
	LSE_Free (baked);
	FP_After (false);
	fp.sel = SEL_NONE;
	FP_Report (
		"auto-align: the line aligned with %s in %.0f s: %d words, %d phonemes, %d shapes", used, realtime - fp.bake_time, fp.doc->numspans[LSE_WORDS],
		fp.doc->numspans[LSE_PHONES], fp.doc->numcurves);
}

static void FP_WordsFinished (void)
{
	char		   why[256];
	lipsync_doc_t *answer = FP_ReadOut (why, sizeof (why));
	if (!answer)
	{
		FP_GuessWords (why, false);
		return;
	}
	lsa_window_t win[LSA_WORDS_MOST];
	const int	 n = LSA_Windows (fp.doc, win, LSA_WORDS_MOST);
	if (!n || FP_WindowsHash (win, n) != fp.bake_hash)
	{
		LSE_Free (answer);
		FP_Report ("auto-align: the words were changed while they aligned, so the answer was not used; press A again");
		return;
	}
	char used[32];
	FP_AlignerUsed (used, sizeof (used));
	FP_Before ("auto-align");
	const int guessed = LSA_Merge (fp.doc, win, n, answer, why, sizeof (why));
	LSE_Free (answer);
	if (guessed < 0)
	{
		LSE_HistoryDrop (&fp.history);
		FP_GuessWords (why, false);
		return;
	}
	LSE_SetInfo (fp.doc, "aligner", used);
	FP_Derive (false, true);
	FP_After (false);
	fp.sel = SEL_NONE;
	if (guessed)
		FP_Report (
			"auto-align: %d word%s aligned with %s in %.0f s (%d not found by it: guessed in their time); the phonemes of the other words are as they were",
			fp.bake_words, fp.bake_words == 1 ? "" : "s", used, realtime - fp.bake_time, guessed);
	else
		FP_Report (
			"auto-align: %d word%s aligned with %s in %.0f s; the phonemes of the other words are as they were", fp.bake_words, fp.bake_words == 1 ? "" : "s",
			used, realtime - fp.bake_time);
}

static void FP_BakeFinished (uint32_t code)
{
	fp.bake_log[q_min (fp.bake_log_size, sizeof (fp.bake_log) - 1)] = 0;
	if (code)
	{
		char last[256];
		FP_LastLine (last, sizeof (last));
		Con_Printf ("faceposer: the tool failed (%u):\n%s\n", code, fp.bake_log);
		if (fp.bake_in[0])
			remove (fp.bake_in);
		remove (fp.bake_out);
		if (fp.bake_kind == JOB_REBAKE)
			FP_Status ("re-bake failed: %s", last);
		else
		{
			char reason[300];
			q_snprintf (reason, sizeof (reason), "the aligner failed (%s)", last[0] ? last : "no reason given");
			FP_GuessWords (reason, fp.bake_kind == JOB_LINE);
		}
		return;
	}
	if (fp.bake_kind == JOB_REBAKE)
		FP_RebakeFinished ();
	else if (fp.bake_kind == JOB_LINE)
		FP_LineFinished ();
	else
		FP_WordsFinished ();
}

/* Auto-align: phonemes under the words that have none of an aligner's: those new or retyped (and the neighbours of a
 * word with too little room). Words that are as they were, and the phonemes a hand put right, are left alone; full
 * aligns the whole line again. Without Python and the tool, or when the aligner fails, the in-engine guess. */
static void FP_Autoalign (qboolean full)
{
	if (!fp.doc)
		return;
	if (fp.bake)
	{
		FP_Status ("%s is running already", fp.bake_kind == JOB_REBAKE ? "a re-bake" : "an auto-align");
		return;
	}
	fp.text_entry = false;
	if (!fp.doc->numspans[LSE_WORDS])
	{
		/* a new line: what it is offered to start from, else the box to type it in */
		char text[FP_LINE_WORDS];
		FP_LineText (text, sizeof (text));
		if (!text[0])
		{
			FP_OpenText ();
			FP_Status ("no words yet: type them (Shift+Enter sets them and aligns)");
			return;
		}
		if (!FP_SetWords (text))
			return;
		full = false;
	}
	lsa_window_t win[LSA_WORDS_MOST];
	int			 n = 0;
	const int	 words = fp.doc->numspans[LSE_WORDS];
	if (!full)
	{
		n = LSA_Windows (fp.doc, win, LSA_WORDS_MOST);
		if (!n)
		{
			FP_Status ("nothing to align: every word has phonemes (Shift+A aligns the whole line again, replacing them)");
			return;
		}
	}
	const int kind = full || (n == 1 && win[0].count == words) ? JOB_LINE : JOB_WORDS;
	int		  count = words;
	if (kind == JOB_WORDS)
	{
		count = 0;
		for (int k = 0; k < n; ++k)
			count += win[k].count;
		fp.bake_hash = FP_WindowsHash (win, n);
	}
	char why[256];
	if (!FP_AlignLaunch (kind, win, n, why, sizeof (why)))
	{
		char reason[300];
		q_snprintf (reason, sizeof (reason), "the aligner could not be run (%s)", why);
		FP_GuessWords (reason, kind == JOB_LINE);
		return;
	}
	FP_JobStarted (kind, count);
	FP_Status ("aligning %s...", kind == JOB_LINE ? "the line" : va ("%d word%s", count, count == 1 ? "" : "s"));
}

static void FP_BakeFrame (void)
{
	if (!fp.bake)
		return;
	char	 chunk[1024], why[256];
	size_t	 got = 0;
	uint32_t code = 0;
	for (;;)
	{
		const editor_process_status_t st = Editor_ProcessPoll (fp.bake, chunk, sizeof (chunk), &got, &code, why, sizeof (why));
		if (got)
		{
			/* the last of what it says is kept */
			if (fp.bake_log_size + got >= sizeof (fp.bake_log))
			{
				const size_t drop = q_min (fp.bake_log_size, fp.bake_log_size + got - sizeof (fp.bake_log) + 1);
				memmove (fp.bake_log, fp.bake_log + drop, fp.bake_log_size - drop);
				fp.bake_log_size -= drop;
			}
			const size_t keep = q_min (got, sizeof (fp.bake_log) - 1 - fp.bake_log_size);
			memcpy (fp.bake_log + fp.bake_log_size, chunk, keep);
			fp.bake_log_size += keep;
		}
		if (st == EDITOR_PROCESS_RUNNING)
		{
			if (got)
				continue;
			return;
		}
		Editor_ProcessDestroy (fp.bake);
		fp.bake = NULL;
		if (st == EDITOR_PROCESS_ERROR)
		{
			if (fp.bake_in[0])
				remove (fp.bake_in);
			remove (fp.bake_out);
			if (fp.bake_kind == JOB_REBAKE)
				FP_Status ("re-bake: %s", why);
			else
			{
				char reason[300];
				q_snprintf (reason, sizeof (reason), "the aligner could not be run (%s)", why);
				FP_GuessWords (reason, fp.bake_kind == JOB_LINE);
			}
			return;
		}
		FP_BakeFinished (code);
		return;
	}
}

/* ---- toolbar ---- */

static qboolean FP_LitPlay (void)
{
	return fp.playing;
}
static qboolean FP_LitLoop (void)
{
	return fp.looping;
}
static qboolean FP_LitCamera (void)
{
	return fp.camera;
}
static qboolean FP_LitBake (void)
{
	return fp.bake != NULL && fp.bake_kind == JOB_REBAKE;
}
static qboolean FP_LitAlign (void)
{
	return fp.bake != NULL && fp.bake_kind != JOB_REBAKE;
}
static qboolean FP_LitHelp (void)
{
	return fp.help;
}
static qboolean FP_LitSave (void)
{
	return fp.dirty;
}
static void FP_PressAutoalign (void)
{
	FP_Autoalign (fp.shift);
}
static void FP_PressLoop (void)
{
	fp.looping = !fp.looping;
	FP_Status (fp.looping ? "loop on: the line, or the word or phoneme chosen" : "loop off");
}
static void FP_PressDerive (void)
{
	FP_Before ("make the mouth again");
	FP_Derive (fp.shift, false);
	FP_After (false);
}
static void FP_PressCamera (void)
{
	if (!fp.have_face)
	{
		FP_Status ("no face found on the model to look at");
		return;
	}
	fp.camera = !fp.camera;
}
static void FP_PressHelp (void)
{
	fp.help = !fp.help;
}
static void FP_PressClose (void)
{
	if (fp.dirty && !fp.confirm_close)
	{
		fp.confirm_close = true;
		FP_Status ("changes not saved: Ctrl+S saves them; Esc or Close again leaves without saving");
		return;
	}
	FP_Close ();
}
static void FP_FitView (void)
{
	fp.view_start = 0.0f;
	fp.view_len = q_max (FP_Duration (), 0.05f);
}

static button_t buttons[] = {
	{"Play", "Space: play from the playhead, or stop", FP_TogglePlay, FP_LitPlay},
	{"Loop", "L: loop the line, or what is chosen", FP_PressLoop, FP_LitLoop},
	{"Fit", "F: the whole line in view", FP_FitView, NULL},
	{"Derive", "D: make the mouth again from the phonemes (Shift: from them alone)", FP_PressDerive, NULL},
	{"Words", "T: type or paste the line's words; Enter sets them (new ones get a guess), Shift+Enter sets them and aligns", FP_OpenText, NULL},
	{"Auto-align", "A: put phonemes under the new or changed words (Shift+A: the whole line again); MFA, then MMS, then even spacing", FP_PressAutoalign,
	 FP_LitAlign},
	{"Re-bake", "Ctrl+B: bake again with the bake tool, keeping these phonemes", FP_Rebake, FP_LitBake},
	{"Undo", "Ctrl+Z", FP_Undo, NULL},
	{"Redo", "Ctrl+Y or Ctrl+Shift+Z", FP_Redo, NULL},
	{"Save", "Ctrl+S: save, keeping the old file as .bak", FP_Save, FP_LitSave},
	{"Camera", "C: the camera on the face, or the game's view", FP_PressCamera, FP_LitCamera},
	{"Help", "F1", FP_PressHelp, FP_LitHelp},
	{"Close", "Esc", FP_PressClose, NULL},
};
#define NUM_BUTTONS ((int)(sizeof (buttons) / sizeof (buttons[0])))

/* ---- editing by hand ---- */

static int FP_KeyNear (int curve, const rect_t *lane, float x, float y)
{
	if (curve < 0)
		return -1;
	const lse_curve_t *cv = &fp.doc->curves[curve];
	int				   best = -1;
	float			   best_d = U (6) * U (6);
	for (int k = 0; k < cv->numkeys; ++k)
	{
		const float kx = FP_TimeToX ((float)cv->keys[k].frame / fp.doc->rate), ky = FP_ValueToY (lane, cv->keys[k].value);
		const float d = (kx - x) * (kx - x) + (ky - y) * (ky - y);
		if (d < best_d)
			best_d = d, best = k;
	}
	return best;
}

static void FP_StartTyping (int track, int index)
{
	fp.typing = true;
	fp.type_track = track;
	fp.type_index = index;
	q_strlcpy (fp.typed, fp.doc->spans[track][index].text, sizeof (fp.typed));
	fp.type_fresh = true;
	fp.sel = track, fp.sel_index = index;
}

static void FP_CommitTyping (void)
{
	fp.typing = false;
	if (!fp.typed[0] || fp.type_index >= fp.doc->numspans[fp.type_track])
		return;
	char text[LSE_TEXT];
	q_strlcpy (text, fp.typed, sizeof (text));
	if (fp.type_track == LSE_PHONES)
	{
		for (char *p = text; *p; ++p)
			*p = (char)q_toupper (*p);
		/* "AH0" as MFA has it: the stress goes */
		for (char *p = text; *p; ++p)
			if (*p >= '0' && *p <= '9')
				*p = 0;
		if (!text[0])
			return;
	}
	if (!strcmp (text, fp.doc->spans[fp.type_track][fp.type_index].text))
		return;
	FP_Before (fp.type_track == LSE_PHONES ? "retype a phoneme" : "retype a word");
	LSE_SpanSetText (fp.doc, fp.type_track, fp.type_index, text);
	if (fp.type_track == LSE_WORDS && fp.doc->spans[LSE_WORDS][fp.type_index].unaligned)
	{
		/* another word is another sound: a guess at it now, the aligner's when A is pressed */
		LSA_GuessWord (fp.doc, fp.type_index, 0);
		FP_After (true);
		FP_Status ("\"%s\" has guessed phonemes now: A puts them where it is said", text);
		return;
	}
	FP_After (fp.type_track == LSE_PHONES);
	if (fp.type_track == LSE_PHONES && !LSM_KnownPhone (text))
		FP_Status ("%s is not an ARPAbet phoneme the rules know: its mouth is AH's", text);
}

static void FP_Insert (int track, float t)
{
	const float length = track == LSE_PHONES ? 0.08f : 0.3f;
	FP_Before (track == LSE_PHONES ? "insert a phoneme" : "insert a word");
	const int at = LSE_SpanInsert (fp.doc, track, t, length, track == LSE_PHONES ? "AH" : "word");
	if (at < 0)
	{
		LSE_HistoryDrop (&fp.history);
		FP_Status ("no room there: drag an edge to make a gap, or split one (X)");
		return;
	}
	if (track == LSE_WORDS)
		LSA_GuessWord (fp.doc, at, 0); /* it has the sound of its text from the start */
	FP_After (true);
	FP_StartTyping (track, at);
}

static void FP_DeleteSelected (void)
{
	if (fp.sel == SEL_WORD || fp.sel == SEL_PHONE)
	{
		FP_Before (fp.sel == SEL_PHONE ? "delete a phoneme" : "delete a word");
		LSE_SpanDelete (fp.doc, fp.sel, fp.sel_index);
		FP_After (fp.sel == SEL_PHONE);
		fp.sel = SEL_NONE;
	}
	else if (fp.sel == SEL_KEY)
	{
		FP_Before ("delete a key");
		LSE_KeyDelete (fp.doc, fp.sel_curve, fp.sel_key);
		FP_After (false);
		fp.sel = SEL_NONE;
	}
}

static void FP_Split (void)
{
	if (fp.sel != SEL_WORD && fp.sel != SEL_PHONE)
		return;
	const lse_span_t *s = &fp.doc->spans[fp.sel][fp.sel_index];
	float			  t = fp.playhead;
	if (t <= s->start || t >= s->end)
		t = (s->start + s->end) * 0.5f;
	FP_Before (fp.sel == SEL_PHONE ? "split a phoneme" : "split a word");
	const int at = LSE_SpanSplit (fp.doc, fp.sel, fp.sel_index, t, fp.doc->spans[fp.sel][fp.sel_index].text);
	if (at < 0)
	{
		LSE_HistoryDrop (&fp.history);
		FP_Status ("too short to split");
		return;
	}
	FP_After (fp.sel == SEL_PHONE);
	FP_StartTyping (fp.sel, at);
}

static void FP_SelectNext (int step)
{
	const int track = fp.sel == SEL_WORD ? LSE_WORDS : LSE_PHONES, n = fp.doc->numspans[track];
	if (!n)
		return;
	int i = (fp.sel == SEL_WORD || fp.sel == SEL_PHONE) ? fp.sel_index + step : (step > 0 ? 0 : n - 1);
	i = CLAMP (0, i, n - 1);
	fp.sel = track, fp.sel_index = i;
	fp.playhead = fp.doc->spans[track][i].start;
}

/* A press of the left button at x, y. */
static void FP_Press (float x, float y, qboolean twice)
{
	fp.confirm_close = fp.confirm_close && In (&fp.toolbar, x, y);
	for (int i = 0; i < NUM_BUTTONS; ++i)
		if (In (&buttons[i].r, x, y))
		{
			buttons[i].press ();
			return;
		}
	if (In (&fp.list, x, y))
	{
		const float row = U (15);
		const int	i = fp.list_scroll + (int)((y - fp.list.y - U (18)) / row);
		if (y > fp.list.y + U (18) && i >= 0 && i < fp.numnames)
		{
			FP_TogglePin (fp.names[i]);
			fp.names_serial = -1;
		}
		return;
	}
	if (In (&fp.labels, x, y))
	{
		const int lane = (int)((y - fp.lanebox.y) / FP_LaneHeight ());
		if (lane >= 0 && lane < fp.numlanes)
		{
			FP_TogglePin (fp.lanes[lane]);
			fp.names_serial = -1;
		}
		return;
	}
	if (In (&fp.ruler, x, y) || In (&fp.wavebox, x, y) || In (&fp.axes, x, y))
	{
		fp.drag = DRAG_SCRUB;
		FP_StopAudio ();
		fp.playhead = CLAMP (0.0f, FP_XToTime (x), FP_Duration ());
		return;
	}
	for (int track = 0; track < LSE_TRACKS; ++track)
	{
		if (!In (&fp.track[track], x, y))
			continue;
		const float t = FP_XToTime (x), grab = U (4) / fp.ruler.w * fp.view_len;
		int			hit = -1, edge = -1;
		for (int i = 0; i < fp.doc->numspans[track]; ++i)
		{
			const lse_span_t *s = &fp.doc->spans[track][i];
			if (fabsf (t - s->start) <= grab)
				hit = i, edge = 0;
			else if (fabsf (t - s->end) <= grab)
				hit = i, edge = 1;
			else if (t > s->start && t < s->end && hit < 0)
				hit = i;
			if (edge >= 0)
				break;
		}
		if (hit < 0)
		{
			fp.sel = SEL_NONE;
			if (twice)
				FP_Insert (track, t);
			return;
		}
		/* a press on an edge both spans touch takes the one whose middle is nearer */
		if (edge == 1 && hit + 1 < fp.doc->numspans[track] && fabsf (fp.doc->spans[track][hit + 1].start - fp.doc->spans[track][hit].end) < 1e-4f &&
			t > fp.doc->spans[track][hit].end)
			++hit, edge = 0;
		fp.sel = track, fp.sel_index = hit;
		if (twice && edge < 0)
		{
			FP_StartTyping (track, hit);
			return;
		}
		fp.drag = edge >= 0 ? DRAG_SPAN_EDGE : DRAG_SPAN_MOVE;
		fp.drag_edge = edge;
		fp.drag_index = hit;
		fp.drag_t = t;
		fp.drag_last_t = t;
		fp.drag_pushed = false;
		fp.drag_changed_phones = false;
		return;
	}
	if (In (&fp.lanebox, x, y))
	{
		const int lane = (int)((y - fp.lanebox.y) / FP_LaneHeight ());
		if (lane < 0 || lane >= fp.numlanes)
			return;
		const rect_t r = FP_Lane (lane);
		int			 curve = LSE_FindCurve (fp.doc, fp.lanes[lane]);
		const int	 key = FP_KeyNear (curve, &r, x, y);
		if (key >= 0)
		{
			fp.sel = SEL_KEY, fp.sel_curve = curve, fp.sel_key = key;
			fp.drag = DRAG_KEY;
			fp.drag_curve = curve;
			fp.drag_index = key;
			fp.drag_pushed = false;
			fp.drag_mouse_x = (int)x, fp.drag_mouse_y = (int)y;
			return;
		}
		if (twice)
		{
			FP_Before ("add a key");
			curve = LSE_AddCurve (fp.doc, fp.lanes[lane]);
			const int frame = CLAMP (0, (int)lrintf (FP_XToTime (x) * fp.doc->rate), (int)fp.doc->frames);
			const int k = LSE_KeySet (fp.doc, curve, (uint32_t)frame, FP_YToValue (&r, y));
			FP_After (false);
			if (k >= 0)
				fp.sel = SEL_KEY, fp.sel_curve = curve, fp.sel_key = k;
			return;
		}
		fp.sel = SEL_NONE;
		fp.drag = DRAG_SCRUB;
		FP_StopAudio ();
		fp.playhead = CLAMP (0.0f, FP_XToTime (x), FP_Duration ());
		return;
	}
	if (y < fp.panel.y && fp.camera)
	{
		fp.drag = DRAG_ORBIT;
		fp.drag_mouse_x = (int)x, fp.drag_mouse_y = (int)y;
	}
}

/* A press of the right button: delete a key, or insert a word or phoneme where there is room. */
static void FP_PressRight (float x, float y)
{
	for (int track = 0; track < LSE_TRACKS; ++track)
		if (In (&fp.track[track], x, y))
		{
			const float t = FP_XToTime (x);
			const int	at = LSE_SpanAt (fp.doc, track, t);
			if (at >= 0)
			{
				fp.sel = track, fp.sel_index = at;
				FP_DeleteSelected ();
			}
			else
				FP_Insert (track, t);
			return;
		}
	if (In (&fp.lanebox, x, y))
	{
		const int lane = (int)((y - fp.lanebox.y) / FP_LaneHeight ());
		if (lane < 0 || lane >= fp.numlanes)
			return;
		const rect_t r = FP_Lane (lane);
		const int	 curve = LSE_FindCurve (fp.doc, fp.lanes[lane]), key = FP_KeyNear (curve, &r, x, y);
		if (key >= 0)
		{
			fp.sel = SEL_KEY, fp.sel_curve = curve, fp.sel_key = key;
			FP_DeleteSelected ();
		}
		return;
	}
	if (In (&fp.ruler, x, y) || In (&fp.wavebox, x, y) || In (&fp.axes, x, y))
	{
		fp.drag = DRAG_PAN;
		fp.drag_mouse_x = (int)x;
		fp.drag_t = fp.view_start;
		return;
	}
	if (y < fp.panel.y && fp.camera)
	{
		fp.drag = DRAG_ORBIT;
		fp.drag_mouse_x = (int)x, fp.drag_mouse_y = (int)y;
	}
}

static void FP_Drag (float x, float y)
{
	switch (fp.drag)
	{
	case DRAG_SCRUB:
		fp.playhead = CLAMP (0.0f, FP_XToTime (x), FP_Duration ());
		break;
	case DRAG_PAN:
		fp.view_start = fp.drag_t - (x - (float)fp.drag_mouse_x) / fp.ruler.w * fp.view_len;
		FP_ClampView ();
		break;
	case DRAG_ORBIT:
		fp.cam_yaw -= (x - (float)fp.drag_mouse_x) * 0.4f;
		fp.cam_pitch = CLAMP (-60.0f, fp.cam_pitch + (y - (float)fp.drag_mouse_y) * 0.3f, 60.0f);
		fp.drag_mouse_x = (int)x, fp.drag_mouse_y = (int)y;
		break;
	case DRAG_SPAN_MOVE:
	case DRAG_SPAN_EDGE:
	{
		const int track = fp.sel;
		if (track != LSE_WORDS && track != LSE_PHONES)
			break;
		const float t = FP_XToTime (x);
		if (fabsf (t - fp.drag_last_t) < 1e-5f)
			break;
		if (!fp.drag_pushed)
		{
			FP_Before (
				fp.drag == DRAG_SPAN_MOVE ? (track == LSE_PHONES ? "move a phoneme" : "move a word")
										  : (track == LSE_PHONES ? "time a phoneme" : "time a word"));
			fp.drag_pushed = true;
		}
		qboolean changed;
		if (fp.drag == DRAG_SPAN_MOVE)
			changed = LSE_SpanMove (fp.doc, track, fp.drag_index, t - fp.drag_last_t);
		else
			changed = LSE_SpanSetEdge (fp.doc, track, fp.drag_index, fp.drag_edge, t, !fp.alt);
		fp.drag_last_t = t;
		if (changed)
		{
			fp.dirty = true;
			fp.drag_changed_phones |= track == LSE_PHONES;
			fp.playhead = fp.drag == DRAG_SPAN_EDGE ? CLAMP (0.0f, t, FP_Duration ()) : fp.doc->spans[track][fp.drag_index].start;
			if (track == LSE_PHONES && fp_autoderive.value && realtime - fp.last_derive > DERIVE_EVERY)
			{
				FP_Derive (false, true);
				fp.last_derive = realtime;
			}
			FP_Replay ();
		}
		break;
	}
	case DRAG_KEY:
	{
		if (fp.drag_curve < 0 || fp.drag_curve >= fp.doc->numcurves || fp.drag_index >= fp.doc->curves[fp.drag_curve].numkeys)
			break;
		if (abs ((int)x - fp.drag_mouse_x) < 2 && abs ((int)y - fp.drag_mouse_y) < 2 && !fp.drag_pushed)
			break;
		int lane = -1;
		for (int i = 0; i < fp.numlanes; ++i)
			if (!strcmp (fp.lanes[i], fp.doc->curves[fp.drag_curve].name))
				lane = i;
		if (lane < 0)
			break;
		const rect_t r = FP_Lane (lane);
		if (!fp.drag_pushed)
		{
			FP_Before ("move a key");
			fp.drag_pushed = true;
		}
		const lse_key_t *k = &fp.doc->curves[fp.drag_curve].keys[fp.drag_index];
		const int		 frame = fp.shift ? (int)k->frame : (int)lrintf (FP_XToTime (x) * fp.doc->rate);
		const float		 value = fp.alt ? k->value : FP_YToValue (&r, y);
		LSE_KeyMove (fp.doc, fp.drag_curve, fp.drag_index, frame, value);
		fp.playhead = (float)fp.doc->curves[fp.drag_curve].keys[fp.drag_index].frame / fp.doc->rate;
		fp.dirty = true;
		FP_Replay ();
		break;
	}
	default:
		break;
	}
}

static void FP_Release (void)
{
	/* where it was let go, in case that was before a frame saw it move */
	if (fp.drag)
		FP_Drag ((float)fp.mouse_x, (float)fp.mouse_y);
	if ((fp.drag == DRAG_SPAN_MOVE || fp.drag == DRAG_SPAN_EDGE) && fp.drag_pushed)
	{
		/* the drag is one change, mouth and all */
		FP_After (fp.drag_changed_phones);
	}
	fp.drag = DRAG_NONE;
}

/* ---- keys ---- */

/* The box the line's words are typed in (T). */
static qboolean FP_TextEntry (int key)
{
	size_t n = strlen (fp.text);
	switch (key)
	{
	case K_ENTER:
	case K_KP_ENTER:
	{
		char text[FP_TEXT_MOST];
		q_strlcpy (text, fp.text, sizeof (text));
		const qboolean align = fp.shift;
		fp.text_entry = false;
		if (FP_SetWords (text) && align)
			FP_Autoalign (false);
		return true;
	}
	case K_ESCAPE:
		fp.text_entry = false;
		return true;
	case K_BACKSPACE:
		while (n && ((unsigned char)fp.text[n - 1] & 0xC0) == 0x80)
			--n;
		if (n)
			--n;
		fp.text[n] = 0;
		return true;
	default:
		if (fp.ctrl && key == 'u')
			fp.text[0] = 0;
		else if (fp.ctrl && key == 'v')
		{
			char *clip = PL_GetClipboardData ();
			for (const char *p = clip; p && *p && n + 1 < sizeof (fp.text); ++p)
				fp.text[n++] = (unsigned char)*p < 32 ? ' ' : *p;
			fp.text[n] = 0;
			if (clip)
				Mem_Free (clip);
		}
		return true; /* the characters come as text */
	}
}

static qboolean FP_Typing (int key)
{
	size_t n = strlen (fp.typed);
	switch (key)
	{
	case K_ENTER:
	case K_KP_ENTER:
	case K_TAB:
		FP_CommitTyping ();
		if (key == K_TAB)
			FP_SelectNext (fp.shift ? -1 : 1);
		return true;
	case K_ESCAPE:
		fp.typing = false;
		return true;
	case K_BACKSPACE:
		if (fp.type_fresh)
			fp.typed[0] = 0;
		else if (n)
			fp.typed[n - 1] = 0;
		fp.type_fresh = false;
		return true;
	case K_LEFTARROW:
	case K_RIGHTARROW:
	case K_END:
	case K_HOME:
		fp.type_fresh = false; /* to add to the old text rather than replace it */
		return true;
	default:
		return true; /* the characters come as text */
	}
}

qboolean Faceposer_KeyEvent (int key, qboolean down)
{
	if (!fp.active)
		return false;
	if (key == K_SHIFT)
		return fp.shift = down, true;
	if (key == K_CTRL || key == K_COMMAND)
		return fp.ctrl = down, true;
	if (key == K_ALT)
		return fp.alt = down, true;
	/* the wheel's events do not say where the pointer is (the buttons' do: Faceposer_MouseAt) */
	if (key_dest == key_game && (key == K_MWHEELUP || key == K_MWHEELDOWN))
		IN_GetMousePos (&fp.mouse_x, &fp.mouse_y);
	const float x = (float)fp.mouse_x, y = (float)fp.mouse_y;
	if (key == K_MOUSE1 || key == K_MOUSE2 || key == K_MOUSE3)
	{
		if (!down)
		{
			FP_Release ();
			return true;
		}
		if (fp.text_entry)
			return true; /* Enter or Esc leaves the box */
		if (fp.typing)
			FP_CommitTyping ();
		if (key == K_MOUSE1)
		{
			const qboolean twice = realtime - fp.click_time < 0.35 && abs (fp.mouse_x - fp.click_x) < 5 && abs (fp.mouse_y - fp.click_y) < 5;
			fp.click_time = twice ? 0.0 : realtime;
			fp.click_x = fp.mouse_x, fp.click_y = fp.mouse_y;
			FP_Press (x, y, twice);
		}
		else if (key == K_MOUSE2)
			FP_PressRight (x, y);
		else if (In (&fp.ruler, x, y) || In (&fp.wavebox, x, y) || In (&fp.lanebox, x, y) || In (&fp.track[0], x, y) || In (&fp.track[1], x, y))
		{
			fp.drag = DRAG_PAN;
			fp.drag_mouse_x = (int)x;
			fp.drag_t = fp.view_start;
		}
		return true;
	}
	if (key == K_MWHEELUP || key == K_MWHEELDOWN)
	{
		if (!down)
			return true;
		const qboolean up = key == K_MWHEELUP;
		if (In (&fp.list, x, y))
			fp.list_scroll = CLAMP (0, fp.list_scroll + (up ? -3 : 3), q_max (0, fp.numnames - 1));
		else if (y < fp.panel.y)
			fp.cam_dist = CLAMP (6.0f, fp.cam_dist * (up ? 0.9f : 1.0f / 0.9f), 400.0f);
		else if (fp.shift)
			fp.view_start += (up ? -0.1f : 0.1f) * fp.view_len, FP_ClampView ();
		else
			FP_Zoom (up ? 0.8f : 1.25f, CLAMP (fp.ruler.x, x, fp.ruler.x + fp.ruler.w));
		return true;
	}
	if (!down)
		return true;
	/* the console and a screenshot are the engine's, whatever keys they are on, even while typing */
	if (keybindings[key] && (!strcmp (keybindings[key], "toggleconsole") || !strncmp (keybindings[key], "screenshot", 10)))
		return false;
	if (fp.text_entry)
		return FP_TextEntry (key);
	if (fp.typing)
		return FP_Typing (key);
	if (key == K_ESCAPE)
	{
		if (fp.help)
			fp.help = false;
		else if (fp.drag)
			fp.drag = DRAG_NONE;
		else if (fp.sel != SEL_NONE)
			fp.sel = SEL_NONE;
		else
			FP_PressClose ();
		return true;
	}
	if (key == K_F1)
	{
		fp.help = !fp.help;
		return true;
	}
	if (key >= K_F2 && key <= K_F12)
		return false;
	if (fp.ctrl)
	{
		switch (key)
		{
		case 'z':
			if (fp.shift)
				FP_Redo ();
			else
				FP_Undo ();
			break;
		case 'y':
			FP_Redo ();
			break;
		case 's':
			FP_Save ();
			break;
		case 'b':
			FP_Rebake ();
			break;
		default:
			break;
		}
		return true;
	}
	const int	frames = (int)fp.doc->frames;
	const float frame = 1.0f / fp.doc->rate;
	switch (key)
	{
	case K_SPACE:
		FP_TogglePlay ();
		break;
	case 'l':
		FP_PressLoop ();
		break;
	case 'f':
		FP_FitView ();
		break;
	case 'd':
		FP_PressDerive ();
		break;
	case 'a':
		FP_Autoalign (fp.shift);
		break;
	case 't':
		FP_OpenText ();
		break;
	case 'c':
		FP_PressCamera ();
		break;
	case K_HOME:
		fp.playhead = 0.0f;
		break;
	case K_END:
		fp.playhead = FP_Duration ();
		break;
	case K_LEFTARROW:
	case K_RIGHTARROW:
		FP_StopAudio ();
		if (fp.sel == SEL_KEY && fp.alt)
		{
			const lse_key_t *k = &fp.doc->curves[fp.sel_curve].keys[fp.sel_key];
			FP_Before ("move a key");
			LSE_KeyMove (fp.doc, fp.sel_curve, fp.sel_key, (int)k->frame + (key == K_LEFTARROW ? -1 : 1), k->value);
			FP_After (false);
		}
		else
		{
			fp.playhead = CLAMP (0.0f, fp.playhead + (key == K_LEFTARROW ? -1.0f : 1.0f) * frame * (fp.shift ? 10.0f : 1.0f), (float)frames * frame);
			fp.playhead = roundf (fp.playhead * fp.doc->rate) / fp.doc->rate;
		}
		break;
	case K_UPARROW:
	case K_DOWNARROW:
		if (fp.sel == SEL_KEY)
		{
			const lse_key_t *k = &fp.doc->curves[fp.sel_curve].keys[fp.sel_key];
			FP_Before ("change a key");
			LSE_KeyMove (fp.doc, fp.sel_curve, fp.sel_key, (int)k->frame, k->value + (key == K_UPARROW ? 1.0f : -1.0f) * (fp.shift ? 0.1f : 0.01f));
			FP_After (false);
		}
		break;
	case '[':
		FP_SelectNext (-1);
		break;
	case ']':
	case K_TAB:
		FP_SelectNext (fp.shift ? -1 : 1);
		break;
	case '=':
	case '+':
	case K_KP_PLUS:
		FP_Zoom (0.8f, FP_TimeToX (fp.playhead));
		break;
	case '-':
	case K_KP_MINUS:
		FP_Zoom (1.25f, FP_TimeToX (fp.playhead));
		break;
	case K_DEL:
	case K_BACKSPACE:
		FP_DeleteSelected ();
		break;
	case K_ENTER:
	case K_KP_ENTER:
	case K_F2:
		if (fp.sel == SEL_WORD || fp.sel == SEL_PHONE)
			FP_StartTyping (fp.sel, fp.sel_index);
		break;
	case K_INS:
	case 'i':
		FP_Insert (fp.sel == SEL_WORD ? LSE_WORDS : LSE_PHONES, fp.playhead);
		break;
	case 'x':
		FP_Split ();
		break;
	case 'k':
		/* a key on every lane's curve at the playhead, at the weight it has there */
		if (fp.numlanes)
		{
			FP_Before ("key the lanes");
			const uint32_t f = (uint32_t)CLAMP (0, (int)lrintf (fp.playhead * fp.doc->rate), frames);
			for (int i = 0; i < fp.numlanes; ++i)
			{
				const int c = LSE_AddCurve (fp.doc, fp.lanes[i]);
				LSE_KeySet (fp.doc, c, f, LSE_Sample (fp.doc, c, (float)f));
			}
			FP_After (false);
		}
		break;
	default:
		break;
	}
	return true;
}

qboolean Faceposer_WantsText (void)
{
	return fp.active && (fp.typing || fp.text_entry);
}

void Faceposer_TextInput (const char *utf8)
{
	if (fp.text_entry)
	{
		size_t n = strlen (fp.text);
		for (const char *p = utf8; *p && n + 1 < sizeof (fp.text); ++p)
			if ((unsigned char)*p >= 32 && *p != 127)
				fp.text[n++] = *p;
		fp.text[n] = 0;
		return;
	}
	if (!fp.typing)
		return;
	if (fp.type_fresh)
		fp.typed[0] = 0;
	fp.type_fresh = false;
	size_t n = strlen (fp.typed);
	for (const char *p = utf8; *p && n + 1 < sizeof (fp.typed); ++p)
		if ((unsigned char)*p >= 32 && *p != 127 && *p != ' ')
			fp.typed[n++] = *p;
	fp.typed[n] = 0;
}

void Faceposer_MouseAt (int x, int y)
{
	if (!fp.active)
		return;
	fp.mouse_x = x, fp.mouse_y = y;
	if (fp.drag && fp.doc)
	{
		FP_Layout ();
		FP_Drag ((float)x, (float)y);
	}
}

qboolean Faceposer_IsActive (void)
{
	return fp.active;
}

void Faceposer_Frame (void)
{
	if (!fp.active)
		return;
	if (cls.state != ca_connected || fp.entnum >= cl.num_entities || !fp.doc)
	{
		FP_Close ();
		return;
	}
	if (key_dest == key_game)
		IN_GetMousePos (&fp.mouse_x, &fp.mouse_y);
	FP_Layout ();
	if (fp.drag)
		FP_Drag ((float)fp.mouse_x, (float)fp.mouse_y);
	FP_PlayFrame ();
	FP_BakeFrame ();
	FP_Names ();
	FP_Axes ();
	Lipsync_Preview (fp.entnum, fp.ls, fp.playhead);
}

/* ---- the camera ---- */

static vec3_t saved_origin, saved_angles;

static void FP_RestoreView (void)
{
	/* while paused the view is not worked out again each frame: it goes back to where it was */
	if (fp.saved_view && cl.paused)
	{
		VectorCopy (saved_origin, r_refdef.vieworg);
		VectorCopy (saved_angles, r_refdef.viewangles);
	}
	fp.saved_view = false;
}

void Faceposer_View (void)
{
	if (!fp.active || !fp.camera || !fp.have_face || fp.entnum <= 0 || fp.entnum >= cl.num_entities)
	{
		if (fp.saved_view)
			FP_RestoreView ();
		return;
	}
	if (!fp.saved_view || !cl.paused)
	{
		VectorCopy (r_refdef.vieworg, saved_origin);
		VectorCopy (r_refdef.viewangles, saved_angles);
		fp.saved_view = true;
	}
	const entity_t *e = &cl.entities[fp.entnum];
	const float		yaw = e->angles[YAW] * (float)M_PI / 180.0f;
	const float		c = cosf (yaw), s = sinf (yaw);
	/* the model's x is ahead of it and y to its left */
	vec3_t			face;
	face[0] = e->origin[0] + c * fp.face[0] - s * fp.face[1];
	face[1] = e->origin[1] + s * fp.face[0] + c * fp.face[1];
	face[2] = e->origin[2] + fp.face[2];
	const float look_yaw = yaw + fp.cam_yaw * (float)M_PI / 180.0f, pitch = fp.cam_pitch * (float)M_PI / 180.0f;
	vec3_t		eye;
	eye[0] = face[0] + cosf (look_yaw) * cosf (pitch) * fp.cam_dist;
	eye[1] = face[1] + sinf (look_yaw) * cosf (pitch) * fp.cam_dist;
	eye[2] = face[2] + sinf (pitch) * fp.cam_dist;
	/* the face a little above the middle of the part of the screen the panel leaves */
	const float lift = CLAMP (0.25f, fp_panel.value, 0.85f) * 0.5f * fp.cam_dist * tanf (r_refdef.fov_y * (float)M_PI / 360.0f);
	vec3_t		to;
	VectorSubtract (face, eye, to);
	VectorCopy (eye, r_refdef.vieworg);
	r_refdef.viewangles[YAW] = atan2f (to[1], to[0]) * 180.0f / (float)M_PI;
	const float flat = sqrtf (to[0] * to[0] + to[1] * to[1]);
	r_refdef.viewangles[PITCH] = -atan2f (to[2] - lift, flat) * 180.0f / (float)M_PI;
	r_refdef.viewangles[ROLL] = 0.0f;
	cl.viewent.model = NULL; /* no gun before the face */
}

/* ---- drawing ---- */

static void Fill (const rect_t *r, float red, float green, float blue, float a)
{
	Draw_FillRGBA (fp.cbx, r->x, r->y, r->w, r->h, red, green, blue, a);
}

static void Box (float x, float y, float w, float h, float red, float green, float blue, float a)
{
	Draw_FillRGBA (fp.cbx, x, y, w, h, red, green, blue, a);
}

static void Text (float x, float y, const char *text, const float *clip, float red, float green, float blue, float a)
{
	Draw_UIText (fp.cbx, x, y, U (11), text, clip, red, green, blue, a);
}

static float TextWidth (const char *text)
{
	return Draw_UITextWidth (text, strlen (text), U (11));
}

static void Corner (float x, float y, const byte rgba[4])
{
	if (fp.numcorners >= CORNERS_MOST)
		return;
	draw_corner_t *c = &fp.corners[fp.numcorners++];
	c->x = x, c->y = y, c->depth = 0.0f;
	memcpy (c->rgba, rgba, 4);
}

static void Flush (void)
{
	if (fp.numcorners)
		Draw_Triangles2D (fp.cbx, fp.corners, fp.numcorners, DRAW_DEPTH_NONE);
	fp.numcorners = 0;
}

static void Quad (float x0, float y0, float x1, float y1, const byte rgba[4])
{
	if (fp.numcorners + 6 > CORNERS_MOST)
		Flush ();
	Corner (x0, y0, rgba), Corner (x1, y0, rgba), Corner (x1, y1, rgba);
	Corner (x0, y0, rgba), Corner (x1, y1, rgba), Corner (x0, y1, rgba);
}

static void Line (float x0, float y0, float x1, float y1, float width, const byte rgba[4])
{
	const float dx = x1 - x0, dy = y1 - y0, len = sqrtf (dx * dx + dy * dy);
	if (len < 1e-3f)
		return;
	const float nx = -dy / len * width * 0.5f, ny = dx / len * width * 0.5f;
	if (fp.numcorners + 6 > CORNERS_MOST)
		Flush ();
	Corner (x0 + nx, y0 + ny, rgba), Corner (x1 + nx, y1 + ny, rgba), Corner (x1 - nx, y1 - ny, rgba);
	Corner (x0 + nx, y0 + ny, rgba), Corner (x1 - nx, y1 - ny, rgba), Corner (x0 - nx, y0 - ny, rgba);
}

static void FP_DrawRuler (void)
{
	const rect_t *r = &fp.ruler;
	Fill (r, 0.10f, 0.11f, 0.13f, 0.95f);
	static const float steps[] = {0.01f, 0.02f, 0.05f, 0.1f, 0.2f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f};
	float			   step = 10.0f;
	for (size_t i = 0; i < sizeof (steps) / sizeof (steps[0]); ++i)
		if (r->w / (fp.view_len / steps[i]) >= U (60))
		{
			step = steps[i];
			break;
		}
	const float clip[4] = {r->x, r->y, r->w, r->h};
	for (float t = floorf (fp.view_start / step) * step; t <= fp.view_start + fp.view_len; t += step)
	{
		const float x = FP_TimeToX (t);
		if (x < r->x)
			continue;
		Box (x, r->y + r->h * 0.5f, 1, r->h * 0.5f, 0.5f, 0.5f, 0.55f, 1);
		char label[32];
		q_snprintf (label, sizeof (label), step < 0.1f ? "%.2f" : "%.1f", t);
		Text (x + U (2), r->y, label, clip, 0.6f, 0.6f, 0.65f, 1);
	}
}

static void FP_DrawWave (void)
{
	const rect_t *r = &fp.wavebox;
	Fill (r, 0.05f, 0.06f, 0.07f, 0.95f);
	const float mid = r->y + r->h * 0.5f;
	Box (r->x, mid, r->w, 1, 0.2f, 0.25f, 0.3f, 1);
	if (fp.wave && fp.wave_count)
	{
		static const byte wave_rgba[4] = {90, 200, 140, 255};
		const int		  columns = (int)r->w;
		for (int c = 0; c < columns; ++c)
		{
			const double t0 = fp.view_start + (double)c / columns * fp.view_len, t1 = fp.view_start + (double)(c + 1) / columns * fp.view_len;
			int			 a = (int)(t0 * fp.wave_rate), b = (int)(t1 * fp.wave_rate);
			a = CLAMP (0, a, fp.wave_count - 1), b = CLAMP (a + 1, b, fp.wave_count);
			float lo = 1.0f, hi = -1.0f;
			for (int i = a; i < b; ++i)
				lo = q_min (lo, fp.wave[i]), hi = q_max (hi, fp.wave[i]);
			if (hi < lo)
				continue;
			const float y0 = mid - hi * r->h * 0.48f, y1 = mid - lo * r->h * 0.48f;
			Quad (r->x + (float)c, y0, r->x + (float)c + 1.0f, q_max (y1, y0 + 1.0f), wave_rgba);
		}
		Flush ();
	}
	else
	{
		const float clip[4] = {r->x, r->y, r->w, r->h};
		Text (r->x + U (6), r->y + U (4), "no sound to show", clip, 0.5f, 0.5f, 0.5f, 1);
	}
}

static void FP_DrawTrack (int track)
{
	const rect_t *r = &fp.track[track];
	Fill (r, 0.08f, 0.09f, 0.11f, 0.95f);
	const float clip[4] = {r->x, r->y, r->w, r->h};
	const int	stale = track == LSE_PHONES && LSM_Stale (fp.doc);
	for (int i = 0; i < fp.doc->numspans[track]; ++i)
	{
		const lse_span_t *s = &fp.doc->spans[track][i];
		if (s->end < fp.view_start || s->start > fp.view_start + fp.view_len)
			continue;
		const float	   x0 = q_max (r->x, FP_TimeToX (s->start)), x1 = q_min (r->x + r->w, FP_TimeToX (s->end));
		const qboolean chosen = fp.sel == track && fp.sel_index == i;
		const qboolean known = track == LSE_WORDS || LSM_KnownPhone (s->text);
		float		   cr = track == LSE_WORDS ? 0.22f : 0.20f, cg = track == LSE_WORDS ? 0.30f : 0.24f, cb = track == LSE_WORDS ? 0.45f : 0.30f;
		if (track == LSE_PHONES && known)
		{
			/* the closures stand out: M, B, P and F, V are what the mouth must do */
			if (!strcmp (s->text, "M") || !strcmp (s->text, "B") || !strcmp (s->text, "P"))
				cr = 0.45f, cg = 0.22f, cb = 0.25f;
			else if (!strcmp (s->text, "F") || !strcmp (s->text, "V"))
				cr = 0.42f, cg = 0.35f, cb = 0.18f;
		}
		if (!known)
			cr = 0.5f, cg = 0.1f, cb = 0.1f;
		if (track == LSE_WORDS && s->unaligned)
			cr = 0.45f, cg = 0.30f, cb = 0.10f; /* words whose phonemes are not an aligner's yet */
		if (chosen)
			cr += 0.25f, cg += 0.25f, cb += 0.2f;
		Box (x0 + 1, r->y + U (2), q_max (1.0f, x1 - x0 - 2), r->h - U (4), cr, cg, cb, 0.95f);
		Box (x0, r->y + U (2), 1, r->h - U (4), 0.85f, 0.85f, 0.9f, 0.8f);
		char		label[LSE_TEXT + 2];
		const char *t = s->text;
		if (fp.typing && fp.type_track == track && fp.type_index == i)
		{
			q_snprintf (label, sizeof (label), fp.type_fresh ? "[%s]" : "%s_", fp.typed); /* [old]: what is typed replaces it */
			t = label;
		}
		const float inner[4] = {x0 + 1, r->y, q_max (0.0f, x1 - x0 - 2), r->h};
		const float tw = TextWidth (t);
		if (tw < x1 - x0 - U (3) || chosen)
			Text (x0 + q_max (U (2), (x1 - x0 - tw) * 0.5f), r->y + U (4), t, chosen ? clip : inner, 1, 1, 1, 1);
	}
	const float lab[4] = {0, r->y, fp.ruler.x, r->h};
	char		name[48];
	qboolean	pending = false;
	if (track == LSE_WORDS)
	{
		int todo = 0;
		for (int i = 0; i < fp.doc->numspans[LSE_WORDS]; ++i)
			todo += fp.doc->spans[LSE_WORDS][i].unaligned;
		pending = todo > 0;
		if (todo)
			q_snprintf (name, sizeof (name), "Words (%d to align)", todo);
		else
			q_strlcpy (name, "Words", sizeof (name));
	}
	else
		q_strlcpy (name, stale ? "Phonemes *" : "Phonemes", sizeof (name));
	Text (U (8), r->y + U (4), name, lab, 0.8f, pending ? 0.65f : 0.8f, pending ? 0.4f : 0.85f, 1);
}

static void FP_DrawAxes (void)
{
	const rect_t *r = &fp.axes;
	Fill (r, 0.06f, 0.07f, 0.08f, 0.95f);
	const float lab[4] = {0, r->y, fp.ruler.x, r->h};
	Text (U (8), r->y + U (2), "JALI jaw/lip", lab, 0.6f, 0.6f, 0.65f, 1);
	if (!fp.ja || fp.axes_frames <= 1)
		return;
	static const byte ja_rgba[4] = {240, 160, 60, 255}, li_rgba[4] = {80, 200, 240, 255};
	const int		  n = fp.axes_frames;
	for (int pass = 0; pass < 2; ++pass)
	{
		const float *v = pass ? fp.li : fp.ja;
		float		 px = 0, py = 0;
		for (int i = 0; i < n; ++i)
		{
			const float t = (float)i / fp.doc->rate;
			if (t < fp.view_start - 1.0f / fp.doc->rate || t > fp.view_start + fp.view_len + 1.0f / fp.doc->rate)
				continue;
			/* 0.5 to 1.5 about the middle */
			const float x = CLAMP (r->x, FP_TimeToX (t), r->x + r->w), y = r->y + r->h * 0.5f - CLAMP (-0.5f, v[i] - 1.0f, 0.5f) * (r->h - 2);
			if (i && px)
				Line (px, py, x, y, 1.5f, pass ? li_rgba : ja_rgba);
			px = x, py = y;
		}
	}
	Flush ();
	const char *emotion = LSE_Info (fp.doc, "emotion"), *expr = LSE_Info (fp.doc, "expressive");
	char		label[160];
	q_snprintf (label, sizeof (label), "%s%s%s", expr ? expr : "", emotion ? "  emotion " : "", emotion ? emotion : "");
	const float clip[4] = {r->x, r->y, r->w, r->h};
	if (label[0])
		Text (r->x + r->w - TextWidth (label) - U (4), r->y + U (2), label, clip, 0.75f, 0.7f, 0.9f, 0.9f);
}

static void FP_DrawLanes (void)
{
	static const byte curve_rgba[4] = {250, 210, 90, 255}, key_rgba[4] = {255, 255, 255, 255}, chosen_rgba[4] = {255, 90, 90, 255};
	const float		  lab[4] = {fp.labels.x, fp.labels.y, fp.labels.w, fp.labels.h};
	for (int lane = 0; lane < fp.numlanes; ++lane)
	{
		const rect_t r = FP_Lane (lane);
		Box (r.x, r.y, r.w, r.h - 1, lane & 1 ? 0.07f : 0.09f, lane & 1 ? 0.08f : 0.10f, lane & 1 ? 0.09f : 0.12f, 0.95f);
		Box (r.x, FP_ValueToY (&r, 0.5f), r.w, 1, 0.16f, 0.17f, 0.2f, 1);
		const int	   curve = LSE_FindCurve (fp.doc, fp.lanes[lane]);
		const qboolean mouth = LSM_IsMouth (fp.lanes[lane]);
		/* the name, cut short before the value at the playhead */
		const float	   name_clip[4] = {fp.labels.x, r.y, fp.labels.w - TextWidth ("0.00") - U (12), r.h};
		Text (
			U (8), r.y + U (3), fp.lanes[lane], name_clip, FP_Pinned (fp.lanes[lane]) ? 1.0f : 0.8f, FP_Pinned (fp.lanes[lane]) ? 0.85f : 0.8f,
			FP_Pinned (fp.lanes[lane]) ? 0.4f : 0.85f, 1);
		if (r.h > U (30))
			Text (U (8), r.y + U (16), mouth ? "mouth: phonemes" : "face: kept", lab, 0.5f, 0.5f, 0.55f, 1);
		if (curve < 0)
			continue;
		const lse_curve_t *cv = &fp.doc->curves[curve];
		/* the curves as the file has them, unscaled: r_lipsync_scale only scales the face drawn (snd_lipsync.c), so
		 * what is edited and saved is the line itself */
		const int		   columns = (int)r.w;
		float			   px = 0, py = 0;
		for (int c = 0; c <= columns; c += 2)
		{
			const float t = fp.view_start + (float)c / (float)columns * fp.view_len;
			const float y = FP_ValueToY (&r, LSE_Sample (fp.doc, curve, t * fp.doc->rate)), x = r.x + (float)c;
			if (c)
				Line (px, py, x, y, 1.5f, curve_rgba);
			px = x, py = y;
		}
		/* keys, when there is room to tell them apart */
		const float span = (float)cv->numkeys * fp.view_len / q_max (FP_Duration (), 0.01f);
		if (span < r.w / U (10))
			for (int k = 0; k < cv->numkeys; ++k)
			{
				const float t = (float)cv->keys[k].frame / fp.doc->rate;
				if (t < fp.view_start || t > fp.view_start + fp.view_len)
					continue;
				const float	   x = FP_TimeToX (t), y = FP_ValueToY (&r, cv->keys[k].value), d = U (2.5f);
				const qboolean chosen = fp.sel == SEL_KEY && fp.sel_curve == curve && fp.sel_key == k;
				Quad (x - d, y - d, x + d, y + d, chosen ? chosen_rgba : key_rgba);
			}
		Flush ();
		char value[32];
		q_snprintf (value, sizeof (value), "%.2f", LSE_Sample (fp.doc, curve, fp.playhead * fp.doc->rate));
		Text (fp.labels.w - TextWidth (value) - U (6), r.y + U (3), value, lab, 0.9f, 0.9f, 0.6f, 1);
	}
	if (!fp.numlanes)
	{
		const float clip[4] = {fp.lanebox.x, fp.lanebox.y, fp.lanebox.w, fp.lanebox.h};
		Text (fp.lanebox.x + U (8), fp.lanebox.y + U (8), "no shapes: pin one from the list", clip, 0.6f, 0.6f, 0.6f, 1);
	}
}

static void FP_DrawList (void)
{
	const rect_t *r = &fp.list;
	Fill (r, 0.06f, 0.06f, 0.08f, 0.95f);
	const float clip[4] = {r->x, r->y, r->w, r->h};
	Text (r->x + U (6), r->y + U (2), "Shapes (click: pin)", clip, 0.75f, 0.75f, 0.8f, 1);
	const float row = U (15);
	for (int i = fp.list_scroll; i < fp.numnames; ++i)
	{
		const float y = r->y + U (18) + (float)(i - fp.list_scroll) * row;
		if (y + row > r->y + r->h)
			break;
		const qboolean pinned = FP_Pinned (fp.names[i]), lane = (i < fp.numnames) && !pinned && fp.activity[i] >= 0.0f;
		qboolean	   shown = false;
		for (int l = 0; l < fp.numlanes; ++l)
			shown |= !strcmp (fp.lanes[l], fp.names[i]);
		if (pinned)
			Box (r->x + U (2), y, r->w - U (4), row - 1, 0.3f, 0.26f, 0.1f, 0.9f);
		else if (shown)
			Box (r->x + U (2), y, r->w - U (4), row - 1, 0.14f, 0.16f, 0.2f, 0.9f);
		const float bright = fp.activity[i] >= 0.0f ? 0.9f : 0.45f;
		(void)lane;
		Text (r->x + U (8), y + U (1), fp.names[i], clip, bright, bright, bright * (pinned ? 0.6f : 1.0f), 1);
	}
}

static void FP_DrawToolbar (void)
{
	Fill (&fp.toolbar, 0.13f, 0.14f, 0.17f, 0.97f);
	float x = U (6);
	for (int i = 0; i < NUM_BUTTONS; ++i)
	{
		button_t   *b = &buttons[i];
		const float w = TextWidth (b->label) + U (14);
		b->r = (rect_t){x, fp.toolbar.y + U (3), w, U (20)};
		const qboolean hover = In (&b->r, (float)fp.mouse_x, (float)fp.mouse_y), lit = b->lit && b->lit ();
		Fill (&b->r, lit ? 0.55f : (hover ? 0.3f : 0.2f), lit ? 0.42f : (hover ? 0.32f : 0.22f), lit ? 0.15f : (hover ? 0.38f : 0.26f), 1);
		Text (x + U (7), b->r.y + U (3), b->label, NULL, 1, 1, 1, 1);
		x += w + U (4);
	}
	char title[MAX_QPATH + 96];
	q_snprintf (
		title, sizeof (title), "%s%s%s   entity %d   %.2f / %.2f s", fp.path, fp.fresh ? " (new)" : "", fp.dirty ? " *" : "", fp.entnum, fp.playhead,
		FP_Duration ());
	Text ((float)glwidth - TextWidth (title) - U (10), fp.toolbar.y + U (6), title, NULL, 0.85f, 0.85f, 0.9f, 1);
}

static const char help_line[] =
	"Space play  L loop  wheel zoom  Shift+wheel / right-drag ruler: pan  click: choose  drag: move / time  double-click: retype / insert / add key  "
	"right-click: delete / insert  X split  T words  A auto-align  D derive  Ctrl+Z undo  Ctrl+S save  C camera  F1 help  Esc close";

static const char *const help_text[] = {
	"Faceposer: a line's phonemes, words and face curves, on the face that says it",
	"",
	"Space  play from the playhead, or stop        L  loop the line, or what is chosen (with a little either side)",
	"Home / End  start / end        Left / Right  a frame (Shift: ten)        F  fit the line        + / -  zoom",
	"Mouse wheel  zoom about the pointer   Shift+wheel or right-drag the ruler or middle-drag  pan",
	"Click the ruler, waveform or a lane's blank  move the playhead (drag to scrub)",
	"",
	"Words and phonemes: click to choose; drag the middle to move it, an edge to time it (a neighbour it touches goes",
	"  with it; hold Alt to leave it); double-click to retype (Enter, Tab to the next, Esc to leave it as it was);",
	"  double-click or right-click a gap to insert; right-click or Del to delete; X splits at the playhead;",
	"  I or Ins inserts at the playhead; Tab / [ / ] go to the next or last.",
	"  Phonemes are ARPAbet (AA AE AH AO AW AY B CH D DH EH ER EY F G HH IH IY JH K L M N NG OW OY P R S SH T TH UH UW V W Y Z ZH).",
	"  The mouth follows the phonemes as they change (fp_autoderive); D makes it again by hand, Shift+D from the phonemes alone.",
	"",
	"Words and their phonemes: T types or pastes the line's words (Enter sets them; a word that is new or changed shows orange and has a",
	"  guess at its sound at once). A is Auto-align: it puts phonemes under the orange words, in the time round them, with MFA, then MMS, then",
	"  even spacing, and the mouth and face follow, as one step to undo. Words that were not touched and phonemes put right by hand are left",
	"  alone. Shift+A aligns the whole line again. Shift+Enter in the box sets the words and aligns. A sound with no .lipsync opens as an empty",
	"  line (its caption is offered as the words). Without Python or the tool, or if the aligner fails, the engine guesses from the spelling.",
	"",
	"Lanes: the shapes pinned in the list on the right, then those that move most. Drag a key (Shift: in time only,",
	"  Alt: in weight only); double-click to add one; right-click or Del to delete; Up / Down change the chosen key's",
	"  weight (Shift: by 0.1), Alt+Left / Right its frame. K keys every lane at the playhead.",
	"",
	"Ctrl+Z / Ctrl+Y undo / redo      Ctrl+S save (the old file is kept as .bak)      Ctrl+B re-bake with the bake tool",
	"C  camera on the face; drag above the panel to turn it, wheel there to come closer      Esc  close",
};

static float FP_MeasureText (const char *text, size_t length, void *user)
{
	char buf[256];
	(void)user;
	length = q_min (length, sizeof (buf) - 1);
	memcpy (buf, text, length);
	buf[length] = 0;
	return TextWidth (buf);
}

/* The box the line's words are typed in: over the ruler and the waveform, the words wrapped, the end of them in view. */
static void FP_DrawTextEntry (void)
{
	const float x = U (6), y = fp.ruler.y, w = (float)glwidth - U (12), h = fp.track[LSE_WORDS].y - U (2) - y;
	Box (x, y, w, h, 0.05f, 0.05f, 0.08f, 0.97f);
	Box (x, y, w, 1, 0.9f, 0.7f, 0.3f, 1);
	const float clip[4] = {x, y, w, h};
	Text (
		x + U (8), y + U (3), "The line's words: Enter sets them, Shift+Enter sets them and aligns, Ctrl+V pastes, Ctrl+U clears, Esc cancels", clip, 0.9f,
		0.7f, 0.3f, 1);
	char shown[FP_TEXT_MOST + 2];
	q_snprintf (shown, sizeof (shown), "%s_", fp.text);
	int		  starts[64], lengths[64];
	const int lines = CC_Wrap (shown, w - U (20), 0.0f, FP_MeasureText, NULL, starts, lengths, 64);
	const int rows = q_max (1, (int)((h - U (20)) / U (14))), from = q_max (0, lines - rows);
	for (int i = from; i < lines; ++i)
	{
		char		 row[256];
		const size_t n = q_min ((size_t)lengths[i], sizeof (row) - 1);
		memcpy (row, shown + starts[i], n);
		row[n] = 0;
		Text (x + U (10), y + U (18) + (float)(i - from) * U (14), row, clip, 1, 1, 1, 1);
	}
}

void Faceposer_Draw (cb_context_t *cbx)
{
	if (!fp.active || !fp.doc)
		return;
	fp.cbx = cbx;
	if (!fp.corners)
		fp.corners = (draw_corner_t *)malloc (sizeof (draw_corner_t) * CORNERS_MOST);
	if (!fp.corners)
		return;
	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	FP_Layout ();
	Fill (&fp.panel, 0.02f, 0.02f, 0.03f, 0.88f);
	FP_DrawToolbar ();
	FP_DrawRuler ();
	FP_DrawWave ();
	FP_DrawTrack (LSE_WORDS);
	FP_DrawTrack (LSE_PHONES);
	FP_DrawAxes ();
	FP_DrawLanes ();
	FP_DrawList ();

	/* the playhead */
	const float px = FP_TimeToX (fp.playhead);
	if (px >= fp.ruler.x && px <= fp.ruler.x + fp.ruler.w)
		Box (px - 0.5f * fp.s, fp.ruler.y, q_max (1.0f, fp.s), fp.lanebox.y + fp.lanebox.h - fp.ruler.y, 1.0f, 0.3f, 0.25f, 0.95f);
	const float lab[4] = {0, fp.ruler.y, fp.ruler.x, U (70)};
	char		now[64];
	q_snprintf (now, sizeof (now), "%.3f s", fp.playhead);
	Text (U (8), fp.ruler.y, now, lab, 1.0f, 0.6f, 0.5f, 1);
	q_snprintf (now, sizeof (now), "frame %d", (int)lrintf (fp.playhead * fp.doc->rate));
	Text (U (8), fp.ruler.y + U (14), now, lab, 0.7f, 0.7f, 0.7f, 1);
	const int phone = LSE_SpanAt (fp.doc, LSE_PHONES, fp.playhead), word = LSE_SpanAt (fp.doc, LSE_WORDS, fp.playhead);
	q_snprintf (now, sizeof (now), "%s %s", word >= 0 ? fp.doc->spans[LSE_WORDS][word].text : "", phone >= 0 ? fp.doc->spans[LSE_PHONES][phone].text : "");
	Text (U (8), fp.ruler.y + U (28), now, lab, 0.9f, 0.9f, 0.6f, 1);

	/* the status line: the last message for a while, else the keys */
	Fill (&fp.status_box, 0.1f, 0.1f, 0.12f, 0.97f);
	const float clip[4] = {fp.status_box.x, fp.status_box.y, fp.status_box.w, fp.status_box.h};
	const char *tip = NULL;
	for (int i = 0; i < NUM_BUTTONS; ++i)
		if (In (&buttons[i].r, (float)fp.mouse_x, (float)fp.mouse_y))
			tip = buttons[i].tip;
	if (fp.status[0] && realtime - fp.status_time < 6.0)
		Text (U (8), fp.status_box.y + U (3), fp.status, clip, 1.0f, 0.85f, 0.5f, 1);
	else if (tip)
		Text (U (8), fp.status_box.y + U (3), tip, clip, 0.85f, 0.85f, 0.9f, 1);
	else
		Text (
			U (8), fp.status_box.y + U (3),
			fp.text_entry ? "words: Enter sets them (new ones get a guess), Shift+Enter sets them and aligns, Esc cancels"
			: fp.typing	  ? "typing: what is typed replaces it (Left or Right to add to it); Enter keeps it, Tab keeps it and goes on, Esc leaves it as it was"
						  : help_line,
			clip, 0.65f, 0.65f, 0.7f, 1);

	if (fp.help)
	{
		const int	n = (int)(sizeof (help_text) / sizeof (help_text[0]));
		const float w = q_min ((float)glwidth - U (40), U (900)), h = U (16) * (float)n + U (20);
		const float x = ((float)glwidth - w) * 0.5f, y = q_max (U (10), fp.panel.y - h - U (10));
		Box (x, y, w, h, 0.03f, 0.03f, 0.05f, 0.94f);
		const float hc[4] = {x, y, w, h};
		for (int i = 0; i < n; ++i)
			Text (x + U (12), y + U (10) + U (16) * (float)i, help_text[i], hc, i ? 0.85f : 1.0f, i ? 0.85f : 0.8f, i ? 0.9f : 0.4f, 1);
	}
	if (fp.text_entry)
		FP_DrawTextEntry ();
	if (fp.bake)
	{
		char	  msg[96];
		const int secs = (int)(realtime - fp.bake_time);
		if (fp.bake_kind == JOB_REBAKE)
			q_snprintf (msg, sizeof (msg), "re-baking... %d s", secs);
		else if (fp.bake_kind == JOB_LINE)
			q_snprintf (msg, sizeof (msg), "aligning the line%.*s %d s", 1 + (int)(realtime * 2.0) % 3, "...", secs);
		else
			q_snprintf (
				msg, sizeof (msg), "aligning %d word%s%.*s %d s", fp.bake_words, fp.bake_words == 1 ? "" : "s", 1 + (int)(realtime * 2.0) % 3, "...", secs);
		Text ((float)glwidth - TextWidth (msg) - U (10), fp.status_box.y + U (3), msg, NULL, 0.5f, 0.9f, 0.5f, 1);
	}
}

/* ---- commands ---- */

static void Faceposer_f (void)
{
	if (Cmd_Argc () > 3)
	{
		Con_Printf ("faceposer [entity number] [sound]: pose the face of an entity saying a line (docs/faceposer.md)\n");
		return;
	}
	int			entnum = 0;
	const char *sound = NULL;
	for (int i = 1; i < Cmd_Argc (); ++i)
	{
		const char *a = Cmd_Argv (i);
		if (q_isdigit (a[0]) && !strchr (a, '.') && !strchr (a, '/'))
			entnum = atoi (a);
		else
			sound = a;
	}
	if (!entnum && fp.active)
		entnum = fp.entnum;
	FP_Open (entnum, sound);
}

static void Faceposer_Close_f (void)
{
	if (fp.active && fp.dirty && !(Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "force")))
	{
		Con_Printf ("faceposer: %s has changes not saved: faceposer_save first, or faceposer_close force\n", fp.path);
		return;
	}
	FP_Close ();
}

static qboolean FP_Need (void)
{
	if (fp.active && fp.doc)
		return true;
	Con_Printf ("faceposer: not open\n");
	return false;
}

static void Faceposer_Save_f (void)
{
	if (FP_Need ())
		FP_Save (), Con_Printf ("%s\n", fp.status);
}

static void Faceposer_Derive_f (void)
{
	if (!FP_Need ())
		return;
	FP_Before ("make the mouth again");
	FP_Derive (Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "full"), false);
	FP_After (false);
	Con_Printf ("%s\n", fp.status);
}

static void Faceposer_Rebake_f (void)
{
	if (FP_Need ())
		FP_Rebake (), Con_Printf ("%s\n", fp.status);
}

/* faceposer_autoalign [full]: phonemes under the words that are new or changed (full: the whole line again) */
static void Faceposer_Autoalign_f (void)
{
	if (!FP_Need ())
		return;
	FP_Autoalign (Cmd_Argc () > 1 && !strcmp (Cmd_Argv (1), "full"));
	Con_Printf ("%s\n", fp.status);
}

/* faceposer_text [words]: the line's words as typed here (the words of the line, with none given); Auto-align puts phonemes under them */
static void Faceposer_Text_f (void)
{
	if (!FP_Need ())
		return;
	if (Cmd_Argc () < 2)
	{
		char text[FP_LINE_WORDS];
		FP_LineText (text, sizeof (text));
		Con_Printf ("faceposer_text <words>: sets the line's words (faceposer_autoalign then puts phonemes under them); now: %s\n", text[0] ? text : "(none)");
		return;
	}
	if (fp.bake)
	{
		Con_Printf ("faceposer: wait for the %s to finish\n", fp.bake_kind == JOB_REBAKE ? "re-bake" : "auto-align");
		return;
	}
	FP_SetWords (Cmd_Args ());
	Con_Printf ("%s\n", fp.status);
}

/* faceposer_words: each word with its time and its phonemes, and which are still to be aligned (for looking, and for tests) */
static void Faceposer_Words_f (void)
{
	if (!FP_Need ())
		return;
	for (int i = 0; i < fp.doc->numspans[LSE_WORDS]; ++i)
	{
		const lse_span_t *w = &fp.doc->spans[LSE_WORDS][i];
		int				  first, count;
		char			  line[512];
		size_t			  n = 0;
		LSE_PhonesOfWord (fp.doc, i, &first, &count);
		line[0] = 0;
		for (int p = 0; p < count && n + LSE_TEXT < sizeof (line); ++p)
			n += (size_t)q_snprintf (line + n, sizeof (line) - n, "%s%s", p ? " " : "", fp.doc->spans[LSE_PHONES][first + p].text);
		Con_Printf ("word %d %s %.3f-%.3f%s: %s\n", i, w->text, w->start, w->end, w->unaligned ? " (to align)" : "", line);
	}
}

static void Faceposer_Undo_f (void)
{
	if (FP_Need ())
		FP_Undo (), Con_Printf ("%s\n", fp.status);
}

static void Faceposer_Redo_f (void)
{
	if (FP_Need ())
		FP_Redo (), Con_Printf ("%s\n", fp.status);
}

static void Faceposer_Play_f (void)
{
	if (!FP_Need ())
		return;
	if (Cmd_Argc () > 1)
		fp.playhead = CLAMP (0.0f, (float)atof (Cmd_Argv (1)), FP_Duration ());
	FP_TogglePlay ();
}

/* faceposer_seek <seconds>: the playhead there, for looking at one moment (and for screenshots) */
static void Faceposer_Seek_f (void)
{
	if (!FP_Need () || Cmd_Argc () < 2)
		return;
	FP_StopAudio ();
	fp.playhead = CLAMP (0.0f, (float)atof (Cmd_Argv (1)), FP_Duration ());
}

/* faceposer_select phone|word <index>: chooses one, as a click would */
static void Faceposer_Select_f (void)
{
	if (!FP_Need () || Cmd_Argc () < 3)
		return;
	const int track = !strcmp (Cmd_Argv (1), "word") ? LSE_WORDS : LSE_PHONES, i = atoi (Cmd_Argv (2));
	if (i < 0 || i >= fp.doc->numspans[track])
		return;
	fp.sel = track, fp.sel_index = i;
	fp.playhead = fp.doc->spans[track][i].start;
}

/* faceposer_phone <index> <ARPAbet> [start end]: retypes and times a phoneme from the console */
static void Faceposer_Phone_f (void)
{
	if (!FP_Need ())
		return;
	if (Cmd_Argc () != 3 && Cmd_Argc () != 5)
	{
		Con_Printf ("faceposer_phone <index> <ARPAbet> [start end]\n");
		return;
	}
	const int i = atoi (Cmd_Argv (1));
	if (i < 0 || i >= fp.doc->numspans[LSE_PHONES])
	{
		Con_Printf ("faceposer_phone: no phoneme %d\n", i);
		return;
	}
	FP_Before ("change a phoneme");
	char text[LSE_TEXT];
	q_strlcpy (text, Cmd_Argv (2), sizeof (text));
	for (char *p = text; *p; ++p)
		*p = (char)q_toupper (*p);
	LSE_SpanSetText (fp.doc, LSE_PHONES, i, text);
	if (Cmd_Argc () == 5)
	{
		LSE_SpanSetEdge (fp.doc, LSE_PHONES, i, 0, (float)atof (Cmd_Argv (3)), 1);
		LSE_SpanSetEdge (fp.doc, LSE_PHONES, i, 1, (float)atof (Cmd_Argv (4)), 1);
	}
	FP_After (true);
	const lse_span_t *s = &fp.doc->spans[LSE_PHONES][i];
	Con_Printf ("phoneme %d: %s %.3f to %.3f\n", i, s->text, s->start, s->end);
}

static void Faceposer_Info_f (void)
{
	if (!FP_Need ())
		return;
	Con_Printf ("%s (%s), entity %d%s\n", fp.path, fp.ospath, fp.entnum, fp.dirty ? ", changed" : "");
	Con_Printf (
		"%.2f s at %g keys/s; %d words (%d to align), %d phonemes%s, %d shapes; %d to undo, %d to redo\n", FP_Duration (), fp.doc->rate,
		fp.doc->numspans[LSE_WORDS], FP_Unaligned (), fp.doc->numspans[LSE_PHONES], LSM_Stale (fp.doc) ? " (the mouth not made from them yet)" : "",
		fp.doc->numcurves, fp.history.numundo, fp.history.numredo);
	Con_Printf (
		"playhead %.3f; mouth: lead %g, jaw %g, lip %g, jali_range %g; sound %s\n", fp.playhead, fp.settings.lead, fp.settings.jaw, fp.settings.lip,
		fp.settings.jali_range, fp.voice ? "measured" : "not there");
	Con_Printf ("caption %s, %d chunks kept as they were; face %s\n", fp.doc->capt ? "kept" : "none", fp.doc->numextra, fp.have_face ? "found" : "not found");
	if (fp.have_face && fp.entnum > 0 && fp.entnum < cl.num_entities)
	{
		const entity_t *e = &cl.entities[fp.entnum];
		Con_Printf (
			"face at %.1f %.1f %.1f on the model, which is at %.1f %.1f %.1f facing %.0f; camera %s, view from %.1f %.1f %.1f\n", fp.face[0], fp.face[1],
			fp.face[2], e->origin[0], e->origin[1], e->origin[2], e->angles[YAW], fp.camera ? "on" : "off", r_refdef.vieworg[0], r_refdef.vieworg[1],
			r_refdef.vieworg[2]);
	}
}

void Faceposer_Init (void)
{
	Cvar_RegisterVariable (&fp_pause);
	Cvar_RegisterVariable (&fp_autoderive);
	Cvar_RegisterVariable (&fp_lanes);
	Cvar_RegisterVariable (&fp_panel);
	Cvar_RegisterVariable (&fp_camera);
	Cvar_RegisterVariable (&fp_cam_dist);
	Cvar_RegisterVariable (&fp_python);
	Cvar_RegisterVariable (&fp_tools);
	Cvar_RegisterVariable (&fp_bake_args);
	Cvar_RegisterVariable (&fp_aligner);
	Cmd_AddCommand ("faceposer", Faceposer_f);
	Cmd_AddCommand ("faceposer_close", Faceposer_Close_f);
	Cmd_AddCommand ("faceposer_save", Faceposer_Save_f);
	Cmd_AddCommand ("faceposer_derive", Faceposer_Derive_f);
	Cmd_AddCommand ("faceposer_rebake", Faceposer_Rebake_f);
	Cmd_AddCommand ("faceposer_autoalign", Faceposer_Autoalign_f);
	Cmd_AddCommand ("faceposer_text", Faceposer_Text_f);
	Cmd_AddCommand ("faceposer_words", Faceposer_Words_f);
	Cmd_AddCommand ("faceposer_undo", Faceposer_Undo_f);
	Cmd_AddCommand ("faceposer_redo", Faceposer_Redo_f);
	Cmd_AddCommand ("faceposer_play", Faceposer_Play_f);
	Cmd_AddCommand ("faceposer_seek", Faceposer_Seek_f);
	Cmd_AddCommand ("faceposer_select", Faceposer_Select_f);
	Cmd_AddCommand ("faceposer_phone", Faceposer_Phone_f);
	Cmd_AddCommand ("faceposer_info", Faceposer_Info_f);
	fp.sel = SEL_NONE;
}
