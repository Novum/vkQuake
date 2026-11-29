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
#include "mods.h"
#include "list.h"
#include "content/addons.h"
#include "input/sdl.h"

//=============================================================================
/* MODS MENU */

typedef struct
{
	char		   dir[MAX_QPATH];
	char		   name[128];
	const addon_t *addon;
	qboolean	   installed;
	qboolean	   update;
	char		   version[64];
	int			   source;
} moditem_t;

static struct
{
	menulistlayout_t layout;
	moditem_t		*items;
	int				 cursor, scroll, prev_cursor;
	unsigned int	 revision;
	menuticker_t	 ticker;
	char			 search[33];
	double			 search_time, error_time;
	qboolean		 details, cancelling;
	int				 action;
} modsmenu;

static qboolean M_Mods_Selectable (int index)
{
	return index >= 0 && index < (int)VEC_SIZE (modsmenu.items) && modsmenu.items[index].dir[0];
}

static void M_Mods_SetScroll (int scroll)
{
	int count = (int)VEC_SIZE (modsmenu.items);
	modsmenu.scroll = CLAMP (0, scroll, q_max (0, count - modsmenu.layout.rows));
	int first = modsmenu.scroll;
	int last = q_min (count - 1, modsmenu.scroll + modsmenu.layout.rows - 1);
	int cursor = CLAMP (first, modsmenu.cursor, last);
	for (int i = cursor; i <= last; i++)
		if (M_Mods_Selectable (i))
		{
			modsmenu.cursor = i;
			return;
		}
	for (int i = cursor - 1; i >= first; i--)
		if (M_Mods_Selectable (i))
		{
			modsmenu.cursor = i;
			return;
		}
	modsmenu.cursor = -1;
}

static void M_Mods_Scroll (void)
{
	if (modsmenu.cursor >= 0 && modsmenu.cursor < modsmenu.scroll)
	{
		modsmenu.scroll = modsmenu.cursor;
		while (modsmenu.scroll > 0 && !M_Mods_Selectable (modsmenu.scroll - 1))
			modsmenu.scroll--;
	}
	if (modsmenu.cursor >= modsmenu.scroll + modsmenu.layout.rows)
		modsmenu.scroll = modsmenu.cursor - modsmenu.layout.rows + 1;
	modsmenu.scroll = CLAMP (0, modsmenu.scroll, q_max (0, (int)VEC_SIZE (modsmenu.items) - modsmenu.layout.rows));
}

static qboolean M_Mods_Select (int start, int direction, qboolean wrap, qboolean search)
{
	int count = (int)VEC_SIZE (modsmenu.items);
	if (!wrap)
		start = CLAMP (0, start, count - 1);
	for (int i = 0, index = start; i < count; i++, index += direction)
	{
		if (index < 0 || index >= count)
		{
			if (!wrap)
				return false;
			index = index < 0 ? count - 1 : 0;
		}
		if (!M_Mods_Selectable (index))
			continue;
		moditem_t *item = &modsmenu.items[index];
		if (search && !q_strcasestr (item->dir, modsmenu.search) && !q_strcasestr (item->name, modsmenu.search))
			continue;
		modsmenu.cursor = index;
		M_Mods_Scroll ();
		return true;
	}
	return false;
}

static int M_Mods_Compare (const void *a, const void *b)
{
	const moditem_t *left = a, *right = b;
	int				 result = q_strcasecmp (left->name, right->name);
	return result ? result : q_strcasecmp (left->dir, right->dir);
}

static void M_Mods_Heading (const char *text)
{
	moditem_t item = {0};
	q_strlcpy (item.name, text, sizeof (item.name));
	VEC_PUSH (modsmenu.items, item);
}

static void M_Mods_Build (qboolean reset)
{
	M_ListLayout (&modsmenu.layout);
	char selected[MAX_QPATH] = "";
	int	 selected_source = -1;
	if (!reset && M_Mods_Selectable (modsmenu.cursor))
	{
		const moditem_t *item = &modsmenu.items[modsmenu.cursor];
		q_strlcpy (selected, item->dir, sizeof (selected));
		selected_source = item->source;
	}
	VEC_CLEAR (modsmenu.items);
	for (int source = 0; source <= ADDON_SOURCE_COUNT; source++)
	{
		moditem_t *section = NULL;
		qboolean   installed = source == ADDON_SOURCE_COUNT;
		if (!installed)
		{
			int			   count;
			const addon_t *addons = Addons_List (source, &count);
			for (int i = 0; i < count; i++)
			{
				if (Addons_FindInstalled (&addons[i]))
					continue;
				moditem_t item = {0};
				q_strlcpy (item.dir, addons[i].dir, sizeof (item.dir));
				q_strlcpy (item.name, addons[i].name, sizeof (item.name));
				item.addon = &addons[i];
				item.source = source;
				VEC_PUSH (section, item);
			}
		}
		else
		{
			for (filelist_item_t *local = modlist; local; local = local->next)
			{
				moditem_t	item = {0};
				char		revision[17];
				const char *name = Modlist_GetFullName (local);
				q_strlcpy (item.dir, local->name, sizeof (item.dir));
				q_strlcpy (item.name, name ? name : local->name, sizeof (item.name));
				item.installed = true;
				item.source = Addons_InstalledInfo (item.dir, item.version, sizeof (item.version), revision);
				for (int provider = 0; provider < ADDON_SOURCE_COUNT && !item.addon; provider++)
				{
					if (item.source >= 0 && provider != item.source)
						continue;
					int			   count;
					const addon_t *addons = Addons_List (provider, &count);
					for (int i = 0; i < count; i++)
						if (Addons_FindInstalled (&addons[i]) == local)
						{
							item.addon = &addons[i];
							item.update = item.source == provider && strcmp (revision, addons[i].revision);
							q_strlcpy (item.name, addons[i].name, sizeof (item.name));
							break;
						}
				}
				VEC_PUSH (section, item);
			}
		}
		if (!installed || VEC_SIZE (section))
		{
			if (VEC_SIZE (section) > 1)
				qsort (section, VEC_SIZE (section), sizeof (*section), M_Mods_Compare);
			if (VEC_SIZE (modsmenu.items))
				M_Mods_Heading ("");
			M_Mods_Heading (installed ? "\35\36\37 Installed \35\36\37" : va ("\35\36\37 %s downloads \35\36\37", Addons_SourceName (source)));
			M_Mods_Heading ("");
			for (size_t i = 0; i < VEC_SIZE (section); i++)
				VEC_PUSH (modsmenu.items, section[i]);
		}
		VEC_FREE (section);
	}
	modsmenu.cursor = -1;
	if (reset)
	{
		modsmenu.scroll = 0;
		modsmenu.search[0] = 0;
		modsmenu.details = false;
	}
	for (size_t i = 0; i < VEC_SIZE (modsmenu.items); i++)
		if (selected[0] && selected_source == modsmenu.items[i].source && !q_strcasecmp (selected, modsmenu.items[i].dir))
			modsmenu.cursor = (int)i;
	if (modsmenu.cursor < 0)
	{
		modsmenu.details = false;
		M_Mods_Select (0, 1, false, false);
	}
	if (M_Mods_Selectable (modsmenu.cursor) && !modsmenu.items[modsmenu.cursor].update)
		modsmenu.action = 0;
	modsmenu.revision = Addons_Revision ();
	M_Ticker_Init (&modsmenu.ticker);
	M_Mods_Scroll ();
}

static void M_Mods_Sync (void)
{
	if (M_ListLayout (&modsmenu.layout))
		M_Mods_Scroll ();
	if (modsmenu.revision != Addons_Revision ())
		M_Mods_Build (false);
}

void M_Menu_Mods_f (void)
{
	M_MenuChanged ();
	IN_DeactivateForMenu ();
	key_dest = key_menu;
	m_state = m_mods;
	m_entersound = true;
	M_Mods_Build (true);
}

/* Ironwail's mod info dialog, with version rows and installed-mod actions. */
#define MODINFO_HEADERCOLS	   19
#define MODINFO_INFOCOLS	   (modinfomenu.cols - 2 - MODINFO_HEADERCOLS)
#define MODINFO_MAXAUTHORLINES 11
#define MODINFO_BOXMARGIN	   1

static struct
{
	int			x, y, cols, lines, authorlines;
	char		title[36], author[256];
	const char *notice;
	const char *version, *newversion;
} modinfomenu;

static const char *M_Mods_KnownVersion (const char *version)
{
	return version[0] && strcmp (version, "Unknown") && strcmp (version, "Unspecified") ? version : NULL;
}

static void M_Mods_InfoLayout (void)
{
	const moditem_t *item = &modsmenu.items[modsmenu.cursor];
	const addon_t	*addon = item->addon;
	COM_TintSubstring (item->name, item->name, modinfomenu.title, sizeof (modinfomenu.title));
	q_strlcpy (modinfomenu.author, addon ? addon->author : "", sizeof (modinfomenu.author));
	int j = 0;
	for (int i = 0; modinfomenu.author[i]; i++)
	{
		char c = modinfomenu.author[i];
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		if (c != ' ' || (j > 0 && modinfomenu.author[j - 1] != ' '))
			modinfomenu.author[j++] = c;
	}
	while (j > 0 && modinfomenu.author[j - 1] == ' ')
		--j;
	modinfomenu.author[j] = '\0';
	modinfomenu.notice = Addons_Message ();
	if (!modinfomenu.notice[0])
		modinfomenu.notice = NULL;
	modinfomenu.version = M_Mods_KnownVersion (item->installed ? item->version : addon ? addon->version : "");
	modinfomenu.newversion = item->update && addon ? M_Mods_KnownVersion (addon->version) : NULL;
	if (modinfomenu.version && modinfomenu.newversion && !strcmp (modinfomenu.version, modinfomenu.newversion))
		modinfomenu.newversion = NULL;

	// Ironwail's menu bounds, expressed in vkQuake's menu canvas coordinates.
	float scale = CLAMP (1.0f, M_GetScale (), q_min ((float)glwidth / 320, (float)glheight / 200));
	float width = glwidth / scale, height = glheight / scale;
	int	  menuheight = (int)(q_min (height, 280) + (height - q_min (height, 280)) * 0.5f) & ~7;
	int	  menuwidth = (int)q_min (q_min (320 + q_max (0, width - 320) * 0.5f, menuheight * 2), 960) & ~15;
	int	  titlewidth = (int)strlen (modinfomenu.title) * 12 + 16;
	modinfomenu.cols = CLAMP (320 - 32, titlewidth, menuwidth - 32) / 8;
	modinfomenu.cols = (modinfomenu.cols + 1) & ~1;

	int infoheight = item->update ? 16 : 0;
	if (modinfomenu.version)
		infoheight += 16;
	if (modinfomenu.newversion)
		infoheight += 16;
	if (addon && addon->date[0])
		infoheight += 16;
	if (addon && addon->size[0] && (!item->installed || item->update))
		infoheight += 16;
	if (modinfomenu.notice)
		infoheight += 16;
	infoheight += 12 + 8 + 8; // title + bar + spacing
	infoheight += 32;		  // action buttons
	infoheight += MODINFO_BOXMARGIN * 2;
	int			maxlines = CLAMP (1, (menuheight - infoheight - 8) / 8, MODINFO_MAXAUTHORLINES);
	const char *str = modinfomenu.author;
	modinfomenu.authorlines = 0;
	while (*str && modinfomenu.authorlines < maxlines)
	{
		COM_AdvanceLineWrapped (&str, MODINFO_INFOCOLS);
		modinfomenu.authorlines++;
	}
	if (modinfomenu.authorlines)
		infoheight += modinfomenu.authorlines * 8 + 8;
	modinfomenu.lines = (infoheight + 7) / 8;
	modinfomenu.x = (320 - menuwidth) / 2 + (((menuwidth - modinfomenu.cols * 8) / 2) & ~7);
	modinfomenu.y = (200 - menuheight) / 2 + (((menuheight - infoheight) / 2) & ~7) + MODINFO_BOXMARGIN * 8;
}

static const char *M_Mods_InfoAction (const moditem_t *item, int action, int *x, int *y)
{
	const char *text = !item->installed ? "Install" : action ? "Update" : "Play";
	*x = 160 + (item->update ? action * 112 - 56 : 0) - M_ButtonWidth (text) / 2;
	*y = modinfomenu.y + modinfomenu.lines * 8 - 8;
	return text;
}

static void M_Mods_InfoDraw (cb_context_t *cbx)
{
	const moditem_t *item = &modsmenu.items[modsmenu.cursor];
	const addon_t	*addon = item->addon;
	M_Mods_InfoLayout ();
	int x = modinfomenu.x + 8;
	int x2 = x + MODINFO_HEADERCOLS * 8;
	int y = modinfomenu.y;
	M_DrawTextBox (cbx, x - 24, y - 12, modinfomenu.cols + 2, modinfomenu.lines - 4);
	int len = (int)strlen (modinfomenu.title);
	if (len * 10 + 16 > modinfomenu.cols * 8)
		M_PrintSubstring (cbx, x, y + 2, modinfomenu.title, modinfomenu.cols - 2, false);
	else
		Draw_String_Scaled (cbx, x, y, modinfomenu.title, len * 12 + 16 > modinfomenu.cols * 8 ? 1.25f : 1.5f);
	y += 12;
	M_DrawQuakeBar (cbx, x - 8, y, modinfomenu.cols);
	y += 16;
	if (modinfomenu.author[0])
	{
		M_PrintDotFill (cbx, x, y, "Created by", MODINFO_HEADERCOLS, false);
		y += M_PrintWordWrap (cbx, x2, y, modinfomenu.author, MODINFO_INFOCOLS * 8, modinfomenu.authorlines * 8, false) * 8 + 8;
	}
	if (addon && addon->date[0])
	{
		M_PrintDotFill (cbx, x, y, "Release date", MODINFO_HEADERCOLS, false);
		M_PrintWhite (cbx, x2, y, addon->date);
		y += 16;
	}
	if (addon && addon->size[0] && (!item->installed || item->update))
	{
		M_PrintDotFill (cbx, x, y, "Download size", MODINFO_HEADERCOLS, false);
		M_PrintWhite (cbx, x2, y, addon->size);
		y += 16;
	}
	if (item->update)
	{
		M_PrintWhite (cbx, x, y, "Update available");
		y += 16;
	}
	if (modinfomenu.version)
	{
		M_PrintDotFill (cbx, x, y, item->update ? "Your version" : "Version", MODINFO_HEADERCOLS, false);
		M_PrintScroll (cbx, x2, y, MODINFO_INFOCOLS * 8, modinfomenu.version, modsmenu.ticker.scroll_time, false);
		y += 16;
	}
	if (modinfomenu.newversion)
	{
		M_PrintDotFill (cbx, x, y, "New version", MODINFO_HEADERCOLS, false);
		M_PrintScroll (cbx, x2, y, MODINFO_INFOCOLS * 8, modinfomenu.newversion, modsmenu.ticker.scroll_time, false);
		y += 16;
	}
	if (modinfomenu.notice)
		M_PrintScroll (cbx, x, y, (modinfomenu.cols - 2) * 8, modinfomenu.notice, modsmenu.ticker.scroll_time, false);
	if (m_state == m_moddownload)
	{
		int progress = CLAMP (0, Addons_Progress (), 100);
		y = modinfomenu.y + modinfomenu.lines * 8 - 16;
		M_DrawProgressBar (cbx, x, y, modinfomenu.cols - 2, progress / 100.0f);
		const char *status = modsmenu.cancelling ? "Cancelling..." : progress == 100 ? "Installing...  Esc: cancel" : "Downloading...  Esc: cancel";
		M_PrintWhite (cbx, 160 - (int)strlen (status) * 4, y + 16, status);
		return;
	}
	for (int i = 0; i < (item->update ? 2 : 1); i++)
	{
		const char *text = M_Mods_InfoAction (item, i, &x, &y);
		M_DrawButton (cbx, x, y, text, &modsmenu.action, i);
	}
}

void M_Mods_Draw (cb_context_t *cbx)
{
	M_Mods_Sync ();
	if (modsmenu.prev_cursor != modsmenu.cursor)
	{
		modsmenu.prev_cursor = modsmenu.cursor;
		M_Ticker_Init (&modsmenu.ticker);
	}
	else
		M_Ticker_Update (&modsmenu.ticker);

	// to trigger scroll faster
	M_Ticker_Update (&modsmenu.ticker);

	if (modsmenu.details)
	{
		M_Mods_InfoDraw (cbx);
		return;
	}
	M_PrintWhite (cbx, modsmenu.layout.x, modsmenu.layout.top - 28, "Mods");
	M_DrawQuakeBar (cbx, modsmenu.layout.x - 8, modsmenu.layout.top - 16, modsmenu.layout.namecols + 1);
	M_DrawQuakeBar (cbx, modsmenu.layout.x + modsmenu.layout.namecols * 8, modsmenu.layout.top - 16, modsmenu.layout.cols - modsmenu.layout.namecols + 1);
	for (int row = 0; row < modsmenu.layout.rows; row++)
	{
		int index = modsmenu.scroll + row;
		if (index >= (int)VEC_SIZE (modsmenu.items))
			break;
		const moditem_t *item = &modsmenu.items[index];
		int				 y = modsmenu.layout.top + row * 8;
		if (!item->dir[0])
		{
			M_PrintWhite (cbx, modsmenu.layout.x + (modsmenu.layout.cols - (int)strlen (item->name)) * 4, y, item->name);
			continue;
		}
		char label[128], name[256];
		COM_TintSubstring (item->dir, modsmenu.search, label, sizeof (label));
		M_PrintScroll (cbx, modsmenu.layout.x, y, (modsmenu.layout.namecols - 1) * 8, label, 0, true);
		if (item->update)
			q_snprintf (name, sizeof (name), "[Update] %s", item->name);
		else
			COM_TintSubstring (item->name, modsmenu.search, name, sizeof (name));
		M_PrintScroll (
			cbx, modsmenu.layout.x + modsmenu.layout.namecols * 8, y, (modsmenu.layout.cols - modsmenu.layout.namecols) * 8, name,
			index == modsmenu.cursor ? modsmenu.ticker.scroll_time : 0, true);
		M_Mouse_UpdateCursor (&modsmenu.cursor, modsmenu.layout.x, modsmenu.layout.x + modsmenu.layout.cols * 8, y, 8, index);
	}
	if (modsmenu.cursor >= 0)
		Draw_Character (cbx, modsmenu.layout.x - 8, modsmenu.layout.top + (modsmenu.cursor - modsmenu.scroll) * 8, 12 + ((int)(realtime * 4) & 1));
	int overflow = (int)VEC_SIZE (modsmenu.items) - modsmenu.layout.rows;
	if (overflow > 0)
		M_DrawScrollbar (
			cbx, modsmenu.layout.x + modsmenu.layout.cols * 8, modsmenu.layout.top + 8, (float)modsmenu.scroll / overflow, modsmenu.layout.rows - 2);
	int footer = modsmenu.layout.top + modsmenu.layout.rows * 8 + 12;
	if (modsmenu.search[0] && realtime - modsmenu.search_time > 4.0)
		modsmenu.search[0] = 0;
	if (modsmenu.search[0])
	{
		int len = (int)strlen (modsmenu.search);
		int ofs = q_max (0, len + 1 - modsmenu.layout.namecols);
		M_DrawTextBox (cbx, modsmenu.layout.x - 8, footer - 8, modsmenu.layout.namecols, 1);
		M_PrintWhite (cbx, modsmenu.layout.x, footer, modsmenu.search + ofs);
		Draw_Character (cbx, modsmenu.layout.x + (len - ofs) * 8, footer, realtime < modsmenu.error_time ? 11 : 10 + ((int)(realtime * 4) & 1));
	}
	else
		M_Print (cbx, modsmenu.layout.x, footer, "Enter: select");
	M_PrintScroll (cbx, modsmenu.layout.x, footer + 12, modsmenu.layout.cols * 8, Addons_Message (), modsmenu.ticker.scroll_time, true);
}

void M_Mods_Char (int key)
{
	if (modsmenu.details || key < 32 || key > 126)
		return;
	size_t len = strlen (modsmenu.search);
	if (len >= sizeof (modsmenu.search) - 1 || (!len && key == ' '))
		return;
	modsmenu.search[len] = (char)key;
	modsmenu.search[len + 1] = 0;
	if (!M_Mods_Select (modsmenu.cursor, 1, true, true))
	{
		modsmenu.search[len] = 0;
		modsmenu.error_time = realtime + 0.5;
	}
	modsmenu.search_time = realtime;
}

void M_Mods_Key (int key)
{
	M_Mods_Sync ();
	if (key == K_ESCAPE || key == K_BBUTTON || key == K_MOUSE2)
	{
		if (modsmenu.details)
			modsmenu.details = false;
		else if (modsmenu.search[0])
			modsmenu.search[0] = 0;
		else
			M_Menu_Main_f ();
		m_entersound = true;
		return;
	}
	if (!modsmenu.details)
	{
		int overflow = (int)VEC_SIZE (modsmenu.items) - modsmenu.layout.rows;
		int scroll;
		if (key == K_MOUSE1 && M_DragListScrollbar (overflow, &scroll))
		{
			M_Mods_SetScroll (scroll);
			return;
		}
		if (key == K_MWHEELUP || key == K_MWHEELDOWN)
		{
			M_Mods_SetScroll (modsmenu.scroll + (key == K_MWHEELUP ? -3 : 3));
			return;
		}
		if (key == K_BACKSPACE)
		{
			size_t len = strlen (modsmenu.search);
			if (len)
				modsmenu.search[len - 1] = 0;
			modsmenu.search_time = realtime;
			return;
		}
		if (key == K_UPARROW || key == K_DOWNARROW || key == K_PGUP || key == K_PGDN || key == K_HOME || key == K_END)
		{
			int		 direction = key == K_UPARROW || key == K_PGUP || key == K_END ? -1 : 1;
			int		 start = modsmenu.cursor + direction;
			qboolean wrap = key == K_UPARROW || key == K_DOWNARROW;
			if (key == K_HOME)
				start = 0;
			if (key == K_END)
				start = (int)VEC_SIZE (modsmenu.items) - 1;
			if (key == K_PGUP || key == K_PGDN)
				start = modsmenu.cursor + direction * (modsmenu.layout.rows - 1);
			if (M_Mods_Select (start, direction, wrap, modsmenu.search[0] != 0))
				S_LocalSound ("misc/menu1.wav");
			modsmenu.search_time = realtime;
			return;
		}
		if (M_Ticker_Key (&modsmenu.ticker, key))
			return;
	}
	if (!M_Mods_Selectable (modsmenu.cursor))
		return;
	const moditem_t *item = &modsmenu.items[modsmenu.cursor];
	const addon_t	*addon = item->addon;
	if (modsmenu.details && item->update && (key == K_LEFTARROW || key == K_RIGHTARROW))
	{
		modsmenu.action ^= 1;
		S_LocalSound ("misc/menu1.wav");
		return;
	}
	if (key != K_ENTER && key != K_KP_ENTER && key != K_ABUTTON && key != K_MOUSE1)
		return;
	if (modsmenu.details && key == K_MOUSE1)
	{
		int x, y;
		M_Mods_InfoLayout ();
		const char *text = M_Mods_InfoAction (item, modsmenu.action, &x, &y);
		if (!M_Mouse_InButton (x, y, text))
			return;
	}
	if (!item->dir[0])
		return;
	if (!modsmenu.details && (!item->installed || item->update))
	{
		modsmenu.action = item->update;
		modsmenu.details = true;
		modsmenu.search[0] = 0;
		M_MenuChanged ();
	}
	else if (addon && (!item->installed || (item->update && modsmenu.action)))
	{
		if (Addons_Install (addon))
		{
			m_state = m_moddownload;
			modsmenu.cancelling = false;
			M_MenuChanged ();
		}
		m_entersound = true;
	}
	else if (item->installed)
	{
		Cbuf_AddText (va ("game \"%s\"\n", item->dir));
		M_ReturnToBaseGameOnQuit ();
		M_Menu_Main_f ();
	}
}

void M_ModDownload_Draw (cb_context_t *cbx)
{
	if (!Addons_Installing ())
	{
		m_state = m_mods;
		M_MenuChanged ();
		M_Mods_Draw (cbx);
		return;
	}
	M_Ticker_Update (&modsmenu.ticker);
	M_Mods_InfoDraw (cbx);
}

void M_ModDownload_Key (int key)
{
	if (!modsmenu.cancelling && (key == K_ESCAPE || key == K_BBUTTON || key == K_MOUSE2))
	{
		Addons_Cancel ();
		modsmenu.cancelling = true;
	}
}

qboolean M_Mods_TextEntry (void)
{
	return !modsmenu.details;
}
