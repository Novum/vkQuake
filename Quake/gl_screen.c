/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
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

// screen.c -- master for refresh, status bar, console, chat, notify, etc

#include "quakedef.h"
#include "cl_anim.h"

#include "cfgfile.h"
#include "editor_ui.h"
#include "model_editor.h"
#include "faceposer.h"
#include "sv_dialogue.h"
#include "sv_node_loader.h"

#include <setjmp.h>

/*

background clear
rendering
turtle/net/ram icons
sbar
centerprint / slow centerprint
notify lines
intermission / finale overlay
loading plaque
console
menu

required background clears
required update regions


syncronous draw mode or async
One off screen buffer, with updates either copied or xblited
Need to double buffer?


async draw will require the refresh area to be cleared, because it will be
xblited, but sync draw can just ignore it.

sync
draw

CenterPrint ()
SlowPrint ()
Screen_Update ();
Con_Printf ();

net
turn off messages option

the refresh is allways rendered, unless the console is full screen


console is:
	notify lines
	half
	full

*/

int glwidth, glheight;

float scr_con_current;
float scr_conlines; // lines of console to display

// johnfitz -- new cvars
cvar_t scr_menuscale = {"scr_menuscale", "1", CVAR_ARCHIVE};
cvar_t scr_sbarscale = {"scr_sbarscale", "1", CVAR_ARCHIVE};
cvar_t scr_sbaralpha = {"scr_sbaralpha", "0.75", CVAR_ARCHIVE};
cvar_t scr_conwidth = {"scr_conwidth", "0", CVAR_ARCHIVE};
cvar_t scr_conscale = {"scr_conscale", "1", CVAR_ARCHIVE};
cvar_t scr_crosshairscale = {"scr_crosshairscale", "1", CVAR_ARCHIVE};
cvar_t scr_showspeed = {"scr_showspeed", "0", CVAR_ARCHIVE};
cvar_t scr_showspeed_ofs = {"scr_showspeed_ofs", "0", CVAR_ARCHIVE};
cvar_t scr_centerprintbg = {"scr_centerprintbg", "2", CVAR_ARCHIVE}; // 0=off, 1=text box, 2=menu box, 3=menu strip
cvar_t scr_infoscale = {"scr_infoscale", "2.0", CVAR_ARCHIVE};
cvar_t scr_showfps = {"scr_showfps", "0", CVAR_ARCHIVE};
cvar_t scr_clock = {"scr_clock", "0", CVAR_NONE};
cvar_t scr_autoclock = {"scr_autoclock", "1", CVAR_ARCHIVE};
cvar_t scr_usekfont = {"scr_usekfont", "0", CVAR_NONE}; // 2021 re-release
cvar_t scr_style = {"scr_style", "0", CVAR_ARCHIVE_GAME};

cvar_t scr_viewsize = {"viewsize", "100", CVAR_ARCHIVE_GAME};
cvar_t scr_viewsize_allow_shrinking = {"viewsize_allow_shrinking", "0", CVAR_ARCHIVE_GAME};
cvar_t scr_fov = {"fov", "90", CVAR_ARCHIVE_GAME}; // 10 - 170
cvar_t scr_fov_adapt = {"fov_adapt", "1", CVAR_ARCHIVE_GAME};
cvar_t scr_zoomfov = {"zoom_fov", "30", CVAR_ARCHIVE_GAME}; // 10 - 170
cvar_t scr_zoomspeed = {"zoom_speed", "8", CVAR_ARCHIVE_GAME};
cvar_t scr_conspeed = {"scr_conspeed", "500", CVAR_ARCHIVE};
cvar_t scr_conanim = {"scr_conanim", "0", CVAR_ARCHIVE};
cvar_t scr_centertime = {"scr_centertime", "2", CVAR_NONE};
cvar_t scr_showturtle = {"showturtle", "0", CVAR_NONE};
cvar_t scr_showpause = {"showpause", "1", CVAR_NONE};
cvar_t scr_printspeed = {"scr_printspeed", "8", CVAR_NONE};

cvar_t cl_gun_fovscale = {"cl_gun_fovscale", "1", CVAR_ARCHIVE_GAME}; // Qrack
cvar_t cl_gun_x = {"cl_gun_x", "0", CVAR_ARCHIVE_GAME};
cvar_t cl_gun_y = {"cl_gun_y", "0", CVAR_ARCHIVE_GAME};
cvar_t cl_gun_z = {"cl_gun_z", "0", CVAR_ARCHIVE_GAME};

// All scaling is done relative to resolution with scr_relativescale
cvar_t scr_relativescale = {"scr_relativescale", "2", CVAR_ARCHIVE};
cvar_t scr_relmenuscale = {"scr_relmenuscale", "1", CVAR_ARCHIVE};
cvar_t scr_relsbarscale = {"scr_relsbarscale", "1", CVAR_ARCHIVE};
cvar_t scr_relcrosshairscale = {"scr_relcrosshairscale", "1", CVAR_ARCHIVE};
cvar_t scr_relconscale = {"scr_relconscale", "1", CVAR_ARCHIVE};

// 1 = Show a save icon when saving is in progress, 0 = no show
cvar_t scr_saveicon = {"scr_saveicon", "1", CVAR_ARCHIVE};

extern cvar_t	 crosshair;
extern cvar_t	 crosshair_def;
extern cvar_t	 crosshair_size;
extern cvar_t	 r_tasks;
extern cvar_t	 r_gpulightmapupdate;
extern cvar_t	 r_showbboxes;
extern cvar_t	 r_showfields;
extern cvar_t	 r_showfields_align;
extern edict_t **bbox_linked;
extern float	 r_fovx;
extern float	 r_fovy;

qboolean scr_initialized; // ready to draw

qpic_t *scr_net;
qpic_t *scr_turtle;

int clearconsole;

vrect_t scr_vrect;

qboolean		scr_disabled_for_loading;
qboolean		scr_drawloading;
static qboolean scr_drawstartuploading = true;
float			scr_disabled_time;

qboolean	   in_update_screen;
extern jmp_buf screen_error;
SDL_Mutex	  *draw_qcvm_mutex;

void SCR_ScreenShot_f (void);

/*
===============================================================================

CENTER PRINTING

===============================================================================
*/

char  scr_centerstring[1024];
float scr_centertime_start; // for slow victory printing
float scr_centertime_off;
float scr_clock_off;
int	  scr_center_lines;
int	  scr_erase_lines;
int	  scr_erase_center;

void SCR_CenterPrintClear (void)
{
	scr_centertime_off = 0;
	scr_clock_off = 0;
}

/*
==============
SCR_CenterPrint

Called for important messages that should stay in the center of the screen
for a few moments
==============
*/
void SCR_CenterPrint (const char *str) // update centerprint data
{
	//	strncpy (scr_centerstring, str, sizeof (scr_centerstring) - 1);
	COM_WordWrap (scr_centerstring, str, sizeof (scr_centerstring), scr_usekfont.value ? 40 : 0);
	scr_centertime_off = cl.time + scr_centertime.value;
	scr_centertime_start = cl.time;

	// count the number of lines for centering
	scr_center_lines = 1;
	str = scr_centerstring;
	while (*str)
	{
		if (*str == '\n')
			scr_center_lines++;
		str++;
	}
}

// From Ironwail: ignore empty padding lines when sizing the background.
static void SCR_DrawCenterBackground (cb_context_t *cbx, const char *text, int y)
{
	int			lines = 1, cols = 0, width = 0;
	const char *end;
	if (cl.intermission || !scr_centerprintbg.value)
		return;
	while (*text == '\n')
	{
		++text;
		y += CHARACTER_SIZE;
	}
	end = text + strlen (text);
	while (end > text && end[-1] == '\n')
		--end;
	if (end == text)
		return;
	for (const char *p = text; p < end; ++p)
	{
		if (*p == '\n')
		{
			width = q_max (width, cols);
			cols = 0;
			++lines;
		}
		else
			++cols;
	}
	width = q_max (width, cols);
	switch ((int)scr_centerprintbg.value)
	{
	case 1:
		width = (width + 3) & ~1;
		M_DrawTextBoxAlpha (cbx, (320 - width * 8) / 2 - 8, y - 12, width, lines + 1, 0.5f);
		break;
	case 2:
		Draw_Fill (cbx, (320 - (width + 2) * 8) / 2, y - 4, (width + 2) * 8, lines * 8 + 8, 0, 0.5f);
		break;
	case 3:
	{
		float scale = CLAMP (1.0f, M_GetScale (), q_min (glwidth / 320.0f, glheight / 200.0f));
		float extent = glwidth / scale;
		Draw_Fill (cbx, (320 - extent) / 2, y - 4, extent, lines * 8 + 8, 0, 0.5f);
		break;
	}
	}
}

static void SCR_DrawCenterText (cb_context_t *cbx, const char *text, int lines) // actually do the drawing
{
	const char *start;
	int			l;
	int			j;
	int			x, y;
	int			remaining;

	GL_SetCanvas (cbx, CANVAS_MENU); // johnfitz

	// the finale prints the characters one at a time
	if (cl.intermission)
		remaining = scr_printspeed.value * (cl.time - scr_centertime_start);
	else
		remaining = 9999;

	scr_erase_center = 0;
	start = text;

	if (lines <= 4)
		y = 200 * 0.35; // johnfitz -- 320x200 coordinate system
	else
		y = 48;
	if (crosshair.value)
		y -= CHARACTER_SIZE;

	SCR_DrawCenterBackground (cbx, start, y);

	do
	{
		// scan the width of the line
		for (l = 0; start[l]; l++)
			if (start[l] == '\n')
				break;
		x = (320 - l * CHARACTER_SIZE) / 2; // johnfitz -- 320x200 coordinate system
		for (j = 0; j < l; j++, x += CHARACTER_SIZE)
		{
			Draw_Character (cbx, x, y, start[j]); // johnfitz -- stretch overlays
			if (!remaining--)
				return;
		}

		y += CHARACTER_SIZE;
		start += l;

		if (!*start)
			break;
		start++; // skip the \n
	} while (1);
}

static void SCR_DrawCenterString (cb_context_t *cbx)
{
	SCR_DrawCenterText (cbx, scr_centerstring, scr_center_lines);
}

void SCR_DrawCenterPrintPreview (cb_context_t *cbx, float alpha)
{
	if (cl.intermission)
		return;
	Draw_SetOpacity (alpha);
	SCR_DrawCenterText (
		cbx,
		"Certain messages appear inconveniently\n"
		"in the middle of your view. These are\n"
		"always important, and you do not want\n"
		"to ignore them!",
		4);
	Draw_SetOpacity (1.0f);
}

static void SCR_CheckDrawCenterString (cb_context_t *cbx)
{
	if (scr_center_lines > scr_erase_lines)
		scr_erase_lines = scr_center_lines;

	if (scr_centertime_off <= cl.time && !cl.intermission)
		return;
	if (key_dest != key_game)
		return;
	if (cl.paused && (!cls.demoplayback || cls.demospeed > 0.f)) // johnfitz -- don't show centerprint during a pause
		return;

	SCR_DrawCenterString (cbx);
}

//=============================================================================

/*
====================
SCR_ToggleZoom_f
====================
*/
static void SCR_ToggleZoom_f (void)
{
	if (cl.zoomdir)
		cl.zoomdir = -cl.zoomdir;
	else
		cl.zoomdir = cl.zoom > 0.5f ? -1.f : 1.f;
}

/*
====================
SCR_ZoomDown_f
====================
*/
static void SCR_ZoomDown_f (void)
{
	cl.zoomdir = 1.f;
}

/*
====================
SCR_ZoomUp_f
====================
*/
static void SCR_ZoomUp_f (void)
{
	cl.zoomdir = -1.f;
}

/*
====================
SCR_UpdateZoom
====================
*/
void SCR_UpdateZoom (void)
{
	float delta = cl.zoomdir * scr_zoomspeed.value * (cl.time - cl.oldtime);
	if (!delta)
		return;
	cl.zoom += delta;
	if (cl.zoom >= 1.f)
	{
		cl.zoom = 1.f;
		cl.zoomdir = 0.f;
	}
	else if (cl.zoom <= 0.f)
	{
		cl.zoom = 0.f;
		cl.zoomdir = 0.f;
	}
	vid.recalc_refdef = 1;
}

/*
====================
AdaptFovx
Adapt a 4:3 horizontal FOV to the current screen size using the "Hor+" scaling:
2.0 * atan(width / height * 3.0 / 4.0 * tan(fov_x / 2.0))
====================
*/
static float AdaptFovx (float fov_x, float width, float height)
{
	float a, x;

	if (fov_x < 1 || fov_x > 179)
		Sys_Error ("Bad fov: %f", fov_x);
	if (cl.statsf[STAT_VIEWZOOM])
	{
		fov_x *= cl.statsf[STAT_VIEWZOOM] / 255.0;
		fov_x = CLAMP (1, fov_x, 179);
	}

	if (!scr_fov_adapt.value)
		return fov_x;
	if ((x = height / width) == 0.75)
		return fov_x;
	a = atan (0.75 / x * tan (fov_x / 360 * M_PI));
	a = a * 360 / M_PI;
	return a;
}

/*
====================
CalcFovy
====================
*/
static float CalcFovy (float fov_x, float width, float height)
{
	float a, x;

	if (fov_x < 1 || fov_x > 179)
		Sys_Error ("Bad fov: %f", fov_x);

	x = width / tan (fov_x / 360 * M_PI);
	a = atan (height / x);
	a = a * 360 / M_PI;
	return a;
}

/* Degrees the view's motion adds to the field of view this frame. */
static float scr_fov_kick;

/* The field of view that is drawn: the setting with the zoom, and the kick
 * on top, within what a view can be. */
static void SCR_ApplyFov (void)
{
	const float fov = CLAMP (10.0f, r_refdef.basefov + scr_fov_kick, 170.0f);
	r_refdef.fov_x = AdaptFovx (fov, vid.width, vid.height);
	r_refdef.fov_y = CalcFovy (r_refdef.fov_x, r_refdef.vrect.width, r_refdef.vrect.height);
}

/*
=================
SCR_CalcRefdef

Must be called whenever vid changes
Internal use only
=================
*/
static void SCR_CalcRefdef (void)
{
	float size, scale; // johnfitz -- scale
	float zoom;

	// bound viewsize
	if (scr_viewsize.value < 30)
		Cvar_SetQuick (&scr_viewsize, "30");
	if (scr_viewsize.value > 130)
		Cvar_SetQuick (&scr_viewsize, "130");

	// bound fov
	if (scr_fov.value < 10)
		Cvar_SetQuick (&scr_fov, "10");
	if (scr_fov.value > 170)
		Cvar_SetQuick (&scr_fov, "170");
	if (scr_zoomfov.value < 10)
		Cvar_SetQuick (&scr_zoomfov, "10");
	if (scr_zoomfov.value > 170)
		Cvar_SetQuick (&scr_zoomfov, "170");

	vid.recalc_refdef = 0;

	// johnfitz -- rewrote this section
	size = scr_viewsize.value;
	scale = CLAMP (1.0, scr_sbarscale.value, (float)glwidth / 320.0);

	if ((size >= 120) || cl.intermission || (scr_sbaralpha.value < 1) || ((scr_style.value < 1.0f) && cl.qcvm.extfuncs.CSQC_DrawHud) ||
		(scr_style.value >= 2.0f)) // johnfitz -- scr_sbaralpha.value. Spike -- simple csqc assumes fullscreen video the same way.
		sb_lines = 0;
	else if (size >= 110)
		sb_lines = 24 * scale;
	else
		sb_lines = 48 * scale;

	size = q_min (scr_viewsize.value, 100.f) / 100;
	// johnfitz

	// johnfitz -- rewrote this section
	r_refdef.vrect.width = q_max (glwidth * size, 96);					  // no smaller than 96, for icons
	r_refdef.vrect.height = q_min (glheight * size, glheight - sb_lines); // make room for sbar
	r_refdef.vrect.x = (glwidth - r_refdef.vrect.width) / 2;
	r_refdef.vrect.y = (glheight - sb_lines - r_refdef.vrect.height) / 2;
	// johnfitz

	zoom = cl.zoom;
	zoom *= zoom * (3.f - 2.f * zoom); // smoothstep
	r_refdef.basefov = scr_fov.value + (scr_zoomfov.value - scr_fov.value) * zoom;
	SCR_ApplyFov ();

	scr_vrect = r_refdef.vrect;
}

/*
=================
SCR_SetFovKick

What the view's own motion adds to the field of view this frame, in degrees:
a weapon's recoil closes it in for a moment, or opens it out. The setting and the zoom are not
changed, only what is drawn. Called once the view is worked out, before
anything is drawn with it.
=================
*/
void SCR_SetFovKick (float degrees)
{
	if (!isfinite (degrees)) degrees = 0;
	if (degrees == scr_fov_kick) return;
	scr_fov_kick = degrees;
	// before the first frame there is no view to apply it to yet
	if (r_refdef.basefov >= 1 && r_refdef.vrect.width > 0 && r_refdef.vrect.height > 0) SCR_ApplyFov ();
}

/*
=================
SCR_SizeUp_f

Keybinding command
=================
*/
static void SCR_SizeUp_f (void)
{
	Cvar_SetValueQuick (&scr_viewsize, scr_viewsize.value + 10);
}

/*
=================
SCR_SizeDown_f

Keybinding command
=================
*/
static void SCR_SizeDown_f (void)
{
	float new_value = scr_viewsize.value - 10;
	if (!scr_viewsize_allow_shrinking.value)
		new_value = q_max (new_value, 100);
	Cvar_SetValueQuick (&scr_viewsize, new_value);
}

static void SCR_Callback_refdef (cvar_t *var)
{
	vid.recalc_refdef = 1;
}

/*
==================
SCR_Conwidth_f -- johnfitz -- called when scr_conwidth or scr_conscale changes
==================
*/
static void SCR_Conwidth_f (cvar_t *var)
{
	vid.recalc_refdef = 1;
	vid.conwidth = (scr_conwidth.value > 0) ? (int)scr_conwidth.value : (scr_conscale.value > 0) ? (int)(vid.width / scr_conscale.value) : vid.width;
	vid.conwidth = CLAMP (320, vid.conwidth, vid.width);
	vid.conwidth &= 0xFFFFFFF8;
	vid.conheight = vid.conwidth * vid.height / vid.width;
}

static float SCR_GetRelativeScale (void)
{
	return CLAMP (1.0f, scr_relativescale.value, 3.0f) * 0.0013f;
}

/*
==================
SCR_GetCSQCDisplay
==================
*/
csqc_display_t SCR_GetCSQCDisplay (void)
{
	csqc_display_t display;
	if (scr_relativescale.value && vid.width > 0 && vid.height > 0)
	{
		// Some mods' HUDs assume resolutions around 1080p and lay out incorrectly at higher resolutions.
		// Give them a roughly 1080p virtual display (two million pixels) at the actual aspect ratio,
		// then scale their drawing to the framebuffer. Absolute scaling retains the original behavior.
		float aspect = (float)vid.width / (float)vid.height;
		display.width = (int)roundf (sqrtf (2000000.0f * aspect));
		display.height = (int)roundf (sqrtf (2000000.0f / aspect));
		float scale = display.height * scr_relsbarscale.value * SCR_GetRelativeScale ();
		display.scale = CLAMP (1.0, scale, display.width / 320.0);
		display.pixel_scale[0] = display.scale * glwidth / display.width;
		display.pixel_scale[1] = display.scale * glheight / display.height;
	}
	else
	{
		display.width = vid.width;
		display.height = vid.height;
		display.scale = CLAMP (1.0, scr_sbarscale.value, (float)glwidth / 320.0);
		display.pixel_scale[0] = display.pixel_scale[1] = display.scale;
	}
	return display;
}

/*
==================
SCR_UpdateRelativeScale
==================
*/
void SCR_UpdateRelativeScale ()
{
	if (scr_relativescale.value)
	{
		float relative_scale = SCR_GetRelativeScale ();

		scr_menuscale.flags &= ~(CVAR_ARCHIVE | CVAR_ROM);
		Cvar_SetValue ("scr_menuscale", (float)vid.height * scr_relmenuscale.value * relative_scale);
		scr_menuscale.flags |= CVAR_ROM;

		scr_sbarscale.flags &= ~(CVAR_ARCHIVE | CVAR_ROM);
		Cvar_SetValue ("scr_sbarscale", (float)vid.height * scr_relsbarscale.value * relative_scale);
		scr_sbarscale.flags |= CVAR_ROM;

		scr_crosshairscale.flags &= ~(CVAR_ARCHIVE | CVAR_ROM);
		Cvar_SetValue ("scr_crosshairscale", (float)vid.height * scr_relcrosshairscale.value * relative_scale);
		scr_crosshairscale.flags |= CVAR_ROM;

		scr_conscale.flags &= ~(CVAR_ARCHIVE | CVAR_ROM);
		Cvar_SetValue ("scr_conscale", (float)vid.height * scr_relconscale.value * relative_scale);
		scr_conscale.flags |= CVAR_ROM;
	}
	else
	{
		scr_menuscale.flags |= CVAR_ARCHIVE;
		scr_menuscale.flags &= ~CVAR_ROM;
		scr_sbarscale.flags |= CVAR_ARCHIVE;
		scr_sbarscale.flags &= ~CVAR_ROM;
		scr_crosshairscale.flags |= CVAR_ARCHIVE;
		scr_crosshairscale.flags &= ~CVAR_ROM;
		scr_conscale.flags |= CVAR_ARCHIVE;
		scr_conscale.flags &= ~CVAR_ROM;
	}
	SCR_Conwidth_f (NULL);
	PR_RefreshCSQCDisplay ();
}

/*
==================
SCR_UpdateRelativeScale_f
==================
*/
static void SCR_UpdateRelativeScale_f (cvar_t *var)
{
	SCR_UpdateRelativeScale ();
}

//============================================================================

/*
==================
SCR_LoadPics -- johnfitz
==================
*/
void SCR_LoadPics (void)
{
	scr_net = Draw_PicFromWad ("net");
	scr_turtle = Draw_PicFromWad ("turtle");
}

/*
==================
SCR_Init
==================
*/
void SCR_Init (void)
{
	// johnfitz -- new cvars
	Cvar_RegisterVariable (&scr_menuscale);
	CL_Dialogue_Init ();
	CL_Automap_Init ();
	Cvar_RegisterVariable (&scr_sbarscale);
	Cvar_SetCallback (&scr_sbaralpha, SCR_Callback_refdef);
	Cvar_RegisterVariable (&scr_sbaralpha);
	Cvar_SetCallback (&scr_conwidth, &SCR_Conwidth_f);
	Cvar_SetCallback (&scr_conscale, &SCR_Conwidth_f);
	Cvar_RegisterVariable (&scr_conwidth);
	Cvar_RegisterVariable (&scr_conscale);
	Cvar_RegisterVariable (&scr_crosshairscale);
	Cvar_RegisterVariable (&scr_infoscale);
	Cvar_RegisterVariable (&scr_centerprintbg);
	Cvar_RegisterVariable (&scr_showspeed);
	Cvar_RegisterVariable (&scr_showspeed_ofs);
	Cvar_RegisterVariable (&scr_showfps);
	Cvar_RegisterVariable (&scr_clock);
	Cvar_RegisterVariable (&scr_autoclock);
	// johnfitz
	Cvar_RegisterVariable (&scr_usekfont); // 2021 re-release
	Cvar_SetCallback (&scr_fov, SCR_Callback_refdef);
	Cvar_SetCallback (&scr_fov_adapt, SCR_Callback_refdef);
	Cvar_SetCallback (&scr_zoomfov, SCR_Callback_refdef);
	Cvar_SetCallback (&scr_viewsize, SCR_Callback_refdef);
	Cvar_SetCallback (&scr_style, SCR_Callback_refdef);
	Cvar_RegisterVariable (&scr_fov);
	Cvar_RegisterVariable (&scr_fov_adapt);
	Cvar_RegisterVariable (&scr_zoomfov);
	Cvar_RegisterVariable (&scr_zoomspeed);
	Cvar_RegisterVariable (&scr_viewsize);
	Cvar_RegisterVariable (&scr_viewsize_allow_shrinking);
	Cvar_RegisterVariable (&scr_conspeed);
	Cvar_RegisterVariable (&scr_conanim);
	Cvar_RegisterVariable (&scr_showturtle);
	Cvar_RegisterVariable (&scr_showpause);
	Cvar_RegisterVariable (&scr_centertime);
	Cvar_RegisterVariable (&scr_printspeed);
	Cvar_RegisterVariable (&scr_style);
	Cvar_RegisterVariable (&cl_gun_fovscale);
	Cvar_RegisterVariable (&cl_gun_x);
	Cvar_RegisterVariable (&cl_gun_y);
	Cvar_RegisterVariable (&cl_gun_z);

	Cvar_RegisterVariable (&scr_relativescale);
	Cvar_RegisterVariable (&scr_relmenuscale);
	Cvar_RegisterVariable (&scr_relsbarscale);
	Cvar_RegisterVariable (&scr_relcrosshairscale);
	Cvar_RegisterVariable (&scr_relconscale);

	Cvar_RegisterVariable (&scr_saveicon);

	Cvar_SetCallback (&scr_relativescale, &SCR_UpdateRelativeScale_f);
	Cvar_SetCallback (&scr_relmenuscale, &SCR_UpdateRelativeScale_f);
	Cvar_SetCallback (&scr_relsbarscale, &SCR_UpdateRelativeScale_f);
	Cvar_SetCallback (&scr_relcrosshairscale, &SCR_UpdateRelativeScale_f);
	Cvar_SetCallback (&scr_relconscale, &SCR_UpdateRelativeScale_f);
	SCR_UpdateRelativeScale ();

	if (CFG_OpenConfig (CONFIG_NAME) == 0)
	{
		const char *early_read[] = {"scr_relativescale"};
		CFG_ReadCvars (early_read, 1);
		CFG_CloseConfig ();
	}

	Cmd_AddCommand ("screenshot", SCR_ScreenShot_f);
	Cmd_AddCommand ("sizeup", SCR_SizeUp_f);
	Cmd_AddCommand ("sizedown", SCR_SizeDown_f);

	Cmd_AddCommand ("togglezoom", SCR_ToggleZoom_f);
	Cmd_AddCommand ("+zoom", SCR_ZoomDown_f);
	Cmd_AddCommand ("-zoom", SCR_ZoomUp_f);

	SCR_LoadPics (); // johnfitz

	draw_qcvm_mutex = SDL_CreateMutex ();

	scr_initialized = true;
}

//============================================================================

/*
==============
SCR_DrawSpeed -- from Ironwail
==============
*/
static void SCR_DrawSpeed (cb_context_t *cbx)
{
	if (cl.intermission || CL_AngleLocked () || scr_viewsize.value >= 130)
		return;

	const float	  show_speed_interval_value = 0.05f;
	static float  maxspeed = 0, display_speed = -1;
	static double lastrealtime = 0;
	float		  speed;
	vec3_t		  vel;

	if (lastrealtime > realtime)
	{
		lastrealtime = 0;
		display_speed = -1;
		maxspeed = 0;
	}

	VectorCopy (cl.velocity, vel);
	vel[2] = 0;
	speed = VectorLength (vel);

	if (speed > maxspeed)
		maxspeed = speed;

	if (scr_showspeed.value)
	{
		if (display_speed >= 0)
		{
			float y;
			char  str[12];

			sprintf (str, "%d", (int)display_speed);
			float scale = CLAMP (1.f, scr_crosshairscale.value, 10.f);
			float halfheight = scr_vrect.height / (2.f * scale);
			y = CLAMP (-halfheight, 4.f + scr_showspeed_ofs.value, halfheight - 8.f);
			// Use screen coordinates: Draw_String rejects negative Y on the centered canvas.
			GL_SetCanvas (cbx, CANVAS_DEFAULT);
			Draw_String_Scaled (
				cbx, scr_vrect.x + scr_vrect.width * 0.5f - strlen (str) * 4 * scale, scr_vrect.y + scr_vrect.height * 0.5f + y * scale, str, scale);
		}
	}

	if (realtime - lastrealtime >= show_speed_interval_value)
	{
		lastrealtime = realtime;
		display_speed = maxspeed;
		maxspeed = 0;
	}
}

static void SCR_DrawFPS (cb_context_t *cbx)
{
	static double oldtime = 0;
	static double lastfps = 0;
	static int	  oldframecount = 0;
	double		  elapsed_time;
	int			  frames;

	elapsed_time = realtime - oldtime;
	frames = host_framecount - oldframecount;

	if (elapsed_time < 0 || frames < 0)
	{
		oldtime = realtime;
		oldframecount = host_framecount;
		return;
	}
	// update value every 3/4 second
	if (elapsed_time > 0.75)
	{
		lastfps = frames / elapsed_time;
		oldtime = realtime;
		oldframecount = host_framecount;
	}

	if (scr_showfps.value && scr_viewsize.value < 130)
	{
		char st[16];
		int	 x, y;
		q_snprintf (st, sizeof (st), "%4.0f fps", lastfps);
		x = 320 - (strlen (st) << 3);
		y = 200 - CHARACTER_SIZE;
		GL_SetCanvas (cbx, CANVAS_BOTTOMRIGHT);
		Draw_String (cbx, x, y, st);
	}
}

/*
==============
SCR_DrawSpeeds -- scr_speeds overlay in the top right corner
==============
*/
static void SCR_DrawSpeeds (cb_context_t *cbx)
{
	if (!scr_speeds.value || (rs_display_numlines == 0) || (scr_viewsize.value >= 130))
		return;

	GL_SetCanvas (cbx, CANVAS_TOPRIGHT);
	int y = 0;
	for (int i = 0; i < rs_display_numlines; i++)
	{
		Draw_String (cbx, 320 - ((int)strlen (rs_display_lines[i]) << 3), y, rs_display_lines[i]);
		y += CHARACTER_SIZE;
	}
}

/*
==============
SCR_DrawClock -- johnfitz
==============
*/
static void SCR_DrawClock (cb_context_t *cbx)
{
	char			str[32];
	int				y = 200 - CHARACTER_SIZE;
	static qboolean shown_pause;
	extern qboolean sb_showscores;

	if (cls.demoplayback && cls.demospeed != 1 && cls.demospeed != 0) // always show if playback speed is modified
	{
		scr_clock_off = 2.0f;
		shown_pause = false;
	}

	if (cls.demoplayback && cls.demospeed == 0 && !shown_pause) // show for a bit if paused
	{
		scr_clock_off = 1.5f;
		shown_pause = true;
	}

	if ((scr_clock.value == 0 && scr_clock_off <= 0 && !(sb_showscores && scr_autoclock.value)) || scr_viewsize.value >= 130)
		return;

	scr_clock_off -= host_frametime / (cls.demospeed ? cls.demospeed : 1.f);

	GL_SetCanvas (cbx, CANVAS_BOTTOMRIGHT);

	if (scr_showfps.value)
		y -= CHARACTER_SIZE; // make room for fps counter

	if (scr_clock.value >= 2)
	{
		q_snprintf (str, sizeof (str), "%i/%i", cl.stats[STAT_MONSTERS], cl.stats[STAT_TOTALMONSTERS]);
		Draw_String (cbx, 320 - (strlen (str) << 3), y, str);
		y -= CHARACTER_SIZE;
		q_snprintf (str, sizeof (str), "%i/%i", cl.stats[STAT_SECRETS], cl.stats[STAT_TOTALSECRETS]);
		Draw_String (cbx, 320 - (strlen (str) << 3), y, str);
		y -= CHARACTER_SIZE;
	}

	q_snprintf (str, sizeof (str), "%i:%02i", (int)cl.time / 60, (int)cl.time % 60);
	Draw_String (cbx, 320 - (strlen (str) << 3), y, str);

	// show playback rate
	if (cls.demoplayback && cls.demospeed != 1)
	{
		y -= CHARACTER_SIZE;
		q_snprintf (str, sizeof (str), "[%gx]", cls.demospeed);
		if (cls.demospeed == 0)
			q_snprintf (str, sizeof (str), "[paused]");
		Draw_String (cbx, 320 - (strlen (str) << 3), y, str);
	}
}

typedef struct scr_info_line_s
{
	char key[64];
	char value[256];
} scr_info_line_t;

static qboolean SCR_ProjectWorldToScreen (const vec3_t point, float *x, float *y)
{
	vec3_t delta;
	float  z, px, py;

	VectorSubtract (point, r_origin, delta);
	z = DotProduct (delta, vpn);
	if (z <= 1.0f)
		return false;

	px = DotProduct (delta, vright) / (z * tanf (DEG2RAD (r_fovx) * 0.5f));
	py = DotProduct (delta, vup) / (z * tanf (DEG2RAD (r_fovy) * 0.5f));

	*x = r_refdef.vrect.x + (0.5f + 0.5f * px) * r_refdef.vrect.width;
	*y = r_refdef.vrect.y + (0.5f - 0.5f * py) * r_refdef.vrect.height;
	*x = CLAMP (0.0f, *x, (float)glwidth);
	*y = CLAMP (0.0f, *y, (float)glheight);
	return true;
}

static void SCR_GetEdictCenter (const edict_t *ed, vec3_t center)
{
	VectorCopy (ed->v.origin, center);
	if (!VectorCompare (ed->v.mins, ed->v.maxs))
	{
		VectorMA (center, 0.5f, ed->v.mins, center);
		VectorMA (center, 0.5f, ed->v.maxs, center);
	}
}

static void SCR_GetEdictBottom (const edict_t *ed, vec3_t bottom)
{
	SCR_GetEdictCenter (ed, bottom);
	if (!VectorCompare (ed->v.mins, ed->v.maxs))
		bottom[2] = ed->v.origin[2] + ed->v.mins[2];
}

static void SCR_SetInfoColor (vec3_t color, float r, float g, float b)
{
	color[0] = r;
	color[1] = g;
	color[2] = b;
}

static void SCR_InfoLine (scr_info_line_t *lines, int *numlines, const char *key, const char *value)
{
	if (*numlines >= 96)
		return;

	q_strlcpy (lines[*numlines].key, key ? key : "", sizeof (lines[*numlines].key));
	q_strlcpy (lines[*numlines].value, value ? value : "", sizeof (lines[*numlines].value));
	(*numlines)++;
}

static void SCR_InfoFieldLines (scr_info_line_t *lines, int *numlines, const char *key, const char *value)
{
	const char *start = value;
	char		line[256];

	if (!start || !*start)
	{
		SCR_InfoLine (lines, numlines, key, "");
		return;
	}

	while (*start)
	{
		const char *end = strchr (start, '\n');
		size_t		len = end ? (size_t)(end - start) : strlen (start);
		len = q_min (len, sizeof (line) - 1);
		memcpy (line, start, len);
		line[len] = 0;
		SCR_InfoLine (lines, numlines, key, line);
		key = "";
		if (!end)
			break;
		start = end + 1;
	}
}

static void SCR_DrawInfoPanel (cb_context_t *cbx, float x, float y, const scr_info_line_t *lines, int numlines, const vec3_t bgcolor)
{
	float scale, charw, charh, keyw, valuew, width, height;

	if (numlines <= 0)
		return;

	scale = CLAMP (1.0f, scr_infoscale.value, 8.0f);
	charw = CHARACTER_SIZE * scale;
	charh = CHARACTER_SIZE * scale;
	keyw = valuew = 0.0f;

	for (int i = 0; i < numlines; i++)
	{
		keyw = q_max (keyw, strlen (lines[i].key) * charw);
		valuew = q_max (valuew, strlen (lines[i].value) * charw);
	}

	width = keyw + valuew + 3.0f * charw;
	height = (numlines + 1) * charh;
	x = CLAMP (0.0f, x, q_max (0.0f, glwidth - width));
	y = CLAMP (0.0f, y, q_max (0.0f, glheight - height));

	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	Draw_Fill (cbx, x, y, width, height, 0, 0.65f);

	for (int i = 0; i < numlines; i++)
	{
		const float liney = y + (i + 0.5f) * charh;
		GL_SetCanvasColor (0.85f + bgcolor[0] * 0.5f, 0.75f + bgcolor[1] * 0.5f, 0.45f + bgcolor[2] * 0.5f, 1.0f);
		Draw_String_Scaled (cbx, x + 0.5f * charw, liney, lines[i].key, scale);
		GL_SetCanvasColor (1.0f, 1.0f, 1.0f, 1.0f);
		Draw_String_Scaled (cbx, x + keyw + 1.5f * charw, liney, lines[i].value, scale);
	}
}

static void SCR_DrawEdictInfo (cb_context_t *cbx)
{
	scr_info_line_t lines[96];
	vec3_t			anchor, bgcolor;
	float			x, y;
	int				numlines;

	if (VEC_SIZE (bbox_linked) == 0 && VEC_SIZE (r_pointfile) == 0)
		return;

	if (VEC_SIZE (r_pointfile) != 0 && SCR_ProjectWorldToScreen (r_pointfile[0], &x, &y))
	{
		numlines = 0;
		SCR_InfoLine (lines, &numlines, "", "Leak");
		SCR_SetInfoColor (bgcolor, 0.25f, 0.0f, 0.0f);
		SCR_DrawInfoPanel (cbx, x, y, lines, numlines, bgcolor);
	}

	if (VEC_SIZE (bbox_linked) == 0)
		return;

	PR_SwitchQCVM (&sv.qcvm);

	for (int i = (int)VEC_SIZE (bbox_linked) - 1; i >= 0; i--)
	{
		edict_t *ed = bbox_linked[i];

		if (i == 0 && r_showfields.value && !r_showfields_align.value)
			continue;

		SCR_GetEdictCenter (ed, anchor);
		if (!SCR_ProjectWorldToScreen (anchor, &x, &y))
			continue;

		numlines = 0;
		SCR_InfoLine (lines, &numlines, "", va ("edict %d", NUM_FOR_EDICT (ed)));
		if (ed->v.classname)
			SCR_InfoLine (lines, &numlines, "", PR_GetString (ed->v.classname));

		switch (ed->showbboxflags)
		{
		default:
		case SHOWBBOX_LINK_NONE:
			SCR_SetInfoColor (bgcolor, 0.0f, 0.0f, 0.0f);
			break;
		case SHOWBBOX_LINK_INCOMING:
			SCR_SetInfoColor (bgcolor, 0.25f, 0.125f, 0.125f);
			break;
		case SHOWBBOX_LINK_OUTGOING:
			SCR_SetInfoColor (bgcolor, 0.125f, 0.125f, 0.25f);
			break;
		case SHOWBBOX_LINK_BOTH:
			SCR_SetInfoColor (bgcolor, 0.25f, 0.125f, 0.25f);
			break;
		}

		SCR_DrawInfoPanel (cbx, x, y, lines, numlines, bgcolor);
	}

	if (r_showfields.value)
	{
		edict_t *ed = bbox_linked[0];

		SCR_GetEdictBottom (ed, anchor);
		if (!SCR_ProjectWorldToScreen (anchor, &x, &y) || r_showfields_align.value)
		{
			x = glwidth;
			y = glheight;
		}

		numlines = 0;
		SCR_InfoLine (lines, &numlines, "Edict", va ("%d", NUM_FOR_EDICT (ed)));
		SCR_InfoLine (lines, &numlines, "classname", ed->v.classname ? PR_GetString (ed->v.classname) : "");

		for (int i = 1; i < qcvm->progs->numfielddefs; i++)
		{
			ddef_t *d = &qcvm->fielddefs[i];
			if (d->ofs * 4 == offsetof (entvars_t, classname) || !ED_IsRelevantField (ed, d))
				continue;
			SCR_InfoFieldLines (lines, &numlines, PR_GetString (d->s_name), ED_FieldValueString (ed, d));
		}

		SCR_SetInfoColor (bgcolor, 0.0f, 0.0f, 0.0f);
		SCR_DrawInfoPanel (cbx, x, y, lines, numlines, bgcolor);
	}

	PR_SwitchQCVM (NULL);
}

/*
==============
SCR_DrawDevStats
==============
 */
static void SCR_DrawDevStats (cb_context_t *cbx)
{
	char str[40];
	int	 y = 25 - 9; // 9=number of lines to print
	int	 x = 0;		 // margin

	if (!devstats.value)
		return;

	GL_SetCanvas (cbx, CANVAS_BOTTOMLEFT);

	Draw_Fill (cbx, x, y * CHARACTER_SIZE, 19 * CHARACTER_SIZE, 9 * CHARACTER_SIZE, 0, 0.5); // dark rectangle

	q_snprintf (str, sizeof (str), "devstats |Curr Peak");
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "---------+---------");
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Edicts   |%4i %4i", dev_stats.edicts, dev_peakstats.edicts);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Packet   |%4i %4i", dev_stats.packetsize, dev_peakstats.packetsize);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Visedicts|%4i %4i", dev_stats.visedicts, dev_peakstats.visedicts);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Efrags   |%4i %4i", dev_stats.efrags, dev_peakstats.efrags);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Dlights  |%4i %4i", dev_stats.dlights, dev_peakstats.dlights);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Beams    |%4i %4i", dev_stats.beams, dev_peakstats.beams);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);

	q_snprintf (str, sizeof (str), "Tempents |%4i %4i", dev_stats.tempents, dev_peakstats.tempents);
	Draw_String (cbx, x, (y++) * CHARACTER_SIZE - x, str);
}

/*
==============
SCR_DrawTurtle
==============
*/
static void SCR_DrawTurtle (cb_context_t *cbx)
{
	static int count;

	if (!scr_showturtle.value)
		return;

	if (host_frametime < 0.1)
	{
		count = 0;
		return;
	}

	count++;
	if (count < 3)
		return;

	GL_SetCanvas (cbx, CANVAS_DEFAULT); // johnfitz

	Draw_Pic (cbx, scr_vrect.x, scr_vrect.y, scr_turtle, 1.0f, false);
}

/*
==============
SCR_DrawNet
==============
*/
static void SCR_DrawNet (cb_context_t *cbx)
{
	if (realtime - cl.last_received_message < 0.3)
		return;
	if (cls.demoplayback)
		return;

	GL_SetCanvas (cbx, CANVAS_DEFAULT); // johnfitz

	Draw_Pic (cbx, scr_vrect.x + 64, scr_vrect.y, scr_net, 1.0f, false);
}

/*
==============
DrawPause
==============
*/
static void SCR_DrawPause (cb_context_t *cbx)
{
	qpic_t *pic;

	if (!cl.paused)
		return;

	if (!scr_showpause.value || scr_viewsize.value >= 130) // turn off for screenshots
		return;

	if (cls.demoplayback && cls.demospeed == 0.f)
		return;

	GL_SetCanvas (cbx, CANVAS_MENU); // johnfitz

	pic = Draw_CachePic ("gfx/pause.lmp");
	Draw_Pic (cbx, (320 - pic->width) / 2, (240 - 48 - pic->height) / 2, pic, 1.0f, false); // johnfitz -- stretched menus
}

/*
==============
SCR_DrawSaving
==============
*/
static void SCR_DrawSaving (cb_context_t *cbx)
{
	if (scr_saveicon.value <= 0.0f || !Host_IsSaving () || scr_viewsize.value >= 130)
		return;

	GL_SetCanvas (cbx, CANVAS_TOPRIGHT);
	Draw_Pic (cbx, 320 - 16 - draw_disc->width, 8, draw_disc, 1.0f, false);
}

/*
=============
SCR_DrawLoadingPic
=============
*/
static void SCR_DrawLoadingPic (cb_context_t *cbx)
{
	qpic_t *pic;

	GL_SetCanvas (cbx, CANVAS_MENU); // johnfitz

	pic = Draw_CachePic ("gfx/loading.lmp");
	Draw_Pic (cbx, (320 - pic->width) / 2, (240 - 48 - pic->height) / 2, pic, 1.0f, false); // johnfitz -- stretched menus
}

/*
=============
SCR_DrawStartupSplashPic
=============
*/
static void SCR_DrawStartupSplashPic (cb_context_t *cbx)
{
	const float startup_logo_scale = 1.5f;
	qpic_t	   *pic;
	float		logo_size, source_size, logo_t;

	GL_SetCanvas (cbx, CANVAS_MENU); // johnfitz

	pic = Draw_CachePic ("gfx/qplaque.lmp");
	source_size = pic->width;
	logo_size = source_size * startup_logo_scale;
	logo_t = (pic->height - source_size) / pic->height;
	Draw_SubPic (cbx, (320 - logo_size) / 2, (240 - 48 - logo_size) / 2, logo_size, logo_size, pic, 0, logo_t, 1, source_size / pic->height, NULL, 1.0f);
}

/*
=============
SCR_DrawMenuLoading
=============
*/
static void SCR_DrawMenuLoading (cb_context_t *cbx, qboolean startup)
{
	const float	   old_con_current = scr_con_current;
	const qboolean old_con_forcedup = con_forcedup;

	scr_con_current = glheight;
	con_forcedup = true;
	Draw_ConsoleBackground (cbx);
	con_forcedup = old_con_forcedup;
	scr_con_current = old_con_current;

	// the startup splash is id1 artwork, mods get the "Loading" pic instead
	if (startup && COM_GetGameNames (false)[0] == 0)
		SCR_DrawStartupSplashPic (cbx);
	else
		SCR_DrawLoadingPic (cbx);
}

/*
==============
SCR_DrawCrosshair -- johnfitz
==============
*/
static void SCR_DrawCrosshair (cb_context_t *cbx)
{
	if (!crosshair.value || scr_viewsize.value >= 130)
		return;

	GL_SetCanvas (cbx, CANVAS_CROSSHAIR);

	if (crosshair.value)
		M_DrawCrosshair (cbx, 0.0f, 0.0f, CLAMP (6.0f, crosshair_size.value, 64.0f));
}

//=============================================================================

/*
==================
SCR_SetUpToDrawConsole
==================
*/
static void SCR_SetUpToDrawConsole (void)
{
	// johnfitz -- let's hack away the problem of slow console when host_timescale is <0
	extern cvar_t host_timescale;
	float		  timescale;
	// johnfitz

	Con_CheckResize ();

	if (scr_drawloading || (scr_drawstartuploading && cls.state == ca_disconnected))
		return; // never a console with loading plaque

	if (con_forcedup)
	{
		scr_conlines = glheight; // full screen //johnfitz -- glheight instead of vid.height
		scr_con_current = scr_conlines;
	}
	else if (key_dest == key_console)
		scr_conlines = glheight / 2; // half screen //johnfitz -- glheight instead of vid.height
	else
		scr_conlines = 0; // none visible

	timescale = (host_timescale.value > 0) ? host_timescale.value : 1; // johnfitz -- timescale

	if (scr_conanim.value)
	{
		if (scr_conlines < scr_con_current)
		{
			// ericw -- (glheight/600.0) factor makes conspeed resolution independent, using 800x600 as a baseline
			scr_con_current -= scr_conspeed.value * (glheight / 600.0) * host_frametime / timescale; // johnfitz -- timescale
			if (scr_conlines > scr_con_current)
				scr_con_current = scr_conlines;
		}
		else if (scr_conlines > scr_con_current)
		{
			// ericw -- (glheight/600.0)
			scr_con_current += scr_conspeed.value * (glheight / 600.0) * host_frametime / timescale; // johnfitz -- timescale
			if (scr_conlines < scr_con_current)
				scr_con_current = scr_conlines;
		}
	}
	else
	{
		if (scr_conlines < scr_con_current)
			scr_con_current = scr_conlines;
		else if (scr_conlines > scr_con_current)
			scr_con_current = scr_conlines;
	}
}

/*
==================
SCR_DrawConsole
==================
*/
static void SCR_DrawConsole (cb_context_t *cbx)
{
	if (scr_con_current)
	{
		Con_DrawConsole (cbx, scr_con_current, true);
		clearconsole = 0;
	}
	else
	{
		if (key_dest == key_game || key_dest == key_message)
			Con_DrawNotify (cbx); // only draw notify in game
	}
}

//=============================================================================

/*
===============
SCR_BeginLoadingPlaque

================
*/
void SCR_BeginLoadingPlaque (void)
{
	S_StopAllSounds (true, false);

	if (cls.state == ca_dedicated)
		return;

	// Draw a clean loading frame and freeze screen updates until loading finishes.
	Con_ClearNotify ();
	SCR_CenterPrintClear ();

	// map/connect/load stop the demo loop before getting here, so this only stays set for the initial attract loads
	if (cls.demonum == -1)
		scr_drawstartuploading = false;

	scr_drawloading = true;
	SCR_UpdateScreen (false);
	scr_drawloading = false;
	scr_con_current = 0;

	scr_disabled_for_loading = true;
	scr_disabled_time = realtime;
}

/*
===============
SCR_EndStartupLoadingPlaque

================
*/
void SCR_EndStartupLoadingPlaque (void)
{
	scr_drawstartuploading = false;
}

/*
===============
SCR_EndLoadingPlaque

================
*/
void SCR_EndLoadingPlaque (void)
{
	scr_disabled_for_loading = false;
	Con_ClearNotify ();
}

//=============================================================================

const char *scr_notifystring;
qboolean	scr_drawdialog;

static void SCR_DrawNotifyString (cb_context_t *cbx)
{
	const char *start;
	int			l;
	int			j;
	int			x, y;

	GL_SetCanvas (cbx, CANVAS_MENU); // johnfitz

	start = scr_notifystring;

	y = 200 * 0.35; // johnfitz -- stretched overlays

	do
	{
		// scan the width of the line
		for (l = 0; start[l]; l++)
			if (start[l] == '\n')
				break;
		x = (320 - l * CHARACTER_SIZE) / 2; // johnfitz -- 320x200 coordinate system
		for (j = 0; j < l; j++, x += CHARACTER_SIZE)
			Draw_Character (cbx, x, y, start[j]);

		y += CHARACTER_SIZE;
		start += l;

		if (!*start)
			break;
		start++; // skip the \n
	} while (1);
}

/*
==================
SCR_ModalMessage

Displays a text string in the center of the screen and waits for a Y or N
keypress.
==================
*/
int SCR_ModalMessage (const char *text, float timeout) // johnfitz -- timeout
{
	double time1, time2; // johnfitz -- timeout
	int	   lastkey, lastchar;

	if (cls.state == ca_dedicated)
		return true;

	scr_notifystring = text;

	// draw a fresh screen
	scr_drawdialog = true;
	SCR_UpdateScreen (false);
	scr_drawdialog = false;

	S_ClearBuffer (); // so dma doesn't loop current sound

	time1 = Sys_DoubleTime () + timeout; // johnfitz -- timeout
	time2 = 0.0f;						 // johnfitz -- timeout

	Key_BeginInputGrab ();
	do
	{
		Sys_SendKeyEvents ();
		Key_GetGrabbedInput (&lastkey, &lastchar);
		Sys_Sleep (16);
		if (timeout)
			time2 = Sys_DoubleTime (); // johnfitz -- zero timeout means wait forever.
	} while (lastchar != 'y' && lastchar != 'Y' && lastchar != 'n' && lastchar != 'N' && lastkey != K_ESCAPE && lastkey != K_ABUTTON && lastkey != K_BBUTTON &&
			 lastkey != K_MOUSE2 && time2 <= time1);
	Key_EndInputGrab ();

	//	SCR_UpdateScreen (); //johnfitz -- commented out

	// johnfitz -- timeout
	if (time2 > time1)
		return false;
	// johnfitz

	return (lastchar == 'y' || lastchar == 'Y' || lastkey == K_ABUTTON);
}

//=============================================================================

// johnfitz -- deleted SCR_BringDownConsole

/*
==================
SCR_TileClear
johnfitz -- modified to use glwidth/glheight instead of vid.width/vid.height
		also fixed the dimentions of right and top panels
==================
*/
void SCR_TileClear (cb_context_t *cbx)
{
	if (r_refdef.vrect.x > 0 || r_refdef.vrect.y > 0)
		GL_SetCanvas (cbx, CANVAS_DEFAULT);

	if (r_refdef.vrect.x > 0)
	{
		// left
		Draw_TileClear (cbx, 0, 0, r_refdef.vrect.x, glheight - sb_lines);
		// right
		Draw_TileClear (cbx, r_refdef.vrect.x + r_refdef.vrect.width, 0, glwidth - r_refdef.vrect.x - r_refdef.vrect.width, glheight - sb_lines);
	}

	if (r_refdef.vrect.y > 0)
	{
		// top
		Draw_TileClear (cbx, r_refdef.vrect.x, 0, r_refdef.vrect.width, r_refdef.vrect.y);
		// bottom
		Draw_TileClear (
			cbx, r_refdef.vrect.x, r_refdef.vrect.y + r_refdef.vrect.height, r_refdef.vrect.width,
			glheight - r_refdef.vrect.y - r_refdef.vrect.height - sb_lines);
	}
}

/*
==================
SCR_DrawGUI
==================
*/
static void SCR_DrawGUI (void *unused)
{
	cb_context_t *cbx = vulkan_globals.secondary_cb_contexts[SCBX_GUI];
	GL_DrawSceneUpscale (cbx);

	GL_SetCanvas (cbx, CANVAS_DEFAULT);
	R_BindGraphicsPipeline (cbx, PIPELINE_BASIC_BLEND);

	// FIXME: only call this when needed
	R_BeginDebugUtilsLabel (cbx, "2D");
	SCR_TileClear (cbx);

	const qboolean cscqhud = (scr_style.value < 1.0f) && cl.qcvm.extfuncs.CSQC_DrawHud;

	if (cscqhud && setjmp (screen_error))
		PR_ClearProgs (&cl.qcvm);

	SDL_LockMutex (draw_qcvm_mutex);

	if (ModelEditor_IsActive ())
	{
		ModelEditor_Draw (cbx);
		if (key_dest == key_console)
			SCR_DrawConsole (cbx);
		if (key_dest == key_menu)
			M_Draw (cbx);
	}
	else if (Faceposer_IsActive ())
	{
		/* over the world, which is drawn as ever: no status bar, crosshair or pause */
		Faceposer_Draw (cbx);
		if (key_dest == key_console)
			SCR_DrawConsole (cbx);
		if (key_dest == key_menu)
			M_Draw (cbx);
	}
	else if (EditorUI_IsActive ())
	{
		EditorUI_Draw (cbx);
		if (key_dest == key_console)
			SCR_DrawConsole (cbx);
		if (key_dest == key_menu)
			M_Draw (cbx);
	}
	else if (scr_drawdialog) // new game confirm
	{
		if (con_forcedup)
			Draw_ConsoleBackground (cbx);
		else
			Sbar_Draw (cbx);
		Draw_FadeScreen (cbx);
		SCR_DrawNotifyString (cbx);
	}
	else if (scr_drawloading || (scr_drawstartuploading && cls.state == ca_disconnected)) // loading
	{
		SCR_DrawMenuLoading (cbx, scr_drawstartuploading);
	}
	else if (cl.intermission == 1 && key_dest == key_game) // end of level
	{
		Sbar_IntermissionOverlay (cbx);
	}
	else if (cl.intermission == 2 && key_dest == key_game) // end of episode
	{
		Sbar_FinaleOverlay (cbx);
		SCR_CheckDrawCenterString (cbx);
	}
	else
	{
		// While someone is talking to the player, the crosshair, the centre text and the status bar are out of the way.
		const qboolean talking = CL_Dialogue_Showing ();
		// The map of the level, while the scores key or +automap is held: over the game and under the status bar.
		const qboolean automap = CL_Automap_Showing ();
		if (automap)
			CL_Automap_Draw (cbx);
		if (!talking && !automap)
			SCR_DrawCrosshair (cbx); // johnfitz
		SCR_DrawNet (cbx);
		SCR_DrawTurtle (cbx);
		SCR_DrawPause (cbx);
		SCR_DrawSaving (cbx);
		if (!talking)
		{
			SCR_CheckDrawCenterString (cbx);
			Sbar_Draw (cbx);
		}
		CL_Prompt_Draw (cbx);	// an interactable's prompt, over it
		CL_Dialogue_Draw (cbx); // what is being said to the player, over the game and under the console
		Caption_Draw (cbx);		// the words of voice lines being heard, unless a talk shows them already
		SCR_DrawDevStats (cbx); // johnfitz
		SCR_DrawSpeed (cbx);
		SCR_DrawFPS (cbx); // johnfitz
		CL_Anim_DrawDebug (cbx); // animation graphs' states and weights, with animgraph_debug 1
		SCR_DrawSpeeds (cbx);
		SCR_DrawClock (cbx); // johnfitz
		SCR_DrawEdictInfo (cbx);
		SCR_DrawConsole (cbx);
		M_Draw (cbx);
	}

	SDL_UnlockMutex (draw_qcvm_mutex);
	R_EndDebugUtilsLabel (cbx);
}

/*
==================
SCR_SetupFrame
==================
*/
static void SCR_SetupFrame (void *unused)
{
	SCR_SetUpToDrawConsole ();
	V_SetupFrame ();
}

/*
==================
SCR_DrawDone
==================
*/
static void SCR_DrawDone (void *unused)
{
	if (scr_speeds.value)
		rs_cputime_us = (uint32_t)((Sys_DoubleTime () - rs_frame_starttime) * 1000000.0);
	// end_rendering depends on draw_done, so this can't lose a wait from the current frame
	rs_gpuwaittime_us = rs_gpuwaitaccum_us;
	rs_gpuwaitaccum_us = 0;
	r_framecount++;
}

/*
==================
SCR_UpdateScreen

This is called every frame, and can also be called explicitly to flush
text to the screen.

WARNING: be very careful calling this from elsewhere, because the refresh
needs almost the entire 256k of stack space!
==================
*/
void SCR_UpdateScreen (qboolean use_tasks)
{
	if (!scr_initialized || !con_initialized || in_update_screen)
		return; // not initialized yet

	if (Tasks_IsWorker ())
		return; // not safe

	in_update_screen = true;
	use_tasks = use_tasks && (Tasks_NumWorkers () > 1) && r_tasks.value && r_gpulightmapupdate.value;

	if (scr_disabled_for_loading)
	{
		if (realtime - scr_disabled_time > 60)
		{
			scr_disabled_for_loading = false;
			Con_Printf ("load failed.\n");
		}
		else
		{
			in_update_screen = false;
			return;
		}
	}

	if (vid.recalc_refdef)
		SCR_CalcRefdef ();

	// decide on the height of the console
	con_forcedup = !cl.worldmodel || cls.signon != SIGNONS;

	task_handle_t begin_rendering_task = INVALID_TASK_HANDLE;
	if (!GL_BeginRendering (use_tasks, &begin_rendering_task, &glwidth, &glheight))
	{
		in_update_screen = false;
		return;
	}

	// Nothing of this frame is drawn yet, and all of the frame before is: textures may change image here
	TexMgr_StreamFrame ();

	if (use_tasks)
	{
		if (prev_end_rendering_task != INVALID_TASK_HANDLE)
		{
			Task_AddDependency (prev_end_rendering_task, begin_rendering_task);
			prev_end_rendering_task = INVALID_TASK_HANDLE;
		}

		task_handle_t draw_done_task = Task_AllocateAndAssignFunc (SCR_DrawDone, NULL, 0);
		task_handle_t setup_frame_task = Task_AllocateAndAssignFunc (SCR_SetupFrame, NULL, 0);
		task_handle_t draw_gui_task = Task_AllocateAndAssignFunc (SCR_DrawGUI, NULL, 0);
		V_RenderView (use_tasks, begin_rendering_task, setup_frame_task, draw_done_task, draw_gui_task);
		task_handle_t end_rendering_task = GL_EndRendering (use_tasks, true);

		Task_AddDependency (begin_rendering_task, draw_gui_task);
		Task_AddDependency (setup_frame_task, draw_gui_task);
		Task_AddDependency (draw_gui_task, draw_done_task);
		Task_AddDependency (draw_done_task, end_rendering_task);

		task_handle_t tasks[] = {begin_rendering_task, setup_frame_task, draw_done_task, draw_gui_task, end_rendering_task};
		Tasks_Submit (sizeof (tasks) / sizeof (task_handle_t), tasks);

		while (!Task_Join (draw_done_task, 10))
			S_ExtraUpdate ();
		prev_end_rendering_task = end_rendering_task;
	}
	else
	{
		GL_SynchronizeEndRenderingTask ();
		SCR_SetupFrame (NULL);
		V_RenderView (use_tasks, INVALID_TASK_HANDLE, INVALID_TASK_HANDLE, INVALID_TASK_HANDLE, INVALID_TASK_HANDLE);
		S_ExtraUpdate ();
		SCR_DrawGUI (NULL);
		SCR_DrawDone (NULL);
		GL_EndRendering (false, true);
	}

	in_update_screen = false;
}
