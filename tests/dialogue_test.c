/* Talk: Quake/dialogue.c read from text and run, with what is remembered kept here. */
#include "dialogue.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static struct
{
	char  name[32];
	float value;
} kept[32];
static int	kept_count;
static char told[256];

static float Get (void *user, const char *name)
{
	(void)user;
	for (int i = 0; i < kept_count; ++i)
		if (!strcmp (kept[i].name, name)) return kept[i].value;
	return 0;
}

static void Set (void *user, const char *name, float value)
{
	(void)user;
	for (int i = 0; i < kept_count; ++i)
		if (!strcmp (kept[i].name, name))
		{
			kept[i].value = value;
			return;
		}
	snprintf (kept[kept_count].name, sizeof (kept[kept_count].name), "%s", name);
	kept[kept_count++].value = value;
}

static void Told (void *user, const char *name)
{
	(void)user;
	strncat (told, name, sizeof (told) - strlen (told) - 2);
	strcat (told, ",");
}

static const char *const talk =
	"# two people and a thing\n"
	"speaker ada \"Dr. Ada Voss\" color 0.6 0.8 1.0\n"
	"speaker you \"You\"\n"
	"speaker it \"?\" glitch colour 1 0 0\n"
	"\n"
	"== start\n"
	"ada: You're early. Or I'm late.\n"
	"[if met] ada: Back again, {visits} times now.\n"
	"~ met = 1\n"
	"~ visits += 1\n"
	"@ greeted\n"
	"  * Who are you? -> who\n"
	"* What did you do? -> what {trust += 2; asked}\n"
	"* [if trust >= 2 and !afraid] I believe you. -> END\n"
	"* [if corruption >= 2] Leave. ~> Stay. -> stay\n"
	"ada: Nobody ever picks nothing.\n"
	"\n"
	"== who\n"
	"ada: The reason you have guests.\n"
	"@ explained\n"
	"-> start\n"
	"== what\n"
	"ada: I opened a door. All of them, as it turns out.\n"
	"[glitch] ada: It was only meant to be one.\n"
	"== stay\n"
	"it: I am glad.\n"
	"[if never] it: You will not see this.\n"
	"~ corruption -= 1\n"
	"-> END\n"
	"== round\n"
	"-> round\n"
	"== quiet\n"
	"[if never] ada: Nor this.\n"
	"* [if never] Nor this. -> start\n"
	"== fork\n"
	"[if never] -> round\n"
	"[if never] ~ lost = 1\n"
	"[if never] @ lost\n"
	"[if met and visits >= 2] ~ forked += 1\n"
	"[if met] @ forked\n"
	"[if met] -> who\n"
	"ada: Not reached.\n";

int main (void)
{
	char		error[160];
	dialogue_t *d = Dialogue_Parse (talk, error, sizeof (error));
	if (!d) puts (error);
	assert (d && !error[0] && Dialogue_NodeCount (d) == 7 && Dialogue_HasNode (d, "stay") && !Dialogue_HasNode (d, "sta") && !Dialogue_HasNode (d, "END"));

	const dialogue_host_t host = {Get, Set, Told, NULL};
	dialogue_run_t		  run;
	const char			 *who;
	float				  colour[3];
	char				  text[DIALOGUE_TEXT], turned[DIALOGUE_TEXT];
	bool				  glitch;
	assert (!Dialogue_Begin (&run, d, "nowhere", &host) && !Dialogue_Begin (&run, NULL, "start", &host));

	/* It begins at a node and stops at the first line. */
	assert (Dialogue_Begin (&run, d, "start", &host) && run.state == DIALOGUE_LINE);
	assert (Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (who, "Dr. Ada Voss") && !strcmp (text, "You're early. Or I'm late.") && !glitch);
	assert (fabsf (colour[0] - 0.6f) < 1e-6f && fabsf (colour[2] - 1.0f) < 1e-6f);
	assert (!Dialogue_Reply (&run, 0)); /* nothing may be said back yet */
	/* A line that does not hold is passed over; what is remembered is changed and the game told, in order; and then the
	 * replies that hold: two of the four. */
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_REPLIES && run.reply_count == 2 && Get (NULL, "met") == 1 && Get (NULL, "visits") == 1 && !strcmp (told, "greeted,"));
	assert (Dialogue_ReplyText (&run, 0, text, turned) && !strcmp (text, "Who are you?") && !turned[0]);
	assert (Dialogue_ReplyText (&run, 1, text, turned) && !strcmp (text, "What did you do?") && !Dialogue_ReplyText (&run, 2, text, turned));
	/* The line said before the replies is still on show behind them. */
	assert (Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (text, "You're early. Or I'm late."));
	Dialogue_Advance (&run); /* going on is not an answer */
	assert (run.state == DIALOGUE_REPLIES && !Dialogue_Reply (&run, 2) && !Dialogue_Reply (&run, -1));
	/* A reply goes where it says. That node says a line, tells the game and goes back to the start. */
	assert (Dialogue_Reply (&run, 0) && run.state == DIALOGUE_LINE);
	assert (Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (text, "The reason you have guests."));
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_LINE && !strcmp (told, "greeted,explained,") && Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (text, "You're early. Or I'm late."));
	/* This time the second line holds, and has a number in it. */
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_LINE && Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (text, "Back again, 1 times now."));
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_REPLIES && Get (NULL, "visits") == 2);
	/* A reply changes what is remembered when it is chosen: by two, and a name alone is set to 1. */
	assert (Dialogue_Reply (&run, 1) && Get (NULL, "trust") == 2 && Get (NULL, "asked") == 1);
	assert (Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (text, "I opened a door. All of them, as it turns out.") && !glitch);
	Dialogue_Advance (&run);
	assert (Dialogue_Line (&run, &who, colour, text, &glitch) && glitch);
	/* The node runs out: the talk is over, and nothing is on show. */
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_OVER && !run.dialogue && !Dialogue_Line (&run, &who, colour, text, &glitch));
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_OVER);

	/* With more remembered, more may be said: the third reply holds now, and the fourth, which turns into another. */
	Set (NULL, "corruption", 2);
	assert (Dialogue_Begin (&run, d, "start", &host));
	Dialogue_Advance (&run);
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_REPLIES && run.reply_count == 4);
	assert (Dialogue_ReplyText (&run, 3, text, turned) && !strcmp (text, "Leave.") && !strcmp (turned, "Stay."));
	assert (Dialogue_ReplyText (&run, 2, text, turned) && !strcmp (text, "I believe you."));
	/* That one is said by a speaker whose every line is shown wrong, and goes to the end. */
	assert (Dialogue_Reply (&run, 3) && Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (who, "?") && glitch && colour[0] == 1 && colour[1] == 0);
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_OVER && Get (NULL, "corruption") == 1);
	/* A reply that goes to the end ends it. Fear closes that reply. */
	assert (Dialogue_Begin (&run, d, "start", &host));
	Dialogue_Advance (&run);
	Dialogue_Advance (&run);
	assert (run.reply_count == 3 && Dialogue_Reply (&run, 2) && run.state == DIALOGUE_OVER);
	Set (NULL, "afraid", 1);
	assert (Dialogue_Begin (&run, d, "start", &host));
	Dialogue_Advance (&run);
	Dialogue_Advance (&run);
	assert (run.reply_count == 2);
	Dialogue_End (&run);
	assert (run.state == DIALOGUE_OVER && !Dialogue_ReplyText (&run, 0, text, turned));

	/* A node that only goes round is ended and does not hang; one with nothing that holds is over at once. */
	assert (Dialogue_Begin (&run, d, "round", &host) && run.state == DIALOGUE_OVER);
	assert (Dialogue_Begin (&run, d, "quiet", &host) && run.state == DIALOGUE_OVER);
	/* What is in brackets holds for a change, for what the game is told and for where to go, as it does for a line. */
	told[0] = 0;
	assert (Dialogue_Begin (&run, d, "fork", &host) && run.state == DIALOGUE_LINE);
	assert (Dialogue_Line (&run, &who, colour, text, &glitch) && !strcmp (text, "The reason you have guests."));
	assert (Get (NULL, "lost") == 0 && Get (NULL, "forked") == 1 && !strcmp (told, "forked,"));
	Dialogue_End (&run);
	/* With nobody to remember anything, nothing is remembered and nothing breaks. */
	assert (Dialogue_Begin (&run, d, "start", NULL));
	Dialogue_Advance (&run);
	assert (run.state == DIALOGUE_REPLIES && run.reply_count == 2);
	Dialogue_Free (d);
	Dialogue_Free (NULL);

	/* Text that is no dialogue says why, and where. */
	static const struct
	{
		const char *text, *why;
	} wrong[] = {
		{"speaker a \"A\"\na: Hello.\n", "line 2: this is outside any node"},
		{"speaker a \"A\"\n== n\nb: Hello.\n", "line 3: nobody called 'b'"},
		{"speaker a \"A\"\n== n\n* Go. -> nowhere\n", "line 3: there is no node called 'nowhere'"},
		{"== n\n== n\n", "line 2: there is already a node called 'n'"},
		{"speaker a \"A\"\n== n\n[when x] a: Hello.\n", "line 3: what is in brackets"},
		{"speaker a \"A\"\n== n\n[if x >= ] a: Hello.\n", "line 3: expected a number"},
		{"speaker a \"A\"\n== n\n* Go.\n", "line 3: a reply says where it goes"},
		{"speaker a \"A\"\n== n\n~ x * 2\n", "line 3: expected '='"},
		{"speaker a\n", "line 1: a speaker is"},
		{"== n\njust some words\n", "line 2: did not understand this"},
		{"# nothing\n\n", "there is nothing here"},
		{"== n\n-> \n", "line 2: expected the name of a node"},
	};
	for (size_t i = 0; i < sizeof (wrong) / sizeof (wrong[0]); ++i)
	{
		d = Dialogue_Parse (wrong[i].text, error, sizeof (error));
		if (d || !strstr (error, wrong[i].why)) printf ("case %zu: got '%s', wanted '%s'\n", i, d ? "a dialogue" : error, wrong[i].why);
		assert (!d && strstr (error, wrong[i].why));
	}
	assert (!Dialogue_Parse (NULL, error, sizeof (error)));
	/* How a speaker is to look as they say a line is written in brackets after their name, and is there to be asked
	 * for while that line is up: not after it, not for a line that has none, and not while a reply is waited for.
	 * Brackets in what is said are only what is said. */
	{
		const dialogue_host_t host = {Get, Set, Told, NULL};
		dialogue_run_t		  run;
		char				  text[DIALOGUE_TEXT];
		dialogue_t *looks = Dialogue_Parse (
			"speaker ada \"Ada\"\n== start\nada (smile, shrug): Hello (again).\nada: No look.\nada  ( frown ) : Spaced.\nada (bow): Last.\n* Go on -> END\n", error, sizeof (error));
		if (!looks) puts (error);
		assert (looks && Dialogue_Begin (&run, looks, "start", &host));
		assert (!strcmp (Dialogue_Marks (&run), "smile, shrug") && Dialogue_Line (&run, NULL, NULL, text, NULL) && !strcmp (text, "Hello (again)."));
		Dialogue_Advance (&run);
		assert (!strcmp (Dialogue_Marks (&run), "") && Dialogue_Line (&run, NULL, NULL, text, NULL) && !strcmp (text, "No look."));
		Dialogue_Advance (&run);
		assert (!strncmp (Dialogue_Marks (&run), "frown", 5) && Dialogue_Line (&run, NULL, NULL, text, NULL) && !strcmp (text, "Spaced."));
		Dialogue_Advance (&run);
		assert (!strcmp (Dialogue_Marks (&run), "bow"));
		Dialogue_Advance (&run);
		assert (run.state == DIALOGUE_REPLIES && !strcmp (Dialogue_Marks (&run), ""));
		Dialogue_Reply (&run, 0);
		assert (run.state == DIALOGUE_OVER && !strcmp (Dialogue_Marks (&run), "") && !strcmp (Dialogue_Marks (NULL), ""));
		Dialogue_Free (looks);
		assert (!Dialogue_Parse ("speaker ada \"Ada\"\n== start\nada (smile: Hello.\n", error, sizeof (error)) && strstr (error, "who (how they look): words"));
	}
	puts ("PASS: talk read from text and run");
	return 0;
}
