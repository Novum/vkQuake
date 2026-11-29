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

#include "quakedef.h"
#include "content/lists.h"
#include "maps.h"
#include "list.h"
#include "input/sdl.h"

//=============================================================================
/* MAPS MENU (from Ironwail) */

/*
================
M_DrawEllipsisBar
================
*/
static void M_DrawEllipsisBar (cb_context_t *cbx, int x, int y, int cols)
{
	while (cols > 0)
	{
		Draw_Character (cbx, x, y, '.' | 0x80);
		cols -= 2;
		x += CHARACTER_SIZE * 2;
	}
}

typedef struct
{
	const char			  *name;
	const filelist_item_t *source;
	int					   mapidx;
	qboolean			   active;
} mapitem_t;

static struct
{
	int				 cursor;
	int				 scroll;
	int				 numitems;
	int				 mapcount; // not all items represent actual maps!
	int				 prev_cursor;
	menuticker_t	 ticker;
	menulistlayout_t layout;
	mapitem_t		*items;
	struct
	{
		int	 len;
		char text[33];
	} search;
} mapsmenu;

static const char *M_Maps_GetMessage (const mapitem_t *item)
{
	if (!item->source)
		return item->name;
	return ExtraMaps_GetMessage (item->source);
}

static qboolean M_Maps_IsActive (const char *map)
{
	return cls.state == ca_connected && cls.signon == SIGNONS && !strcmp (cl.mapname, map);
}

static void M_Maps_AddDecoration (const char *text)
{
	mapitem_t item;
	memset (&item, 0, sizeof (item));
	item.name = text;
	item.mapidx = -1;
	VEC_PUSH (mapsmenu.items, item);
	mapsmenu.numitems++;
}

static void M_Maps_AddSeparator (maptype_t before, maptype_t after)
{
#define QBAR "\35\36\37"

	if (after >= MAPTYPE_ID_START)
	{
		if (before < MAPTYPE_ID_START)
		{
			M_Maps_AddDecoration ("");
			M_Maps_AddDecoration (QBAR " Original Quake levels " QBAR);
		}
		M_Maps_AddDecoration ("");
	}
	else if (after >= MAPTYPE_CUSTOM_ID_START && before < MAPTYPE_CUSTOM_ID_START)
	{
		M_Maps_AddDecoration ("");
		M_Maps_AddDecoration (QBAR " Custom Quake levels " QBAR);
		M_Maps_AddDecoration ("");
	}
	else if (after >= MAPTYPE_MOD_START && before < MAPTYPE_MOD_START)
	{
		M_Maps_AddDecoration ("");
		M_Maps_AddDecoration (QBAR " Official mod levels " QBAR);
		M_Maps_AddDecoration ("");
	}

#undef QBAR
}

static qboolean M_Maps_IsSelectable (int index)
{
	return mapsmenu.items[index].source != NULL;
}

static qboolean M_Maps_Match (int index)
{
	return mapsmenu.items[index].mapidx >= 0 && ExtraMaps_Match (mapsmenu.items[index].source, mapsmenu.search.text);
}

static void M_Maps_ClearSearch (void)
{
	mapsmenu.search.len = 0;
	mapsmenu.search.text[0] = '\0';
}

static int M_Maps_GetOverflow (void)
{
	return mapsmenu.numitems - mapsmenu.layout.rows;
}

static void M_Maps_ClampScroll (void)
{
	mapsmenu.scroll = CLAMP (0, mapsmenu.scroll, q_max (M_Maps_GetOverflow (), 0));
}

static void M_Maps_AutoScroll (void)
{
	if (mapsmenu.numitems <= mapsmenu.layout.rows)
		return;
	if (mapsmenu.cursor < mapsmenu.scroll)
	{
		mapsmenu.scroll = mapsmenu.cursor;
		// show decorations right above the selected item (e.g. a section header)
		while (mapsmenu.scroll > 0 && mapsmenu.scroll > mapsmenu.cursor - mapsmenu.layout.rows + 1 && !M_Maps_IsSelectable (mapsmenu.scroll - 1))
			--mapsmenu.scroll;
	}
	else if (mapsmenu.cursor >= mapsmenu.scroll + mapsmenu.layout.rows)
		mapsmenu.scroll = mapsmenu.cursor - mapsmenu.layout.rows + 1;
	M_Maps_ClampScroll ();
}

static void M_Maps_UpdateLayout (void)
{
	if (M_ListLayout (&mapsmenu.layout))
	{
		M_Maps_ClampScroll ();
		M_Maps_AutoScroll ();
	}
}

static void M_Maps_CenterCursor (void)
{
	if (mapsmenu.cursor >= mapsmenu.layout.rows)
		mapsmenu.scroll = mapsmenu.cursor - mapsmenu.layout.rows / 2; // keep centered
	else
		mapsmenu.scroll = 0;
	M_Maps_ClampScroll ();
}

static qboolean M_Maps_SelectNextMatch (qboolean (*match_fn) (int idx), int start, int dir, qboolean wrap)
{
	int i, j;

	if (mapsmenu.numitems <= 0)
		return false;

	if (!wrap)
		start = CLAMP (0, start, mapsmenu.numitems - 1);

	for (i = 0, j = start; i < mapsmenu.numitems; i++, j += dir)
	{
		if (j < 0)
		{
			if (!wrap)
				return false;
			j = mapsmenu.numitems - 1;
		}
		else if (j >= mapsmenu.numitems)
		{
			if (!wrap)
				return false;
			j = 0;
		}
		if (!M_Maps_IsSelectable (j))
			continue;
		if (!match_fn || match_fn (j))
		{
			mapsmenu.cursor = j;
			M_Maps_AutoScroll ();
			return true;
		}
	}

	return false;
}

static qboolean M_Maps_SelectNextSearchMatch (int start, int dir)
{
	return M_Maps_SelectNextMatch (M_Maps_Match, start, dir, true);
}

static qboolean M_Maps_SelectNextActive (int start, int dir, qboolean wrap)
{
	return M_Maps_SelectNextMatch (NULL, start, dir, wrap);
}

static void M_Maps_UpdateMouseSelection (void)
{
	if (mapsmenu.cursor < mapsmenu.scroll)
		M_Maps_SelectNextActive (mapsmenu.scroll, 1, false);
	else if (mapsmenu.cursor >= mapsmenu.scroll + mapsmenu.layout.rows)
		M_Maps_SelectNextActive (mapsmenu.scroll + mapsmenu.layout.rows - 1, -1, false);
}

static void M_Maps_Init (void)
{
	int				 i, active;
	maptype_t		 type, prev_type;
	filelist_item_t *item;

	M_Maps_ClearSearch ();
	mapsmenu.cursor = -1;
	mapsmenu.scroll = 0;
	mapsmenu.numitems = 0;
	mapsmenu.mapcount = 0;
	VEC_CLEAR (mapsmenu.items);

	M_Ticker_Init (&mapsmenu.ticker);

	for (i = 0, active = -1, prev_type = (maptype_t)-1; (item = ExtraMaps_NextLevel (&i)) != NULL;)
	{
		mapitem_t map;

		type = ExtraMaps_GetType (item);
		if (prev_type != (maptype_t)-1 && prev_type != type)
			M_Maps_AddSeparator (prev_type, type);
		prev_type = type;

		map.name = item->name;
		map.active = M_Maps_IsActive (item->name);
		map.source = item;
		map.mapidx = mapsmenu.mapcount++;
		if (map.active)
			active = VEC_SIZE (mapsmenu.items);
		if ((map.active && !cls.demoplayback) || (mapsmenu.cursor == -1 && ExtraMaps_IsStart (type)))
			mapsmenu.cursor = VEC_SIZE (mapsmenu.items);
		VEC_PUSH (mapsmenu.items, map);
		mapsmenu.numitems++;
	}

	if (mapsmenu.cursor == -1)
		mapsmenu.cursor = (active != -1) ? active : 0;

	M_Maps_UpdateLayout ();
	M_Maps_CenterCursor ();

	mapsmenu.prev_cursor = mapsmenu.cursor;
}

void M_Menu_Maps_f (void)
{
	M_MenuChanged ();
	IN_DeactivateForMenu ();
	key_dest = key_menu;
	m_state = m_maps;
	m_entersound = true;
	M_Maps_Init ();
}

void M_Menu_Maps_Cmd_f (void)
{
	M_Menu_Maps_f ();

	// handle optional map argument
	if (Cmd_Argc () >= 2)
	{
		char   mapname[MAX_QPATH];
		size_t i;

		COM_StripExtension (Cmd_Argv (1), mapname, sizeof (mapname));

		for (i = 0; i < VEC_SIZE (mapsmenu.items); i++)
			if (q_strcasecmp (mapname, mapsmenu.items[i].name) == 0)
				break;

		if (i == VEC_SIZE (mapsmenu.items))
		{
			Con_SafePrintf ("Couldn't find map \"%s\".\n", mapname);
			return;
		}

		mapsmenu.cursor = i;
		M_Maps_UpdateLayout ();
		M_Maps_CenterCursor ();
		M_OpenSkillMenu (mapname);
	}
}

static void M_Maps_UpdateMouse (void)
{
	int i, yrel, numvis;

	yrel = M_ListMouseY (&mapsmenu.layout);
	numvis = q_min (mapsmenu.scroll + mapsmenu.layout.rows, mapsmenu.numitems) - mapsmenu.scroll;
	if (!numvis || yrel < 0)
		return;
	i = yrel / CHARACTER_SIZE;
	if (i >= numvis)
		return;

	i += mapsmenu.scroll;
	if (!M_ListHover (&mapsmenu.cursor, i, M_Maps_IsSelectable (i)))
		return;
	if (mapsmenu.cursor == i)
		return;

	if (!M_Maps_IsSelectable (i))
	{
		// snap to the closest selectable item instead (from Ironwail)
		int firstvis = mapsmenu.scroll;
		int before, after;
		yrel += firstvis * CHARACTER_SIZE;

		for (before = i - 1; before >= firstvis; before--)
			if (M_Maps_IsSelectable (before))
				break;
		for (after = i + 1; after < firstvis + numvis; after++)
			if (M_Maps_IsSelectable (after))
				break;

		if (before >= firstvis && after < firstvis + numvis)
		{
			int distbefore = yrel - CHARACTER_SIZE / 2 - before * CHARACTER_SIZE;
			int distafter = after * CHARACTER_SIZE + CHARACTER_SIZE / 2 - yrel;
			i = distbefore < distafter ? before : after;
		}
		else if (before >= firstvis)
			i = before;
		else if (after < firstvis + numvis)
			i = after;
		else
			return;

		if (mapsmenu.cursor == i)
			return;
	}

	mapsmenu.cursor = i;
}

void M_Maps_Draw (cb_context_t *cbx)
{
	const char *str;
	int			x, y, i, j, cols;
	int			firstvis, numvis;
	int			firstvismap, numvismaps;
	int			namecols, desccols;

	M_Maps_UpdateLayout ();
	M_Maps_UpdateMouse ();

	x = mapsmenu.layout.x;
	cols = mapsmenu.layout.cols;
	namecols = mapsmenu.layout.namecols;
	desccols = cols - 1 - namecols;

	if (mapsmenu.prev_cursor != mapsmenu.cursor)
	{
		mapsmenu.prev_cursor = mapsmenu.cursor;
		M_Ticker_Init (&mapsmenu.ticker);
	}
	else
		M_Ticker_Update (&mapsmenu.ticker);

	// to trigger scroll faster
	M_Ticker_Update (&mapsmenu.ticker);

	M_PrintWhite (cbx, x, mapsmenu.layout.top - 24, "Levels");
	M_DrawQuakeBar (cbx, x - CHARACTER_SIZE, mapsmenu.layout.top - 16, namecols + 1);
	M_DrawQuakeBar (cbx, x + namecols * CHARACTER_SIZE, mapsmenu.layout.top - 16, cols + 1 - namecols);

	y = mapsmenu.layout.top;

	firstvismap = -1;
	numvismaps = 0;
	firstvis = mapsmenu.scroll;
	numvis = q_min (firstvis + mapsmenu.layout.rows, mapsmenu.numitems) - firstvis;
	for (i = 0; i < numvis; i++)
	{
		int				 idx = i + firstvis;
		const mapitem_t *item = &mapsmenu.items[idx];
		const char		*message = M_Maps_GetMessage (item);
		int				 mask = item->active ? 128 : 0;
		qboolean		 selected = (idx == mapsmenu.cursor);

		if (!item->source)
		{
			M_PrintWhite (cbx, x + (cols - strlen (item->name)) / 2 * CHARACTER_SIZE, y + i * CHARACTER_SIZE, item->name);
		}
		else
		{
			char buf[256];
			if (mapsmenu.search.len > 0)
				COM_TintSubstring (item->name, mapsmenu.search.text, buf, sizeof (buf));
			else
				q_strlcpy (buf, item->name, sizeof (buf));

			if (firstvismap == -1)
				firstvismap = item->mapidx;
			numvismaps++;

			for (j = 0; j < namecols - 2 && buf[j]; j++)
				Draw_Character (cbx, x + j * CHARACTER_SIZE, y + i * CHARACTER_SIZE, buf[j] ^ mask);

			if (!message || message[0])
			{
				if (!message) // still parsing, show a fully dotted line
				{
					int dots = q_min (desccols, (int)sizeof (buf) - 1);
					memset (buf, '.' | 0x80, dots);
					buf[dots] = '\0';
				}
				else if (mapsmenu.search.len > 0)
					COM_TintSubstring (message, mapsmenu.search.text, buf, sizeof (buf));
				else
					q_strlcpy (buf, message, sizeof (buf));

				GL_SetCanvasColor (1, 1, 1, 0.375f);
				for (/**/; j < namecols; j++)
					Draw_Character (cbx, x + j * CHARACTER_SIZE, y + i * CHARACTER_SIZE, '.' | mask);
				if (message)
					GL_SetCanvasColor (1, 1, 1, 1);

				M_PrintScroll (
					cbx, x + namecols * CHARACTER_SIZE, y + i * CHARACTER_SIZE, desccols * CHARACTER_SIZE, buf, selected ? mapsmenu.ticker.scroll_time : 0.0,
					true);

				if (!message)
					GL_SetCanvasColor (1, 1, 1, 1);
			}
		}

		if (selected)
			Draw_Character (cbx, x - CHARACTER_SIZE, y + i * CHARACTER_SIZE, 12 + ((int)(realtime * 4) & 1));
	}

	str = va ("%d-%d of %d", firstvismap + 1, firstvismap + numvismaps, mapsmenu.mapcount);
	M_Print (cbx, x + (cols - strlen (str)) * CHARACTER_SIZE, mapsmenu.layout.top - 24, str);

	if (M_Maps_GetOverflow () > 0)
	{
		M_DrawScrollbar (
			cbx, x + cols * CHARACTER_SIZE - CHARACTER_SIZE, y + CHARACTER_SIZE, (float)mapsmenu.scroll / (float)M_Maps_GetOverflow (),
			mapsmenu.layout.rows - 2);

		if (mapsmenu.scroll > 0)
			M_DrawEllipsisBar (cbx, x, y - CHARACTER_SIZE, cols);
		if (mapsmenu.scroll + mapsmenu.layout.rows < mapsmenu.numitems)
			M_DrawEllipsisBar (cbx, x, y + mapsmenu.layout.rows * CHARACTER_SIZE, cols);
	}

	if (mapsmenu.search.len > 0)
	{
		int ofs = q_max (0, mapsmenu.search.len + 1 - namecols);
		int cy = y + mapsmenu.layout.rows * CHARACTER_SIZE + 4;
		M_DrawTextBox (cbx, x - CHARACTER_SIZE, cy - CHARACTER_SIZE, namecols, 1);
		for (i = ofs; i < mapsmenu.search.len; i++)
			Draw_Character (cbx, x + (i - ofs) * CHARACTER_SIZE, cy, mapsmenu.search.text[i]);
		Draw_Character (cbx, x + (i - ofs) * CHARACTER_SIZE, cy, 10 + ((int)(realtime * 4) & 1));
	}
}

static qboolean M_Maps_ListKey (int key)
{
	qboolean overflow = M_Maps_GetOverflow () > 0;

	switch (key)
	{
	case K_BACKSPACE:
		if (mapsmenu.search.len)
		{
			if (keydown[K_CTRL])
				M_Maps_ClearSearch ();
			else
			{
				mapsmenu.search.len--;
				mapsmenu.search.text[mapsmenu.search.len] = '\0';
			}
			return true;
		}
		return false;

	case K_ESCAPE:
	case K_BBUTTON:
	case K_MOUSE4:
	case K_MOUSE2:
		if (mapsmenu.search.len)
		{
			M_Maps_ClearSearch ();
			return true;
		}
		return false;

	case K_HOME:
	case K_KP_HOME:
		S_LocalSound ("misc/menu1.wav");
		if (mapsmenu.search.len)
			M_Maps_SelectNextSearchMatch (0, 1);
		else
		{
			M_Maps_SelectNextActive (0, 1, false);
			mapsmenu.scroll = 0;
			M_Maps_AutoScroll ();
		}
		return true;

	case K_END:
	case K_KP_END:
		S_LocalSound ("misc/menu1.wav");
		if (mapsmenu.search.len)
			M_Maps_SelectNextSearchMatch (mapsmenu.numitems - 1, -1);
		else
			M_Maps_SelectNextActive (mapsmenu.numitems - 1, -1, false);
		return true;

	case K_PGDN:
	case K_KP_PGDN:
		S_LocalSound ("misc/menu1.wav");
		if (mapsmenu.search.len)
			M_Maps_SelectNextSearchMatch (mapsmenu.cursor + 1, 1);
		else
		{
			qboolean sel;
			if (mapsmenu.cursor - mapsmenu.scroll < mapsmenu.layout.rows - 1)
				sel = M_Maps_SelectNextActive (mapsmenu.scroll + mapsmenu.layout.rows - 1, 1, false);
			else
				sel = M_Maps_SelectNextActive (mapsmenu.cursor + mapsmenu.layout.rows - 1, 1, false);
			if (!sel)
				M_Maps_SelectNextActive (mapsmenu.numitems - 1, -1, false);
		}
		return true;

	case K_PGUP:
	case K_KP_PGUP:
		S_LocalSound ("misc/menu1.wav");
		if (mapsmenu.search.len)
			M_Maps_SelectNextSearchMatch (mapsmenu.cursor - 1, -1);
		else
		{
			qboolean sel;
			if (mapsmenu.cursor > mapsmenu.scroll)
				sel = M_Maps_SelectNextActive (mapsmenu.scroll, -1, false);
			else
				sel = M_Maps_SelectNextActive (mapsmenu.cursor - mapsmenu.layout.rows + 1, -1, false);
			if (!sel)
				M_Maps_SelectNextActive (0, 1, false);
		}
		return true;

	case K_UPARROW:
	case K_KP_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		if (mapsmenu.search.len)
			M_Maps_SelectNextSearchMatch (mapsmenu.cursor - 1, -1);
		else
			M_Maps_SelectNextActive (mapsmenu.cursor - 1, -1, true);
		return true;

	case K_DOWNARROW:
	case K_KP_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		if (mapsmenu.search.len)
			M_Maps_SelectNextSearchMatch (mapsmenu.cursor + 1, 1);
		else
			M_Maps_SelectNextActive (mapsmenu.cursor + 1, 1, true);
		return true;

	case K_MWHEELUP:
		if (!overflow)
			return false;
		mapsmenu.scroll -= 3;
		M_Maps_ClampScroll ();
		M_Maps_UpdateMouseSelection ();
		return true;

	case K_MWHEELDOWN:
		if (!overflow)
			return false;
		mapsmenu.scroll += 3;
		M_Maps_ClampScroll ();
		M_Maps_UpdateMouseSelection ();
		return true;

	default:
		return false;
	}
}

void M_Maps_Key (int key)
{
	M_Maps_UpdateLayout ();
	if (M_Maps_ListKey (key))
		return;

	if (M_Ticker_Key (&mapsmenu.ticker, key))
		return;

	switch (key)
	{
	case K_MOUSE2:
	case K_ESCAPE:
	case K_BBUTTON:
		M_Menu_SinglePlayer_f ();
		break;

	case K_MOUSE1:
		if (M_DragListScrollbar (M_Maps_GetOverflow (), &mapsmenu.scroll))
		{
			M_Maps_ClampScroll ();
			M_Maps_UpdateMouseSelection ();
			break;
		}
		/* fall through */
	case K_ENTER:
	case K_KP_ENTER:
	case K_ABUTTON:
		if (mapsmenu.numitems > 0 && mapsmenu.items[mapsmenu.cursor].source)
		{
			const char *mapname = mapsmenu.items[mapsmenu.cursor].name;
			M_Maps_ClearSearch ();
			m_entersound = true;
			M_OpenSkillMenu (mapname);
		}
		else
			S_LocalSound ("misc/menu3.wav");
		break;

	default:
		break;
	}
}

void M_Maps_Char (int key)
{
	int start;

	if (mapsmenu.numitems <= 0)
		return;

	// don't allow starting with a space
	if (mapsmenu.search.len <= 0 && key == ' ')
		return;

	if (mapsmenu.search.len >= (int)sizeof (mapsmenu.search.text) - 1)
	{
		S_LocalSound ("misc/menu2.wav");
		return;
	}

	mapsmenu.search.text[mapsmenu.search.len++] = (char)key;
	mapsmenu.search.text[mapsmenu.search.len] = '\0';

	if (mapsmenu.cursor < 0)
		mapsmenu.cursor = 0;

	start = mapsmenu.cursor;
	if (mapsmenu.search.len == 1)
		start++;

	if (!M_Maps_SelectNextSearchMatch (start, 1))
	{
		mapsmenu.search.len--;
		mapsmenu.search.text[mapsmenu.search.len] = '\0';
		S_LocalSound ("misc/menu2.wav");
	}
}

qboolean M_Maps_TextEntry (void)
{
	return true;
}
