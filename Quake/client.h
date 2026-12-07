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

#ifndef _CLIENT_H_
#define _CLIENT_H_

// client.h

#define CLIENT_USER_INFO_STRING_SIZE 8192

typedef struct
{
	int	 length;
	char map[MAX_STYLESTRING];
	char average; // johnfitz
	char peak;	  // johnfitz
} lightstyle_t;

typedef struct
{
	char  name[MAX_SCOREBOARDNAME];
	float entertime;
	int	  frags;
	int	  colors; // two 4 bit fields
	int	  ping;
	byte  translations[VID_GRADES * 256];

	char userinfo[CLIENT_USER_INFO_STRING_SIZE];
} scoreboard_t;

typedef struct
{
	int	  destcolor[3];
	float percent; // 0-256
} cshift_t;

#define CSHIFT_CONTENTS 0
#define CSHIFT_DAMAGE	1
#define CSHIFT_BONUS	2
#define CSHIFT_POWERUP	3
#define NUM_CSHIFTS		4

#define NAME_LENGTH 64

//
// client_state_t should hold all pieces of the client state
//

#define SIGNONS 4 // signon messages to receive before connected

#define MAX_DLIGHTS 64 // johnfitz -- was 32
typedef struct
{
	vec3_t origin;
	float  radius;
	float  die;		 // stop lighting after this time
	float  decay;	 // drop this each second
	float  minlight; // don't add when contributing less
	int	   key;
	vec3_t color;		  // johnfitz -- lit support via lordhavoc
	vec3_t cone_dir;	  // spotlight direction
	float  cone_cos;	  // cos of the spotlight apex angle, <= -1: not a spotlight
	float  kex_intensity; // > 0: rerelease dynamiclight entity, lit with the KEX falloff (linear over radius, Lambert, linear cone)
} dlight_t;

#define MAX_BEAMS 32 // johnfitz -- was 24
typedef struct
{
	int					 entity;
	struct qmodel_s		*model;
	float				 endtime;
	vec3_t				 start, end;
	const char			*trailname;
	struct trailstate_s *trailstate;
} beam_t;

#define MAX_MAPSTRING 2048
#define MAX_DEMOS	  8
#define MAX_DEMONAME  16

typedef enum
{
	ca_dedicated,	 // a dedicated server with no ability to start a client
	ca_disconnected, // full screen console with no connection
	ca_connected	 // valid netcon, talking to a server
} cactive_t;

//
// the client_static_t structure is persistant through an arbitrary number
// of server connections
//
typedef struct
{
	cactive_t state;

	// personalization data sent to server
	char spawnparms[MAX_MAPSTRING]; // to restart a level

	// demo loop control
	int	 demonum;						 // -1 = don't play demos
	char demos[MAX_DEMOS][MAX_DEMONAME]; // when not playing

	// demo recording info must be here, because record is started before
	// entering a map (and clearing client_state_t)
	qboolean demorecording;
	qboolean demoplayback;

	// did the user pause demo playback? (separate from cl.paused because we don't
	// want a svc_setpause inside the demo to actually pause demo playback).
	qboolean demopaused;
	qboolean demoseeking;
	float	 seektime;
	float	 demospeed;

	// demo file position where the current level starts (after signon packets)
	qfileofs_t demo_prespawn_end;

	qboolean timedemo;
	int		 forcetrack; // -1 = use normal cd track
	FILE	*demofile;
	int		 td_lastframe;	// to meter out one message a frame
	int		 td_startframe; // host_framecount at start
	float	 td_starttime;	// realtime at second frame of timedemo

	// connection information
	int				  signon; // 0 to SIGNONS
	struct qsocket_s *netcon;
	sizebuf_t		  message; // writing buffer to send to server

	char userinfo[CLIENT_USER_INFO_STRING_SIZE];
} client_static_t;

extern client_static_t cls;

//
// the client_state_t structure is wiped completely at every
// server signon
//
typedef struct
{
	int		  movemessages;		 // since connecting to this server
								 // throw out the first couple, so the player
								 // doesn't accidentally do something the
								 // first frame
	int		  ackedmovemessages; // echo of movemessages from the server.
	usercmd_t movecmds[64];		 // ringbuffer of previous movement commands (journal for prediction)
#define MOVECMDS_MASK (countof (cl.movecmds) - 1)
	usercmd_t pendingcmd; // accumulated state from mice+joysticks.

	// information for local display
	int	  stats[MAX_CL_STATS]; // health, etc
	float statsf[MAX_CL_STATS];
	char *statss[MAX_CL_STATS];
	int	  items;			// inventory bit flags
	float item_gettime[32]; // cl.time of aquiring item, for blinking
	float faceanimtime;		// use anim frame if cl.time < this

	float v_dmg_time, v_dmg_roll, v_dmg_pitch;

	cshift_t cshift_empty;				// can be modified by V_cshift_f ()
	cshift_t cshifts[NUM_CSHIFTS];		// color shifts for damage, powerups
	cshift_t prev_cshifts[NUM_CSHIFTS]; // and content types

	// the client maintains its own idea of view angles, which are
	// sent to the server each frame.  The server sets punchangle when
	// the view is temporarliy offset, and an angle reset commands at the start
	// of each level and after teleporting.
	vec3_t mviewangles[2]; // during demo playback viewangles is lerped
						   // between these
	vec3_t viewangles;

	vec3_t mvelocity[2]; // update by server, used for lean+bob
						 // (0 is newest)
	vec3_t velocity;	 // lerped between mvelocity[0] and [1]

	vec3_t punchangle; // temporary offset

	// pitch drifting vars
	float	 idealpitch;
	float	 pitchvel;
	qboolean nodrift;
	float	 driftmove;
	double	 laststop;

	float viewheight;
	float crouch; // local amount for smoothing stepups

	qboolean paused; // send over by server
	qboolean onground;
	qboolean inwater;
	double	 fixangle_time; // timestamp of last svc_setangle message

	int intermission;	// don't change view angle, full screen, etc
	int completed_time; // latched at intermission start

	double mtime[2]; // the timestamp of last two messages
	double time;	 // clients view of time, should be between
					 // servertime and oldservertime to generate
					 // a lerp point for other data
	double oldtime;	 // previous cl.time, time-oldtime is used
					 // to decay light values and smooth step ups

	float last_received_message; // (realtime) for net trouble icon

	//
	// information that is static for the entire time connected to a server
	//
	struct qmodel_s *model_precache[MAX_MODELS];
	struct sfx_s	*sound_precache[MAX_SOUNDS];

	char mapname[128];
	char levelname[128]; // for display on solo scoreboard //johnfitz -- was 40.
	int	 viewentity;	 // cl_entitites[cl.viewentity] = player
	int	 maxclients;
	int	 gametype;

	// refresh related state
	struct qmodel_s *worldmodel; // cl_entitites[0].model
	qboolean		 brushmodels_changed;
	struct efrag_s	*free_efrags;
	int				 num_efrags;
	struct efrag_s **efrag_allocs;
	int				 num_efragallocs;
	entity_t		 viewent; // the gun model

	entity_t *entities; // spike -- moved into here
	int		  max_edicts;
	int		  num_entities;

	entity_t **static_entities; // spike -- was static
	int		   max_static_entities;
	int		   num_statics;

	int cdtrack, looptrack; // cd audio

	// frag scoreboard
	scoreboard_t *scores; // [cl.maxclients]

	unsigned protocol; // johnfitz
	unsigned protocolflags;
	unsigned protocol_pext1; // spike -- flag of fte protocol extensions
	unsigned protocol_pext2; // spike -- flag of fte protocol extensions

	qboolean protocol_particles;
	struct
	{
		const char *name;
		int			index;
	} particle_precache[MAX_PARTICLETYPES];
	struct
	{
		const char *name;
		int			index;
	} local_particle_precache[MAX_PARTICLETYPES];
	int			 ackframes[8]; // big enough to cover burst
	unsigned int ackframes_count;
	qboolean	 requestresend;
	qboolean	 sendprespawn;

	qcvm_t qcvm; // for csqc.

	float zoom;
	float zoomdir;

	qboolean forceunderwater; // force underwater warping/sound distortion even when camera is not submerged (e.g. alk1.2 liquidbrush)

	char serverinfo[SERVER_INFO_STRING_SIZE]; // \key\value infostring data.
} client_state_t;

//
// cvars
//
extern cvar_t cl_name;

extern cvar_t cl_topcolor, cl_bottomcolor;

extern cvar_t cl_upspeed;
extern cvar_t cl_forwardspeed;
extern cvar_t cl_backspeed;
extern cvar_t cl_sidespeed;

extern cvar_t cl_movespeedkey;

extern cvar_t cl_yawspeed;
extern cvar_t cl_pitchspeed;

extern cvar_t cl_anglespeedkey;

extern cvar_t cl_alwaysrun; // QuakeSpasm

extern cvar_t cl_autofire;

extern cvar_t cl_shownet;
extern cvar_t cl_nolerp;

extern cvar_t cfg_unbindall;

extern cvar_t cl_pitchdriftspeed;
extern cvar_t lookspring;
extern cvar_t lookstrafe;
extern cvar_t sensitivity;

extern cvar_t m_pitch;
extern cvar_t m_yaw;
extern cvar_t m_forward;
extern cvar_t m_side;

extern cvar_t cl_startdemos;
extern cvar_t cl_startmenu;

#define MAX_TEMP_ENTITIES 256 // johnfitz -- was 64

extern client_state_t cl;

// FIXME, allocate dynamically
extern lightstyle_t cl_lightstyle[MAX_LIGHTSTYLES];
extern dlight_t		cl_dlights[MAX_DLIGHTS];
extern entity_t		cl_temp_entities[MAX_TEMP_ENTITIES];
extern beam_t		cl_beams[MAX_BEAMS];
extern entity_t	  **cl_visedicts;
extern entity_t	  **cl_visedicts_alpha;
extern int			cl_numvisedicts;
extern int			cl_numvisedicts_alpha_overwater;
extern int			cl_numvisedicts_alpha_underwater;
extern int			cl_maxvisedicts; // extended if we exceeded it the previous frame

//=============================================================================

//
// cl_main
//
dlight_t *CL_AllocDlight (int key);
void	  CL_DecayLights (void);

void CL_RelinkEntities (void);
/* Bind a newly initialized protocol slot to the client render ECS world. */
void CL_ECSBindNetworkEntity (int index);
size_t CL_ECSBytesAllocated (void);
unsigned int CL_ECSBindingCount (void);
/* Full frame-stable local visual array when the batch renderer owns it. */
uint32_t CL_ECSVisualBatch (entity_t **entities);
/* Puts the player's flashlight, if it is on, where this frame's view has
 * it: `eye` and `view_angles` as drawn, `bob` the view's rise in units and
 * `sway` its shift to the right. */
void CL_PlaceFlashlight (const vec3_t eye, const vec3_t view_angles, float bob, float sway);
/* The joints of an entity's ragdoll this frame, each in the world, if it has
 * one of that many joints; else NULL. Good until the next relink. */
/* Smoke as a volume: cl_volume.c. */
void	 CL_Smoke_Init (void);
void	 CL_Smoke_Run (void);
void	 CL_Smoke_Stop (void); /* before a map is let go: nothing of it is looked at after */
qboolean CL_Smoke_Replaces (void); /* the particles that were smoke are not made */
void	 CL_Smoke_Puff (const vec3_t at, float radius, float thick, float warm, const vec3_t going, float burst);
void	 CL_Smoke_Trail (const vec3_t start, const vec3_t end, qboolean rocket);
void	 CL_Smoke_Explosion (const vec3_t at);
void	 CL_Smoke_Dust (const vec3_t at, int count);
void	 CL_Smoke_Muzzle (const vec3_t at, const vec3_t forward, float much); /* what a gun lets out when it is fired: `much` is 1 for a shotgun */
struct cb_context_s;
void CL_Smoke_Draw (struct cb_context_s *cbx);
/* Clouds as a volume: cl_volume.c. */
void	 CL_Clouds_Run (void);
qboolean CL_Clouds_Ready (void); /* there are clouds to draw in the sky */
/* Binds what the sky's shader needs for them after the sky's own texture: `flat` is the colour the map's own clouds are on the whole, and `behind` the sky behind them. */
void CL_Clouds_Bind (struct cb_context_s *cbx, const float flat[3], const float behind[3]);
/* Which way the sun is and how much of it comes through the clouds, 0 to 1, while a sky with clouds in it is being drawn. */
qboolean CL_Clouds_Sun (vec3_t toward, float *through);
/* How much grain smoke, clouds and flares have: none but in 8-bit colour. */
float CL_Volume_Noise (void);
/* The lens flares of the lights in view: r_flare.c. Drawn last of all. */
void R_Flare_Init (void);
void R_Flare_Gather (void); /* between frames: which surfaces give light */
void R_Flare_Draw (struct cb_context_s *cbx);
/* The map of the level, in 3D, while the scores key or +automap is held:
 * cl_automap.c. */
void	 CL_Automap_Init (void);
void	 CL_Automap_Clear (void); /* a new level: what the map was made of goes */
qboolean CL_Automap_Showing (void);
void	 CL_Automap_Draw (struct cb_context_s *cbx);
/* Blood as drops: cl_blood.c. */
#define CL_BLOOD_MOST 2048
void	  CL_Blood_Init (void);
void	  CL_Blood_Splash (const vec3_t org, const vec3_t dir, int count);
void	  CL_Blood_Trail (const vec3_t at, const vec3_t along);
qboolean  CL_Blood_Replaces (void);
void	  CL_Blood_Run (float seconds);
uint32_t  CL_Blood_Count (void);
entity_t *CL_Blood_Entity (uint32_t place);
float CL_FlashlightCharge (void); /* how full the flashlight's battery is, 0 to 1 */
const struct jointpose_s *CL_RagdollPose (const entity_t *e, int numjoints);

void CL_Init (void);

void CL_EstablishConnection (const char *host);
void CL_Signon1 (void);
void CL_Signon2 (void);
void CL_Signon3 (void);
void CL_Signon4 (void);

void CL_Disconnect (void);
void CL_Disconnect_f (void);
void CL_NextDemo (void);

void SV_UpdateInfo (int edict, const char *keyname, const char *value);

//
// cl_input
//
typedef struct
{
	int down[2]; // key nums holding it down
	int state;	 // low bit is down state
} kbutton_t;

extern kbutton_t in_mlook, in_klook;
extern kbutton_t in_strafe;
extern kbutton_t in_speed;
extern kbutton_t in_crouch, in_lean;
extern float	 cl_lean_want[2]; /* how far the player is leaning as the mouse has it, to the right and up, -1 to 1 */
qboolean		 CL_Leaning (void);
void			 CL_LeanMouse (float right, float down, float seconds, float aim[2]);
void			 CL_LeanSettle (float seconds, float aim[2]);

void	 CL_InitInput (void);
void	 CL_AccumulateCmd (void);
void	 CL_SendCmd (void);
void	 CL_SendMove (const usercmd_t *cmd);
int		 CL_ReadFromServer (void);
qboolean CL_AngleLocked (void);
void	 CL_AdjustAngles (void);
void	 CL_BaseMove (usercmd_t *cmd);
void	 CL_FinishMove (usercmd_t *cmd);

void CL_UpdateBeam (struct qmodel_s *m, const char *trailname, const char *impactname, int ent, float *start, float *end);
void CL_ParseTEnt (void);
void CL_UpdateTEnts (void);
/* Reset temporary entities while preserving cache identity across reuse. */
void CL_ClearTempEntities (void);

void CL_FreeState (void);
void CL_ClearState (void);
void CL_ClearTrailStates (void);

//
// cl_demo.c
//
void CL_StopPlayback (void);
int	 CL_GetMessage (void);
void CL_Seek_f (void);

void CL_Stop_f (void);
void CL_Record_f (void);
void CL_PlayDemo_f (void);
void CL_TimeDemo_f (void);
void CL_Resume_Record (qboolean recordsignons);

//
// cl_parse.c
//
void CL_ParseServerMessage (void);
void CL_UpdateBrushModels (void);
void CL_RegisterParticles (void);
void CL_NewTranslation (int slot);

//
// view
//
void V_StartPitchDrift (void);
void V_StopPitchDrift (void);

void V_ParseDamage (void);
void V_SetContentsColor (int contents);

//
// cl_tent
//
void  CL_InitTEnts (void);
void  CL_SignonReply (void);
float CL_TraceLine (vec3_t start, vec3_t end, vec3_t impact, vec3_t normal, int *ent);

//
// chase
//
extern cvar_t chase_active;

void Chase_Init (void);
void TraceLine (vec3_t start, vec3_t end, vec3_t impact);
void Chase_UpdateForClient (void);	// johnfitz
void Chase_UpdateForDrawing (void); // johnfitz

#endif /* _CLIENT_H_ */
