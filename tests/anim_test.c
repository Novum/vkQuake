/* Quiver animation clips (.mdxanim) read, checked and sampled, broken ones refused; and the poses they are sampled into
 * blended, masked, added and made into the model's joints. No engine.
 * Given paths, it also reads those files and says what is in them, for tools that write clips to check against. */
#undef NDEBUG
#include "anim_pose.h"
#include "mdxanim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- A file put together in memory ---- */

typedef struct
{
	unsigned char *data;
	size_t		   size, capacity;
} buffer_t;

static void bytes (buffer_t *b, const void *p, size_t n)
{
	if (b->size + n > b->capacity)
	{
		b->capacity = (b->size + n) * 2 + 64;
		b->data = realloc (b->data, b->capacity);
		assert (b->data);
	}
	memcpy (b->data + b->size, p, n);
	b->size += n;
}
static void u32 (buffer_t *b, uint32_t v)
{
	unsigned char p[4] = {v & 255, (v >> 8) & 255, (v >> 16) & 255, v >> 24};
	bytes (b, p, 4);
}
static void u16 (buffer_t *b, uint16_t v)
{
	unsigned char p[2] = {v & 255, v >> 8};
	bytes (b, p, 2);
}
static void f32 (buffer_t *b, float f)
{
	uint32_t v;
	memcpy (&v, &f, 4);
	u32 (b, v);
}

typedef struct
{
	char	 kind[5];
	buffer_t body;
} chunk_t;

static buffer_t file_of (chunk_t *chunks, int count)
{
	buffer_t out = {0};
	bytes (&out, "QMDA", 4);
	u32 (&out, MDXANIM_VERSION);
	u32 (&out, (uint32_t)count);
	u32 (&out, 0);
	for (int i = 0; i < count; ++i)
	{
		bytes (&out, chunks[i].kind, 4);
		u32 (&out, (uint32_t)chunks[i].body.size);
		if (chunks[i].body.size) bytes (&out, chunks[i].body.data, chunks[i].body.size);
		while (out.size & 3) bytes (&out, "", 1);
	}
	return out;
}

/* the 48 bits of a turn, as a tool writes them (docs/mdxanim.md) */
static void encode_rotation (buffer_t *b, const float in[4])
{
	float q[4];
	memcpy (q, in, sizeof (q));
	int largest = 0;
	for (int k = 1; k < 4; ++k)
		if (fabsf (q[k]) > fabsf (q[largest])) largest = k;
	if (q[largest] < 0)
		for (int k = 0; k < 4; ++k) q[k] = -q[k];
	float small[3];
	for (int k = 0, s = 0; k < 4; ++k)
		if (k != largest) small[s++] = q[k];
	const float r = 0.70710678f;
	uint16_t	w[3];
	for (int s = 0; s < 3; ++s)
	{
		const float top = s < 2 ? 32767.0f : 65535.0f;
		float		u = (small[s] / r + 1.0f) * 0.5f;
		u = u < 0 ? 0 : u > 1 ? 1 : u;
		w[s] = (uint16_t)lrintf (u * top);
	}
	w[0] |= (uint16_t)((largest & 1) << 15);
	w[1] |= (uint16_t)(((largest >> 1) & 1) << 15);
	for (int s = 0; s < 3; ++s) u16 (b, w[s]);
}

static void axis_angle (float x, float y, float z, float degrees, float q[4])
{
	const float h = degrees * 3.14159265f / 360.0f, l = sqrtf (x * x + y * y + z * z);
	q[0] = x / l * sinf (h);
	q[1] = y / l * sinf (h);
	q[2] = z / l * sinf (h);
	q[3] = cosf (h);
}

/* strings of the test clip: offsets fixed by hand */
static const char strings[] = "\0walk\0root\0spine\0head\0eyeBlinkLeft\0left\0step.wav\0pass\0open_door\0right\0moving";
enum
{
	S_WALK = 1,
	S_ROOT = 6,
	S_SPINE = 11,
	S_HEAD = 17,
	S_BLINK = 22,
	S_LEFT = 35,
	S_STEP = 40,
	S_PASS = 49,
	S_DOOR = 54,
	S_RIGHT = 64,
	S_MOVING = 70
};

#define FRAMES 5
#define RATE   10.0f /* 0.4 s */

/* three tracks: root moves along x (0 to 40), spine turns about z (0 to 90 degrees), head is still and scaled 2 */
static void track (buffer_t *b, uint32_t name, int parent, uint32_t flags, const float rot[4], const float pmin[3], const float prange[3], float smin, float srange)
{
	u32 (b, name);
	u32 (b, (uint32_t)parent);
	u32 (b, flags);
	for (int k = 0; k < 4; ++k) f32 (b, rot[k]);
	for (int k = 0; k < 3; ++k) f32 (b, pmin[k]);
	for (int k = 0; k < 3; ++k) f32 (b, prange[k]);
	f32 (b, smin);
	f32 (b, srange);
}

enum
{
	C_STRS,
	C_CLIP,
	C_TRCK,
	C_KEYS,
	C_CURV,
	C_EVNT,
	C_ROOT,
	C_INFO,
	C_COUNT
};

static void make (chunk_t *c)
{
	memset (c, 0, sizeof (chunk_t) * C_COUNT);
	strcpy (c[C_STRS].kind, "STRS");
	bytes (&c[C_STRS].body, strings, sizeof (strings));
	strcpy (c[C_CLIP].kind, "CLIP");
	u32 (&c[C_CLIP].body, S_WALK);
	f32 (&c[C_CLIP].body, RATE);
	u32 (&c[C_CLIP].body, FRAMES);
	u32 (&c[C_CLIP].body, MDXANIM_LOOPS);
	strcpy (c[C_TRCK].kind, "TRCK");
	const float none[4] = {0, 0, 0, 1}, zero[3] = {0, 0, 0}, along[3] = {40, 0, 0}, up[3] = {0, 0, 8};
	u32 (&c[C_TRCK].body, 3);
	track (&c[C_TRCK].body, S_ROOT, -1, MDXANIM_MOVES, none, zero, along, 1, 0);
	track (&c[C_TRCK].body, S_SPINE, 0, MDXANIM_ROTATES, none, up, zero, 1, 0);
	track (&c[C_TRCK].body, S_HEAD, 1, 0, none, up, zero, 2, 0);
	strcpy (c[C_KEYS].kind, "KEYS");
	for (int f = 0; f < FRAMES; ++f)
	{
		const uint16_t x = (uint16_t)lrintf ((float)f / (FRAMES - 1) * 65535.0f);
		u16 (&c[C_KEYS].body, x);
		u16 (&c[C_KEYS].body, 0);
		u16 (&c[C_KEYS].body, 0);
		float q[4];
		axis_angle (0, 0, 1, 90.0f * (float)f / (FRAMES - 1), q);
		encode_rotation (&c[C_KEYS].body, q);
	}
	strcpy (c[C_CURV].kind, "CURV");
	u32 (&c[C_CURV].body, 1);
	u32 (&c[C_CURV].body, S_BLINK);
	u32 (&c[C_CURV].body, 3);
	u32 (&c[C_CURV].body, 0);
	u32 (&c[C_CURV].body, 2);
	u32 (&c[C_CURV].body, 4);
	f32 (&c[C_CURV].body, 0);
	f32 (&c[C_CURV].body, 1);
	f32 (&c[C_CURV].body, 0);
	strcpy (c[C_EVNT].kind, "EVNT");
	u32 (&c[C_EVNT].body, 6);
	const struct
	{
		uint32_t kind, name;
		float	 time, duration;
	} events[6] = {{MDXANIM_EVENT_SYNC, S_LEFT, 0.0f, 0}, {MDXANIM_EVENT_FOOT, S_LEFT, 0.05f, 0}, {MDXANIM_EVENT_TAG, S_MOVING, 0.05f, 0.3f},
		{MDXANIM_EVENT_SOUND, S_STEP, 0.1f, 0}, {MDXANIM_EVENT_SYNC, S_RIGHT, 0.2f, 0}, {MDXANIM_EVENT_ID, S_DOOR, 0.3f, 0}};
	for (int e = 0; e < 6; ++e)
	{
		u32 (&c[C_EVNT].body, events[e].kind);
		u32 (&c[C_EVNT].body, events[e].name);
		f32 (&c[C_EVNT].body, events[e].time);
		f32 (&c[C_EVNT].body, events[e].duration);
	}
	strcpy (c[C_ROOT].kind, "ROOT");
	u32 (&c[C_ROOT].body, FRAMES);
	for (int f = 0; f < FRAMES; ++f)
	{
		float q[4];
		axis_angle (0, 0, 1, 10.0f * f, q);
		f32 (&c[C_ROOT].body, 10.0f * f);
		f32 (&c[C_ROOT].body, 0);
		f32 (&c[C_ROOT].body, 0);
		for (int k = 0; k < 4; ++k) f32 (&c[C_ROOT].body, q[k]);
	}
	strcpy (c[C_INFO].kind, "XTRA"); /* a chunk this engine does not know: passed over */
	u32 (&c[C_INFO].body, 7);
}

static mdxanim_t *read_chunks (chunk_t *c, int count, char *why)
{
	buffer_t   file = file_of (c, count);
	mdxanim_t *clip = MDXAnim_Read (file.data, file.size, why, 256);
	free (file.data);
	return clip;
}

static int near (float a, float b, float eps)
{
	return fabsf (a - b) <= eps;
}

static float turn_degrees (const float q[4])
{
	return 2.0f * atan2f (sqrtf (q[0] * q[0] + q[1] * q[1] + q[2] * q[2]), fabsf (q[3])) * 180.0f / 3.14159265f;
}

static void set_u32 (buffer_t *b, size_t at, uint32_t v);

static void test_read_and_sample (void)
{
	chunk_t c[C_COUNT];
	char	why[256];
	make (c);
	mdxanim_t *clip = read_chunks (c, C_COUNT, why);
	if (!clip) fprintf (stderr, "refused: %s\n", why);
	assert (clip);
	assert (!strcmp (clip->name, "walk") && clip->frames == FRAMES && near (clip->duration, 0.4f, 1e-6f) && (clip->flags & MDXANIM_LOOPS));
	assert (clip->numtracks == 3 && clip->stride == 6 && clip->numcurves == 1 && clip->numevents == 6 && clip->numsync == 2 && clip->root);
	assert (MDXAnim_FindTrack (clip, "spine") == 1 && MDXAnim_FindTrack (clip, "tail") == -1 && MDXAnim_FindCurve (clip, "eyeBlinkLeft") == 0);

	animxform_t x;
	MDXAnim_SampleTrack (clip, 0, 0.15f, &x); /* between frames 1 and 2: 15 units along */
	assert (near (x.position[0], 15.0f, 0.01f) && near (x.position[2], 0, 1e-6f) && near (x.scale, 1, 1e-6f));
	MDXAnim_SampleTrack (clip, 1, 0.2f, &x); /* frame 2: 45 degrees about z, within the 16 bits' error */
	assert (near (turn_degrees (x.rotation), 45.0f, 0.01f) && x.rotation[2] * x.rotation[3] > 0);
	MDXAnim_SampleTrack (clip, 1, 0.25f, &x); /* half way to frame 3: 56.25 */
	assert (near (turn_degrees (x.rotation), 56.25f, 0.02f));
	MDXAnim_SampleTrack (clip, 1, 9.0f, &x); /* past the end: the last frame */
	assert (near (turn_degrees (x.rotation), 90.0f, 0.01f));
	MDXAnim_SampleTrack (clip, 2, 0.3f, &x); /* still: its one value */
	assert (near (x.scale, 2.0f, 1e-6f) && near (x.position[2], 8.0f, 1e-6f) && near (x.rotation[3], 1.0f, 1e-6f));

	/* wrapping and holding */
	assert (near (MDXAnim_Wrap (clip, 0.5f, 1), 0.1f, 1e-5f) && near (MDXAnim_Wrap (clip, -0.1f, 1), 0.3f, 1e-5f));
	assert (near (MDXAnim_Wrap (clip, 0.5f, 0), 0.4f, 1e-6f) && near (MDXAnim_Wrap (clip, -1, 0), 0, 1e-6f));

	/* a pose for a model whose joints are another order, one of them not in the clip */
	const char	names[4][32] = {"head", "root", "jaw", "spine"};
	int			map[4];
	const int	found = AnimPose_BindNames (&names[0][0], 32, 4, clip->tracks[0].name, sizeof (mdxanim_track_t), clip->numtracks, map);
	assert (found == 3 && map[0] == 2 && map[1] == 0 && map[2] == -1 && map[3] == 1);
	animxform_t bind[4], pose[4];
	for (int j = 0; j < 4; ++j) AnimXform_Identity (&bind[j]);
	bind[2].position[1] = 3; /* the jaw stays as the model has it */
	MDXAnim_SamplePose (clip, map, 4, 0.4f, bind, pose);
	assert (near (pose[1].position[0], 40, 0.01f) && near (pose[2].position[1], 3, 0) && near (pose[0].scale, 2, 1e-6f));

	/* face curve: a blink up and down */
	assert (near (MDXAnim_SampleCurve (clip, 0, 0.0f), 0, 1e-6f) && near (MDXAnim_SampleCurve (clip, 0, 0.1f), 0.5f, 1e-5f));
	assert (near (MDXAnim_SampleCurve (clip, 0, 0.2f), 1, 1e-6f) && near (MDXAnim_SampleCurve (clip, 0, 0.35f), 0.25f, 1e-5f));
	assert (near (MDXAnim_SampleCurve (clip, 0, 5.0f), 0, 1e-6f));

	/* events passed, and in the order passed when the play goes round the end */
	int got[8];
	int n = MDXAnim_EventsBetween (clip, 0.0f, 0.1f, 1, got, 8);
	assert (n == 3 && clip->events[got[0]].kind == MDXANIM_EVENT_FOOT && !strcmp (clip->events[got[2]].name, "step.wav"));
	n = MDXAnim_EventsBetween (clip, 0.25f, 0.05f, 1, got, 8); /* round: open_door, then the sync at 0, the foot and the tag */
	assert (n == 4 && !strcmp (clip->events[got[0]].name, "open_door") && clip->events[got[1]].kind == MDXANIM_EVENT_SYNC);
	assert (MDXAnim_EventsBetween (clip, 0.25f, 0.05f, 0, got, 8) == 0); /* not looping: backwards passes nothing */
	assert (clip->events[2].kind == MDXANIM_EVENT_TAG && near (clip->events[2].duration, 0.3f, 1e-6f));

	/* the sync track: two markers, left at 0 and right at 0.2, round from right to left */
	int	  ev;
	float pc;
	MDXAnim_SyncTime (clip, 0.1f, &ev, &pc);
	assert (ev == 0 && near (pc, 0.5f, 1e-5f));
	MDXAnim_SyncTime (clip, 0.3f, &ev, &pc);
	assert (ev == 1 && near (pc, 0.5f, 1e-5f));

	/* root motion: 10 units and 10 degrees a frame */
	MDXAnim_RootAt (clip, 0.25f, &x);
	assert (near (x.position[0], 25.0f, 1e-4f) && near (turn_degrees (x.rotation), 25.0f, 0.01f));
	MDXAnim_Free (clip);

	/* a clip of face curves only, no tracks */
	make (c);
	chunk_t face[3] = {c[C_STRS], c[C_CLIP], c[C_CURV]};
	clip = read_chunks (face, 3, why);
	assert (clip && clip->numtracks == 0 && clip->stride == 0 && clip->numcurves == 1);
	MDXAnim_Free (clip);
	for (int i = 0; i < C_COUNT; ++i) free (c[i].body.data);

	/* an additive clip: a joint it has no track for is no change, not the bind pose, and it adds over any pose */
	make (c);
	set_u32 (&c[C_CLIP].body, 12, MDXANIM_LOOPS | MDXANIM_ADDITIVE);
	clip = read_chunks (c, C_COUNT, why);
	assert (clip && (clip->flags & MDXANIM_ADDITIVE));
	MDXAnim_SamplePose (clip, map, 4, 0.2f, bind, pose);
	assert (near (pose[2].position[1], 0, 1e-6f) && near (pose[2].rotation[3], 1, 1e-6f)); /* the jaw: nothing */
	animxform_t base[4], out[4];
	for (int j = 0; j < 4; ++j) AnimXform_Identity (&base[j]);
	axis_angle (0, 0, 1, 30, base[3].rotation); /* spine already turned 30 degrees about z */
	base[2].position[1] = 3;
	const float only_spine[4] = {0, 0, 0, 1};
	AnimPose_Add (out, base, pose, 4, 0.5f, only_spine); /* half the gesture's 45, on the spine only */
	assert (near (turn_degrees (out[3].rotation), 52.5f, 0.02f) && out[3].rotation[2] * out[3].rotation[3] > 0);
	assert (near (out[2].position[1], 3, 1e-6f) && near (out[1].position[0], 0, 1e-6f)); /* masked off: as they were */
	MDXAnim_Free (clip);
	for (int i = 0; i < C_COUNT; ++i) free (c[i].body.data);
}

/* each way a file can be wrong is refused, with a reason */
static void refuse (const char *what, void (*spoil) (chunk_t *c), const char *reason)
{
	chunk_t c[C_COUNT];
	char	why[256] = "";
	make (c);
	spoil (c);
	mdxanim_t *clip = read_chunks (c, C_COUNT, why);
	if (clip || !strstr (why, reason))
	{
		fprintf (stderr, "%s: %s (wanted \"%s\", got \"%s\")\n", what, clip ? "read" : "refused for another reason", reason, why);
		assert (0);
	}
	for (int i = 0; i < C_COUNT; ++i) free (c[i].body.data);
}

static void set_u32 (buffer_t *b, size_t at, uint32_t v)
{
	b->data[at] = v & 255;
	b->data[at + 1] = (v >> 8) & 255;
	b->data[at + 2] = (v >> 16) & 255;
	b->data[at + 3] = v >> 24;
}
static void set_f32 (buffer_t *b, size_t at, float f)
{
	uint32_t v;
	memcpy (&v, &f, 4);
	set_u32 (b, at, v);
}
static void no_rate (chunk_t *c) { set_f32 (&c[C_CLIP].body, 4, 0); }
static void no_frames (chunk_t *c) { set_u32 (&c[C_CLIP].body, 8, 0); }
static void bad_flags (chunk_t *c) { set_u32 (&c[C_CLIP].body, 12, 8); }
static void short_keys (chunk_t *c) { c[C_KEYS].body.size -= 2; }
static void parent_after (chunk_t *c) { set_u32 (&c[C_TRCK].body, 4 + 4, 2); }
static void twice (chunk_t *c) { set_u32 (&c[C_TRCK].body, 4 + 60, S_ROOT); }
static void nan_range (chunk_t *c) { set_f32 (&c[C_TRCK].body, 4 + 12 + 16 + 12, NAN); }
static void not_unit (chunk_t *c) { set_f32 (&c[C_TRCK].body, 4 + 120 + 12 + 12, 0.5f); }
static void keys_backwards (chunk_t *c) { set_u32 (&c[C_CURV].body, 12 + 4, 0); }
static void curve_past (chunk_t *c) { set_u32 (&c[C_CURV].body, 12 + 8, FRAMES); }
static void event_late (chunk_t *c) { set_f32 (&c[C_EVNT].body, 4 + 5 * 16 + 8, 2.0f); }
static void events_out_of_order (chunk_t *c) { set_f32 (&c[C_EVNT].body, 4 + 0 * 16 + 8, 0.25f); }
static void root_short (chunk_t *c) { set_u32 (&c[C_ROOT].body, 0, FRAMES - 1), c[C_ROOT].body.size -= 28; }
static void name_outside (chunk_t *c) { set_u32 (&c[C_TRCK].body, 4, 4000); }
static void no_strings (chunk_t *c) { strcpy (c[C_STRS].kind, "XXXX"); }
static void two_clips (chunk_t *c) { strcpy (c[C_INFO].kind, "CLIP"); }
static void nothing_moves (chunk_t *c)
{
	strcpy (c[C_TRCK].kind, "XXX1");
	strcpy (c[C_KEYS].kind, "XXX2");
	strcpy (c[C_CURV].kind, "XXX3");
}

static void test_refused (void)
{
	refuse ("no rate", no_rate, "rate");
	refuse ("no frames", no_frames, "frames");
	refuse ("unknown flags", bad_flags, "flags");
	refuse ("keys short", short_keys, "KEYS");
	refuse ("parent after", parent_after, "parent");
	refuse ("track twice", twice, "twice");
	refuse ("range not a number", nan_range, "not one");
	refuse ("still turn not unit", not_unit, "unit");
	refuse ("curve keys backwards", keys_backwards, "order");
	refuse ("curve past the end", curve_past, "last frame");
	refuse ("event after the end", event_late, "after the end");
	refuse ("events out of order", events_out_of_order, "order");
	refuse ("root motion short", root_short, "ROOT");
	refuse ("name outside the table", name_outside, "name");
	refuse ("no string table", no_strings, "string table");
	refuse ("two clips", two_clips, "two CLIP");
	refuse ("nothing moves", nothing_moves, "neither");
	char why[64];
	assert (!MDXAnim_Read ("QMDX\1\0\0\0\0\0\0\0\0\0\0\0", 16, why, sizeof (why)) && strstr (why, "not an MDX animation"));
	unsigned char v2[16] = {'Q', 'M', 'D', 'A', 2};
	assert (!MDXAnim_Read (v2, 16, why, sizeof (why)) && strstr (why, "version"));
	/* every cut short of a whole file is refused, and none reads past what it is given */
	chunk_t c[C_COUNT];
	make (c);
	buffer_t file = file_of (c, C_COUNT);
	for (size_t cut = 0; cut < file.size; cut += 3)
	{
		unsigned char *part = malloc (cut ? cut : 1);
		memcpy (part, file.data, cut);
		mdxanim_t *clip = MDXAnim_Read (part, cut, why, sizeof (why));
		assert (!clip);
		free (part);
	}
	free (file.data);
	for (int i = 0; i < C_COUNT; ++i) free (c[i].body.data);
}

/* ---- poses ---- */

static void test_poses (void)
{
	/* a chain of three: root at the origin, spine 10 up, head 5 up, each turned 90 about z from its parent */
	const int	parents[3] = {-1, 0, 1};
	animxform_t local[3];
	for (int j = 0; j < 3; ++j) AnimXform_Identity (&local[j]);
	local[1].position[2] = 10;
	local[2].position[0] = 5;
	axis_angle (0, 0, 1, 90, local[1].rotation);
	float m[36];
	AnimPose_ToModel (local, parents, 3, m);
	/* the head: 5 along the spine's x, which is the model's y */
	assert (near (m[24 + 3], 0, 1e-5f) && near (m[24 + 7], 5, 1e-5f) && near (m[24 + 11], 10, 1e-5f));
	/* its x axis is the model's y: the first column of the rows */
	assert (near (m[24 + 0], 0, 1e-5f) && near (m[24 + 4], 1, 1e-5f));

	/* back from the model: the same locals */
	animxform_t model[3], again[3];
	model[0] = local[0];
	AnimXform_Concat (&model[0], &local[1], &model[1]);
	AnimXform_Concat (&model[1], &local[2], &model[2]);
	AnimPose_FromModel (model, parents, 3, again);
	for (int j = 0; j < 3; ++j)
		for (int k = 0; k < 3; ++k) assert (near (again[j].position[k], local[j].position[k], 1e-5f));
	assert (near (fabsf (again[1].rotation[2]), fabsf (local[1].rotation[2]), 1e-5f));

	/* a scaled parent scales where its children are */
	local[0].scale = 2;
	AnimPose_ToModel (local, parents, 3, m);
	assert (near (m[12 + 11], 20, 1e-4f) && near (m[24 + 7], 10, 1e-4f));
	local[0].scale = 1;

	/* blend: half way, and under a mask that leaves the root out */
	animxform_t a[3], b[3], out[3];
	for (int j = 0; j < 3; ++j)
	{
		AnimXform_Identity (&a[j]);
		AnimXform_Identity (&b[j]);
		axis_angle (1, 0, 0, 80, b[j].rotation);
		b[j].position[1] = 4;
		b[j].scale = 3;
	}
	AnimPose_Blend (out, a, b, 3, 0.5f, NULL);
	assert (near (turn_degrees (out[0].rotation), 40, 0.01f) && near (out[0].position[1], 2, 1e-6f) && near (out[0].scale, 2, 1e-6f));
	const float mask[3] = {0, 0.5f, 1};
	AnimPose_Blend (out, a, b, 3, 1.0f, mask);
	assert (near (turn_degrees (out[0].rotation), 0, 1e-4f) && near (turn_degrees (out[1].rotation), 40, 0.01f) && near (turn_degrees (out[2].rotation), 80, 0.01f));
	/* far apart turns go the short way, and a turn's negative is the same turn */
	float q1[4], q2[4], q[4];
	axis_angle (0, 0, 1, 170, q1);
	axis_angle (0, 0, 1, -170, q2);
	AnimQuat_Blend (q1, q2, 0.5f, q);
	assert (near (turn_degrees (q), 180, 0.01f));
	for (int k = 0; k < 4; ++k) q2[k] = -q1[k];
	AnimQuat_Blend (q1, q2, 0.5f, q);
	assert (near (turn_degrees (q), 170, 0.01f));
	/* blending in place, out the same as a */
	memcpy (out, a, sizeof (out));
	AnimPose_Blend (out, out, b, 3, 0.25f, NULL);
	assert (near (turn_degrees (out[2].rotation), 20, 0.01f));

	/* additive: b's change from a, added to another pose at half weight */
	animxform_t delta[3], base[3];
	AnimPose_MakeAdditive (delta, b, a, 3);
	for (int j = 0; j < 3; ++j)
	{
		AnimXform_Identity (&base[j]);
		axis_angle (0, 1, 0, 30, base[j].rotation);
		base[j].position[0] = 7;
	}
	AnimPose_Add (out, base, delta, 3, 1.0f, NULL);
	assert (near (out[0].position[0], 7, 1e-6f) && near (out[0].position[1], 4, 1e-6f) && near (out[0].scale, 3, 1e-5f));
	AnimPose_Add (out, base, delta, 3, 0.5f, mask); /* root not at all, spine a quarter, head a half */
	assert (near (out[0].position[1], 0, 1e-6f) && near (out[1].position[1], 1, 1e-6f) && near (out[2].position[1], 2, 1e-6f));
	/* an additive of a pose from itself adds nothing */
	AnimPose_MakeAdditive (delta, base, base, 3);
	AnimPose_Add (out, base, delta, 3, 1.0f, NULL);
	assert (near (out[1].rotation[1], base[1].rotation[1], 1e-6f) && near (out[1].position[0], 7, 1e-6f));
}

static void test_masks (void)
{
	/* root, spine, neck, head, jaw, eye, arm, hand */
	const char names[8][32] = {"root", "spine", "neck", "head", "jaw", "eye", "arm", "hand"};
	const int  parents[8] = {-1, 0, 1, 2, 3, 3, 1, 6};
	float	   mask[8];
	char	   why[128];
	assert (AnimMask_Build (mask, &names[0][0], 32, parents, 8, "neck=0.4, head+, jaw+=0", why, sizeof (why)));
	const float want[8] = {0, 0, 0.4f, 1, 0, 1, 0, 0};
	for (int j = 0; j < 8; ++j) assert (near (mask[j], want[j], 1e-6f));
	assert (AnimMask_Build (mask, &names[0][0], 32, parents, 8, "* arm+=0", why, sizeof (why)));
	const float rest[8] = {1, 1, 1, 1, 1, 1, 0, 0};
	for (int j = 0; j < 8; ++j) assert (near (mask[j], rest[j], 1e-6f));
	assert (AnimMask_Build (mask, &names[0][0], 32, parents, 8, "spine+=2", why, sizeof (why)) && near (mask[7], 1, 0)); /* held to 1 */
	assert (!AnimMask_Build (mask, &names[0][0], 32, parents, 8, "head tail+", why, sizeof (why)) && strstr (why, "tail"));
	assert (!AnimMask_Build (mask, &names[0][0], 32, parents, 8, "head=x", why, sizeof (why)) && strstr (why, "number"));
	assert (AnimMask_Build (mask, &names[0][0], 32, parents, 8, "", why, sizeof (why)) && mask[0] == 0 && mask[7] == 0);
}

/* what a file holds, for tools that write clips (their tests compare it with what they meant to write) */
static int describe (const char *path)
{
	FILE *f = fopen (path, "rb");
	if (!f)
	{
		printf ("%s: cannot open\n", path);
		return 1;
	}
	fseek (f, 0, SEEK_END);
	const long size = ftell (f);
	fseek (f, 0, SEEK_SET);
	unsigned char *data = malloc ((size_t)size + 1);
	const size_t   got = fread (data, 1, (size_t)size, f);
	fclose (f);
	char	   why[256];
	mdxanim_t *clip = MDXAnim_Read (data, got, why, sizeof (why));
	free (data);
	if (!clip)
	{
		printf ("%s: refused: %s\n", path, why);
		return 1;
	}
	printf ("clip %s rate %g frames %u duration %.4f loops %d additive %d tracks %d curves %d events %d sync %d root %d\n", clip->name, clip->rate, clip->frames,
		clip->duration, (clip->flags & MDXANIM_LOOPS) != 0, (clip->flags & MDXANIM_ADDITIVE) != 0, clip->numtracks, clip->numcurves, clip->numevents, clip->numsync, clip->root != NULL);
	for (int t = 0; t < clip->numtracks; ++t)
	{
		animxform_t a, b;
		MDXAnim_SampleTrack (clip, t, 0, &a);
		MDXAnim_SampleTrack (clip, t, clip->duration * 0.5f, &b);
		printf ("track %s parent %d flags %u mid %.5f %.5f %.5f %.5f pos %.4f %.4f %.4f scale %.4f\n", clip->tracks[t].name, clip->tracks[t].parent,
			clip->tracks[t].flags, b.rotation[0], b.rotation[1], b.rotation[2], b.rotation[3], b.position[0], b.position[1], b.position[2], b.scale);
		(void)a;
	}
	for (int c = 0; c < clip->numcurves; ++c)
		printf ("curve %s keys %u mid %.5f\n", clip->curves[c].name, clip->curves[c].numkeys, MDXAnim_SampleCurve (clip, c, clip->duration * 0.5f));
	for (int e = 0; e < clip->numevents; ++e)
		printf ("event %d %s %.4f %.4f\n", clip->events[e].kind, clip->events[e].name, clip->events[e].time, clip->events[e].duration);
	MDXAnim_Free (clip);
	return 0;
}

int main (int argc, char **argv)
{
	if (argc > 1)
	{
		int failed = 0;
		for (int i = 1; i < argc; ++i) failed |= describe (argv[i]);
		return failed;
	}
	test_read_and_sample ();
	test_refused ();
	test_poses ();
	test_masks ();
	printf ("animation clips and poses: all good\n");
	return 0;
}
