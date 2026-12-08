/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync: the mouth made again from phonemes. A port of Tools/lipsync/quiver_lipsync/visemes.py and the
 * loudness and pitch of audio.py; keep them in step. See lipsync_mouth.h and docs/faceposer.md. */
#include "lipsync_mouth.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int Fail (char *error, size_t error_size, const char *fmt, ...)
{
	if (error && error_size)
	{
		va_list args;
		va_start (args, fmt);
		vsnprintf (error, error_size, fmt, args);
		va_end (args);
	}
	return 0;
}

/* ---- the tables (visemes.py) ---- */

static const char *const mouth_names[] = {
	"jawOpen",		   "jawForward",	   "jawLeft",			"jawRight",		   "mouthClose",		  "mouthFunnel",	   "mouthPucker",
	"mouthLeft",	   "mouthRight",	   "mouthRollLower",	"mouthRollUpper",  "mouthShrugLower",	  "mouthShrugUpper",   "mouthSmileLeft",
	"mouthFrownLeft",  "mouthDimpleLeft",  "mouthStretchLeft",	"mouthPressLeft",  "mouthLowerDownLeft",  "mouthUpperUpLeft",  "mouthSmileRight",
	"mouthFrownRight", "mouthDimpleRight", "mouthStretchRight", "mouthPressRight", "mouthLowerDownRight", "mouthUpperUpRight",
};
#define NUM_MOUTH ((int)(sizeof (mouth_names) / sizeof (mouth_names[0])))
enum
{
	M_JAW_OPEN = 0,
	M_CLOSE = 4,
	M_FUNNEL = 5,
	M_PUCKER = 6,
	M_PRESS_L = 17,
	M_LOWER_L = 18,
	M_UPPER_L = 19,
	M_STRETCH_L = 16,
	M_PRESS_R = 24,
	M_LOWER_R = 25,
	M_UPPER_R = 26,
	M_STRETCH_R = 23,
};

typedef struct
{
	const char *facs;
	float		weight;
} term_t;

typedef struct
{
	const char *name;
	term_t		terms[10];
} viseme_t;

/* The add-on's viseme table (addon/quiver_autorig/face.py VISEMES), as visemes.VISEMES. */
static const viseme_t visemes[] = {
	{"V_rest", {{NULL, 0}}},
	{"V_AI",
	 {{"jawOpen", 0.55f},
	  {"mouthStretchLeft", 0.2f},
	  {"mouthStretchRight", 0.2f},
	  {"mouthUpperUpLeft", 0.15f},
	  {"mouthUpperUpRight", 0.15f},
	  {"mouthLowerDownLeft", 0.2f},
	  {"mouthLowerDownRight", 0.2f},
	  {NULL, 0}}},
	{"V_E",
	 {{"jawOpen", 0.25f},
	  {"mouthStretchLeft", 0.45f},
	  {"mouthStretchRight", 0.45f},
	  {"mouthSmileLeft", 0.25f},
	  {"mouthSmileRight", 0.25f},
	  {"mouthUpperUpLeft", 0.2f},
	  {"mouthUpperUpRight", 0.2f},
	  {"mouthLowerDownLeft", 0.3f},
	  {"mouthLowerDownRight", 0.3f},
	  {NULL, 0}}},
	{"V_O", {{"jawOpen", 0.4f}, {"mouthFunnel", 0.65f}, {"mouthPucker", 0.3f}, {NULL, 0}}},
	{"V_U", {{"jawOpen", 0.12f}, {"mouthPucker", 0.8f}, {"mouthFunnel", 0.35f}, {NULL, 0}}},
	{"V_CDGKNRSThYZ",
	 {{"jawOpen", 0.15f},
	  {"mouthStretchLeft", 0.3f},
	  {"mouthStretchRight", 0.3f},
	  {"mouthUpperUpLeft", 0.15f},
	  {"mouthUpperUpRight", 0.15f},
	  {"mouthLowerDownLeft", 0.2f},
	  {"mouthLowerDownRight", 0.2f},
	  {"mouthSmileLeft", 0.1f},
	  {"mouthSmileRight", 0.1f},
	  {NULL, 0}}},
	{"V_FV", {{"jawOpen", 0.04f}, {"mouthRollLower", 1.0f}, {"mouthUpperUpLeft", 0.5f}, {"mouthUpperUpRight", 0.5f}, {"mouthShrugLower", 0.3f}, {NULL, 0}}},
	{"V_L",
	 {{"jawOpen", 0.35f}, {"mouthUpperUpLeft", 0.2f}, {"mouthUpperUpRight", 0.2f}, {"mouthStretchLeft", 0.15f}, {"mouthStretchRight", 0.15f}, {NULL, 0}}},
	{"V_MBP", {{"mouthPressLeft", 0.6f}, {"mouthPressRight", 0.6f}, {"mouthRollLower", 0.12f}, {"mouthRollUpper", 0.2f}, {"mouthClose", 0.1f}, {NULL, 0}}},
	{"V_WQ", {{"jawOpen", 0.1f}, {"mouthPucker", 1.0f}, {"mouthFunnel", 0.2f}, {NULL, 0}}},
	{"V_TH",
	 {{"jawOpen", 0.12f},
	  {"mouthLowerDownLeft", 0.2f},
	  {"mouthLowerDownRight", 0.2f},
	  {"mouthUpperUpLeft", 0.1f},
	  {"mouthUpperUpRight", 0.1f},
	  {"mouthStretchLeft", 0.2f},
	  {"mouthStretchRight", 0.2f},
	  {NULL, 0}}},
};

typedef struct
{
	const char *mix[2];
	float		mix_weight[2];
	float		jaw, lip_dom, jaw_dom, ante, carry;
} phone_t;

typedef struct
{
	const char *arpabet;
	phone_t		p[2]; /* a diphthong has a second half */
	int			halves;
} phone_entry_t;

#define P1(v, j, ld, jd, an, ca)			  {{{v, NULL}, {1.0f, 0}, j, ld, jd, an, ca}}, 1
#define P2(v1, w1, v2, w2, j, ld, jd, an, ca) {{{v1, v2}, {w1, w2}, j, ld, jd, an, ca}}, 1
#define PD(a, b)							  {a, b}, 2
#define H(v, j, ld, jd, an, ca)				  {{v, NULL}, {1.0f, 0}, j, ld, jd, an, ca}

static const phone_entry_t phones[] = {
	{"AA", P1 ("V_AI", 0.60f, 0.55f, 0.8f, 0.08f, 0.06f)},
	{"AE", P1 ("V_AI", 0.50f, 0.55f, 0.8f, 0.08f, 0.06f)},
	{"AH", P1 ("V_AI", 0.42f, 0.45f, 0.7f, 0.08f, 0.06f)},
	{"AO", P1 ("V_O", 0.50f, 0.6f, 0.8f, 0.12f, 0.06f)},
	{"EH", P1 ("V_E", 0.35f, 0.55f, 0.7f, 0.08f, 0.06f)},
	{"IH", P1 ("V_E", 0.22f, 0.45f, 0.6f, 0.08f, 0.06f)},
	{"IY", P1 ("V_E", 0.15f, 0.6f, 0.6f, 0.08f, 0.06f)},
	{"UH", P1 ("V_U", 0.18f, 0.6f, 0.6f, 0.14f, 0.06f)},
	{"UW", P1 ("V_U", 0.12f, 0.8f, 0.6f, 0.18f, 0.1f)},
	{"ER", P2 ("V_CDGKNRSThYZ", 0.6f, "V_WQ", 0.4f, 0.2f, 0.5f, 0.6f, 0.1f, 0.06f)},
	{"AY", PD (H ("V_AI", 0.55f, 0.55f, 0.8f, 0.08f, 0.06f), H ("V_E", 0.2f, 0.45f, 0.6f, 0.08f, 0.06f))},
	{"AW", PD (H ("V_AI", 0.55f, 0.55f, 0.8f, 0.08f, 0.06f), H ("V_U", 0.15f, 0.6f, 0.6f, 0.08f, 0.06f))},
	{"OY", PD (H ("V_O", 0.42f, 0.6f, 0.8f, 0.08f, 0.06f), H ("V_E", 0.18f, 0.45f, 0.6f, 0.08f, 0.06f))},
	{"EY", PD (H ("V_E", 0.32f, 0.55f, 0.7f, 0.08f, 0.06f), H ("V_E", 0.18f, 0.45f, 0.6f, 0.08f, 0.06f))},
	{"OW", PD (H ("V_O", 0.42f, 0.7f, 0.8f, 0.14f, 0.06f), H ("V_U", 0.15f, 0.7f, 0.6f, 0.08f, 0.06f))},
	{"M", P1 ("V_MBP", 0.0f, 1.0f, 0.9f, 0.05f, 0.04f)},
	{"B", P1 ("V_MBP", 0.0f, 1.0f, 0.9f, 0.05f, 0.04f)},
	{"P", P1 ("V_MBP", 0.0f, 1.0f, 0.9f, 0.05f, 0.04f)},
	{"F", P1 ("V_FV", 0.06f, 1.0f, 0.8f, 0.06f, 0.04f)},
	{"V", P1 ("V_FV", 0.06f, 1.0f, 0.8f, 0.06f, 0.04f)},
	{"W", P1 ("V_WQ", 0.08f, 0.9f, 0.5f, 0.18f, 0.08f)},
	{"R", P2 ("V_CDGKNRSThYZ", 0.5f, "V_WQ", 0.5f, 0.15f, 0.5f, 0.4f, 0.12f, 0.06f)},
	{"SH", P2 ("V_CDGKNRSThYZ", 0.5f, "V_O", 0.5f, 0.12f, 0.6f, 0.5f, 0.1f, 0.06f)},
	{"ZH", P2 ("V_CDGKNRSThYZ", 0.5f, "V_O", 0.5f, 0.12f, 0.6f, 0.5f, 0.1f, 0.06f)},
	{"CH", P2 ("V_CDGKNRSThYZ", 0.5f, "V_O", 0.5f, 0.12f, 0.6f, 0.5f, 0.1f, 0.06f)},
	{"JH", P2 ("V_CDGKNRSThYZ", 0.5f, "V_O", 0.5f, 0.12f, 0.6f, 0.5f, 0.1f, 0.06f)},
	{"TH", P1 ("V_TH", 0.12f, 0.5f, 0.5f, 0.08f, 0.06f)},
	{"DH", P1 ("V_TH", 0.10f, 0.3f, 0.4f, 0.08f, 0.06f)},
	{"L", P1 ("V_L", 0.25f, 0.25f, 0.5f, 0.08f, 0.06f)},
	{"S", P1 ("V_CDGKNRSThYZ", 0.08f, 0.3f, 0.6f, 0.08f, 0.06f)},
	{"Z", P1 ("V_CDGKNRSThYZ", 0.08f, 0.25f, 0.5f, 0.08f, 0.06f)},
	{"T", P1 ("V_CDGKNRSThYZ", 0.12f, 0.15f, 0.4f, 0.08f, 0.06f)},
	{"D", P1 ("V_CDGKNRSThYZ", 0.12f, 0.15f, 0.4f, 0.08f, 0.06f)},
	{"N", P1 ("V_CDGKNRSThYZ", 0.12f, 0.15f, 0.4f, 0.08f, 0.06f)},
	{"K", P1 ("V_CDGKNRSThYZ", 0.18f, 0.12f, 0.4f, 0.08f, 0.06f)},
	{"G", P1 ("V_CDGKNRSThYZ", 0.18f, 0.12f, 0.4f, 0.08f, 0.06f)},
	{"NG", P1 ("V_CDGKNRSThYZ", 0.15f, 0.12f, 0.4f, 0.08f, 0.06f)},
	{"Y", P1 ("V_E", 0.12f, 0.3f, 0.4f, 0.08f, 0.06f)},
	{"HH", P1 ("V_AI", 0.3f, 0.05f, 0.15f, 0.08f, 0.06f)},
};
#define NUM_PHONES ((int)(sizeof (phones) / sizeof (phones[0])))
static const phone_t rest = {{"V_rest", NULL}, {1.0f, 0}, 0.0f, 0.8f, 0.8f, 0.1f, 0.12f};

int LSM_NumMouth (void)
{
	return NUM_MOUTH;
}
const char *LSM_MouthName (int i)
{
	return i >= 0 && i < NUM_MOUTH ? mouth_names[i] : NULL;
}
static int MouthIndex (const char *name)
{
	for (int i = 0; i < NUM_MOUTH; ++i)
		if (!strcmp (mouth_names[i], name))
			return i;
	return -1;
}
int LSM_IsMouth (const char *name)
{
	return MouthIndex (name) >= 0;
}

int LSM_KnownPhone (const char *arpabet)
{
	for (int i = 0; i < NUM_PHONES; ++i)
		if (!strcmp (phones[i].arpabet, arpabet))
			return 1;
	return 0;
}

static const phone_entry_t *Phone (const char *arpabet)
{
	for (int i = 0; i < NUM_PHONES; ++i)
		if (!strcmp (phones[i].arpabet, arpabet))
			return &phones[i];
	return &phones[2]; /* AH, as the bake takes one it does not know */
}

static void AddTerms (const term_t *t, int count, double w, double *v)
{
	for (int i = 0; i < count && t[i].facs; ++i)
	{
		const int m = MouthIndex (t[i].facs);
		if (m >= 0 && m != M_JAW_OPEN)
			v[m] += w * (double)t[i].weight;
	}
}

/* _target_vector: a mix of visemes as weights of the mouth shapes, the jaw left out (it has an axis of its own) */
static void Target (const phone_t *p, double *v)
{
	memset (v, 0, sizeof (double) * NUM_MOUTH);
	for (int m = 0; m < 2 && p->mix[m]; ++m)
		for (size_t i = 0; i < sizeof (visemes) / sizeof (visemes[0]); ++i)
			if (!strcmp (visemes[i].name, p->mix[m]))
			{
				AddTerms (visemes[i].terms, 10, p->mix_weight[m], v);
			}
}

/* ---- settings ---- */

static float InfoFloat (const lipsync_doc_t *doc, const char *key, float fallback)
{
	const char *v = doc ? LSE_Info (doc, key) : NULL;
	if (!v || !v[0])
		return fallback;
	char	   *end;
	const float f = strtof (v, &end);
	return (end != v && isfinite (f)) ? f : fallback;
}

void LSM_Settings (const lipsync_doc_t *doc, lsm_settings_t *s)
{
	s->fps = doc && doc->rate > 0.0f ? doc->rate : 60.0f;
	s->lead = InfoFloat (doc, "lead", 0.035f);
	s->pause = InfoFloat (doc, "pause", 0.14f);
	s->jaw = InfoFloat (doc, "jaw", 1.0f);
	s->lip = InfoFloat (doc, "lip", 1.0f);
	s->jali_range = InfoFloat (doc, "jali_range", 1.0f);
	s->shape = 1.5f;
}

/* ---- the sound (audio.py) ---- */

static uint32_t U32 (const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t U16 (const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

int LSM_ReadWav (const void *data, size_t size, float **samples, int *count, int *rate, char *error, size_t error_size)
{
	const uint8_t *d = (const uint8_t *)data;
	*samples = NULL, *count = 0, *rate = 0;
	if (size < 12 || memcmp (d, "RIFF", 4) || memcmp (d + 8, "WAVE", 4))
		return Fail (error, error_size, "not a WAV file");
	const uint8_t *fmt = NULL, *pcm = NULL;
	uint32_t	   pcm_size = 0;
	for (size_t at = 12; at + 8 <= size;)
	{
		const uint32_t len = U32 (d + at + 4);
		const size_t   avail = size - at - 8;
		if (!memcmp (d + at, "fmt ", 4) && len >= 16 && len <= avail)
			fmt = d + at + 8;
		if (!memcmp (d + at, "data", 4))
			pcm = d + at + 8, pcm_size = len <= avail ? len : (uint32_t)avail;
		if (len > avail)
			break;
		at += 8 + (size_t)len + (len & 1);
	}
	if (!fmt || !pcm)
		return Fail (error, error_size, "a WAV without its fmt or data");
	int			   format = U16 (fmt);
	const int	   channels = U16 (fmt + 2), bits = U16 (fmt + 14);
	const uint32_t hz = U32 (fmt + 4);
	if (format == 0xFFFE && U32 (fmt - 4) >= 26)
		format = U16 (fmt + 24);
	if (channels < 1 || !hz || (format != 1 && format != 3) || (format == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32) ||
		(format == 3 && bits != 32))
		return Fail (error, error_size, "a WAV of %d-bit samples, format %d: not read", bits, format);
	const int bytes = bits / 8, frame = bytes * channels, n = (int)(pcm_size / (uint32_t)frame);
	float	 *x = (float *)malloc (sizeof (float) * (size_t)(n ? n : 1));
	if (!x)
		return Fail (error, error_size, "out of memory");
	for (int i = 0; i < n; ++i)
	{
		double sum = 0.0;
		for (int c = 0; c < channels; ++c)
		{
			const uint8_t *p = pcm + (size_t)i * (size_t)frame + (size_t)c * (size_t)bytes;
			double		   v;
			if (format == 3)
			{
				float	 f;
				uint32_t u = U32 (p);
				memcpy (&f, &u, 4);
				v = f;
			}
			else if (bits == 8)
				v = ((double)p[0] - 128.0) / 128.0;
			else if (bits == 16)
				v = (double)(int16_t)U16 (p) / 32768.0;
			else if (bits == 24)
			{
				int32_t s = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
				if (s >= 1 << 23)
					s -= 1 << 24;
				v = (double)s / (double)(1 << 23);
			}
			else
				v = (double)(int32_t)U32 (p) / 2147483648.0;
			sum += v;
		}
		x[i] = (float)(sum / channels);
	}
	*samples = x, *count = n, *rate = (int)hz;
	return 1;
}

static int CompareDouble (const void *a, const void *b)
{
	const double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : (x > y);
}

/* np.percentile, linear: v is sorted in place */
static double Percentile (double *v, int n, double q)
{
	if (n <= 0)
		return 0.0;
	qsort (v, (size_t)n, sizeof (double), CompareDouble);
	const double pos = q / 100.0 * (double)(n - 1);
	const int	 lo = (int)floor (pos);
	const int	 hi = lo + 1 < n ? lo + 1 : lo;
	return v[lo] + (v[hi] - v[lo]) * (pos - (double)lo);
}

static void Loudness (const float *x, int count, double rate, double fps, int n, float *out)
{
	const int half = (int)(rate / fps);
	for (int i = 0; i < n; ++i)
	{
		const int c = (int)((double)i * rate / fps);
		int		  a = c - half, b = c + half;
		if (a < 0)
			a = 0;
		if (b > count)
			b = count;
		if (b <= a)
		{
			out[i] = -100.0f;
			continue;
		}
		double sum = 0.0;
		for (int k = a; k < b; ++k)
			sum += (double)x[k] * (double)x[k];
		out[i] = (float)(10.0 * log10 (sum / (double)(b - a) + 1e-10));
	}
}

static void Pitch (const float *x, int count, int rate, double fps, int n, float *out)
{
	const int r = 16000;
	int		  m = rate == r ? count : (int)((double)count * r / rate);
	float	 *x16 = (float *)malloc (sizeof (float) * (size_t)(m ? m : 1));
	float	 *level = (float *)malloc (sizeof (float) * (size_t)(n ? n : 1));
	double	 *sorted = (double *)malloc (sizeof (double) * (size_t)(n ? n : 1));
	const int win = (int)(0.04 * r), lo = (int)(r / 400.0), hi = (int)(r / 70.0);
	double	 *w = (double *)malloc (sizeof (double) * (size_t)(win + hi));
	double	 *d = (double *)malloc (sizeof (double) * (size_t)hi);
	memset (out, 0, sizeof (float) * (size_t)n);
	if (!x16 || !level || !sorted || !w || !d)
		goto done;
	if (rate == r)
		memcpy (x16, x, sizeof (float) * (size_t)m);
	else
		for (int i = 0; i < m; ++i)
		{
			/* np.interp, as audio.resample does without scipy */
			const double t = (double)i * ((double)rate / r);
			const int	 k = (int)t;
			x16[i] = k + 1 < count ? (float)(x[k] + (x[k + 1] - x[k]) * (t - k)) : x[count - 1];
		}
	Loudness (x16, m, r, fps, n, level);
	for (int i = 0; i < n; ++i)
		sorted[i] = level[i];
	double gate = Percentile (sorted, n, 90.0) - 30.0;
	if (gate < -60.0)
		gate = -60.0;
	for (int i = 0; i < n; ++i)
	{
		const int c = (int)((double)i * r / fps);
		int		  a = c - win / 2, b = c + win / 2 + hi;
		if (a < 0)
			a = 0;
		if (b > m)
			b = m;
		if (b - a < win + hi || level[i] < gate)
			continue;
		double mean = 0.0;
		for (int k = 0; k < win + hi; ++k)
			mean += x16[a + k];
		mean /= (double)(win + hi);
		for (int k = 0; k < win + hi; ++k)
			w[k] = x16[a + k] - mean;
		double cum = 0.0;
		for (int tau = 1; tau <= hi; ++tau)
		{
			double s = 0.0;
			for (int k = 0; k < win; ++k)
			{
				const double e = w[k] - w[k + tau];
				s += e * e;
			}
			d[tau - 1] = s;
		}
		/* cumulative mean normalised, over taus from lo */
		for (int tau = 1; tau <= hi; ++tau)
		{
			cum += d[tau - 1];
			d[tau - 1] = d[tau - 1] * tau / (cum > 1e-12 ? cum : 1e-12);
		}
		const double *seg = d + lo - 1;
		const int	  len = hi - lo + 1;
		int			  k = 0, below = -1;
		for (int j = 1; j < len; ++j)
			if (seg[j] < seg[k])
				k = j;
		for (int j = 0; j < len; ++j)
			if (seg[j] < 0.15)
			{
				below = j;
				break;
			}
		if (below >= 0)
		{
			k = below;
			while (k + 1 < len && seg[k + 1] < seg[k])
				++k;
		}
		if (seg[k] < 0.35)
			out[i] = (float)r / (float)(k + lo);
	}
done:
	free (x16);
	free (level);
	free (sorted);
	free (w);
	free (d);
}

lsm_voice_t *LSM_Measure (const float *samples, int count, int rate, float fps, int frames)
{
	if (!samples || count <= 0 || rate <= 0 || frames <= 0 || !(fps > 0.0f))
		return NULL;
	lsm_voice_t *v = (lsm_voice_t *)calloc (1, sizeof (lsm_voice_t));
	if (!v)
		return NULL;
	v->frames = frames;
	v->level_db = (float *)malloc (sizeof (float) * (size_t)frames);
	v->f0 = (float *)malloc (sizeof (float) * (size_t)frames);
	if (!v->level_db || !v->f0)
	{
		LSM_FreeVoice (v);
		return NULL;
	}
	Loudness (samples, count, rate, fps, frames, v->level_db);
	Pitch (samples, count, rate, fps, frames, v->f0);
	return v;
}

void LSM_FreeVoice (lsm_voice_t *v)
{
	if (!v)
		return;
	free (v->level_db);
	free (v->f0);
	free (v);
}

/* ---- the precise layer (visemes.bake) ---- */

typedef struct
{
	const phone_t *p;
	double		   a, b;
	int			   bilabial, labiodental;
} seg_t;

static double Clip (double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static double Trapezoid (double t, double a, double b, double ramp, double fps)
{
	if (b - a < 1.0 / fps)
	{
		const double c = (a + b) / 2;
		a = c - 0.5 / fps, b = c + 0.5 / fps;
	}
	const double up = (t - (a - ramp)) / ramp, down = ((b + ramp) - t) / ramp;
	return Clip (up < down ? up : down, 0.0, 1.0);
}

/* JA and LI a frame (visemes.jali_axes) */
static int JaliAxes (const lse_span_t *ph, int np, const lsm_voice_t *voice, const lsm_settings_t *s, int n, double *JA, double *LI)
{
	for (int i = 0; i < n; ++i)
		JA[i] = s->jaw, LI[i] = s->lip;
	if (!voice || voice->frames < n)
		return 1;
	const float *level = voice->level_db, *f0 = voice->f0;
	double		*tmp = (double *)malloc (sizeof (double) * (size_t)n);
	double		*e = (double *)malloc (sizeof (double) * (size_t)n);
	char		*voiced = (char *)malloc ((size_t)n);
	if (!tmp || !e || !voiced)
	{
		free (tmp), free (e), free (voiced);
		return 0;
	}
	for (int i = 0; i < n; ++i)
		tmp[i] = level[i];
	const double cut = Percentile (tmp, n, 95.0) - 35.0;
	int			 nv = 0;
	for (int i = 0; i < n; ++i)
		voiced[i] = level[i] > cut, nv += voiced[i];
	if (!nv)
		goto done;
	int k = 0;
	for (int i = 0; i < n; ++i)
		if (voiced[i])
			tmp[k++] = level[i];
	const double ref_db = Percentile (tmp, k, 50.0);
	k = 0;
	for (int i = 0; i < n; ++i)
		if (f0[i] > 0)
			tmp[k++] = f0[i];
	const double ref_f0 = k ? Percentile (tmp, k, 50.0) : 0.0;
	double		 ref_range = 0.0;
	if (k > 4)
	{
		double mean = 0.0, var = 0.0;
		for (int i = 0; i < k; ++i)
			mean += log (tmp[i]);
		mean /= k;
		for (int i = 0; i < k; ++i)
			var += (log (tmp[i]) - mean) * (log (tmp[i]) - mean);
		ref_range = sqrt (var / k);
	}
	/* phrases: runs of speech between pauses */
	for (int p = 0; p < np;)
	{
		double a = ph[p].start, b = ph[p].end;
		int	   q = p + 1;
		for (; q < np && ph[q].start - b < s->pause * 1.8; ++q)
			b = ph[q].end;
		p = q;
		int nm = 0, nloud = 0, npf = 0;
		for (int i = 0; i < n; ++i)
		{
			const double t = (double)i / s->fps;
			if (t >= a && t <= b)
				++nm;
		}
		if (!nm)
			continue;
		for (int i = 0; i < n; ++i)
		{
			const double t = (double)i / s->fps;
			if (t >= a && t <= b && voiced[i])
				tmp[nloud++] = level[i];
		}
		const double loud = nloud ? Percentile (tmp, nloud, 50.0) : ref_db;
		for (int i = 0; i < n; ++i)
		{
			const double t = (double)i / s->fps;
			if (t >= a && t <= b && f0[i] > 0)
				tmp[npf++] = f0[i];
		}
		double prange = ref_range;
		if (npf > 4)
		{
			double mean = 0.0, var = 0.0;
			for (int i = 0; i < npf; ++i)
				mean += log (tmp[i]);
			mean /= npf;
			for (int i = 0; i < npf; ++i)
				var += (log (tmp[i]) - mean) * (log (tmp[i]) - mean);
			prange = sqrt (var / npf);
		}
		const double phigh = npf ? Percentile (tmp, npf, 50.0) : ref_f0;
		const double z_loud = Clip ((loud - ref_db) / 6.0, -1.5, 1.5);
		double		 z_pitch = Clip ((prange - ref_range) / (ref_range > 0.02 ? ref_range : 0.02), -1, 1) * 0.5;
		if (ref_f0 > 0 && phigh > 0)
			z_pitch += Clip (log (phigh / ref_f0) / 0.15, -1, 1) * 0.5;
		const double ja = 1.0 + s->jali_range * 0.25 * z_loud, li = 1.0 + s->jali_range * (0.15 * z_loud + 0.2 * z_pitch);
		for (int i = 0; i < n; ++i)
		{
			const double t = (double)i / s->fps;
			if (t >= a && t <= b)
				JA[i] *= ja, LI[i] *= li;
		}
	}
	/* syllable energy within the phrase */
	for (int i = 0; i < n; ++i)
		tmp[i] = Clip ((level[i] - (ref_db - 18)) / 18, 0, 1.3);
	k = (int)(s->fps * 0.04);
	if (k < 1)
		k = 1;
	for (int i = 0; i < n; ++i)
	{
		double sum = 0.0;
		for (int j = -k; j <= k; ++j)
			if (i + j >= 0 && i + j < n)
				sum += tmp[i + j];
		e[i] = sum / (2 * k + 1);
	}
	for (int i = 0; i < n; ++i)
		JA[i] *= 0.75 + 0.3 * e[i] * s->jali_range + 0.25 * (1 - s->jali_range);
done:
	free (tmp), free (e), free (voiced);
	return 1;
}

int LSM_Precise (const lse_span_t *ph, int np, const lsm_voice_t *voice, const lsm_settings_t *s, int n, float *out, float *ja_out, float *li_out)
{
	if (n <= 0)
		return 1;
	seg_t  *segs = (seg_t *)malloc (sizeof (seg_t) * (size_t)(2 * np + np + 3));
	double *targets = NULL, *JA = (double *)malloc (sizeof (double) * (size_t)n), *LI = (double *)malloc (sizeof (double) * (size_t)n);
	double *lipd = NULL, *jawd = NULL;
	int		ok = 0, m = 0;
	if (!segs || !JA || !LI)
		goto done;

	/* segments: diphthongs split, rests in the pauses and before and after */
	segs[m++] = (seg_t){&rest, -1.0, np ? ph[0].start : 0.0, 0, 0};
	double end_prev = 0.0;
	for (int i = 0; i < np; ++i)
	{
		const double a = ph[i].start, b = ph[i].end;
		if (a - end_prev >= s->pause)
			segs[m++] = (seg_t){&rest, end_prev, a, 0, 0};
		const phone_entry_t *e = Phone (ph[i].text);
		const int			 bil = !strcmp (ph[i].text, "M") || !strcmp (ph[i].text, "B") || !strcmp (ph[i].text, "P");
		const int			 lab = !strcmp (ph[i].text, "F") || !strcmp (ph[i].text, "V");
		if (e->halves == 2)
		{
			const double mid = (a + b) / 2;
			segs[m++] = (seg_t){&e->p[0], a, mid, 0, 0};
			segs[m++] = (seg_t){&e->p[1], mid, b, 0, 0};
		}
		else
			segs[m++] = (seg_t){&e->p[0], a, b, bil, lab};
		end_prev = b;
	}
	segs[m++] = (seg_t){&rest, end_prev, end_prev + 10.0, 0, 0};

	targets = (double *)malloc (sizeof (double) * (size_t)m * NUM_MOUTH);
	lipd = (double *)malloc (sizeof (double) * (size_t)m);
	jawd = (double *)malloc (sizeof (double) * (size_t)m);
	if (!targets || !lipd || !jawd)
		goto done;
	for (int j = 0; j < m; ++j)
		Target (segs[j].p, targets + (size_t)j * NUM_MOUTH);
	if (!JaliAxes (ph, np, voice, s, n, JA, LI))
		goto done;

	double mbp[NUM_MOUTH], fv[NUM_MOUTH];
	{
		const phone_t pm = {{"V_MBP", NULL}, {1.0f, 0}, 0, 0, 0, 0, 0}, pf = {{"V_FV", NULL}, {1.0f, 0}, 0, 0, 0, 0, 0};
		Target (&pm, mbp);
		Target (&pf, fv);
	}
	static const int openers[] = {M_FUNNEL, M_PUCKER, M_LOWER_L, M_LOWER_R, M_UPPER_L, M_UPPER_R, M_STRETCH_L, M_STRETCH_R};
	static const int tucked[] = {M_FUNNEL, M_PUCKER, M_LOWER_L, M_LOWER_R};
	for (int i = 0; i < n; ++i)
	{
		const double t = (double)i / s->fps + s->lead;
		double		 W[NUM_MOUTH] = {0}, lsum = 0.0, jsum = 0.0, jaw = 0.0;
		for (int j = 0; j < m; ++j)
		{
			const double a = segs[j].a, b = segs[j].b, mid = (a + b) / 2, half = (b - a) / 4;
			const double lo = mid - half, hi = mid + half, ante = segs[j].p->ante + half, carry = segs[j].p->carry + half;
			const double before = lo - t > 0 ? lo - t : 0, after = t - hi > 0 ? t - hi : 0;
			const double fall = exp (-pow (before / ante, s->shape) - pow (after / carry, s->shape));
			const double ld = fall * segs[j].p->lip_dom, jd = fall * segs[j].p->jaw_dom;
			lsum += ld, jsum += jd;
			jaw += jd * segs[j].p->jaw;
			const double *tv = targets + (size_t)j * NUM_MOUTH;
			if (ld != 0.0)
				for (int f = 0; f < NUM_MOUTH; ++f)
					W[f] += ld * tv[f];
		}
		for (int f = 0; f < NUM_MOUTH; ++f)
			W[f] /= lsum > 1e-6 ? lsum : 1e-6;
		jaw /= jsum > 1e-6 ? jsum : 1e-6;
		for (int f = 0; f < NUM_MOUTH; ++f)
			if (mouth_names[f][0] == 'm' && f != M_CLOSE)
				W[f] *= LI[i];
		W[M_JAW_OPEN] = jaw * JA[i];

		/* closures, after the axes */
		double closure = 0.0, labio = 0.0;
		for (int j = 0; j < m; ++j)
		{
			const double a = segs[j].a, b = segs[j].b;
			if (segs[j].bilabial)
			{
				const double v = Trapezoid (t, a + 0.15 * (b - a), b - 0.1 * (b - a), 0.03, s->fps);
				if (v > closure)
					closure = v;
			}
			else if (segs[j].labiodental)
			{
				const double v = Trapezoid (t, a + 0.1 * (b - a), b - 0.1 * (b - a), 0.035, s->fps);
				if (v > labio)
					labio = v;
			}
		}
		if (closure > 0.0)
		{
			double shut[NUM_MOUTH];
			memcpy (shut, W, sizeof (shut));
			for (size_t o = 0; o < sizeof (openers) / sizeof (openers[0]); ++o)
				shut[openers[o]] *= 0.15;
			shut[M_JAW_OPEN] = W[M_JAW_OPEN] < 0.05 ? W[M_JAW_OPEN] : 0.05;
			for (int f = 0; f < NUM_MOUTH; ++f)
				if (mbp[f] > shut[f])
					shut[f] = mbp[f];
			if (2.0 * shut[M_JAW_OPEN] > shut[M_CLOSE])
				shut[M_CLOSE] = 2.0 * shut[M_JAW_OPEN];
			for (int f = 0; f < NUM_MOUTH; ++f)
				W[f] += (shut[f] - W[f]) * closure;
		}
		if (labio > 0.0)
		{
			double tuck[NUM_MOUTH];
			memcpy (tuck, W, sizeof (tuck));
			for (size_t o = 0; o < sizeof (tucked) / sizeof (tucked[0]); ++o)
				tuck[tucked[o]] *= 0.3;
			tuck[M_JAW_OPEN] = W[M_JAW_OPEN] < 0.1 ? W[M_JAW_OPEN] : 0.1;
			for (int f = 0; f < NUM_MOUTH; ++f)
				if (fv[f] * 0.9 > tuck[f])
					tuck[f] = fv[f] * 0.9;
			for (int f = 0; f < NUM_MOUTH; ++f)
				W[f] += (tuck[f] - W[f]) * labio;
		}
		for (int f = 0; f < NUM_MOUTH; ++f)
			out[(size_t)f * (size_t)n + (size_t)i] = (float)Clip (W[f], 0.0, 1.0);
		if (ja_out)
			ja_out[i] = (float)JA[i];
		if (li_out)
			li_out[i] = (float)LI[i];
	}
	ok = 1;
done:
	free (segs), free (targets), free (JA), free (LI), free (lipd), free (jawd);
	return ok;
}

int LSM_Stale (const lipsync_doc_t *doc)
{
	const int n = doc->numspans[LSE_PHONES];
	if (n != doc->numderived)
		return 1;
	for (int i = 0; i < n; ++i)
	{
		const lse_span_t *a = &doc->spans[LSE_PHONES][i], *b = &doc->derived[i];
		if (a->start != b->start || a->end != b->end || strcmp (a->text, b->text))
			return 1;
	}
	return 0;
}

int LSM_Rederive (lipsync_doc_t *doc, const lsm_voice_t *voice, const lsm_settings_t *s, float tolerance, int full, char *error, size_t error_size)
{
	const int n = (int)doc->frames + 1 > 1 ? (int)doc->frames : 1;
	float	 *pnew = (float *)malloc (sizeof (float) * (size_t)n * NUM_MOUTH);
	float	 *pold = (float *)malloc (sizeof (float) * (size_t)n * NUM_MOUTH);
	float	 *dense = (float *)malloc (sizeof (float) * (size_t)n);
	int		  ok = 0;
	if (!pnew || !pold || !dense)
	{
		Fail (error, error_size, "out of memory");
		goto done;
	}
	if (!LSM_Precise (doc->spans[LSE_PHONES], doc->numspans[LSE_PHONES], voice, s, n, pnew, NULL, NULL) ||
		(!full && !LSM_Precise (doc->derived, doc->numderived, voice, s, n, pold, NULL, NULL)))
	{
		Fail (error, error_size, "out of memory");
		goto done;
	}
	/* the new mouth, shape by shape; what the precise layer shuts stays shut (expressive.blend's seal) */
	static const int sealed[] = {M_JAW_OPEN, M_LOWER_L, M_LOWER_R, M_UPPER_L, M_UPPER_R, M_FUNNEL};
	float			*result = (float *)malloc (sizeof (float) * (size_t)n * NUM_MOUTH);
	if (!result)
	{
		Fail (error, error_size, "out of memory");
		goto done;
	}
	for (int f = 0; f < NUM_MOUTH; ++f)
	{
		const int	 c = LSE_FindCurve (doc, mouth_names[f]);
		const float *pn = pnew + (size_t)f * n, *po = pold + (size_t)f * n;
		float		*r = result + (size_t)f * n;
		for (int i = 0; i < n; ++i)
		{
			const float old = c >= 0 ? LSE_Sample (doc, c, (float)i) : 0.0f;
			const float v = full ? pn[i] : old - po[i] + pn[i];
			r[i] = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
		}
	}
	const float *press = pnew + (size_t)M_PRESS_L * n;
	for (size_t k = 0; k < sizeof (sealed) / sizeof (sealed[0]); ++k)
	{
		float		*r = result + (size_t)sealed[k] * n;
		const float *pn = pnew + (size_t)sealed[k] * n;
		for (int i = 0; i < n; ++i)
		{
			float seal = (press[i] - 0.3f) / 0.3f;
			seal = seal < 0.0f ? 0.0f : (seal > 1.0f ? 1.0f : seal);
			const float lo = r[i] < pn[i] ? r[i] : pn[i];
			r[i] += (lo - r[i]) * seal;
		}
	}
	for (int f = 0; f < NUM_MOUTH; ++f)
	{
		int			 c = LSE_FindCurve (doc, mouth_names[f]);
		const float *r = result + (size_t)f * n;
		float		 change = 0.0f, peak = 0.0f;
		for (int i = 0; i < n; ++i)
		{
			const float old = c >= 0 ? LSE_Sample (doc, c, (float)i) : 0.0f, dv = fabsf (r[i] - old);
			if (dv > change)
				change = dv;
			if (r[i] > peak)
				peak = r[i];
		}
		if (change < 1e-5f)
			continue; /* untouched: its keys stay as they are */
		if (c < 0)
		{
			if (peak <= tolerance)
				continue;
			c = LSE_AddCurve (doc, mouth_names[f]);
			if (c < 0)
				continue;
		}
		LSE_SetDense (doc, c, r, n, tolerance);
	}
	free (result);
	LSE_DropEmpty (doc);
	lse_span_t *d = (lse_span_t *)malloc (sizeof (lse_span_t) * (size_t)(doc->numspans[LSE_PHONES] ? doc->numspans[LSE_PHONES] : 1));
	if (!d)
	{
		Fail (error, error_size, "out of memory");
		goto done;
	}
	if (doc->numspans[LSE_PHONES])
		memcpy (d, doc->spans[LSE_PHONES], sizeof (lse_span_t) * (size_t)doc->numspans[LSE_PHONES]);
	free (doc->derived);
	doc->derived = d;
	doc->numderived = doc->numspans[LSE_PHONES];
	ok = 1;
done:
	free (pnew), free (pold), free (dense);
	return ok;
}
