/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver closed captions: the parts that need no engine. See caption.h and docs/captions.md. */
#include "caption.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Colours ---- */

static int HexDigit (int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

int CC_ParseColor (const char *text, float rgb[3])
{
	if (!text)
		return 0;
	while (*text == ' ' || *text == '\t')
		++text;
	if (*text == '#')
	{
		++text;
		int	   digits[6];
		size_t n = 0;
		while (n < 6 && HexDigit ((unsigned char)text[n]) >= 0)
			digits[n] = HexDigit ((unsigned char)text[n]), ++n;
		if (HexDigit ((unsigned char)text[n]) >= 0)
			return 0;
		const char *rest = text + n;
		while (*rest == ' ' || *rest == '\t')
			++rest;
		if (*rest || (n != 3 && n != 6))
			return 0;
		for (int i = 0; i < 3; ++i)
			rgb[i] = (n == 3 ? (float)(digits[i] * 17) : (float)(digits[2 * i] * 16 + digits[2 * i + 1])) / 255.0f;
		return 1;
	}
	float		v[3];
	char	   *end;
	const char *at = text;
	for (int i = 0; i < 3; ++i)
	{
		v[i] = strtof (at, &end);
		if (end == at || !isfinite (v[i]) || v[i] < 0.0f)
			return 0;
		at = end;
	}
	while (*at == ' ' || *at == '\t')
		++at;
	if (*at)
		return 0;
	const float scale = (v[0] > 1.0f || v[1] > 1.0f || v[2] > 1.0f) ? 255.0f : 1.0f;
	for (int i = 0; i < 3; ++i)
		rgb[i] = fminf (v[i] / scale, 1.0f);
	return 1;
}

void CC_SpeakerColor (const char *speaker, float rgb[3])
{
	static const unsigned char palette[][3] = {
		{255, 214, 102}, /* amber */
		{120, 200, 255}, /* sky */
		{255, 138, 128}, /* coral */
		{140, 230, 160}, /* mint */
		{214, 160, 255}, /* lilac */
		{255, 176, 96},	 /* orange */
		{110, 226, 220}, /* teal */
		{240, 150, 210}, /* pink */
	};
	unsigned h = 5381u;
	for (const unsigned char *p = (const unsigned char *)(speaker ? speaker : ""); *p; ++p)
		h = h * 33u + (unsigned)tolower (*p);
	h ^= h >> 15;
	const unsigned char *c = palette[h % (sizeof (palette) / sizeof (palette[0]))];
	for (int i = 0; i < 3; ++i)
		rgb[i] = (float)c[i] / 255.0f;
}

/* ---- Strings ---- */

/* At most size - 1 bytes of s, not ending inside a letter of several bytes. */
static void Copy (char *out, size_t size, const char *s)
{
	if (!size)
		return;
	size_t n = strlen (s);
	if (n >= size)
	{
		n = size - 1;
		while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80)
			--n;
	}
	memcpy (out, s, n);
	out[n] = 0;
}

void CC_SoundKey (const char *sound, char *out, size_t size)
{
	char   tmp[256];
	size_t n = 0;
	for (; sound && sound[n] && n < sizeof (tmp) - 1; ++n)
		tmp[n] = sound[n] == '\\' ? '/' : (char)tolower ((unsigned char)sound[n]);
	tmp[n] = 0;
	const char *s = tmp;
	while (*s == '/')
		++s;
	if (!strncmp (s, "sound/", 6))
		s += 6;
	Copy (out, size, s);
	char *slash = strrchr (out, '/'), *dot = strrchr (out, '.');
	if (dot && (!slash || dot > slash))
		*dot = 0;
}

/* ---- Tables ---- */

void CC_TableClear (cc_table_t *table)
{
	for (int i = 0; i < table->count; ++i)
		free (table->entries[i].text);
	free (table->entries);
	memset (table, 0, sizeof (*table));
}

const cc_entry_t *CC_TableFind (const cc_table_t *table, const char *sound)
{
	char key[CC_SOUND];
	CC_SoundKey (sound, key, sizeof (key));
	for (int i = table->count - 1; i >= 0; --i)
		if (!strcmp (table->entries[i].sound, key))
			return &table->entries[i];
	return NULL;
}

/* The next word on a line: quoted (escapes read) or up to a space. NULL at the end of the line or a comment; ok is 0 for
 * a quote never closed. */
static const char *Token (const char *p, const char *end, char *out, size_t size, int *ok)
{
	*ok = 1;
	while (p < end && (*p == ' ' || *p == '\t'))
		++p;
	if (p >= end || (p + 1 < end && p[0] == '/' && p[1] == '/'))
		return NULL;
	size_t n = 0;
	if (*p == '"')
	{
		++p;
		while (p < end && *p != '"')
		{
			char c = *p++;
			if (c == '\\' && p < end)
			{
				const char e = *p++;
				c = e == 'n' ? '\n' : e == 't' ? '\t' : e;
			}
			if (n + 1 < size)
				out[n++] = c;
		}
		if (p >= end)
			*ok = 0;
		else
			++p;
	}
	else
		while (p < end && *p != ' ' && *p != '\t')
			if (n + 1 < size)
				out[n++] = *p++;
			else
				++p;
	out[n] = 0;
	return p;
}

static void NoteError (char *error, size_t size, int line, const char *why)
{
	if (error && size && !error[0])
		snprintf (error, size, "line %d: %s", line, why);
}

int CC_TableParse (cc_table_t *table, const char *text, size_t size, char *error, size_t error_size)
{
	if (error && error_size)
		error[0] = 0;
	if (size >= 3 && !memcmp (text, "\xEF\xBB\xBF", 3))
		text += 3, size -= 3;
	const char *end = text + size;
	int			taken = 0, line = 0;
	while (text < end)
	{
		const char *eol = text;
		while (eol < end && *eol != '\n')
			++eol;
		const char *stop = eol;
		if (stop > text && stop[-1] == '\r')
			--stop;
		++line;
		char		sound[CC_SOUND * 2], words[CC_TEXT], speaker[CC_NAME * 2], colour[64];
		int			ok;
		const char *p = Token (text, stop, sound, sizeof (sound), &ok);
		text = eol < end ? eol + 1 : end;
		if (!p)
			continue; /* nothing on it */
		if (!ok || !sound[0])
		{
			NoteError (error, error_size, line, "no sound");
			continue;
		}
		p = Token (p, stop, words, sizeof (words), &ok);
		if (!p || !ok)
		{
			NoteError (error, error_size, line, "no words after the sound (use \"\" for none)");
			continue;
		}
		speaker[0] = colour[0] = 0;
		float rgb[3] = {1, 1, 1};
		int	  has_color = 0;
		p = Token (p, stop, speaker, sizeof (speaker), &ok);
		if (p && ok)
			p = Token (p, stop, colour, sizeof (colour), &ok);
		if (colour[0])
		{
			has_color = CC_ParseColor (colour, rgb);
			if (!has_color)
				NoteError (error, error_size, line, "a colour that is not #rrggbb or three numbers");
		}
		if (table->count == table->capacity)
		{
			const int	capacity = table->capacity ? table->capacity * 2 : 32;
			cc_entry_t *grown = (cc_entry_t *)realloc (table->entries, sizeof (cc_entry_t) * (size_t)capacity);
			if (!grown)
				return taken;
			table->entries = grown;
			table->capacity = capacity;
		}
		cc_entry_t *e = &table->entries[table->count];
		memset (e, 0, sizeof (*e));
		CC_SoundKey (sound, e->sound, sizeof (e->sound));
		e->text = (char *)malloc (strlen (words) + 1);
		if (!e->text)
			return taken;
		strcpy (e->text, words);
		Copy (e->speaker, sizeof (e->speaker), speaker);
		e->has_color = has_color;
		memcpy (e->color, rgb, sizeof (rgb));
		table->count++;
		++taken;
	}
	return taken;
}

/* ---- Lines ---- */

/* The end of the letter that begins at text[at]. */
static size_t NextLetter (const char *text, size_t at, size_t total)
{
	++at;
	while (at < total && ((unsigned char)text[at] & 0xc0) == 0x80)
		++at;
	return at;
}

int CC_Wrap (const char *text, float width, float first_indent, cc_measure_fn measure, void *user, int starts[], int lengths[], int max_lines)
{
	const size_t total = strlen (text);
	size_t		 at = 0;
	int			 count = 0;
	while (at <= total && count < max_lines)
	{
		const float room = width - (count == 0 ? first_indent : 0.0f);
		while (at < total && text[at] == ' ')
			++at;
		if (at >= total)
			break;
		size_t fits = at, end = at; /* the line so far ends at fits; end is past the spaces after it */
		while (end < total && text[end] != '\n')
		{
			size_t next = end;
			while (next < total && text[next] != ' ' && text[next] != '\n')
				++next;
			if (measure (text + at, next - at, user) > room)
			{
				if (fits == at)
				{
					/* a word wider than the line: as many letters as fit, and at least one */
					size_t cut = NextLetter (text, at, total);
					while (cut < next)
					{
						const size_t more = NextLetter (text, cut, total);
						if (more > next || measure (text + at, more - at, user) > room)
							break;
						cut = more;
					}
					fits = cut;
					end = cut;
				}
				break;
			}
			fits = next;
			end = next;
			while (end < total && text[end] == ' ')
				++end;
		}
		starts[count] = (int)at;
		lengths[count++] = (int)(fits - at);
		at = end;
		if (at < total && text[at] == '\n')
			++at;
		if (at >= total)
			break;
	}
	return count;
}

/* ---- The captions on show ---- */

float CC_Estimate (const char *text)
{
	size_t letters = 0;
	for (const char *p = text; p && *p; ++p)
		letters += ((unsigned char)*p & 0xc0) != 0x80;
	return fmaxf (2.0f, 0.8f + (float)letters / 15.0f);
}

/* When a caption has done what it shows for: its sound's end and the linger after it, or at once when the sound was cut off. */
static double Finish (const cc_caption_t *c)
{
	return c->stop && c->stop < c->end ? c->stop : c->end;
}
static double Gone (const cc_caption_t *c, float linger)
{
	return Finish (c) + (c->stop && c->stop < c->end ? 0.0 : (double)(linger > 0.0f ? linger : 0.0f));
}

void CC_Add (cc_list_t *list, double now, int entnum, int entchannel, const char *text, const char *speaker, const float *color, float delay, float duration)
{
	if (!text || !text[0])
		return;
	if (!(delay > 0.0f))
		delay = 0.0f;
	if (!(duration > 0.0f))
		duration = CC_Estimate (text);
	cc_caption_t *slot = NULL, *oldest = &list->items[0];
	for (int i = 0; i < CC_SLOTS; ++i)
	{
		cc_caption_t *c = &list->items[i];
		if (c->used && !strcmp (c->text, text) && !strcmp (c->speaker, speaker ? speaker : "") && now + delay <= Finish (c) + 1.0)
		{
			/* the same words, still on show: they go on to the new end */
			c->end = now + delay + duration;
			c->stop = 0;
			c->entnum = entnum;
			c->entchannel = entchannel;
			return;
		}
		if (!c->used)
			slot = slot ? slot : c;
		else if (c->start < oldest->start || !oldest->used)
			oldest = c;
	}
	if (!slot)
		slot = oldest;
	memset (slot, 0, sizeof (*slot));
	slot->used = 1;
	slot->entnum = entnum;
	slot->entchannel = entchannel;
	Copy (slot->text, sizeof (slot->text), text);
	Copy (slot->speaker, sizeof (slot->speaker), speaker ? speaker : "");
	if (color)
		memcpy (slot->color, color, sizeof (slot->color));
	else if (slot->speaker[0])
		CC_SpeakerColor (slot->speaker, slot->color);
	else
		slot->color[0] = slot->color[1] = slot->color[2] = 1.0f;
	slot->start = now + delay;
	slot->end = now + delay + duration;
}

void CC_Stop (cc_list_t *list, double now, int entnum, int entchannel)
{
	if (entchannel == 0)
		return;
	for (int i = 0; i < CC_SLOTS; ++i)
	{
		cc_caption_t *c = &list->items[i];
		if (c->used && !c->stop && c->entnum == entnum && (entchannel == -1 || c->entchannel == entchannel))
			c->stop = now > 0.0 ? now : 1e-9;
	}
}

void CC_Clear (cc_list_t *list)
{
	memset (list, 0, sizeof (*list));
}

float CC_Alpha (const cc_caption_t *c, double now, float fade_in, float linger, float fade_out)
{
	const double age = now - c->start;
	if (age < 0.0)
		return 0.0f;
	float a = 1.0f;
	if (fade_in > 0.0f && age < fade_in)
		a = (float)(age / fade_in);
	const double gone_from = Gone (c, linger);
	if (now > gone_from)
	{
		if (!(fade_out > 0.0f))
			return 0.0f;
		const float out = 1.0f - (float)((now - gone_from) / fade_out);
		if (out < a)
			a = out;
	}
	return a > 0.0f ? a : 0.0f;
}

int CC_Visible (cc_list_t *list, double now, float fade_in, float linger, float fade_out, int max, const cc_caption_t **out)
{
	const cc_caption_t *found[CC_SLOTS];
	int					count = 0;
	for (int i = 0; i < CC_SLOTS; ++i)
	{
		cc_caption_t *c = &list->items[i];
		if (!c->used)
			continue;
		if (now > Gone (c, linger) + (double)(fade_out > 0.0f ? fade_out : 0.0f))
		{
			c->used = 0;
			continue;
		}
		if (CC_Alpha (c, now, fade_in, linger, fade_out) > 0.0f)
			found[count++] = c;
	}
	/* oldest first */
	for (int i = 1; i < count; ++i)
	{
		const cc_caption_t *x = found[i];
		int					j = i;
		for (; j > 0 && found[j - 1]->start > x->start; --j)
			found[j] = found[j - 1];
		found[j] = x;
	}
	const int skip = count > max ? count - max : 0;
	int		  n = 0;
	for (int i = skip; i < count && n < max; ++i)
		out[n++] = found[i];
	return n;
}
