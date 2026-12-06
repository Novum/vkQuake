/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui_font.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define UI_FONT_MAX_GLYPHS	65536u
#define UI_FONT_MAX_KERNING 1048576u
#define UI_FONT_ASCII		128u
#define UI_FONT_REPLACEMENT 0xfffdu

struct ui_font_s
{
	ui_font_metrics_t	   metrics;
	ui_font_glyph_t		  *glyphs; /* sorted by codepoint */
	size_t				   glyph_count;
	ui_font_kerning_t	  *kerning; /* sorted by first, then second */
	size_t				   kerning_count;
	const ui_font_glyph_t *ascii[UI_FONT_ASCII];
	const ui_font_glyph_t *fallback;
};

static int glyph_order (const void *a, const void *b)
{
	uint32_t x = ((const ui_font_glyph_t *)a)->codepoint, y = ((const ui_font_glyph_t *)b)->codepoint;
	return x < y ? -1 : x > y;
}
static int kerning_order (const void *a, const void *b)
{
	const ui_font_kerning_t *x = a, *y = b;
	if (x->first != y->first)
		return x->first < y->first ? -1 : 1;
	return x->second < y->second ? -1 : x->second > y->second;
}
static const ui_font_glyph_t *find_glyph (const ui_font_t *font, uint32_t codepoint)
{
	if (codepoint < UI_FONT_ASCII)
		return font->ascii[codepoint];
	ui_font_glyph_t key = {.codepoint = codepoint};
	return bsearch (&key, font->glyphs, font->glyph_count, sizeof (key), glyph_order);
}
static float find_kerning (const ui_font_t *font, uint32_t first, uint32_t second)
{
	if (!font->kerning_count)
		return 0;
	ui_font_kerning_t		 key = {first, second, 0};
	const ui_font_kerning_t *pair = bsearch (&key, font->kerning, font->kerning_count, sizeof (key), kerning_order);
	return pair ? pair->advance : 0;
}

ui_font_t *
UIFont_Create (const ui_font_metrics_t *metrics, const ui_font_glyph_t *glyphs, size_t glyph_count, const ui_font_kerning_t *kerning, size_t kerning_count)
{
	if (!metrics || !glyphs || !glyph_count || glyph_count > UI_FONT_MAX_GLYPHS || kerning_count > UI_FONT_MAX_KERNING || (kerning_count && !kerning))
		return NULL;
	if (!(metrics->atlas_width >= 1) || !(metrics->atlas_height >= 1) || !isfinite (metrics->atlas_width) || !isfinite (metrics->atlas_height) ||
		!(metrics->distance_range > 0) || !isfinite (metrics->distance_range) || !isfinite (metrics->line_height) || !isfinite (metrics->ascender) ||
		!isfinite (metrics->descender) || !(metrics->ascender > metrics->descender))
		return NULL;
	for (size_t i = 0; i < glyph_count; ++i)
	{
		const ui_font_glyph_t *g = &glyphs[i];
		if (g->codepoint > 0x10ffffu || !isfinite (g->advance))
			return NULL;
		if (!g->visible)
			continue;
		if (!isfinite (g->plane_left) || !isfinite (g->plane_bottom) || !isfinite (g->plane_right) || !isfinite (g->plane_top) || !isfinite (g->atlas_left) ||
			!isfinite (g->atlas_top) || !isfinite (g->atlas_right) || !isfinite (g->atlas_bottom) || !(g->plane_right > g->plane_left) ||
			!(g->plane_top > g->plane_bottom) || !(g->atlas_right > g->atlas_left) || !(g->atlas_bottom > g->atlas_top) || g->atlas_left < 0 ||
			g->atlas_top < 0 || g->atlas_right > metrics->atlas_width || g->atlas_bottom > metrics->atlas_height)
			return NULL;
	}
	for (size_t i = 0; i < kerning_count; ++i)
		if (!isfinite (kerning[i].advance))
			return NULL;

	ui_font_t *font = calloc (1, sizeof (*font));
	if (!font)
		return NULL;
	font->metrics = *metrics;
	font->glyphs = malloc (glyph_count * sizeof (*font->glyphs));
	if (kerning_count)
		font->kerning = malloc (kerning_count * sizeof (*font->kerning));
	if (!font->glyphs || (kerning_count && !font->kerning))
	{
		UIFont_Free (font);
		return NULL;
	}
	memcpy (font->glyphs, glyphs, glyph_count * sizeof (*glyphs));
	font->glyph_count = glyph_count;
	qsort (font->glyphs, glyph_count, sizeof (*font->glyphs), glyph_order);
	for (size_t i = 1; i < glyph_count; ++i)
		if (font->glyphs[i].codepoint == font->glyphs[i - 1].codepoint)
		{
			UIFont_Free (font);
			return NULL;
		}
	if (kerning_count)
	{
		memcpy (font->kerning, kerning, kerning_count * sizeof (*kerning));
		font->kerning_count = kerning_count;
		qsort (font->kerning, kerning_count, sizeof (*font->kerning), kerning_order);
	}
	for (size_t i = 0; i < glyph_count && font->glyphs[i].codepoint < UI_FONT_ASCII; ++i)
		font->ascii[font->glyphs[i].codepoint] = &font->glyphs[i];
	font->fallback = find_glyph (font, UI_FONT_REPLACEMENT);
	if (!font->fallback)
		font->fallback = font->ascii['?'];
	return font;
}

void UIFont_Free (ui_font_t *font)
{
	if (!font)
		return;
	free (font->glyphs);
	free (font->kerning);
	free (font);
}

const ui_font_metrics_t *UIFont_Metrics (const ui_font_t *font)
{
	return font ? &font->metrics : NULL;
}

float UIFont_LineHeight (const ui_font_t *font, float size)
{
	return font && size > 0 ? (font->metrics.ascender - font->metrics.descender) * size : 0;
}

/* Strict UTF-8: overlong forms, surrogates and truncated sequences each
 * consume one byte and decode as the replacement character. */
static uint32_t decode (const unsigned char *s, size_t length, size_t *used)
{
	unsigned char a = s[0];
	*used = 1;
	if (a < 0x80)
		return a;
	if (a >= 0xc2 && a <= 0xdf && length >= 2 && (s[1] & 0xc0) == 0x80)
	{
		*used = 2;
		return ((uint32_t)(a & 0x1f) << 6) | (s[1] & 0x3f);
	}
	if (a >= 0xe0 && a <= 0xef && length >= 3 && (s[1] & 0xc0) == 0x80 && (s[2] & 0xc0) == 0x80 && !(a == 0xe0 && s[1] < 0xa0) && !(a == 0xed && s[1] > 0x9f))
	{
		*used = 3;
		return ((uint32_t)(a & 0x0f) << 12) | ((uint32_t)(s[1] & 0x3f) << 6) | (s[2] & 0x3f);
	}
	if (a >= 0xf0 && a <= 0xf4 && length >= 4 && (s[1] & 0xc0) == 0x80 && (s[2] & 0xc0) == 0x80 && (s[3] & 0xc0) == 0x80 && !(a == 0xf0 && s[1] < 0x90) &&
		!(a == 0xf4 && s[1] > 0x8f))
	{
		*used = 4;
		return ((uint32_t)(a & 0x07) << 18) | ((uint32_t)(s[1] & 0x3f) << 12) | ((uint32_t)(s[2] & 0x3f) << 6) | (s[3] & 0x3f);
	}
	return UI_FONT_REPLACEMENT;
}

typedef struct
{
	const ui_font_t		*font;
	const unsigned char *text;
	size_t				 length, position;
	uint32_t			 previous;
	bool				 has_previous;
	float				 pen; /* ems */
} walker_t;

/* Advances to the next glyph. *pen_out receives its origin in ems. */
static const ui_font_glyph_t *next_glyph (walker_t *w, float *pen_out)
{
	while (w->position < w->length)
	{
		size_t	 used;
		uint32_t codepoint = decode (w->text + w->position, w->length - w->position, &used);
		w->position += used;
		const ui_font_glyph_t *glyph = find_glyph (w->font, codepoint);
		if (!glyph)
			glyph = w->font->fallback;
		if (!glyph)
		{
			w->has_previous = false;
			continue;
		}
		if (w->has_previous)
			w->pen += find_kerning (w->font, w->previous, glyph->codepoint);
		*pen_out = w->pen;
		w->pen += glyph->advance;
		w->previous = glyph->codepoint;
		w->has_previous = true;
		return glyph;
	}
	return NULL;
}

float UIFont_TextWidth (const ui_font_t *font, const char *text, size_t length, float size)
{
	if (!font || !text || !length || !(size > 0))
		return 0;
	walker_t w = {.font = font, .text = (const unsigned char *)text, .length = length};
	float	 pen;
	while (next_glyph (&w, &pen))
		;
	return w.pen > 0 ? w.pen * size : 0;
}

size_t
UIFont_Layout (const ui_font_t *font, const char *text, size_t length, float size, float x, float y, const float *clip, ui_font_quad_t *quads, size_t capacity)
{
	if (!font || !text || !length || !(size > 0) || !isfinite (x) || !isfinite (y))
		return 0;
	const ui_font_metrics_t *m = &font->metrics;
	const float				 origin_x = floorf (x + 0.5f), baseline = floorf (y + m->ascender * size + 0.5f);
	float					 clip_x0 = 0, clip_y0 = 0, clip_x1 = 0, clip_y1 = 0;
	if (clip)
	{
		clip_x0 = clip[0];
		clip_y0 = clip[1];
		clip_x1 = clip[0] + clip[2];
		clip_y1 = clip[1] + clip[3];
		if (!(clip_x1 > clip_x0) || !(clip_y1 > clip_y0))
			return 0;
	}
	walker_t			   w = {.font = font, .text = (const unsigned char *)text, .length = length};
	const ui_font_glyph_t *glyph;
	float				   pen;
	size_t				   count = 0;
	while ((glyph = next_glyph (&w, &pen)) != NULL)
	{
		if (!glyph->visible)
			continue;
		ui_font_quad_t q = {
			origin_x + (pen + glyph->plane_left) * size, baseline - glyph->plane_top * size,	origin_x + (pen + glyph->plane_right) * size,
			baseline - glyph->plane_bottom * size,		 glyph->atlas_left / m->atlas_width,	glyph->atlas_top / m->atlas_height,
			glyph->atlas_right / m->atlas_width,		 glyph->atlas_bottom / m->atlas_height,
		};
		if (clip)
		{
			if (q.x1 <= clip_x0 || q.x0 >= clip_x1 || q.y1 <= clip_y0 || q.y0 >= clip_y1)
				continue;
			const float width = q.x1 - q.x0, height = q.y1 - q.y0, ds = q.s1 - q.s0, dt = q.t1 - q.t0;
			if (q.x0 < clip_x0)
			{
				q.s0 += ds * (clip_x0 - q.x0) / width;
				q.x0 = clip_x0;
			}
			if (q.x1 > clip_x1)
			{
				q.s1 -= ds * (q.x1 - clip_x1) / width;
				q.x1 = clip_x1;
			}
			if (q.y0 < clip_y0)
			{
				q.t0 += dt * (clip_y0 - q.y0) / height;
				q.y0 = clip_y0;
			}
			if (q.y1 > clip_y1)
			{
				q.t1 -= dt * (q.y1 - clip_y1) / height;
				q.y1 = clip_y1;
			}
		}
		if (quads && count < capacity)
			quads[count] = q;
		++count;
	}
	return count;
}
