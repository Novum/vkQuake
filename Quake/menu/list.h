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

#ifndef VKQUAKE_MENU_LIST_H
#define VKQUAKE_MENU_LIST_H

#include "core/q_stdinc.h"

typedef struct cb_context_s cb_context_t;

typedef struct
{
	int x, top, cols, rows, namecols;
} menulistlayout_t;

typedef struct
{
	double scroll_time;
	double scroll_wait_time;
} menuticker_t;

qboolean M_ListLayout (menulistlayout_t *layout);
void	 M_PrintWhite (cb_context_t *cbx, int cx, int cy, const char *str);
void	 M_PrintSubstring (cb_context_t *cbx, int x, int y, const char *text, int numchars, qboolean color);
void	 M_PrintDotFill (cb_context_t *cbx, int x, int y, const char *text, int cols, qboolean color);
int		 M_PrintWordWrap (cb_context_t *cbx, int x, int y, const char *text, int width, int height, qboolean color);
void	 M_DrawTextBox (cb_context_t *cbx, int x, int y, int width, int lines);
void	 M_DrawScrollbar (cb_context_t *cbx, int x, int y, float value, float size);
void	 M_DrawProgressBar (cb_context_t *cbx, int x, int y, int cols, float value);
void	 M_DrawQuakeBar (cb_context_t *cbx, int x, int y, int cols);
int		 M_ButtonWidth (const char *text);
qboolean M_Mouse_InButton (int x, int y, const char *text);
void	 M_DrawButton (cb_context_t *cbx, int x, int y, const char *text, int *cursor, int index);
void	 M_Ticker_Init (menuticker_t *ticker);
void	 M_Ticker_Update (menuticker_t *ticker);
qboolean M_Ticker_Key (menuticker_t *ticker, int key);
void	 M_PrintScroll (cb_context_t *cbx, int x, int y, int maxwidth, const char *str, double time, qboolean color);
int		 M_ListMouseY (const menulistlayout_t *layout);
qboolean M_ListHover (int *cursor, int row, qboolean selectable);
qboolean M_DragListScrollbar (int overflow, int *scroll);

#endif
