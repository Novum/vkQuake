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

#ifndef VKQUAKE_MENU_MAPS_H
#define VKQUAKE_MENU_MAPS_H

#include "core/q_stdinc.h"

typedef struct cb_context_s cb_context_t;

void	 M_Menu_Maps_f (void);
void	 M_Menu_Maps_Cmd_f (void);
void	 M_Maps_Draw (cb_context_t *cbx);
void	 M_Maps_Key (int key);
void	 M_Maps_Char (int key);
qboolean M_Maps_TextEntry (void);

#endif
