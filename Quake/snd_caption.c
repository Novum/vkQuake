/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
Closed captions in the game: a voice line that has words to show (in the .lipsync
beside it, or in a captions file) shows them at the bottom of the screen while
it is heard, with the speaker's name in their colour.

When a sound starts, what it says is looked for in the captions files
(sound/captions.txt, then sound/captions_<cc_language>.txt, each line a sound, its
words and optionally a speaker and a colour: they win over the sound's own) and in
its .lipsync. A sound with neither has no caption, and costs nothing more. The
caption lasts as long as the sound does, and fades a moment after it. A sound
that is stopped or taken over by another on its channel, as the mixer does it,
fades at once. A sound that nothing is heard of (too far away) shows nothing.

Nothing here needs a face: a narrator's sound, or one that plays from the world,
has captions as any other does. Like lip sync, they need the sound system to be running
(S_PrecacheSound gives nothing back without it), but not a speaker to hear.
See docs/captions.md.
*/
#include "quakedef.h"
#include "caption.h"
#include "lipsync.h"
#include "sv_dialogue.h"

#define CAPTION_LINES 8 /* lines to a caption */

static cvar_t closecaption = {"closecaption", "1", CVAR_ARCHIVE};
static cvar_t cc_scale = {"cc_scale", "1", CVAR_ARCHIVE};
static cvar_t cc_alpha = {"cc_alpha", "0.72", CVAR_ARCHIVE};
static cvar_t cc_max = {"cc_max", "4", CVAR_ARCHIVE};
static cvar_t cc_linger = {"cc_linger", "0.6", CVAR_ARCHIVE};
static cvar_t cc_fade = {"cc_fade", "0.4", CVAR_ARCHIVE};
static cvar_t cc_bottom = {"cc_bottom", "72", CVAR_ARCHIVE};
static cvar_t cc_names = {"cc_names", "1", CVAR_ARCHIVE};
static cvar_t cc_language = {"cc_language", "", CVAR_ARCHIVE};

static cc_list_t  list;
static cc_table_t table;
static qboolean	  table_loaded;
static char		  table_language[32];

static void Caption_LoadFile (const char *path)
{
	unsigned int path_id;
	byte		*data = COM_LoadFile (path, &path_id);
	if (!data)
		return;
	char why[128];
	CC_TableParse (&table, (const char *)data, (size_t)com_filesize, why, sizeof (why));
	if (why[0])
		Con_Warning ("%s: %s\n", path, why);
	Mem_Free (data);
}

/* The captions files, read again when the language is not the one they were read for. */
static void Caption_LoadTable (void)
{
	if (table_loaded && !strcmp (table_language, cc_language.string))
		return;
	CC_TableClear (&table);
	q_strlcpy (table_language, cc_language.string, sizeof (table_language));
	Caption_LoadFile ("sound/captions.txt");
	if (table_language[0] && !strchr (table_language, '/') && !strchr (table_language, '\\') && !strstr (table_language, ".."))
		Caption_LoadFile (va ("sound/captions_%s.txt", table_language));
	table_loaded = true;
}

static void Caption_Reload_f (void)
{
	table_loaded = false;
	Caption_LoadTable ();
	Con_Printf ("%d captions in the captions files\n", table.count);
}

/* The mixer began a sound on an entity's channel, hearable, and (when it knows it) of this many seconds. delay is how far
 * ahead of the speakers it is. */
void Caption_SoundStarted (int entnum, int entchannel, const char *sound, float delay, float duration)
{
	if (!sound || !sound[0])
		return;
	CC_Stop (&list, realtime, entnum, entchannel); /* the sound that was there is gone */
	if (!closecaption.value)
		return;
	Caption_LoadTable ();
	const cc_entry_t *entry = CC_TableFind (&table, sound);
	const lipsync_t	 *ls = (const lipsync_t *)Lipsync_Get (sound);
	const char		 *text = entry ? entry->text : ls ? ls->caption : NULL;
	if (!text || !text[0])
		return;
	const char	*speaker = entry && entry->speaker[0] ? entry->speaker : ls && ls->speaker ? ls->speaker : "";
	float		 color[3];
	const float *use_color = NULL;
	if (entry && entry->has_color)
		use_color = entry->color;
	else if (ls && ls->has_color && !(entry && entry->speaker[0]))
		use_color = ls->color;
	if (use_color)
		memcpy (color, use_color, sizeof (color));
	if (!(duration > 0.0f) && ls)
		duration = ls->duration;
	CC_Add (&list, realtime, entnum, entchannel, text, speaker, use_color ? color : NULL, delay, duration);
}

/* The caption the captions files give a sound (not the .lipsync's): its words in text, true if there are some. The Faceposer
 * starts a line it has no .lipsync for from them. */
qboolean Caption_Lookup (const char *sound, char *text, size_t size)
{
	Caption_LoadTable ();
	const cc_entry_t *entry = CC_TableFind (&table, sound);
	if (!entry || !entry->text || !entry->text[0])
		return false;
	q_strlcpy (text, entry->text, size);
	return true;
}

/* A sound was stopped, or another took its channel. */
void Caption_SoundStopped (int entnum, int entchannel)
{
	CC_Stop (&list, realtime, entnum, entchannel);
}

void Caption_StopAll (void)
{
	CC_Clear (&list);
}

/* ---- Drawing ---- */

static float Caption_Measure (const char *text, size_t length, void *size)
{
	return Draw_UITextWidth (text, length, *(float *)size);
}

typedef struct
{
	const cc_caption_t *caption;
	float				alpha, prefix_wide;
	char				prefix[CC_NAME + 4];
	int					lines, starts[CAPTION_LINES], lengths[CAPTION_LINES];
} caption_view_t;

void Caption_Draw (cb_context_t *cbx)
{
	if (!closecaption.value || cls.state != ca_connected || CL_Dialogue_Showing ())
		return;
	const float			fade_in = 0.12f, linger = q_max (cc_linger.value, 0.0f), fade_out = q_max (cc_fade.value, 0.0f);
	const cc_caption_t *shown[CC_SLOTS];
	const int			count = CC_Visible (&list, realtime, fade_in, linger, fade_out, CLAMP (1, (int)cc_max.value, CC_SLOTS), shown);
	if (!count)
		return;

	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	const float scale = (float)glheight / 720.0f * CLAMP (0.5f, cc_scale.value, 3.0f);
	float		size = 22.0f * scale;
	const float line_high = Draw_UILineHeight (size) * 1.12f, pad = 12.0f * scale, gap = 7.0f * scale;
	const float room = q_min ((float)glwidth - 48.0f * scale, 880.0f * scale) - 2.0f * pad;

	caption_view_t view[CC_SLOTS];
	float		   wide = 0, high = 0, top_alpha = 0;
	for (int i = 0; i < count; ++i)
	{
		caption_view_t *v = &view[i];
		v->caption = shown[i];
		v->alpha = CC_Alpha (shown[i], realtime, fade_in, linger, fade_out);
		v->prefix[0] = 0;
		if (shown[i]->speaker[0] && cc_names.value)
			q_snprintf (v->prefix, sizeof (v->prefix), "%s:", shown[i]->speaker);
		v->prefix_wide = v->prefix[0] ? Draw_UITextWidth (v->prefix, strlen (v->prefix), size) + 0.35f * size : 0.0f;
		v->lines = CC_Wrap (shown[i]->text, room, v->prefix_wide, Caption_Measure, &size, v->starts, v->lengths, CAPTION_LINES);
		for (int l = 0; l < v->lines; ++l)
		{
			const float w = Draw_UITextWidth (shown[i]->text + v->starts[l], (size_t)v->lengths[l], size) + (l == 0 ? v->prefix_wide : 0.0f);
			wide = q_max (wide, w);
		}
		if (v->prefix[0] && !v->lines)
			wide = q_max (wide, v->prefix_wide);
		high += line_high * (float)q_max (v->lines, 1) + (i ? gap : 0.0f);
		top_alpha = q_max (top_alpha, v->alpha);
	}
	wide = q_min (wide + 2.0f * pad, room + 2.0f * pad);
	const float box_x = floorf (((float)glwidth - wide) * 0.5f);
	const float box_high = high + 2.0f * pad;
	const float box_y = floorf ((float)glheight - CLAMP (0.0f, cc_bottom.value, 400.0f) * scale - box_high);
	Draw_FillRGBA (cbx, box_x, box_y, wide, box_high, 0.0f, 0.0f, 0.0f, CLAMP (0.0f, cc_alpha.value, 1.0f) * top_alpha);

	float y = box_y + pad;
	for (int i = 0; i < count; ++i)
	{
		const caption_view_t *v = &view[i];
		const float			 *c = v->caption->color;
		if (v->prefix[0])
			Draw_UIText (cbx, box_x + pad, y, size, v->prefix, NULL, c[0], c[1], c[2], v->alpha);
		for (int l = 0; l < v->lines; ++l)
		{
			char line[CC_TEXT];
			memcpy (line, v->caption->text + v->starts[l], (size_t)v->lengths[l]);
			line[v->lengths[l]] = 0;
			Draw_UIText (cbx, box_x + pad + (l == 0 ? v->prefix_wide : 0.0f), y + (float)l * line_high, size, line, NULL, 0.96f, 0.96f, 0.93f, v->alpha);
		}
		y += line_high * (float)q_max (v->lines, 1) + gap;
	}
}

/* cc_test <words> [speaker [seconds]]: puts a caption on the screen, to see how it looks */
static void Caption_Test_f (void)
{
	if (Cmd_Argc () < 2)
	{
		Con_Printf ("cc_test <words> [speaker [seconds]]\n");
		return;
	}
	CC_Add (&list, realtime, -1, 0, Cmd_Argv (1), Cmd_Argc () > 2 ? Cmd_Argv (2) : "", NULL, 0.0f, Cmd_Argc () > 3 ? (float)atof (Cmd_Argv (3)) : 0.0f);
}

static void Caption_Info_f (void)
{
	int shown = 0;
	for (int i = 0; i < CC_SLOTS; ++i)
	{
		const cc_caption_t *c = &list.items[i];
		if (!c->used)
			continue;
		Con_Printf (
			"entity %d channel %d: %s%s%s, %.2f to %.2f s%s\n", c->entnum, c->entchannel, c->speaker, c->speaker[0] ? ": " : "", c->text, c->start - realtime,
			c->end - realtime, c->stop ? ", stopped" : "");
		++shown;
	}
	Caption_LoadTable ();
	Con_Printf ("%d captions held; %d in the captions files, language \"%s\"\n", shown, table.count, table_language);
}

void Caption_Init (void)
{
	Cvar_RegisterVariable (&closecaption);
	Cvar_RegisterVariable (&cc_scale);
	Cvar_RegisterVariable (&cc_alpha);
	Cvar_RegisterVariable (&cc_max);
	Cvar_RegisterVariable (&cc_linger);
	Cvar_RegisterVariable (&cc_fade);
	Cvar_RegisterVariable (&cc_bottom);
	Cvar_RegisterVariable (&cc_names);
	Cvar_RegisterVariable (&cc_language);
	Cmd_AddCommand ("cc_test", Caption_Test_f);
	Cmd_AddCommand ("cc_info", Caption_Info_f);
	Cmd_AddCommand ("cc_reload", Caption_Reload_f);
}
