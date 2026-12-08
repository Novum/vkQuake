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

#include "quakedef.h"
#include "q_ctype.h"
#include "sv_dialogue.h"
#include "sv_carry.h"
#include "cl_anim.h"
#include "sv_character.h"
#include "json.h"
#include <sys/stat.h>
#ifndef _WIN32
#include <dirent.h>
#else
#include <windows.h>
#endif

extern cvar_t pausable;
extern cvar_t nomonsters;
extern cvar_t autoload;
extern cvar_t autofastload;
extern cvar_t cl_topcolor;
extern cvar_t cl_bottomcolor;

int current_skill;

void Mod_Print (void);

#define MIN_BSP_MAP_SIZE (32 * 1024)

/*
==================
Host_Quit_f
==================
*/
void Host_Quit_f (void)
{
	if (key_dest != key_console && cls.state != ca_dedicated)
	{
		M_Menu_Quit_f ();
		return;
	}
	CL_Disconnect ();
	Host_ShutdownServer (false);

	Sys_Quit ();
}

//==============================================================================
// johnfitz -- extramaps management
//==============================================================================

/*
==================
FileList_AddEx

Like FileList_Add, but allocates extrabytes of zeroed payload behind the
item and returns it (also when the name was already in the list)
==================
*/
static filelist_item_t *FileList_AddEx (const char *name, size_t extrabytes, filelist_item_t **list)
{
	filelist_item_t *item, *cursor, *prev;

	// return existing entry for duplicates
	for (item = *list; item; item = item->next)
	{
		if (!strcmp (name, item->name))
			return item;
	}

	item = (filelist_item_t *)Mem_Alloc (sizeof (filelist_item_t) + extrabytes);
	q_strlcpy (item->name, name, sizeof (item->name));

	// insert each entry in alphabetical order
	if (*list == NULL || q_strcasecmp (item->name, (*list)->name) < 0) // insert at front
	{
		item->next = *list;
		*list = item;
	}
	else // insert later
	{
		prev = *list;
		cursor = (*list)->next;
		while (cursor && (q_strcasecmp (item->name, cursor->name) > 0))
		{
			prev = cursor;
			cursor = cursor->next;
		}
		item->next = prev->next;
		prev->next = item;
	}

	return item;
}

/*
==================
FileList_Add
==================
*/
static void FileList_Add (const char *name, filelist_item_t **list)
{
	FileList_AddEx (name, 0, list);
}

static void FileList_Clear (filelist_item_t **list)
{
	filelist_item_t *blah;

	while (*list)
	{
		blah = (*list)->next;
		Mem_Free (*list);
		*list = blah;
	}
}

static void FileList_Init (char *path, char *ext, filelist_item_t **list)
{
	char		  filestring[MAX_OSPATH];
	char		  filename[32];
	findfile_t	 *find;
	searchpath_t *search;
	searchpath_t  legacy_saves;
	qboolean	  have_legacy_saves = !strcmp (ext, "sav") && COM_GetLegacySaveDir (legacy_saves.filename, sizeof (legacy_saves.filename));

	legacy_saves.next = com_searchpaths;

	for (search = have_legacy_saves ? &legacy_saves : com_searchpaths; search; search = search->next)
	{
		if (*search->filename) // directory
		{
			q_snprintf (filestring, sizeof (filestring), "%s/%s", search->filename, path);
			for (find = Sys_FindFirst (filestring, ext); find; find = Sys_FindNext (find))
			{
				if (find->attribs & FA_DIRECTORY)
					continue;
				COM_StripExtension (find->name, filename, sizeof (filename));
				FileList_Add (filename, list);
			}
			if (!strcmp (ext, "sav") && search != &legacy_saves) // legacy saves, then only the active game directory
				break;
		}
	}
}

/*
==================
RightPad
==================
*/
static const char *RightPad (const char *str, size_t minlen, char c)
{
	static char buf[1024];
	size_t		len = strlen (str);

	minlen = q_min (minlen, sizeof (buf) - 1);
	if (len >= minlen)
		return str;

	memcpy (buf, str, len);
	for (; len < minlen; len++)
		buf[len] = c;
	buf[len] = '\0';

	return buf;
}

filelist_item_t			*extralevels;
static filelist_item_t **extralevels_sorted;
static size_t			 maxlevelnamelen;

static SDL_Thread	  *extralevels_parsing_thread;
static atomic_uint32_t extralevels_cancel_parsing;

/*
==================
ExtraMaps_Categorize
==================
*/
static maptype_t ExtraMaps_Categorize (const char *name, const searchpath_t *source)
{
	size_t	  len = strlen (name);
	maptype_t base;
	qboolean  is_start, is_end, is_dm;

	if (!source)
	{
		switch (name[0])
		{
		case 'd':
			if (name[1] == 'm')
				return MAPTYPE_ID_DM;
			break;
		case 's':
			if (!strcmp (name + 1, "tart"))
				return MAPTYPE_ID_START;
			break;
		case 'e':
			if (name[1] >= '1' && name[1] <= '4')
				return MAPTYPE_ID_EP1_LEVEL + (name[1] - '1');
			if (!strcmp (name + 1, "nd"))
				return MAPTYPE_ID_END;
			break;
		default:
			break;
		}
		return MAPTYPE_ID_LEVEL;
	}

	is_start = (len >= 5 && (!memcmp (name + len - 5, "start", 5) || !memcmp (name, "start", 5) || !memcmp (name + len - 5, "intro", 5)));
	is_end = (len >= 3 && !memcmp (name + len - 3, "end", 3));
	while (len > 0 && (unsigned int)(name[len - 1] - '0') <= 9)
		len--;
	is_dm = (len >= 2 && !memcmp (name + len - 2, "dm", 2));

	if (source->path_id != com_searchpaths->path_id)
	{
		if (is_start)
			return MAPTYPE_CUSTOM_ID_START;
		if (is_end)
			return MAPTYPE_CUSTOM_ID_END;
		if (is_dm)
			return MAPTYPE_CUSTOM_ID_DM;
		return MAPTYPE_CUSTOM_ID_LEVEL;
	}

	base = *source->filename ? MAPTYPE_CUSTOM_MOD_START : MAPTYPE_MOD_START;
	if (is_start)
		return base + MAPTYPE_CUSTOM_MOD_START;
	if (is_end)
		return base + MAPTYPE_CUSTOM_MOD_END;
	if (is_dm)
		return base + MAPTYPE_CUSTOM_MOD_DM;
	return base + MAPTYPE_CUSTOM_MOD_LEVEL;
}

typedef struct levelinfo_s
{
	atomic_uint32_t type;
	atomic_ptr_t	message;
} levelinfo_t;

/*
==================
ExtraMaps_GetInfo
==================
*/
static const levelinfo_t *ExtraMaps_GetInfo (const filelist_item_t *item)
{
	return (const levelinfo_t *)(item + 1);
}

/*
==================
ExtraMaps_GetType
==================
*/
maptype_t ExtraMaps_GetType (const filelist_item_t *item)
{
	const levelinfo_t *info = ExtraMaps_GetInfo (item);
	return Atomic_LoadUInt32 ((atomic_uint32_t *)&info->type);
}

/*
==================
ExtraMaps_GetMessage
==================
*/
const char *ExtraMaps_GetMessage (const filelist_item_t *item)
{
	const levelinfo_t *info = ExtraMaps_GetInfo (item);
	return (const char *)Atomic_LoadPtr ((atomic_ptr_t *)&info->message);
}

/*
==================
ExtraMaps_IsStart
==================
*/
qboolean ExtraMaps_IsStart (maptype_t type)
{
	return type == MAPTYPE_CUSTOM_MOD_START || type == MAPTYPE_MOD_START || type == MAPTYPE_CUSTOM_ID_START || type == MAPTYPE_ID_START;
}

/*
==================
ExtraMaps_NextLevel

Iterates the playable levels in display order; start with *index = 0.
==================
*/
filelist_item_t *ExtraMaps_NextLevel (int *index)
{
	filelist_item_t *item;

	if (!extralevels_sorted)
		return NULL;

	// the description parser can turn entries into MAPTYPE_BMODEL after sorting
	while ((item = extralevels_sorted[*index]) != NULL)
	{
		++*index;
		if (ExtraMaps_GetType (item) < MAPTYPE_BMODEL)
			return item;
	}

	return NULL;
}

/*
==================
ExtraMaps_Match
==================
*/
qboolean ExtraMaps_Match (const filelist_item_t *item, const char *substr)
{
	const char *message;

	if (!substr || !*substr || q_strcasestr (item->name, substr))
		return true;

	message = ExtraMaps_GetMessage (item);
	return message && q_strcasestr (message, substr);
}

/*
==================
ExtraMaps_Sort
==================
*/
static void ExtraMaps_Sort (void)
{
	int				 counts[MAPTYPE_COUNT];
	int				 i, sum;
	filelist_item_t *item;

	memset (counts, 0, sizeof (counts));
	for (item = extralevels; item; item = item->next)
		counts[ExtraMaps_GetType (item)]++;

	for (i = sum = 0; i < MAPTYPE_COUNT; i++)
	{
		int tmp = counts[i];
		counts[i] = sum;
		sum += tmp;
	}
	sum++; // NULL terminator

	extralevels_sorted = (filelist_item_t **)Mem_Realloc (extralevels_sorted, sizeof (*extralevels_sorted) * sum);

	for (item = extralevels; item; item = item->next)
		extralevels_sorted[counts[ExtraMaps_GetType (item)]++] = item;
	extralevels_sorted[sum - 1] = NULL;
}

/*
==================
ExtraMaps_Add
==================
*/
static void ExtraMaps_Add (const char *name, const searchpath_t *source)
{
	filelist_item_t *item;
	levelinfo_t		*info;

	// ignore duplicates so the first (highest priority) searchpath determines the type
	for (item = extralevels; item; item = item->next)
		if (!strcmp (name, item->name))
			return;

	item = FileList_AddEx (name, sizeof (levelinfo_t), &extralevels);
	info = (levelinfo_t *)(item + 1);
	Atomic_StoreUInt32 (&info->type, ExtraMaps_Categorize (name, source));
	maxlevelnamelen = q_max (maxlevelnamelen, strlen (name));
}

/*
==================
ExtraMaps_ParseDescriptions
==================
*/
static int ExtraMaps_ParseDescriptions (void *unused)
{
	char buf[1024];
	int	 i;

	for (i = 0; extralevels_sorted[i]; i++)
	{
		filelist_item_t *item = extralevels_sorted[i];
		levelinfo_t		*info = (levelinfo_t *)(item + 1);
		char			*message = NULL;

		if (Atomic_LoadUInt32 (&extralevels_cancel_parsing))
			return 1;

		if (!Mod_LoadMapDescription (buf, sizeof (buf), item->name))
			Atomic_StoreUInt32 (&info->type, MAPTYPE_BMODEL);
		if (buf[0])
		{
			message = (char *)Mem_Alloc (strlen (buf) + 1);
			strcpy (message, buf);
		}
		Atomic_StorePtr (&info->message, message ? message : (char *)"");
	}

	return 0;
}

/*
==================
ExtraMaps_WaitForParsingThread
==================
*/
static void ExtraMaps_WaitForParsingThread (void)
{
	if (extralevels_parsing_thread)
	{
		SDL_WaitThread (extralevels_parsing_thread, NULL);
		extralevels_parsing_thread = NULL;
		Atomic_StoreUInt32 (&extralevels_cancel_parsing, 0);
	}
}

/*
==================
ExtraMaps_Init
==================
*/
void ExtraMaps_Init (void)
{
	char		  mapname[32];
	char		  ignorepakdir[32];
	searchpath_t *search;
	pack_t		 *pak;
	int			  i;

	// we don't want the maps in the id1 pakfiles to be
	// categorized as custom levels
	q_snprintf (ignorepakdir, sizeof (ignorepakdir), "/%s/", GAMENAME);

	for (search = com_searchpaths; search; search = search->next)
	{
		if (*search->filename) // directory
		{
			char		dir[MAX_OSPATH];
			findfile_t *find;

			q_snprintf (dir, sizeof (dir), "%s/maps", search->filename);
			for (find = Sys_FindFirst (dir, "bsp"); find; find = Sys_FindNext (find))
			{
				if (find->attribs & FA_DIRECTORY)
					continue;
				COM_StripExtension (find->name, mapname, sizeof (mapname));
				ExtraMaps_Add (mapname, search);
			}
		}
		else // pakfile
		{
			qboolean isbase = (strstr (search->pack->filename, ignorepakdir) != NULL);
			for (i = 0, pak = search->pack; i < pak->numfiles; i++)
			{
				if (pak->files[i].filelen > MIN_BSP_MAP_SIZE &&	 // don't list files under 32k (ammo boxes etc)
					!strncmp (pak->files[i].name, "maps/", 5) && // don't list files outside of maps/
					!strchr (pak->files[i].name + 5, '/') &&	 // don't list files in subdirectories
					!strcmp (COM_FileGetExtension (pak->files[i].name), "bsp"))
				{
					COM_StripExtension (pak->files[i].name + 5, mapname, sizeof (mapname));
					ExtraMaps_Add (mapname, isbase ? NULL : search);
				}
			}
		}
	}

	ExtraMaps_Sort ();

	Atomic_StoreUInt32 (&extralevels_cancel_parsing, 0);
	extralevels_parsing_thread = SDL_CreateThread (ExtraMaps_ParseDescriptions, "Map parser", NULL);
}

/*
==================
ExtraMaps_Clear
==================
*/
void ExtraMaps_Clear (void)
{
	filelist_item_t *item;

	Atomic_StoreUInt32 (&extralevels_cancel_parsing, 1);
	ExtraMaps_WaitForParsingThread ();

	maxlevelnamelen = 0;
	for (item = extralevels; item; item = item->next)
	{
		levelinfo_t *info = (levelinfo_t *)(item + 1);
		char		*message = (char *)Atomic_LoadPtr (&info->message);
		if (message && *message)
			Mem_Free (message);
	}

	FileList_Clear (&extralevels);
}

/*
==================
ExtraMaps_ShutDown
==================
*/
void ExtraMaps_ShutDown (void)
{
	ExtraMaps_Clear ();
}

void ExtraMaps_NewGame (void)
{
	ExtraMaps_Clear ();
	ExtraMaps_Init ();
}

/*
==================
Host_Maps_f
==================
*/
static void Host_Maps_f (void)
{
	int				 i, j;
	filelist_item_t *item;
	const char		*desc;
	const char		*substr = Cmd_Argc () >= 2 ? Cmd_Argv (1) : NULL;
	char			 buf[256], buf2[256];
	char			 padchar = '.' - 0x80; // same bits as ('.' | 0x80) without truncating a constant
	size_t			 ofsdesc = maxlevelnamelen + 2;

	for (j = 0, i = 0; (item = ExtraMaps_NextLevel (&j)) != NULL;)
	{
		if (!ExtraMaps_Match (item, substr))
			continue;
		desc = ExtraMaps_GetMessage (item);
		if (!desc)
			desc = "";
		if (substr && *substr)
		{
			const char *tinted_name = COM_TintSubstring (item->name, substr, buf, sizeof (buf));
			const char *tinted_desc = COM_TintSubstring (desc, substr, buf2, sizeof (buf2));
			if (*desc)
				Con_SafePrintf ("   %s%c%s\n", RightPad (tinted_name, ofsdesc, padchar), padchar, tinted_desc);
			else
				Con_SafePrintf ("   %s\n", tinted_name);
		}
		else
		{
			if (*desc)
				Con_SafePrintf ("   %s%c%s\n", RightPad (item->name, ofsdesc, padchar), padchar, desc);
			else
				Con_SafePrintf ("   %s\n", item->name);
		}
		i++;
	}

	if (substr && *substr)
	{
		if (i)
			Con_SafePrintf ("%i map%s containing \"%s\"\n", i, i == 1 ? "" : "s", substr);
		else
			Con_SafePrintf ("no maps found containing \"%s\"\n", substr);
	}
	else
	{
		if (i)
			Con_SafePrintf ("%i map%s\n", i, i == 1 ? "" : "s");
		else
			Con_SafePrintf ("no maps found\n");
	}
}

//==============================================================================
// johnfitz -- modlist management
//==============================================================================

filelist_item_t *modlist;

typedef struct modinfo_s
{
	char full_name[64]; // friendly display name, empty if unknown
} modinfo_t;

// friendly names for well-known game dirs without metadata of their own (from Ironwail)
// clang-format off
static const char *const knownmods[][2] = {
	{"id1",			"Quake"},
	{"hipnotic",	"Scourge of Armagon"},
	{"rogue",		"Dissolution of Eternity"},
	{"dopa",		"Dimension of the Past"},
	{"mg1",			"Dimension of the Machine"},
	{"mg3",			"Dawn of the Machine"},
	{"q64",			"Quake (Nintendo 64)"},
	{"ctf",			"Capture The Flag"},
	{"udob",		"Underdark Overbright"},
	{"ad",			"Arcane Dimensions"},
	{"alk",			"Alkaline"},
};
// clang-format on

/*
==================
Modlist_GetFullName

Returns the friendly display name for a mod list entry, or NULL
==================
*/
const char *Modlist_GetFullName (const filelist_item_t *item)
{
	const modinfo_t *info = (const modinfo_t *)(item + 1);
	size_t			 i;

	if (info->full_name[0])
	{
		// the rerelease mapdb.json uses localization keys like $m_quake; resolve
		// them here since the loc files aren't loaded yet when the list is built
		if (info->full_name[0] == '$')
		{
			const char *value = LOC_GetRawString (info->full_name);
			if (value)
				return value;
		}
		else
			return info->full_name;
	}
	for (i = 0; i < countof (knownmods); i++)
		if (!q_strcasecmp (item->name, knownmods[i][0]))
			return knownmods[i][1];
	return NULL;
}

/*
==================
Modlist_SetNameFromMapDB

Takes the display name from a mapdb.json episode list (from Ironwail).
Base files describe several episodes, so the dir has to match; the same
goes for Copper to avoid naming every Copper-based mod "Underdark
Overbright" when it ships Copper's mapdb.json unmodified.
==================
*/
static void Modlist_SetNameFromMapDB (modinfo_t *info, const char *mapdb, const char *name, qboolean is_base)
{
	json_t *json = JSON_Parse (mapdb);
	if (!json)
		return;

	const jsonentry_t *episodes = JSON_Find (json->root, "episodes", JSON_ARRAY);
	if (episodes)
	{
		const jsonentry_t *entry;
		for (entry = episodes->firstchild; entry; entry = entry->next)
		{
			const char *mod_name = JSON_FindString (entry, "name");
			const char *mod_dir = JSON_FindString (entry, "dir");
			if (!mod_name || !mod_dir)
				continue;
			if ((is_base || !q_strcasecmp (mod_dir, "copper")) && q_strcasecmp (mod_dir, name) != 0)
				continue;
			q_strlcpy (info->full_name, mod_name, sizeof (info->full_name));
			break;
		}
	}
	JSON_Free (json);
}

static void Modlist_Add (const char *base, const char *name)
{
	if ((strlen (name) == 3) && (q_tolower (name[0]) == 'i') && (q_tolower (name[1]) == 'd') && (name[2] == '1'))
		return;
	if (COM_ModForbiddenChars (name))
		return;
	char path[MAX_OSPATH];
	q_snprintf (path, sizeof (path), "%s/%s/pak0.pak", base, name);
	if (Sys_FileType (path) != FS_ENT_FILE)
	{
		q_snprintf (path, sizeof (path), "%s/%s/progs.dat", base, name);
		if (Sys_FileType (path) != FS_ENT_FILE)
		{
			q_snprintf (path, sizeof (path), "%s/%s/csprogs.dat", base, name);
			if (Sys_FileType (path) != FS_ENT_FILE)
			{
				q_snprintf (path, sizeof (path), "%s/%s/maps", base, name);
				if (Sys_FileType (path) != FS_ENT_DIRECTORY)
					return;
			}
		}
	}

	filelist_item_t *item = FileList_AddEx (name, sizeof (modinfo_t), &modlist);
	modinfo_t		*info = (modinfo_t *)(item + 1);

	// use the first non-empty line of a descript.ion file in the mod dir as display name
	if (!info->full_name[0])
	{
		q_snprintf (path, sizeof (path), "%s/%s/descript.ion", base, name);
		char *buf = (char *)COM_LoadMallocFile_TextMode_OSPath (path, NULL);
		if (buf)
		{
			char *description = buf;
			while (q_isspace (*description))
				++description;
			char *end = strchr (description, '\n');
			if (end)
				*end = '\0';
			q_strlcpy (info->full_name, q_strtrim (description), sizeof (info->full_name));
			Mem_Free (buf);
		}
	}

	// otherwise try a loose mapdb.json in the mod dir (Kex add-ons ship one)
	if (!info->full_name[0])
	{
		q_snprintf (path, sizeof (path), "%s/%s/mapdb.json", base, name);
		char *mapdb = (char *)COM_LoadMallocFile_TextMode_OSPath (path, NULL);
		if (mapdb)
		{
			Modlist_SetNameFromMapDB (info, mapdb, name, false);
			Mem_Free (mapdb);
		}
	}
}

static void Modlist_AddRoot (const char *base)
{
	findfile_t *find;

	for (find = Sys_FindFirst (base, NULL); find; find = Sys_FindNext (find))
	{
		if (!(find->attribs & FA_DIRECTORY))
			continue;
		if (!strcmp (find->name, ".") || !strcmp (find->name, ".."))
			continue;
		if (!q_strcasecmp (COM_FileGetExtension (find->name), "app")) // skip .app bundles on macOS
			continue;
		Modlist_Add (base, find->name);
	}
}

/*
==================
Modlist_LoadAddonsJSON

The official rerelease client keeps a catalog of the add-ons it has
downloaded in an addons.json next to them; use it for display names
(their mapdb.json sits inside the pak where the loose-file scan can't see it)
==================
*/
static void Modlist_LoadAddonsJSON (const char *base)
{
	char  path[MAX_OSPATH];
	char *text;

	if ((size_t)q_snprintf (path, sizeof (path), "%s/addons.json", base) >= sizeof (path))
		return;
	text = (char *)COM_LoadMallocFile_TextMode_OSPath (path, NULL);
	if (!text)
		return;

	json_t *json = JSON_Parse (text);
	Mem_Free (text);
	if (!json)
		return;

	const jsonentry_t *addons = JSON_Find (json->root, "addons", JSON_ARRAY);
	if (addons)
	{
		const jsonentry_t *entry;
		for (entry = addons->firstchild; entry; entry = entry->next)
		{
			const char		*gamedir = JSON_FindString (entry, "gamedir");
			const char		*name = JSON_FindString (entry, "name");
			filelist_item_t *item;
			if (!gamedir || !name)
				continue;
			for (item = modlist; item; item = item->next)
			{
				if (!q_strcasecmp (item->name, gamedir))
				{
					modinfo_t *info = (modinfo_t *)(item + 1);
					if (!info->full_name[0])
						q_strlcpy (info->full_name, name, sizeof (info->full_name));
					break;
				}
			}
		}
	}
	JSON_Free (json);
}

void Modlist_Init (void)
{
	filelist_item_t *item;
	unsigned int	 path_id;
	char			*mapdb;
	int				 i;

	for (i = 0; i < com_numbasedirs; i++)
		Modlist_AddRoot (com_basedirs[i]);

	// names from the official client's download catalog
	for (i = 0; i < com_numbasedirs; i++)
		Modlist_LoadAddonsJSON (com_basedirs[i]);

	// the rerelease describes its bundled episodes (hipnotic, rogue, dopa, mg1)
	// in a single mapdb.json inside id1, so look that one up through the searchpath
	mapdb = (char *)COM_LoadFile ("mapdb.json", &path_id);
	if (mapdb)
	{
		// base = the id1 group; only a mapdb.json from an active mod on top of it
		// may name entries without a dir match (e.g. a renamed mod dir)
		qboolean is_base = !com_base_searchpaths || path_id <= com_base_searchpaths->path_id;
		for (item = modlist; item; item = item->next)
		{
			modinfo_t *info = (modinfo_t *)(item + 1);
			if (!info->full_name[0])
				Modlist_SetNameFromMapDB (info, mapdb, item->name, is_base);
		}
		Mem_Free (mapdb);
	}
}

//==============================================================================
// ericw -- demo list management
//==============================================================================

filelist_item_t *demolist;

static void DemoList_Clear (void)
{
	FileList_Clear (&demolist);
}

void DemoList_Rebuild (void)
{
	DemoList_Clear ();
	DemoList_Init ();
}

void DemoList_Init (void)
{
	FileList_Init ("", "dem", &demolist);
}

//==============================================================================
// savegame list management
//==============================================================================

filelist_item_t *savelist;

static void SaveList_Clear (void)
{
	FileList_Clear (&savelist);
}

void SaveList_Rebuild (void)
{
	SaveList_Clear ();
	SaveList_Init ();
}

void SaveList_Init (void)
{
	char		dirname[MAX_OSPATH];
	char		filename[MAX_QPATH];
	char		savename[MAX_QPATH];
	findfile_t *find;

	FileList_Init ("", "sav", &savelist);

	if ((size_t)q_snprintf (dirname, sizeof (dirname), "%s/autosave", com_gamedir) < sizeof (dirname))
	{
		for (find = Sys_FindFirst (dirname, "sav"); find; find = Sys_FindNext (find))
		{
			if (find->attribs & FA_DIRECTORY)
				continue;
			COM_StripExtension (find->name, filename, sizeof (filename));
			if ((size_t)q_snprintf (savename, sizeof (savename), "autosave/%s", filename) < sizeof (savename))
				FileList_Add (savename, &savelist);
		}
	}
}

//==============================================================================
// sky list management
//==============================================================================

filelist_item_t *skylist;

static void SkyList_Clear (void)
{
	FileList_Clear (&skylist);
}

void SkyList_Rebuild (void)
{
	SkyList_Clear ();
	SkyList_Init ();
}

static void SkyList_AddFile (const char *path)
{
	static const char *const suffixes[] = {"up", "cube"}; // Sky_LoadSkyBox accepts six faces or a single cubemap image
	const char				 prefix[] = "gfx/env/";
	char					 skyname[MAX_QPATH];
	size_t					 len;
	int						 i;

	// pak files are passed in without any path filtering
	if (q_strncasecmp (path, prefix, sizeof (prefix) - 1) != 0)
		return;
	path += sizeof (prefix) - 1;

	if (!Image_IsSupportedExtension (COM_FileGetExtension (path)))
		return;

	COM_StripExtension (path, skyname, sizeof (skyname));
	len = strlen (skyname);
	for (i = 0; i < (int)countof (suffixes); i++)
	{
		size_t suffixlen = strlen (suffixes[i]);
		if (len > suffixlen && !q_strcasecmp (skyname + len - suffixlen, suffixes[i]))
		{
			skyname[len - suffixlen] = '\0';
			FileList_Add (skyname, &skylist);
			return;
		}
	}
}

static void SkyList_AddDirRec (const char *root, const char *relpath)
{
	findfile_t *find;
	char		child[MAX_OSPATH];
	char		fullpath[MAX_OSPATH];

	q_snprintf (fullpath, sizeof (fullpath), "%s/%s", root, relpath);
	for (find = Sys_FindFirst (fullpath, NULL); find; find = Sys_FindNext (find))
	{
		q_snprintf (child, sizeof (child), "%s/%s", relpath, find->name);
		if (find->attribs & FA_DIRECTORY)
		{
			if (find->name[0] == '.')
				continue;
			SkyList_AddDirRec (root, child);
			continue;
		}
		SkyList_AddFile (child);
	}
}

void SkyList_Init (void)
{
	searchpath_t *search;
	pack_t		 *pak;
	int			  i;

	for (search = com_searchpaths; search; search = search->next)
	{
		if (*search->filename) // directory
			SkyList_AddDirRec (search->filename, "gfx/env");
		else // pakfile
			for (i = 0, pak = search->pack; i < pak->numfiles; i++)
				SkyList_AddFile (pak->files[i].name);
	}
}

/*
==================
Host_Skies_f

list all potential skies
==================
*/
static void Host_Skies_f (void)
{
	int				 i;
	filelist_item_t *item;
	const char		*substr = Cmd_Argc () >= 2 ? Cmd_Argv (1) : NULL;
	char			 buf[256];

	for (item = skylist, i = 0; item; item = item->next)
	{
		if (substr && *substr)
		{
			if (!q_strcasestr (item->name, substr))
				continue;
			Con_SafePrintf ("   %s\n", COM_TintSubstring (item->name, substr, buf, sizeof (buf)));
		}
		else
			Con_SafePrintf ("   %s\n", item->name);
		i++;
	}

	if (substr && *substr)
	{
		if (i)
			Con_SafePrintf ("%i %s containing \"%s\"\n", i, i == 1 ? "sky" : "skies", substr);
		else
			Con_SafePrintf ("no skies found containing \"%s\"\n", substr);
	}
	else
	{
		if (i)
			Con_SafePrintf ("%i %s\n", i, i == 1 ? "sky" : "skies");
		else
			Con_SafePrintf ("no skies found\n");
	}
}

/*
==================
Host_Mods_f -- johnfitz

list all potential mod directories (contain either a pak file or a progs.dat)
==================
*/
static void Host_Mods_f (void)
{
	int				 i;
	filelist_item_t *mod;

	for (mod = modlist, i = 0; mod; mod = mod->next, i++)
		Con_SafePrintf ("   %s\n", mod->name);

	if (i)
		Con_SafePrintf ("%i mod(s)\n", i);
	else
		Con_SafePrintf ("no mods found\n");
}

//==============================================================================

/*
=============
Host_Mapname_f -- johnfitz
=============
*/
static void Host_Mapname_f (void)
{
	if (sv.active)
	{
		Con_Printf ("\"mapname\" is \"%s\"\n", sv.name);
		return;
	}

	if (cls.state == ca_connected)
	{
		Con_Printf ("\"mapname\" is \"%s\"\n", cl.mapname);
		return;
	}

	Con_Printf ("no map loaded\n");
}

/*
==================
Host_Status_f
==================
*/
static void Host_Status_f (void)
{
	void (*print_fn) (const char *fmt, ...) FUNCP_PRINTF (1, 2);

	client_t *client;
	int		  seconds;
	int		  minutes;
	int		  hours = 0;
	int		  j, i;

	qhostaddr_t addresses[32];
	int			numaddresses;

	if (cmd_source != src_client)
	{
		if (!sv.active)
		{
			Cmd_ForwardToServer ();
			return;
		}
		print_fn = Con_Printf;
	}
	else
		print_fn = SV_ClientPrintf;

	print_fn ("host:    %s\n", Cvar_VariableString ("hostname"));
	print_fn ("version: " ENGINE_NAME_AND_VER "\n");

	numaddresses = NET_ListAddresses (addresses, countof (addresses));
	for (i = 0; i < numaddresses; i++)
	{
		if (*addresses[i] == '[')
			print_fn ("ipv6:    %s\n", addresses[i]); // Spike -- FIXME: we should really have ports displayed here or something
		else
			print_fn ("tcp/ip:  %s\n", addresses[i]); // Spike -- FIXME: we should really have ports displayed here or something
	}
	if (ipv4Available)
		print_fn ("tcp/ip:  %s\n", my_ipv4_address); // Spike -- FIXME: we should really have ports displayed here or something
	if (ipv6Available)
		print_fn ("ipv6:    %s\n", my_ipv6_address);
	if (ipxAvailable)
		print_fn ("ipx:     %s\n", my_ipx_address);
	print_fn ("map:     %s\n", sv.name);
	print_fn ("players: %i active (%i max)\n\n", net_activeconnections, svs.maxclients);
	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client->active)
			continue;
		if (client->netconnection)
			seconds = (int)(net_time - NET_QSocketGetTime (client->netconnection));
		else
			seconds = 0;
		minutes = seconds / 60;
		if (minutes)
		{
			seconds -= (minutes * 60);
			hours = minutes / 60;
			if (hours)
				minutes -= (hours * 60);
		}
		else
			hours = 0;
		print_fn ("#%-2u %-16.16s  %3i  %2i:%02i:%02i\n", j + 1, client->name, (int)client->edict->v.frags, hours, minutes, seconds);
		if (cmd_source != src_client)
			print_fn ("   %s\n", client->netconnection ? NET_QSocketGetTrueAddressString (client->netconnection) : "botclient");
		else
			print_fn ("   %s\n", client->netconnection ? NET_QSocketGetMaskedAddressString (client->netconnection) : "botclient");
	}
}

/*
==================
Host_God_f

Sets client to godmode
==================
*/
static void Host_God_f (void)
{
	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch)
		return;

	// johnfitz -- allow user to explicitly set god mode to on or off
	switch (Cmd_Argc ())
	{
	case 1:
		sv_player->v.flags = (int)sv_player->v.flags ^ FL_GODMODE;
		if (!((int)sv_player->v.flags & FL_GODMODE))
			SV_ClientPrintf ("godmode OFF\n");
		else
			SV_ClientPrintf ("godmode ON\n");
		break;
	case 2:
		if (atof (Cmd_Argv (1)))
		{
			sv_player->v.flags = (int)sv_player->v.flags | FL_GODMODE;
			SV_ClientPrintf ("godmode ON\n");
		}
		else
		{
			sv_player->v.flags = (int)sv_player->v.flags & ~FL_GODMODE;
			SV_ClientPrintf ("godmode OFF\n");
		}
		break;
	default:
		Con_Printf ("god [value] : toggle god mode. values: 0 = off, 1 = on\n");
		break;
	}
	// johnfitz
}

/*
==================
Host_Notarget_f
==================
*/
static void Host_Notarget_f (void)
{
	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch)
		return;

	// johnfitz -- allow user to explicitly set notarget to on or off
	switch (Cmd_Argc ())
	{
	case 1:
		sv_player->v.flags = (int)sv_player->v.flags ^ FL_NOTARGET;
		if (!((int)sv_player->v.flags & FL_NOTARGET))
			SV_ClientPrintf ("notarget OFF\n");
		else
			SV_ClientPrintf ("notarget ON\n");
		break;
	case 2:
		if (atof (Cmd_Argv (1)))
		{
			sv_player->v.flags = (int)sv_player->v.flags | FL_NOTARGET;
			SV_ClientPrintf ("notarget ON\n");
		}
		else
		{
			sv_player->v.flags = (int)sv_player->v.flags & ~FL_NOTARGET;
			SV_ClientPrintf ("notarget OFF\n");
		}
		break;
	default:
		Con_Printf ("notarget [value] : toggle notarget mode. values: 0 = off, 1 = on\n");
		break;
	}
	// johnfitz
}

qboolean noclip_anglehack;

#define NOCLIP_UNSTICK_FINE_RADIUS	  8
#define NOCLIP_UNSTICK_SPHERE_RADIUS  512
#define NOCLIP_UNSTICK_SPHERE_STEP	  8
#define NOCLIP_UNSTICK_SPHERE_SAMPLES 192
#define NOCLIP_UNSTICK_LINE_STEPS	  16

static qboolean Host_Noclip_TestOrigin (edict_t *ent, const vec3_t origin)
{
	vec3_t	 saved;
	qboolean valid;

	VectorCopy (ent->v.origin, saved);
	VectorCopy (origin, ent->v.origin);
	valid = SV_TestEntityPosition (ent) == NULL;
	VectorCopy (saved, ent->v.origin);

	return valid;
}

static float Host_Noclip_DistanceSquared (const vec3_t a, const vec3_t b)
{
	vec3_t delta;

	VectorSubtract (a, b, delta);
	return DotProduct (delta, delta);
}

static qboolean Host_Noclip_SearchFibonacciSphere (edict_t *ent, const vec3_t base, int radius, vec3_t out)
{
	int			i;
	vec3_t		test;
	const float golden_angle = (float)(M_PI * (3.0 - sqrt (5.0)));
	const float inv_samples = 1.0f / NOCLIP_UNSTICK_SPHERE_SAMPLES;

	for (i = 0; i < NOCLIP_UNSTICK_SPHERE_SAMPLES; i++)
	{
		const float y = 1.0f - 2.0f * (i + 0.5f) * inv_samples;
		const float r = sqrt (1.0f - y * y);
		const float theta = golden_angle * i;
		const float x = cos (theta) * r;
		const float z = sin (theta) * r;

		test[0] = base[0] + x * radius;
		test[1] = base[1] + y * radius;
		test[2] = base[2] + z * radius;
		if (Host_Noclip_TestOrigin (ent, test))
		{
			VectorCopy (test, out);
			return true;
		}
	}

	return false;
}

static int Host_Noclip_NextSearchRadius (int radius)
{
	if (radius < NOCLIP_UNSTICK_FINE_RADIUS)
		return radius + 1;
	return radius + NOCLIP_UNSTICK_SPHERE_STEP;
}

static qboolean Host_Noclip_FindNearbyValidOrigin (edict_t *ent, vec3_t out)
{
	int	   radius;
	vec3_t base;

	VectorCopy (ent->v.origin, base);

	if (Host_Noclip_TestOrigin (ent, base))
	{
		VectorCopy (base, out);
		return true;
	}

	for (radius = 1; radius <= NOCLIP_UNSTICK_SPHERE_RADIUS; radius = Host_Noclip_NextSearchRadius (radius))
		if (Host_Noclip_SearchFibonacciSphere (ent, base, radius, out))
			return true;

	return false;
}

static qboolean Host_Noclip_FindValidOriginTowardOldOrigin (edict_t *ent, vec3_t out)
{
	int	   i;
	vec3_t current, low, high, mid;

	VectorCopy (ent->v.origin, current);
	if (!Host_Noclip_TestOrigin (ent, ent->v.oldorigin))
		return false;

	VectorCopy (ent->v.oldorigin, low);
	VectorCopy (current, high);
	for (i = 0; i < NOCLIP_UNSTICK_LINE_STEPS; i++)
	{
		mid[0] = (low[0] + high[0]) * 0.5f;
		mid[1] = (low[1] + high[1]) * 0.5f;
		mid[2] = (low[2] + high[2]) * 0.5f;

		if (Host_Noclip_TestOrigin (ent, mid))
			VectorCopy (mid, low);
		else
			VectorCopy (mid, high);
	}

	VectorCopy (low, out);
	return true;
}

static void Host_Noclip_Off (void)
{
	float	 best_dist, dist;
	qboolean found;
	vec3_t	 base, candidate, origin;

	noclip_anglehack = false;
	VectorCopy (sv_player->v.origin, base);

	best_dist = 0;
	found = false;
	if (Host_Noclip_FindNearbyValidOrigin (sv_player, candidate))
	{
		VectorCopy (candidate, origin);
		best_dist = Host_Noclip_DistanceSquared (base, candidate);
		found = true;
	}

	if (Host_Noclip_FindValidOriginTowardOldOrigin (sv_player, candidate))
	{
		dist = Host_Noclip_DistanceSquared (base, candidate);
		if (!found || dist < best_dist)
		{
			VectorCopy (candidate, origin);
			found = true;
		}
	}

	if (found)
	{
		VectorCopy (origin, sv_player->v.origin);
		VectorCopy (origin, sv_player->v.oldorigin);
	}

	sv_player->v.movetype = MOVETYPE_WALK;
	SV_ClientPrintf ("noclip OFF\n");
}

/*
==================
Host_Noclip_f
==================
*/
static void Host_Noclip_f (void)
{
	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch)
		return;

	// johnfitz -- allow user to explicitly set noclip to on or off
	switch (Cmd_Argc ())
	{
	case 1:
		if (sv_player->v.movetype != MOVETYPE_NOCLIP)
		{
			noclip_anglehack = true;
			sv_player->v.movetype = MOVETYPE_NOCLIP;
			SV_ClientPrintf ("noclip ON\n");
		}
		else
		{
			Host_Noclip_Off ();
		}
		break;
	case 2:
		if (atof (Cmd_Argv (1)))
		{
			noclip_anglehack = true;
			sv_player->v.movetype = MOVETYPE_NOCLIP;
			SV_ClientPrintf ("noclip ON\n");
		}
		else
		{
			Host_Noclip_Off ();
		}
		break;
	default:
		Con_Printf ("noclip [value] : toggle noclip mode. values: 0 = off, 1 = on\n");
		break;
	}
	// johnfitz
}

/*
====================
Host_SetPos_f

adapted from fteqw, originally by Alex Shadowalker
====================
*/
static void Host_SetPos_f (void)
{
	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch)
		return;

	if (Cmd_Argc () != 7 && Cmd_Argc () != 4)
	{
		SV_ClientPrintf ("usage:\n");
		SV_ClientPrintf ("   setpos <x> <y> <z>\n");
		SV_ClientPrintf ("   setpos <x> <y> <z> <pitch> <yaw> <roll>\n");
		SV_ClientPrintf ("current values:\n");
		SV_ClientPrintf (
			"   %i %i %i %i %i %i\n", (int)sv_player->v.origin[0], (int)sv_player->v.origin[1], (int)sv_player->v.origin[2], (int)sv_player->v.v_angle[0],
			(int)sv_player->v.v_angle[1], (int)sv_player->v.v_angle[2]);
		return;
	}

	if (sv_player->v.movetype != MOVETYPE_NOCLIP)
	{
		noclip_anglehack = true;
		sv_player->v.movetype = MOVETYPE_NOCLIP;
		SV_ClientPrintf ("noclip ON\n");
	}

	// make sure they're not going to whizz away from it
	sv_player->v.velocity[0] = 0;
	sv_player->v.velocity[1] = 0;
	sv_player->v.velocity[2] = 0;

	sv_player->v.origin[0] = atof (Cmd_Argv (1));
	sv_player->v.origin[1] = atof (Cmd_Argv (2));
	sv_player->v.origin[2] = atof (Cmd_Argv (3));

	if (Cmd_Argc () == 7)
	{
		sv_player->v.angles[0] = atof (Cmd_Argv (4));
		sv_player->v.angles[1] = atof (Cmd_Argv (5));
		sv_player->v.angles[2] = atof (Cmd_Argv (6));
		sv_player->v.fixangle = 1;
	}

	SV_LinkEdict (sv_player, false);
}

/*
==================
Host_Fly_f

Sets client to flymode
==================
*/
static void Host_Fly_f (void)
{
	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch)
		return;

	// johnfitz -- allow user to explicitly set noclip to on or off
	switch (Cmd_Argc ())
	{
	case 1:
		if (sv_player->v.movetype != MOVETYPE_FLY)
		{
			sv_player->v.movetype = MOVETYPE_FLY;
			SV_ClientPrintf ("flymode ON\n");
		}
		else
		{
			sv_player->v.movetype = MOVETYPE_WALK;
			SV_ClientPrintf ("flymode OFF\n");
		}
		break;
	case 2:
		if (atof (Cmd_Argv (1)))
		{
			sv_player->v.movetype = MOVETYPE_FLY;
			SV_ClientPrintf ("flymode ON\n");
		}
		else
		{
			sv_player->v.movetype = MOVETYPE_WALK;
			SV_ClientPrintf ("flymode OFF\n");
		}
		break;
	default:
		Con_Printf ("fly [value] : toggle fly mode. values: 0 = off, 1 = on\n");
		break;
	}
	// johnfitz
}

/*
==================
Host_Ping_f

==================
*/
static void Host_Ping_f (void)
{
	int		  i, j;
	float	  total;
	client_t *client;

	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	SV_ClientPrintf ("Client ping times:\n");
	for (i = 0, client = svs.clients; i < svs.maxclients; i++, client++)
	{
		if (!client->spawned || !client->netconnection)
			continue;
		total = 0;
		for (j = 0; j < NUM_PING_TIMES; j++)
			total += client->ping_times[j];
		total /= NUM_PING_TIMES;
		SV_ClientPrintf ("%4i %s\n", (int)(total * 1000), client->name);
	}
}

/*
===============================================================================

SERVER TRANSITIONS

===============================================================================
*/

/*
======================
Host_Map_f

handle a
map <servername>
command from the console.  Active clients are kicked off.
======================
*/
static void Host_Map_f (void)
{
	int	 i;
	char name[MAX_QPATH], *p;

	if (Cmd_Argc () < 2) // no map name given
	{
		if (cls.state == ca_dedicated)
		{
			if (sv.active)
				Con_Printf ("Current map: %s\n", sv.name);
			else
				Con_Printf ("Server not active\n");
		}
		else if (cls.state == ca_connected)
		{
			Con_Printf ("Current map: %s ( %s ) %s\n", cl.levelname, cl.mapname, cl.worldmodel ? va ("crc : %04x", cl.worldmodel->entities_crc) : "");
		}
		else
		{
			Con_Printf ("map <levelname>: start a new server\n");
		}
		return;
	}

	if (cmd_source != src_command)
		return;

	cls.demonum = -1; // stop demo loop in case this fails

	CL_Disconnect ();
	Host_ShutdownServer (false);

	if (cls.state != ca_dedicated)
	{
		IN_Activate ();
		key_dest = key_game; // remove console or menu
		SCR_BeginLoadingPlaque ();
	}

	svs.serverflags = 0; // haven't completed an episode yet
	SV_Story_Clear ();	 // nor said or done anything the game remembers
	SV_Carry_Clear ();	 // and nothing comes with it from a level before
	q_strlcpy (name, Cmd_Argv (1), sizeof (name));
	// remove (any) trailing ".bsp" from mapname -- S.A.
	p = strrchr (name, '.');
	if (p != NULL)
	{
		if (strcmp (p, ".bsp") == 0)
			*p = '\0';
	}
	PR_SwitchQCVM (&sv.qcvm);
	SV_SpawnServer (name, false);
	PR_SwitchQCVM (NULL);
	if (!sv.active)
	{
		SCR_EndLoadingPlaque ();
		return;
	}

	if (cls.state != ca_dedicated)
	{
		memset (cls.spawnparms, 0, MAX_MAPSTRING);
		for (i = 2; i < Cmd_Argc (); i++)
		{
			q_strlcat (cls.spawnparms, Cmd_Argv (i), MAX_MAPSTRING);
			q_strlcat (cls.spawnparms, " ", MAX_MAPSTRING);
		}

		Cmd_ExecuteString ("connect local", src_command);
	}
}

/*
======================
Host_Randmap_f

Loads a random map from the "maps" list.
======================
*/
static void Host_Randmap_f (void)
{
	int				 i, randlevel, numlevels;
	filelist_item_t *level;

	if (cmd_source != src_command)
		return;

	for (i = 0, numlevels = 0; ExtraMaps_NextLevel (&i);)
		numlevels++;

	if (numlevels == 0)
	{
		Con_Printf ("no maps\n");
		return;
	}

	randlevel = (COM_Rand () % numlevels);

	for (i = 0; (level = ExtraMaps_NextLevel (&i)) != NULL;)
	{
		if (--randlevel < 0)
		{
			Con_Printf ("Starting map %s...\n", level->name);
			Cbuf_AddText (va ("map %s\n", level->name));
			return;
		}
	}
}

/*
==================
Host_Changelevel_f

Goes to a new map, taking all clients along
==================
*/
static void Host_Changelevel_f (void)
{
	char level[MAX_QPATH];

	if (Cmd_Argc () != 2)
	{
		Con_Printf ("changelevel <levelname> : continue game on a new level\n");
		return;
	}
	if (!sv.active || cls.demoplayback)
	{
		Con_Printf ("Only the server may changelevel\n");
		return;
	}

	if (autoload.value && sv.lastsave[0] && !q_strcasecmp (sv.name, Cmd_Argv (1)) && current_skill == (int)(skill.value + 0.5) && svs.maxclients == 1 &&
		!cl.intermission && svs.clients[0].active && (svs.clients[0].edict->v.health <= 0))
	{
		Cbuf_AddText ("\nrestart\n");
		return;
	}

	// johnfitz -- check for client having map before anything else
	q_snprintf (level, sizeof (level), "maps/%s.bsp", Cmd_Argv (1));
	if (!COM_FileExists (level, NULL))
		Host_Error ("cannot find map %s", level);
	// johnfitz

	if (cls.state != ca_dedicated)
		IN_Activate ();	 // -- S.A.
	key_dest = key_game; // remove console or menu
	PR_SwitchQCVM (&sv.qcvm);
	SV_SaveSpawnparms ();
	SV_Carry_Take (); // what the game keeps from this level for the next
	q_strlcpy (level, Cmd_Argv (1), sizeof (level));
	SV_SpawnServer (level, false);
	PR_SwitchQCVM (NULL);
	// also issue an error if spawn failed -- O.S.
	if (!sv.active)
		Host_Error ("cannot run map %s", level);
}

/*
==================
Host_Restart_f

Restarts the current server for a dead player
==================
*/
static void Host_Restart_f (void)
{
	char mapname[MAX_QPATH];

	if (cls.demoplayback || !sv.active)
		return;

	if (cmd_source != src_command)
		return;

	if (autoload.value && sv.lastsave[0] && q_strcasecmp (Cmd_Argv (1), "noload") && q_strcasecmp (Cmd_Argv (1), "force"))
	{
		Cbuf_AddText (va ("-use;-jump;-attack;%sload \"%s\"\n", autofastload.value > 0 ? "fast" : "", sv.lastsave));
		svs.changelevel_issued = false;
		return;
	}

	q_strlcpy (mapname, sv.name, sizeof (mapname)); // mapname gets cleared in spawnserver
	PR_SwitchQCVM (&sv.qcvm);
	SV_SpawnServer (mapname, false);
	PR_SwitchQCVM (NULL);
	if (!sv.active)
		Host_Error ("cannot restart map %s", mapname);
}

/*
==================
Host_Reconnect_f

This command causes the client to wait for the signon messages again.
This is sent just before a server changes levels
==================
*/
static void Host_Reconnect_f (void)
{
	if (cls.demoplayback) // cross-map demo playback fix from Baker
		return;

	if (key_dest == key_game)
		IN_Activate ();
	SCR_BeginLoadingPlaque ();
	cls.signon = 0; // need new connection messages
}

/*
=====================
Host_Connect_f

User command to connect to server
=====================
*/
static void Host_Connect_f (void)
{
	char name[MAX_QPATH];

	cls.demonum = -1; // stop demo loop in case this fails
	if (cls.demoplayback)
	{
		CL_StopPlayback ();
		CL_Disconnect ();
	}
	q_strlcpy (name, Cmd_Argv (1), sizeof (name));
	SCR_BeginLoadingPlaque ();
	CL_EstablishConnection (name);
	Host_Reconnect_f ();
}

/*
===============================================================================

LOAD / SAVE GAME

===============================================================================
*/

#define SAVEGAME_VERSION	 5
#define SAVEGAME_VERSION_KEX 6

/*
===============
Host_SavegameComment

Writes a SAVEGAME_COMMENT_LENGTH character comment describing the current
===============
*/
static void Host_SavegameComment (char text[SAVEGAME_COMMENT_LENGTH + 1])
{
	int	 i;
	char kills[64];

	for (i = 0; i < SAVEGAME_COMMENT_LENGTH; i++)
		text[i] = ' ';
	text[SAVEGAME_COMMENT_LENGTH] = '\0';

	// Remove CR/LFs from level name to avoid broken saves, e.g. with autumn_sp map:
	// sanitize Level name:
	char cleanname[sizeof (cl.levelname)];
	COM_SanitizeDescriptionString (cleanname, sizeof (cleanname), cl.levelname[0] ? cl.levelname : cl.mapname, true);

	i = (int)strlen (cleanname);
	if (i > SAVEGAME_LEVEL_LENGTH)
		i = SAVEGAME_LEVEL_LENGTH;
	memcpy (text, cleanname, (size_t)i);

	q_snprintf (kills, sizeof (kills), "kills:%3i/%3i", cl.stats[STAT_MONSTERS], cl.stats[STAT_TOTALMONSTERS]);
	memcpy (text + SAVEGAME_LEVEL_LENGTH, kills, q_min (strlen (kills), SAVEGAME_COMMENT_LENGTH - SAVEGAME_LEVEL_LENGTH));

	// convert space to _ to make stdio happy
	for (i = 0; i < SAVEGAME_COMMENT_LENGTH; i++)
	{
		if (text[i] == ' ')
			text[i] = '_';
	}
}

static savedata_t	   save_data;
static char			   save_relname[MAX_QPATH];
static atomic_uint32_t save_abort;
static atomic_uint32_t save_pending;
static SDL_Thread	  *save_thread;
static SDL_Mutex	  *save_mutex;
static SDL_Condition  *save_finished_condition;
static SDL_Condition  *save_pending_condition;

/*
===============
Host_SaveDataAppend
===============
*/
static void Host_SaveDataAppend (char **text, const char *str)
{
	Vec_Append ((void **)text, 1, str, strlen (str));
}

/*
===============
Host_SaveDataPrintf
===============
*/
static void Host_SaveDataPrintf (char **text, const char *fmt, ...) FUNC_PRINTF (2, 3);
static void Host_SaveDataPrintf (char **text, const char *fmt, ...)
{
	va_list argptr;
	char	buf[1024];

	va_start (argptr, fmt);
	q_vsnprintf (buf, sizeof (buf), fmt, argptr);
	va_end (argptr);
	Host_SaveDataAppend (text, buf);
}

/*
===============
Host_BackgroundSave
===============
*/
static int Host_BackgroundSave (void *param)
{
	savedata_t *save = (savedata_t *)param;
	char		temp_path[MAX_OSPATH + sizeof (".tmp")];

	while (true)
	{
		edict_t *ed;
		int		 i;
		qboolean aborted = false;

		SDL_LockMutex (save_mutex);
		while (!Atomic_LoadUInt32 (&save_pending))
			SDL_WaitCondition (save_pending_condition, save_mutex);
		SDL_UnlockMutex (save_mutex);

		if (!save->path[0])
			break;

		// Keep the previous save intact until its replacement is complete.
		q_snprintf (temp_path, sizeof (temp_path), "%s.tmp", save->path);
		save->file = Sys_fopen (temp_path, "w");
		if (!save->file)
			save->error = true;
		else
		{
			fwrite (save->header, 1, VEC_SIZE (save->header), save->file);
			ED_WriteGlobals (save);
			for (i = 0, ed = save->edicts; i < save->num_edicts; i++, ed = (edict_t *)((byte *)ed + save->vm->edict_size))
			{
				if (Atomic_LoadUInt32 (&save_abort))
				{
					aborted = true;
					break;
				}
				ED_Write (save, ed);
			}
			if (!aborted)
				fwrite (save->trailer, 1, VEC_SIZE (save->trailer), save->file);
			if (ferror (save->file))
				save->error = true;
			if (fclose (save->file) != 0)
				save->error = true;
			save->file = NULL;
			if (!aborted && !save->error && Sys_rename (temp_path, save->path) != 0)
				save->error = true;
			if (aborted || save->error)
				Sys_remove (temp_path);
		}

		SDL_LockMutex (save_mutex);
		Atomic_StoreUInt32 (&save_pending, 0);
		SDL_SignalCondition (save_finished_condition);
		SDL_UnlockMutex (save_mutex);
	}

	return 0;
}

/*
===============
Host_InitSaveThread
===============
*/
static void Host_InitSaveThread (void)
{
	save_mutex = SDL_CreateMutex ();
	save_finished_condition = SDL_CreateCondition ();
	save_pending_condition = SDL_CreateCondition ();
	save_thread = SDL_CreateThread (Host_BackgroundSave, "Save", &save_data);
}

/*
===============
Host_WaitForSaveThread

Must be called before the server progs are freed, the save thread reads them
===============
*/
void Host_WaitForSaveThread (void)
{
	if (!save_mutex)
		return;

	SDL_LockMutex (save_mutex);
	while (Atomic_LoadUInt32 (&save_pending))
		SDL_WaitCondition (save_finished_condition, save_mutex);
	SDL_UnlockMutex (save_mutex);

	Host_CheckSaveResult ();
}

/*
===============
Host_ShutdownSave
===============
*/
void Host_ShutdownSave (void)
{
	if (!save_mutex)
		return;

	SDL_LockMutex (save_mutex);
	while (Atomic_LoadUInt32 (&save_pending))
		SDL_WaitCondition (save_finished_condition, save_mutex);
	save_data.path[0] = '\0';
	Atomic_StoreUInt32 (&save_pending, 1);
	SDL_SignalCondition (save_pending_condition);
	SDL_UnlockMutex (save_mutex);

	SDL_WaitThread (save_thread, NULL);
	save_thread = NULL;
	Atomic_StoreUInt32 (&save_pending, 0);

	SDL_DestroyCondition (save_finished_condition);
	save_finished_condition = NULL;
	SDL_DestroyCondition (save_pending_condition);
	save_pending_condition = NULL;
	SDL_DestroyMutex (save_mutex);
	save_mutex = NULL;

	SaveData_Clear (&save_data);
}

/*
===============
Host_IsSaving
===============
*/
qboolean Host_IsSaving (void)
{
	return Atomic_LoadUInt32 (&save_pending) != 0;
}

/*
===============
Host_CheckSaveResult

Reports a failed background save, main thread only
===============
*/
void Host_CheckSaveResult (void)
{
	qboolean error;

	if (!save_mutex)
		return;

	SDL_LockMutex (save_mutex);
	error = !Atomic_LoadUInt32 (&save_pending) && save_data.error;
	if (error)
		save_data.error = false;
	SDL_UnlockMutex (save_mutex);

	if (error)
	{
		Con_Printf ("ERROR: couldn't save %s.\n", save_relname);
		if (!strcmp (sv.lastsave, save_relname))
			sv.lastsave[0] = '\0';
	}
}

/*
===============
Host_Savegame_f
===============
*/
static void Host_SaveDataLine (void *context, const char *line)
{
	Host_SaveDataAppend ((char **)context, line);
}

static void Host_Savegame_f (void)
{
	char		relname[MAX_OSPATH];
	char		name[MAX_OSPATH];
	const char *skipnotify;
	const char *cmd;
	int			i;
	char		comment[SAVEGAME_COMMENT_LENGTH + 1];

	if (cmd_source != src_command)
		return;

	if (!sv.active)
	{
		Con_Printf ("Not playing a local game.\n");
		return;
	}

	if (sv.nomonsters)
	{
		Con_Printf ("Can't save when using \"nomonsters\".\n");
		return;
	}

	if (cl.intermission)
	{
		Con_Printf ("Can't save in intermission.\n");
		return;
	}

	if (svs.maxclients != 1)
	{
		Con_Printf ("Can't save multiplayer games.\n");
		return;
	}

	if (Cmd_Argc () < 2)
	{
		Con_Printf ("save <savename> : save a game\n");
		return;
	}

	if (strstr (Cmd_Argv (1), ".."))
	{
		Con_Printf ("Relative pathnames are not allowed.\n");
		return;
	}

	for (i = 0; i < svs.maxclients; i++)
	{
		if (svs.clients[i].active && (svs.clients[i].edict->v.health <= 0))
		{
			Con_Printf ("Can't savegame with a dead player\n");
			return;
		}
	}

	q_strlcpy (relname, Cmd_Argv (1), sizeof (relname));
	COM_AddExtension (relname, ".sav", sizeof (relname));
	q_snprintf (name, sizeof (name), "%s/%s", com_gamedir, relname);

	// second argument, if present, indicates whether or not text should be printed to the notification area
	skipnotify = (Cmd_Argc () < 3 || atof (Cmd_Argv (2))) ? "" : "[skipnotify]";
	Con_SafePrintf ("%sSaving game to ", skipnotify);
	Con_LinkPrintf (name, "%s%s", skipnotify, relname);
	Con_SafePrintf ("%s...\n", skipnotify);

	// a newer save replaces one that is still being written
	if (Host_IsSaving ())
		Atomic_StoreUInt32 (&save_abort, 1);
	Host_WaitForSaveThread ();
	Atomic_StoreUInt32 (&save_abort, 0);

	PR_SwitchQCVM (&sv.qcvm);

	VEC_CLEAR (save_data.header);
	Host_SaveDataPrintf (&save_data.header, "%i\n", SAVEGAME_VERSION);
	Host_SavegameComment (comment);
	Host_SaveDataPrintf (&save_data.header, "%s\n", comment);
	for (i = 0; i < NUM_BASIC_SPAWN_PARMS; i++)
		Host_SaveDataPrintf (&save_data.header, "%f\n", svs.clients->spawn_parms[i]);
	Host_SaveDataPrintf (&save_data.header, "%d\n", current_skill);
	Host_SaveDataPrintf (&save_data.header, "%s\n", sv.name);
	Host_SaveDataPrintf (&save_data.header, "%f\n", qcvm->time);

	// write the light styles
	for (i = 0; i < MAX_LIGHTSTYLES; i++)
	{
		if (sv.lightstyles[i])
		{
			Host_SaveDataAppend (&save_data.header, sv.lightstyles[i]);
			Host_SaveDataAppend (&save_data.header, "\n");
		}
		else
			Host_SaveDataAppend (&save_data.header, "m\n");
	}

	SaveData_Fill (&save_data);

	// add extra info (lightstyles, precaches, etc) in a way that's supposed to be compatible with DP.
	// sidenote - this provides extended lightstyles and support for late precaches
	// it does NOT protect against spawnfunc precache changes - we would need to include makestatics here too (and optionally baselines, or just recalculate
	// those).
	VEC_CLEAR (save_data.trailer);
	Host_SaveDataAppend (&save_data.trailer, "/*\n");
	Host_SaveDataAppend (&save_data.trailer, "// QuakeSpasm extended savegame\n");
	for (i = MAX_LIGHTSTYLES; i < MAX_LIGHTSTYLES; i++)
	{
		if (sv.lightstyles[i])
			Host_SaveDataPrintf (&save_data.trailer, "sv.lightstyles %i \"%s\"\n", i, sv.lightstyles[i]);
	}
	for (i = 1; i < MAX_MODELS; i++)
	{
		if (sv.model_precache[i])
			Host_SaveDataPrintf (&save_data.trailer, "sv.model_precache %i \"%s\"\n", i, sv.model_precache[i]);
	}
	for (i = 1; i < MAX_SOUNDS; i++)
	{
		if (sv.sound_precache[i])
			Host_SaveDataPrintf (&save_data.trailer, "sv.sound_precache %i \"%s\"\n", i, sv.sound_precache[i]);
	}
	for (i = 1; i < MAX_PARTICLETYPES; i++)
	{
		if (sv.particle_precache[i])
			Host_SaveDataPrintf (&save_data.trailer, "sv.particle_precache %i \"%s\"\n", i, sv.particle_precache[i]);
	}

	Host_SaveDataPrintf (&save_data.trailer, "sv.serverflags %i\n", svs.serverflags);
	for (i = NUM_BASIC_SPAWN_PARMS; i < NUM_TOTAL_SPAWN_PARMS; i++)
	{
		if (svs.clients->spawn_parms[i])
			Host_SaveDataPrintf (&save_data.trailer, "spawnparm %i \"%f\"\n", i + 1, svs.clients->spawn_parms[i]);
	}

	/* What game code keeps in the ECS rather than in entity fields. */
	SV_ECS_WriteSave (Host_SaveDataLine, &save_data.trailer);
	/* And what the game remembers of what has been said and done. */
	SV_Story_WriteSave (Host_SaveDataLine, &save_data.trailer);
	/* And what this level was entered with, for when it is begun again. */
	SV_Carry_WriteSave (Host_SaveDataLine, &save_data.trailer);
	/* And the animations characters are in the middle of. */
	SV_Character_WriteSave (Host_SaveDataLine, &save_data.trailer);
	/* And the animation graphs characters play, with the parameters game code gave them: a load makes them anew. */
	CL_Anim_WriteSave (Host_SaveDataLine, &save_data.trailer);

	cmd = Fog_GetFogCommand (true);
	if (cmd)
		Host_SaveDataAppend (&save_data.trailer, &cmd[1]);

	cmd = Sky_GetSkyCommand (true);
	if (cmd)
		Host_SaveDataAppend (&save_data.trailer, &cmd[1]);

	Host_SaveDataAppend (&save_data.trailer, "*/\n");

	// Take the occasion to check the free-list
	// this is a long operation anyway.
	ED_CheckFreeList ();

	PR_SwitchQCVM (NULL);

	SDL_LockMutex (save_mutex);
	q_strlcpy (save_data.path, name, sizeof (save_data.path));
	q_strlcpy (save_relname, Cmd_Argv (1), sizeof (save_relname));
	Atomic_StoreUInt32 (&save_pending, 1);
	SDL_SignalCondition (save_pending_condition);
	SDL_UnlockMutex (save_mutex);

	COM_StripExtension (relname, name, sizeof (name));
	FileList_Add (name, &savelist);

	if (strlen (Cmd_Argv (1)) < sizeof (sv.lastsave) - 1)
		strcpy (sv.lastsave, Cmd_Argv (1));
}

static void Send_Spawn_Info (client_t *c, qboolean loadgame)
{
	int		  i;
	client_t *client;
	edict_t	 *ent;

	// send all current names, colors, and frag counts
	SZ_Clear (&c->message);

	// send time of update
	MSG_WriteByte (&c->message, svc_time);
	MSG_WriteFloat (&c->message, qcvm->time);
	if (c->protocol_pext2 & PEXT2_PREDINFO)
		MSG_WriteShort (&c->message, (c->lastmovemessage & 0xffff));

	for (i = 0, client = svs.clients; i < svs.maxclients; i++, client++)
	{
		if (!client->knowntoqc)
			continue;

		MSG_WriteByte (&c->message, svc_updatename);
		MSG_WriteByte (&c->message, i);
		MSG_WriteString (&c->message, client->name);
		MSG_WriteByte (&c->message, svc_updatecolors);
		MSG_WriteByte (&c->message, i);
		MSG_WriteByte (&c->message, client->colors);

		MSG_WriteByte (&c->message, svc_updatefrags);
		MSG_WriteByte (&c->message, i);
		MSG_WriteShort (&c->message, client->old_frags);
	}

	// send all current light styles
	for (i = 0; i < MAX_LIGHTSTYLES; i++)
	{
		MSG_WriteByte (&c->message, svc_lightstyle);
		MSG_WriteByte (&c->message, (char)i);
		MSG_WriteString (&c->message, sv.lightstyles[i]);
	}

	//
	// send some stats
	//
	MSG_WriteByte (&c->message, svc_updatestat);
	MSG_WriteByte (&c->message, STAT_TOTALSECRETS);
	MSG_WriteLong (&c->message, pr_global_struct->total_secrets);

	MSG_WriteByte (&c->message, svc_updatestat);
	MSG_WriteByte (&c->message, STAT_TOTALMONSTERS);
	MSG_WriteLong (&c->message, pr_global_struct->total_monsters);

	MSG_WriteByte (&c->message, svc_updatestat);
	MSG_WriteByte (&c->message, STAT_SECRETS);
	MSG_WriteLong (&c->message, pr_global_struct->found_secrets);

	MSG_WriteByte (&c->message, svc_updatestat);
	MSG_WriteByte (&c->message, STAT_MONSTERS);
	MSG_WriteLong (&c->message, pr_global_struct->killed_monsters);

	//
	// send a fixangle
	// Never send a roll angle, because savegames can catch the server
	// in a state where it is expecting the client to correct the angle
	// and it won't happen if the game was just loaded, so you wind up
	// with a permanent head tilt
	ent = EDICT_NUM (1 + (c - svs.clients));
	MSG_WriteByte (&c->message, svc_setangle);
	for (i = 0; i < 2; i++)
		if (loadgame)
			MSG_WriteAngle (&c->message, ent->v.v_angle[i], sv.protocolflags);
		else
			MSG_WriteAngle (&c->message, ent->v.angles[i], sv.protocolflags);
	MSG_WriteAngle (&c->message, 0, sv.protocolflags);

	if (!(c->protocol_pext2 & PEXT2_REPLACEMENTDELTAS))
		SV_WriteClientdataToMessage (c, &c->message);
}

/*
===============
Host_Loadgame_f
===============
*/
static void Host_Loadgame_f (void)
{
	static char *start;

	char		name[MAX_OSPATH];
	char		legacy_dir[MAX_OSPATH];
	char		savename[MAX_OSPATH];
	char		mapname[MAX_QPATH];
	float		time, tfloat;
	const char *data;
	int			i;
	edict_t	   *ent;
	int			entnum;
	int			version;
	float		spawn_parms[NUM_TOTAL_SPAWN_PARMS];
	qboolean	was_recording = cls.demorecording;
	int			old_skill = current_skill;
	qboolean	fastload = !!strstr (Cmd_Argv (0), "fast") || autofastload.value;

	if (cmd_source != src_command)
		return;

	if (Cmd_Argc () != 2)
	{
		Con_Printf ("%s <savename> : load a game\n", Cmd_Argv (0));
		return;
	}

	if (strstr (Cmd_Argv (1), ".."))
	{
		Con_Printf ("Relative pathnames are not allowed.\n");
		return;
	}

	q_strlcpy (savename, Cmd_Argv (1), sizeof (savename));

	// the file might still be being written
	Host_WaitForSaveThread ();

	if (nomonsters.value)
	{
		Con_Warning ("\"%s\" disabled automatically.\n", nomonsters.name);
		Cvar_SetValueQuick (&nomonsters, 0.f);
	}

	cls.demonum = -1; // stop demo loop in case this fails

	// avoid leaking if the previous Host_Loadgame_f failed with a Host_Error
	if (start != NULL)
		Mem_Free (start);

	q_snprintf (name, sizeof (name), "%s/%s", com_gamedir, savename);
	COM_AddExtension (name, ".sav", sizeof (name));
	start = (char *)COM_LoadMallocFile_TextMode_OSPath (name, NULL);
	if (!start && COM_GetLegacySaveDir (legacy_dir, sizeof (legacy_dir)))
	{
		q_snprintf (name, sizeof (name), "%s/%s", legacy_dir, savename);
		COM_AddExtension (name, ".sav", sizeof (name));
		start = (char *)COM_LoadMallocFile_TextMode_OSPath (name, NULL);
	}
	if (!start)
	{
		SCR_EndLoadingPlaque ();
		Con_Printf ("ERROR: couldn't open.\n");
		return;
	}

	Con_Printf ("Loading game from %s...\n", name);

	data = start;
	data = COM_ParseIntNewline (data, &version);
	if (version == SAVEGAME_VERSION_KEX)
	{
		char game[MAX_QPATH], paths[1024];
		data = COM_ParseStringNewline (data);
		if (COM_ModForbiddenChars (com_token) || strlen (com_token) >= sizeof (game))
		{
			Mem_Free (start);
			start = NULL;
			Host_Error ("Invalid game directory in KEX save");
			return;
		}
		q_strlcpy (game, com_token, sizeof (game));
		q_snprintf (paths, sizeof (paths), "%s%s%s", GAMENAME, q_strcasecmp (game, GAMENAME) ? ";" : "", q_strcasecmp (game, GAMENAME) ? game : "");
		if (q_strcasecmp (paths, COM_GetGameNames (true)))
		{
			filelist_item_t *mod;
			for (mod = modlist; mod; mod = mod->next)
				if (!q_strcasecmp (mod->name, game))
					break;
			if ((!mod && q_strcasecmp (game, GAMENAME)) || !registered.value)
			{
				Con_Printf ("ERROR: cannot switch to mod \"%s\" for this save.\n", game);
				Mem_Free (start);
				start = NULL;
				SCR_EndLoadingPlaque ();
				return;
			}
			// Configuration scripts may load another save. Do not retain a parser
			// pointer into the shared save buffer while executing them.
			Mem_Free (start);
			start = NULL;
			COM_SwitchGame (paths);
			Cbuf_Execute ();
			if (key_dest == key_menu)
				M_ToggleMenu_f ();
			fastload = false;
			was_recording = false;

			Mem_Free (start);
			start = (char *)COM_LoadMallocFile_TextMode_OSPath (name, NULL);
			if (!start)
			{
				SCR_EndLoadingPlaque ();
				Con_Printf ("ERROR: couldn't reopen %s.\n", name);
				return;
			}
			data = COM_ParseIntNewline (start, &version);
			data = COM_ParseStringNewline (data);
			if (version != SAVEGAME_VERSION_KEX || strcmp (com_token, game))
			{
				Mem_Free (start);
				start = NULL;
				Host_Error ("Savegame changed while switching games");
				return;
			}
		}
	}
	else if (version != SAVEGAME_VERSION)
	{
		Mem_Free (start);
		start = NULL;
		Host_Error ("Savegame is version %i, not %i or %i", version, SAVEGAME_VERSION, SAVEGAME_VERSION_KEX);
		return;
	}
	data = COM_ParseStringNewline (data);
	for (i = 0; i < NUM_BASIC_SPAWN_PARMS; i++)
		data = COM_ParseFloatNewline (data, &spawn_parms[i]);
	for (; i < NUM_TOTAL_SPAWN_PARMS; i++)
		spawn_parms[i] = 0;
	// this silliness is so we can load 1.06 save files, which have float skill values
	data = COM_ParseFloatNewline (data, &tfloat);
	current_skill = (int)(tfloat + 0.1);
	Cvar_SetValue ("skill", (float)current_skill);

	data = COM_ParseStringNewline (data);
	q_strlcpy (mapname, com_token, sizeof (mapname));
	data = COM_ParseFloatNewline (data, &time);

	if (fastload && (!sv.active || cls.signon != SIGNONS || svs.maxclients != 1))
	{
		Con_Printf ("Can't fastload (first load, or is a client multiplayer game)\n");
		fastload = 0;
	}
	if (fastload && (strcmp (mapname, sv.name) || current_skill != old_skill))
	{
		Con_Printf ("Can't fastload (%s skill %d vs %s skill %d)\n", mapname, current_skill, sv.name, old_skill);
		fastload = 0;
	}
	if (fastload && cl.intermission)
	{
		// we could if we reset cl.intermission and the music, but some mods still struggle
		Con_Printf ("Can't fastload during an intermission\n");
		fastload = 0;
	}

	if (!fastload)
	{
		SCR_BeginLoadingPlaque ();
		CL_Disconnect_f ();
	}
	else if (cls.demorecording) // demo playback can't deal with backward timestamps, so record a map change
		CL_Stop_f ();

	PR_SwitchQCVM (&sv.qcvm);

	if (!fastload)
		SV_SpawnServer (mapname, true);

	if (!sv.active)
	{
		PR_SwitchQCVM (NULL);
		Mem_Free (start);
		start = NULL;
		SCR_EndLoadingPlaque ();
		Con_Printf ("Couldn't load map\n");
		return;
	}
	if (!fastload)
	{
		sv.paused = true; // pause until all clients connect
		sv.loadgame = true;
	}
	else
		S_StopAllSounds (true, true); // do this before parsing the edicts, since that may take a while

	if (was_recording)
		CL_Resume_Record (fastload);

	// load the light styles
	for (i = 0; i < MAX_LIGHTSTYLES; i++)
	{
		data = COM_ParseStringNewline (data);
		sv.lightstyles[i] = (const char *)q_strdup (com_token);
	}

	if (fastload) // can be done for normal loads too, but keep the previous behavior
		PR_ClearEdictStrings ();

	SV_ECS_ClearSave ();
	SV_Story_Clear (); /* a game that is loaded remembers what it was saved remembering, and nothing else */
	SV_Carry_Clear ();

	// load the edicts out of the savegame file
	entnum = -1; // -1 is the globals
	while (*data)
	{
		while (*data == ' ' || *data == '\r' || *data == '\n')
			data++;
		if (data[0] == '/' && data[1] == '*' && (data[2] == '\r' || data[2] == '\n'))
		{ // looks like an extended saved game
			char	   *end;
			const char *ext;
			ext = data + 2;
			while ((end = (char *)strchr (ext, '\n')))
			{
				*end = 0;
				ext = COM_Parse (ext);
				if (!strcmp (com_token, "sv.lightstyles"))
				{
					int idx;
					ext = COM_Parse (ext);
					idx = atoi (com_token);
					ext = COM_Parse (ext);
					if (idx >= 0 && idx < MAX_LIGHTSTYLES)
					{
						if (*com_token)
							sv.lightstyles[idx] = (const char *)q_strdup (com_token);
						else
							sv.lightstyles[idx] = NULL;
					}
				}
				else if (!strcmp (com_token, "sv.model_precache"))
				{
					int idx;
					ext = COM_Parse (ext);
					idx = atoi (com_token);
					ext = COM_Parse (ext);
					if (idx >= 1 && idx < MAX_MODELS)
					{
						sv.model_precache[idx] = (const char *)q_strdup (com_token);
						sv.models[idx] = Mod_ForName (sv.model_precache[idx], idx == 1);
						// if (idx == 1)
						//	sv.worldmodel = sv.models[idx];
					}
				}
				else if (!strcmp (com_token, "sv.sound_precache"))
				{
					int idx;
					ext = COM_Parse (ext);
					idx = atoi (com_token);
					ext = COM_Parse (ext);
					if (idx >= 1 && idx < MAX_MODELS)
						sv.sound_precache[idx] = (const char *)q_strdup (com_token);
				}
				else if (!strcmp (com_token, "sv.particle_precache"))
				{
					int idx;
					ext = COM_Parse (ext);
					idx = atoi (com_token);
					ext = COM_Parse (ext);
					if (idx >= 1 && idx < MAX_PARTICLETYPES)
					{
						Mem_Free (sv.particle_precache[idx]);
						sv.particle_precache[idx] = (const char *)q_strdup (com_token);
					}
				}
				else if (!strcmp (com_token, "sv.serverflags") || !strcmp (com_token, "svs.serverflags"))
				{
					int fl;
					ext = COM_Parse (ext);
					fl = atoi (com_token);
					svs.serverflags = fl;
				}
				else if (!strcmp (com_token, "spawnparm"))
				{
					int idx;
					ext = COM_Parse (ext);
					idx = atoi (com_token);
					ext = COM_Parse (ext);
					if (idx >= 1 && idx <= NUM_TOTAL_SPAWN_PARMS)
						spawn_parms[idx - 1] = atof (com_token);
				}
				else if (!strcmp (com_token, "ecs.c"))
					SV_ECS_ReadSave (ext);
				else if (!strcmp (com_token, "story.v"))
					SV_Story_ReadSave (ext);
				else if (!strcmp (com_token, "carry.l"))
					SV_Carry_ReadSave (ext);
				else if (!strcmp (com_token, "chr.m"))
					SV_Character_ReadSave (ext);
				else if (!strcmp (com_token, "ag.g") || !strcmp (com_token, "ag.p"))
					CL_Anim_ReadSave (com_token, ext);
				else if (!strcmp (com_token, "fog") && fastload)
				{
					float d, r, g, b;
					ext = COM_Parse (ext);
					d = atof (com_token);
					ext = COM_Parse (ext);
					r = atof (com_token);
					ext = COM_Parse (ext);
					g = atof (com_token);
					ext = COM_Parse (ext);
					b = atof (com_token);
					Fog_Update (d, r, g, b, 0.0f);
				}
				else if (!strcmp (com_token, "sky") && fastload)
				{
					ext = COM_Parse (ext);
					Sky_LoadSkyBox (com_token);
				}
				else if (!strcmp (com_token, "skyfog") && fastload)
				{
					ext = COM_Parse (ext);
					Sky_SetSkyfog (atof (com_token));
				}
				*end = '\n';
				ext = end + 1;
			}
		}

		data = COM_Parse (data);
		if (!com_token[0])
			break; // end of file
		if (strcmp (com_token, "{"))
		{
			Host_Error ("First token isn't a brace");
		}

		if (entnum == -1)
		{ // parse the global vars
			data = ED_ParseGlobals (data);
		}
		else
		{ // parse an edict
			ent = EDICT_NUM (entnum);
			if (entnum < qcvm->num_edicts)
			{
				ent->free = false;
				memset (&ent->v, 0, qcvm->progs->entityfields * 4);
			}
			else
			{
				// adjust qcvm->num_edicts for consistency:
				qcvm->num_edicts = q_max (qcvm->num_edicts, entnum + 1);
				memset (ent, 0, qcvm->edict_size);

				assert (!ent->free);

				ent->baseline = nullentitystate;
#if defined(DEBUG) || defined(_DEBUG)
				// fill debug fields, they were overwriten above:
				ent->qcvm_owner = qcvm;
				ent->edict_ptr = ent;
				ent->edict_num = entnum;
#endif
			}
			data = ED_ParseEdict (data, ent);

			// link it into the bsp tree
			if (!ent->free)
				SV_LinkEdict (ent, false);
		}

		entnum++;
	}

	qcvm->time = time;
	memset (&sv.autosave, 0, sizeof (sv.autosave)); // fastload keeps sv, so drop times from after this point
	sv.autosave.time = time;

	// we finished the edicts loading, free the excess > entnum
	for (i = entnum; i < qcvm->num_edicts; i++)
	{
		ED_Free (EDICT_NUM (i));
	}
	// adjust to the effective nb of edicts
	qcvm->num_edicts = entnum;

	// The loading process purposefully bypassed the free-list
	// usage, so rebuild it now
	ED_RebuildFreeList (true);
	ED_ECSReset ();
	/* The entities are in place in their new world: what a saved game kept
	 * of game code's components goes back on them. */
	SV_ECS_WorldRebuilt ();

	if (fastload)
	{
		sv.lastchecktime = 0.0;
		memset (cl_dlights, 0, sizeof (cl_dlights));
		memset (cl_temp_entities, 0, sizeof (cl_temp_entities));
		memset (cl_beams, 0, sizeof (cl_beams));
		V_ResetBlend ();
		Fog_ResetFade ();
		R_ClearParticles ();
		PScript_ClearParticles (false);
		SCR_CenterPrintClear ();

		Send_Spawn_Info (svs.clients, true);
	}

	Mem_Free (start);
	start = NULL;

	for (i = 0; i < NUM_TOTAL_SPAWN_PARMS; i++)
		svs.clients->spawn_parms[i] = spawn_parms[i];

	PR_SwitchQCVM (NULL);

	if (cls.state != ca_dedicated && !fastload)
	{
		CL_EstablishConnection ("local");
		Host_Reconnect_f ();
	}
	else
		SCR_EndLoadingPlaque ();

	if (strlen (savename) < sizeof (sv.lastsave) - 1)
		strcpy (sv.lastsave, savename);
}

//============================================================================

/*
======================
Host_Name_f
======================
*/
static void Host_Name_f (void)
{
	char newName[32];

	if (Cmd_Argc () == 1)
	{
		Con_Printf ("\"name\" is \"%s\"\n", cl_name.string);
		return;
	}
	if (Cmd_Argc () == 2)
		q_strlcpy (newName, Cmd_Argv (1), sizeof (newName));
	else
		q_strlcpy (newName, Cmd_Args (), sizeof (newName));
	newName[15] = 0; // client_t structure actually says name[32].

	if (cmd_source != src_client)
	{
		if (strcmp (cl_name.string, newName) == 0)
			return;
		Cvar_Set ("_cl_name", newName);
		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	// set the name into the userinfo, otherwise SV_DecodeUserInfo resets
	// it to "unnamed" as soon as another key (e.g. topcolor) is updated
	SV_UpdateInfo ((host_client - svs.clients) + 1, "name", newName);
}

static void Host_Say (qboolean teamonly)
{
	int			j;
	client_t   *client;
	client_t   *save;
	const char *p;
	char		text[MAXCMDLINE], *p2;
	qboolean	quoted;
	qboolean	fromServer = false;

	if (cmd_source == src_command)
	{
		if (cls.state != ca_dedicated)
		{
			Cmd_ForwardToServer ();
			return;
		}
		fromServer = true;
		teamonly = false;
	}

	if (Cmd_Argc () < 2)
		return;

	save = host_client;

	p = Cmd_Args ();
	// remove quotes if present
	quoted = false;
	if (*p == '\"')
	{
		p++;
		quoted = true;
	}
	// turn on color set 1
	if (!fromServer)
		q_snprintf (text, sizeof (text), "\001%s: %s", save->name, p);
	else
		q_snprintf (text, sizeof (text), "\001<%s> %s", hostname.string, p);

	// check length & truncate if necessary
	j = (int)strlen (text);
	if (j >= (int)sizeof (text) - 1)
	{
		text[sizeof (text) - 2] = '\n';
		text[sizeof (text) - 1] = '\0';
	}
	else
	{
		p2 = text + j;
		while ((const char *)p2 > (const char *)text && (p2[-1] == '\r' || p2[-1] == '\n' || (p2[-1] == '\"' && quoted)))
		{
			if (p2[-1] == '\"' && quoted)
				quoted = false;
			p2[-1] = '\0';
			p2--;
		}
		p2[0] = '\n';
		p2[1] = '\0';
	}

	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client || !client->active || !client->spawned)
			continue;
		if (teamplay.value && teamonly && client->edict->v.team != save->edict->v.team)
			continue;
		host_client = client;
		SV_ClientPrintf ("%s", text);
	}
	host_client = save;

	if (cls.state == ca_dedicated)
		Sys_Printf ("%s", &text[1]);
}

static void Host_Say_f (void)
{
	Host_Say (false);
}

static void Host_Say_Team_f (void)
{
	Host_Say (true);
}

static void Host_Tell_f (void)
{
	int			j;
	client_t   *client;
	client_t   *save;
	const char *p;
	char		text[MAXCMDLINE], *p2;
	qboolean	quoted;

	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (Cmd_Argc () < 3)
		return;

	p = Cmd_Args ();
	// remove quotes if present
	quoted = false;
	if (*p == '\"')
	{
		p++;
		quoted = true;
	}
	q_snprintf (text, sizeof (text), "%s: %s", host_client->name, p);

	// check length & truncate if necessary
	j = (int)strlen (text);
	if (j >= (int)sizeof (text) - 1)
	{
		text[sizeof (text) - 2] = '\n';
		text[sizeof (text) - 1] = '\0';
	}
	else
	{
		p2 = text + j;
		while ((const char *)p2 > (const char *)text && (p2[-1] == '\r' || p2[-1] == '\n' || (p2[-1] == '\"' && quoted)))
		{
			if (p2[-1] == '\"' && quoted)
				quoted = false;
			p2[-1] = '\0';
			p2--;
		}
		p2[0] = '\n';
		p2[1] = '\0';
	}

	save = host_client;
	for (j = 0, client = svs.clients; j < svs.maxclients; j++, client++)
	{
		if (!client->active || !client->spawned)
			continue;
		if (q_strcasecmp (client->name, Cmd_Argv (1)))
			continue;
		host_client = client;
		SV_ClientPrintf ("%s", text);
		break;
	}
	host_client = save;
}

/*
==================
Host_Color_f
==================
*/
static void Host_Color_f (void)
{
	const char *top, *bottom;

	if (Cmd_Argc () == 1)
	{
		// TODO : do better and print color names instead like QSS ?
		Con_Printf ("\"color\" is \"%i %i\"\n", (int)cl_topcolor.value, (int)cl_bottomcolor.value);
		Con_Printf ("color <0-13> [0-13]\n");
		return;
	}

	if (Cmd_Argc () == 2)
		top = bottom = Cmd_Argv (1);
	else
	{
		top = Cmd_Argv (1);
		bottom = Cmd_Argv (2);
	}

	if (cmd_source != src_client)
	{
		Cvar_Set ("topcolor", top);
		Cvar_Set ("bottomcolor", bottom);

		if (cls.state == ca_connected)
			Cmd_ForwardToServer ();
		return;
	}

	SV_UpdateInfo ((host_client - svs.clients) + 1, "topcolor", top);
	SV_UpdateInfo ((host_client - svs.clients) + 1, "bottomcolor", bottom);
}

/*
==================
Host_Kill_f
==================
*/
static void Host_Kill_f (void)
{
	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (sv_player->v.health <= 0)
	{
		SV_ClientPrintf ("Can't suicide -- already dead!\n");
		return;
	}

	pr_global_struct->time = qcvm->time;
	pr_global_struct->self = EDICT_TO_PROG (sv_player);
	PR_ExecuteProgram (pr_global_struct->ClientKill);
}

/*
==================
Host_Pause_f
==================
*/
static void Host_Pause_f (void)
{
	// ericw -- demo pause support (inspired by MarkV)
	if (cls.demoplayback)
	{
		cls.demopaused = !cls.demopaused;
		cl.paused = cls.demopaused;
		if (cls.demospeed == 0.f && !cls.demopaused)
			cls.demospeed = 1.f;
		return;
	}

	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}
	if (!pausable.value)
		SV_ClientPrintf ("Pause not allowed.\n");
	else
	{
		sv.paused ^= 1;

		if (sv.paused)
		{
			SV_BroadcastPrintf ("%s paused the game\n", PR_GetString (sv_player->v.netname));
		}
		else
		{
			SV_BroadcastPrintf ("%s unpaused the game\n", PR_GetString (sv_player->v.netname));
		}

		// send notification to all clients
		MSG_WriteByte (&sv.reliable_datagram, svc_setpause);
		MSG_WriteByte (&sv.reliable_datagram, sv.paused);
	}
}

//===========================================================================

/*
==================
Host_PreSpawn_f
==================
*/
static void Host_PreSpawn_f (void)
{
	if (cmd_source != src_client)
	{
		Con_Printf ("prespawn is not valid from the console\n");
		return;
	}

	if (host_client->spawned)
	{
		Con_Printf ("prespawn not valid -- already spawned\n");
		return;
	}

	// will start splurging out prespawn data
	host_client->sendsignon = 2;
	host_client->signonidx = 0;
}

/*
==================
Host_Spawn_f
==================
*/
static void Host_Spawn_f (void)
{
	int		 i;
	edict_t *ent;

	if (cmd_source != src_client)
	{
		Con_Printf ("spawn is not valid from the console\n");
		return;
	}

	if (host_client->spawned)
	{
		Con_Printf ("Spawn not valid -- already spawned\n");
		return;
	}

	host_client->knowntoqc = true;
	host_client->lastmovetime = qcvm->time;
	// run the entrance script
	if (sv.loadgame)
	{ // loaded games are fully inited already
		// if this is the last client to be connected, unpause
		sv.paused = false;
	}
	else
	{
		// set up the edict
		ent = host_client->edict;

		memset (&ent->v, 0, qcvm->progs->entityfields * 4);
		ent->v.colormap = NUM_FOR_EDICT (ent);
		ent->v.team = (host_client->colors & 15) + 1;
		ent->v.netname = PR_SetEngineString (host_client->name);

		// copy spawn parms out of the client_t
		for (i = 0; i < NUM_BASIC_SPAWN_PARMS; i++)
			(&pr_global_struct->parm1)[i] = host_client->spawn_parms[i];
		if (pr_checkextension.value)
		{ // extended spawn parms
			for (; i < NUM_TOTAL_SPAWN_PARMS; i++)
			{
				ddef_t *g = ED_FindGlobal (va ("parm%i", i + 1));
				if (g)
					qcvm->globals[g->ofs] = host_client->spawn_parms[i];
			}
		}
		/* What the player brought from the level before is on them before the game code hears of them. */
		SV_Carry_PlayerEnters ((int)(host_client - svs.clients), ent);

		// call the spawn function
		pr_global_struct->time = qcvm->time;
		pr_global_struct->self = EDICT_TO_PROG (sv_player);
		PR_ExecuteProgram (pr_global_struct->ClientConnect);

		if ((Sys_DoubleTime () - NET_QSocketGetTime (host_client->netconnection)) <= qcvm->time)
			Sys_Printf ("%s entered the game\n", host_client->name);

		PR_ExecuteProgram (pr_global_struct->PutClientInServer);
	}

	Send_Spawn_Info (host_client, sv.loadgame);

	MSG_WriteByte (&host_client->message, svc_signonnum);
	MSG_WriteByte (&host_client->message, 3);
	host_client->sendsignon = true;
}

/*
==================
Host_Begin_f
==================
*/
static void Host_Begin_f (void)
{
	if (cmd_source != src_client)
	{
		Con_Printf ("begin is not valid from the console\n");
		return;
	}

	host_client->spawned = true;
}

//===========================================================================

/*
==================
Host_Kick_f

Kicks a user off of the server
==================
*/
static void Host_Kick_f (void)
{
	const char *who;
	const char *message = NULL;
	client_t   *save;
	int			i;
	qboolean	byNumber = false;

	if (cmd_source != src_client)
	{
		if (!sv.active)
		{
			Cmd_ForwardToServer ();
			return;
		}
	}
	else if (pr_global_struct->deathmatch)
		return;

	save = host_client;

	if (Cmd_Argc () > 2 && strcmp (Cmd_Argv (1), "#") == 0)
	{
		i = atof (Cmd_Argv (2)) - 1;
		if (i < 0 || i >= svs.maxclients)
			return;
		if (!svs.clients[i].active)
			return;
		host_client = &svs.clients[i];
		byNumber = true;
	}
	else
	{
		for (i = 0, host_client = svs.clients; i < svs.maxclients; i++, host_client++)
		{
			if (!host_client->active)
				continue;
			if (q_strcasecmp (host_client->name, Cmd_Argv (1)) == 0)
				break;
		}
	}

	if (i < svs.maxclients)
	{
		if (cmd_source != src_client)
			if (cls.state == ca_dedicated)
				who = "Console";
			else
				who = cl_name.string;
		else
			who = save->name;

		// can't kick yourself!
		if (host_client == save)
			return;

		if (Cmd_Argc () > 2)
		{
			message = COM_Parse (Cmd_Args ());
			if (byNumber)
			{
				message++;				// skip the #
				while (*message == ' ') // skip white space
					message++;
				message += strlen (Cmd_Argv (2)); // skip the number
			}
			while (*message && *message == ' ')
				message++;
		}
		if (message)
			SV_ClientPrintf ("Kicked by %s: %s\n", who, message);
		else
			SV_ClientPrintf ("Kicked by %s\n", who);
		SV_DropClient (false);
	}

	host_client = save;
}

/*
===============================================================================

DEBUGGING TOOLS

===============================================================================
*/

/*
==================
Host_Give_f
==================
*/
static void Host_Give_f (void)
{
	const char *t;
	int			v;
	eval_t	   *val;

	if (cmd_source != src_client)
	{
		Cmd_ForwardToServer ();
		return;
	}

	if (pr_global_struct->deathmatch)
		return;

	t = Cmd_Argv (1);
	v = atoi (Cmd_Argv (2));

	if (strcmp (t, "all") == 0)
		sv_player->v.impulse = 9;
	else
	{
		switch (t[0])
		{
		case '0':
		case '1':
		case '2':
		case '3':
		case '4':
		case '5':
		case '6':
		case '7':
		case '8':
		case '9':
			// MED 01/04/97 added hipnotic give stuff
			if (hipnotic)
			{
				if (t[0] == '6')
				{
					if (t[1] == 'a')
						sv_player->v.items = (int)sv_player->v.items | HIT_PROXIMITY_GUN;
					else
						sv_player->v.items = (int)sv_player->v.items | IT_GRENADE_LAUNCHER;
				}
				else if (t[0] == '9')
					sv_player->v.items = (int)sv_player->v.items | HIT_LASER_CANNON;
				else if (t[0] == '0')
					sv_player->v.items = (int)sv_player->v.items | HIT_MJOLNIR;
				else if (t[0] >= '2')
					sv_player->v.items = (int)sv_player->v.items | (IT_SHOTGUN << (t[0] - '2'));
			}
			else
			{
				if (t[0] >= '2')
					sv_player->v.items = (int)sv_player->v.items | (IT_SHOTGUN << (t[0] - '2'));
			}
			break;

		case 's':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_shells1"));
				if (val)
					val->_float = v;
			}
			sv_player->v.ammo_shells = v;
			break;

		case 'n':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_nails1"));
				if (val)
				{
					val->_float = v;
					if (sv_player->v.weapon <= IT_LIGHTNING)
						sv_player->v.ammo_nails = v;
				}
			}
			else
			{
				sv_player->v.ammo_nails = v;
			}
			break;

		case 'l':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_lava_nails"));
				if (val)
				{
					val->_float = v;
					if (sv_player->v.weapon > IT_LIGHTNING)
						sv_player->v.ammo_nails = v;
				}
			}
			break;

		case 'r':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_rockets1"));
				if (val)
				{
					val->_float = v;
					if (sv_player->v.weapon <= IT_LIGHTNING)
						sv_player->v.ammo_rockets = v;
				}
			}
			else
			{
				sv_player->v.ammo_rockets = v;
			}
			break;

		case 'm':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_multi_rockets"));
				if (val)
				{
					val->_float = v;
					if (sv_player->v.weapon > IT_LIGHTNING)
						sv_player->v.ammo_rockets = v;
				}
			}
			break;

		case 'h':
			sv_player->v.health = v;
			break;

		case 'c':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_cells1"));
				if (val)
				{
					val->_float = v;
					if (sv_player->v.weapon <= IT_LIGHTNING)
						sv_player->v.ammo_cells = v;
				}
			}
			else
			{
				sv_player->v.ammo_cells = v;
			}
			break;

		case 'p':
			if (rogue)
			{
				val = GetEdictFieldValue (sv_player, ED_FindFieldOffset ("ammo_plasma"));
				if (val)
				{
					val->_float = v;
					if (sv_player->v.weapon > IT_LIGHTNING)
						sv_player->v.ammo_cells = v;
				}
			}
			break;

		// johnfitz -- give armour
		case 'a':
			if (v > 150)
			{
				sv_player->v.armortype = 0.8;
				sv_player->v.armorvalue = v;
				sv_player->v.items = sv_player->v.items - ((int)(sv_player->v.items) & (int)(IT_ARMOR1 | IT_ARMOR2 | IT_ARMOR3)) + IT_ARMOR3;
			}
			else if (v > 100)
			{
				sv_player->v.armortype = 0.6;
				sv_player->v.armorvalue = v;
				sv_player->v.items = sv_player->v.items - ((int)(sv_player->v.items) & (int)(IT_ARMOR1 | IT_ARMOR2 | IT_ARMOR3)) + IT_ARMOR2;
			}
			else if (v >= 0)
			{
				sv_player->v.armortype = 0.3;
				sv_player->v.armorvalue = v;
				sv_player->v.items = sv_player->v.items - ((int)(sv_player->v.items) & (int)(IT_ARMOR1 | IT_ARMOR2 | IT_ARMOR3)) + IT_ARMOR1;
			}
			break;
			// johnfitz

		case 'k':
			sv_player->v.items = (int)sv_player->v.items | (int)(IT_KEY1 | IT_KEY2);
			break;
		}
	}

	// johnfitz -- update currentammo to match new ammo (so statusbar updates correctly)
	switch ((int)(sv_player->v.weapon))
	{
	case IT_SHOTGUN:
	case IT_SUPER_SHOTGUN:
		sv_player->v.currentammo = sv_player->v.ammo_shells;
		break;
	case IT_NAILGUN:
	case IT_SUPER_NAILGUN:
	case RIT_LAVA_SUPER_NAILGUN:
		sv_player->v.currentammo = sv_player->v.ammo_nails;
		break;
	case IT_GRENADE_LAUNCHER:
	case IT_ROCKET_LAUNCHER:
	case RIT_MULTI_GRENADE:
	case RIT_MULTI_ROCKET:
		sv_player->v.currentammo = sv_player->v.ammo_rockets;
		break;
	case IT_LIGHTNING:
	case HIT_LASER_CANNON:
	case HIT_MJOLNIR:
		sv_player->v.currentammo = sv_player->v.ammo_cells;
		break;
	case RIT_LAVA_NAILGUN: // same as IT_AXE
		if (rogue)
			sv_player->v.currentammo = sv_player->v.ammo_nails;
		break;
	case RIT_PLASMA_GUN: // same as HIT_PROXIMITY_GUN
		if (rogue)
			sv_player->v.currentammo = sv_player->v.ammo_cells;
		if (hipnotic)
			sv_player->v.currentammo = sv_player->v.ammo_rockets;
		break;
	}
	// johnfitz
}

static edict_t *FindViewthing (void)
{
	int		 i;
	edict_t *e = NULL;

	PR_SwitchQCVM (&sv.qcvm);
	i = qcvm->num_edicts;

	if (i == qcvm->num_edicts)
	{
		for (i = 0; i < qcvm->num_edicts; i++)
		{
			e = EDICT_NUM (i);
			if (!strcmp (PR_GetString (e->v.classname), "viewthing"))
				break;
		}
	}

	if (i == qcvm->num_edicts)
	{
		for (i = 0; i < qcvm->num_edicts; i++)
		{
			e = EDICT_NUM (i);
			if (!strcmp (PR_GetString (e->v.classname), "info_player_start"))
				break;
		}
	}

	if (i == qcvm->num_edicts)
	{
		e = NULL;
		Con_Printf ("No viewthing on map\n");
	}

	PR_SwitchQCVM (NULL);
	return e;
}

/*
==================
Host_Viewmodel_f
==================
*/
static void Host_Viewmodel_f (void)
{
	edict_t	 *e;
	qmodel_t *m;

	e = FindViewthing ();
	if (!e)
		return;

	if (!*Cmd_Argv (1))
		m = NULL;
	else
	{
		m = Mod_ForName (Cmd_Argv (1), false);
		if (!m)
		{
			Con_Printf ("Can't load %s\n", Cmd_Argv (1));
			return;
		}
	}

	PR_SwitchQCVM (&sv.qcvm);
	e->v.modelindex = m ? SV_Precache_Model (m->name) : 0;
	e->v.model = PR_SetEngineString (sv.model_precache[(int)e->v.modelindex]);
	e->v.frame = 0;
	PR_SwitchQCVM (NULL);
}

/*
==================
Host_Viewframe_f
==================
*/
static void Host_Viewframe_f (void)
{
	edict_t	 *e;
	int		  f;
	qmodel_t *m;

	e = FindViewthing ();
	if (!e)
		return;
	m = cl.model_precache[(int)e->v.modelindex];
	if (m)
	{
		f = atoi (Cmd_Argv (1));
		if (f >= m->numframes)
			f = m->numframes - 1;

		e->v.frame = f;
	}
}

static void PrintFrameName (qmodel_t *m, int frame)
{
	aliashdr_t		  *hdr;
	maliasframedesc_t *pframedesc;

	hdr = (aliashdr_t *)Mod_Extradata (m);
	if (!hdr || m->type != mod_alias)
		return;
	pframedesc = &hdr->frames[frame];

	Con_Printf ("frame %i: %s\n", frame, pframedesc->name);
}

/*
==================
Host_Viewnext_f
==================
*/
static void Host_Viewnext_f (void)
{
	edict_t	 *e;
	qmodel_t *m;

	e = FindViewthing ();
	if (!e)
		return;
	m = cl.model_precache[(int)e->v.modelindex];
	if (m)
	{
		e->v.frame = e->v.frame + 1;
		if (e->v.frame >= m->numframes)
			e->v.frame = m->numframes - 1;

		PrintFrameName (m, e->v.frame);
	}
}

/*
==================
Host_Viewprev_f
==================
*/
static void Host_Viewprev_f (void)
{
	edict_t	 *e;
	qmodel_t *m;

	e = FindViewthing ();
	if (!e)
		return;

	m = cl.model_precache[(int)e->v.modelindex];
	if (m)
	{
		e->v.frame = e->v.frame - 1;
		if (e->v.frame < 0)
			e->v.frame = 0;

		PrintFrameName (m, e->v.frame);
	}
}

/*
===============================================================================

DEMO LOOP CONTROL

===============================================================================
*/

/*
==================
Host_Startdemos_f
==================
*/
static void Host_Startdemos_f (void)
{
	int i, c;

	if (cls.state == ca_dedicated)
		return;

	c = Cmd_Argc () - 1;
	if (c > MAX_DEMOS)
	{
		Con_Printf ("Max %i demos in demoloop\n", MAX_DEMOS);
		c = MAX_DEMOS;
	}
	Con_Printf ("%i demo(s) in loop\n", c);

	for (i = 1; i < c + 1; i++)
		q_strlcpy (cls.demos[i - 1], Cmd_Argv (i), sizeof (cls.demos[0]));

	if (!sv.active && cls.demonum != -1 && !cls.demoplayback)
	{
		cls.demonum = 0;
		if (!cl_startdemos.value)
		{ /* QuakeSpasm customization: */
			/* go straight to menu/console, no CL_NextDemo */
			cls.demonum = -1;
			if (cl_startmenu.value)
				Cbuf_InsertText ("menu_main\n");
			return;
		}
		CL_NextDemo ();
	}
	else
	{
		cls.demonum = -1;
	}
}

/*
==================
Host_Demos_f

Return to looping demos
==================
*/
static void Host_Demos_f (void)
{
	if (cls.state == ca_dedicated)
		return;
	if (cls.demonum == -1)
		cls.demonum = 1;
	CL_Disconnect_f ();
	CL_NextDemo ();
}

/*
==================
Host_Stopdemo_f

Return to looping demos
==================
*/
static void Host_Stopdemo_f (void)
{
	if (cls.state == ca_dedicated)
		return;
	if (!cls.demoplayback)
		return;
	CL_StopPlayback ();
	CL_Disconnect ();
}

/*
==================
Host_Resetdemos

Clear looping demo list (called on game change)
==================
*/
void Host_Resetdemos (void)
{
	memset (cls.demos, 0, sizeof (cls.demos));
	cls.demonum = 0;
}

static void Info_ClientPrint_Callback (void *ctx, const char *key, const char *val)
{
	SV_ClientPrintf ("%20s: %s\n", key, val);
}

static void Host_Serverinfo_f (void)
{
	// serverinfo command
	if (cmd_source == src_client)
	{
		Info_Enumerate (svs.serverinfo, Info_ClientPrint_Callback, NULL);
		return;
	}
	if (Cmd_Argc () != 3)
	{
		Con_Printf ("Serverinfo:\n");
		if (cls.state >= ca_connected && cmd_source != src_client)
			Info_Print (cl.serverinfo);
		else
			Info_Print (svs.serverinfo);
	}
	else if (cmd_source == src_command)
	{
		const char *key = Cmd_Argv (1);
		const char *val = Cmd_Argv (2);
		if (*key == '*')
		{
			Con_Printf ("Refusing to set key \"%s\"\n", key);
			return;
		}
		SV_UpdateInfo (0, key, val);
	}
	else
		Con_Printf ("Serverinfo may not be changed here\n");
}

static void Host_Setinfo_f (void)
{
	const char *key = Cmd_Argv (1);
	const char *val = Cmd_Argv (2);

	if (cmd_source == src_client)
	{ // clc_stringcmd version
		if (Cmd_Argc () != 3)
		{
			SV_ClientPrintf ("Your Serverside User Info:\n");
			Info_Enumerate (host_client->userinfo, Info_ClientPrint_Callback, NULL);
		}
		else
		{
			if (*key == '*')
				return; // users may not change * keys (beyond initial connection anyway).
			SV_UpdateInfo ((host_client - svs.clients) + 1, key, val);
		}
	}
	else
	{ // console version
		if (Cmd_Argc () != 3)
		{
			Con_Printf ("User Info:\n");
			Info_Print (cls.userinfo);
		}
		else
		{
			cvar_t *var = Cvar_FindVar (key);
			if (var && var->flags & CVAR_USERINFO)
				Cvar_Set (key, val);
			else
			{
				Info_SetKey (cls.userinfo, sizeof (cls.userinfo), key, val);
				if (cls.state == ca_connected)
					Cmd_ForwardToServer ();
			}
		}
	}
}
static void Host_User_f (void)
{
	/*if (sv.active)
	{
		int i;
		if (Cmd_Argc() == 2)
		{
			i = atoi(Cmd_Argv(1));

			if (i >= cl.maxclients)
				return;	//not a valid slot.

			Con_Printf("User %i (%s):\n", i, svs.clients[i].name);
			Info_Print(svs.clients[i].userinfo);
		}
		else
		{
			for (i = 0; i < svs.maxclients; i++)
			{
				if (*svs.clients[i].name)
				{
					Con_Printf("User %i (%s):\n", i, svs.clients[i].name);
					Info_Print(svs.clients[i].userinfo);
				}
			}
		}
	}
	else*/
	if (cls.state == ca_connected)
	{
		int i;
		if (Cmd_Argc () == 2)
		{
			i = atoi (Cmd_Argv (1));

			if (i >= cl.maxclients)
				return; // not a valid slot.

			Con_Printf ("User %i (%s):\n", i, cl.scores[i].name);
			Info_Print (cl.scores[i].userinfo);
		}
		else
		{
			for (i = 0; i < cl.maxclients; i++)
			{
				if (*cl.scores[i].name)
				{
					Con_Printf ("User %i (%s):\n", i, cl.scores[i].name);
					Info_Print (cl.scores[i].userinfo);
				}
			}
		}
	}
}

//=============================================================================

/*
==================
Host_InitCommands
==================
*/
void Host_InitCommands (void)
{
	Host_InitSaveThread ();

	Cmd_AddCommand ("maps", Host_Maps_f); // johnfitz
	Cmd_AddCommand ("skies", Host_Skies_f);
	Cmd_AddCommand ("mods", Host_Mods_f);		// johnfitz
	Cmd_AddCommand ("games", Host_Mods_f);		// as an alias to "mods" -- S.A. / QuakeSpasm
	Cmd_AddCommand ("mapname", Host_Mapname_f); // johnfitz
	Cmd_AddCommand ("randmap", Host_Randmap_f); // ericw

	Cmd_AddCommand_ClientCommand ("serverinfo", Host_Serverinfo_f); // spike
	Cmd_AddCommand_ClientCommand ("setinfo", Host_Setinfo_f);		// spike
	Cmd_AddCommand ("user", Host_User_f);							// spike

	Cmd_AddCommand ("status", Host_Status_f);
	Cmd_AddCommand ("quit", Host_Quit_f);
	Cmd_AddCommand ("god", Host_God_f);
	Cmd_AddCommand ("notarget", Host_Notarget_f);
	Cmd_AddCommand ("fly", Host_Fly_f);
	Cmd_AddCommand ("map", Host_Map_f);
	Cmd_AddCommand ("restart", Host_Restart_f);
	Cmd_AddCommand ("changelevel", Host_Changelevel_f);
	Cmd_AddCommand ("connect", Host_Connect_f);
	Cmd_AddCommand ("reconnect", Host_Reconnect_f);
	Cmd_AddCommand ("name", Host_Name_f);
	Cmd_AddCommand ("noclip", Host_Noclip_f);
	Cmd_AddCommand ("setpos", Host_SetPos_f); // QuakeSpasm

	Cmd_AddCommand ("say", Host_Say_f);
	Cmd_AddCommand ("say_team", Host_Say_Team_f);
	Cmd_AddCommand ("tell", Host_Tell_f);
	Cmd_AddCommand ("color", Host_Color_f);
	Cmd_AddCommand ("kill", Host_Kill_f);
	Cmd_AddCommand ("pause", Host_Pause_f);
	Cmd_AddCommand ("spawn", Host_Spawn_f);
	Cmd_AddCommand ("begin", Host_Begin_f);
	Cmd_AddCommand ("prespawn", Host_PreSpawn_f);
	Cmd_AddCommand ("kick", Host_Kick_f);
	Cmd_AddCommand ("ping", Host_Ping_f);
	Cmd_AddCommand ("load", Host_Loadgame_f);
	Cmd_AddCommand ("fastload", Host_Loadgame_f);
	Cmd_AddCommand ("save", Host_Savegame_f);
	Cmd_AddCommand ("give", Host_Give_f);

	Cmd_AddCommand ("startdemos", Host_Startdemos_f);
	Cmd_AddCommand ("demos", Host_Demos_f);
	Cmd_AddCommand ("stopdemo", Host_Stopdemo_f);

	Cmd_AddCommand ("viewmodel", Host_Viewmodel_f);
	Cmd_AddCommand ("viewframe", Host_Viewframe_f);
	Cmd_AddCommand ("viewnext", Host_Viewnext_f);
	Cmd_AddCommand ("viewprev", Host_Viewprev_f);

	Cmd_AddCommand ("mcache", Mod_Print);
}
