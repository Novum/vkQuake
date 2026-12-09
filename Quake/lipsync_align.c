/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync: giving words their phonemes, in the engine. See lipsync_align.h. */

#include "lipsync_align.h"
#include "lipsync_mouth.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXPH 32 /* phonemes in a word's pronunciation */

static int Fail (char *error, size_t size, const char *msg)
{
	if (error && size)
		snprintf (error, size, "%s", msg);
	return -1;
}

static void Copy (char *dst, const char *src)
{
	const size_t n = strnlen (src, LSE_TEXT - 1);
	memcpy (dst, src, n);
	dst[n] = 0;
}

static char Lower (char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int IsLetter (char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* ---- words ---- */

int LSA_Words (const char *text, char (*out)[LSE_TEXT], int max)
{
	int					 n = 0;
	const unsigned char *p = (const unsigned char *)(text ? text : "");
	while (*p && n < max)
	{
		char w[LSE_TEXT];
		int	 len = 0, letters = 0;
		for (;; ++p)
		{
			if (IsLetter ((char)*p))
				++letters;
			else if (*p == '\'')
				;
			else if (p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0x99) /* a curly apostrophe */
				p += 2;
			else
				break;
			if (len < LSE_TEXT - 1)
				w[len++] = *p == 0xE2 || *p == 0x99 ? '\'' : Lower ((char)*p);
		}
		w[len] = 0;
		if (letters)
			memcpy (out[n++], w, (size_t)len + 1);
		else if (!*p)
			break;
		if (*p && !IsLetter ((char)*p) && *p != '\'')
			++p;
	}
	return n;
}

/* ---- pronunciation ---- */

typedef struct
{
	const char *word, *phones;
} exception_t;

static const exception_t exceptions[] = {
	{"a", "AH"},
	{"the", "DH AH"},
	{"of", "AH V"},
	{"to", "T UW"},
	{"you", "Y UW"},
	{"your", "Y AO R"},
	{"was", "W AH Z"},
	{"one", "W AH N"},
	{"two", "T UW"},
	{"said", "S EH D"},
	{"have", "HH AE V"},
	{"are", "AA R"},
	{"were", "W ER"},
	{"there", "DH EH R"},
	{"their", "DH EH R"},
	{"they", "DH EY"},
	{"what", "W AH T"},
	{"who", "HH UW"},
	{"whose", "HH UW Z"},
	{"would", "W UH D"},
	{"could", "K UH D"},
	{"should", "SH UH D"},
	{"says", "S EH Z"},
	{"do", "D UW"},
	{"does", "D AH Z"},
	{"is", "IH Z"},
	{"his", "HH IH Z"},
	{"her", "HH ER"},
	{"he", "HH IY"},
	{"she", "SH IY"},
	{"we", "W IY"},
	{"me", "M IY"},
	{"my", "M AY"},
	{"by", "B AY"},
	{"i", "AY"},
	{"be", "B IY"},
	{"been", "B IH N"},
	{"some", "S AH M"},
	{"come", "K AH M"},
	{"love", "L AH V"},
	{"done", "D AH N"},
	{"gone", "G AO N"},
	{"none", "N AH N"},
	{"give", "G IH V"},
	{"live", "L IH V"},
	{"move", "M UW V"},
	{"word", "W ER D"},
	{"work", "W ER K"},
	{"world", "W ER L D"},
	{"very", "V EH R IY"},
	{"every", "EH V R IY"},
	{"any", "EH N IY"},
	{"many", "M EH N IY"},
	{"again", "AH G EH N"},
	{"because", "B IH K AO Z"},
	{"through", "TH R UW"},
	{"though", "DH OW"},
	{"thought", "TH AO T"},
	{"enough", "IH N AH F"},
	{"both", "B OW TH"},
	{"most", "M OW S T"},
	{"only", "OW N L IY"},
	{"over", "OW V ER"},
	{"other", "AH DH ER"},
	{"another", "AH N AH DH ER"},
	{"mother", "M AH DH ER"},
	{"brother", "B R AH DH ER"},
	{"father", "F AA DH ER"},
	{"people", "P IY P AH L"},
	{"right", "R AY T"},
	{"night", "N AY T"},
	{"light", "L AY T"},
	{"eye", "AY"},
	{"eyes", "AY Z"},
	{"know", "N OW"},
	{"knew", "N UW"},
	{"new", "N UW"},
	{"now", "N AW"},
	{"how", "HH AW"},
	{"out", "AW T"},
	{"our", "AW ER"},
	{"hour", "AW ER"},
	{"for", "F AO R"},
	{"or", "AO R"},
	{"from", "F R AH M"},
	{"with", "W IH DH"},
	{"this", "DH IH S"},
	{"that", "DH AE T"},
	{"these", "DH IY Z"},
	{"those", "DH OW Z"},
	{"then", "DH EH N"},
	{"than", "DH AE N"},
	{"them", "DH EH M"},
	{"when", "W EH N"},
	{"where", "W EH R"},
	{"which", "W IH CH"},
	{"while", "W AY L"},
	{"why", "W AY"},
	{"whom", "HH UW M"},
	{"hello", "HH AH L OW"},
	{"okay", "OW K EY"},
	{"yes", "Y EH S"},
	{"no", "N OW"},
	{"go", "G OW"},
	{"so", "S OW"},
	{"oh", "OW"},
	{"into", "IH N T UW"},
	{"until", "AH N T IH L"},
	{"about", "AH B AW T"},
	{"above", "AH B AH V"},
	{"around", "ER AW N D"},
	{"away", "AH W EY"},
	{"always", "AO L W EY Z"},
	{"before", "B IH F AO R"},
	{"after", "AE F T ER"},
	{"water", "W AO T ER"},
	{"great", "G R EY T"},
	{"break", "B R EY K"},
	{"head", "HH EH D"},
	{"dead", "D EH D"},
	{"read", "R IY D"},
	{"heart", "HH AA R T"},
	{"earth", "ER TH"},
	{"learn", "L ER N"},
	{"door", "D AO R"},
	{"floor", "F L AO R"},
	{"four", "F AO R"},
	{"young", "Y AH NG"},
	{"country", "K AH N T R IY"},
	{"couple", "K AH P AH L"},
	{"double", "D AH B AH L"},
	{"touch", "T AH CH"},
	{"blood", "B L AH D"},
	{"flood", "F L AH D"},
	{"build", "B IH L D"},
	{"guess", "G EH S"},
	{"friend", "F R EH N D"},
	{"busy", "B IH Z IY"},
	{"women", "W IH M AH N"},
	{"woman", "W UH M AH N"},
	{"police", "P AH L IY S"},
	{"quiver", "K W IH V ER"},
	{"quake", "K W EY K"},
	{"half", "HH AE F"},
	{"calm", "K AA M"},
	{"walk", "W AO K"},
	{"talk", "T AO K"},
	{"all", "AO L"},
	{"call", "K AO L"},
	{"wall", "W AO L"},
	{"fall", "F AO L"},
	{"small", "S M AO L"},
	{"tall", "T AO L"},
	{"ball", "B AO L"},
	{"want", "W AA N T"},
	{"watch", "W AA CH"},
	{"wash", "W AA SH"},
	{"war", "W AO R"},
	{"warm", "W AO R M"},
	{"warn", "W AO R N"},
	{"car", "K AA R"},
	{"star", "S T AA R"},
	{"far", "F AA R"},
	{"hard", "HH AA R D"},
	{"dark", "D AA R K"},
	{"part", "P AA R T"},
	{"start", "S T AA R T"},
	{"are", "AA R"},
	{"here", "HH IY R"},
	{"hear", "HH IY R"},
	{"near", "N IY R"},
	{"fear", "F IY R"},
	{"year", "Y IY R"},
	{"idea", "AY D IY AH"},
	{"video", "V IH D IY OW"},
	{"radio", "R EY D IY OW"},
	{"tomorrow", "T AH M AA R OW"},
	{"together", "T AH G EH DH ER"},
	{"something", "S AH M TH IH NG"},
	{"nothing", "N AH TH IH NG"},
	{"anything", "EH N IY TH IH NG"},
	{"everything", "EH V R IY TH IH NG"},
	{"anyone", "EH N IY W AH N"},
	{"someone", "S AH M W AH N"},
	{"everyone", "EH V R IY W AH N"},
	{"gordon", "G AO R D AH N"},
	{"freeman", "F R IY M AH N"},
	{"city", "S IH T IY"},
	{"cell", "S EH L"},
	{"face", "F EY S"},
	{"seven", "S EH V AH N"},
	{"ready", "R EH D IY"},
	{"really", "R IY L IY"},
	{"been", "B IH N"},
	{"build", "B IH L D"},
};

static int IsVowelLetter (char c)
{
	return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
}

static int Add (char (*out)[LSE_TEXT], int n, int max, const char *ph)
{
	if (n < max)
		Copy (out[n], ph);
	return n + 1;
}

/* Spelling to sound, rule by rule from the front. w is a lower case stem of letters; magic is set when the stem had
 * a silent e on it, which makes the vowel before the last consonant long: a-e, i-e, o-e, u-e. */
static int Spell (const char *w, int magic, char (*out)[LSE_TEXT], int max)
{
	const int len = (int)strlen (w);
	int		  n = 0;
#define EMIT(P)	   (n = Add (out, n, max, P))
#define AT(k)	   ((k) >= 0 && (k) < len ? w[k] : 0)
#define LIKE(k, s) (strncmp (w + (k), s, strlen (s)) == 0)
	for (int i = 0; i < len;)
	{
		const char c = w[i], nx = AT (i + 1), nx2 = AT (i + 2), pv = AT (i - 1);
		/* does a single consonant (then end of the stem) follow: the vowel is the one a silent e would lengthen */
		const int  long_vowel =
			magic && ((i + 2 == len && !IsVowelLetter (nx)) || (i + 3 == len && !IsVowelLetter (nx) && !IsVowelLetter (nx2) && (nx2 == 'r' || nx2 == 'l')));
		switch (c)
		{
		case 'a':
			if (nx == 'i' || nx == 'y')
			{
				EMIT ("EY");
				i += 2;
			}
			else if (nx == 'u' || (nx == 'w'))
			{
				EMIT ("AO");
				i += 2;
			}
			else if (nx == 'r')
			{
				EMIT ("AA");
				EMIT ("R");
				i += 2;
			}
			else if (long_vowel || (nx == 't' && nx2 == 'i' && AT (i + 3) == 'o'))
			{
				EMIT ("EY");
				++i;
			}
			else if (nx == 'l' && (nx2 == 'l' || nx2 == 0))
			{
				EMIT ("AO");
				EMIT ("L");
				i += nx2 == 'l' ? 3 : 2;
			}
			else
			{
				EMIT ("AE");
				++i;
			}
			break;
		case 'e':
			if (nx == 'e' || (nx == 'a' && nx2 != 'r'))
			{
				EMIT ("IY");
				i += 2;
			}
			else if (nx == 'a')
			{
				EMIT ("IH");
				EMIT ("R");
				i += 3;
			}
			else if (nx == 'i')
			{
				EMIT ("EY");
				i += 2;
			}
			else if (nx == 'w')
			{
				EMIT ("Y");
				EMIT ("UW");
				i += 2;
			}
			else if (nx == 'r' && !IsVowelLetter (nx2))
			{
				EMIT ("ER");
				i += 2;
			}
			else if (long_vowel)
			{
				EMIT ("IY");
				++i;
			}
			else if (i == len - 1 && len <= 2)
			{
				EMIT ("IY");
				++i;
			}
			else if (i > 1 && i + 2 == len && (nx == 'n' || nx == 'l'))
			{
				EMIT ("AH");
				++i;
			}
			else
			{
				EMIT ("EH");
				++i;
			}
			break;
		case 'i':
			if (LIKE (i, "igh"))
			{
				EMIT ("AY");
				i += 3;
			}
			else if (nx == 'e')
			{
				EMIT ("IY");
				i += 2;
			}
			else if (nx == 'r')
			{
				EMIT ("ER");
				i += 2;
			}
			else if (long_vowel || (nx == 'n' && nx2 == 'd' && i + 3 == len) || (nx == 'l' && nx2 == 'd' && i + 3 == len))
			{
				EMIT ("AY");
				++i;
			}
			else
			{
				EMIT ("IH");
				++i;
			}
			break;
		case 'o':
			if (nx == 'o')
			{
				EMIT (nx2 == 'k' || nx2 == 'd' ? "UH" : "UW");
				i += 2;
			}
			else if (nx == 'u' && LIKE (i, "ough"))
			{
				EMIT ("AO");
				i += 4;
			}
			else if (nx == 'u')
			{
				EMIT ("AW");
				i += 2;
			}
			else if (nx == 'w')
			{
				EMIT (i + 2 == len ? "OW" : "AW");
				i += 2;
			}
			else if (nx == 'a')
			{
				EMIT ("OW");
				i += 2;
			}
			else if (nx == 'i' || nx == 'y')
			{
				EMIT ("OY");
				i += 2;
			}
			else if (nx == 'r')
			{
				EMIT ("AO");
				EMIT ("R");
				i += 2;
			}
			else if (long_vowel || (i + 1 == len && i > 0))
			{
				EMIT ("OW");
				++i;
			}
			else
			{
				EMIT ("AA");
				++i;
			}
			break;
		case 'u':
			if (nx == 'r')
			{
				EMIT ("ER");
				i += 2;
			}
			else if (long_vowel)
			{
				if (pv != 'r' && pv != 'l' && pv != 'j')
					EMIT ("Y");
				EMIT ("UW");
				++i;
			}
			else if (pv == 'q')
			{
				EMIT ("W");
				++i;
			}
			else
			{
				EMIT ("AH");
				++i;
			}
			break;
		case 'y':
			if (i == 0)
			{
				EMIT ("Y");
			}
			else if (i == len - 1 && len <= 3)
			{
				EMIT ("AY");
			}
			else if (i == len - 1)
			{
				EMIT ("IY");
			}
			else
			{
				EMIT ("IH");
			}
			++i;
			break;
		case 'c':
			if (!nx && magic)
			{
				EMIT ("S");
				++i;
			}
			else if (nx == 'h')
			{
				EMIT ("CH");
				i += 2;
			}
			else if (nx == 'k')
			{
				EMIT ("K");
				i += 2;
			}
			else if (nx == 'i' && nx2 == 'a')
			{
				EMIT ("SH");
				++i;
			}
			else if (nx == 'e' || nx == 'i' || nx == 'y')
			{
				EMIT ("S");
				++i;
			}
			else
			{
				EMIT ("K");
				i += nx == 'c' ? 2 : 1;
			}
			break;
		case 'g':
			if (!nx && magic && i > 0)
			{
				EMIT ("JH");
				++i;
			}
			else if (nx == 'h')
			{
				if (i + 2 < len)
				{
					EMIT ("G");
				}
				i += 2;
			}
			else if (nx == 'n' && i + 2 == len)
			{
				i += 1;
			}
			else if ((nx == 'e' || nx == 'i' || nx == 'y') && i > 0)
			{
				EMIT ("JH");
				++i;
			}
			else if (nx == 'e' && i == 0)
			{
				EMIT ("JH");
				++i;
			}
			else
			{
				EMIT ("G");
				i += nx == 'g' ? 2 : 1;
			}
			break;
		case 's':
			if (nx == 'h')
			{
				EMIT ("SH");
				i += 2;
			}
			else if (nx == 'i' && nx2 == 'o' && AT (i + 3) == 'n')
			{
				EMIT (IsVowelLetter (pv) ? "ZH" : "SH");
				EMIT ("AH");
				EMIT ("N");
				i += 4;
			}
			else if (nx == 's')
			{
				EMIT ("S");
				i += 2;
			}
			else if (IsVowelLetter (pv) && IsVowelLetter (nx) && i > 0)
			{
				EMIT ("Z");
				++i;
			}
			else
			{
				EMIT ("S");
				++i;
			}
			break;
		case 't':
			if (nx == 'h')
			{
				EMIT ("TH");
				i += 2;
			}
			else if (nx == 'i' && nx2 == 'o' && AT (i + 3) == 'n')
			{
				EMIT ("SH");
				EMIT ("AH");
				EMIT ("N");
				i += 4;
			}
			else if (nx == 'c' && nx2 == 'h')
			{
				EMIT ("CH");
				i += 3;
			}
			else
			{
				EMIT ("T");
				i += nx == 't' ? 2 : 1;
			}
			break;
		case 'p':
			if (nx == 'h')
			{
				EMIT ("F");
				i += 2;
			}
			else
			{
				EMIT ("P");
				i += nx == 'p' ? 2 : 1;
			}
			break;
		case 'w':
			if (nx == 'h')
			{
				EMIT ("W");
				i += 2;
			}
			else if (nx == 'r' && i == 0)
			{
				++i;
			}
			else
			{
				EMIT ("W");
				++i;
			}
			break;
		case 'k':
			if (nx == 'n' && i == 0)
			{
				++i;
			}
			else
			{
				EMIT ("K");
				++i;
			}
			break;
		case 'q':
			EMIT ("K");
			if (nx == 'u')
			{
				EMIT ("W");
				++i;
			}
			++i;
			break;
		case 'x':
			if (i == 0)
				EMIT ("Z");
			else
			{
				EMIT ("K");
				EMIT ("S");
			}
			++i;
			break;
		case 'n':
			if (nx == 'g')
			{
				EMIT ("NG");
				i += 2;
			}
			else if (nx == 'k')
			{
				EMIT ("NG");
				++i;
			}
			else
			{
				EMIT ("N");
				i += nx == 'n' ? 2 : 1;
			}
			break;
		case 'j':
			EMIT ("JH");
			++i;
			break;
		case 'h':
			EMIT ("HH");
			++i;
			break;
		case 'z':
			EMIT ("Z");
			i += nx == 'z' ? 2 : 1;
			break;
		case 'b':
			if (nx == 't' && i > 0 && i + 2 == len)
			{
				++i;
				break;
			}
			if (pv == 'm' && i + 1 == len)
			{
				++i;
				break;
			}
			EMIT ("B");
			i += nx == 'b' ? 2 : 1;
			break;
		case 'd':
			EMIT ("D");
			i += nx == 'd' ? 2 : 1;
			break;
		case 'f':
			EMIT ("F");
			i += nx == 'f' ? 2 : 1;
			break;
		case 'l':
			EMIT ("L");
			i += nx == 'l' ? 2 : 1;
			break;
		case 'm':
			EMIT ("M");
			i += nx == 'm' ? 2 : 1;
			break;
		case 'r':
			EMIT ("R");
			i += nx == 'r' ? 2 : 1;
			break;
		case 'v':
			EMIT ("V");
			++i;
			break;
		case '\'':
			++i;
			break;
		default:
			++i;
			break;
		}
	}
#undef EMIT
#undef AT
#undef LIKE
	return n;
}

static int EndsWith (const char *w, const char *suffix)
{
	const size_t a = strlen (w), b = strlen (suffix);
	return a >= b && !strcmp (w + a - b, suffix);
}

static int Voiceless (const char *ph)
{
	static const char *const v[] = {"P", "T", "K", "F", "S", "SH", "CH", "TH", "HH"};
	for (size_t i = 0; i < sizeof (v) / sizeof (v[0]); ++i)
		if (!strcmp (ph, v[i]))
			return 1;
	return 0;
}

static int Sibilant (const char *ph)
{
	return !strcmp (ph, "S") || !strcmp (ph, "Z") || !strcmp (ph, "SH") || !strcmp (ph, "ZH") || !strcmp (ph, "CH") || !strcmp (ph, "JH");
}

static int Rules (const char *word, char (*out)[LSE_TEXT], int max)
{
	char stem[LSE_TEXT];
	int	 len = 0;
	for (const char *p = word; *p && len < LSE_TEXT - 1; ++p)
		if (IsLetter (*p))
			stem[len++] = Lower (*p);
	stem[len] = 0;
	if (!len)
		return 0;

	/* endings that are said the same in any word: the stem is looked up again, then the ending put on */
	enum
	{
		NONE,
		ING,
		ED,
		S,
		LY
	} ending = NONE;
	if (len > 4 && EndsWith (stem, "ing"))
		ending = ING, stem[len -= 3] = 0;
	else if (len > 3 && EndsWith (stem, "ed"))
		ending = ED, stem[len -= 2] = 0;
	else if (len > 3 && EndsWith (stem, "ly") && !EndsWith (stem, "ally"))
		ending = LY, stem[len -= 2] = 0;
	else if (len > 2 && stem[len - 1] == 's' && stem[len - 2] != 's' && stem[len - 2] != 'u' && stem[len - 2] != 'i')
		ending = S, stem[len -= 1] = 0;
	if (ending == ING || ending == ED)
		/* a doubled consonant before the ending (running, stopped) is one sound */
		if (len > 2 && stem[len - 1] == stem[len - 2] && !IsVowelLetter (stem[len - 1]) && stem[len - 1] != 'l' && stem[len - 1] != 's')
			stem[--len] = 0;
	/* a silent e on the stem makes the vowel before its consonant long (made, time); boxes, wishes say theirs as IH */
	int silent_e = 0;
	if (len > 2 && stem[len - 1] == 'e' && !IsVowelLetter (stem[len - 2]))
	{
		const char b = stem[len - 2];
		stem[--len] = 0;
		silent_e = !(ending == S && (b == 'x' || b == 'z' || b == 's' || b == 'h'));
	}
	else if (len > 2 && stem[len - 1] == 'e' && IsVowelLetter (stem[len - 2]) && stem[len - 2] != 'e')
		stem[--len] = 0; /* "blue", "tie" lose the e after their vowel */

	char ph[MAXPH][LSE_TEXT];
	int	 n = Spell (stem, silent_e, ph, MAXPH);
	if (n > MAXPH)
		n = MAXPH;
	if (ending == ING)
		n = Add (ph, n, MAXPH, "IH"), n = Add (ph, n, MAXPH, "NG");
	else if (ending == ED)
	{
		const char *l = n ? ph[n - 1] : "";
		if (!strcmp (l, "T") || !strcmp (l, "D"))
			n = Add (ph, n, MAXPH, "IH"), n = Add (ph, n, MAXPH, "D");
		else
			n = Add (ph, n, MAXPH, Voiceless (l) ? "T" : "D");
	}
	else if (ending == S)
	{
		const char *l = n ? ph[n - 1] : "";
		if (Sibilant (l))
			n = Add (ph, n, MAXPH, "IH"), n = Add (ph, n, MAXPH, "Z");
		else
			n = Add (ph, n, MAXPH, Voiceless (l) ? "S" : "Z");
	}
	else if (ending == LY)
		n = Add (ph, n, MAXPH, "L"), n = Add (ph, n, MAXPH, "IY");
	if (n > MAXPH)
		n = MAXPH;
	if (!n)
		n = Add (ph, n, MAXPH, "AH");
	int k = 0;
	for (int i = 0; i < n && k < max; ++i)
		if (LSM_KnownPhone (ph[i]))
			memcpy (out[k++], ph[i], LSE_TEXT);
	return k;
}

int LSA_Pronounce (const char *word, char (*phones)[LSE_TEXT], int max)
{
	char w[LSE_TEXT];
	int	 len = 0;
	for (const char *p = word ? word : ""; *p && len < LSE_TEXT - 1; ++p)
		if (IsLetter (*p) || *p == '\'')
			w[len++] = Lower (*p);
	w[len] = 0;
	/* don't, it's, we're: the apostrophe and what is after it */
	int n = 0;
	if (len > 3 && EndsWith (w, "n't"))
	{
		char stem[LSE_TEXT];
		memcpy (stem, w, (size_t)len - 3);
		stem[len - 3] = 0;
		if (!strcmp (stem, "do") && max >= 2)
		{
			Copy (phones[0], "D");
			Copy (phones[1], "OW");
			n = 2;
		}
		else
			n = LSA_Pronounce (stem, phones, max);
		n = n < max ? n : max;
		if (n < max)
			snprintf (phones[n++], LSE_TEXT, "N");
		if (n < max)
			snprintf (phones[n++], LSE_TEXT, "T");
		return n;
	}
	const char *tails[] = {"'s", "'re", "'ll", "'ve", "'d", "'m"};
	const char *said[] = {"Z", "ER", "AH L", "V", "D", "M"};
	for (int t = 0; t < 6; ++t)
		if (len > (int)strlen (tails[t]) + 1 && EndsWith (w, tails[t]))
		{
			char	  stem[LSE_TEXT];
			const int sl = len - (int)strlen (tails[t]);
			memcpy (stem, w, (size_t)sl);
			stem[sl] = 0;
			n = LSA_Pronounce (stem, phones, max);
			const char *add = said[t];
			char		tmp[8];
			snprintf (tmp, sizeof (tmp), "%s", add);
			for (char *tok = strtok (tmp, " "); tok && n < max; tok = strtok (NULL, " "))
				Copy (phones[n++], tok);
			if (t == 0 && n >= 2 && Voiceless (phones[n - 2]) && !strcmp (phones[n - 1], "Z"))
				snprintf (phones[n - 1], LSE_TEXT, "S");
			return n;
		}
	/* strip the apostrophes that are left (the quote marks of a quoted word) */
	char bare[LSE_TEXT];
	int	 b = 0;
	for (int i = 0; i < len; ++i)
		if (w[i] != '\'')
			bare[b++] = w[i];
	bare[b] = 0;
	for (size_t i = 0; i < sizeof (exceptions) / sizeof (exceptions[0]); ++i)
		if (!strcmp (exceptions[i].word, bare))
		{
			char tmp[48];
			snprintf (tmp, sizeof (tmp), "%s", exceptions[i].phones);
			for (char *tok = strtok (tmp, " "); tok && n < max; tok = strtok (NULL, " "))
				Copy (phones[n++], tok);
			return n;
		}
	n = Rules (bare, phones, max);
	if (n <= 0 && max > 0)
	{
		snprintf (phones[0], LSE_TEXT, "AH");
		n = 1;
	}
	return n;
}

float LSA_PhoneLength (const char *p)
{
	static const struct
	{
		const char *p;
		float		len;
	} lens[] = {{"AY", 0.15f}, {"AW", 0.15f}, {"OY", 0.15f}, {"EY", 0.13f}, {"OW", 0.13f}, {"AH", 0.07f}, {"IH", 0.08f},
				{"P", 0.08f},  {"B", 0.07f},  {"M", 0.07f},	 {"F", 0.09f},	{"V", 0.06f},  {"S", 0.10f},  {"SH", 0.10f},
				{"Z", 0.07f},  {"CH", 0.10f}, {"JH", 0.09f}, {"HH", 0.05f}, {"DH", 0.04f}, {"TH", 0.08f}};
	static const char *const vowels[] = {"AA", "AE", "AO", "EH", "ER", "IY", "UH", "UW"};
	for (size_t i = 0; i < sizeof (lens) / sizeof (lens[0]); ++i)
		if (!strcmp (p, lens[i].p))
			return lens[i].len;
	for (size_t i = 0; i < sizeof (vowels) / sizeof (vowels[0]); ++i)
		if (!strcmp (p, vowels[i]))
			return 0.11f;
	return 0.06f;
}

/* ---- the transcript of a document ---- */

void LSA_Transcript (const lipsync_doc_t *doc, char *out, size_t size)
{
	size_t n = 0;
	if (!size)
		return;
	out[0] = 0;
	for (int i = 0; i < doc->numspans[LSE_WORDS]; ++i)
		n += (size_t)snprintf (out + n, n < size ? size - n : 0, "%s%s", i ? " " : "", doc->spans[LSE_WORDS][i].text);
	if (n >= size)
		out[size - 1] = 0;
	if (out[0])
		return;
	const char *t = LSE_Info (doc, "transcript");
	if (!t || !t[0])
		t = doc->capt_text;
	snprintf (out, size, "%s", t ? t : "");
}

/* ---- phonemes in a time range ---- */

typedef struct
{
	char  text[LSE_TEXT];
	float start, end;
} piece_t;

/* Phonemes with a middle inside [a, b] go; the pieces (in order, inside [a, b]) come in at their place in the track, cut
 * to the room the phonemes on either side leave (a piece with none left is dropped). */
static int ReplacePhones (lipsync_doc_t *doc, float a, float b, const piece_t *pieces, int n)
{
	lse_span_t *old = doc->spans[LSE_PHONES];
	const int	numold = doc->numspans[LSE_PHONES];
	lse_span_t *out = (lse_span_t *)calloc ((size_t)(numold + n + 1), sizeof (lse_span_t));
	if (!out)
		return 0;
	float lo = 0.0f, hi = LSE_Duration (doc);
	int	  k = 0, at = -1;
	for (int i = 0; i < numold; ++i)
	{
		const float mid = 0.5f * (old[i].start + old[i].end);
		if (mid >= a && mid <= b)
			continue;
		if (mid < a)
			lo = old[i].end > lo ? old[i].end : lo;
		else if (at < 0)
			at = k, hi = old[i].start < hi ? old[i].start : hi;
		out[k++] = old[i];
	}
	if (at < 0)
		at = k;
	/* the new ones go in at `at` */
	int			put = 0;
	lse_span_t *res = (lse_span_t *)calloc ((size_t)(k + n + 1), sizeof (lse_span_t));
	if (!res)
	{
		free (out);
		return 0;
	}
	memcpy (res, out, sizeof (lse_span_t) * (size_t)at);
	put = at;
	for (int j = 0; j < n; ++j)
	{
		float s = pieces[j].start > lo ? pieces[j].start : lo, e = pieces[j].end < hi ? pieces[j].end : hi;
		if (e - s < LSE_MIN_SPAN * 0.99f)
			continue;
		Copy (res[put].text, pieces[j].text);
		res[put].start = s;
		res[put].end = e;
		lo = e;
		++put;
	}
	memcpy (res + put, out + at, sizeof (lse_span_t) * (size_t)(k - at));
	free (out);
	free (old);
	doc->spans[LSE_PHONES] = res;
	doc->numspans[LSE_PHONES] = put + (k - at);
	return 1;
}

/* A word's pronunciation spread over [a, b] as pieces, as many as the time has room for (LSE_MIN_SPAN each). */
static int Spread (const char *word, float a, float b, piece_t *out, int max)
{
	char	  ph[MAXPH][LSE_TEXT];
	int		  n = LSA_Pronounce (word, ph, MAXPH);
	const int room = (int)floorf ((b - a) / (LSE_MIN_SPAN * 1.02f));
	if (room < 1)
		return 0;
	if (n > room)
	{
		/* too little time for them all: an even choice of them, the first and the last among them */
		char kept[MAXPH][LSE_TEXT];
		for (int i = 0; i < room; ++i)
			memcpy (kept[i], ph[room == 1 ? 0 : i * (n - 1) / (room - 1)], LSE_TEXT);
		memcpy (ph, kept, sizeof (kept[0]) * (size_t)room);
		n = room;
	}
	if (n > max)
		n = max;
	float total = 0.0f;
	for (int i = 0; i < n; ++i)
		total += LSA_PhoneLength (ph[i]);
	float t = a;
	for (int i = 0; i < n; ++i)
	{
		const float e = i == n - 1 ? b : t + (b - a) * LSA_PhoneLength (ph[i]) / total;
		Copy (out[i].text, ph[i]);
		out[i].start = t;
		out[i].end = e;
		t = e;
	}
	return n;
}

void LSA_GuessWord (lipsync_doc_t *doc, int word, int clear)
{
	if (word < 0 || word >= doc->numspans[LSE_WORDS])
		return;
	lse_span_t *w = &doc->spans[LSE_WORDS][word];
	piece_t		pieces[MAXPH];
	const int	n = Spread (w->text, w->start, w->end, pieces, MAXPH);
	ReplacePhones (doc, w->start, w->end, pieces, n);
	if (clear)
		w->unaligned = 0;
}

/* ---- stale words and windows ---- */

static int Stale (const lipsync_doc_t *doc, int w)
{
	int first, count;
	if (doc->spans[LSE_WORDS][w].unaligned)
		return 1;
	LSE_PhonesOfWord (doc, w, &first, &count);
	return count == 0;
}

int LSA_Windows (lipsync_doc_t *doc, lsa_window_t *out, int max)
{
	lse_span_t *w = doc->spans[LSE_WORDS];
	const int	nw = doc->numspans[LSE_WORDS];
	const float dur = LSE_Duration (doc);
	int			n = 0, changed = 1;
	/* a word with no phonemes of its own is stale for good: flag it, so that a run that widens remembers it */
	for (int i = 0; i < nw; ++i)
		if (Stale (doc, i))
			w[i].unaligned = 1;
	/* widen the runs that have too little room, until none has */
	while (changed)
	{
		changed = 0;
		for (int i = 0; i < nw;)
		{
			if (!w[i].unaligned)
			{
				++i;
				continue;
			}
			int first = i, last = i;
			while (last + 1 < nw && w[last + 1].unaligned)
				++last;
			const float a = first > 0 ? w[first - 1].end : 0.0f, b = last + 1 < nw ? w[last + 1].start : dur;
			if (b - a < LSA_ROOM_PER_WORD * (float)(last - first + 1) && (first > 0 || last + 1 < nw))
			{
				const int	left = first > 0, right = last + 1 < nw;
				const float gl = left ? w[first - 1].end - w[first - 1].start : 1e9f, gr = right ? w[last + 1].end - w[last + 1].start : 1e9f;
				w[left && (!right || gl <= gr) ? first - 1 : last + 1].unaligned = 1;
				changed = 1;
			}
			i = last + 1;
		}
	}
	for (int i = 0; i < nw && n < max;)
	{
		if (!w[i].unaligned)
		{
			++i;
			continue;
		}
		int last = i;
		while (last + 1 < nw && w[last + 1].unaligned)
			++last;
		out[n].first = i;
		out[n].count = last - i + 1;
		out[n].start = i > 0 ? w[i - 1].end : 0.0f;
		out[n].end = last + 1 < nw ? w[last + 1].start : dur;
		++n;
		i = last + 1;
	}
	return n;
}

void LSA_WindowText (const lipsync_doc_t *doc, const lsa_window_t *w, char *out, size_t size)
{
	size_t n = 0;
	if (!size)
		return;
	out[0] = 0;
	for (int i = 0; i < w->count; ++i)
		n += (size_t)snprintf (out + n, n < size ? size - n : 0, "%s%s", i ? " " : "", doc->spans[LSE_WORDS][w->first + i].text);
	if (n >= size)
		out[size - 1] = 0;
}

int LSA_Guess (lipsync_doc_t *doc, int clear)
{
	lsa_window_t win[LSA_WORDS_MOST];
	const int	 n = LSA_Windows (doc, win, LSA_WORDS_MOST);
	int			 done = 0;
	for (int k = 0; k < n; ++k)
		for (int i = 0; i < win[k].count; ++i, ++done)
			LSA_GuessWord (doc, win[k].first + i, clear);
	return done;
}

/* ---- the window's answer ---- */

/* Times for a run of words that have none, from a to b, by how long they take to say. */
static void Share (lse_span_t *w, int first, int last, float a, float b)
{
	float lens[LSA_WORDS_MOST], total = 0.0f;
	for (int i = first; i <= last; ++i)
	{
		char	  ph[MAXPH][LSE_TEXT];
		const int np = LSA_Pronounce (w[i].text, ph, MAXPH);
		lens[i - first] = 0.0f;
		for (int p = 0; p < np; ++p)
			lens[i - first] += LSA_PhoneLength (ph[p]);
		total += lens[i - first];
	}
	float t = a;
	for (int i = first; i <= last; ++i)
	{
		w[i].start = t;
		w[i].end = i == last ? b : t + (b - a) * lens[i - first] / total;
		t = w[i].end;
	}
}

static int SameWord (const char *a, const char *b)
{
	for (; *a && *b; ++a, ++b)
		if (Lower (*a) != Lower (*b))
			return 0;
	return !*a && !*b;
}

int LSA_Merge (lipsync_doc_t *doc, const lsa_window_t *windows, int numwindows, const lipsync_doc_t *aligned, char *error, size_t error_size)
{
	lipsync_doc_t *work = LSE_Clone (doc);
	int			   guessed = 0;
	if (!work)
		return Fail (error, error_size, "out of memory");
	for (int k = 0; k < numwindows; ++k)
	{
		const lsa_window_t *win = &windows[k];
		const float			ws = win->start, we = win->end;
		if (win->count <= 0 || win->first < 0 || win->first + win->count > work->numspans[LSE_WORDS] || win->count > LSA_WORDS_MOST)
		{
			LSE_Free (work);
			return Fail (error, error_size, "a window is outside the words");
		}
		lse_span_t		 *w = work->spans[LSE_WORDS] + win->first;
		/* the aligner's words inside the window, matched to ours in order by their letters */
		int				  ia = 0;
		char			  matched[LSA_WORDS_MOST];
		const lse_span_t *aw = aligned->spans[LSE_WORDS];
		const int		  na = aligned->numspans[LSE_WORDS];
		float			  prev_end = ws;
		for (int i = 0; i < win->count; ++i)
		{
			matched[i] = 0;
			for (int j = ia; j < na; ++j)
			{
				const float mid = 0.5f * (aw[j].start + aw[j].end);
				if (mid < ws || mid > we)
					continue;
				if (!SameWord (aw[j].text, w[i].text))
					continue;
				float s = aw[j].start > prev_end ? aw[j].start : prev_end, e = aw[j].end < we ? aw[j].end : we;
				if (e - s < LSE_MIN_SPAN * 1.02f)
					continue;
				w[i].start = s;
				w[i].end = e;
				prev_end = e;
				matched[i] = 1;
				ia = j + 1;
				break;
			}
		}
		/* the words it did not give share what is left between the ones it did */
		for (int i = 0; i < win->count;)
		{
			if (matched[i])
			{
				++i;
				continue;
			}
			int e = i;
			while (e + 1 < win->count && !matched[e + 1])
				++e;
			const float a = i > 0 ? w[i - 1].end : ws, b = e + 1 < win->count ? w[e + 1].start : we;
			if (b - a < LSE_MIN_SPAN * 1.05f * (float)(e - i + 1))
			{
				LSE_Free (work);
				return Fail (error, error_size, "the aligner left no room for some of the words");
			}
			Share (w, i, e, a, b);
			i = e + 1;
		}
		/* their phonemes: the aligner's inside each matched word, a guess for the rest */
		piece_t *pieces = (piece_t *)malloc (sizeof (piece_t) * (size_t)(win->count * MAXPH + 1));
		int		 np = 0;
		if (!pieces)
		{
			LSE_Free (work);
			return Fail (error, error_size, "out of memory");
		}
		for (int i = 0; i < win->count; ++i)
		{
			const int start_np = np;
			if (matched[i])
				for (int j = 0; j < aligned->numspans[LSE_PHONES] && np < win->count * MAXPH; ++j)
				{
					const lse_span_t *p = &aligned->spans[LSE_PHONES][j];
					const float		  mid = 0.5f * (p->start + p->end);
					if (mid < w[i].start || mid > w[i].end || !LSM_KnownPhone (p->text))
						continue;
					Copy (pieces[np].text, p->text);
					pieces[np].start = p->start > w[i].start ? p->start : w[i].start;
					pieces[np].end = p->end < w[i].end ? p->end : w[i].end;
					if (np > start_np && pieces[np].start < pieces[np - 1].end)
						pieces[np].start = pieces[np - 1].end;
					if (pieces[np].end - pieces[np].start >= LSE_MIN_SPAN * 0.99f)
						++np;
				}
			if (np == start_np)
			{
				np += Spread (w[i].text, w[i].start, w[i].end, pieces + np, MAXPH);
				++guessed;
			}
			w[i].unaligned = 0;
		}
		ReplacePhones (work, ws, we, pieces, np);
		free (pieces);
	}
	/* all well: it becomes the document (the flags of other words stay as they were) */
	for (int t = 0; t < LSE_TRACKS; ++t)
	{
		free (doc->spans[t]);
		doc->spans[t] = work->spans[t];
		doc->numspans[t] = work->numspans[t];
		work->spans[t] = (lse_span_t *)calloc (1, sizeof (lse_span_t));
		work->numspans[t] = 0;
	}
	LSE_Free (work);
	return guessed;
}

/* ---- the transcript set on a document ---- */

int LSA_SetTranscript (lipsync_doc_t *doc, const char *text, float speech_a, float speech_b, char *error, size_t error_size)
{
	static char newwords[LSA_WORDS_MOST][LSE_TEXT];
	const int	nn = LSA_Words (text, newwords, LSA_WORDS_MOST);
	const int	no = doc->numspans[LSE_WORDS];
	if (!nn)
		return Fail (error, error_size, "the transcript has no words");

	/* the longest run of words the same, in order: which old word each new one is (-1: a new one) */
	int		   *src = (int *)malloc (sizeof (int) * (size_t)nn), *table = (int *)calloc ((size_t)(no + 1) * (size_t)(nn + 1), sizeof (int));
	char	   *kept = (char *)calloc ((size_t)no + 1, 1);
	lse_span_t *nw = (lse_span_t *)calloc ((size_t)nn, sizeof (lse_span_t));
	if (!src || !table || !kept || !nw)
	{
		free (src);
		free (table);
		free (kept);
		free (nw);
		return Fail (error, error_size, "out of memory");
	}
#define L(i, j) table[(size_t)(i) * (size_t)(nn + 1) + (size_t)(j)]
	for (int i = no - 1; i >= 0; --i)
		for (int j = nn - 1; j >= 0; --j)
			L (i, j) =
				SameWord (doc->spans[LSE_WORDS][i].text, newwords[j]) ? L (i + 1, j + 1) + 1 : (L (i + 1, j) > L (i, j + 1) ? L (i + 1, j) : L (i, j + 1));
	for (int j = 0; j < nn; ++j)
		src[j] = -1;
	for (int i = 0, j = 0; i < no && j < nn;)
	{
		if (SameWord (doc->spans[LSE_WORDS][i].text, newwords[j]) && L (i, j) == L (i + 1, j + 1) + 1)
			kept[i] = 1, src[j++] = i++;
		else if (L (i + 1, j) >= L (i, j + 1))
			++i;
		else
			++j;
	}
#undef L
	free (table);

	const float dur = LSE_Duration (doc);
	float		lead = speech_a >= 0.0f ? speech_a : 0.0f, trail = speech_b > 0.0f ? speech_b : dur;
	if (trail - lead < 0.1f)
		lead = 0.0f, trail = dur;
	for (int j = 0; j < nn; ++j)
	{
		Copy (nw[j].text, src[j] >= 0 ? doc->spans[LSE_WORDS][src[j]].text : newwords[j]);
		if (src[j] >= 0)
			nw[j] = doc->spans[LSE_WORDS][src[j]];
		else
			nw[j].unaligned = 1;
	}

	/* a run of new words has the gap between the kept words about it; a gap without the room takes a neighbour in */
	for (int again = 1; again;)
	{
		again = 0;
		for (int j = 0; j < nn && !again;)
		{
			if (src[j] >= 0)
			{
				++j;
				continue;
			}
			int e = j;
			while (e + 1 < nn && src[e + 1] < 0)
				++e;
			const float a = j > 0 ? nw[j - 1].end : lead, b = e + 1 < nn ? nw[e + 1].start : trail;
			if (b - a < LSA_ROOM_PER_WORD * (float)(e - j + 1) && (j > 0 || e + 1 < nn))
			{
				const int	left = j > 0, right = e + 1 < nn;
				const float gl = left ? nw[j - 1].end - nw[j - 1].start : 1e9f, gr = right ? nw[e + 1].end - nw[e + 1].start : 1e9f;
				const int	take = left && (!right || gl <= gr) ? j - 1 : e + 1;
				kept[src[take]] = 0;
				src[take] = -1;
				nw[take].unaligned = 1;
				again = 1;
			}
			j = e + 1;
		}
	}
	for (int j = 0; j < nn;)
	{
		if (src[j] >= 0)
		{
			++j;
			continue;
		}
		int e = j;
		while (e + 1 < nn && src[e + 1] < 0)
			++e;
		const float a = j > 0 ? nw[j - 1].end : lead, b = e + 1 < nn ? nw[e + 1].start : trail;
		if (b - a < LSE_MIN_SPAN * 1.05f * (float)(e - j + 1))
		{
			free (src);
			free (kept);
			free (nw);
			return Fail (error, error_size, "there is no room in the line for these words");
		}
		Share (nw, j, e, a, b);
		j = e + 1;
	}
	free (src);

	/* the phonemes of the words that went (and of the ones that must be done again) go with them */
	for (int i = 0; i < no; ++i)
		if (!kept[i])
			ReplacePhones (doc, doc->spans[LSE_WORDS][i].start, doc->spans[LSE_WORDS][i].end, NULL, 0);
	free (kept);
	free (doc->spans[LSE_WORDS]);
	doc->spans[LSE_WORDS] = nw;
	doc->numspans[LSE_WORDS] = nn;
	int flagged = 0;
	for (int j = 0; j < nn; ++j)
		flagged += nw[j].unaligned;
	return flagged;
}
