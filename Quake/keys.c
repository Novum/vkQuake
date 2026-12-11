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
#include "sv_dialogue.h"
#include "arch_def.h"
#include "editor_ui.h"
#include "model_editor.h"
#include "faceposer.h"
#include "editor_controls.h"
#include "editor.h"

/* key up events are sent even if in console mode */

#define HISTORY_FILE_NAME "history.txt"

char key_lines[CMDLINES][MAXCMDLINE];
char key_tabhint[MAXCMDLINE];

int	   key_linepos;
int	   key_insert = 1; // johnfitz -- insert key toggle (for editing)
double key_blinktime;  // johnfitz -- fudge cursor blinking to make it easier to spot in certain cases

int edit_line = 0;
int history_line = 0;

keydest_t key_dest;

char	  *keybindings[MAX_KEYS];
qboolean   consolekeys[MAX_KEYS]; // if true, can't be rebound while in console
qboolean   menubound[MAX_KEYS];	  // if true, can't be rebound while in menu
qboolean   keydown[MAX_KEYS];
static int gamepad_active_key[MAX_KEYS];

typedef struct
{
	const char *name;
	int			keynum;
} keyname_t;

keyname_t keynames[] = {
	{"TAB", K_TAB},
	{"ENTER", K_ENTER},
	{"ESCAPE", K_ESCAPE},
	{"SPACE", K_SPACE},
	{"BACKSPACE", K_BACKSPACE},
	{"UPARROW", K_UPARROW},
	{"DOWNARROW", K_DOWNARROW},
	{"LEFTARROW", K_LEFTARROW},
	{"RIGHTARROW", K_RIGHTARROW},

	{"ALT", K_ALT},
	{"CTRL", K_CTRL},
	{"SHIFT", K_SHIFT},

	//	{"KP_NUMLOCK", K_KP_NUMLOCK},
	{"KP_SLASH", K_KP_SLASH},
	{"KP_STAR", K_KP_STAR},
	{"KP_MINUS", K_KP_MINUS},
	{"KP_HOME", K_KP_HOME},
	{"KP_UPARROW", K_KP_UPARROW},
	{"KP_PGUP", K_KP_PGUP},
	{"KP_PLUS", K_KP_PLUS},
	{"KP_LEFTARROW", K_KP_LEFTARROW},
	{"KP_5", K_KP_5},
	{"KP_RIGHTARROW", K_KP_RIGHTARROW},
	{"KP_END", K_KP_END},
	{"KP_DOWNARROW", K_KP_DOWNARROW},
	{"KP_PGDN", K_KP_PGDN},
	{"KP_ENTER", K_KP_ENTER},
	{"KP_INS", K_KP_INS},
	{"KP_DEL", K_KP_DEL},

	{"F1", K_F1},
	{"F2", K_F2},
	{"F3", K_F3},
	{"F4", K_F4},
	{"F5", K_F5},
	{"F6", K_F6},
	{"F7", K_F7},
	{"F8", K_F8},
	{"F9", K_F9},
	{"F10", K_F10},
	{"F11", K_F11},
	{"F12", K_F12},

	{"INS", K_INS},
	{"DEL", K_DEL},
	{"PGDN", K_PGDN},
	{"PGUP", K_PGUP},
	{"HOME", K_HOME},
	{"END", K_END},

	{"COMMAND", K_COMMAND},

	{"MOUSE1", K_MOUSE1},
	{"MOUSE2", K_MOUSE2},
	{"MOUSE3", K_MOUSE3},
	{"MOUSE4", K_MOUSE4},
	{"MOUSE5", K_MOUSE5},

	{"PAUSE", K_PAUSE},

	{"MWHEELUP", K_MWHEELUP},
	{"MWHEELDOWN", K_MWHEELDOWN},

	{"SEMICOLON", ';'}, // because a raw semicolon seperates commands

	{"BACKQUOTE", '`'}, // because a raw backquote may toggle the console
	{"TILDE", '~'},		// because a raw tilde may toggle the console

	{"LTHUMB", K_LTHUMB},
	{"RTHUMB", K_RTHUMB},
	{"LSHOULDER", K_LSHOULDER},
	{"RSHOULDER", K_RSHOULDER},
	{"DPAD_UP", K_DPAD_UP},
	{"DPAD_DOWN", K_DPAD_DOWN},
	{"DPAD_LEFT", K_DPAD_LEFT},
	{"DPAD_RIGHT", K_DPAD_RIGHT},
	{"ABUTTON", K_ABUTTON},
	{"BBUTTON", K_BBUTTON},
	{"XBUTTON", K_XBUTTON},
	{"YBUTTON", K_YBUTTON},
	{"LTRIGGER", K_LTRIGGER},
	{"RTRIGGER", K_RTRIGGER},
	{"MISC1", K_MISC1},
	{"PADDLE1", K_PADDLE1},
	{"PADDLE2", K_PADDLE2},
	{"PADDLE3", K_PADDLE3},
	{"PADDLE4", K_PADDLE4},
	{"TOUCHPAD", K_TOUCHPAD},

	{"LTHUMB_ALT", K_LTHUMB_ALT},
	{"RTHUMB_ALT", K_RTHUMB_ALT},
	{"LSHOULDER_ALT", K_LSHOULDER_ALT},
	{"RSHOULDER_ALT", K_RSHOULDER_ALT},
	{"DPAD_UP_ALT", K_DPAD_UP_ALT},
	{"DPAD_DOWN_ALT", K_DPAD_DOWN_ALT},
	{"DPAD_LEFT_ALT", K_DPAD_LEFT_ALT},
	{"DPAD_RIGHT_ALT", K_DPAD_RIGHT_ALT},
	{"ABUTTON_ALT", K_ABUTTON_ALT},
	{"BBUTTON_ALT", K_BBUTTON_ALT},
	{"XBUTTON_ALT", K_XBUTTON_ALT},
	{"YBUTTON_ALT", K_YBUTTON_ALT},
	{"LTRIGGER_ALT", K_LTRIGGER_ALT},
	{"RTRIGGER_ALT", K_RTRIGGER_ALT},
	{"MISC1_ALT", K_MISC1_ALT},
	{"PADDLE1_ALT", K_PADDLE1_ALT},
	{"PADDLE2_ALT", K_PADDLE2_ALT},
	{"PADDLE3_ALT", K_PADDLE3_ALT},
	{"PADDLE4_ALT", K_PADDLE4_ALT},
	{"TOUCHPAD_ALT", K_TOUCHPAD_ALT},

	{NULL, 0}};

/*
==============================================================================

			LINE TYPING INTO THE CONSOLE

==============================================================================
*/

static void PasteToConsole (void)
{
	char *cbd, *p, *workline;
	int	  mvlen, inslen;

	if (key_linepos == MAXCMDLINE - 1)
		return;

	if ((cbd = PL_GetClipboardData ()) == NULL)
		return;

	p = cbd;
	while (*p)
	{
		if (*p == '\n' || *p == '\r' || *p == '\b')
		{
			*p = 0;
			break;
		}
		p++;
	}

	inslen = (int)(p - cbd);
	if (inslen + key_linepos > MAXCMDLINE - 1)
		inslen = MAXCMDLINE - 1 - key_linepos;
	if (inslen <= 0)
		goto done;

	workline = key_lines[edit_line];
	workline += key_linepos;
	mvlen = (int)strlen (workline);
	if (mvlen + inslen + key_linepos > MAXCMDLINE - 1)
	{
		mvlen = MAXCMDLINE - 1 - key_linepos - inslen;
		if (mvlen < 0)
			mvlen = 0;
	}

	// insert the string
	if (mvlen != 0)
		memmove (workline + inslen, workline, mvlen);
	memcpy (workline, cbd, inslen);
	key_linepos += inslen;
	workline[mvlen + inslen] = '\0';
done:
	Mem_Free (cbd);
}

static qboolean Key_IsWordSeparator (char c)
{
	switch (c)
	{
	case ' ':
	case '_':
	case '\t':
	case ';':
		return true;
	default:
		return false;
	}
}

static int Key_FindWordBoundary (int dir)
{
	char *workline = key_lines[edit_line];
	int	  len = (int)strlen (workline);
	int	  pos = key_linepos;

	if (dir < 0)
	{
		while (pos > 1 && Key_IsWordSeparator (workline[pos - 1]))
			pos--;
		while (pos > 1 && !Key_IsWordSeparator (workline[pos - 1]))
			pos--;
	}
	else
	{
		while (pos < len && !Key_IsWordSeparator (workline[pos]))
			pos++;
		while (pos < len && Key_IsWordSeparator (workline[pos]))
			pos++;
	}

	return pos;
}

/*
====================
Key_Console -- johnfitz -- heavy revision

Interactive line editing and console scrollback
====================
*/
extern char *con_text, key_tabpartial[MAXCMDLINE];
extern int	 con_current, con_linewidth, con_vislines;

static int GetHistoryPrevLine (int line)
{
	return (line + (CMDLINES - 1)) % CMDLINES;
}

static int GetHistoryNextLine (int line)
{
	return (line + 1) % CMDLINES;
}

void Key_Console (int key)
{
	static char current[MAXCMDLINE] = "";
	int			history_line_last;
	size_t		len;
	char	   *workline = key_lines[edit_line];

	switch (key)
	{
	case K_ENTER:
	case K_KP_ENTER:
		key_tabpartial[0] = 0;
		Cbuf_AddText (workline + 1); // skip the prompt
		Cbuf_AddText ("\n");
		Con_Printf ("%s\n", workline);

		// If the last two lines are identical, skip storing this line in history
		// by not incrementing edit_line
		if (strcmp (workline, key_lines[GetHistoryPrevLine (edit_line)]))
			edit_line = GetHistoryNextLine (edit_line);

		history_line = edit_line;
		key_lines[edit_line][0] = ']';
		key_lines[edit_line][1] = 0; // johnfitz -- otherwise old history items show up in the new edit line
		key_linepos = 1;
		key_tabhint[0] = '\0';
		if (cls.state == ca_disconnected)
			SCR_UpdateScreen (false); // force an update, because the command may take some time
		return;

	case K_TAB:
		Con_TabComplete (TABCOMPLETE_USER);
		return;

	case K_BACKSPACE:
		key_tabpartial[0] = 0;
		if (key_linepos > 1)
		{
			int numchars = keydown[K_CTRL] ? key_linepos - Key_FindWordBoundary (-1) : 1;
			workline += key_linepos - numchars;
			len = strlen (workline);
			memmove (workline, workline + numchars, len + 1 - numchars);
			key_linepos -= numchars;
			Con_TabComplete (TABCOMPLETE_AUTOHINT);
		}
		return;

	case K_DEL:
		key_tabpartial[0] = 0;
		workline += key_linepos;
		if (*workline)
		{
			int numchars = keydown[K_CTRL] ? Key_FindWordBoundary (1) - key_linepos : 1;
			len = strlen (workline);
			memmove (workline, workline + numchars, len + 1 - numchars);
			Con_TabComplete (TABCOMPLETE_AUTOHINT);
		}
		return;

	case K_HOME:
		if (keydown[K_CTRL])
		{
			// skip initial empty lines
			int	  i, x;
			char *line;

			for (i = con_current - con_totallines + 1; i <= con_current; i++)
			{
				line = con_text + (i % con_totallines) * con_linewidth;
				for (x = 0; x < con_linewidth; x++)
				{
					if (line[x] != ' ')
						break;
				}
				if (x != con_linewidth)
					break;
			}
			con_backscroll = CLAMP (0, con_current - i % con_totallines - 2, con_totallines - (glheight >> 3) - 1);
		}
		else
			key_linepos = 1;
		Con_TabComplete (TABCOMPLETE_AUTOHINT);
		Con_ForceMouseMove ();
		return;

	case K_END:
		if (keydown[K_CTRL])
			con_backscroll = 0;
		else
			key_linepos = strlen (workline);
		Con_TabComplete (TABCOMPLETE_AUTOHINT);
		Con_ForceMouseMove ();
		return;

	case K_PGUP:
	case K_MWHEELUP:
		Con_Scroll (keydown[K_CTRL] ? ((con_vislines >> 3) - 4) : 2);
		return;

	case K_PGDN:
	case K_MWHEELDOWN:
		Con_Scroll (keydown[K_CTRL] ? -((con_vislines >> 3) - 4) : -2);
		return;

	case K_LEFTARROW:
		if (key_linepos > 1)
		{
			if (keydown[K_CTRL])
				key_linepos = Key_FindWordBoundary (-1);
			else
				key_linepos--;
			key_blinktime = realtime;
			Con_TabComplete (TABCOMPLETE_AUTOHINT);
		}
		return;

	case K_RIGHTARROW:
		len = strlen (workline);
		if ((int)len == key_linepos)
		{
			len = strlen (key_lines[GetHistoryPrevLine (edit_line)]);
			if ((int)len <= key_linepos)
				return; // no character to get
			workline += key_linepos;
			*workline = key_lines[GetHistoryPrevLine (edit_line)][key_linepos];
			workline[1] = 0;
			key_linepos++;
		}
		else
		{
			if (keydown[K_CTRL])
				key_linepos = Key_FindWordBoundary (1);
			else
				key_linepos++;
			key_blinktime = realtime;
		}
		Con_TabComplete (TABCOMPLETE_AUTOHINT);
		return;

	case K_UPARROW:
		if (history_line == edit_line)
			strcpy (current, workline);

		history_line_last = history_line;
		do
		{
			history_line = GetHistoryPrevLine (history_line);
		} while (history_line != edit_line && !key_lines[history_line][1]);

		if (history_line == edit_line)
		{
			history_line = history_line_last;
			return;
		}

		key_tabpartial[0] = 0;
		len = strlen (key_lines[history_line]);
		memmove (workline, key_lines[history_line], len + 1);
		key_linepos = (int)len;
		Con_TabComplete (TABCOMPLETE_AUTOHINT);
		return;

	case K_DOWNARROW:
		if (history_line == edit_line)
			return;

		key_tabpartial[0] = 0;

		do
		{
			history_line = GetHistoryNextLine (history_line);
		} while (history_line != edit_line && !key_lines[history_line][1]);

		if (history_line == edit_line)
		{
			len = strlen (current);
			memcpy (workline, current, len + 1);
		}
		else
		{
			len = strlen (key_lines[history_line]);
			memmove (workline, key_lines[history_line], len + 1);
		}
		key_linepos = (int)len;
		Con_TabComplete (TABCOMPLETE_AUTOHINT);
		return;

	case K_INS:
		if (keydown[K_SHIFT]) /* Shift-Ins paste */
			PasteToConsole ();
		else if (keydown[K_CTRL])
		{
			Con_CopySelectionToClipboard ();
			return;
		}
		else
			key_insert ^= 1;
		Con_TabComplete (TABCOMPLETE_AUTOHINT);
		return;

	case 'v':
	case 'V':
#if defined(PLATFORM_OSX) || defined(PLATFORM_MAC)
		if (keydown[K_COMMAND])
#else
		if (keydown[K_CTRL])
#endif
		{ /* Ctrl+v paste */
			PasteToConsole ();
			Con_TabComplete (TABCOMPLETE_AUTOHINT);
			return;
		}
		break;

	case 'a':
	case 'A':
		if (keydown[K_CTRL])
		{ /* Ctrl+A: select whole buffer */
			Con_SelectAll ();
			return;
		}
		break;

	case 'c':
	case 'C':
		if (keydown[K_CTRL])
		{ /* Ctrl+C: abort the line -- S.A */
			if (Con_CopySelectionToClipboard ())
				return;
			Con_Printf ("%s\n", workline);
			workline[0] = ']';
			workline[1] = 0;
			key_linepos = 1;
			history_line = edit_line;
			key_tabhint[0] = '\0';
			return;
		}
		break;
	}
}

void Char_Console (int key)
{
	size_t len;
	char  *workline = key_lines[CLAMP (0, edit_line, CMDLINES - 1)];

	if (key_linepos < MAXCMDLINE - 1)
	{
		qboolean endpos = !workline[key_linepos];

		key_tabpartial[0] = 0; // johnfitz
		// if inserting, move the text to the right
		if (key_insert && !endpos)
		{
			workline[MAXCMDLINE - 2] = 0;
			workline += key_linepos;
			len = strlen (workline) + 1;
			memmove (workline + 1, workline, len);
			*workline = key;
		}
		else
		{
			workline += key_linepos;
			*workline = key;
			// null terminate if at the end
			if (endpos)
				workline[1] = 0;
		}
		key_linepos++;

		Con_TabComplete (TABCOMPLETE_AUTOHINT);
	}
}

//============================================================================

qboolean	chat_team = false;
static char chat_buffer[MAXCMDLINE];
static int	chat_bufferlen = 0;

const char *Key_GetChatBuffer (void)
{
	return chat_buffer;
}

int Key_GetChatMsgLen (void)
{
	return chat_bufferlen;
}

void Key_EndChat (void)
{
	key_dest = key_game;
	chat_bufferlen = 0;
	chat_buffer[0] = 0;
}

void Key_Message (int key)
{
	switch (key)
	{
	case K_ENTER:
	case K_KP_ENTER:
		if (chat_team)
			Cbuf_AddText ("say_team \"");
		else
			Cbuf_AddText ("say \"");
		Cbuf_AddText (chat_buffer);
		Cbuf_AddText ("\"\n");

		Key_EndChat ();
		return;

	case K_ESCAPE:
		Key_EndChat ();
		return;

	case K_BACKSPACE:
		if (chat_bufferlen)
			chat_buffer[--chat_bufferlen] = 0;
		return;
	}
}

void Char_Message (int key)
{
	if (chat_bufferlen == sizeof (chat_buffer) - 1)
		return; // all full

	chat_buffer[chat_bufferlen++] = key;
	chat_buffer[chat_bufferlen] = 0;
}

//============================================================================

/*
===================
Key_StringToKeynum

Returns a key number to be used to index keybindings[] by looking at
the given string.  Single ascii characters return themselves, while
the K_* names are matched up.
===================
*/
int Key_StringToKeynum (const char *str)
{
	keyname_t *kn;

	if (!str || !str[0])
		return -1;
	if (!str[1])
		return str[0];

	for (kn = keynames; kn->name; kn++)
	{
		if (!q_strcasecmp (str, kn->name))
			return kn->keynum;
	}
	return -1;
}

/*
===================
Key_KeynumToString

Returns a string (either a single ascii char, or a K_* name) for the
given keynum.
FIXME: handle quote special (general escape sequence?)
===================
*/
const char *Key_KeynumToString (int keynum)
{
	static char tinystr[2];
	keyname_t  *kn;

	if (keynum == -1)
		return "";
	if (keynum > 32 && keynum < 127)
	{ // printable ascii
		tinystr[0] = keynum;
		tinystr[1] = 0;
		return tinystr;
	}

	for (kn = keynames; kn->name; kn++)
	{
		if (keynum == kn->keynum)
			return kn->name;
	}

	return "<UNKNOWN KEYNUM>";
}

/*
===================
Key_SetBinding
===================
*/
void Key_SetBinding (int keynum, const char *binding)
{
	if (keynum == -1)
		return;

	// free old bindings
	if (keybindings[keynum])
	{
		Mem_Free (keybindings[keynum]);
		keybindings[keynum] = NULL;
	}

	// allocate memory for new binding
	if (binding)
		keybindings[keynum] = q_strdup (binding);
}

/*
===================
Key_Unbind_f
===================
*/
void Key_Unbind_f (void)
{
	int b;

	if (Cmd_Argc () != 2)
	{
		Con_Printf ("unbind <key> : remove commands from a key\n");
		return;
	}

	b = Key_StringToKeynum (Cmd_Argv (1));
	if (b == -1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv (1));
		return;
	}

	Key_SetBinding (b, NULL);
}

void Key_Unbindall_f (void)
{
	int i;

	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keybindings[i])
			Key_SetBinding (i, NULL);
	}
}

/*
============
Key_Bindlist_f -- johnfitz
============
*/
void Key_Bindlist_f (void)
{
	int i, count;

	count = 0;
	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keybindings[i] && *keybindings[i])
		{
			Con_SafePrintf ("   %s \"%s\"\n", Key_KeynumToString (i), keybindings[i]);
			count++;
		}
	}
	Con_SafePrintf ("%i bindings\n", count);
}

/*
===================
Key_Bind_f
===================
*/
void Key_Bind_f (void)
{
	int	 i, c, b;
	char cmd[1024];

	c = Cmd_Argc ();

	if (c < 2)
	{
		Con_Printf ("bind <key> [command] : attach a command to a key\n");
		return;
	}
	b = Key_StringToKeynum (Cmd_Argv (1));
	if (b == -1)
	{
		Con_Printf ("\"%s\" isn't a valid key\n", Cmd_Argv (1));
		return;
	}

	if (c == 2)
	{
		if (keybindings[b])
			Con_Printf ("\"%s\" = \"%s\"\n", Cmd_Argv (1), keybindings[b]);
		else
			Con_Printf ("\"%s\" is not bound\n", Cmd_Argv (1));
		return;
	}

	// copy the rest of the command line
	cmd[0] = 0;
	for (i = 2; i < c; i++)
	{
		q_strlcat (cmd, Cmd_Argv (i), sizeof (cmd));
		if (i != (c - 1))
			q_strlcat (cmd, " ", sizeof (cmd));
	}

	Key_SetBinding (b, cmd);
}

/*
============
Key_WriteBindings

Writes lines containing "bind key value"
============
*/
void Key_WriteBindings (FILE *f)
{
	int i;

	// unbindall before loading stored bindings:
	if (cfg_unbindall.value)
		fprintf (f, "unbindall\n");
	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keybindings[i] && *keybindings[i])
			fprintf (f, "bind \"%s\" \"%s\"\n", Key_KeynumToString (i), keybindings[i]);
	}
}

static FILE *History_OpenFile (const char *mode)
{
	return Sys_fopen (va ("%s/%s", COM_GetWriteRoot (), HISTORY_FILE_NAME), mode);
}

void History_Init (void)
{
	int	  i, c;
	FILE *hf;

	for (i = 0; i < CMDLINES; i++)
	{
		key_lines[i][0] = ']';
		key_lines[i][1] = 0;
	}
	key_linepos = 1;

	hf = History_OpenFile ("rt");
	if (hf != NULL)
	{
		do
		{
			i = 1;
			do
			{
				c = fgetc (hf);
				key_lines[edit_line][i++] = c;
			} while (c != '\r' && c != '\n' && c != EOF && i < MAXCMDLINE);
			key_lines[edit_line][i - 1] = 0;
			edit_line = GetHistoryNextLine (edit_line);
			/* for people using a windows-generated history file on unix: */
			if (c == '\r' || c == '\n')
			{
				do
					c = fgetc (hf);
				while (c == '\r' || c == '\n');
				if (c != EOF)
					ungetc (c, hf);
				else
					c = 0; /* loop once more, otherwise last line is lost */
			}
		} while (c != EOF && edit_line < CMDLINES);
		fclose (hf);

		history_line = edit_line = GetHistoryPrevLine (edit_line);
		key_lines[edit_line][0] = ']';
		key_lines[edit_line][1] = 0;
	}
}

void History_Shutdown (void)
{
	int	  i;
	FILE *hf;

	hf = History_OpenFile ("wt");
	if (hf != NULL)
	{
		i = edit_line;
		do
		{
			i = GetHistoryNextLine (i);
		} while (i != edit_line && !key_lines[i][1]);

		while (i != edit_line && key_lines[i][1])
		{
			fprintf (hf, "%s\n", key_lines[i] + 1);
			i = GetHistoryNextLine (i);
		}
		fclose (hf);
	}
}

/*
===================
Key_Init
===================
*/
void Key_Init (void)
{
	int i;

	History_Init ();

	key_blinktime = realtime; // johnfitz

	//
	// initialize consolekeys[]
	//
	for (i = 32; i < 127; i++) // ascii characters
		consolekeys[i] = true;
	consolekeys['`'] = false;
	consolekeys['~'] = false;
	consolekeys[K_TAB] = true;
	consolekeys[K_ENTER] = true;
	consolekeys[K_ESCAPE] = true;
	consolekeys[K_BACKSPACE] = true;
	consolekeys[K_UPARROW] = true;
	consolekeys[K_DOWNARROW] = true;
	consolekeys[K_LEFTARROW] = true;
	consolekeys[K_RIGHTARROW] = true;
	consolekeys[K_CTRL] = true;
	consolekeys[K_SHIFT] = true;
	consolekeys[K_INS] = true;
	consolekeys[K_DEL] = true;
	consolekeys[K_PGDN] = true;
	consolekeys[K_PGUP] = true;
	consolekeys[K_HOME] = true;
	consolekeys[K_END] = true;
	consolekeys[K_KP_NUMLOCK] = true;
	consolekeys[K_KP_SLASH] = true;
	consolekeys[K_KP_STAR] = true;
	consolekeys[K_KP_MINUS] = true;
	consolekeys[K_KP_HOME] = true;
	consolekeys[K_KP_UPARROW] = true;
	consolekeys[K_KP_PGUP] = true;
	consolekeys[K_KP_PLUS] = true;
	consolekeys[K_KP_LEFTARROW] = true;
	consolekeys[K_KP_5] = true;
	consolekeys[K_KP_RIGHTARROW] = true;
	consolekeys[K_KP_END] = true;
	consolekeys[K_KP_DOWNARROW] = true;
	consolekeys[K_KP_PGDN] = true;
	consolekeys[K_KP_ENTER] = true;
	consolekeys[K_KP_INS] = true;
	consolekeys[K_KP_DEL] = true;
#if defined(PLATFORM_OSX) || defined(PLATFORM_MAC)
	consolekeys[K_COMMAND] = true;
#endif
	consolekeys[K_MWHEELUP] = true;
	consolekeys[K_MWHEELDOWN] = true;
	consolekeys[K_MOUSE1] = true;
	consolekeys[K_MOUSE2] = true;
	consolekeys[K_MOUSE3] = true;

	//
	// initialize menubound[]
	//
	menubound[K_ESCAPE] = true;
	for (i = 0; i < 12; i++)
		menubound[K_F1 + i] = true;
	//
	// register our functions
	//
	Cmd_AddCommand ("bindlist", Key_Bindlist_f); // johnfitz
	Cmd_AddCommand ("bind", Key_Bind_f);
	Cmd_AddCommand ("unbind", Key_Unbind_f);
	Cmd_AddCommand ("unbindall", Key_Unbindall_f);
}

static struct
{
	qboolean active;
	int		 lastkey;
	int		 lastchar;
} key_inputgrab = {false, -1, -1};

/*
===================
Key_BeginInputGrab
===================
*/
void Key_BeginInputGrab (void)
{
	Key_ClearStates ();

	key_inputgrab.active = true;
	key_inputgrab.lastkey = -1;
	key_inputgrab.lastchar = -1;

	IN_UpdateInputMode ();
}

/*
===================
Key_EndInputGrab
===================
*/
void Key_EndInputGrab (void)
{
	Key_ClearStates ();

	key_inputgrab.active = false;

	IN_UpdateInputMode ();
}

/*
===================
Key_GetGrabbedInput
===================
*/
void Key_GetGrabbedInput (int *lastkey, int *lastchar)
{
	if (lastkey)
		*lastkey = key_inputgrab.lastkey;
	if (lastchar)
		*lastchar = key_inputgrab.lastchar;
}

/*
===================
Key_Event

Called by the system between frames for both key up and key down events
Should NOT be called during an interrupt!
===================
*/
void Key_Event (int key, qboolean down)
{
	Key_EventWithKeycode (key, down, 0);
}

qboolean Key_GamepadNavigationActive (void)
{
	if (key_inputgrab.active || M_WaitingForKeyBinding ())
		return false;
	return key_dest == key_menu || key_dest == key_console;
}

void Key_GamepadNavigate (int key, qboolean repeat)
{
	static const int arrows[] = {K_UPARROW, K_DOWNARROW, K_LEFTARROW, K_RIGHTARROW};

	switch (key_dest)
	{
	case key_menu:
		M_Keydown (arrows[key - K_DPAD_UP], repeat);
		break;
	case key_console:
		Key_Console (arrows[key - K_DPAD_UP]);
		break;
	default:
		break;
	}
}

/*
===================
Key_EventWithKeycode

Called by the system between frames for both key up and key down events
Should NOT be called during an interrupt!
keycode parameter should have the key's actual keycode using the current keyboard layout,
not the US-keyboard-based scancode. Pass 0 if not applicable.
===================
*/
void Key_EventWithKeycode (int key, qboolean down, int keycode)
{
	char *kb;
	char  cmd[1024];
	const int physical_key = key;

	if (key < 0 || key >= MAX_KEYS)
		return;

	const qboolean gamepad_navigation = down && key >= K_DPAD_UP && key <= K_DPAD_RIGHT && Key_GamepadNavigationActive ();

	if (key >= K_LTHUMB && key <= K_TOUCHPAD)
	{
		if (gamepad_active_key[physical_key])
			key = gamepad_active_key[physical_key];
		else if (down && !key_inputgrab.active && !gamepad_navigation && joy_altmodifier_pressed &&
			(key_dest == key_game || M_WaitingForKeyBinding ()) &&
			(!keybindings[key] || strcmp (keybindings[key], "+altmodifier")))
		{
			const int altkey = key + (K_LTHUMB_ALT - K_LTHUMB);
			if (keybindings[altkey] || !keybindings[key])
				key = altkey;
		}
		if (down)
			gamepad_active_key[physical_key] = key;
		else
			gamepad_active_key[physical_key] = 0;
	}

	// handle fullscreen toggle
	if (down && (key == K_ENTER || key == K_KP_ENTER) && keydown[K_ALT])
	{
		VID_Toggle ();
		return;
	}

	qboolean repeat = keydown[key];

	// handle autorepeats and stray key up events
	if (down)
	{
		if (keydown[key])
		{
			if (key_dest == key_game && !con_forcedup && !gamepad_navigation)
				return; // ignore autorepeats in game mode
		}
	}
	else if (!keydown[key])
		return; // ignore stray key up events

	keydown[key] = down;

	if (key_inputgrab.active)
	{
		if (down)
		{
			key_inputgrab.lastkey = key;
			if (keycode > 0)
				key_inputgrab.lastchar = keycode;
		}
		return;
	}

	if (gamepad_navigation)
	{
		Key_GamepadNavigate (physical_key, repeat);
		return;
	}

	if (key == K_F9 && key_dest == key_game && EditorUI_IsActive () && EditorControls_BlocksEditor ())
		return;
	if (key == K_F9 && key_dest == key_game && Editor_ToggleKey (down && !repeat))
		return;

	/* The Faceposer has the keys while it is up, over the game: all but those it gives back. */
	if (Faceposer_IsActive () && key_dest == key_game)
	{
		if (!down && keybindings[key] && keybindings[key][0] == '+')
		{
			q_snprintf (cmd, sizeof (cmd), "-%s %i\n", keybindings[key] + 1, key);
			Cbuf_AddText (cmd);
		}
		if (Faceposer_KeyEvent (key, down))
			return;
	}

	/* The model editor is a screen of its own, and has the keys while it is up: all but those it gives back. */
	if (ModelEditor_IsActive () && key_dest == key_game)
	{
		if (!down && keybindings[key] && keybindings[key][0] == '+')
		{
			q_snprintf (cmd, sizeof (cmd), "-%s %i\n", keybindings[key] + 1, key);
			Cbuf_AddText (cmd);
		}
		if (ModelEditor_KeyEvent (key, down)) return;
	}

	// Continue releasing any gameplay button that was pressed before entering
	// the editor, while directing editor input away from game bindings.
	if (EditorUI_IsActive () && key_dest == key_game && key != K_ESCAPE)
	{
		if (!down && keybindings[key] && keybindings[key][0] == '+')
		{
			q_snprintf (cmd, sizeof (cmd), "-%s %i\n", keybindings[key] + 1, key);
			Cbuf_AddText (cmd);
		}
		EditorUI_KeyEvent (key, down);
		return;
	}

	/* While someone talks to the player the mouse points at what may be said back. */
	if (key_dest == key_game && CL_Dialogue_KeyEvent (key, down))
		return;

	// handle escape specialy, so the user can never unbind it
	if (key == K_ESCAPE)
	{
		if (!down)
		{
			if (EditorUI_IsActive ()) EditorControls_EscapeReleased ();
			return;
		}

		if (keydown[K_SHIFT])
		{
			Con_ToggleConsole_f ();
			return;
		}
		if (key_dest == key_game && EditorUI_IsActive () && EditorControls_Cancel ())
			return;
		if (key_dest == key_game && EditorUI_IsActive () && EditorUI_CancelGesture ())
			return;

		switch (key_dest)
		{
		case key_message:
			Key_Message (key);
			break;
		case key_menu:
			M_Keydown (key, repeat);
			break;
		case key_game:
		case key_console:
			M_ToggleMenu_f ();
			break;
		default:
			Sys_Error ("Bad key_dest");
		}

		return;
	}

	// key up events only generate commands if the game key binding is
	// a button command (leading + sign).  These will occur even in console mode,
	// to keep the character from continuing an action started before a console
	// switch.  Button commands include the kenum as a parameter, so multiple
	// downs can be matched with ups
	if (!down)
	{
		kb = keybindings[key];
		if (kb && kb[0] == '+')
		{
			q_snprintf (cmd, sizeof (cmd), "-%s %i\n", kb + 1, key);
			Cbuf_AddText (cmd);
		}
		return;
	}

	// during demo playback, most keys bring up the main menu
	if (cls.demoplayback && down && consolekeys[key] && key_dest == key_game && key != K_TAB)
	{
		cmd[0] = 0;
		char *seektime = keydown[K_SHIFT] ? "30" : "10";

		if (key == K_LEFTARROW)
			q_snprintf (cmd, sizeof (cmd), "seek -%s\n", seektime);
		else if (key == K_RIGHTARROW)
			q_snprintf (cmd, sizeof (cmd), "seek +%s\n", seektime);
		else if (key == K_DOWNARROW)
		{
			if (!cls.demopaused)
			{
				cls.demospeed /= 2.f;
				if (cls.demospeed < 0.5f)
				{
					cls.demospeed = 0.f;
					q_snprintf (cmd, sizeof (cmd), "pause\n");
				}
			}
		}
		else if (key == K_UPARROW)
		{
			if (cls.demospeed == 0.f && cls.demopaused)
				q_snprintf (cmd, sizeof (cmd), "pause\n");
			if (cls.demospeed == 0.f || !cls.demopaused)
				cls.demospeed = CLAMP (0.5f, cls.demospeed * 2.f, 64.f);
		}
		else if (key != K_SHIFT)
			M_ToggleMenu_f ();

		Cbuf_AddText (cmd);
		return;
	}

	// if not a consolekey, send to the interpreter no matter what mode is
	if ((key_dest == key_menu && menubound[key] && !M_WaitingForKeyBinding ()) || (key_dest == key_console && !consolekeys[key]) ||
		(key_dest == key_game && (!con_forcedup || !consolekeys[key])))
	{
		kb = keybindings[key];
		if (kb)
		{
			if (kb[0] == '+')
			{ // button commands add keynum as a parm
				q_snprintf (cmd, sizeof (cmd), "%s %i\n", kb, key);
				Cbuf_AddText (cmd);
			}
			else
			{
				Cbuf_AddText (kb);
				Cbuf_AddText ("\n");
			}
		}
		return;
	}

	if (!down)
		return; // other systems only care about key down events

	switch (key_dest)
	{
	case key_message:
		Key_Message (key);
		break;
	case key_menu:
		M_Keydown (key, repeat);
		break;

	case key_game:
	case key_console:
		Key_Console (key);
		break;
	default:
		Sys_Error ("Bad key_dest");
	}
}

/*
===================
Char_Event

Called by the backend when the user has input a character.
===================
*/
void Char_Event (int key)
{
	if (Faceposer_IsActive () && key_dest == key_game)
	{
		if (key >= 32 && key <= 126 && Faceposer_WantsText ())
		{
			char text[2] = {(char)key, 0};
			Faceposer_TextInput (text);
		}
		return;
	}
	if (ModelEditor_IsActive () && key_dest == key_game)
	{
		if (key >= 32 && key <= 126 && ModelEditor_WantsText ())
		{
			char text[2] = {(char)key, 0}; ModelEditor_TextInput (text);
		}
		return;
	}
	if (EditorUI_IsActive () && key_dest == key_game)
	{
		if (key >= 32 && key <= 126 && EditorControls_WantsText ())
		{
			char text[2] = {(char)key, 0}; EditorControls_TextInput (text);
		}
		return;
	}
	if (key < 32 || key > 126)
		return;

#if defined(PLATFORM_OSX) || defined(PLATFORM_MAC)
	if (keydown[K_COMMAND])
		return;
#endif
	if (keydown[K_CTRL])
		return;

	if (key_inputgrab.active)
	{
		key_inputgrab.lastchar = key;
		return;
	}

	switch (key_dest)
	{
	case key_message:
		Char_Message (key);
		break;
	case key_menu:
		M_Charinput (key);
		break;
	case key_game:
		if (!con_forcedup)
			break;
		/* fallthrough */
	case key_console:
		Char_Console (key);
		break;
	default:
		break;
	}
}

/*
===================
Key_TextEntry
===================
*/
qboolean Key_TextEntry (void)
{
	if (key_inputgrab.active)
	{
		// This path is used for simple single-letter inputs (y/n prompts) that also
		// accept controller input, so we don't want an onscreen keyboard for this case.
		return false;
	}

	// key_dest == key_console for a moment while quitting. Don't let that
	// cause SDL_StartTextInput.
	if (m_is_quitting)
		return false;
	if (Faceposer_IsActive () && key_dest == key_game)
		return Faceposer_WantsText ();
	if (ModelEditor_IsActive () && key_dest == key_game)
		return ModelEditor_WantsText ();
	if (EditorUI_IsActive () && key_dest == key_game)
		return EditorControls_WantsText ();

	switch (key_dest)
	{
	case key_message:
		return true;
	case key_menu:
		return M_TextEntry ();
	case key_game:
		// Don't return true even during con_forcedup, because that happens while starting a
		// game and we don't to trigger text input (and the onscreen keyboard on some devices)
		// during this.
		return false;
	case key_console:
		return true;
	default:
		return false;
	}
}

/*
===================
Key_ClearStates
===================
*/
void Key_ClearStates (void)
{
	int i;

	for (i = 0; i < MAX_KEYS; i++)
	{
		if (keydown[i])
			Key_Event (i, false);
	}
	memset (gamepad_active_key, 0, sizeof (gamepad_active_key));
}

/*
===================
Key_UpdateForDest
===================
*/
void Key_UpdateForDest (void)
{
	static qboolean forced = false;

	if (cls.state == ca_dedicated)
		return;
	if ((EditorUI_IsActive () || ModelEditor_IsActive () || Faceposer_IsActive ()) && key_dest == key_game)
	{
		forced = false;
		return;
	}

	switch (key_dest)
	{
	case key_console:
		if (forced && cls.state == ca_connected)
		{
			forced = false;
			IN_Activate ();
			key_dest = key_game;
		}
		break;
	case key_game:
		if (cls.state != ca_connected)
		{
			forced = true;
			IN_DeactivateForConsole ();
			key_dest = key_console;
			break;
		}
	/* fallthrough */
	default:
		forced = false;
		break;
	}
}
