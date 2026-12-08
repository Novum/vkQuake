/* Quiver closed captions: colours, the table of captions by sound, text cut into lines, and the captions on show with
 * their fades. No engine. */
#undef NDEBUG
#include "caption.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int near (float a, float b)
{
	return fabsf (a - b) < 1e-3f;
}

static void test_colors (void)
{
	float c[3] = {9, 9, 9};
	assert (CC_ParseColor ("#ffd166", c) && near (c[0], 1.0f) && near (c[1], 209.0f / 255.0f) && near (c[2], 102.0f / 255.0f));
	assert (CC_ParseColor ("#f80", c) && near (c[0], 1.0f) && near (c[1], 136.0f / 255.0f) && near (c[2], 0.0f));
	assert (CC_ParseColor ("  0.5 0.25 1 ", c) && near (c[0], 0.5f) && near (c[1], 0.25f) && near (c[2], 1.0f));
	assert (CC_ParseColor ("255 128 0", c) && near (c[0], 1.0f) && near (c[1], 128.0f / 255.0f) && near (c[2], 0.0f));
	c[0] = 7;
	assert (!CC_ParseColor ("#ff", c) && !CC_ParseColor ("#ggg", c) && !CC_ParseColor ("#ffd1667", c) && !CC_ParseColor ("1 2", c) && !CC_ParseColor ("red", c) && !CC_ParseColor ("-1 0 0", c) &&
			!CC_ParseColor ("", c) && !CC_ParseColor (NULL, c));
	assert (c[0] == 7.0f); /* left as it was */

	/* a name has its colour always, whatever the case; and the colours of a few names are not all one */
	float a[3], b[3], d[3];
	CC_SpeakerColor ("Gus", a);
	CC_SpeakerColor ("gUS", b);
	assert (near (a[0], b[0]) && near (a[1], b[1]) && near (a[2], b[2]));
	int differ = 0;
	const char *names[] = {"Gus", "Ada", "Narrator", "Guard", "Doctor", "Eve"};
	CC_SpeakerColor (names[0], d);
	for (int i = 1; i < 6; ++i)
	{
		CC_SpeakerColor (names[i], a);
		differ += !(near (a[0], d[0]) && near (a[1], d[1]) && near (a[2], d[2]));
		for (int k = 0; k < 3; ++k)
			assert (a[k] >= 0.0f && a[k] <= 1.0f);
	}
	assert (differ >= 3);
}

static void test_sound_keys (void)
{
	char key[CC_SOUND];
	CC_SoundKey ("vo/ada_hello.wav", key, sizeof (key));
	assert (!strcmp (key, "vo/ada_hello"));
	CC_SoundKey ("Sound\\VO\\Ada_Hello.WAV", key, sizeof (key));
	assert (!strcmp (key, "vo/ada_hello"));
	CC_SoundKey ("/sound/vo/x", key, sizeof (key));
	assert (!strcmp (key, "vo/x"));
	CC_SoundKey ("a.b/c", key, sizeof (key)); /* a dot in a folder is not an extension */
	assert (!strcmp (key, "a.b/c"));
	CC_SoundKey ("vo/very_long_name_very_long_name_very_long_name_very_long_name_very_long_name.wav", key, sizeof (key));
	assert (strlen (key) == CC_SOUND - 1 || strlen (key) < CC_SOUND);
	CC_SoundKey (NULL, key, sizeof (key));
	assert (!key[0]);
}

static void test_tables (void)
{
	const char file[] =
		"\xEF\xBB\xBF// captions\r\n"
		"\r\n"
		"\"vo/ada_hello.wav\" \"Hello, // not a comment\" \"Ada\" \"#ffd166\"  // this is\r\n"
		"vo/gus_hi \"Hi there.\" Gus\n"
		"\"Sound/VO/Narrator.wav\" \"Line one.\\nLine \\\"two\\\".\" \"Narrator\" \"200 220 255\"\n"
		"vo/quiet.wav \"\"\n"
		"vo/ada_hello \"Hello again.\"\n"
		"vo/oops.wav\n"
		"\"vo/open.wav\" \"never closed\n"
		"vo/badcolor.wav \"x\" \"Eve\" \"purple-ish\"\n"
		"vo/last.wav \"No newline at the end.\"";
	cc_table_t t = {0};
	char	   why[128];
	const int  taken = CC_TableParse (&t, file, sizeof (file) - 1, why, sizeof (why));
	assert (taken == 7 && t.count == 7); /* the lines it took: not oops (no words), not open (no closing quote) */
	assert (strstr (why, "line 8")); /* the first it did not understand: vo/oops.wav */
	const cc_entry_t *e = CC_TableFind (&t, "vo/ada_hello.wav");
	assert (e && !strcmp (e->text, "Hello again.") && !e->speaker[0] && !e->has_color); /* the later line wins whole */
	e = CC_TableFind (&t, "VO/GUS_HI.ogg");
	assert (e && !strcmp (e->text, "Hi there.") && !strcmp (e->speaker, "Gus") && !e->has_color);
	e = CC_TableFind (&t, "vo/narrator.wav");
	assert (e && !strcmp (e->text, "Line one.\nLine \"two\".") && !strcmp (e->speaker, "Narrator") && e->has_color && near (e->color[2], 1.0f));
	e = CC_TableFind (&t, "vo/quiet.wav");
	assert (e && !e->text[0]); /* no caption for it */
	e = CC_TableFind (&t, "vo/badcolor.wav");
	assert (e && !strcmp (e->speaker, "Eve") && !e->has_color);
	e = CC_TableFind (&t, "vo/last.wav");
	assert (e && !strcmp (e->text, "No newline at the end."));
	assert (!CC_TableFind (&t, "vo/oops.wav") && !CC_TableFind (&t, "vo/open.wav") && !CC_TableFind (&t, "vo/none.wav"));
	CC_TableClear (&t);
	assert (!t.count && !t.entries);

	/* a table with only what is no use, and one with nothing: nothing taken, nothing broken */
	assert (CC_TableParse (&t, "\"", 1, why, sizeof (why)) == 0);
	assert (CC_TableParse (&t, "", 0, NULL, 0) == 0);
	assert (CC_TableParse (&t, "//", 2, why, sizeof (why)) == 0 && !why[0]);
	CC_TableClear (&t);
}

/* A letter as wide as 1 for these. */
static float measure (const char *text, size_t length, void *user)
{
	(void)user;
	float n = 0;
	for (size_t i = 0; i < length; ++i)
		n += ((unsigned char)text[i] & 0xc0) != 0x80;
	return n;
}

static void lines (const char *text, float width, float indent, int expect, const char *want)
{
	int	 starts[8], lengths[8];
	char got[256] = "";
	const int n = CC_Wrap (text, width, indent, measure, NULL, starts, lengths, 8);
	for (int i = 0; i < n; ++i)
	{
		if (i) strcat (got, "|");
		strncat (got, text + starts[i], (size_t)lengths[i]);
	}
	if (n != expect || strcmp (got, want)) printf ("wrapped \"%s\" to %d lines \"%s\", wanted %d \"%s\"\n", text, n, got, expect, want);
	assert (n == expect && !strcmp (got, want));
}

static void test_wrap (void)
{
	lines ("the quick brown fox", 10, 0, 2, "the quick|brown fox");
	lines ("the quick brown fox", 100, 0, 1, "the quick brown fox");
	lines ("the quick brown fox", 10, 4, 3, "the|quick|brown fox"); /* the first line has room for 6: "the" and no more of "quick" */
	lines ("a  b   c", 4, 0, 2, "a  b|c"); /* spaces inside a line stay; those a cut was made at do not begin the next */
	lines ("one\ntwo three\n\nfour", 20, 0, 4, "one|two three||four"); /* a new line is a new line */
	lines ("supercalifragilistic", 6, 0, 4, "superc|alifra|gilist|ic"); /* a word wider than the line is cut where it must be */
	lines ("   ", 10, 0, 0, "");
	lines ("", 10, 0, 0, "");
	lines ("caf\xC3\xA9 caf\xC3\xA9", 4, 0, 2, "caf\xC3\xA9|caf\xC3\xA9"); /* a letter of two bytes is one */
	lines ("abcdefgh", 0.5f, 0, 8, "a|b|c|d|e|f|g|h"); /* no room at all: a letter to a line, and no end of looping */
	/* more lines than there is room for are left off */
	int starts[2], lengths[2];
	assert (CC_Wrap ("a b c d e f", 1, 0, measure, NULL, starts, lengths, 2) == 2);
}

static void test_alpha_and_list (void)
{
	cc_list_t list;
	CC_Clear (&list);
	const float color[3] = {1, 0.5f, 0.25f};
	CC_Add (&list, 10.0, 5, 2, "Hello there.", "Ada", color, 0.0f, 2.0f); /* 10 to 12 */
	const cc_caption_t *shown[CC_SLOTS];
	assert (CC_Visible (&list, 10.0, 0.1f, 0.5f, 0.4f, 4, shown) == 0); /* alpha 0 at the very start */
	assert (CC_Visible (&list, 10.05, 0.1f, 0.5f, 0.4f, 4, shown) == 1);
	assert (!strcmp (shown[0]->text, "Hello there.") && !strcmp (shown[0]->speaker, "Ada") && near (shown[0]->color[1], 0.5f));
	assert (near (CC_Alpha (shown[0], 10.05, 0.1f, 0.5f, 0.4f), 0.5f)); /* rising */
	assert (near (CC_Alpha (shown[0], 11.0, 0.1f, 0.5f, 0.4f), 1.0f));
	assert (near (CC_Alpha (shown[0], 12.4, 0.1f, 0.5f, 0.4f), 1.0f)); /* lingers 0.5 past the sound */
	assert (near (CC_Alpha (shown[0], 12.7, 0.1f, 0.5f, 0.4f), 0.5f)); /* falling over 0.4 */
	assert (near (CC_Alpha (shown[0], 13.0, 0.1f, 0.5f, 0.4f), 0.0f));
	assert (CC_Visible (&list, 13.0, 0.1f, 0.5f, 0.4f, 4, shown) == 0 && !list.items[0].used); /* and is let go of */

	/* delayed: not before it is heard */
	CC_Clear (&list);
	CC_Add (&list, 20.0, 5, 2, "Later.", NULL, NULL, 0.5f, 1.0f);
	assert (CC_Visible (&list, 20.2, 0.1f, 0.5f, 0.4f, 4, shown) == 0);
	assert (CC_Visible (&list, 20.8, 0.1f, 0.5f, 0.4f, 4, shown) == 1);
	assert (near (shown[0]->color[0], 1.0f) && near (shown[0]->color[2], 1.0f)); /* no speaker: white */

	/* a name with no colour given gets its own */
	CC_Clear (&list);
	CC_Add (&list, 0.0, 1, 2, "Hi.", "Gus", NULL, 0.0f, 1.0f);
	float want[3];
	CC_SpeakerColor ("Gus", want);
	assert (near (list.items[0].color[0], want[0]) && near (list.items[0].color[1], want[1]));

	/* stacked oldest first; only the newest few when there are more */
	CC_Clear (&list);
	CC_Add (&list, 30.0, 1, 2, "one", "A", NULL, 0.0f, 5.0f);
	CC_Add (&list, 30.5, 2, 2, "two", "B", NULL, 0.0f, 5.0f);
	CC_Add (&list, 31.0, 3, 2, "three", "C", NULL, 0.0f, 5.0f);
	assert (CC_Visible (&list, 31.5, 0.1f, 0.5f, 0.4f, 4, shown) == 3 && !strcmp (shown[0]->text, "one") && !strcmp (shown[2]->text, "three"));
	assert (CC_Visible (&list, 31.5, 0.1f, 0.5f, 0.4f, 2, shown) == 2 && !strcmp (shown[0]->text, "two") && !strcmp (shown[1]->text, "three"));

	/* the same words twice (two guards, or one line again) are one caption, to the later end */
	CC_Clear (&list);
	CC_Add (&list, 40.0, 1, 2, "Hey!", "Guard", NULL, 0.0f, 1.0f);
	CC_Add (&list, 40.5, 2, 2, "Hey!", "Guard", NULL, 0.0f, 1.0f);
	assert (CC_Visible (&list, 40.7, 0.1f, 0.5f, 0.4f, 4, shown) == 1 && near ((float)(shown[0]->end - 40.0), 1.5f));
	CC_Add (&list, 40.6, 3, 2, "Hey!", "Other", NULL, 0.0f, 1.0f); /* another speaker is another caption */
	assert (CC_Visible (&list, 40.7, 0.1f, 0.5f, 0.4f, 4, shown) == 2);

	/* a sound stopped, or taken over by another on its channel, fades at once, and only that entity's own channel */
	CC_Clear (&list);
	CC_Add (&list, 50.0, 7, 2, "Cut off.", "Ada", NULL, 0.0f, 10.0f);
	CC_Add (&list, 50.0, 7, 3, "Other channel.", "Ada", NULL, 0.0f, 10.0f);
	CC_Add (&list, 50.0, 8, 2, "Other entity.", "Ada", NULL, 0.0f, 10.0f);
	CC_Stop (&list, 51.0, 7, 2);
	assert (near (CC_Alpha (&list.items[0], 51.0, 0.1f, 0.5f, 0.4f), 1.0f));
	assert (near (CC_Alpha (&list.items[0], 51.2, 0.1f, 0.5f, 0.4f), 0.5f)); /* no linger */
	assert (near (CC_Alpha (&list.items[0], 51.4, 0.1f, 0.5f, 0.4f), 0.0f));
	assert (near (CC_Alpha (&list.items[1], 52.0, 0.1f, 0.5f, 0.4f), 1.0f) && near (CC_Alpha (&list.items[2], 52.0, 0.1f, 0.5f, 0.4f), 1.0f));
	CC_Stop (&list, 52.0, 7, 0); /* channel 0 never replaces */
	assert (near (CC_Alpha (&list.items[1], 52.0, 0.1f, 0.5f, 0.4f), 1.0f));
	CC_Stop (&list, 52.0, 7, -1); /* -1 takes every sound of the entity */
	assert (near (CC_Alpha (&list.items[1], 52.4, 0.1f, 0.5f, 0.4f), 0.0f) && near (CC_Alpha (&list.items[2], 52.4, 0.1f, 0.5f, 0.4f), 1.0f));
	/* stopping after the sound ended, in the linger, changes nothing */
	CC_Clear (&list);
	CC_Add (&list, 60.0, 7, 2, "Done.", "Ada", NULL, 0.0f, 1.0f);
	CC_Stop (&list, 61.2, 7, 2);
	assert (near (CC_Alpha (&list.items[0], 61.4, 0.1f, 0.5f, 0.4f), 1.0f));

	/* full: the oldest makes room */
	CC_Clear (&list);
	for (int i = 0; i < CC_SLOTS + 3; ++i)
	{
		char text[16];
		snprintf (text, sizeof (text), "line %d", i);
		CC_Add (&list, 70.0 + i * 0.01, 1, 2, text, NULL, NULL, 0.0f, 50.0f);
	}
	const cc_caption_t *all[CC_SLOTS];
	assert (CC_Visible (&list, 71.0, 0.1f, 0.5f, 0.4f, CC_SLOTS, all) == CC_SLOTS);
	assert (!strcmp (all[0]->text, "line 3") && !strcmp (all[CC_SLOTS - 1]->text, "line 18"));

	/* long words are cut inside a letter's boundary, and a line without a length is given one */
	CC_Clear (&list);
	char big[CC_TEXT * 2];
	memset (big, 'a', sizeof (big) - 1);
	big[sizeof (big) - 1] = 0;
	memcpy (big + CC_TEXT - 2, "\xC3\xA9\xC3\xA9", 4); /* an e-acute across the end of what is kept */
	CC_Add (&list, 80.0, 1, 2, big, "A", NULL, 0.0f, 0.0f);
	{
		/* what is kept is whole letters: every lead byte has all of its continuation bytes */
		const unsigned char *t = (const unsigned char *)list.items[0].text;
		assert (strlen ((const char *)t) < CC_TEXT);
		for (size_t i = 0; t[i]; ++i)
		{
			const int more = t[i] >= 0xf0 ? 3 : t[i] >= 0xe0 ? 2 : t[i] >= 0xc0 ? 1 : 0;
			for (int k = 1; k <= more; ++k)
				assert ((t[i + (size_t)k] & 0xc0) == 0x80);
			i += (size_t)more;
		}
	}
	assert (list.items[0].end - 80.0 >= 2.0);
	assert (CC_Estimate ("") == 2.0f && CC_Estimate ("a line of text that is quite a bit longer than a few words are") > 4.0f);
	CC_Add (&list, 80.0, 1, 2, "", "A", NULL, 0.0f, 1.0f); /* no words: nothing added */
	CC_Add (&list, 80.0, 1, 2, NULL, "A", NULL, 0.0f, 1.0f);
}

int main (void)
{
	test_colors ();
	test_sound_keys ();
	test_tables ();
	test_wrap ();
	test_alpha_and_list ();
	printf ("caption_test: all passed\n");
	return 0;
}
