/* Talk: what people say, what may be said back, and what follows from it.
 * No engine dependencies.
 *
 * A dialogue is read from text a writer can keep in a file:
 *
 *     # who speaks, and how their name is shown
 *     speaker ada "Dr. Ada Voss" color 0.6 0.8 1.0
 *     speaker it "?" glitch
 *
 *     == start
 *     ada: You're early. Or I'm late.
 *     [if met_ada] ada: Back again, {visits} times now.
 *     ~ met_ada = 1
 *     ~ visits += 1
 *     * Who are you? -> who
 *     * What did you do? -> what {trust += 1}
 *     * [if corruption >= 2] Leave. ~> Stay. -> stay
 *     -> start
 *
 *     == who
 *     ada: The reason you have guests.
 *     @ ada_explained
 *     -> END
 *
 * `== name` begins a node. Under it, in order: a line someone says
 * (`who: words`), a change to what is remembered (`~ name = 3`, `+=`, `-=`),
 * something the game is told of (`@ name`), things that may be said back
 * (`* words -> node`, any number in a row), and where to go next
 * (`-> node`, or `-> END`). A node that runs out ends the talk.
 *
 * Anything under a node may begin with `[if ...]` and is then there only when
 * that holds (`[if met] -> again` goes on only for someone met before; a
 * reply has its brackets after its star): a name alone (not 0), `!name`, or a name compared with a number
 * (`==`, `!=`, `<`, `<=`, `>`, `>=`), several joined by `and`. `[glitch]`,
 * alone or after a semicolon in the same brackets, has a line shown wrong. A
 * reply may change what is remembered when it is chosen, in braces after
 * where it goes, and may be written as two replies with `~>` between: it is
 * shown as the first and turns into the second while it is looked at.
 * `{name}` in what is said is the number remembered under that name.
 * A line may say how its speaker is to look as they say it, in brackets
 * before the colon: `ada (smile, shrug): You're early.`
 *
 * What is remembered is the caller's to keep: numbers by name.
 */
#ifndef QUIVER_DIALOGUE_H
#define QUIVER_DIALOGUE_H
#include <stdbool.h>
#include <stddef.h>

#define DIALOGUE_MOST_REPLIES 8
#define DIALOGUE_TEXT		  512 /* the longest a line or a reply is shown as */

typedef struct dialogue_s dialogue_t;

/* Reads a dialogue. NULL, with why and on which line in `error`, for text that is not one: a reply that goes to a node
 * there is none of, a line outside any node, a speaker nobody declared. */
dialogue_t *Dialogue_Parse (const char *text, char *error, size_t error_size);
void		Dialogue_Free (dialogue_t *dialogue);
int			Dialogue_NodeCount (const dialogue_t *dialogue);
bool		Dialogue_HasNode (const dialogue_t *dialogue, const char *name);

/* What is remembered, and what the game is told of. */
typedef struct
{
	float (*get) (void *user, const char *name);
	void (*set) (void *user, const char *name, float value);
	void (*event) (void *user, const char *name);
	void *user;
} dialogue_host_t;

typedef enum
{
	DIALOGUE_OVER,	  /* nothing is being said */
	DIALOGUE_LINE,	  /* someone has said something, and waits to go on */
	DIALOGUE_REPLIES, /* something may be said back */
} dialogue_state_t;

typedef struct
{
	const dialogue_t *dialogue;
	dialogue_host_t	  host;
	dialogue_state_t  state;
	int				  node, item;					   /* where it is */
	int				  line;							   /* the line being said, or the last said: it stays up behind the replies */
	int				  replies[DIALOGUE_MOST_REPLIES];  /* the replies that may be given now */
	int				  reply_count;
} dialogue_run_t;

/* Begins at a node: false, and nothing begun, if there is none of that name. It runs on to the first thing that waits. */
bool Dialogue_Begin (dialogue_run_t *run, const dialogue_t *dialogue, const char *node, const dialogue_host_t *host);
/* Goes on from a line. */
void Dialogue_Advance (dialogue_run_t *run);
/* Gives one of the replies that may be given now, counted from 0. False for one that is not there. */
bool Dialogue_Reply (dialogue_run_t *run, int reply);
void Dialogue_End (dialogue_run_t *run);

/* What is on show. A speaker's name is what it is shown as; `glitch` is whether the line is to be shown wrong. False when no line has been said. */
bool Dialogue_Line (const dialogue_run_t *run, const char **speaker, float colour[3], char text[DIALOGUE_TEXT], bool *glitch);
/* How whoever says the line that has just come up is to look as they say it: what was written in brackets after
 * their name, as "smile, shrug" for `wren (smile, shrug): words`. Empty for a line with none, and while a reply is
 * waited for. What the names mean is the caller's affair. */
const char *Dialogue_Marks (const dialogue_run_t *run);
/* A reply that may be given now, and what it turns into while it is looked at, empty for one that stays as it is. */
bool Dialogue_ReplyText (const dialogue_run_t *run, int reply, char text[DIALOGUE_TEXT], char turned[DIALOGUE_TEXT]);
#endif
