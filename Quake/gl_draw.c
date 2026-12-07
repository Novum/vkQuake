/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers
Copyright (C) 2016 Axel Gneiting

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

// draw.c -- 2d drawing

#include "quakedef.h"
#include "json.h"
#include "ui_font.h"

extern cvar_t scr_style;

cvar_t scr_conalpha = {"scr_conalpha", "0.5", CVAR_ARCHIVE}; // johnfitz
// 0 = nearest, 1 = linear, 2 = xBR Level 2. World texture filtering remains independent.
cvar_t scr_guifilter = {"scr_guifilter", "0", CVAR_ARCHIVE};

qpic_t *draw_disc;
qpic_t *draw_backtile;

gltexture_t *char_texture;		// johnfitz
qpic_t		*pic_ovr, *pic_ins; // johnfitz -- new cursor handling
qpic_t		*pic_nul;			// johnfitz -- for missing gfx, don't crash

// johnfitz -- new pics
static const byte pic_ovr_data[8][8] = {
	{255, 255, 255, 255, 255, 255, 255, 255}, {255, 15, 15, 15, 15, 15, 15, 255}, {255, 15, 15, 15, 15, 15, 15, 2}, {255, 15, 15, 15, 15, 15, 15, 2},
	{255, 15, 15, 15, 15, 15, 15, 2},		  {255, 15, 15, 15, 15, 15, 15, 2},	  {255, 15, 15, 15, 15, 15, 15, 2}, {255, 255, 2, 2, 2, 2, 2, 2},
};

static const byte pic_ins_data[9][8] = {
	{15, 15, 255, 255, 255, 255, 255, 255}, {15, 15, 2, 255, 255, 255, 255, 255}, {15, 15, 2, 255, 255, 255, 255, 255},
	{15, 15, 2, 255, 255, 255, 255, 255},	{15, 15, 2, 255, 255, 255, 255, 255}, {15, 15, 2, 255, 255, 255, 255, 255},
	{15, 15, 2, 255, 255, 255, 255, 255},	{15, 15, 2, 255, 255, 255, 255, 255}, {255, 2, 2, 255, 255, 255, 255, 255},
};

static const byte pic_nul_data[8][8] = {
	{252, 252, 252, 252, 0, 0, 0, 0}, {252, 252, 252, 252, 0, 0, 0, 0}, {252, 252, 252, 252, 0, 0, 0, 0}, {252, 252, 252, 252, 0, 0, 0, 0},
	{0, 0, 0, 0, 252, 252, 252, 252}, {0, 0, 0, 0, 252, 252, 252, 252}, {0, 0, 0, 0, 252, 252, 252, 252}, {0, 0, 0, 0, 252, 252, 252, 252},
};

#if 0 // vso - unused
static const byte pic_stipple_data[8][8] = {
	{255, 0, 0, 0, 255, 0, 0, 0}, {0, 0, 255, 0, 0, 0, 255, 0}, {255, 0, 0, 0, 255, 0, 0, 0}, {0, 0, 255, 0, 0, 0, 255, 0},
	{255, 0, 0, 0, 255, 0, 0, 0}, {0, 0, 255, 0, 0, 0, 255, 0}, {255, 0, 0, 0, 255, 0, 0, 0}, {0, 0, 255, 0, 0, 0, 255, 0},
};

static const byte pic_crosshair_data[8][8] = {
	{255, 255, 255, 255, 255, 255, 255, 255},
	{255, 255, 255, 8, 9, 255, 255, 255},
	{255, 255, 255, 6, 8, 2, 255, 255},
	{255, 6, 8, 8, 6, 8, 8, 255},
	{255, 255, 2, 8, 8, 2, 2, 2},
	{255, 255, 255, 7, 8, 2, 255, 255},
	{255, 255, 255, 255, 2, 2, 255, 255},
	{255, 255, 255, 255, 255, 255, 255, 255},
};
#endif
// johnfitz

typedef struct
{
	gltexture_t *gltexture;
	float		 sl, tl, sh, th;
} glpic_t;

//==============================================================================
//
//  PIC CACHING
//
//==============================================================================
typedef struct cachepic_s
{
	// dynamically-allocated chained cachepic_t
	struct cachepic_s *next;
	char			   name[MAX_QPATH];
	int				   picflags;
	qpic_t			   pic;
	byte			   padding[32];
} cachepic_t;

// For appended glpic paylaod, padding MUST by placed just AFTER pic and being of enough size to hold glpic_t.
// (Technically the total padding size is (pic.data[4] + padding[32]) but we discard pic.data size in this check)
COMPILE_TIME_ASSERT ("cachepic padding placement", offsetof (cachepic_t, padding) == offsetof (cachepic_t, pic) + sizeof (((struct cachepic_s *)0)->pic));
COMPILE_TIME_ASSERT ("cachepic padding size", sizeof (((struct cachepic_s *)0)->padding) >= sizeof (glpic_t));

// draw_qcvm_mutex also protects q_cachepics  / scrap updates
extern SDL_Mutex  *draw_qcvm_mutex;
static cachepic_t *q_cachepics;

// last entry of the chained q_cachepics, new entries are appended to it
static cachepic_t *q_cachepics_last_entry;

// Fast lookup pic name => cachepic_t* for q_cachepics.
static hash_map_t *q_cachepics_map;

//  scrap allocation
//  Allocate all the little status bar obejcts into a single texture
//  to crutch up stupid hardware / drivers

#define MAX_SCRAPS	 2
#define BLOCK_WIDTH	 256
#define BLOCK_HEIGHT 256

int			 scrap_allocated[MAX_SCRAPS][BLOCK_WIDTH];
byte		 scrap_texels[MAX_SCRAPS][BLOCK_WIDTH * BLOCK_HEIGHT]; // johnfitz -- removed *4 after BLOCK_HEIGHT
qboolean	 scrap_dirty;
gltexture_t *scrap_textures[MAX_SCRAPS]; // johnfitz

/*
================
Scrap_AllocBlock

returns an index into scrap_texnums[] and the position inside it
================
*/
static int Scrap_AllocBlock (int w, int h, int *x, int *y)
{
	int i, j;
	int best, best2;
	int texnum;

	for (texnum = 0; texnum < MAX_SCRAPS; texnum++)
	{
		best = BLOCK_HEIGHT;

		for (i = 0; i < BLOCK_WIDTH - w; i++)
		{
			best2 = 0;

			for (j = 0; j < w; j++)
			{
				if (scrap_allocated[texnum][i + j] >= best)
					break;
				if (scrap_allocated[texnum][i + j] > best2)
					best2 = scrap_allocated[texnum][i + j];
			}
			if (j == w)
			{ // this is a valid spot
				*x = i;
				*y = best = best2;
			}
		}

		if (best + h > BLOCK_HEIGHT)
			continue;

		for (i = 0; i < w; i++)
			scrap_allocated[texnum][*x + i] = best + h;

		return texnum;
	}

	Sys_Error ("Scrap_AllocBlock: full");
	return 0;
}

/*
================
Scrap_Upload -- johnfitz -- now uses TexMgr
================
*/
static void Scrap_Upload (void)
{
	char name[8];
	int	 i;

	for (i = 0; i < MAX_SCRAPS; i++)
	{
		q_snprintf (name, sizeof (name), "scrap%i", i);
		scrap_textures[i] = TexMgr_LoadImage (
			NULL, name, BLOCK_WIDTH, BLOCK_HEIGHT, SRC_INDEXED, scrap_texels[i], "", (src_offset_t)scrap_texels[i],
			TEXPREF_ALPHA | TEXPREF_OVERWRITE | TEXPREF_NOPICMIP);
	}

	scrap_dirty = false;
}

/*
================
Draw_PicFromWad
================
*/
qpic_t *Draw_PicFromWad2 (const char *name, unsigned int texflags, int picflags)
{
	int			 i;
	qpic_t		*p;
	cachepic_t	*pic;
	glpic_t		 gl;
	src_offset_t offset; // johnfitz
	lumpinfo_t	*info;

	// Fast lookup:
	p = Draw_GetCachedPic (name);

	if (p)
		return p;

	// not cached, searched for it:
	p = (qpic_t *)W_GetLumpName (name, &info);

	if (!p)
	{
		Con_Warning ("W_GetLumpName: %s not found\n", name);
		return pic_nul; // johnfitz
	}
	if (info->type != TYP_QPIC)
	{
		// can be another format that QPIC (.lmp), ex. png, tga, jpg, pcx , this is not an error at that point
		Con_DPrintf ("Draw_PicFromWad: lump \"%s\" is not a qpic\n", name);
		return pic_nul; // johnfitz
	}

	// We have TYP_QPIC, check its basic characteristics:
	if (info->size < (int)(sizeof (int) * 2) || sizeof (int) * 2 + p->width * p->height > (size_t)info->size)
	{
		Con_Warning ("Draw_PicFromWad: pic \"%s\" truncated\n", name);
		return pic_nul; // johnfitz
	}

	if (p->width < 0 || p->height < 0)
	{
		Con_Warning ("Draw_PicFromWad: bad size (%dx%d) for pic \"%s\"\n", p->width, p->height, name);
		return pic_nul; // johnfitz
	}

	// load little ones into the scrap
	if (p->width < 64 && p->height < 64)
	{
		int	  x = 0, y = 0;
		int	  j, k;
		int	  texnum;
		byte *data = p->data;

		texnum = Scrap_AllocBlock (p->width, p->height, &x, &y);
		scrap_dirty = true;
		k = 0;
		for (i = 0; i < p->height; i++)
		{
			for (j = 0; j < p->width; j++, k++)
				scrap_texels[texnum][(y + i) * BLOCK_WIDTH + x + j] = data[k];
		}
		gl.gltexture = scrap_textures[texnum]; // johnfitz -- changed to an array
		// johnfitz -- no longer go from 0.01 to 0.99
		gl.sl = x / (float)BLOCK_WIDTH;
		gl.sh = (x + p->width) / (float)BLOCK_WIDTH;
		gl.tl = y / (float)BLOCK_WIDTH;
		gl.th = (y + p->height) / (float)BLOCK_WIDTH;
	}
	else
	{
		char texturename[64];														// johnfitz
		q_snprintf (texturename, sizeof (texturename), "%s:%s", WADFILENAME, name); // johnfitz

		offset = (src_offset_t)p - (src_offset_t)wad_base + sizeof (int) * 2; // johnfitz

		gl.gltexture = TexMgr_LoadImage (NULL, texturename, p->width, p->height, SRC_INDEXED, p->data, WADFILENAME, offset, texflags); // johnfitz -- TexMgr
		gl.sl = 0;
		gl.sh = 1;
		gl.tl = 0;
		gl.th = 1;
	}

	// Create a new pic:
	pic = Mem_Alloc (sizeof (*pic));
	pic->picflags = picflags;

	q_strlcpy (pic->name, name, countof (pic->name));
	pic->pic = *p;

	memcpy ((void *)&(pic->pic.data), &gl, sizeof (glpic_t));

	// Add to cache:
	assert (pic->next == NULL);

	if (!q_cachepics)
	{
		q_cachepics = pic;
		q_cachepics_last_entry = pic;
	}
	else
	{
		q_cachepics_last_entry->next = pic;
		q_cachepics_last_entry = pic;
	}

	// we must degrade pic->name to a (const char*) because this is what the hashmap expects (8 bytes pointer)
	const char *pic_name_as_pointer = &pic->name[0];
	HashMap_Insert (q_cachepics_map, &pic_name_as_pointer, &pic);

	return &pic->pic;
}

qpic_t *Draw_PicFromWad (const char *name)
{
	return Draw_PicFromWad2 (name, TEXPREF_ALPHA | TEXPREF_PAD | TEXPREF_NOPICMIP, PICFLAG_AUTO);
}
#if 0 // vso - unused 
static qpic_t *Draw_GetCachedPic (const char *path)
{
	cachepic_t *pic;
	int			i;

	for (pic = menu_cachepics, i = 0; i < menu_numcachepics; pic++, i++)
	{
		if (!strcmp (path, pic->name))
			return &pic->pic;
	}
	return NULL;
}
#endif
/*
================
Draw_GetCachedPic : get a pic from cache if already present, or return NULL if not.
================
*/
qpic_t *Draw_GetCachedPic (const char *path)
{
	// Fast lookup:
	cachepic_t **pic_ptr = HashMap_Lookup (cachepic_t *, q_cachepics_map, &path);

	// found
	if (pic_ptr)
	{
		return &((*pic_ptr)->pic);
	}

	return NULL;
}

/*
================
Draw_CachePic
================
*/
qpic_t *Draw_TryCachePic (const char *path, unsigned int texflags, int picflags)
{
	qpic_t	   *p;
	cachepic_t *pic;
	glpic_t		gl;

	// Fast lookup:
	p = Draw_GetCachedPic (path);

	if (p)
		return p;

	//
	// load the pic from disk
	//
	unsigned int   pic_width = 0;
	unsigned int   pic_height = 0;
	void		  *pic_data = NULL;
	//
	enum srcformat pic_fmt = SRC_INDEXED;

	// Image_LoadImage works without file extensions.
	char npath[MAX_QPATH];
	COM_StripExtension (path, npath, sizeof (npath));

	pic_data = Image_LoadImage (npath, (int *)&pic_width, (int *)&pic_height, &pic_fmt, 0);

	if (!pic_data)
	{
		return NULL;
	}

	// Create a new pic:
	pic = Mem_Alloc (sizeof (*pic));
	pic->picflags = picflags;

	q_strlcpy (pic->name, path, countof (pic->name));

	// layout code expects the original .lmp size even when a high-res replacement supplies the texture
	pic->pic.width = pic_width;
	pic->pic.height = pic_height;
	Image_GetLMPSize (npath, &pic->pic.width, &pic->pic.height);

	// pass the extensionless name as the source so TexMgr_ReloadImage can find the image
	// again through Image_LoadImage (needed to recolor gfx/menuplyr.lmp in the setup menu)
	gl.gltexture = TexMgr_LoadImage (NULL, path, pic_width, pic_height, pic_fmt, pic_data, npath, 0, texflags | TEXPREF_NOPICMIP); // johnfitz -- TexMgr

	// those are always normalized coordinates
	gl.sl = 0;
	gl.sh = 1;
	gl.tl = 0;
	gl.th = 1;

	memcpy ((void *)&(pic->pic.data), &gl, sizeof (glpic_t));

	// Add to cache:
	assert (pic->next == NULL);

	if (!q_cachepics)
	{
		q_cachepics = pic;
		q_cachepics_last_entry = pic;
	}
	else
	{
		q_cachepics_last_entry->next = pic;
		q_cachepics_last_entry = pic;
	}

	// we must degrade pic->name to a (const char*) because this is what the hashmap expects (8 bytes pointer)
	const char *pic_name_as_pointer = &pic->name[0];
	HashMap_Insert (q_cachepics_map, &pic_name_as_pointer, &pic);

	Mem_Free (pic_data);

	return &pic->pic;
}

qpic_t *Draw_CachePic (const char *path)
{
	qpic_t *pic = Draw_TryCachePic (path, TEXPREF_ALPHA | TEXPREF_PAD | TEXPREF_NOPICMIP, PICFLAG_AUTO);
	if (!pic)
		Sys_Error ("Draw_CachePic: failed to load %s", path);
	return pic;
}

/*
================
Draw_MakePic -- johnfitz -- generate pics from internal data
================
*/
static qpic_t *Draw_MakePic (const char *name, int width, int height, const byte *data)
{
	int		flags = TEXPREF_NEAREST | TEXPREF_ALPHA | TEXPREF_PERSIST | TEXPREF_NOPICMIP | TEXPREF_PAD;
	qpic_t *pic;
	glpic_t gl;

	pic = (qpic_t *)Mem_Alloc (sizeof (qpic_t) - 4 + sizeof (glpic_t));
	pic->width = width;
	pic->height = height;

	gl.gltexture = TexMgr_LoadImage (NULL, name, width, height, SRC_INDEXED, (byte *)data, "", (src_offset_t)data, flags);
	gl.sl = 0;
	gl.sh = 1;
	gl.tl = 0;
	gl.th = 1;

	memcpy ((void *)&(pic->data), &gl, sizeof (glpic_t));

	return pic;
}

//==============================================================================
//
//  INIT
//
//==============================================================================

/*
===============
UI font

A proportional font for tool interfaces, stored as a multi-channel signed
distance field atlas (UI_FONT_PATH.png) with the JSON metrics that
msdf-atlas-gen writes (UI_FONT_PATH.json). Both come through the game search
path, so a mod directory can replace them. Without them text falls back to
conchars.
===============
*/
#define UI_FONT_PATH		"fonts/quiver_ui"
#define UI_FONT_MAX_QUADS	512
#define UI_FONT_CONCHARS_EM 13.0f /* em size at which the fallback uses unscaled 8-pixel glyphs */

static ui_font_t   *ui_font;
static gltexture_t *ui_font_texture;

static qboolean Draw_UIFontBounds (const jsonentry_t *glyph, const char *name, float out[4])
{
	const jsonentry_t *bounds = JSON_Find (glyph, name, JSON_OBJECT);
	const double	  *left = JSON_FindNumber (bounds, "left"), *bottom = JSON_FindNumber (bounds, "bottom");
	const double	  *right = JSON_FindNumber (bounds, "right"), *top = JSON_FindNumber (bounds, "top");
	if (!left || !bottom || !right || !top)
		return false;
	out[0] = (float)*left;
	out[1] = (float)*bottom;
	out[2] = (float)*right;
	out[3] = (float)*top;
	return true;
}

static ui_font_t *Draw_ParseUIFont (const json_t *json, int image_width, int image_height)
{
	const jsonentry_t *atlas = JSON_Find (json->root, "atlas", JSON_OBJECT), *metrics = JSON_Find (json->root, "metrics", JSON_OBJECT);
	const jsonentry_t *glyphs = JSON_Find (json->root, "glyphs", JSON_ARRAY), *kerning = JSON_Find (json->root, "kerning", JSON_ARRAY);
	const double	  *range = JSON_FindNumber (atlas, "distanceRange"), *width = JSON_FindNumber (atlas, "width"), *height = JSON_FindNumber (atlas, "height");
	const double	  *em = JSON_FindNumber (metrics, "emSize"), *line = JSON_FindNumber (metrics, "lineHeight");
	const double	  *ascender = JSON_FindNumber (metrics, "ascender"), *descender = JSON_FindNumber (metrics, "descender");
	const char		  *origin = JSON_FindString (atlas, "yOrigin");
	if (!range || !width || !height || !em || !line || !ascender || !descender || !glyphs || !(*em > 0))
		return NULL;
	if ((int)*width != image_width || (int)*height != image_height)
	{
		Con_Warning ("%s.json describes a %dx%d atlas but the image is %dx%d\n", UI_FONT_PATH, (int)*width, (int)*height, image_width, image_height);
		return NULL;
	}
	/* msdf-atlas-gen's yOrigin applies to the whole file. "bottom", its
	 * default, measures atlas rows from the bottom and glyph planes upward
	 * from the baseline. "top" flips both, which also makes the ascender
	 * negative. The font module wants planes upward and atlas rows downward. */
	const qboolean	  bottom_origin = !origin || strcmp (origin, "top");
	const float		  up = bottom_origin ? 1.0f : -1.0f;
	/* Metrics are relative to emSize; normalize so that one em is 1. */
	const float		  scale = (float)(1.0 / *em);
	ui_font_metrics_t font_metrics = {
		(float)*width, (float)*height, (float)*range, (float)*line * scale, (float)*ascender * scale * up, (float)*descender * scale * up};

	size_t glyph_count = 0, kerning_count = 0;
	for (const jsonentry_t *g = glyphs->firstchild; g; g = g->next)
		++glyph_count;
	if (kerning)
		for (const jsonentry_t *k = kerning->firstchild; k; k = k->next)
			++kerning_count;
	if (!glyph_count)
		return NULL;
	ui_font_glyph_t	  *font_glyphs = Mem_Alloc (glyph_count * sizeof (*font_glyphs));
	ui_font_kerning_t *font_kerning = kerning_count ? Mem_Alloc (kerning_count * sizeof (*font_kerning)) : NULL;
	size_t			   used_glyphs = 0, used_kerning = 0;
	for (const jsonentry_t *g = glyphs->firstchild; g; g = g->next)
	{
		const double *unicode = JSON_FindNumber (g, "unicode"), *advance = JSON_FindNumber (g, "advance");
		if (!unicode || !advance || *unicode < 0 || *unicode > 0x10ffff)
			continue;
		ui_font_glyph_t *out = &font_glyphs[used_glyphs++];
		float			 plane[4], texels[4];
		memset (out, 0, sizeof (*out));
		out->codepoint = (uint32_t)*unicode;
		out->advance = (float)*advance * scale;
		if (!Draw_UIFontBounds (g, "planeBounds", plane) || !Draw_UIFontBounds (g, "atlasBounds", texels))
			continue; /* no outline, e.g. a space */
		out->visible = true;
		out->plane_left = plane[0] * scale;
		out->plane_bottom = plane[1] * scale * up;
		out->plane_right = plane[2] * scale;
		out->plane_top = plane[3] * scale * up;
		out->atlas_left = texels[0];
		out->atlas_right = texels[2];
		out->atlas_top = bottom_origin ? (float)*height - texels[3] : texels[3];
		out->atlas_bottom = bottom_origin ? (float)*height - texels[1] : texels[1];
	}
	if (kerning)
		for (const jsonentry_t *k = kerning->firstchild; k; k = k->next)
		{
			const double *first = JSON_FindNumber (k, "unicode1"), *second = JSON_FindNumber (k, "unicode2"), *advance = JSON_FindNumber (k, "advance");
			if (!first || !second || !advance || *first < 0 || *first > 0x10ffff || *second < 0 || *second > 0x10ffff)
				continue;
			ui_font_kerning_t *out = &font_kerning[used_kerning++];
			out->first = (uint32_t)*first;
			out->second = (uint32_t)*second;
			out->advance = (float)*advance * scale;
		}
	ui_font_t *font = used_glyphs ? UIFont_Create (&font_metrics, font_glyphs, used_glyphs, font_kerning, used_kerning) : NULL;
	Mem_Free (font_glyphs);
	Mem_Free (font_kerning);
	return font;
}

/* Main thread only. Draw_NewGame calls this again after the texture manager
 * has released the previous game's textures. */
static void Draw_LoadUIFont (void)
{
	UIFont_Free (ui_font);
	ui_font = NULL;
	ui_font_texture = NULL;

	char *text = (char *)COM_LoadFile (UI_FONT_PATH ".json", NULL);
	if (!text)
		return;
	json_t *json = JSON_Parse (text);
	Mem_Free (text);
	if (!json)
	{
		Con_Warning ("%s.json is not valid JSON\n", UI_FONT_PATH);
		return;
	}
	int			   width = 0, height = 0;
	enum srcformat format = SRC_RGBA;
	byte		  *data = Image_LoadImage (UI_FONT_PATH, &width, &height, &format, 0);
	if (!data || format != SRC_RGBA)
		Con_Warning ("%s has metrics but no RGBA atlas image\n", UI_FONT_PATH);
	else if (!(ui_font = Draw_ParseUIFont (json, width, height)))
		Con_Warning ("%s.json is not a usable msdf-atlas-gen font description\n", UI_FONT_PATH);
	else
		/* Linear filtering and no mipmaps: the shader reconstructs the edge
		 * from interpolated distances. The channels must reach it unmodified. */
		ui_font_texture = TexMgr_LoadImage (NULL, UI_FONT_PATH, width, height, SRC_RGBA, data, UI_FONT_PATH, 0, TEXPREF_LINEAR | TEXPREF_NOPICMIP);
	if (ui_font && !ui_font_texture)
	{
		UIFont_Free (ui_font);
		ui_font = NULL;
	}
	Mem_Free (data);
	JSON_Free (json);
}

/*
===============
Draw_LoadPics -- johnfitz
===============
*/
static void Draw_LoadPics (void)
{
	byte		*data;
	src_offset_t offset;
	lumpinfo_t	*info;

	data = (byte *)W_GetLumpName ("conchars", &info);
	if (!data)
		Sys_Error ("Draw_LoadPics: couldn't load conchars");
	offset = (src_offset_t)data - (src_offset_t)wad_base;
	char_texture = TexMgr_LoadImage (
		NULL, WADFILENAME ":conchars", 128, 128, SRC_INDEXED, data, WADFILENAME, offset, TEXPREF_ALPHA | TEXPREF_NEAREST | TEXPREF_NOPICMIP | TEXPREF_CONCHARS);

	draw_disc = Draw_PicFromWad ("disc");
	draw_backtile = Draw_PicFromWad ("backtile");

	Draw_LoadUIFont ();
}

/*
===============
Draw_NewGame -- johnfitz
===============
*/
void Draw_NewGame (void)
{
	SDL_LockMutex (draw_qcvm_mutex);

	// empty scrap and reallocate gltextures
	memset (scrap_allocated, 0, sizeof (scrap_allocated));
	memset (scrap_texels, 255, sizeof (scrap_texels));

	Scrap_Upload (); // creates 2 empty gltextures

	// empty pic cache :
	cachepic_t *cached_pic = q_cachepics;
	cachepic_t *next_cached_pic;

	while (cached_pic)
	{
		next_cached_pic = cached_pic->next;
		Mem_Free (cached_pic);
		cached_pic = next_cached_pic;
	}
	q_cachepics = NULL;
	q_cachepics_last_entry = NULL;

	HashMap_Clear (q_cachepics_map);

	// reload wad pics
	W_LoadWadFile (); // johnfitz -- filename is now hard-coded for honesty
	Draw_LoadPics ();
	SCR_LoadPics ();
	Sbar_LoadPics ();

	SDL_UnlockMutex (draw_qcvm_mutex);
}

/*
===============
Draw_Init -- johnfitz -- rewritten
===============
*/
void Draw_Init (void)
{
	q_cachepics_map = HashMap_Create (const char *, cachepic_t *, &HashStr, &HashStrCmp);

	Cvar_RegisterVariable (&scr_conalpha);
	Cvar_RegisterVariable (&scr_guifilter);

	// clear scrap and allocate gltextures
	memset (scrap_allocated, 0, sizeof (scrap_allocated));
	memset (scrap_texels, 255, sizeof (scrap_texels));

	Scrap_Upload (); // creates 2 empty textures

	// create internal pics
	pic_ins = Draw_MakePic ("ins", 8, 9, &pic_ins_data[0][0]);
	pic_ovr = Draw_MakePic ("ovr", 8, 8, &pic_ovr_data[0][0]);
	pic_nul = Draw_MakePic ("nul", 8, 8, &pic_nul_data[0][0]);

	// load game pics
	Draw_LoadPics ();
}

//==============================================================================
//
//  2D DRAWING
//
//==============================================================================

static float canvas_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
static float draw_opacity = 1.0f;

// Scoped by the menu draw: fade pictures and text without replacing their colors.
void Draw_SetOpacity (float opacity)
{
	draw_opacity = CLAMP (0.0f, opacity, 1.0f);
}

/*
================
GL_SetCanvasColor
================
*/
void GL_SetCanvasColor (float r, float g, float b, float a)
{
	canvas_color[0] = r;
	canvas_color[1] = g;
	canvas_color[2] = b;
	canvas_color[3] = a;
}

/*
================
Draw_FillCharacterQuad
================
*/
static void Draw_FillCharacterQuadScaled (float x, float y, float scale, char num, draw_pic_vertex_t *output, int rotation)
{
	const int	glyph = (unsigned char)num;
	const int	row = glyph >> 4;
	const int	col = glyph & 15;
	const float st_size = 1.0f / 16.0f;
	// Fixes sampling into previous/next character because of float rounding
	const float texel_offset = 0.001f;
	const float frow = row * st_size;
	const float fcol = col * st_size;

	draw_pic_vertex_t corner_verts[4];
	memset (&corner_verts, 255, sizeof (corner_verts));

	const float size = CHARACTER_SIZE * scale;
	float		texcoords[4][2] = {
		  {x, y},
		  {x + size, y},
		  {x + size, y + size},
		  {x, y + size},
	  };

	for (int i = 0; i < 4; ++i)
	{
		for (int j = 0; j < 4; ++j)
			corner_verts[i].color[j] = (byte)(canvas_color[j] * (j == 3 ? draw_opacity : 1.0f) * 255.0f);
		corner_verts[i].texture_region[0] = fcol;
		corner_verts[i].texture_region[1] = frow;
		corner_verts[i].texture_region[2] = fcol + st_size;
		corner_verts[i].texture_region[3] = frow + st_size;
	}

	corner_verts[0].position[0] = texcoords[(rotation + 0) % 4][0];
	corner_verts[0].position[1] = texcoords[(rotation + 0) % 4][1];
	corner_verts[0].position[2] = 0.0f;
	corner_verts[0].texcoord[0] = fcol + texel_offset;
	corner_verts[0].texcoord[1] = frow + texel_offset;

	corner_verts[1].position[0] = texcoords[(rotation + 1) % 4][0];
	corner_verts[1].position[1] = texcoords[(rotation + 1) % 4][1];
	corner_verts[1].position[2] = 0.0f;
	corner_verts[1].texcoord[0] = fcol + st_size - texel_offset;
	corner_verts[1].texcoord[1] = frow + texel_offset;

	corner_verts[2].position[0] = texcoords[(rotation + 2) % 4][0];
	corner_verts[2].position[1] = texcoords[(rotation + 2) % 4][1];
	corner_verts[2].position[2] = 0.0f;
	corner_verts[2].texcoord[0] = fcol + st_size - texel_offset;
	corner_verts[2].texcoord[1] = frow + st_size - texel_offset;

	corner_verts[3].position[0] = texcoords[(rotation + 3) % 4][0];
	corner_verts[3].position[1] = texcoords[(rotation + 3) % 4][1];
	corner_verts[3].position[2] = 0.0f;
	corner_verts[3].texcoord[0] = fcol + texel_offset;
	corner_verts[3].texcoord[1] = frow + st_size - texel_offset;

	output[0] = corner_verts[0];
	output[1] = corner_verts[1];
	output[2] = corner_verts[2];
	output[3] = corner_verts[2];
	output[4] = corner_verts[3];
	output[5] = corner_verts[0];
}

static void Draw_FillCharacterQuad (float x, float y, char num, draw_pic_vertex_t *output, int rotation)
{
	Draw_FillCharacterQuadScaled (x, y, 1.0f, num, output, rotation);
}

typedef enum
{
	DRAW_FILTER_NEAREST,
	DRAW_FILTER_LINEAR,
	DRAW_FILTER_XBR
} draw_filter_t;

static draw_filter_t Draw_GetPicFilter (void)
{
	switch ((int)scr_guifilter.value)
	{
	case 1:
		return DRAW_FILTER_LINEAR;
	case 2:
		return DRAW_FILTER_XBR;
	default:
		return DRAW_FILTER_NEAREST;
	}
}

static draw_filter_t Draw_GetTextFilter (void)
{
	return (int)scr_guifilter.value == 2 ? DRAW_FILTER_XBR : DRAW_FILTER_NEAREST;
}

static void Draw_BindPicState (cb_context_t *cbx, gltexture_t *texture, qboolean alpha_blend, draw_filter_t filter)
{
	if (filter == DRAW_FILTER_XBR)
		R_BindGraphicsPipeline (cbx, alpha_blend ? PIPELINE_MENU_XBR_BLEND : PIPELINE_MENU_XBR);
	else
		R_BindGraphicsPipeline (cbx, alpha_blend ? PIPELINE_GUI_BLEND : PIPELINE_GUI);

	VkDescriptorSet descriptor_sets[2] = {texture->descriptor_set, vulkan_globals.gui_sampler_descriptor_sets[filter == DRAW_FILTER_LINEAR ? 1 : 0]};
	vkCmdBindDescriptorSets (
		cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.gui_pipeline_layout.handle, 0, countof (descriptor_sets), descriptor_sets, 0, NULL);
}

/*
================
Draw_Character
================
*/
void Draw_Character (cb_context_t *cbx, float x, float y, int num)
{
	if (y <= -CHARACTER_SIZE)
		return; // totally off screen

	const int rotation = (num / 256) % 4;
	num &= 255;

	if (num == 32)
		return; // don't waste verts on spaces

	VkBuffer		   buffer;
	VkDeviceSize	   buffer_offset;
	draw_pic_vertex_t *vertices = (draw_pic_vertex_t *)R_VertexAllocate (6 * sizeof (*vertices), &buffer, &buffer_offset);
	Draw_FillCharacterQuad (x, y, (char)num, vertices, rotation);

	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	Draw_BindPicState (cbx, char_texture, canvas_color[3] * draw_opacity < 1.0f, Draw_GetTextFilter ());
	vulkan_globals.vk_cmd_draw (cbx->cb, 6, 1, 0, 0);
}

/*
================
Draw_String
================
*/
void Draw_String (cb_context_t *cbx, float x, float y, const char *str)
{
	int			num_verts = 0;
	int			i;
	const char *tmp;

	if (y <= -CHARACTER_SIZE)
		return; // totally off screen

	for (tmp = str; *tmp != 0; ++tmp)
		if (*tmp != 32)
			num_verts += 6;

	VkBuffer		   buffer;
	VkDeviceSize	   buffer_offset;
	draw_pic_vertex_t *vertices = (draw_pic_vertex_t *)R_VertexAllocate (num_verts * sizeof (*vertices), &buffer, &buffer_offset);

	for (i = 0; *str != 0; ++str)
	{
		if (*str != 32)
		{
			Draw_FillCharacterQuad (x, y, *str, vertices + i * 6, 0);
			i++;
		}
		x += CHARACTER_SIZE;
	}

	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	Draw_BindPicState (cbx, char_texture, canvas_color[3] * draw_opacity < 1.0f, Draw_GetTextFilter ());
	vulkan_globals.vk_cmd_draw (cbx->cb, num_verts, 1, 0, 0);
}

/*
================
Draw_String_Scaled
================
*/
void Draw_String_Scaled (cb_context_t *cbx, float x, float y, const char *str, float scale)
{
	int			num_verts = 0;
	int			i;
	const char *tmp;
	const float size = CHARACTER_SIZE * scale;

	if (y <= -size)
		return;

	for (tmp = str; *tmp != 0; ++tmp)
		if (*tmp != 32)
			num_verts += 6;

	VkBuffer		   buffer;
	VkDeviceSize	   buffer_offset;
	draw_pic_vertex_t *vertices = (draw_pic_vertex_t *)R_VertexAllocate (num_verts * sizeof (*vertices), &buffer, &buffer_offset);

	for (i = 0; *str != 0; ++str)
	{
		if (*str != 32)
		{
			Draw_FillCharacterQuadScaled (x, y, scale, *str, vertices + i * 6, 0);
			i++;
		}
		x += size;
	}

	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	Draw_BindPicState (cbx, char_texture, canvas_color[3] * draw_opacity < 1.0f, Draw_GetTextFilter ());
	vulkan_globals.vk_cmd_draw (cbx->cb, num_verts, 1, 0, 0);
}

/*
=============
Draw_Pic -- johnfitz -- modified
=============
 */
void Draw_Pic (cb_context_t *cbx, float x, float y, qpic_t *pic, float alpha, qboolean alpha_blend)
{
	glpic_t gl;
	int		i;

	alpha *= draw_opacity;
	if (alpha < 1.0f)
		alpha_blend = true;

	if (scrap_dirty)
		Scrap_Upload ();
	memcpy (&gl, pic->data, sizeof (glpic_t));

	VkBuffer		   buffer;
	VkDeviceSize	   buffer_offset;
	draw_pic_vertex_t *vertices = (draw_pic_vertex_t *)R_VertexAllocate (6 * sizeof (*vertices), &buffer, &buffer_offset);

	draw_pic_vertex_t corner_verts[4];
	memset (&corner_verts, 255, sizeof (corner_verts));

	corner_verts[0].position[0] = x;
	corner_verts[0].position[1] = y;
	corner_verts[0].position[2] = 0.0f;
	corner_verts[0].texcoord[0] = gl.sl;
	corner_verts[0].texcoord[1] = gl.tl;

	corner_verts[1].position[0] = x + pic->width;
	corner_verts[1].position[1] = y;
	corner_verts[1].position[2] = 0.0f;
	corner_verts[1].texcoord[0] = gl.sh;
	corner_verts[1].texcoord[1] = gl.tl;

	corner_verts[2].position[0] = x + pic->width;
	corner_verts[2].position[1] = y + pic->height;
	corner_verts[2].position[2] = 0.0f;
	corner_verts[2].texcoord[0] = gl.sh;
	corner_verts[2].texcoord[1] = gl.th;

	corner_verts[3].position[0] = x;
	corner_verts[3].position[1] = y + pic->height;
	corner_verts[3].position[2] = 0.0f;
	corner_verts[3].texcoord[0] = gl.sl;
	corner_verts[3].texcoord[1] = gl.th;

	for (i = 0; i < 4; ++i)
	{
		corner_verts[i].color[3] = alpha * 255.0f;
		corner_verts[i].texture_region[0] = gl.sl;
		corner_verts[i].texture_region[1] = gl.tl;
		corner_verts[i].texture_region[2] = gl.sh;
		corner_verts[i].texture_region[3] = gl.th;
	}

	vertices[0] = corner_verts[0];
	vertices[1] = corner_verts[1];
	vertices[2] = corner_verts[2];
	vertices[3] = corner_verts[2];
	vertices[4] = corner_verts[3];
	vertices[5] = corner_verts[0];

	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	Draw_BindPicState (cbx, gl.gltexture, alpha_blend, Draw_GetPicFilter ());
	vkCmdDraw (cbx->cb, 6, 1, 0, 0);
}

static void Draw_SubPicInternal (
	cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha, qboolean force_linear,
	qboolean force_blend)
{
	glpic_t	 gl;
	qboolean alpha_blend = force_blend || alpha * draw_opacity < 1.0f;
	int		 i;

	alpha *= draw_opacity;
	if (alpha <= 0.0f)
		return;

	s2 += s1;
	t2 += t1;

	if (scrap_dirty)
		Scrap_Upload ();
	memcpy (&gl, pic->data, sizeof (glpic_t));
	if (!gl.gltexture)
		return;

	vec4_t rgba = {255.0f, 255.0f, 255.0f, 255.0f};
	if (rgb)
	{
		for (i = 0; i < 3; i++)
			rgba[i] *= rgb[i];
	}
	rgba[3] *= alpha;

	VkBuffer		   buffer;
	VkDeviceSize	   buffer_offset;
	draw_pic_vertex_t *vertices = (draw_pic_vertex_t *)R_VertexAllocate (6 * sizeof (*vertices), &buffer, &buffer_offset);

	draw_pic_vertex_t corner_verts[4];
	memset (&corner_verts, 255, sizeof (corner_verts));

	corner_verts[0].position[0] = x;
	corner_verts[0].position[1] = y;
	corner_verts[0].position[2] = 0.0f;
	corner_verts[0].texcoord[0] = gl.sl * (1 - s1) + s1 * gl.sh;
	corner_verts[0].texcoord[1] = gl.tl * (1 - t1) + t1 * gl.th;

	corner_verts[1].position[0] = x + w;
	corner_verts[1].position[1] = y;
	corner_verts[1].position[2] = 0.0f;
	corner_verts[1].texcoord[0] = gl.sl * (1 - s2) + s2 * gl.sh;
	corner_verts[1].texcoord[1] = gl.tl * (1 - t1) + t1 * gl.th;

	corner_verts[2].position[0] = x + w;
	corner_verts[2].position[1] = y + h;
	corner_verts[2].position[2] = 0.0f;
	corner_verts[2].texcoord[0] = gl.sl * (1 - s2) + s2 * gl.sh;
	corner_verts[2].texcoord[1] = gl.tl * (1 - t2) + t2 * gl.th;

	corner_verts[3].position[0] = x;
	corner_verts[3].position[1] = y + h;
	corner_verts[3].position[2] = 0.0f;
	corner_verts[3].texcoord[0] = gl.sl * (1 - s1) + s1 * gl.sh;
	corner_verts[3].texcoord[1] = gl.tl * (1 - t2) + t2 * gl.th;

	for (i = 0; i < 4; ++i)
	{
		corner_verts[i].color[0] = rgba[0];
		corner_verts[i].color[1] = rgba[1];
		corner_verts[i].color[2] = rgba[2];
		corner_verts[i].color[3] = rgba[3];
		corner_verts[i].texture_region[0] = corner_verts[0].texcoord[0];
		corner_verts[i].texture_region[1] = corner_verts[0].texcoord[1];
		corner_verts[i].texture_region[2] = corner_verts[2].texcoord[0];
		corner_verts[i].texture_region[3] = corner_verts[2].texcoord[1];
	}

	vertices[0] = corner_verts[0];
	vertices[1] = corner_verts[1];
	vertices[2] = corner_verts[2];
	vertices[3] = corner_verts[2];
	vertices[4] = corner_verts[3];
	vertices[5] = corner_verts[0];

	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	Draw_BindPicState (cbx, gl.gltexture, alpha_blend, force_linear ? DRAW_FILTER_LINEAR : Draw_GetPicFilter ());
	vkCmdDraw (cbx->cb, 6, 1, 0, 0);
}

void Draw_SubPic (cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha)
{
	Draw_SubPicInternal (cbx, x, y, w, h, pic, s1, t1, s2, t2, rgb, alpha, false, false);
}

void Draw_SubPicLinear (cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha)
{
	Draw_SubPicInternal (cbx, x, y, w, h, pic, s1, t1, s2, t2, rgb, alpha, true, false);
}

void Draw_SubPicLinearBlend (
	cb_context_t *cbx, float x, float y, float w, float h, qpic_t *pic, float s1, float t1, float s2, float t2, float *rgb, float alpha)
{
	Draw_SubPicInternal (cbx, x, y, w, h, pic, s1, t1, s2, t2, rgb, alpha, true, true);
}

void Draw_UITexture (cb_context_t *cbx, gltexture_t *texture, float x, float y, float w, float h, const float *clip)
{
	if (!texture || !(w > 0) || !(h > 0) || !texture->width || !texture->height) return;
	/* As large as fits the rectangle without changing the texture's
	 * proportions, in the middle of it. */
	const float fit = q_min (w / (float)texture->width, h / (float)texture->height);
	const float fitted_w = (float)texture->width * fit, fitted_h = (float)texture->height * fit;
	x += (w - fitted_w) * 0.5f; y += (h - fitted_h) * 0.5f; w = fitted_w; h = fitted_h;
	/* The part of that inside clip, and the same part of the texture. */
	float left = x, top = y, right = x + w, bottom = y + h;
	if (clip)
	{
		left = q_max (left, clip[0]); top = q_max (top, clip[1]);
		right = q_min (right, clip[0] + clip[2]); bottom = q_min (bottom, clip[1] + clip[3]);
	}
	if (!(right > left) || !(bottom > top)) return;
	struct { int width, height; glpic_t gl; } picture = {(int)texture->width, (int)texture->height, {texture, 0, 0, 1, 1}};
	Draw_SubPicInternal (cbx, left, top, right - left, bottom - top, (qpic_t *)&picture, (left - x) / w, (top - y) / h, (right - left) / w, (bottom - top) / h,
		NULL, 1, true, false);
}

/*
=============
Draw_TransPicTranslate -- johnfitz -- rewritten to use texmgr to do translation

Only used for the player color selection menu
=============
*/
void Draw_TransPicTranslate (cb_context_t *cbx, float x, float y, qpic_t *pic, int top, int bottom)
{
	static int oldtop = -2;
	static int oldbottom = -2;

	if (top != oldtop || bottom != oldbottom)
	{
		glpic_t p;
		memcpy (&p, pic->data, sizeof (glpic_t));
		gltexture_t *glt = p.gltexture;
		oldtop = top;
		oldbottom = bottom;
		TexMgr_ReloadImage (glt, top, bottom);
	}
	Draw_Pic (cbx, x, y, pic, 1.0f, false);
}

/*
================
Draw_ConsoleBackground -- johnfitz -- rewritten
================
*/
void Draw_ConsoleBackground (cb_context_t *cbx)
{
	qpic_t *pic;
	float	alpha;

	pic = Draw_CachePic ("gfx/conback.lmp");
	pic->width = vid.conwidth;
	pic->height = vid.conheight;

	alpha = (con_forcedup) ? 1.0 : scr_conalpha.value;

	GL_SetCanvas (cbx, CANVAS_CONSOLE); // in case this is called from weird places

	if (alpha > 0.0)
	{
		Draw_Pic (cbx, 0, 0, pic, alpha, alpha < 1.0f);
	}
}

/*
=============
Draw_TileClear

This repeats a 64*64 tile graphic to fill the screen around a sized down
refresh window.
=============
*/
void Draw_TileClear (cb_context_t *cbx, float x, float y, float w, float h)
{
	glpic_t gl;
	memcpy (&gl, draw_backtile->data, sizeof (glpic_t));

	VkBuffer	   buffer;
	VkDeviceSize   buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (6 * sizeof (basicvertex_t), &buffer, &buffer_offset);

	basicvertex_t corner_verts[4];
	memset (&corner_verts, 255, sizeof (corner_verts));

	corner_verts[0].position[0] = x;
	corner_verts[0].position[1] = y;
	corner_verts[0].position[2] = 0.0f;
	corner_verts[0].texcoord[0] = x / 64.0;
	corner_verts[0].texcoord[1] = y / 64.0;

	corner_verts[1].position[0] = x + w;
	corner_verts[1].position[1] = y;
	corner_verts[1].position[2] = 0.0f;
	corner_verts[1].texcoord[0] = (x + w) / 64.0;
	corner_verts[1].texcoord[1] = y / 64.0;

	corner_verts[2].position[0] = x + w;
	corner_verts[2].position[1] = y + h;
	corner_verts[2].position[2] = 0.0f;
	corner_verts[2].texcoord[0] = (x + w) / 64.0;
	corner_verts[2].texcoord[1] = (y + h) / 64.0;

	corner_verts[3].position[0] = x;
	corner_verts[3].position[1] = y + h;
	corner_verts[3].position[2] = 0.0f;
	corner_verts[3].texcoord[0] = x / 64.0;
	corner_verts[3].texcoord[1] = (y + h) / 64.0;

	vertices[0] = corner_verts[0];
	vertices[1] = corner_verts[1];
	vertices[2] = corner_verts[2];
	vertices[3] = corner_verts[2];
	vertices[4] = corner_verts[3];
	vertices[5] = corner_verts[0];

	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
	vkCmdBindDescriptorSets (
		cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.basic_pipeline_layout.handle, 0, 1, &gl.gltexture->descriptor_set, 0, NULL);
	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	vkCmdDraw (cbx->cb, 6, 1, 0, 0);
}

/*
=============
Draw_Fill

Fills a box of pixels with a single color
=============
*/
static void Draw_FillColor (cb_context_t *cbx, float x, float y, float w, float h, byte r, byte g, byte b, float alpha)
{
	int	  i;

	VkBuffer	   buffer;
	VkDeviceSize   buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (6 * sizeof (basicvertex_t), &buffer, &buffer_offset);

	basicvertex_t corner_verts[4];
	memset (&corner_verts, 0, sizeof (corner_verts));

	corner_verts[0].position[0] = x;
	corner_verts[0].position[1] = y;

	corner_verts[1].position[0] = x + w;
	corner_verts[1].position[1] = y;

	corner_verts[2].position[0] = x + w;
	corner_verts[2].position[1] = y + h;

	corner_verts[3].position[0] = x;
	corner_verts[3].position[1] = y + h;

	for (i = 0; i < 4; ++i)
	{
		corner_verts[i].color[0] = r;
		corner_verts[i].color[1] = g;
		corner_verts[i].color[2] = b;
		corner_verts[i].color[3] = alpha * draw_opacity * 255;
	}

	vertices[0] = corner_verts[0];
	vertices[1] = corner_verts[1];
	vertices[2] = corner_verts[2];
	vertices[3] = corner_verts[2];
	vertices[4] = corner_verts[3];
	vertices[5] = corner_verts[0];

	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_NOTEX_BLEND);
	vkCmdDraw (cbx->cb, 6, 1, 0, 0);
}

void Draw_FillRGBA (cb_context_t *cbx, float x, float y, float w, float h, float r, float g, float b, float alpha)
{
	Draw_FillColor (cbx, x, y, w, h, (byte)(CLAMP (0.0f, r, 1.0f) * 255),
		(byte)(CLAMP (0.0f, g, 1.0f) * 255), (byte)(CLAMP (0.0f, b, 1.0f) * 255), CLAMP (0.0f, alpha, 1.0f));
}

void Draw_Fill (cb_context_t *cbx, float x, float y, float w, float h, int c, float alpha)
{
	const byte *pal = (const byte *)d_8to24table + c * 4;
	Draw_FillColor (cbx, x, y, w, h, pal[0], pal[1], pal[2], alpha);
}

void Draw_EditorClearDepth (cb_context_t *cbx)
{
	const VkClearAttachment attachment = {
		.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
		.clearValue.depthStencil = {0.0f, 0},
	};
	const VkClearRect rect = {{{0, 0}, {glwidth, glheight}}, 0, 1};
	vkCmdClearAttachments (cbx->cb, 1, &attachment, 1, &rect);
}

static void Draw_EditorPolygonBytes (cb_context_t *cbx, const float (*xyz)[3], int count, const byte rgb[3], float alpha, qboolean depth_write)
{
	const int num_vertices = (count - 2) * 3;
	float area = 0;
	for (int i = 0; i < count; ++i)
		area += xyz[i][0] * xyz[(i + 1) % count][1] - xyz[(i + 1) % count][0] * xyz[i][1];
	VkBuffer buffer;
	VkDeviceSize offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (num_vertices * sizeof (*vertices), &buffer, &offset);
	for (int i = 0; i < count - 2; ++i)
	{
		const int indices[3] = {0, area >= 0 ? i + 1 : i + 2, area >= 0 ? i + 2 : i + 1};
		for (int j = 0; j < 3; ++j)
		{
			basicvertex_t *v = &vertices[i * 3 + j];
			memset (v, 0, sizeof (*v));
			v->position[0] = xyz[indices[j]][0];
			v->position[1] = xyz[indices[j]][1];
			/* CANVAS_DEFAULT maps z to -z/99999; preserve normalized depth. */
			v->position[2] = -99999.0f * CLAMP (0.0f, xyz[indices[j]][2], 1.0f);
			v->color[0] = rgb[0]; v->color[1] = rgb[1]; v->color[2] = rgb[2];
			v->color[3] = CLAMP (0, alpha * draw_opacity, 1) * 255;
		}
	}
	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &offset);
	R_BindGraphicsPipeline (cbx, depth_write ? PIPELINE_EDITOR_DEPTH : PIPELINE_EDITOR_DEPTH_READ);
	vkCmdDraw (cbx->cb, num_vertices, 1, 0, 0);
}
void Draw_EditorPolygonDepth (cb_context_t *cbx, const float (*xyz)[3], int count, int color, float alpha, qboolean depth_write)
{
	if (count < 3 || count > 128 || color < 0 || color > 255) return;
	Draw_EditorPolygonBytes (cbx, xyz, count, (const byte *)d_8to24table + color * 4, alpha, depth_write);
}
/* The same with a colour of its own rather than one from the palette, which
 * has no green to speak of. rgba components are 0 to 1. */
void Draw_EditorPolygonColor (cb_context_t *cbx, const float (*xyz)[3], int count, const float rgba[4], qboolean depth_write)
{
	if (count < 3 || count > 128) return;
	const byte rgb[3] = {(byte)(CLAMP (0, rgba[0], 1) * 255), (byte)(CLAMP (0, rgba[1], 1) * 255), (byte)(CLAMP (0, rgba[2], 1) * 255)};
	Draw_EditorPolygonBytes (cbx, xyz, count, rgb, rgba[3], depth_write);
}

void Draw_Triangles2D (cb_context_t *cbx, const draw_corner_t *corners, int count, int depth)
{
	/* In pieces, so that a large map does not ask for one large block. */
	const int piece = 3 * 4096;
	const graphics_pipeline_t pipeline =
		depth == DRAW_DEPTH_WRITE ? PIPELINE_EDITOR_DEPTH : depth == DRAW_DEPTH_TEST ? PIPELINE_EDITOR_DEPTH_READ : PIPELINE_BASIC_NOTEX_BLEND;
	count -= count % 3;
	for (int start = 0; start < count; start += piece)
	{
		const int	   n = q_min (piece, count - start);
		VkBuffer	   buffer;
		VkDeviceSize   offset;
		basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (n * sizeof (*vertices), &buffer, &offset);
		for (int i = 0; i < n; i += 3)
		{
			const draw_corner_t *c = &corners[start + i];
			/* Back faces are culled: turn every triangle to face the screen
			 * (clockwise with y down). */
			const float area = (c[1].x - c[0].x) * (c[2].y - c[0].y) - (c[2].x - c[0].x) * (c[1].y - c[0].y);
			const int	order[3] = {0, area >= 0 ? 1 : 2, area >= 0 ? 2 : 1};
			for (int j = 0; j < 3; ++j)
			{
				const draw_corner_t *from = &c[order[j]];
				basicvertex_t		*v = &vertices[i + j];
				memset (v, 0, sizeof (*v));
				v->position[0] = from->x;
				v->position[1] = from->y;
				/* CANVAS_DEFAULT maps z to -z/99999, as Draw_EditorPolygonBytes has it. */
				v->position[2] = depth == DRAW_DEPTH_NONE ? 0.0f : -99999.0f * CLAMP (0.0f, from->depth, 1.0f);
				v->color[0] = from->rgba[0];
				v->color[1] = from->rgba[1];
				v->color[2] = from->rgba[2];
				v->color[3] = (byte)(from->rgba[3] * CLAMP (0.0f, draw_opacity, 1.0f));
			}
		}
		vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &offset);
		R_BindGraphicsPipeline (cbx, pipeline);
		vkCmdDraw (cbx->cb, n, 1, 0, 0);
	}
}

/*
================
Draw_EditorWorldBegin / Draw_EditorWorldPolygon / Draw_EditorWorldEnd

The editor's world faces with their materials. Unlike the flat polygons
above, these are given in world coordinates and projected by the GPU, which
is what makes a texture keep its shape on a face seen at an angle. projection
is one of EditorModelPreview's, whose depth agrees with the flat polygons';
rect is the scene's left, top, right and bottom in the window. st is in
repeats of the texture, and rgb shades it.
================
*/
void Draw_EditorWorldBegin (cb_context_t *cbx, const float projection[16], const int rect[4])
{
	const VkRect2D scissor = {{rect[0], rect[1]}, {rect[2] - rect[0], rect[3] - rect[1]}};
	const float	   no_fog[4] = {0, 0, 0, 0};
	R_BindGraphicsPipeline (cbx, PIPELINE_EDITOR_TEXTURED);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), projection);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 16 * sizeof (float), 4 * sizeof (float), no_fog);
	vkCmdSetScissor (cbx->cb, 0, 1, &scissor);
}
void Draw_EditorWorldPolygon (cb_context_t *cbx, gltexture_t *texture, const float (*xyz)[3], const float (*st)[2], int count, const float rgb[3])
{
	if (!texture || count < 3 || count > 128) return;
	const int	   num_vertices = (count - 2) * 3;
	VkBuffer	   buffer;
	VkDeviceSize   offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (num_vertices * sizeof (*vertices), &buffer, &offset);
	for (int i = 0; i < count - 2; ++i)
	{
		const int indices[3] = {0, i + 1, i + 2};
		for (int j = 0; j < 3; ++j)
		{
			basicvertex_t *v = &vertices[i * 3 + j];
			for (int k = 0; k < 3; ++k)
			{
				v->position[k] = xyz[indices[j]][k];
				v->color[k] = (byte)(CLAMP (0.0f, rgb[k], 1.0f) * 255);
			}
			v->texcoord[0] = st[indices[j]][0];
			v->texcoord[1] = st[indices[j]][1];
			v->color[3] = 255;
		}
	}
	R_BindGraphicsPipeline (cbx, PIPELINE_EDITOR_TEXTURED);
	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &offset);
	vkCmdBindDescriptorSets (cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.basic_pipeline_layout.handle, 0, 1, &texture->descriptor_set, 0, NULL);
	vkCmdDraw (cbx->cb, num_vertices, 1, 0, 0);
}
void Draw_EditorWorldEnd (cb_context_t *cbx)
{
	const VkRect2D full = {{0, 0}, {glwidth, glheight}};
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);
	cbx->current_canvas = CANVAS_NONE;
	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	vkCmdSetScissor (cbx->cb, 0, 1, &full);
}

/*
================
Draw_UIFontLoaded / Draw_UILineHeight / Draw_UITextWidth / Draw_UIText

size is the em height in pixels; the line box is Draw_UILineHeight tall and
(x, y) is its top-left corner. clip is {x, y, width, height} or NULL.
================
*/
qboolean Draw_UIFontLoaded (void)
{
	return ui_font != NULL;
}

static float Draw_UIFallbackScale (float size)
{
	return q_max (1.0f, floorf (size / UI_FONT_CONCHARS_EM + 0.5f));
}

float Draw_UILineHeight (float size)
{
	if (ui_font)
		return UIFont_LineHeight (ui_font, size);
	return CHARACTER_SIZE * Draw_UIFallbackScale (size);
}

float Draw_UITextWidth (const char *text, size_t length, float size)
{
	if (!text || !length)
		return 0;
	if (ui_font)
		return UIFont_TextWidth (ui_font, text, length, size);
	size_t glyphs = 0;
	for (size_t i = 0; i < length; ++i)
		if (((unsigned char)text[i] & 0xc0) != 0x80)
			++glyphs;
	return (float)glyphs * CHARACTER_SIZE * Draw_UIFallbackScale (size);
}

void Draw_UIText (cb_context_t *cbx, float x, float y, float size, const char *text, const float *clip, float r, float g, float b, float a)
{
	if (!text || !*text || !(size > 0))
		return;
	const size_t length = strlen (text);
	if (!ui_font)
	{
		/* Fixed-width conchars; a glyph is drawn only when it fits the clip. */
		const float scale = Draw_UIFallbackScale (size), cell = CHARACTER_SIZE * scale;
		GL_SetCanvasColor (r, g, b, a);
		for (const unsigned char *p = (const unsigned char *)text; *p; x += cell)
		{
			char glyph[2] = {(char)*p++, 0};
			if ((unsigned char)glyph[0] >= 0x80)
			{
				while ((*p & 0xc0) == 0x80)
					++p;
				glyph[0] = '?';
			}
			if (glyph[0] != ' ' && (!clip || (x >= clip[0] && x + cell <= clip[0] + clip[2] && y >= clip[1] && y + cell <= clip[1] + clip[3])))
				Draw_String_Scaled (cbx, x, y, glyph, scale);
		}
		GL_SetCanvasColor (1, 1, 1, 1);
		return;
	}

	ui_font_quad_t quads[UI_FONT_MAX_QUADS];
	size_t		   count = UIFont_Layout (ui_font, text, length, size, x, y, clip, quads, UI_FONT_MAX_QUADS);
	if (!count)
		return;
	count = q_min (count, (size_t)UI_FONT_MAX_QUADS);

	const byte color[4] = {
		(byte)(CLAMP (0.0f, r, 1.0f) * 255.0f), (byte)(CLAMP (0.0f, g, 1.0f) * 255.0f), (byte)(CLAMP (0.0f, b, 1.0f) * 255.0f),
		(byte)(CLAMP (0.0f, a, 1.0f) * draw_opacity * 255.0f)};
	VkBuffer	   buffer;
	VkDeviceSize   buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (count * 6 * sizeof (*vertices), &buffer, &buffer_offset);
	for (size_t i = 0; i < count; ++i)
	{
		const ui_font_quad_t *q = &quads[i];
		const float corners[4][4] = {{q->x0, q->y0, q->s0, q->t0}, {q->x1, q->y0, q->s1, q->t0}, {q->x1, q->y1, q->s1, q->t1}, {q->x0, q->y1, q->s0, q->t1}};
		static const int order[6] = {0, 1, 2, 2, 3, 0};
		for (int j = 0; j < 6; ++j)
		{
			basicvertex_t *v = &vertices[i * 6 + j];
			v->position[0] = corners[order[j]][0];
			v->position[1] = corners[order[j]][1];
			v->position[2] = 0.0f;
			v->texcoord[0] = corners[order[j]][2];
			v->texcoord[1] = corners[order[j]][3];
			memcpy (v->color, color, sizeof (color));
		}
	}

	/* The basic layout keeps fog in the four floats after the matrix, zero
	 * while 2D is drawn. The distance-field shader reads its range there. */
	const float range[4] = {UIFont_Metrics (ui_font)->distance_range, 0.0f, 0.0f, 0.0f}, no_fog[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_MSDF_BLEND);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 16 * sizeof (float), 4 * sizeof (float), range);
	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	vulkan_globals.vk_cmd_bind_descriptor_sets (
		cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.basic_pipeline_layout.handle, 0, 1, &ui_font_texture->descriptor_set, 0, NULL);
	vulkan_globals.vk_cmd_draw (cbx->cb, (uint32_t)(count * 6), 1, 0, 0);
	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 16 * sizeof (float), 4 * sizeof (float), no_fog);
}

/*
================
Draw_FadeScreen
================
*/
void Draw_FadeScreen (cb_context_t *cbx)
{
	int i;

	GL_SetCanvas (cbx, CANVAS_DEFAULT);

	VkBuffer	   buffer;
	VkDeviceSize   buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (6 * sizeof (basicvertex_t), &buffer, &buffer_offset);

	basicvertex_t corner_verts[4];
	memset (&corner_verts, 0, sizeof (corner_verts));

	corner_verts[0].position[0] = 0.0f;
	corner_verts[0].position[1] = 0.0f;

	corner_verts[1].position[0] = glwidth;
	corner_verts[1].position[1] = 0.0f;

	corner_verts[2].position[0] = glwidth;
	corner_verts[2].position[1] = glheight;

	corner_verts[3].position[0] = 0.0f;
	corner_verts[3].position[1] = glheight;

	for (i = 0; i < 4; ++i)
		corner_verts[i].color[3] = 128 * draw_opacity;

	vertices[0] = corner_verts[0];
	vertices[1] = corner_verts[1];
	vertices[2] = corner_verts[2];
	vertices[3] = corner_verts[2];
	vertices[4] = corner_verts[3];
	vertices[5] = corner_verts[0];

	vkCmdBindVertexBuffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_NOTEX_BLEND);
	vkCmdDraw (cbx->cb, 6, 1, 0, 0);
}

/*
================
GL_OrthoMatrix
================
*/
static void GL_OrthoMatrix (cb_context_t *cbx, float left, float right, float bottom, float top, float n, float f)
{
	float tx = -(right + left) / (right - left);
	float ty = (top + bottom) / (top - bottom);
	float tz = -(f + n) / (f - n);

	float matrix[16];
	memset (&matrix, 0, sizeof (matrix));

	// First column
	matrix[0 * 4 + 0] = 2.0f / (right - left);

	// Second column
	matrix[1 * 4 + 1] = -2.0f / (top - bottom);

	// Third column
	matrix[2 * 4 + 2] = -2.0f / (f - n);

	// Fourth column
	matrix[3 * 4 + 0] = tx;
	matrix[3 * 4 + 1] = ty;
	matrix[3 * 4 + 2] = tz;
	matrix[3 * 4 + 3] = 1.0f;

	R_PushConstants (cbx, VK_SHADER_STAGE_ALL_GRAPHICS, 0, 16 * sizeof (float), matrix);
}

/*
================
GL_Viewport
================
*/
void GL_Viewport (cb_context_t *cbx, float x, float y, float width, float height, float min_depth, float max_depth)
{
	VkViewport viewport;
	viewport.x = x;
	viewport.y = vid.height - (y + height);
	viewport.width = width;
	viewport.height = height;
	viewport.minDepth = min_depth;
	viewport.maxDepth = max_depth;

	vkCmdSetViewport (cbx->cb, 0, 1, &viewport);
}

/*
================
GL_SetCanvas -- johnfitz -- support various canvas types
================
*/
void GL_SetCanvas (cb_context_t *cbx, canvastype newcanvas)
{
	if (newcanvas == cbx->current_canvas)
		return;

	extern vrect_t scr_vrect;
	float		   s, u, v;
	int			   lines;

	cbx->current_canvas = newcanvas;

	switch (newcanvas)
	{
	case CANVAS_NONE:
		break;
	case CANVAS_DEFAULT:
		GL_OrthoMatrix (cbx, 0, glwidth, glheight, 0, -99999, 99999);
		GL_Viewport (cbx, 0, 0, glwidth, glheight, 0.0f, 1.0f);
		break;
	case CANVAS_CONSOLE:
		lines = vid.conheight - (scr_con_current * vid.conheight / glheight);
		GL_OrthoMatrix (cbx, 0, vid.conwidth, vid.conheight + lines, lines, -99999, 99999);
		GL_Viewport (cbx, 0, 0, glwidth, glheight, 0.0f, 1.0f);
		break;
	case CANVAS_MENU:
		s = q_min ((float)glwidth / 320.0, (float)glheight / 200.0);
		s = CLAMP (1.0, M_GetScale (), s);
		u = (glwidth - (320.0f * s)) / (2.0f * s);
		v = (glheight - (200.0f * s)) / (2.0f * s);
		GL_OrthoMatrix (cbx, -u, 320.0f + u, 200.0f + v, -v, -99999, 99999);
		GL_Viewport (cbx, 0, 0, glwidth, glheight, 0.0f, 1.0f);
		break;
	case CANVAS_CSQC:
	{
		csqc_display_t display = SCR_GetCSQCDisplay ();
		GL_OrthoMatrix (cbx, 0, glwidth / display.pixel_scale[0], glheight / display.pixel_scale[1], 0, -99999, 99999);
		GL_Viewport (cbx, 0, 0, glwidth, glheight, 0.0f, 1.0f);
		break;
	}
	case CANVAS_SBAR:
		s = CLAMP (1.0, scr_sbarscale.value, (float)glwidth / 320.0);
		if (cl.gametype == GAME_DEATHMATCH && scr_style.value < 2.0f)
		{
			GL_OrthoMatrix (cbx, 0, glwidth / s, 48, 0, -99999, 99999);
			GL_Viewport (cbx, 0, 0, glwidth, 48 * s, 0.0f, 1.0f);
		}
		else
		{
			GL_OrthoMatrix (cbx, 0, 320, 48, 0, -99999, 99999);
			GL_Viewport (cbx, (glwidth - 320 * s) / 2, 0, 320 * s, 48 * s, 0.0f, 1.0f);
		}
		break;
	case CANVAS_WARPIMAGE:
		GL_OrthoMatrix (cbx, 0, 128, 0, 128, -99999, 99999);
		GL_Viewport (cbx, 0, glheight - WARPIMAGESIZE, WARPIMAGESIZE, WARPIMAGESIZE, 0.0f, 1.0f);
		break;
	case CANVAS_CROSSHAIR: // 0,0 is center of viewport
		s = CLAMP (1.0, scr_crosshairscale.value, 10.0);
		GL_OrthoMatrix (cbx, scr_vrect.width / -2 / s, scr_vrect.width / 2 / s, scr_vrect.height / 2 / s, scr_vrect.height / -2 / s, -99999, 99999);
		GL_Viewport (cbx, scr_vrect.x, glheight - scr_vrect.y - scr_vrect.height, scr_vrect.width & ~1, scr_vrect.height & ~1, 0.0f, 1.0f);
		break;
	case CANVAS_BOTTOMLEFT:				   // used by devstats
		s = (float)glwidth / vid.conwidth; // use console scale
		GL_OrthoMatrix (cbx, 0, 320, 200, 0, -99999, 99999);
		GL_Viewport (cbx, 0, 0, 320 * s, 200 * s, 0.0f, 1.0f);
		break;
	case CANVAS_TOPLEFT:				   // for modern HUD frag counter
		s = (float)glwidth / vid.conwidth; // use console scale
		GL_OrthoMatrix (cbx, 0, 320, 200, 0, -99999, 99999);
		GL_Viewport (cbx, 0, glheight - 200 * s, 320 * s, 200 * s, 0.0f, 1.0f);
		break;
	case CANVAS_BOTTOMRIGHT:			   // used by fps/clock
		s = (float)glwidth / vid.conwidth; // use console scale
		GL_OrthoMatrix (cbx, 0, 320, 200, 0, -99999, 99999);
		GL_Viewport (cbx, glwidth - 320 * s, 0, 320 * s, 200 * s, 0.0f, 1.0f);
		break;
	case CANVAS_TOPRIGHT:				   // for modern HUD weapon icons
		s = (float)glwidth / vid.conwidth; // use console scale
		GL_OrthoMatrix (cbx, 0, 320, 200, 0, -99999, 99999);
		GL_Viewport (cbx, glwidth - 320 * s, glheight - 200 * s, 320 * s, 200 * s, 0.0f, 1.0f);
		break;
	default:
		Sys_Error ("GL_SetCanvas: bad canvas type");
	}
}

//==============================================================================
//
//  3D BILLBOARD DRAWING
//
//==============================================================================

/*
================
Draw_FillCharacterQuad_3D
================
*/
static void Draw_FillCharacterQuad_3D (vec3_t coords, float xoff, float yoff, float size, char num, basicvertex_t *output)
{
	int	  row, col;
	float frow, fcol, tile_size;

	xoff *= size;
	yoff *= size;

	row = num >> 4;
	col = num & 15;

	frow = row * 0.0625;
	fcol = col * 0.0625;
	tile_size = 0.0625;

	basicvertex_t corner_verts[4];
	memset (&corner_verts, 255, sizeof (corner_verts));

	VectorMA (coords, size / 2 - yoff, vup, &corner_verts[0].position[0]);
	VectorMA (&corner_verts[0].position[0], -size / 2 + xoff, vright, &corner_verts[0].position[0]);
	corner_verts[0].texcoord[0] = fcol;
	corner_verts[0].texcoord[1] = frow;

	VectorMA (&corner_verts[0].position[0], size, vright, &corner_verts[1].position[0]);
	corner_verts[1].texcoord[0] = fcol + tile_size;
	corner_verts[1].texcoord[1] = frow;

	VectorMA (&corner_verts[1].position[0], -size, vup, &corner_verts[2].position[0]);
	corner_verts[2].texcoord[0] = fcol + tile_size;
	corner_verts[2].texcoord[1] = frow + tile_size;

	VectorMA (&corner_verts[2].position[0], -size, vright, &corner_verts[3].position[0]);
	corner_verts[3].texcoord[0] = fcol;
	corner_verts[3].texcoord[1] = frow + tile_size;

	output[0] = corner_verts[0];
	output[1] = corner_verts[1];
	output[2] = corner_verts[2];
	output[3] = corner_verts[2];
	output[4] = corner_verts[3];
	output[5] = corner_verts[0];
}

/*
================
Draw_String_3D
================
*/
void Draw_String_3D (cb_context_t *cbx, vec3_t coords, float size, const char *str)
{
	int			num_verts = 0;
	int			i;
	const char *tmp;
	float		xoff;

	for (tmp = str; *tmp != 0; ++tmp)
		if (*tmp != 32)
			num_verts += 6;

	VkBuffer	   buffer;
	VkDeviceSize   buffer_offset;
	basicvertex_t *vertices = (basicvertex_t *)R_VertexAllocate (num_verts * sizeof (basicvertex_t), &buffer, &buffer_offset);

	xoff = -0.5f * strlen (str) + 0.5f;

	for (i = 0; *str != 0; ++str)
	{
		if (*str != 32)
		{
			Draw_FillCharacterQuad_3D (coords, xoff, 0, size, *str, vertices + i * 6);
			i++;
		}
		xoff += 1.0f;
	}

	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_ALPHATEST);
	vulkan_globals.vk_cmd_bind_vertex_buffers (cbx->cb, 0, 1, &buffer, &buffer_offset);
	vulkan_globals.vk_cmd_bind_descriptor_sets (
		cbx->cb, VK_PIPELINE_BIND_POINT_GRAPHICS, vulkan_globals.basic_pipeline_layout.handle, 0, 1, &char_texture->descriptor_set, 0, NULL);
	vulkan_globals.vk_cmd_draw (cbx->cb, num_verts, 1, 0, 0);
}
