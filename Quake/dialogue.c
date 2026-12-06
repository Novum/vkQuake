/* Talk: what people say, what may be said back, and what follows from it. See dialogue.h. */
#include "dialogue.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
	ITEM_LINE,
	ITEM_REPLY,
	ITEM_SET,
	ITEM_EVENT,
	ITEM_GOTO,
};

enum
{
	OP_SET,
	OP_ADD,
	OP_SUBTRACT,
};

enum
{
	TEST_TRUE,
	TEST_FALSE,
	TEST_EQUAL,
	TEST_UNEQUAL,
	TEST_LESS,
	TEST_LESS_EQUAL,
	TEST_MORE,
	TEST_MORE_EQUAL,
};

#define TO_END	   (-1)
#define UNRESOLVED (-2)

typedef struct
{
	int	  name; /* in the text store */
	int	  how;
	float value;
} test_t;

typedef struct
{
	int	  name;
	int	  op;
	float value;
} change_t;

typedef struct
{
	int	 kind;
	int	 text;	  /* what is said, the reply, or the event's name */
	int	 turned;  /* a reply: what it turns into, or -1 */
	int	 speaker; /* a line: who says it */
	int	 marks;	  /* a line: how they are to look as they say it, or -1 */
	int	 target;  /* a reply or a goto: the node, or TO_END */
	int	 target_name, source_line;
	int	 first_test, test_count;
	int	 first_change, change_count;
	bool glitch;
} item_t;

typedef struct
{
	int name, first_item, item_count;
} node_t;

typedef struct
{
	int	  id, shown;
	float colour[3];
	bool  glitch;
} speaker_t;

struct dialogue_s
{
	char	  *text;
	size_t	   text_used, text_room;
	item_t	  *items;
	int		   item_count, item_room;
	node_t	  *nodes;
	int		   node_count, node_room;
	speaker_t *speakers;
	int		   speaker_count, speaker_room;
	test_t	  *tests;
	int		   test_count, test_room;
	change_t  *changes;
	int		   change_count, change_room;
};

/* ---- reading ---- */

static bool Grow (void **array, int *room, int wanted, size_t each)
{
	if (wanted <= *room) return true;
	const int more = *room ? *room * 2 : 16;
	void	 *grown = realloc (*array, (size_t)(more > wanted ? more : wanted) * each);
	if (!grown) return false;
	*array = grown;
	*room = more > wanted ? more : wanted;
	return true;
}

/* Keeps a copy of some text and says where. Less than 0 if it cannot. */
static int Keep (dialogue_t *d, const char *text, size_t length)
{
	if (d->text_used + length + 1 > d->text_room)
	{
		size_t room = d->text_room ? d->text_room * 2 : 1024;
		while (room < d->text_used + length + 1)
			room *= 2;
		char *grown = realloc (d->text, room);
		if (!grown) return -1;
		d->text = grown;
		d->text_room = room;
	}
	const int at = (int)d->text_used;
	memcpy (d->text + at, text, length);
	d->text[at + length] = 0;
	d->text_used += length + 1;
	return at;
}

static const char *Blank (const char *s)
{
	while (*s == ' ' || *s == '\t')
		++s;
	return s;
}

static size_t Trimmed (const char *s, size_t length)
{
	while (length && (s[length - 1] == ' ' || s[length - 1] == '\t' || s[length - 1] == '\r'))
		--length;
	return length;
}

static bool NameChar (char c)
{
	return isalnum ((unsigned char)c) || c == '_' || c == '.';
}

/* A name at the start of `s`: its length, or 0. */
static size_t NameAt (const char *s)
{
	size_t n = 0;
	if (!(isalpha ((unsigned char)*s) || *s == '_')) return 0;
	while (NameChar (s[n]))
		++n;
	return n;
}

static void Complain (char *error, size_t size, int line, const char *format, ...)
{
	if (!error || !size || error[0]) return;
	const int used = snprintf (error, size, "line %d: ", line);
	if (used < 0 || (size_t)used >= size) return;
	va_list args;
	va_start (args, format);
	vsnprintf (error + used, size - (size_t)used, format, args);
	va_end (args);
}

/* The tests in `[if a and b >= 2; glitch]`, from just inside the bracket to its end. */
static bool ReadBracket (dialogue_t *d, const char *s, size_t length, item_t *item, char *error, size_t error_size, int line)
{
	size_t i = 0;
	item->first_test = d->test_count;
	while (i < length)
	{
		while (i < length && (s[i] == ' ' || s[i] == '\t' || s[i] == ';'))
			++i;
		if (i >= length) break;
		if (!strncmp (s + i, "glitch", 6) && (i + 6 == length || !NameChar (s[i + 6])))
		{
			item->glitch = true;
			i += 6;
			continue;
		}
		if (strncmp (s + i, "if", 2) || (i + 2 < length && NameChar (s[i + 2])))
		{
			Complain (error, error_size, line, "what is in brackets begins with 'if' or is 'glitch'");
			return false;
		}
		i += 2;
		for (;;)
		{
			while (i < length && (s[i] == ' ' || s[i] == '\t'))
				++i;
			test_t test = {0, TEST_TRUE, 0};
			if (i < length && s[i] == '!')
			{
				test.how = TEST_FALSE;
				++i;
			}
			const size_t name = i < length ? NameAt (s + i) : 0;
			if (!name || i + name > length)
			{
				Complain (error, error_size, line, "expected a name after 'if'");
				return false;
			}
			test.name = Keep (d, s + i, name);
			i += name;
			while (i < length && (s[i] == ' ' || s[i] == '\t'))
				++i;
			static const struct
			{
				const char *sign;
				int			how;
			} signs[] = {{"==", TEST_EQUAL}, {"!=", TEST_UNEQUAL}, {"<=", TEST_LESS_EQUAL}, {">=", TEST_MORE_EQUAL}, {"<", TEST_LESS}, {">", TEST_MORE}};
			for (size_t k = 0; k < sizeof (signs) / sizeof (signs[0]) && test.how == TEST_TRUE; ++k)
			{
				const size_t wide = strlen (signs[k].sign);
				if (i + wide <= length && !strncmp (s + i, signs[k].sign, wide))
				{
					char *end;
					test.value = strtof (s + i + wide, &end);
					if (end == s + i + wide || end > s + length)
					{
						Complain (error, error_size, line, "expected a number after '%s'", signs[k].sign);
						return false;
					}
					test.how = signs[k].how;
					i = (size_t)(end - s);
				}
			}
			if (test.name < 0 || !Grow ((void **)&d->tests, &d->test_room, d->test_count + 1, sizeof (*d->tests))) return false;
			d->tests[d->test_count++] = test;
			while (i < length && (s[i] == ' ' || s[i] == '\t'))
				++i;
			if (i + 3 <= length && !strncmp (s + i, "and", 3) && (i + 3 == length || !NameChar (s[i + 3])))
			{
				i += 3;
				continue;
			}
			break;
		}
		if (i < length && s[i] != ';' && s[i] != ' ' && s[i] != '\t')
		{
			Complain (error, error_size, line, "did not understand '%.*s' in a condition", (int)(length - i), s + i);
			return false;
		}
	}
	item->test_count = d->test_count - item->first_test;
	return true;
}

/* `name = 3`, `name += 1`, `name -= 2`, or a name alone, which is set to 1. */
static bool ReadChange (dialogue_t *d, const char *s, size_t length, char *error, size_t error_size, int line)
{
	const char *end = s + length;
	s = Blank (s);
	const size_t name = NameAt (s);
	if (!name || s + name > end)
	{
		Complain (error, error_size, line, "expected the name of what is to be remembered");
		return false;
	}
	change_t	change = {Keep (d, s, name), OP_SET, 1};
	const char *rest = Blank (s + name);
	if (rest < end)
	{
		if (!strncmp (rest, "+=", 2)) change.op = OP_ADD;
		else if (!strncmp (rest, "-=", 2))
			change.op = OP_SUBTRACT;
		else if (*rest != '=')
		{
			Complain (error, error_size, line, "expected '=', '+=' or '-=' after '%.*s'", (int)name, s);
			return false;
		}
		rest += change.op == OP_SET ? 1 : 2;
		char *after;
		change.value = strtof (rest, &after);
		if (after == rest || Blank (after) < end)
		{
			Complain (error, error_size, line, "expected a number to remember");
			return false;
		}
	}
	if (change.name < 0 || !Grow ((void **)&d->changes, &d->change_room, d->change_count + 1, sizeof (*d->changes))) return false;
	d->changes[d->change_count++] = change;
	return true;
}

static int FindNode (const dialogue_t *d, const char *name, size_t length)
{
	for (int i = 0; i < d->node_count; ++i)
		if (strlen (d->text + d->nodes[i].name) == length && !strncmp (d->text + d->nodes[i].name, name, length)) return i;
	return -1;
}

static int FindSpeaker (const dialogue_t *d, const char *name, size_t length)
{
	for (int i = 0; i < d->speaker_count; ++i)
		if (strlen (d->text + d->speakers[i].id) == length && !strncmp (d->text + d->speakers[i].id, name, length)) return i;
	return -1;
}

void Dialogue_Free (dialogue_t *d)
{
	if (!d) return;
	free (d->text);
	free (d->items);
	free (d->nodes);
	free (d->speakers);
	free (d->tests);
	free (d->changes);
	free (d);
}

/* ` -> name` at the end of a reply or a goto: the name kept, to be found when every node is known. */
static bool ReadTarget (dialogue_t *d, const char *s, size_t length, item_t *item, char *error, size_t error_size, int line)
{
	const char *end = s + length;
	s = Blank (s);
	const size_t name = NameAt (s);
	if (!name || s + name > end || Trimmed (s, (size_t)(end - s)) != name)
	{
		Complain (error, error_size, line, "expected the name of a node after '->'");
		return false;
	}
	item->target_name = Keep (d, s, name);
	item->target = UNRESOLVED;
	return item->target_name >= 0;
}

dialogue_t *Dialogue_Parse (const char *text, char *error, size_t error_size)
{
	if (error && error_size) error[0] = 0;
	if (!text) return NULL;
	dialogue_t *d = calloc (1, sizeof (*d));
	if (!d) return NULL;
	int	 line = 0;
	bool ok = true;
	while (*text && ok)
	{
		const char *end = strchr (text, '\n');
		size_t		length = end ? (size_t)(end - text) : strlen (text);
		const char *s = Blank (text);
		length = Trimmed (s, length - (size_t)(s - text));
		++line;
		text = end ? end + 1 : text + strlen (text);
		if (!length || *s == '#' || !strncmp (s, "//", 2)) continue;

		if (!strncmp (s, "speaker", 7) && (s[7] == ' ' || s[7] == '\t'))
		{
			const char	*id = Blank (s + 7);
			const size_t id_length = NameAt (id);
			const char	*quote = id_length ? Blank (id + id_length) : id, *close = *quote == '"' ? strchr (quote + 1, '"') : NULL;
			if (!id_length || !close || close >= s + length)
			{
				Complain (error, error_size, line, "a speaker is: speaker name \"Name as shown\"");
				ok = false;
				break;
			}
			speaker_t speaker = {Keep (d, id, id_length), Keep (d, quote + 1, (size_t)(close - quote - 1)), {1, 1, 1}, false};
			const char *rest = Blank (close + 1), *line_end = s + length;
			while (rest < line_end && ok)
			{
				if (!strncmp (rest, "glitch", 6))
				{
					speaker.glitch = true;
					rest = Blank (rest + 6);
				}
				else if (!strncmp (rest, "color", 5) || !strncmp (rest, "colour", 6))
				{
					rest += rest[4] == 'r' ? 5 : 6;
					for (int k = 0; k < 3 && ok; ++k)
					{
						char *after;
						speaker.colour[k] = strtof (rest, &after);
						if (after == rest) ok = false;
						rest = after;
					}
					rest = Blank (rest);
					if (!ok) Complain (error, error_size, line, "a colour is three numbers from 0 to 1");
				}
				else
				{
					Complain (error, error_size, line, "did not understand '%.*s' after a speaker's name", (int)(line_end - rest), rest);
					ok = false;
				}
			}
			if (ok && (speaker.id < 0 || speaker.shown < 0 || !Grow ((void **)&d->speakers, &d->speaker_room, d->speaker_count + 1, sizeof (*d->speakers)))) ok = false;
			if (ok) d->speakers[d->speaker_count++] = speaker;
			continue;
		}
		if (!strncmp (s, "==", 2))
		{
			const char	*name = Blank (s + 2);
			const size_t name_length = NameAt (name);
			if (!name_length || Trimmed (name, length - (size_t)(name - s)) != name_length)
			{
				Complain (error, error_size, line, "a node is: == name");
				ok = false;
				break;
			}
			if (FindNode (d, name, name_length) >= 0)
			{
				Complain (error, error_size, line, "there is already a node called '%.*s'", (int)name_length, name);
				ok = false;
				break;
			}
			if (!Grow ((void **)&d->nodes, &d->node_room, d->node_count + 1, sizeof (*d->nodes)))
			{
				ok = false;
				break;
			}
			d->nodes[d->node_count++] = (node_t){Keep (d, name, name_length), d->item_count, 0};
			continue;
		}
		if (!d->node_count)
		{
			Complain (error, error_size, line, "this is outside any node: begin one with '== name'");
			ok = false;
			break;
		}

		item_t item;
		memset (&item, 0, sizeof (item));
		item.turned = item.speaker = item.marks = item.target_name = -1;
		item.target = TO_END;
		item.source_line = line;
		item.first_test = d->test_count;
		item.first_change = d->change_count;
		const char *line_end = s + length;

		/* What is in brackets comes first, whatever follows: a line, a change, something told, or where to go. */
		if (*s == '[')
		{
			const char *close = memchr (s, ']', (size_t)(line_end - s));
			if (!close)
			{
				Complain (error, error_size, line, "a '[' is not closed");
				ok = false;
				break;
			}
			if (!ReadBracket (d, s + 1, (size_t)(close - s - 1), &item, error, error_size, line))
			{
				ok = false;
				break;
			}
			s = Blank (close + 1);
			item.first_change = d->change_count;
		}

		if (*s == '~')
		{
			item.kind = ITEM_SET;
			if (!ReadChange (d, s + 1, (size_t)(line_end - s - 1), error, error_size, line)) ok = false;
			item.change_count = d->change_count - item.first_change;
		}
		else if (*s == '@')
		{
			const char	*name = Blank (s + 1);
			const size_t name_length = NameAt (name);
			if (!name_length || name + name_length != line_end)
			{
				Complain (error, error_size, line, "what the game is told of is: @ name");
				ok = false;
			}
			item.kind = ITEM_EVENT;
			item.text = Keep (d, name, name_length);
		}
		else if (!strncmp (s, "->", 2))
		{
			item.kind = ITEM_GOTO;
			if (!ReadTarget (d, s + 2, (size_t)(line_end - s - 2), &item, error, error_size, line)) ok = false;
		}
		else
		{
			const bool reply = *s == '*';
			if (reply) s = Blank (s + 1);
			if (reply && *s == '[')
			{
				const char *close = memchr (s, ']', (size_t)(line_end - s));
				if (!close)
				{
					Complain (error, error_size, line, "a '[' is not closed");
					ok = false;
				}
				else if (!ReadBracket (d, s + 1, (size_t)(close - s - 1), &item, error, error_size, line))
					ok = false;
				if (ok) s = Blank (close + 1);
			}
			if (ok && reply)
			{
				item.kind = ITEM_REPLY;
				/* What follows the last '->' is where it goes, and braces after that what it changes. */
				const char *arrow = NULL;
				for (const char *p = s; p + 1 < line_end; ++p)
					if (p[0] == '-' && p[1] == '>' && (p == s || p[-1] != '~')) arrow = p;
				if (!arrow)
				{
					Complain (error, error_size, line, "a reply says where it goes: * words -> node");
					ok = false;
				}
				else
				{
					const char *brace = memchr (arrow, '{', (size_t)(line_end - arrow));
					const char *target_end = brace ? brace : line_end;
					if (!ReadTarget (d, arrow + 2, (size_t)(target_end - arrow - 2), &item, error, error_size, line)) ok = false;
					if (ok && brace)
					{
						const char *close = memchr (brace, '}', (size_t)(line_end - brace));
						if (!close || Blank (close + 1) != line_end)
						{
							Complain (error, error_size, line, "a '{' is not closed at the end of the reply");
							ok = false;
						}
						for (const char *part = brace + 1; ok && part < close;)
						{
							const char *stop = memchr (part, ';', (size_t)(close - part));
							if (!stop) stop = close;
							if (Trimmed (Blank (part), (size_t)(stop - Blank (part))) && !ReadChange (d, part, (size_t)(stop - part), error, error_size, line)) ok = false;
							part = stop + 1;
						}
						item.change_count = d->change_count - item.first_change;
					}
					/* The words, and what they turn into. */
					const char *turn = NULL;
					for (const char *p = s; p + 1 < arrow; ++p)
						if (p[0] == '~' && p[1] == '>') turn = p;
					const char *words_end = turn ? turn : arrow;
					item.text = Keep (d, s, Trimmed (s, (size_t)(words_end - s)));
					if (turn)
					{
						const char *second = Blank (turn + 2);
						item.turned = Keep (d, second, Trimmed (second, (size_t)(arrow - second)));
					}
					if (ok && !d->text[item.text])
					{
						Complain (error, error_size, line, "a reply has no words");
						ok = false;
					}
				}
			}
			else if (ok)
			{
				item.kind = ITEM_LINE;
				const size_t who = NameAt (s);
				const char	*colon = who ? Blank (s + who) : s;
				/* How they are to look as they say it, in brackets before the colon: wren (smile, shrug): words */
				const char *marks = NULL, *marks_end = NULL;
				if (who && *colon == '(')
				{
					marks = Blank (colon + 1);
					marks_end = memchr (marks, ')', (size_t)(line_end - marks));
					colon = marks_end ? Blank (marks_end + 1) : colon;
				}
				if (!who || *colon != ':' || (marks && !marks_end))
				{
					Complain (error, error_size, line, "did not understand this: a line someone says is 'who: words', or 'who (how they look): words'");
					ok = false;
				}
				else if ((item.speaker = FindSpeaker (d, s, who)) < 0)
				{
					Complain (error, error_size, line, "nobody called '%.*s' has been declared with 'speaker'", (int)who, s);
					ok = false;
				}
				else
				{
					const char *words = Blank (colon + 1);
					item.text = Keep (d, words, (size_t)(line_end - words));
					if (marks && marks_end > marks && (item.marks = Keep (d, marks, (size_t)(marks_end - marks))) < 0) ok = false;
				}
			}
		}
		if (ok && (item.text < 0 || !Grow ((void **)&d->items, &d->item_room, d->item_count + 1, sizeof (*d->items)))) ok = false;
		if (ok)
		{
			d->items[d->item_count++] = item;
			d->nodes[d->node_count - 1].item_count++;
		}
	}
	/* Where everything goes, now that every node is known. */
	for (int i = 0; ok && i < d->item_count; ++i)
	{
		item_t *item = &d->items[i];
		if (item->target != UNRESOLVED) continue;
		const char *name = d->text + item->target_name;
		if (!strcmp (name, "END")) item->target = TO_END;
		else if ((item->target = FindNode (d, name, strlen (name))) < 0)
		{
			Complain (error, error_size, item->source_line, "there is no node called '%s'", name);
			ok = false;
		}
	}
	if (ok && !d->node_count)
	{
		Complain (error, error_size, line ? line : 1, "there is nothing here: a dialogue has at least one node");
		ok = false;
	}
	if (!ok)
	{
		if (error && error_size && !error[0]) snprintf (error, error_size, "line %d: out of memory", line);
		Dialogue_Free (d);
		return NULL;
	}
	return d;
}

int Dialogue_NodeCount (const dialogue_t *d)
{
	return d ? d->node_count : 0;
}

bool Dialogue_HasNode (const dialogue_t *d, const char *name)
{
	return d && name && FindNode (d, name, strlen (name)) >= 0;
}

/* ---- running ---- */

static float Remembered (const dialogue_run_t *run, const char *name)
{
	const float value = run->host.get ? run->host.get (run->host.user, name) : 0;
	return isfinite (value) ? value : 0;
}

static bool Holds (const dialogue_run_t *run, const item_t *item)
{
	const dialogue_t *d = run->dialogue;
	for (int i = 0; i < item->test_count; ++i)
	{
		const test_t *test = &d->tests[item->first_test + i];
		const float	  value = Remembered (run, d->text + test->name);
		bool		  holds = false;
		switch (test->how)
		{
		case TEST_TRUE:
			holds = value != 0;
			break;
		case TEST_FALSE:
			holds = value == 0;
			break;
		case TEST_EQUAL:
			holds = value == test->value;
			break;
		case TEST_UNEQUAL:
			holds = value != test->value;
			break;
		case TEST_LESS:
			holds = value < test->value;
			break;
		case TEST_LESS_EQUAL:
			holds = value <= test->value;
			break;
		case TEST_MORE:
			holds = value > test->value;
			break;
		case TEST_MORE_EQUAL:
			holds = value >= test->value;
			break;
		}
		if (!holds) return false;
	}
	return true;
}

static void Change (dialogue_run_t *run, const item_t *item)
{
	const dialogue_t *d = run->dialogue;
	for (int i = 0; i < item->change_count && run->host.set; ++i)
	{
		const change_t *change = &d->changes[item->first_change + i];
		const char	   *name = d->text + change->name;
		const float		was = change->op == OP_SET ? 0 : Remembered (run, name);
		run->host.set (run->host.user, name, change->op == OP_SET ? change->value : change->op == OP_ADD ? was + change->value : was - change->value);
	}
}

/* Goes on from where it is to the next thing that waits: a line, or replies. */
static void Run (dialogue_run_t *run)
{
	const dialogue_t *d = run->dialogue;
	run->state = DIALOGUE_OVER;
	run->reply_count = 0;
	/* A talk that only ever goes round is one a writer got wrong: it is ended and not let hang the game. */
	for (int steps = 0; steps < 4096; ++steps)
	{
		if (run->node < 0 || run->node >= d->node_count) return;
		const node_t *node = &d->nodes[run->node];
		if (run->item >= node->item_count) return;
		const item_t *item = &d->items[node->first_item + run->item];
		switch (item->kind)
		{
		case ITEM_LINE:
			++run->item;
			if (!Holds (run, item)) break;
			run->line = node->first_item + run->item - 1;
			run->state = DIALOGUE_LINE;
			return;
		case ITEM_REPLY:
			/* Every reply in a row, of which those that hold may be given. */
			while (run->item < node->item_count && d->items[node->first_item + run->item].kind == ITEM_REPLY)
			{
				if (run->reply_count < DIALOGUE_MOST_REPLIES && Holds (run, &d->items[node->first_item + run->item])) run->replies[run->reply_count++] = node->first_item + run->item;
				++run->item;
			}
			if (run->reply_count)
			{
				run->state = DIALOGUE_REPLIES;
				return;
			}
			break;
		case ITEM_SET:
			++run->item;
			if (Holds (run, item)) Change (run, item);
			break;
		case ITEM_EVENT:
			++run->item;
			if (!Holds (run, item)) break;
			if (run->host.event) run->host.event (run->host.user, d->text + item->text);
			/* The game may have ended the talk, or begun another, on being told. */
			if (run->dialogue != d) return;
			break;
		case ITEM_GOTO:
			if (!Holds (run, item))
			{
				++run->item;
				break;
			}
			if (item->target < 0) return;
			run->node = item->target;
			run->item = 0;
			break;
		default:
			++run->item;
			break;
		}
	}
}

bool Dialogue_Begin (dialogue_run_t *run, const dialogue_t *dialogue, const char *node, const dialogue_host_t *host)
{
	if (!run) return false;
	const int at = dialogue && node ? FindNode (dialogue, node, strlen (node)) : -1;
	if (at < 0) return false;
	memset (run, 0, sizeof (*run));
	run->dialogue = dialogue;
	if (host) run->host = *host;
	run->node = at;
	run->line = -1;
	Run (run);
	if (run->state == DIALOGUE_OVER) run->dialogue = run->dialogue == dialogue ? NULL : run->dialogue;
	return true;
}

void Dialogue_End (dialogue_run_t *run)
{
	if (!run) return;
	run->dialogue = NULL;
	run->state = DIALOGUE_OVER;
	run->reply_count = 0;
	run->line = -1;
}

void Dialogue_Advance (dialogue_run_t *run)
{
	if (!run || !run->dialogue || run->state != DIALOGUE_LINE) return;
	const dialogue_t *was = run->dialogue;
	Run (run);
	if (run->dialogue == was && run->state == DIALOGUE_OVER) Dialogue_End (run);
}

bool Dialogue_Reply (dialogue_run_t *run, int reply)
{
	if (!run || !run->dialogue || run->state != DIALOGUE_REPLIES || reply < 0 || reply >= run->reply_count) return false;
	const dialogue_t *was = run->dialogue;
	const item_t	 *item = &was->items[run->replies[reply]];
	Change (run, item);
	if (item->target < 0)
	{
		Dialogue_End (run);
		return true;
	}
	run->node = item->target;
	run->item = 0;
	Run (run);
	if (run->dialogue == was && run->state == DIALOGUE_OVER) Dialogue_End (run);
	return true;
}

/* Words as they are shown: `{name}` is the number remembered under that name. */
static void Shown (const dialogue_run_t *run, const char *words, char out[DIALOGUE_TEXT])
{
	size_t used = 0;
	while (*words && used + 1 < DIALOGUE_TEXT)
	{
		const char *close = *words == '{' ? strchr (words, '}') : NULL;
		const size_t name = close ? NameAt (words + 1) : 0;
		if (close && name && words + 1 + name == close && name < 64)
		{
			char key[64];
			memcpy (key, words + 1, name);
			key[name] = 0;
			const float value = Remembered (run, key);
			const int	wrote = value == floorf (value) && fabsf (value) < 1e9f ? snprintf (out + used, DIALOGUE_TEXT - used, "%d", (int)value) : snprintf (out + used, DIALOGUE_TEXT - used, "%g", value);
			if (wrote > 0) used += (size_t)wrote < DIALOGUE_TEXT - used ? (size_t)wrote : DIALOGUE_TEXT - used - 1;
			words = close + 1;
			continue;
		}
		out[used++] = *words++;
	}
	out[used < DIALOGUE_TEXT ? used : DIALOGUE_TEXT - 1] = 0;
}

bool Dialogue_Line (const dialogue_run_t *run, const char **speaker, float colour[3], char text[DIALOGUE_TEXT], bool *glitch)
{
	if (!run || !run->dialogue || run->state == DIALOGUE_OVER || run->line < 0 || run->line >= run->dialogue->item_count) return false;
	const dialogue_t *d = run->dialogue;
	const item_t	 *item = &d->items[run->line];
	if (item->kind != ITEM_LINE || item->speaker < 0) return false;
	const speaker_t *who = &d->speakers[item->speaker];
	if (speaker) *speaker = d->text + who->shown;
	if (colour) memcpy (colour, who->colour, sizeof (who->colour));
	if (text) Shown (run, d->text + item->text, text);
	if (glitch) *glitch = item->glitch || who->glitch;
	return true;
}

const char *Dialogue_Marks (const dialogue_run_t *run)
{
	if (!run || !run->dialogue || run->state != DIALOGUE_LINE || run->line < 0 || run->line >= run->dialogue->item_count) return "";
	const item_t *item = &run->dialogue->items[run->line];
	return item->kind == ITEM_LINE && item->marks >= 0 ? run->dialogue->text + item->marks : "";
}

bool Dialogue_ReplyText (const dialogue_run_t *run, int reply, char text[DIALOGUE_TEXT], char turned[DIALOGUE_TEXT])
{
	if (!run || !run->dialogue || run->state != DIALOGUE_REPLIES || reply < 0 || reply >= run->reply_count) return false;
	const item_t *item = &run->dialogue->items[run->replies[reply]];
	if (text) Shown (run, run->dialogue->text + item->text, text);
	if (turned)
	{
		if (item->turned >= 0) Shown (run, run->dialogue->text + item->turned, turned);
		else
			turned[0] = 0;
	}
	return true;
}
