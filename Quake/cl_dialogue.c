/* Talk on the screen: who is speaking, what they say as it is said, and what
 * may be said back. On a listen server the client reads what its own player
 * is shown straight from the server (sv_dialogue.h). See docs/dialogue.md. */
#include "quakedef.h"
#include "sv_dialogue.h"

/* How big the words are on a screen 720 high, and how many lines a thing said may run to. */
#define WORDS_SIZE	   24.0f
#define NAME_SIZE	   20.0f
#define MOST_LINES	   6
/* A reply that turns into another begins to after this long on show, and is done this long after that. */
#define TURNS_AFTER	   1.4f
#define TURNS_FOR	   0.9f
/* Replies cannot be chosen with the mouse until they have been up this long. */
#define CLICK_AFTER	   0.25f

static cvar_t scr_dialogue_scale = {"scr_dialogue_scale", "1", CVAR_ARCHIVE};

static unsigned CL_Dialogue_Hash (unsigned a, unsigned b)
{
	unsigned h = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u) * 0x85ebca6bu;
	h ^= h >> 15;
	h *= 0x2c1b3c6du;
	h ^= h >> 12;
	return h;
}

/* Words shown wrong: here and there a letter is some other mark, and which changes many times a second. */
static void CL_Dialogue_Wrong (char *text, unsigned salt, float how_much)
{
	static const char marks[] = "#%&@?/\\|<>=+*~^";
	const unsigned	  now = (unsigned)(realtime * 14.0);
	for (size_t i = 0; text[i]; ++i)
	{
		const unsigned char c = (unsigned char)text[i];
		if (c < 33 || c >= 127) continue; /* spaces stay, so the words stay the length they were; and nothing is cut out of the middle of a letter of several bytes */
		if ((float)(CL_Dialogue_Hash ((unsigned)i + salt * 131u, now) & 1023u) < how_much * 1023.0f) text[i] = marks[CL_Dialogue_Hash ((unsigned)i, now + salt) % (sizeof (marks) - 1)];
	}
}

/* A thing said, cut into lines no wider than there is room for: where each line begins in the text and how long it is. */
static int CL_Dialogue_Lines (const char *text, float size, float room, int starts[MOST_LINES], int lengths[MOST_LINES])
{
	int count = 0, at = 0;
	const int total = (int)strlen (text);
	while (at < total && count < MOST_LINES)
	{
		while (text[at] == ' ')
			++at;
		int end = at, fits = at;
		while (end < total)
		{
			int next = end;
			while (next < total && text[next] != ' ')
				++next;
			if (Draw_UITextWidth (text + at, (size_t)(next - at), size) > room && fits > at) break;
			fits = next;
			end = next;
			while (end < total && text[end] == ' ')
				++end;
		}
		/* The last line there is room for takes what is left, and is trimmed by the box. */
		if (count == MOST_LINES - 1) fits = total;
		starts[count] = at;
		lengths[count++] = fits - at;
		at = fits;
	}
	return count;
}

/* Whether there is a talk to show this player. Only the game's own server can say: see docs/dialogue.md. */
static qboolean CL_Dialogue_View (dialogue_view_t *view)
{
	return sv.active && cls.state == ca_connected && cl.viewentity >= 1 && SV_Dialogue_View (cl.viewentity, view);
}

qboolean CL_Dialogue_Showing (void)
{
	return sv.active && cls.state == ca_connected && cl.viewentity >= 1 && SV_Dialogue_Talking (cl.viewentity);
}

/* Where the box is and how it is set out, for drawing it and for telling what the mouse is over. */
typedef struct
{
	float scale, size, name_size, line_high, pad;
	float x, y, wide, high;
	float name_high, replies_y;
	int	  lines, starts[MOST_LINES], lengths[MOST_LINES];
} dialogue_layout_t;

static void CL_Dialogue_Layout (const dialogue_view_t *view, dialogue_layout_t *layout)
{
	layout->scale = (float)glheight / 720.0f * CLAMP (0.5f, scr_dialogue_scale.value, 3.0f);
	layout->size = WORDS_SIZE * layout->scale;
	layout->name_size = NAME_SIZE * layout->scale;
	layout->line_high = Draw_UILineHeight (layout->size) * 1.15f;
	layout->pad = 18.0f * layout->scale;
	layout->wide = q_min ((float)glwidth - 32.0f * layout->scale, 980.0f * layout->scale);
	layout->lines = CL_Dialogue_Lines (view->text, layout->size, layout->wide - 2 * layout->pad, layout->starts, layout->lengths);
	layout->name_high = view->speaker[0] ? Draw_UILineHeight (layout->name_size) * 1.3f : 0;
	const float said_high = layout->line_high * (float)q_max (layout->lines, 1);
	layout->high = layout->pad * 2 + layout->name_high + said_high + layout->line_high * (float)view->reply_count + (view->reply_count ? layout->pad * 0.5f : 0);
	layout->x = floorf (((float)glwidth - layout->wide) * 0.5f);
	layout->y = floorf ((float)glheight - layout->high - 56.0f * layout->scale);
	layout->replies_y = layout->y + layout->pad + layout->name_high + said_high + layout->pad * 0.5f;
}

/* The reply the mouse is over, counted from 0, or -1. Replies that have only just come up cannot be chosen yet: a
 * press meant for the line before them is not an answer. */
static int CL_Dialogue_ReplyUnderMouse (const dialogue_view_t *view, const dialogue_layout_t *layout)
{
	if (!view->reply_count || key_dest != key_game || vid.width <= 0 || vid.height <= 0) return -1;
	int mouse_x, mouse_y;
	IN_GetMousePos (&mouse_x, &mouse_y);
	const float at_x = (float)mouse_x * (float)glwidth / (float)vid.width, at_y = (float)mouse_y * (float)glheight / (float)vid.height;
	if (at_x < layout->x || at_x >= layout->x + layout->wide || at_y < layout->replies_y) return -1;
	const int row = (int)((at_y - layout->replies_y) / layout->line_high);
	return row < view->reply_count ? row : -1;
}

/* The mouse is free while someone talks: the left button on a reply gives it, and anywhere else goes on, as fire does. */
qboolean CL_Dialogue_KeyEvent (int key, qboolean down)
{
	/* Only the press: the button's release still reaches the game, which may have seen it pressed before the talk began. */
	if (key != K_MOUSE1 || !down || key_dest != key_game) return false;
	dialogue_view_t view;
	if (!CL_Dialogue_View (&view)) return false;
	if (view.reply_count)
	{
		dialogue_layout_t layout;
		CL_Dialogue_Layout (&view, &layout);
		const int reply = CL_Dialogue_ReplyUnderMouse (&view, &layout);
		if (reply >= 0 && view.replies_for > CLICK_AFTER) Cbuf_AddText (va ("dialogue reply %d\n", reply + 1));
	}
	else
		Cbuf_AddText ("dialogue next\n");
	return true;
}

void CL_Dialogue_Draw (cb_context_t *cbx)
{
	dialogue_view_t view;
	if (!CL_Dialogue_View (&view)) return;

	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	dialogue_layout_t layout;
	CL_Dialogue_Layout (&view, &layout);
	const float scale = layout.scale, size = layout.size, name_size = layout.name_size, line_high = layout.line_high, pad = layout.pad;
	const float x = layout.x, y = layout.y, wide = layout.wide, high = layout.high, name_high = layout.name_high;
	const int	lines = layout.lines, *starts = layout.starts, *lengths = layout.lengths;

	/* How much of what is said has been said so far. */
	const int	total = (int)strlen (view.text);
	int			said = view.all_at_once ? total : (int)(view.shown_for * DIALOGUE_LETTERS_A_SECOND);
	if (said > total) said = total;
	/* Not half of a letter of several bytes. */
	while (said > 0 && said < total && ((unsigned char)view.text[said] & 0xc0) == 0x80)
		--said;

	const float *colour = view.colour;
	/* The box: dark, with a line of the speaker's colour along its top. What is wrong shakes a little. */
	float shake_x = 0, shake_y = 0;
	if (view.glitch)
	{
		const unsigned now = (unsigned)(realtime * 30.0);
		shake_x = ((float)(CL_Dialogue_Hash (1, now) & 255u) / 255.0f - 0.5f) * 3.0f * scale;
		shake_y = ((float)(CL_Dialogue_Hash (2, now) & 255u) / 255.0f - 0.5f) * 2.0f * scale;
	}
	Draw_FillRGBA (cbx, x, y, wide, high, 0.02f, 0.02f, 0.035f, 0.84f);
	Draw_FillRGBA (cbx, x, y, wide, 2.0f * scale, colour[0], colour[1], colour[2], 0.9f);
	Draw_FillRGBA (cbx, x, y + high - 1.0f * scale, wide, 1.0f * scale, colour[0], colour[1], colour[2], 0.35f);

	float at_y = y + pad;
	if (view.speaker[0])
	{
		char name[sizeof (view.speaker)];
		q_strlcpy (name, view.speaker, sizeof (name));
		if (view.glitch) CL_Dialogue_Wrong (name, 977, 0.2f);
		Draw_UIText (cbx, x + pad + shake_x, at_y + shake_y, name_size, name, NULL, colour[0], colour[1], colour[2], 1.0f);
		at_y += name_high;
	}
	for (int i = 0; i < lines; ++i)
	{
		const int shown = q_min (lengths[i], said - starts[i]);
		if (shown <= 0) break;
		char line[DIALOGUE_TEXT];
		memcpy (line, view.text + starts[i], (size_t)shown);
		line[shown] = 0;
		if (view.glitch)
		{
			/* The same words a little to one side in red, and the words over them with marks among the letters. */
			Draw_UIText (cbx, x + pad + shake_x + 2.0f * scale, at_y + (float)i * line_high + shake_y, size, line, NULL, 0.9f, 0.1f, 0.15f, 0.55f);
			CL_Dialogue_Wrong (line, (unsigned)i, 0.07f);
		}
		Draw_UIText (cbx, x + pad + shake_x, at_y + (float)i * line_high + shake_y, size, line, NULL, 0.93f, 0.93f, 0.9f, 1.0f);
	}
	at_y += line_high * (float)q_max (lines, 1);

	if (view.reply_count)
	{
		at_y = layout.replies_y;
		const int under_mouse = CL_Dialogue_ReplyUnderMouse (&view, &layout);
		for (int i = 0; i < view.reply_count; ++i)
		{
			char words[DIALOGUE_TEXT], shown[DIALOGUE_TEXT + 8];
			q_strlcpy (words, view.replies[i], sizeof (words));
			float r = 0.95f, g = 0.85f, b = 0.55f;
			if (view.turned[i][0] && view.replies_for > TURNS_AFTER)
			{
				/* It turns into something else, from its first letter on: what has turned is the new words, and what has not
				 * yet is the old with marks among them. */
				const float along = CLAMP (0.0f, (view.replies_for - TURNS_AFTER) / TURNS_FOR, 1.0f);
				const int	old_length = (int)strlen (view.replies[i]), new_length = (int)strlen (view.turned[i]);
				if (along >= 1.0f) q_strlcpy (words, view.turned[i], sizeof (words));
				else
				{
					const int edge = (int)(along * (float)q_max (old_length, new_length));
					CL_Dialogue_Wrong (words, 4242 + (unsigned)i, 0.35f);
					for (int k = 0; k < edge && k < (int)sizeof (words) - 1; ++k)
						words[k] = k < new_length ? view.turned[i][k] : ' ';
					if (edge >= old_length) words[q_min (edge, (int)sizeof (words) - 1)] = 0;
				}
				r = 0.95f;
				g = 0.85f - 0.6f * along;
				b = 0.55f - 0.4f * along;
			}
			if (i == under_mouse)
			{
				/* The one the mouse is over is lit, and a little brighter. */
				Draw_FillRGBA (cbx, x + pad * 0.5f, at_y + (float)i * line_high, wide - pad, line_high, colour[0], colour[1], colour[2], 0.16f);
				r = q_min (1.0f, r + 0.05f);
				g = q_min (1.0f, g + 0.12f);
				b = q_min (1.0f, b + 0.3f);
			}
			q_snprintf (shown, sizeof (shown), "%d.  %s", i + 1, words);
			Draw_UIText (cbx, x + pad, at_y + (float)i * line_high + (line_high - Draw_UILineHeight (size)) * 0.5f, size, shown, NULL, r, g, b, 1.0f);
		}
	}
	else if (said >= total && ((int)(realtime * 2.5) & 1))
	{
		/* All of it has been said: a mark that it waits to go on. */
		const float mark = 8.0f * scale;
		Draw_FillRGBA (cbx, x + wide - pad - mark, y + high - pad * 0.6f - mark, mark, mark, colour[0], colour[1], colour[2], 0.9f);
	}
}

void CL_Dialogue_Init (void)
{
	Cvar_RegisterVariable (&scr_dialogue_scale);
}
