/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Proportional font metrics and text layout for distance-field atlases.
 * Independent of the renderer and of how the atlas image is loaded. */
#ifndef QUIVER_UI_FONT_H
#define QUIVER_UI_FONT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct ui_font_s ui_font_t;

/* Lengths are in ems except where noted. The baseline is y = 0 and y grows
 * upward, so a descender is negative. */
typedef struct
{
	float atlas_width, atlas_height; /* texels */
	float distance_range;			 /* texels spanned by the distance field */
	float line_height, ascender, descender;
} ui_font_metrics_t;

typedef struct
{
	uint32_t codepoint;
	float	 advance;
	/* A glyph with no outline, such as a space, has visible == false. */
	bool	 visible;
	float	 plane_left, plane_bottom, plane_right, plane_top; /* ems, y up */
	float	 atlas_left, atlas_top, atlas_right, atlas_bottom; /* texels from the top-left corner */
} ui_font_glyph_t;

typedef struct
{
	uint32_t first, second;
	float	 advance; /* added to the advance of first when second follows it */
} ui_font_kerning_t;

/* Screen rectangle in pixels and matching normalized texture coordinates. */
typedef struct
{
	float x0, y0, x1, y1;
	float s0, t0, s1, t1;
} ui_font_quad_t;

/* Copies its inputs. Returns NULL for unusable metrics, a duplicate
 * codepoint, a nonfinite value or an allocation failure. */
ui_font_t *
UIFont_Create (const ui_font_metrics_t *metrics, const ui_font_glyph_t *glyphs, size_t glyph_count, const ui_font_kerning_t *kerning, size_t kerning_count);
void					 UIFont_Free (ui_font_t *font);
const ui_font_metrics_t *UIFont_Metrics (const ui_font_t *font);

/* size is the em height in pixels. Text is UTF-8; an invalid sequence or a
 * codepoint the font lacks is shown as '?' when the font has one.
 * The line box runs from the ascender to the descender. */
float UIFont_LineHeight (const ui_font_t *font, float size);
float UIFont_TextWidth (const ui_font_t *font, const char *text, size_t length, float size);

/* Lay out one line whose line box starts at (x, y), y being its top edge.
 * The pen origin and baseline are rounded to whole pixels.
 * clip is {x, y, width, height} or NULL; quads are trimmed to it and those
 * entirely outside are dropped. Returns the number of quads the text needs;
 * at most capacity are written. */
size_t
UIFont_Layout (const ui_font_t *font, const char *text, size_t length, float size, float x, float y, const float *clip, ui_font_quad_t *quads, size_t capacity);

#endif
