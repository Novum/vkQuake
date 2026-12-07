/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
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

#ifndef _QUAKE_DRAW_H
#define _QUAKE_DRAW_H

#define CHARACTER_SIZE 8

// draw.h -- these are the only functions outside the refresh allowed
// to touch the vid buffer

extern qpic_t *draw_disc; // also used on sbar

// clang-format off
typedef enum
{
	PICFLAG_AUTO         = 0,		    // value used when no flags known
	PICFLAG_WAD          = (1u << 0),   // name matches that of a wad lump
	PICFLAG_WRAP         = (1u << 2),   // make sure npot stuff doesn't break wrapping.
	PICFLAG_MIPMAP       = (1u << 3),   // disable use of scrap...
	PICFLAG_NOLOAD       = (1u << 31)   // To request the cached status only (internal use only, cannot be marshalled from a QuakeC float anyway)
} picflags_t;
// clang-format on

// Use float coords and sizes in Draw_XXX to allow sub-pixel precision
void Draw_Init (void);
void Draw_Character (cb_context_t *cbx, float x, float y, int num);
void Draw_Pic (cb_context_t *cbx, float x, float y, qpic_t *pic, float alpha, qboolean alpha_blend);
void Draw_SubPic (cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha);
void Draw_SubPicLinear (cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha);
void Draw_SubPicLinearBlend (
	cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha);
void	Draw_TransPicTranslate (cb_context_t *cbx, float x, float y, qpic_t *pic, int top, int bottom); // johnfitz -- more parameters
void	Draw_ConsoleBackground (cb_context_t *cbx);														// johnfitz -- removed parameter int lines
void	Draw_TileClear (cb_context_t *cbx, float x, float y, float w, float h);
void	Draw_Fill (cb_context_t *cbx, float x, float y, float w, float h, int c, float alpha); // johnfitz -- added alpha
void	Draw_FillRGBA (cb_context_t *cbx, float x, float y, float w, float h, float r, float g, float b, float alpha);
struct gltexture_s;
void	Draw_EditorClearDepth (cb_context_t *cbx);
/* xyz contains screen coordinates and normalized reverse depth (near = 1). */
void	Draw_EditorPolygonDepth (cb_context_t *cbx, const float (*xyz)[3], int count, int color, float alpha, qboolean depth_write);
void	Draw_EditorPolygonColor (cb_context_t *cbx, const float (*xyz)[3], int count, const float rgba[4], qboolean depth_write);
void	Draw_EditorWorldBegin (cb_context_t *cbx, const float projection[16], const int rect[4]);
void	Draw_EditorWorldPolygon (cb_context_t *cbx, struct gltexture_s *texture, const float (*xyz)[3], const float (*st)[2], int count, const float rgb[3]);
void	Draw_EditorWorldEnd (cb_context_t *cbx);
/* Triangles in CANVAS_DEFAULT's pixels, three corners each, every corner
 * with a colour of its own: as the automap is drawn. A corner's depth is
 * normalized reverse depth (near = 1): DRAW_DEPTH_TEST tests it against the
 * UI depth buffer (cleared by Draw_EditorClearDepth), DRAW_DEPTH_WRITE also
 * writes it, and DRAW_DEPTH_NONE ignores it. Either side of a triangle may
 * face the screen. */
typedef struct
{
	float x, y, depth;
	byte  rgba[4];
} draw_corner_t;
enum
{
	DRAW_DEPTH_NONE,
	DRAW_DEPTH_TEST,
	DRAW_DEPTH_WRITE
};
void Draw_Triangles2D (cb_context_t *cbx, const draw_corner_t *corners, int count, int depth);
/* Proportional distance-field text for tool interfaces. size is the em height
 * in pixels, (x, y) the top-left of a line box Draw_UILineHeight tall, and clip
 * {x, y, width, height} or NULL. Falls back to conchars without a font.
 * Draw_UIText is only valid while the UI pass is being recorded. */
qboolean Draw_UIFontLoaded (void);
float	Draw_UILineHeight (float size);
float	Draw_UITextWidth (const char *text, size_t length, float size);
void	Draw_UIText (cb_context_t *cbx, float x, float y, float size, const char *text, const float *clip, float r, float g, float b, float a);
/* A texture drawn in a rectangle of the interface, as large as fits without
 * changing its proportions and centred, trimmed to clip ({x, y, width,
 * height}, or NULL). */
void	Draw_UITexture (cb_context_t *cbx, struct gltexture_s *texture, float x, float y, float w, float h, const float *clip);
void	Draw_SetOpacity (float opacity);
void	Draw_FadeScreen (cb_context_t *cbx);
void	Draw_String (cb_context_t *cbx, float x, float y, const char *str);
void	Draw_String_Scaled (cb_context_t *cbx, float x, float y, const char *str, float scale);
void	Draw_String_3D (cb_context_t *cbx, vec3_t coords, float size, const char *str);
qpic_t *Draw_PicFromWad2 (const char *name, unsigned int texflags, int picflags);
qpic_t *Draw_PicFromWad (const char *name);
qpic_t *Draw_CachePic (const char *path);
qpic_t *Draw_GetCachedPic (const char *path);
qpic_t *Draw_TryCachePic (const char *path, unsigned int texflags, int picflags);
void	Draw_NewGame (void);

void GL_Viewport (cb_context_t *cbx, float x, float y, float width, float height, float min_depth, float max_depth);
void GL_SetCanvas (cb_context_t *cbx, canvastype newcanvas); // johnfitz
void GL_SetCanvasColor (float r, float g, float b, float a); // modulates Draw_Character/Draw_String output

#endif /* _QUAKE_DRAW_H */
