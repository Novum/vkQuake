/* Talk on the server: who is talking to whom, what the game remembers of it,
 * and what a player's screen is to show. The words themselves are files in
 * the game's dialogue folder, read by dialogue.c. See docs/dialogue.md. */
#ifndef QUIVER_SV_DIALOGUE_H
#define QUIVER_SV_DIALOGUE_H
#include "dialogue.h"

void SV_Dialogue_Init (void);
/* A map has begun: nobody is talking. What is remembered is kept. */
void SV_Dialogue_Reset (void);
/* Each server tick, before the game's own code: what the players who are talking have pressed. */
void SV_Dialogue_Tick (void);

/* What the game remembers: numbers by name, 0 for a name it has never heard. Kept from map to map, written into a saved
 * game, and forgotten when a new game is begun. */
float SV_Story_Get (const char *name);
void  SV_Story_Set (const char *name, float value);
void  SV_Story_Clear (void);
void  SV_Story_WriteSave (void (*write) (void *context, const char *line), void *context);
void  SV_Story_ReadSave (const char *line);

/* What a player's screen is to show of the talk it is in. */
typedef struct
{
	int	  serial;				 /* goes up whenever what is on show changes */
	char  speaker[64];
	float colour[3];
	char  text[DIALOGUE_TEXT];
	bool  glitch;
	float shown_for;			 /* seconds the line has been on show */
	bool  all_at_once;			 /* the player has asked for the rest of the line now */
	int	  reply_count;
	char  replies[DIALOGUE_MOST_REPLIES][DIALOGUE_TEXT];
	char  turned[DIALOGUE_MOST_REPLIES][DIALOGUE_TEXT];
	float replies_for;			 /* seconds the replies have been on show */
} dialogue_view_t;
/* False if that player, counted from 1 as its entity is, is not talking. */
qboolean SV_Dialogue_View (int player, dialogue_view_t *view);
/* Whether that player is talking, without the cost of reading what is said. */
qboolean SV_Dialogue_Talking (int player);
/* How many letters of a line are on show each second. */
#define DIALOGUE_LETTERS_A_SECOND 48.0f

/* The client's part: drawn over the game while its player is talking. */
struct cb_context_s;
void CL_Dialogue_Draw (struct cb_context_s *cbx);
void CL_Dialogue_Init (void);
qboolean CL_Dialogue_Showing (void); // someone is talking to the player this game shows
/* A key or a mouse button while a talk is on show: true if the talk took it, and the game's bindings do not get it. */
qboolean CL_Dialogue_KeyEvent (int key, qboolean down);

/* For game code. */
void PF_dialogue_start (void);
void PF_dialogue_active (void);
void PF_dialogue_end (void);
void PF_story_get (void);
void PF_story_set (void);
#endif
