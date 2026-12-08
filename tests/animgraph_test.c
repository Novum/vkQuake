/* Quiver animation graphs: the compiler (graphs that compile and the line a broken one is broken on), the reader's
 * refusals, values, state machines and their transitions (conditions, blend times, global ones, minimum times, one
 * cut short, a snap), sync between blended clips, blendspace weights, and the tasks a graph's pose is made by (sample,
 * blend, mask, add, root motion). Clips are made in memory. No engine.
 * Given paths of .mdxgraph files, it compiles each and says what is in it (the tools' check). */
#undef NDEBUG
#include "animgraph.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- a skeleton and clips ---- */

enum
{
	J_ROOT,
	J_SPINE,
	J_ARM,
	J_HEAD,
	JOINTS
};
static const char  names[JOINTS][32] = {"root", "spine", "arm", "head"};
static const int   parents[JOINTS] = {-1, 0, 1, 1};
static animxform_t bind[JOINTS];

static animgraph_skeleton_t skeleton (void)
{
	for (int j = 0; j < JOINTS; ++j)
	{
		AnimXform_Identity (&bind[j]);
		bind[j].position[2] = (float)j; /* each joint a unit above its parent */
	}
	animgraph_skeleton_t sk = {JOINTS, names[0], sizeof (names[0]), parents, bind};
	return sk;
}

typedef struct
{
	const char *path;
	mdxanim_t	clip;
	mdxanim_track_t tracks[2];
	uint16_t	keys[64];
	mdxanim_event_t events[4];
	int			sync[4];
	float		root[64 * 7];
} test_clip_t;

static test_clip_t clips[16];
static int		   numclips;

/* A clip: the root's x goes from x0 to x1 over its length (frames at 10 a second); the arm is at arm_y if it has one;
 * sync markers at the times given; root motion forward at root_speed units a second if not 0. */
static mdxanim_t *make_clip (const char *path, float seconds, float x0, float x1, int loops, int additive, const float *sync_at, int numsync,
	float root_speed)
{
	test_clip_t *c = &clips[numclips++];
	memset (c, 0, sizeof (*c));
	c->path = path;
	mdxanim_t *m = &c->clip;
	snprintf (m->name, sizeof (m->name), "%s", path);
	m->rate = 10.0f;
	m->frames = (uint32_t)lrintf (seconds * 10.0f) + 1;
	assert (m->frames <= 64);
	m->duration = (float)(m->frames - 1) / m->rate;
	m->flags = (loops ? MDXANIM_LOOPS : 0) | (additive ? MDXANIM_ADDITIVE : 0);
	m->tracks = c->tracks;
	m->numtracks = additive ? 1 : 1;
	mdxanim_track_t *t = &c->tracks[0];
	if (additive)
	{
		/* the arm moved up one */
		snprintf (t->name, sizeof (t->name), "arm");
		t->rotation[3] = 1.0f;
		t->position_min[1] = 1.0f;
		t->scale_min = 1.0f;
		t->parent = -1;
	}
	else
	{
		snprintf (t->name, sizeof (t->name), "root");
		t->parent = -1;
		t->flags = MDXANIM_MOVES;
		t->rotation[3] = 1.0f;
		t->position_min[0] = x0 < x1 ? x0 : x1;
		t->position_range[0] = fabsf (x1 - x0);
		t->scale_min = 1.0f;
		t->offset = 0;
		m->stride = 3;
		for (uint32_t f = 0; f < m->frames; ++f)
		{
			const float u = m->frames > 1 ? (float)f / (float)(m->frames - 1) : 0.0f;
			const float frac = x0 < x1 ? u : 1.0f - u;
			c->keys[f * 3] = (uint16_t)lrintf (frac * 65535.0f);
		}
		m->keys = c->keys;
	}
	for (int s = 0; s < numsync; ++s)
	{
		c->events[s].kind = MDXANIM_EVENT_SYNC;
		snprintf (c->events[s].name, sizeof (c->events[s].name), "s%d", s);
		c->events[s].time = sync_at[s];
		c->sync[s] = s;
	}
	m->numevents = m->numsync = numsync;
	m->events = c->events;
	m->sync = c->sync;
	if (root_speed != 0.0f)
	{
		for (uint32_t f = 0; f < m->frames; ++f)
		{
			float *r = c->root + f * 7;
			r[0] = root_speed * (float)f / m->rate;
			r[6] = 1.0f;
		}
		m->root = c->root;
	}
	return m;
}

static const mdxanim_t *find_clip (void *context, const char *path)
{
	(void)context;
	for (int i = 0; i < numclips; ++i)
		if (!strcmp (clips[i].path, path)) return &clips[i].clip;
	return NULL;
}

static void make_clips (void)
{
	numclips = 0;
	const float walk_sync[2] = {0.0f, 0.5f}, run_sync[2] = {0.0f, 1.0f};
	make_clip ("zero", 1.0f, 0.0f, 0.0f, 1, 0, NULL, 0, 0.0f);
	make_clip ("ten", 1.0f, 10.0f, 10.0f, 1, 0, NULL, 0, 0.0f);
	make_clip ("ramp", 1.0f, 0.0f, 1.0f, 1, 0, NULL, 0, 0.0f);	 /* x is its time */
	make_clip ("walk", 1.0f, 0.0f, 1.0f, 1, 0, walk_sync, 2, 2.0f); /* two steps in a second, two units a second */
	make_clip ("run", 2.0f, 0.0f, 2.0f, 1, 0, run_sync, 2, 6.0f);	 /* two steps in two seconds (for the test) */
	make_clip ("wave", 1.0f, 0.0f, 0.0f, 1, 1, NULL, 0, 0.0f);	 /* additive: the arm up one */
	make_clip ("fwd", 1.0f, 1.0f, 1.0f, 1, 0, NULL, 0, 0.0f);
	make_clip ("back", 1.0f, -1.0f, -1.0f, 1, 0, NULL, 0, 0.0f);
	make_clip ("left", 1.0f, 2.0f, 2.0f, 1, 0, NULL, 0, 0.0f);
	make_clip ("right", 1.0f, 3.0f, 3.0f, 1, 0, NULL, 0, 0.0f);
	make_clip ("idle", 1.0f, 0.0f, 0.0f, 1, 0, NULL, 0, 0.0f);
}

/* ---- helpers ---- */

static int near (float a, float b, float eps)
{
	return fabsf (a - b) <= eps;
}

static animgraph_def_t *compile (const char *src)
{
	uint8_t *bytes;
	size_t	 size;
	char	 why[256];
	if (!AnimGraph_Compile (src, &bytes, &size, why, sizeof (why)))
	{
		fprintf (stderr, "compile failed: %s\n%s\n", why, src);
		assert (0);
	}
	animgraph_def_t *def = AnimGraph_Read (bytes, size, why, sizeof (why));
	if (!def) fprintf (stderr, "read failed: %s\n", why);
	assert (def);
	free (bytes);
	return def;
}

static void compile_fails (const char *src, const char *expect)
{
	uint8_t *bytes = NULL;
	size_t	 size = 0;
	char	 why[256] = "";
	const int ok = AnimGraph_Compile (src, &bytes, &size, why, sizeof (why));
	if (ok || !strstr (why, expect))
	{
		fprintf (stderr, "expected a failure with \"%s\", got %s \"%s\" from\n%s\n", expect, ok ? "success" : "failure", why, src);
		assert (0);
	}
	assert (!bytes);
}

static animgraph_t *instance (const animgraph_def_t *def)
{
	animgraph_skeleton_t sk = skeleton ();
	char				 why[256];
	animgraph_t			*g = AnimGraph_Create (def, &sk, find_clip, NULL, why, sizeof (why));
	if (!g) fprintf (stderr, "create failed: %s\n", why);
	assert (g);
	return g;
}

static void set (animgraph_t *g, const char *name, float x, float y, float z)
{
	const int p = AnimGraph_FindParam (AnimGraph_Def (g), name);
	assert (p >= 0);
	const float v[3] = {x, y, z};
	AnimGraph_SetParam (g, p, v);
}

/* the root's x after an update of dt */
static float step (animgraph_t *g, float dt, animxform_t *pose)
{
	AnimGraph_Update (g, dt, 0);
	AnimGraph_Execute (g, pose);
	return pose[J_ROOT].position[0];
}

/* ---- the compiler ---- */

static const char full_graph[] =
	"# everything the language has\n"
	"graph test\n"
	"param speed float 0\n"
	"param talking bool false\n"
	"param mood id \"calm\"\n"
	"param move vector 0 0 0\n"
	"param look target\n"
	"param hit bool\n"
	"mask upper \"spine+ head=0.5\"\n"
	"value moving = speed > 0.5 and not hit\n"
	"value calm = mood == \"calm\" || false\n"
	"value fast = clamp(speed * 2 - 1, 0, 1) + abs(-0) + min(1, max(0, len(move))) + yaw(move) / 180 + move.x\n"
	"pose stand = clip \"idle\" loop\n"
	"pose walking = blend1d speed { 0 stand  2 clip \"walk\"  6 (clip \"run\" rate 1.5) }\n"
	"pose strafe = blend2d move.x move.y { 1 0 clip \"fwd\"  -1 0 clip \"back\"  0 1 clip \"left\"  0 -1 clip \"right\"  0 0 stand } nosync\n"
	"pose gesture = layer walking (clip \"wave\") weight talking mask upper additive\n"
	"pose slow = timescale gesture 1 - fast * 0.5\n"
	"machine body {\n"
	"  state idle stand\n"
	"  state walk slow root drive\n"
	"  state strafing strafe root extract\n"
	"  state flinch (clip \"zero\" once) root ignore\n"
	"  transition idle -> walk when moving over 0.25 sync\n"
	"  transition walk -> idle when not moving over 0.3 smooth after 0.1\n"
	"  transition * -> flinch when hit over 0.05 match\n"
	"  transition flinch -> idle when not hit\n"
	"  start idle\n"
	"}\n"
	"machine outer { state only body  state other bind }\n"
	"output outer\n";

static void test_compiler (void)
{
	animgraph_def_t *d = compile (full_graph);
	assert (!strcmp (d->name, "test"));
	assert (d->numparams == 6);
	assert (d->params[AnimGraph_FindParam (d, "mood")].value[0] == (float)AnimGraph_Id ("calm"));
	assert (d->params[AnimGraph_FindParam (d, "move")].type == AG_PARAM_VECTOR);
	assert (d->nummachines == 2 && d->numstates == 6 && d->numtrans == 4);
	assert (d->nummasks == 1 && !strcmp (AnimGraph_String (d, d->masks[0].spec), "spine+ head=0.5"));
	/* the clips once each, the root the outer machine, global transitions from -1 */
	assert (d->numclips == 9);
	assert (d->poses[d->root].type == AG_P_MACHINE);
	int globals = 0;
	for (int t = 0; t < d->numtrans; ++t)
		globals += d->trans[t].from == -1;
	assert (globals == 1);
	/* a blendspace of five points is four triangles */
	int found2d = 0;
	for (int p = 0; p < d->numposes; ++p)
		if (d->poses[p].type == AG_P_BLEND2D)
		{
			found2d = 1;
			assert (d->poses[p].i[3] == 4);
			assert (d->poses[p].flags & AG_NOSYNC);
		}
	assert (found2d);
	animgraph_t *g = instance (d);
	char		 text[4096];
	AnimGraph_Update (g, 0.0f, 1);
	AnimGraph_Describe (g, text, sizeof (text));
	assert (strstr (text, "body") && strstr (text, "idle"));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* what is wrong, and on which line */
	compile_fails ("pose a = clip \"x\"\n", "no output");
	compile_fails ("pose a = clip \"x\"\noutput b\n", "line 2: b is not a pose");
	compile_fails ("param s float\npose a = blend1d s { 0 nothing }\noutput a\n", "line 2: nothing is not a pose");
	compile_fails ("pose a = blend1d speed { 0 bind }\noutput a\n", "line 1: speed is not a parameter");
	compile_fails ("param a float\nparam a bool\n", "line 2: a: there is a parameter");
	compile_fails ("pose a = bind\n\nmachine m { state x a\n transition x -> y\n }\noutput m\n", "line 4: machine m has no state y");
	compile_fails ("machine m { }\noutput m\n", "has no states");
	compile_fails ("pose a = layer bind bind mask nope\noutput a\n", "nope is not a mask");
	compile_fails ("param v vector\nvalue x = v + 1\n", "v is a vector");
	compile_fails ("param s float\npose b = blend2d s s { 0 0 bind  1 1 bind  2 2 bind }\noutput b\n", "on one line");
	compile_fails ("param s float\npose b = blend1d s { 0 bind 0 bind }\noutput b\n", "two inputs at 0");
	compile_fails ("pose a = clip \"x\" @\n", "line 1: what is '@'");
	compile_fails ("pose clip = bind\n", "a word of the language");
	compile_fails ("pose a = clip \"x\nuh\" output a", "a string with no end");
	compile_fails ("pose a = bind\nmachine m { state s a\n state s a }\noutput m\n", "two states called s");
	compile_fails ("pose a = bind\nmachine m { state s a\nstart t }\noutput m\n", "line 3: machine m has no state t");
	compile_fails ("pose a = bind\nmachine m { state s a root fly }\noutput m\n", "root ignore, extract or drive");
	compile_fails ("pose a = bind\nmachine m { state s a\nstate t m }\noutput m\n", "m is not a pose"); /* a machine inside itself */
	puts ("compiler: ok");
}

/* ---- the reader refuses what is broken ---- */

static uint8_t *chunk_body (uint8_t *bytes, size_t size, const char *kind, uint32_t *body_size)
{
	size_t at = 16;
	while (at + 8 <= size)
	{
		uint32_t len;
		memcpy (&len, bytes + at + 4, 4);
		if (!memcmp (bytes + at, kind, 4))
		{
			*body_size = len;
			return bytes + at + 8;
		}
		at += 8 + ((len + 3) & ~3u);
	}
	return NULL;
}

static void refused (const uint8_t *bytes, size_t size, const char *expect)
{
	char			 why[256] = "";
	animgraph_def_t *d = AnimGraph_Read (bytes, size, why, sizeof (why));
	if (d || !strstr (why, expect))
	{
		fprintf (stderr, "expected a refusal with \"%s\", got \"%s\"\n", expect, d ? "(read)" : why);
		assert (0);
	}
}

static void test_reader (void)
{
	uint8_t *bytes;
	size_t	 size;
	char	 why[256];
	assert (AnimGraph_Compile (full_graph, &bytes, &size, why, sizeof (why)));
	uint8_t *copy = malloc (size);
	uint32_t len;

	refused (bytes, 10, "");
	memcpy (copy, bytes, size);
	copy[0] = 'X';
	refused (copy, size, "");
	memcpy (copy, bytes, size);
	copy[4] = 99;
	refused (copy, size, "version");
	refused (bytes, size - 4, "");

	/* a pose node that plays a clip the graph has not got */
	memcpy (copy, bytes, size);
	uint8_t *pose = chunk_body (copy, size, "POSE", &len);
	assert (pose);
	uint32_t count;
	memcpy (&count, pose, 4);
	for (uint32_t p = 0; p < count; ++p)
	{
		agpose_t rec;
		memcpy (&rec, pose + 4 + p * sizeof (agpose_t), sizeof (rec));
		if (rec.type != AG_P_CLIP) continue;
		rec.i[0] = 1000;
		memcpy (pose + 4 + p * sizeof (agpose_t), &rec, sizeof (rec));
		break;
	}
	refused (copy, size, "");

	/* a transition to a state the machine has not got */
	memcpy (copy, bytes, size);
	uint8_t *tran = chunk_body (copy, size, "TRAN", &len);
	assert (tran);
	agtrans_t t0;
	memcpy (&t0, tran + 4, sizeof (t0));
	t0.to = 77;
	memcpy (tran + 4, &t0, sizeof (t0));
	refused (copy, size, "");

	/* a value reading one after it */
	memcpy (copy, bytes, size);
	uint8_t *valu = chunk_body (copy, size, "VALU", &len);
	assert (valu);
	memcpy (&count, valu, 4);
	for (uint32_t v = 0; v < count; ++v)
	{
		agvalue_t rec;
		memcpy (&rec, valu + 4 + v * sizeof (agvalue_t), sizeof (rec));
		if (rec.op != AG_V_ADD) continue;
		rec.a = (int32_t)count;
		memcpy (valu + 4 + v * sizeof (agvalue_t), &rec, sizeof (rec));
		break;
	}
	refused (copy, size, "");

	/* the same chunk twice */
	uint8_t *twice = malloc (size + 16);
	memcpy (twice, bytes, size);
	memcpy (twice + size, "GRPH", 4);
	const uint32_t eight = 8;
	memcpy (twice + size + 4, &eight, 4);
	memset (twice + size + 8, 0, 8);
	uint32_t chunks;
	memcpy (&chunks, twice + 8, 4);
	++chunks;
	memcpy (twice + 8, &chunks, 4);
	refused (twice, size + 16, "");
	free (twice);

	/* anything at all: a byte changed anywhere, or the file cut short, is refused or reads as a graph that runs */
	unsigned seed = 12345;
	for (int trial = 0; trial < 20000; ++trial)
	{
		memcpy (copy, bytes, size);
		seed = seed * 1103515245u + 12345u;
		const size_t at = 16 + (seed >> 8) % (size - 16);
		seed = seed * 1103515245u + 12345u;
		copy[at] = (uint8_t)(seed >> 16);
		if (trial & 1)
		{
			/* and a word set to something small, as indexes are */
			seed = seed * 1103515245u + 12345u;
			const size_t w = (16 + (seed >> 8) % (size - 20)) & ~(size_t)3;
			const uint32_t small = (seed >> 4) % 40 - 2;
			memcpy (copy + w, &small, 4);
		}
		const size_t cut = trial % 7 == 0 ? at : size;
		animgraph_def_t *d = AnimGraph_Read (copy, cut, why, sizeof (why));
		if (!d) continue;
		animgraph_skeleton_t sk = skeleton ();
		animgraph_t			*g = AnimGraph_Create (d, &sk, find_clip, NULL, why, sizeof (why));
		if (g)
		{
			animxform_t pose[JOINTS];
			for (int f = 0; f < 4; ++f)
			{
				AnimGraph_Update (g, 0.1f, 0);
				AnimGraph_Execute (g, pose);
			}
			char text[2048];
			AnimGraph_Describe (g, text, sizeof (text));
			AnimGraph_Destroy (g);
		}
		AnimGraph_FreeDef (d);
	}
	free (copy);
	free (bytes);
	puts ("reader: ok");
}

/* ---- values ---- */

static void test_values (void)
{
	/* a blend1d from 0 to 10 over clips at x 0 and 10 shows a value as the root's x */
	animgraph_def_t *d = compile ("param a float 2\nparam b bool\nparam v vector 3 4 0\nparam who id\n"
								  "value show = (a * 2 + 1) / 5 + (b and a > 1) * 3 + len(v) * (who == \"henry\") + -abs(0 - 0) + v.y * 0\n"
								  "pose p = blend1d show { 0 clip \"zero\"  10 clip \"ten\" }\noutput p\n");
	animgraph_t *g = instance (d);
	animxform_t	 pose[JOINTS];
	assert (near (step (g, 0.0f, pose), 1.0f, 1e-3f)); /* (2*2+1)/5 */
	set (g, "b", 1, 0, 0);
	assert (near (step (g, 0.0f, pose), 4.0f, 1e-3f));
	set (g, "who", (float)AnimGraph_Id ("henry"), 0, 0);
	assert (near (step (g, 0.0f, pose), 9.0f, 1e-3f));
	set (g, "a", 100, 0, 0);
	assert (near (step (g, 0.0f, pose), 10.0f, 1e-3f)); /* past the end: the last input */
	/* a bool is 0 or 1 whatever it is given */
	float v[3];
	set (g, "b", 5, 0, 0);
	AnimGraph_GetParam (g, AnimGraph_FindParam (d, "b"), v);
	assert (v[0] == 1.0f);
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);
	puts ("values: ok");
}

/* ---- state machines ---- */

static void test_transitions (void)
{
	animgraph_def_t *d = compile ("param speed float\nparam hit bool\n"
								  "machine m {\n"
								  "  state idle clip \"zero\"\n"
								  "  state go clip \"ten\"\n"
								  "  state flinch clip \"ramp\" once\n"
								  "  transition idle -> go when speed > 1 over 0.2\n"
								  "  transition go -> idle when speed < 1 over 0.4 after 0.5\n"
								  "  transition * -> flinch when hit over 0.1\n"
								  "  transition flinch -> idle when not hit over 0\n"
								  "}\noutput m\n");
	animgraph_t		  *g = instance (d);
	animxform_t		   pose[JOINTS];
	agmachine_status_t st;
	assert (near (step (g, 0.1f, pose), 0.0f, 1e-4f));
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 0 && st.from == -1);

	/* a condition starts a blend: halfway at half its time, there at its end */
	set (g, "speed", 2, 0, 0);
	step (g, 0.0f, pose); /* taken this update: no time in it yet */
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 1 && st.from == 0 && near (st.blend, 0.0f, 1e-4f));
	assert (near (step (g, 0.1f, pose), 5.0f, 1e-3f));
	assert (near (step (g, 0.1f, pose), 10.0f, 1e-3f));
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.from == -1 && near (st.blend, 1.0f, 1e-4f));

	/* "after": not back before half a second in go */
	set (g, "speed", 0, 0, 0);
	assert (near (step (g, 0.2f, pose), 10.0f, 1e-3f));
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 1);
	step (g, 0.2f, pose); /* 0.4 s in when it looked: not yet */
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 1);
	step (g, 0.0f, pose); /* 0.6 s in: back now */
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 0 && st.from == 1);

	/* cut short by a global transition: the new blend is from the pose last seen (cached), not from a state */
	step (g, 0.2f, pose); /* halfway back: x 5 */
	assert (near (pose[J_ROOT].position[0], 5.0f, 1e-3f));
	set (g, "hit", 1, 0, 0);
	step (g, 0.0f, pose);
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 2 && st.from == -2);
	const agtask_t *tasks;
	const int		numtasks = AnimGraph_Tasks (g, &tasks);
	int				cached = 0;
	for (int i = 0; i < numtasks; ++i)
		cached += tasks[i].type == AG_TASK_CACHED;
	assert (cached == 1);
	assert (near (pose[J_ROOT].position[0], 5.0f, 1e-3f)); /* no pop */
	/* halfway into the flinch: halfway from 5 toward the flinch's x (its time, 0.05) */
	const float x = step (g, 0.05f, pose);
	assert (near (x, (5.0f + 0.05f) * 0.5f, 1e-2f));

	/* a snap: the machine goes where the parameters put it at once, through as many transitions as it takes */
	set (g, "hit", 0, 0, 0);
	set (g, "speed", 3, 0, 0);
	AnimGraph_Reset (g);
	AnimGraph_Update (g, 0.5f, 1);
	AnimGraph_Execute (g, pose);
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 1 && st.from == -1);
	assert (near (pose[J_ROOT].position[0], 10.0f, 1e-4f));
	/* and the first update after a reset snaps by itself (a game loaded) */
	set (g, "speed", 0, 0, 0);
	set (g, "hit", 1, 0, 0);
	AnimGraph_Reset (g);
	AnimGraph_Update (g, 0.1f, 0);
	AnimGraph_Execute (g, pose);
	AnimGraph_MachineStatus (g, 0, &st);
	assert (st.state == 2 && st.from == -1);
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* smooth transitions ease */
	d = compile ("param go bool\nmachine m { state a clip \"zero\"  state b clip \"ten\"  transition a -> b when go over 1 smooth }\noutput m\n");
	g = instance (d);
	step (g, 0.0f, pose);
	set (g, "go", 1, 0, 0);
	step (g, 0.0f, pose);
	assert (near (step (g, 0.25f, pose), 10.0f * 0.25f * 0.25f * (3.0f - 0.5f), 1e-3f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* nested machines */
	d = compile ("param inner bool\nparam outer bool\n"
				 "machine in { state a clip \"zero\"  state b clip \"ten\"  transition a -> b when inner over 0 }\n"
				 "machine out { state x in  state y clip \"ramp\"  transition x -> y when outer over 0 }\noutput out\n");
	g = instance (d);
	assert (near (step (g, 0.1f, pose), 0.0f, 1e-4f));
	set (g, "inner", 1, 0, 0);
	assert (near (step (g, 0.1f, pose), 10.0f, 1e-4f));
	set (g, "outer", 1, 0, 0);
	assert (near (step (g, 0.1f, pose), 0.0f, 1e-4f)); /* the ramp from its start */
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);
	puts ("transitions: ok");
}

/* ---- sync ---- */

static void test_sync (void)
{
	/* walk is a second with markers at 0 and 0.5; run two seconds with markers at 0 and 1. Blended, the one with less
	 * weight keeps to the other's place between markers. */
	animgraph_def_t *d = compile ("param speed float\npose p = blend1d speed { 0 clip \"walk\"  1 clip \"run\" }\noutput p\n");
	animgraph_t		*g = instance (d);
	animxform_t		 pose[JOINTS];
	set (g, "speed", 0.25f, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.2f, pose); /* walk leads: at 0.2, 40% of its first step; run at 40% of its first: 0.4 */
	const agcontrib_t *c;
	int				   n = AnimGraph_Contributions (g, &c);
	assert (n == 2);
	float walk_t = -1, run_t = -1, walk_w = 0, run_w = 0;
	for (int i = 0; i < n; ++i)
		if (!strcmp (c[i].clip->name, "walk"))
			walk_t = c[i].to, walk_w = c[i].weight;
		else
			run_t = c[i].to, run_w = c[i].weight;
	assert (near (walk_t, 0.2f, 1e-4f) && near (run_t, 0.4f, 1e-3f));
	assert (near (walk_w, 0.75f, 1e-4f) && near (run_w, 0.25f, 1e-4f));
	/* run leads once it weighs more, and walk follows */
	set (g, "speed", 0.75f, 0, 0);
	step (g, 0.2f, pose); /* run moves on by 0.2: 0.6 (60% of its first step); walk to 0.3 */
	n = AnimGraph_Contributions (g, &c);
	for (int i = 0; i < n; ++i)
		if (!strcmp (c[i].clip->name, "walk"))
			walk_t = c[i].to;
		else
			run_t = c[i].to;
	assert (near (run_t, 0.6f, 1e-3f) && near (walk_t, 0.3f, 1e-3f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* nosync: each at its own pace */
	d = compile ("param speed float\npose p = blend1d speed { 0 clip \"walk\"  1 clip \"run\" } nosync\noutput p\n");
	g = instance (d);
	set (g, "speed", 0.25f, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.2f, pose);
	n = AnimGraph_Contributions (g, &c);
	for (int i = 0; i < n; ++i)
		if (!strcmp (c[i].clip->name, "run")) run_t = c[i].to;
	assert (near (run_t, 0.2f, 1e-4f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* a transition with sync starts the target at the source's place on the sync track */
	d = compile ("param go bool\nmachine m { state w clip \"walk\"  state r clip \"run\"  transition w -> r when go over 0.5 sync }\noutput m\n");
	g = instance (d);
	step (g, 0.0f, pose);
	step (g, 0.3f, pose); /* walk at 0.3: 60% into its second... no: 0.3 is 60% of the first step (0 to 0.5) */
	set (g, "go", 1, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.01f, pose); /* the target has weight once there is time in the blend */
	n = AnimGraph_Contributions (g, &c);
	run_t = -1;
	for (int i = 0; i < n; ++i)
		if (!strcmp (c[i].clip->name, "run")) run_t = c[i].to;
	assert (near (run_t, 0.62f, 1e-3f)); /* walk at 0.31: 62% of its first step */
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* match: the target starts at the source's fraction of its length */
	d = compile ("param go bool\nmachine m { state w clip \"ramp\"  state r clip \"run\"  transition w -> r when go over 0.5 match }\noutput m\n");
	g = instance (d);
	step (g, 0.0f, pose);
	step (g, 0.25f, pose);
	set (g, "go", 1, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.01f, pose);
	n = AnimGraph_Contributions (g, &c);
	run_t = -1;
	for (int i = 0; i < n; ++i)
		if (!strcmp (c[i].clip->name, "run")) run_t = c[i].to;
	assert (near (run_t, 0.51f, 1e-3f)); /* a quarter of two seconds, then at its own pace */
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);
	puts ("sync: ok");
}

/* ---- blendspaces ---- */

static void test_blendspace (void)
{
	animgraph_def_t *d = compile ("param move vector\n"
								  "pose p = blend2d move.x move.y { 1 0 clip \"fwd\"  -1 0 clip \"back\"  0 1 clip \"left\"  0 -1 clip \"right\"  0 0 clip \"idle\" }\n"
								  "output p\n");
	const agpose_t *p = &d->poses[d->root];
	assert (p->type == AG_P_BLEND2D && p->numkids == 5 && p->i[3] == 4);
	const agkid_t *kids = d->kids + p->first_kid;
	const int32_t *tris = d->tris + p->i[2];
	struct
	{
		float at[2];
		float expect[5]; /* by the kids' places as written */
	} cases[] = {
		{{0.0f, 0.0f}, {0, 0, 0, 0, 1}},
		{{1.0f, 0.0f}, {1, 0, 0, 0, 0}},
		{{0.5f, 0.0f}, {0.5f, 0, 0, 0, 0.5f}},
		{{0.25f, 0.25f}, {0.25f, 0, 0.25f, 0, 0.5f}},
		{{-0.5f, -0.5f}, {0, 0.5f, 0, 0.5f, 0}},
		{{3.0f, 0.0f}, {1, 0, 0, 0, 0}},	 /* past the edge: the nearest point on it */
		{{1.0f, 1.0f}, {0.5f, 0, 0.5f, 0, 0}}, /* outside, nearest the middle of an edge */
	};
	for (size_t c = 0; c < sizeof (cases) / sizeof (cases[0]); ++c)
	{
		int	  kid[3];
		float w[3], got[5] = {0};
		assert (AnimGraph_BlendspaceWeights (kids, tris, p->i[3], cases[c].at, kid, w));
		float sum = 0;
		for (int k = 0; k < 3; ++k)
		{
			got[kid[k]] += w[k];
			sum += w[k];
		}
		assert (near (sum, 1.0f, 1e-4f));
		for (int k = 0; k < 5; ++k)
		{
			/* the kids are in the order written */
			const float want[2] = {kids[k].x, kids[k].y};
			(void)want;
			if (!near (got[k], cases[c].expect[k], 1e-3f))
			{
				fprintf (stderr, "blendspace at %g %g: kid %d weighs %g, not %g\n", cases[c].at[0], cases[c].at[1], k, got[k], cases[c].expect[k]);
				assert (0);
			}
		}
	}
	/* in the graph: the root's x is the clips' xs weighed (fwd 1, back -1, left 2, right 3, idle 0) */
	animgraph_t *g = instance (d);
	animxform_t	 pose[JOINTS];
	set (g, "move", 0.25f, 0.25f, 0);
	assert (near (step (g, 0.1f, pose), 0.25f * 1 + 0.25f * 2, 1e-3f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);
	puts ("blendspace: ok");
}

/* ---- tasks ---- */

static void test_tasks (void)
{
	/* an additive layer under a mask: the arm (a child of spine) moves, the root stays */
	animgraph_def_t *d = compile ("param w float 1\nmask arms \"arm\"\nmask none \"head\"\n"
								  "pose a = layer (clip \"ten\") (clip \"wave\") weight w mask arms additive\n"
								  "pose b = layer a (clip \"wave\") weight w mask none additive\n"
								  "output b\n");
	animgraph_t *g = instance (d);
	animxform_t	 pose[JOINTS];
	step (g, 0.1f, pose);
	assert (near (pose[J_ROOT].position[0], 10.0f, 1e-4f));
	assert (near (pose[J_ARM].position[1], 1.0f, 1e-4f) && near (pose[J_ARM].position[2], 2.0f, 1e-4f));
	assert (near (pose[J_HEAD].position[1], 0.0f, 1e-4f));
	set (g, "w", 0.5f, 0, 0);
	step (g, 0.1f, pose);
	assert (near (pose[J_ARM].position[1], 0.5f, 1e-4f));
	const agtask_t *t;
	int				n = AnimGraph_Tasks (g, &t);
	int				counts[AG_TASK_TYPES] = {0};
	for (int i = 0; i < n; ++i)
		++counts[t[i].type];
	assert (counts[AG_TASK_SAMPLE] == 3 && counts[AG_TASK_ADD] == 2);
	/* weight 0: the layer is not sampled at all */
	set (g, "w", 0, 0, 0);
	step (g, 0.1f, pose);
	n = AnimGraph_Tasks (g, &t);
	assert (n == 1 && t[0].type == AG_TASK_SAMPLE);
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* a masked (not additive) layer: the spine's children take the layer, half on the head */
	d = compile ("mask upper \"spine+ head=0.5\"\npose a = layer (clip \"zero\") (clip \"ten\") mask upper\noutput a\n");
	g = instance (d);
	step (g, 0.1f, pose);
	n = AnimGraph_Tasks (g, &t);
	assert (t[n - 1].type == AG_TASK_MASK);
	assert (near (pose[J_ROOT].position[0], 0.0f, 1e-4f)); /* the root is not in the mask; the clips move only it */
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* a plain blend of two poses */
	d = compile ("param x float\npose a = layer (clip \"zero\") (clip \"ten\") weight x\noutput a\n");
	g = instance (d);
	set (g, "x", 0.3f, 0, 0);
	assert (near (step (g, 0.1f, pose), 3.0f, 1e-3f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* root motion by the state's mode: drive and extract pass it on, ignore drops it; blended by weight */
	d = compile ("param mode float\n"
				 "machine m { state d clip \"walk\" root drive  state e clip \"walk\" root extract  state i clip \"walk\" root ignore\n"
				 "  state r clip \"run\" root drive\n"
				 "  transition * -> d when mode == 0 over 0\n  transition * -> e when mode == 1 over 0\n  transition * -> i when mode == 2 over 0\n"
				 "  transition * -> r when mode == 3 over 1 }\noutput m\n");
	g = instance (d);
	animxform_t	  delta;
	agroot_mode_t mode;
	step (g, 0.0f, pose);
	step (g, 0.2f, pose);
	AnimGraph_Root (g, &delta, &mode);
	assert (mode == AG_ROOT_DRIVE && near (delta.position[0], 0.4f, 1e-3f));
	/* round the end of a loop: 0.2 to 0.1 is 0.9 of a second, 1.8 units */
	step (g, 0.7f, pose);
	step (g, 0.2f, pose);
	AnimGraph_Root (g, &delta, &mode);
	assert (near (delta.position[0], 0.4f, 1e-3f));
	set (g, "mode", 1, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.1f, pose);
	AnimGraph_Root (g, &delta, &mode);
	assert (mode == AG_ROOT_EXTRACT && near (delta.position[0], 0.2f, 1e-3f));
	set (g, "mode", 2, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.1f, pose);
	AnimGraph_Root (g, &delta, &mode);
	assert (mode == AG_ROOT_IGNORE && near (delta.position[0], 0.0f, 1e-6f));
	/* ignore toward drive over a second: halfway, half the run's motion (0.1 s of run, 0.6 units, by 0.5... the
	 * run is synced off by default only in blends; in a transition it plays at its own pace) */
	set (g, "mode", 3, 0, 0);
	step (g, 0.0f, pose);
	step (g, 0.5f, pose);
	AnimGraph_Root (g, &delta, &mode);
	assert (mode == AG_ROOT_DRIVE || mode == AG_ROOT_IGNORE);
	assert (near (delta.position[0], 0.5f * 6.0f * 0.5f, 1e-2f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* a pose used in two places moves on once an update */
	d = compile ("pose s = clip \"ramp\"\npose p = layer s s weight 0.5\noutput p\n");
	g = instance (d);
	step (g, 0.0f, pose);
	assert (near (step (g, 0.2f, pose), 0.2f, 1e-3f));
	assert (near (step (g, 0.2f, pose), 0.4f, 1e-3f));
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* timescale */
	d = compile ("param r float 0.5\npose a = timescale (clip \"ramp\") r\noutput a\n");
	g = instance (d);
	step (g, 0.0f, pose);
	assert (near (step (g, 0.4f, pose), 0.2f, 1e-3f));
	set (g, "r", 0, 0, 0);
	assert (near (step (g, 0.4f, pose), 0.2f, 1e-3f)); /* held */
	AnimGraph_Destroy (g);
	AnimGraph_FreeDef (d);

	/* a clip the graph cannot find plays as the bind pose, with a warning, not a failure */
	d = compile ("pose a = clip \"missing\"\noutput a\n");
	animgraph_skeleton_t sk = skeleton ();
	char				 why[256];
	g = AnimGraph_Create (d, &sk, find_clip, NULL, why, sizeof (why));
	assert (g && strstr (why, "missing"));
	step (g, 0.1f, pose);
	assert (near (pose[J_SPINE].position[2], 1.0f, 1e-6f));
	AnimGraph_Destroy (g);
	/* a mask naming a joint the skeleton has not got is a failure */
	AnimGraph_FreeDef (d);
	d = compile ("mask m \"tail\"\npose a = layer bind bind mask m\noutput a\n");
	assert (!AnimGraph_Create (d, &sk, find_clip, NULL, why, sizeof (why)) && strstr (why, "tail"));
	AnimGraph_FreeDef (d);
	puts ("tasks: ok");
}

static int compile_files (int argc, char **argv)
{
	int bad = 0;
	for (int i = 1; i < argc; ++i)
	{
		FILE *f = fopen (argv[i], "rb");
		if (!f)
		{
			fprintf (stderr, "%s: cannot open\n", argv[i]);
			bad = 1;
			continue;
		}
		fseek (f, 0, SEEK_END);
		const long size = ftell (f);
		fseek (f, 0, SEEK_SET);
		char *text = calloc (1, (size_t)size + 1);
		if (fread (text, 1, (size_t)size, f) != (size_t)size) bad = 1;
		fclose (f);
		uint8_t *bytes;
		size_t	 n;
		char	 why[256];
		if (!AnimGraph_Compile (text, &bytes, &n, why, sizeof (why)))
		{
			fprintf (stderr, "%s:%s\n", argv[i], why + 4);
			bad = 1;
		}
		else
		{
			animgraph_def_t *d = AnimGraph_Read (bytes, n, why, sizeof (why));
			printf ("%s: graph %s, %d params, %d values, %d poses, %d clips, %d machines, %d states, %d transitions, %zu bytes\n", argv[i], d->name,
				d->numparams, d->numvalues, d->numposes, d->numclips, d->nummachines, d->numstates, d->numtrans, n);
			AnimGraph_FreeDef (d);
			free (bytes);
		}
		free (text);
	}
	return bad;
}

int main (int argc, char **argv)
{
	if (argc > 1) return compile_files (argc, argv);
	make_clips ();
	test_compiler ();
	test_reader ();
	test_values ();
	test_transitions ();
	test_sync ();
	test_blendspace ();
	test_tasks ();
	puts ("animation graphs: all ok");
	return 0;
}
