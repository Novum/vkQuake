/* Proportional font metrics, measuring and clipped quad layout. */
#include "ui_font.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int closef (float a, float b) { return fabsf (a - b) < 0.001f; }

/* A 64x32 atlas: 'A' is half an em wide, 'V' three quarters, space a quarter
 * with no outline, '?' the fallback, and U+00E9 a two-byte glyph. */
static const ui_font_metrics_t metrics = {64, 32, 4, 1.25f, 0.75f, -0.25f};
static const ui_font_glyph_t   glyphs[] = {
	  {'V', 0.75f, true, 0.0f, 0.0f, 0.75f, 0.5f, 16, 0, 28, 8},
	  {'A', 0.5f, true, 0.0f, 0.0f, 0.5f, 0.5f, 0, 0, 8, 8},
	  {' ', 0.25f, false, 0, 0, 0, 0, 0, 0, 0, 0},
	  {'?', 0.5f, true, 0.125f, -0.125f, 0.375f, 0.5f, 32, 0, 36, 10},
	  {0xe9, 0.5f, true, 0.0f, 0.0f, 0.5f, 0.75f, 40, 0, 48, 12},
};
static const ui_font_kerning_t kerning[] = {{'V', 'A', -0.125f}, {'A', 'V', -0.125f}};

static void creation (void)
{
	assert (!UIFont_Create (NULL, glyphs, 5, NULL, 0));
	assert (!UIFont_Create (&metrics, NULL, 0, NULL, 0));
	assert (!UIFont_Create (&metrics, glyphs, 5, NULL, 2));
	ui_font_metrics_t bad = metrics;
	bad.distance_range = 0;
	assert (!UIFont_Create (&bad, glyphs, 5, NULL, 0));
	bad = metrics;
	bad.ascender = bad.descender;
	assert (!UIFont_Create (&bad, glyphs, 5, NULL, 0));
	bad = metrics;
	bad.atlas_width = NAN;
	assert (!UIFont_Create (&bad, glyphs, 5, NULL, 0));
	ui_font_glyph_t copy[5];
	memcpy (copy, glyphs, sizeof (copy));
	copy[1].codepoint = 'V'; /* duplicate */
	assert (!UIFont_Create (&metrics, copy, 5, NULL, 0));
	memcpy (copy, glyphs, sizeof (copy));
	copy[0].atlas_right = 65; /* outside the atlas */
	assert (!UIFont_Create (&metrics, copy, 5, NULL, 0));
	memcpy (copy, glyphs, sizeof (copy));
	copy[0].advance = INFINITY;
	assert (!UIFont_Create (&metrics, copy, 5, NULL, 0));
	ui_font_t *font = UIFont_Create (&metrics, glyphs, 5, kerning, 2);
	assert (font && UIFont_Metrics (font)->distance_range == 4);
	assert (closef (UIFont_LineHeight (font, 16), 16) && UIFont_LineHeight (font, 0) == 0 && UIFont_LineHeight (NULL, 16) == 0);
	UIFont_Free (font);
	UIFont_Free (NULL);
}

static void measuring (void)
{
	ui_font_t *font = UIFont_Create (&metrics, glyphs, 5, kerning, 2);
	assert (font);
	assert (UIFont_TextWidth (font, "", 0, 16) == 0 && UIFont_TextWidth (NULL, "A", 1, 16) == 0 && UIFont_TextWidth (font, "A", 1, 0) == 0);
	assert (closef (UIFont_TextWidth (font, "A", 1, 16), 8));
	assert (closef (UIFont_TextWidth (font, "AA", 2, 16), 16));
	assert (closef (UIFont_TextWidth (font, "A A", 3, 16), 20)); /* the space has an advance but no quad */
	assert (closef (UIFont_TextWidth (font, "VA", 2, 16), 18)); /* 12 + 8 - 2 kerning */
	assert (closef (UIFont_TextWidth (font, "AVA", 3, 16), 24));
	assert (closef (UIFont_TextWidth (font, "AVA", 2, 16), 18)); /* length limits the text */
	assert (closef (UIFont_TextWidth (font, "A\xc3\xa9", 3, 16), 16));
	assert (closef (UIFont_TextWidth (font, "AzA", 3, 16), 24)); /* unknown glyph falls back to '?' */
	assert (closef (UIFont_TextWidth (font, "A\xff", 2, 16), 16)); /* invalid byte falls back as well */
	assert (closef (UIFont_TextWidth (font, "A\xc3", 2, 16), 16)); /* truncated sequence */
	assert (closef (UIFont_TextWidth (font, "\xe0\x80\x80", 3, 16), 24)); /* overlong: one fallback per byte */
	assert (closef (UIFont_TextWidth (font, "VA", 2, 32), 36));
	UIFont_Free (font);

	/* Without a fallback glyph, unknown text is skipped and breaks kerning. */
	font = UIFont_Create (&metrics, glyphs, 2, kerning, 2);
	assert (font);
	assert (closef (UIFont_TextWidth (font, "zzz", 3, 16), 0));
	assert (closef (UIFont_TextWidth (font, "VzA", 3, 16), 20));
	UIFont_Free (font);
}

static void layout (void)
{
	ui_font_t *font = UIFont_Create (&metrics, glyphs, 5, kerning, 2);
	assert (font);
	ui_font_quad_t q[8];
	assert (UIFont_Layout (font, "", 0, 16, 0, 0, NULL, q, 8) == 0);
	assert (UIFont_Layout (font, "A", 1, 16, NAN, 0, NULL, q, 8) == 0);
	/* Baseline is at y + ascender * size = 10 + 12 = 22. */
	assert (UIFont_Layout (font, "A", 1, 16, 100, 10, NULL, q, 8) == 1);
	assert (closef (q[0].x0, 100) && closef (q[0].x1, 108) && closef (q[0].y0, 14) && closef (q[0].y1, 22));
	assert (closef (q[0].s0, 0) && closef (q[0].s1, 0.125f) && closef (q[0].t0, 0) && closef (q[0].t1, 0.25f));
	/* The pen origin and the baseline snap to whole pixels. */
	assert (UIFont_Layout (font, "A", 1, 16, 100.4f, 10.3f, NULL, q, 8) == 1);
	assert (closef (q[0].x0, 100) && closef (q[0].y1, 22));
	assert (UIFont_Layout (font, "A", 1, 16, 100.6f, 10.6f, NULL, q, 8) == 1);
	assert (closef (q[0].x0, 101) && closef (q[0].y1, 23));
	/* Spaces advance without a quad; kerning moves the following glyph. */
	assert (UIFont_Layout (font, "A VA", 4, 16, 0, 0, NULL, q, 8) == 3);
	assert (closef (q[1].x0, 12) && closef (q[1].x1, 24) && closef (q[2].x0, 22) && closef (q[2].x1, 30));
	/* A descending glyph extends below the baseline. */
	assert (UIFont_Layout (font, "?", 1, 16, 0, 0, NULL, q, 8) == 1);
	assert (closef (q[0].x0, 2) && closef (q[0].y0, 4) && closef (q[0].y1, 14));
	/* The count is reported even when the buffer is too small or absent. */
	q[1].x0 = -1;
	assert (UIFont_Layout (font, "AAA", 3, 16, 0, 0, NULL, q, 1) == 3 && q[1].x0 == -1);
	assert (UIFont_Layout (font, "AAA", 3, 16, 0, 0, NULL, NULL, 0) == 3);

	/* Clipping trims position and texture coordinates together. */
	const float clip[4] = {4, 6, 8, 4}; /* x 4..12, y 6..10 */
	assert (UIFont_Layout (font, "AAA", 3, 16, 0, 0, clip, q, 8) == 2); /* the third starts at x = 16 */
	assert (closef (q[0].x0, 4) && closef (q[0].x1, 8) && closef (q[0].y0, 6) && closef (q[0].y1, 10));
	assert (closef (q[0].s0, 0.0625f) && closef (q[0].s1, 0.125f) && closef (q[0].t0, 0.0625f) && closef (q[0].t1, 0.1875f));
	assert (closef (q[1].x0, 8) && closef (q[1].x1, 12) && closef (q[1].s0, 0) && closef (q[1].s1, 0.0625f));
	const float empty[4] = {0, 0, 0, 10}, away[4] = {200, 0, 10, 10};
	assert (UIFont_Layout (font, "AAA", 3, 16, 0, 0, empty, q, 8) == 0);
	assert (UIFont_Layout (font, "AAA", 3, 16, 0, 0, away, q, 8) == 0);
	UIFont_Free (font);
}

int main (void)
{
	creation ();
	measuring ();
	layout ();
	puts ("UI font tests passed");
	return 0;
}
