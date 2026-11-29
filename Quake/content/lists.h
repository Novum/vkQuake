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

#ifndef VKQUAKE_CONTENT_H
#define VKQUAKE_CONTENT_H

#include "core/q_stdinc.h"

typedef struct filelist_item_s
{
	char					name[MAX_QPATH];
	struct filelist_item_s *next;
} filelist_item_t;

extern filelist_item_t *modlist;
extern filelist_item_t *extralevels;
extern filelist_item_t *demolist;
extern filelist_item_t *savelist;
extern filelist_item_t *skylist;

typedef enum
{
	MAPTYPE_CUSTOM_MOD_START,
	MAPTYPE_CUSTOM_MOD_LEVEL,
	MAPTYPE_CUSTOM_MOD_END,
	MAPTYPE_CUSTOM_MOD_DM,

	MAPTYPE_MOD_START,
	MAPTYPE_MOD_LEVEL,
	MAPTYPE_MOD_END,
	MAPTYPE_MOD_DM,

	MAPTYPE_CUSTOM_ID_START,
	MAPTYPE_CUSTOM_ID_LEVEL,
	MAPTYPE_CUSTOM_ID_END,
	MAPTYPE_CUSTOM_ID_DM,

	MAPTYPE_ID_START,
	MAPTYPE_ID_EP1_LEVEL,
	MAPTYPE_ID_EP2_LEVEL,
	MAPTYPE_ID_EP3_LEVEL,
	MAPTYPE_ID_EP4_LEVEL,
	MAPTYPE_ID_END,
	MAPTYPE_ID_DM,
	MAPTYPE_ID_LEVEL,

	MAPTYPE_BMODEL,

	MAPTYPE_COUNT,
} maptype_t;

maptype_t		 ExtraMaps_GetType (const filelist_item_t *item);
qboolean		 ExtraMaps_IsStart (maptype_t type);
const char		*ExtraMaps_GetMessage (const filelist_item_t *item);
filelist_item_t *ExtraMaps_NextLevel (int *index);
qboolean		 ExtraMaps_Match (const filelist_item_t *item, const char *substr);

// friendly display name for a mod list entry (only valid for modlist items), NULL if unknown
const char *Modlist_GetFullName (const filelist_item_t *item);

void ExtraMaps_Init (void);
void Modlist_Init (void);
void DemoList_Init (void);
void SaveList_Init (void);
void SkyList_Init (void);

void ExtraMaps_NewGame (void);
void ExtraMaps_Clear (void);
void ExtraMaps_ShutDown (void);
void DemoList_Rebuild (void);
void SaveList_Rebuild (void);
void SkyList_Rebuild (void);

void Content_InitCommands (void);
void SaveList_Add (const char *name);

#endif
