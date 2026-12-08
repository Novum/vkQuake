/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2005 John Fitzgibbons and others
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
#include "in_sdl.h"
#include "editor_ui.h"
#include "model_editor.h"
#include "faceposer.h"
#include "editor_controls.h"

#ifdef USE_SDL3

extern cvar_t in_debugkeys;

static SDL_JoystickID joy_active_instaceid = 0; // in SDL3, 0 is the invalid joystick ID
SDL_Gamepad			 *joy_active_controller = NULL;

static void IN_SetupGamepadFeatures (void)
{
	const qboolean has_gyro = joy_active_controller && SDL_GamepadHasSensor (joy_active_controller, SDL_SENSOR_GYRO);
	IN_SetGyroAvailable (has_gyro && SDL_SetGamepadSensorEnabled (joy_active_controller, SDL_SENSOR_GYRO, true));
}

qboolean IN_HasRumble (void)
{
	if (!joy_active_controller)
		return false;
	return SDL_GetBooleanProperty (SDL_GetGamepadProperties (joy_active_controller), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
}

void IN_Rumble (uint16_t low_frequency, uint16_t high_frequency, uint32_t duration_ms)
{
	if (joy_active_controller)
		SDL_RumbleGamepad (joy_active_controller, low_frequency, high_frequency, duration_ms);
}

void IN_StartupJoystick (void)
{
	char			controllerdb[MAX_OSPATH];
	SDL_Gamepad	   *gamecontroller;
	SDL_JoystickID *joysticks;

	if (COM_CheckParm ("-nojoy"))
		return;

	if (!SDL_InitSubSystem (SDL_INIT_GAMEPAD))
	{
		Con_Warning ("could not initialize SDL Gamepad\n");
		return;
	}

	// Load additional SDL controller definitions from gamecontrollerdb.txt
	q_snprintf (controllerdb, sizeof (controllerdb), "%s/gamecontrollerdb.txt", com_basedir);
	int nummappings = SDL_AddGamepadMappingsFromFile (controllerdb);
	if (nummappings > 0)
		Con_Printf ("%d mappings loaded from gamecontrollerdb.txt\n", nummappings);

	// Also try host_parms->userdir
	if (host_parms->userdir != host_parms->basedir)
	{
		q_snprintf (controllerdb, sizeof (controllerdb), "%s/gamecontrollerdb.txt", host_parms->userdir);
		nummappings = SDL_AddGamepadMappingsFromFile (controllerdb);
		if (nummappings > 0)
			Con_Printf ("%d mappings loaded from gamecontrollerdb.txt\n", nummappings);
	}

	int count = 0;
	joysticks = SDL_GetJoysticks (&count);
	if (joysticks)
	{
		for (int i = 0; i < count; i++)
		{
			SDL_JoystickID id = joysticks[i];
			if (SDL_IsGamepad (id))
			{
				const char *controllername = SDL_GetGamepadNameForID (id);
				gamecontroller = SDL_OpenGamepad (id);
				if (gamecontroller)
				{
					Con_Printf ("detected controller: %s\n", controllername != NULL ? controllername : "NULL");

					joy_active_instaceid = id;
					joy_active_controller = gamecontroller;
					IN_SetupGamepadFeatures ();
					SDL_free (joysticks);
					return;
				}
				else
				{
					Con_Warning ("failed to open controller: %s\n", controllername != NULL ? controllername : "NULL");
				}
			}
		}
		SDL_free (joysticks);
	}
}

void IN_ShutdownJoystick (void)
{
	IN_Rumble (0, 0, 0);
	IN_SetGyroAvailable (false);
	IN_SetGamepadInputActive (false);
	joy_altmodifier_pressed = false;
	SDL_QuitSubSystem (SDL_INIT_GAMEPAD);
}

static void IN_DebugTextEvent (SDL_Event *event)
{
	Con_Printf ("SDL_TEXTINPUT '%s' time: %g\n", event->text.text, Sys_DoubleTime ());
}

static void IN_DebugKeyEvent (SDL_Event *event)
{
	const char *eventtype = event->key.down ? "SDL_KEYDOWN" : "SDL_KEYUP";
	Con_Printf (
		"%s scancode: '%s' keycode: '%s' time: %g\n", eventtype, SDL_GetScancodeName (event->key.scancode), SDL_GetKeyName (event->key.key), Sys_DoubleTime ());
}

void IN_SendKeyEvents (void)
{
	SDL_Event event;
	int		  key;
	qboolean  down;

	while (SDL_PollEvent (&event))
	{
		switch (event.type)
		{
		case SDL_EVENT_WINDOW_FOCUS_GAINED:
			S_UnblockSound ();
			VID_FocusGained ();
			break;
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			S_BlockSound ();
			if (EditorUI_IsActive ()) { EditorUI_CancelDrag (); Key_ClearStates (); }
			VID_FocusLost ();
			break;
		// data1/data2 are in pixels, matching vid.width/height, and this also
		// fires when only the display scale changes
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			vid.width = event.window.data1;
			vid.height = event.window.data2;
			vid.restart_next_frame = true;
			Cvar_FindVar ("scr_conscale")->callback (NULL);
			break;
		case SDL_EVENT_TEXT_INPUT:
			IN_SetGamepadInputActive (false);
			if (in_debugkeys.value)
				IN_DebugTextEvent (&event);

			// We use SDL_EVENT_TEXT_INPUT for typing in the console / chat.
			// SDL uses the local keyboard layout and handles modifiers
			// (shift for uppercase, etc.) for us.
			{
				if (Faceposer_IsActive () && key_dest == key_game)
				{
					if (Faceposer_WantsText ())
						Faceposer_TextInput (event.text.text);
					break;
				}
				if (ModelEditor_IsActive () && key_dest == key_game)
				{
					if (ModelEditor_WantsText ()) ModelEditor_TextInput (event.text.text);
					break;
				}
				if (EditorUI_IsActive () && key_dest == key_game && EditorControls_WantsText ())
				{
					EditorControls_TextInput (event.text.text);
					break;
				}
				unsigned char *ch;
				for (ch = (unsigned char *)event.text.text; *ch; ch++)
					if ((*ch & ~0x7F) == 0)
						Char_Event (*ch);
			}
			break;
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			IN_SetGamepadInputActive (false);
			down = event.key.down;

			if (in_debugkeys.value)
				IN_DebugKeyEvent (&event);

			// We interpret the keyboard as the US layout, so keybindings
			// are based on key position, not the label on the key cap.
			key = IN_SDL_ScancodeToQuakeKey (event.key.scancode);

			// though we also pass along the key using the proper current layout for Y/N prompts
			Key_EventWithKeycode (key, down, event.key.key);
			break;

		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			IN_SetGamepadInputActive (false);
			if (event.button.button < 1 || event.button.button > countof (buttonremap))
			{
				Con_Printf ("Ignored event for mouse button %d\n", event.button.button);
				break;
			}
			if (key_dest == key_console)
			{
				int x, y;
				IN_ScaleMouseCoords (event.button.x, event.button.y, &x, &y);
				Con_Mousemove (x, y);
			}
			if (Faceposer_IsActive () && key_dest == key_game)
			{
				int x, y;
				IN_ScaleMouseCoords (event.button.x, event.button.y, &x, &y);
				Faceposer_MouseAt (x, y);
			}
			Key_Event (buttonremap[event.button.button - 1], event.button.down);
			break;

		case SDL_EVENT_MOUSE_WHEEL:
			IN_SetGamepadInputActive (false);
			if (event.wheel.y > 0)
			{
				Key_Event (K_MWHEELUP, true);
				Key_Event (K_MWHEELUP, false);
			}
			else if (event.wheel.y < 0)
			{
				Key_Event (K_MWHEELDOWN, true);
				Key_Event (K_MWHEELDOWN, false);
			}
			break;

		case SDL_EVENT_MOUSE_MOTION:
			IN_SetGamepadInputActive (false);
			IN_MouseMotion (event.motion.xrel, event.motion.yrel);
			if (Faceposer_IsActive () && key_dest == key_game)
			{
				int x, y;
				IN_ScaleMouseCoords (event.motion.x, event.motion.y, &x, &y);
				Faceposer_MouseAt (x, y);
			}
			break;

		case SDL_EVENT_GAMEPAD_ADDED:
			if (joy_active_instaceid == 0)
			{
				joy_active_controller = SDL_OpenGamepad (event.gdevice.which);
				if (joy_active_controller == NULL)
					Con_DPrintf ("Couldn't open game controller\n");
				else
				{
					SDL_Joystick *joy;
					joy = SDL_GetGamepadJoystick (joy_active_controller);
					joy_active_instaceid = SDL_GetJoystickID (joy);
					IN_SetupGamepadFeatures ();
				}
			}
			else
				Con_DPrintf ("Ignoring SDL_EVENT_GAMEPAD_ADDED\n");
			break;
		case SDL_EVENT_GAMEPAD_REMOVED:
			if (joy_active_instaceid != 0 && event.gdevice.which == joy_active_instaceid)
			{
				IN_Rumble (0, 0, 0);
				IN_SetGyroAvailable (false);
				IN_SetGamepadInputActive (false);
				joy_altmodifier_pressed = false;
				SDL_CloseGamepad (joy_active_controller);
				joy_active_controller = NULL;
				joy_active_instaceid = 0;
			}
			else
				Con_DPrintf ("Ignoring SDL_EVENT_GAMEPAD_REMOVED\n");
			break;
		case SDL_EVENT_GAMEPAD_REMAPPED:
			Con_DPrintf ("Ignoring SDL_EVENT_GAMEPAD_REMAPPED\n");
			break;
		case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
			if (event.gsensor.which == joy_active_instaceid && event.gsensor.sensor == SDL_SENSOR_GYRO)
				IN_GyroSample (event.gsensor.data);
			break;

		case SDL_EVENT_LOCALE_CHANGED:
			if (!q_strcasecmp (language.string, "auto"))
				LOC_Load ();
			break;

		case SDL_EVENT_QUIT:
			CL_Disconnect ();
			Sys_Quit ();
			break;

		default:
			break;
		}
	}
}

#ifdef __APPLE__
static SDL_AtomicInt ignoring_mouse_events;
#endif

static bool SDLCALL IN_FilterMouseEvents (const SDL_Event *event)
{
	switch (event->type)
	{
	case SDL_EVENT_MOUSE_MOTION:
		// case SDL_EVENT_MOUSE_BUTTON_DOWN:
		// case SDL_EVENT_MOUSE_BUTTON_UP:
		if (key_dest == key_console)
		{
			int x, y;
			IN_ScaleMouseCoords (event->motion.x, event->motion.y, &x, &y);
			Con_Mousemove (x, y);
		}
		return false;
	}

	return true;
}

static bool SDLCALL IN_SDL_IgnoreMouseEvents (void *userdata, SDL_Event *event)
{
	return IN_FilterMouseEvents (event);
}

#ifdef __APPLE__
qboolean IN_MouseEventsIgnored (void)
{
	return SDL_GetAtomicInt (&ignoring_mouse_events) != 0;
}

static bool SDLCALL IN_SDL_FilterMouseEvents (void *userdata, SDL_Event *event)
{
	if (IN_MouseEventsIgnored ())
		return IN_FilterMouseEvents (event);
	return event->type != SDL_EVENT_MOUSE_MOTION || !IN_IgnoreMacMouseMotion ();
}
#else
#define IN_SDL_FilterMouseEvents IN_SDL_IgnoreMouseEvents
#endif

void IN_BeginIgnoringMouseEvents (void)
{
#ifdef __APPLE__
	SDL_SetAtomicInt (&ignoring_mouse_events, 1);
#endif
	SDL_EventFilter currentFilter = NULL;
	void		   *currentUserdata = NULL;
	SDL_GetEventFilter (&currentFilter, &currentUserdata);

	if (currentFilter != IN_SDL_FilterMouseEvents)
		SDL_SetEventFilter (IN_SDL_FilterMouseEvents, NULL);
#ifdef __APPLE__
	else
		SDL_FilterEvents (IN_SDL_IgnoreMouseEvents, NULL);
#endif
}

void IN_EndIgnoringMouseEvents (void)
{
#ifdef __APPLE__
	SDL_EventFilter currentFilter = NULL;
	void		   *currentUserdata = NULL;
	SDL_SetAtomicInt (&ignoring_mouse_events, 0);
	SDL_GetEventFilter (&currentFilter, &currentUserdata);
	if (currentFilter != IN_SDL_FilterMouseEvents)
		SDL_SetEventFilter (IN_SDL_FilterMouseEvents, NULL);
#else
	SDL_EventFilter currentFilter;
	void		   *currentUserdata;
	if (SDL_GetEventFilter (&currentFilter, &currentUserdata))
		SDL_SetEventFilter (NULL, NULL);
#endif
}

#endif
