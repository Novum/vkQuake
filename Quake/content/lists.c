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
#include "lists.h"
#include "core/q_ctype.h"
#include "core/json.h"

#define MIN_BSP_MAP_SIZE (32 * 1024)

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

void SaveList_Add (const char *name)
{
	FileList_Add (name, &savelist);
}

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

void Content_InitCommands (void)
{
	Cmd_AddCommand ("maps", Host_Maps_f); // johnfitz
	Cmd_AddCommand ("skies", Host_Skies_f);
	Cmd_AddCommand ("mods", Host_Mods_f);  // johnfitz
	Cmd_AddCommand ("games", Host_Mods_f); // as an alias to "mods" -- S.A. / QuakeSpasm
}
