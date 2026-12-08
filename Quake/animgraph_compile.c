/*
Copyright (C) 2026 Quiver contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.
*/
/* The animation graph compiler: a graph's text (.mdxgraph) to a definition's bytes (.mdxgraphc). The same code is
 * in the engine (graphs compiled as they are loaded), the animgraph_compile tool and the tests. The language is in
 * docs/animgraph.md. No engine dependencies. */

#include "animgraph.h"

#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MOST 4096 /* of each kind of thing in a graph */

typedef enum
{
	T_END,
	T_NAME,
	T_NUMBER,
	T_STRING,
	T_SYMBOL
} token_kind_t;

typedef struct
{
	token_kind_t kind;
	char		 text[256];
	double		 number;
	int			 line;
} token_t;

typedef struct
{
	char	 name[ANIMGRAPH_NAME];
	int		 index;
} symbol_t;

typedef struct
{
	char	from[ANIMGRAPH_NAME], to[ANIMGRAPH_NAME]; /* from "*": any */
	int		condition;
	float	duration, after;
	uint32_t flags;
	int		line;
} pending_trans_t;

typedef struct
{
	const char *src;
	size_t		at;
	int			line;
	token_t		tok, next;
	int			blame; /* the line an error is on, if not the token's */
	char	   *error;
	size_t		error_size;
	jmp_buf		fail;

	/* strings */
	char  *strs;
	size_t strs_size, strs_cap;

	char	   name[ANIMGRAPH_NAME];
	int		   root;
	agparam_t  params[256];
	char	   param_names[256][ANIMGRAPH_NAME];
	int		   param_value[256][3]; /* the value node reading each component, made once */
	int		   numparams;
	agvalue_t *values;
	int		   numvalues;
	symbol_t  *named_values;
	int		   numnamed;
	agpose_t  *poses;
	int		   numposes;
	symbol_t  *pose_names;
	int		   numposenames;
	agkid_t	  *kids;
	int		   numkids;
	int32_t	  *tris;
	int		   numtris;
	char	 (*clips)[256];
	int		   numclips;
	agmask_t   masks[256];
	char	   mask_names[256][ANIMGRAPH_NAME];
	int		   nummasks;
	agmachine_t machines[256];
	int		   nummachines;
	agstate_t *states;
	int		   numstates;
	agtrans_t *trans;
	int		   numtrans;
	int		   anonymous;
} compiler_t;

static void Error (compiler_t *c, const char *format, ...)
{
	char	what[256];
	va_list args;
	va_start (args, format);
	vsnprintf (what, sizeof (what), format, args);
	va_end (args);
	if (c->error && c->error_size) snprintf (c->error, c->error_size, "line %d: %s", c->blame > 0 ? c->blame : c->tok.line, what);
	longjmp (c->fail, 1);
}

static uint32_t String (compiler_t *c, const char *s)
{
	/* the same string once */
	for (size_t at = 0; at < c->strs_size; at += strlen (c->strs + at) + 1)
		if (!strcmp (c->strs + at, s)) return (uint32_t)at;
	const size_t len = strlen (s) + 1;
	if (c->strs_size + len > c->strs_cap)
	{
		size_t cap = c->strs_cap ? c->strs_cap * 2 : 1024;
		while (cap < c->strs_size + len)
			cap *= 2;
		char *grown = realloc (c->strs, cap);
		if (!grown) Error (c, "out of memory");
		c->strs = grown;
		c->strs_cap = cap;
	}
	memcpy (c->strs + c->strs_size, s, len);
	c->strs_size += len;
	return (uint32_t)(c->strs_size - len);
}

typedef struct
{
	uint8_t *data;
	size_t	 size, cap;
	int		 chunks;
} out_t;

/* ---- tokens ---- */

static void Lex (compiler_t *c, token_t *t)
{
	const char *s = c->src;
	for (;;)
	{
		while (s[c->at] && isspace ((unsigned char)s[c->at]))
		{
			if (s[c->at] == '\n') ++c->line;
			++c->at;
		}
		if (s[c->at] == '#' || (s[c->at] == '/' && s[c->at + 1] == '/'))
		{
			while (s[c->at] && s[c->at] != '\n')
				++c->at;
			continue;
		}
		break;
	}
	memset (t, 0, sizeof (*t));
	t->line = c->line;
	const char ch = s[c->at];
	if (!ch)
	{
		t->kind = T_END;
		return;
	}
	if (isalpha ((unsigned char)ch) || ch == '_')
	{
		size_t n = 0;
		while (isalnum ((unsigned char)s[c->at]) || s[c->at] == '_' || s[c->at] == '.')
		{
			if (n + 1 < sizeof (t->text)) t->text[n++] = s[c->at];
			++c->at;
		}
		t->kind = T_NAME;
		return;
	}
	if (isdigit ((unsigned char)ch) || (ch == '.' && isdigit ((unsigned char)s[c->at + 1])))
	{
		char *end;
		t->number = strtod (s + c->at, &end);
		size_t n = (size_t)(end - (s + c->at));
		if (n >= sizeof (t->text)) n = sizeof (t->text) - 1;
		memcpy (t->text, s + c->at, n);
		c->at += (size_t)(end - (s + c->at));
		t->kind = T_NUMBER;
		return;
	}
	if (ch == '"')
	{
		size_t n = 0;
		++c->at;
		while (s[c->at] && s[c->at] != '"' && s[c->at] != '\n')
		{
			if (n + 1 < sizeof (t->text)) t->text[n++] = s[c->at];
			++c->at;
		}
		if (s[c->at] != '"')
		{
			c->tok.line = c->line;
			Error (c, "a string with no end");
		}
		++c->at;
		t->kind = T_STRING;
		return;
	}
	static const char *two[] = {"->", "<=", ">=", "==", "!=", "&&", "||"};
	for (size_t i = 0; i < sizeof (two) / sizeof (two[0]); ++i)
		if (s[c->at] == two[i][0] && s[c->at + 1] == two[i][1])
		{
			memcpy (t->text, two[i], 2);
			c->at += 2;
			t->kind = T_SYMBOL;
			return;
		}
	if (strchr ("{}()[],;=<>+-*/!", ch))
	{
		t->text[0] = ch;
		++c->at;
		t->kind = T_SYMBOL;
		return;
	}
	c->tok.line = c->line;
	Error (c, "what is '%c'?", ch);
}

static void Advance (compiler_t *c)
{
	c->tok = c->next;
	Lex (c, &c->next);
}

static int Is (const compiler_t *c, const char *text)
{
	return (c->tok.kind == T_NAME || c->tok.kind == T_SYMBOL) && !strcmp (c->tok.text, text);
}

static int Accept (compiler_t *c, const char *text)
{
	if (!Is (c, text)) return 0;
	Advance (c);
	return 1;
}

static void Expect (compiler_t *c, const char *text)
{
	if (!Accept (c, text)) Error (c, "'%s' expected, not '%s'", text, c->tok.kind == T_END ? "the end" : c->tok.text);
}

static void Name (compiler_t *c, char *out)
{
	if (c->tok.kind != T_NAME) Error (c, "a name expected, not '%s'", c->tok.kind == T_END ? "the end" : c->tok.text);
	if (strlen (c->tok.text) >= ANIMGRAPH_NAME) Error (c, "%s: names are at most %d characters", c->tok.text, ANIMGRAPH_NAME - 1);
	strcpy (out, c->tok.text);
	Advance (c);
}

static double Number (compiler_t *c)
{
	const int negative = Accept (c, "-");
	if (c->tok.kind != T_NUMBER) Error (c, "a number expected, not '%s'", c->tok.kind == T_END ? "the end" : c->tok.text);
	const double v = c->tok.number;
	Advance (c);
	return negative ? -v : v;
}

static const char *Reserved[] = {"graph", "param", "mask", "value", "pose", "machine", "state", "transition", "output", "start",
	"clip", "blend1d", "blend2d", "layer", "timescale", "bind", "and", "or", "not", "true", "false", NULL};

static void Fresh (compiler_t *c, const char *name)
{
	for (int i = 0; Reserved[i]; ++i)
		if (!strcmp (name, Reserved[i])) Error (c, "%s is a word of the language, not a name", name);
	for (int i = 0; i < c->numparams; ++i)
		if (!strcmp (c->param_names[i], name)) Error (c, "%s: there is a parameter of that name", name);
	for (int i = 0; i < c->numnamed; ++i)
		if (!strcmp (c->named_values[i].name, name)) Error (c, "%s: there is a value of that name", name);
	for (int i = 0; i < c->numposenames; ++i)
		if (!strcmp (c->pose_names[i].name, name)) Error (c, "%s: there is a pose of that name", name);
	for (int i = 0; i < c->nummasks; ++i)
		if (!strcmp (c->mask_names[i], name)) Error (c, "%s: there is a mask of that name", name);
}

/* ---- values ---- */

static int AddValue (compiler_t *c, agvalue_op_t op, int a, int b, int cc, float k)
{
	if (c->numvalues >= MOST) Error (c, "too many values");
	agvalue_t *v = &c->values[c->numvalues];
	v->op = op;
	v->a = a;
	v->b = b;
	v->c = cc;
	v->k = k;
	return c->numvalues++;
}

static int FindParam (const compiler_t *c, const char *name)
{
	for (int i = 0; i < c->numparams; ++i)
		if (!strcmp (c->param_names[i], name)) return i;
	return -1;
}

static int IsVector (const compiler_t *c, int p)
{
	return c->params[p].type == AG_PARAM_VECTOR || c->params[p].type == AG_PARAM_TARGET;
}

static int ParamValue (compiler_t *c, int p, int component)
{
	if (c->param_value[p][component] < 0) c->param_value[p][component] = AddValue (c, AG_V_PARAM, p, component, -1, 0.0f);
	return c->param_value[p][component];
}

static int Expr (compiler_t *c);

static int VectorArg (compiler_t *c, const char *fn)
{
	char name[ANIMGRAPH_NAME];
	Expect (c, "(");
	const int name_line = c->tok.line;
	Name (c, name);
	c->blame = name_line;
	const int p = FindParam (c, name);
	if (p < 0 || !IsVector (c, p)) Error (c, "%s() takes a vector or target parameter; %s is not one", fn, name);
	c->blame = 0;
	Expect (c, ")");
	return p;
}

static int Primary (compiler_t *c)
{
	if (c->tok.kind == T_NUMBER)
	{
		const float v = (float)c->tok.number;
		Advance (c);
		return AddValue (c, AG_V_CONST, -1, -1, -1, v);
	}
	if (c->tok.kind == T_STRING)
	{
		const uint32_t id = AnimGraph_Id (c->tok.text);
		Advance (c);
		return AddValue (c, AG_V_CONST, -1, -1, -1, (float)id);
	}
	if (Accept (c, "("))
	{
		const int v = Expr (c);
		Expect (c, ")");
		return v;
	}
	if (c->tok.kind != T_NAME) Error (c, "a value expected, not '%s'", c->tok.kind == T_END ? "the end" : c->tok.text);
	char name[256];
	strcpy (name, c->tok.text);
	const int name_line = c->tok.line;
	Advance (c);
	if (!strcmp (name, "true")) return AddValue (c, AG_V_CONST, -1, -1, -1, 1.0f);
	if (!strcmp (name, "false")) return AddValue (c, AG_V_CONST, -1, -1, -1, 0.0f);
	if (!strcmp (name, "len")) return AddValue (c, AG_V_LEN, VectorArg (c, "len"), 0, -1, 0.0f);
	if (!strcmp (name, "yaw")) return AddValue (c, AG_V_YAW, VectorArg (c, "yaw"), 0, -1, 0.0f);
	static const struct
	{
		const char	*name;
		agvalue_op_t op;
		int			 args;
	} fns[] = {{"abs", AG_V_ABS, 1}, {"min", AG_V_MIN, 2}, {"max", AG_V_MAX, 2}, {"clamp", AG_V_CLAMP, 3}};
	for (size_t f = 0; f < sizeof (fns) / sizeof (fns[0]); ++f)
		if (!strcmp (name, fns[f].name))
		{
			int in[3] = {-1, -1, -1};
			Expect (c, "(");
			for (int k = 0; k < fns[f].args; ++k)
			{
				if (k) Expect (c, ",");
				in[k] = Expr (c);
			}
			Expect (c, ")");
			return AddValue (c, fns[f].op, in[0], in[1], in[2], 0.0f);
		}
	for (int i = c->numnamed - 1; i >= 0; --i)
		if (!strcmp (c->named_values[i].name, name)) return c->named_values[i].index;
	int p = FindParam (c, name);
	if (p >= 0)
	{
		c->blame = name_line;
		if (IsVector (c, p)) Error (c, "%s is a vector: say %s.x, %s.y, len(%s) or yaw(%s)", name, name, name, name, name);
		c->blame = 0;
		return ParamValue (c, p, 0);
	}
	/* a vector's component: move.x */
	char *dot = strrchr (name, '.');
	if (dot && dot[1] && !dot[2] && strchr ("xyz", dot[1]))
	{
		*dot = 0;
		p = FindParam (c, name);
		if (p >= 0 && IsVector (c, p)) return ParamValue (c, p, dot[1] - 'x');
		*dot = '.';
	}
	c->blame = name_line;
	Error (c, "%s is not a parameter or a value", name);
	return -1;
}

static int Unary (compiler_t *c)
{
	if (Accept (c, "-")) return AddValue (c, AG_V_NEG, Unary (c), -1, -1, 0.0f);
	if (Accept (c, "!") || Accept (c, "not")) return AddValue (c, AG_V_NOT, Unary (c), -1, -1, 0.0f);
	return Primary (c);
}

static int Product (compiler_t *c)
{
	int v = Unary (c);
	for (;;)
		if (Accept (c, "*"))
			v = AddValue (c, AG_V_MUL, v, Unary (c), -1, 0.0f);
		else if (Accept (c, "/"))
			v = AddValue (c, AG_V_DIV, v, Unary (c), -1, 0.0f);
		else
			return v;
}

static int Sum (compiler_t *c)
{
	int v = Product (c);
	for (;;)
		if (Accept (c, "+"))
			v = AddValue (c, AG_V_ADD, v, Product (c), -1, 0.0f);
		else if (Accept (c, "-"))
			v = AddValue (c, AG_V_SUB, v, Product (c), -1, 0.0f);
		else
			return v;
}

static int Comparison (compiler_t *c)
{
	const int v = Sum (c);
	static const struct
	{
		const char	*text;
		agvalue_op_t op;
	} ops[] = {{"<", AG_V_LT}, {"<=", AG_V_LE}, {">", AG_V_GT}, {">=", AG_V_GE}, {"==", AG_V_EQ}, {"!=", AG_V_NE}};
	for (size_t i = 0; i < sizeof (ops) / sizeof (ops[0]); ++i)
		if (Accept (c, ops[i].text)) return AddValue (c, ops[i].op, v, Sum (c), -1, 0.0f);
	return v;
}

static int Conjunction (compiler_t *c)
{
	int v = Comparison (c);
	while (Accept (c, "and") || Accept (c, "&&"))
		v = AddValue (c, AG_V_AND, v, Comparison (c), -1, 0.0f);
	return v;
}

static int Expr (compiler_t *c)
{
	int v = Conjunction (c);
	while (Accept (c, "or") || Accept (c, "||"))
		v = AddValue (c, AG_V_OR, v, Conjunction (c), -1, 0.0f);
	return v;
}

/* ---- poses ---- */

static int AddPose (compiler_t *c, agpose_type_t type, const char *name)
{
	if (c->numposes >= MOST) Error (c, "too many pose nodes");
	char anon[ANIMGRAPH_NAME];
	if (!name)
	{
		snprintf (anon, sizeof (anon), "_%d", ++c->anonymous);
		name = anon;
	}
	agpose_t *p = &c->poses[c->numposes];
	memset (p, 0, sizeof (*p));
	p->type = type;
	p->name = String (c, name);
	p->i[0] = p->i[1] = p->i[2] = p->i[3] = -1;
	p->f[0] = 1.0f;
	p->first_kid = (uint32_t)c->numkids;
	return c->numposes++;
}

static void Rename (compiler_t *c, int pose, const char *name)
{
	c->poses[pose].name = String (c, name);
}

static int AddKid (compiler_t *c, int node, float x, float y)
{
	if (c->numkids >= MOST) Error (c, "too many blend inputs");
	c->kids[c->numkids].node = node;
	c->kids[c->numkids].x = x;
	c->kids[c->numkids].y = y;
	return c->numkids++;
}

static int PoseExpr (compiler_t *c, const char *name);

static int FindPose (const compiler_t *c, const char *name)
{
	for (int i = c->numposenames - 1; i >= 0; --i)
		if (!strcmp (c->pose_names[i].name, name)) return c->pose_names[i].index;
	return -1;
}

static int PoseRef (compiler_t *c)
{
	if (Accept (c, "("))
	{
		const int p = PoseExpr (c, NULL);
		Expect (c, ")");
		return p;
	}
	if (Is (c, "clip") || Is (c, "bind") || Is (c, "blend1d") || Is (c, "blend2d") || Is (c, "layer") || Is (c, "timescale")) return PoseExpr (c, NULL);
	char	  name[ANIMGRAPH_NAME];
	const int name_line = c->tok.line;
	Name (c, name);
	const int p = FindPose (c, name);
	if (p < 0) c->blame = name_line;
	if (p < 0) Error (c, "%s is not a pose or machine (defined before it is used)", name);
	return p;
}

static int Clip (compiler_t *c, const char *path)
{
	for (int i = 0; i < c->numclips; ++i)
		if (!strcmp (c->clips[i], path)) return i;
	if (c->numclips >= MOST) Error (c, "too many clips");
	snprintf (c->clips[c->numclips], sizeof (c->clips[0]), "%s", path);
	return c->numclips++;
}

/* Delaunay triangles of a blendspace's points (Bowyer-Watson; a blendspace has a handful of points) */
static int Triangulate (compiler_t *c, const agkid_t *kids, int n, int32_t *out, int most)
{
	typedef struct
	{
		int	  v[3];
		float cx, cy, r2;
	} tri_t;
	float px[64 + 3], py[64 + 3];
	if (n > 64) Error (c, "a blendspace has at most 64 points");
	float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
	for (int i = 0; i < n; ++i)
	{
		px[i] = kids[i].x;
		py[i] = kids[i].y;
		minx = fminf (minx, px[i]);
		maxx = fmaxf (maxx, px[i]);
		miny = fminf (miny, py[i]);
		maxy = fmaxf (maxy, py[i]);
		for (int j = 0; j < i; ++j)
			if (fabsf (px[i] - px[j]) < 1e-6f && fabsf (py[i] - py[j]) < 1e-6f) Error (c, "a blendspace has two inputs at %g %g", px[i], py[i]);
	}
	const float span = fmaxf (maxx - minx, maxy - miny) + 1.0f, mx = (minx + maxx) * 0.5f, my = (miny + maxy) * 0.5f;
	px[n] = mx - 20.0f * span;
	py[n] = my - span;
	px[n + 1] = mx;
	py[n + 1] = my + 20.0f * span;
	px[n + 2] = mx + 20.0f * span;
	py[n + 2] = my - span;
	tri_t tris[512];
	int	  count = 0;
#define CIRCLE(t)                                                                                                         \
	do                                                                                                                    \
	{                                                                                                                     \
		const float ax = px[(t).v[0]], ay = py[(t).v[0]], bx = px[(t).v[1]], by = py[(t).v[1]], qx = px[(t).v[2]], qy = py[(t).v[2]]; \
		const float d = 2.0f * (ax * (by - qy) + bx * (qy - ay) + qx * (ay - by));                                       \
		const float a2 = ax * ax + ay * ay, b2 = bx * bx + by * by, c2 = qx * qx + qy * qy;                              \
		(t).cx = d != 0.0f ? (a2 * (by - qy) + b2 * (qy - ay) + c2 * (ay - by)) / d : 0.0f;                              \
		(t).cy = d != 0.0f ? (a2 * (qx - bx) + b2 * (ax - qx) + c2 * (bx - ax)) / d : 0.0f;                              \
		(t).r2 = d != 0.0f ? ((ax - (t).cx) * (ax - (t).cx) + (ay - (t).cy) * (ay - (t).cy)) : 1e30f;                     \
	} while (0)
	tris[0].v[0] = n;
	tris[0].v[1] = n + 1;
	tris[0].v[2] = n + 2;
	CIRCLE (tris[0]);
	count = 1;
	for (int i = 0; i < n; ++i)
	{
		int edges[1536][2], numedges = 0;
		for (int t = 0; t < count;)
		{
			const float dx = px[i] - tris[t].cx, dy = py[i] - tris[t].cy;
			if (dx * dx + dy * dy <= tris[t].r2 * (1.0f + 1e-6f))
			{
				for (int e = 0; e < 3; ++e)
				{
					const int a = tris[t].v[e], b = tris[t].v[(e + 1) % 3];
					int		  shared = -1;
					for (int k = 0; k < numedges; ++k)
						if ((edges[k][0] == b && edges[k][1] == a) || (edges[k][0] == a && edges[k][1] == b)) shared = k;
					if (shared >= 0)
						edges[shared][0] = edges[shared][1] = -1;
					else if (numedges < 1536)
					{
						edges[numedges][0] = a;
						edges[numedges][1] = b;
						++numedges;
					}
				}
				tris[t] = tris[--count];
			}
			else
				++t;
		}
		for (int k = 0; k < numedges; ++k)
		{
			if (edges[k][0] < 0) continue;
			if (count >= 512) Error (c, "a blendspace too big to cut into triangles");
			tris[count].v[0] = edges[k][0];
			tris[count].v[1] = edges[k][1];
			tris[count].v[2] = i;
			CIRCLE (tris[count]);
			++count;
		}
	}
#undef CIRCLE
	int written = 0;
	for (int t = 0; t < count; ++t)
	{
		if (tris[t].v[0] >= n || tris[t].v[1] >= n || tris[t].v[2] >= n) continue;
		const float area = (px[tris[t].v[1]] - px[tris[t].v[0]]) * (py[tris[t].v[2]] - py[tris[t].v[0]]) -
						   (px[tris[t].v[2]] - px[tris[t].v[0]]) * (py[tris[t].v[1]] - py[tris[t].v[0]]);
		if (fabsf (area) < 1e-9f) continue;
		if (written >= most) Error (c, "too many triangles");
		for (int k = 0; k < 3; ++k)
			out[3 * written + k] = tris[t].v[k];
		++written;
	}
	if (!written) Error (c, "a blendspace's points must not all lie on one line");
	return written;
}

static int PoseExpr (compiler_t *c, const char *name)
{
	if (Accept (c, "bind")) return AddPose (c, AG_P_BIND, name);
	if (Accept (c, "clip"))
	{
		if (c->tok.kind != T_STRING) Error (c, "clip \"path\" expected");
		const int clip = Clip (c, c->tok.text);
		char	  base[ANIMGRAPH_NAME];
		const char *slash = strrchr (c->tok.text, '/');
		snprintf (base, sizeof (base), "%.63s", slash ? slash + 1 : c->tok.text);
		Advance (c);
		const int p = AddPose (c, AG_P_CLIP, name ? name : base);
		c->poses[p].i[0] = clip;
		for (;;)
		{
			if (Accept (c, "loop"))
				c->poses[p].flags = (c->poses[p].flags & ~AG_ONCE) | AG_LOOP;
			else if (Accept (c, "once"))
				c->poses[p].flags = (c->poses[p].flags & ~AG_LOOP) | AG_ONCE;
			else if (Accept (c, "rate"))
			{
				if (c->tok.kind == T_NUMBER)
					c->poses[p].f[0] = (float)Number (c);
				else
					c->poses[p].i[1] = Expr (c);
			}
			else
				break;
		}
		return p;
	}
	if (Accept (c, "blend1d") || Is (c, "blend2d"))
	{
		const int two = Accept (c, "blend2d"), blend_line = c->tok.line;
		const int vx = Expr (c), vy = two ? Expr (c) : -1;
		Expect (c, "{");
		agkid_t list[64];
		int		count = 0;
		while (!Accept (c, "}"))
		{
			if (count >= 64) Error (c, "a blend has at most 64 inputs");
			const float x = (float)Number (c), y = two ? (float)Number (c) : 0.0f;
			const int	node = PoseRef (c);
			list[count].node = node;
			list[count].x = x;
			list[count].y = y;
			++count;
			Accept (c, ";");
			Accept (c, ",");
		}
		if (count < (two ? 3 : 1)) c->blame = blend_line;
		if (count < (two ? 3 : 1)) Error (c, "a %s needs at least %d inputs", two ? "blend2d" : "blend1d", two ? 3 : 1);
		if (!two)
		{
			/* rising places */
			for (int i = 1; i < count; ++i)
				for (int j = i; j > 0 && list[j].x < list[j - 1].x; --j)
				{
					const agkid_t t = list[j];
					list[j] = list[j - 1];
					list[j - 1] = t;
				}
			for (int i = 1; i < count; ++i)
				if (list[i].x == list[i - 1].x) Error (c, "a blend1d has two inputs at %g", list[i].x);
		}
		int32_t tri[3 * 256];
		const int numtris = two ? Triangulate (c, list, count, tri, 256) : 0;
		const int p = AddPose (c, two ? AG_P_BLEND2D : AG_P_BLEND1D, name);
		c->poses[p].first_kid = (uint32_t)c->numkids;
		for (int i = 0; i < count; ++i)
			AddKid (c, list[i].node, list[i].x, list[i].y);
		c->poses[p].numkids = (uint32_t)count;
		c->poses[p].i[0] = vx;
		c->poses[p].i[1] = vy;
		if (two)
		{
			if (c->numtris + 3 * numtris > MOST) Error (c, "too many triangles");
			c->poses[p].i[2] = c->numtris;
			c->poses[p].i[3] = numtris;
			memcpy (c->tris + c->numtris, tri, sizeof (int32_t) * 3 * (size_t)numtris);
			c->numtris += 3 * numtris;
		}
		if (Accept (c, "nosync")) c->poses[p].flags |= AG_NOSYNC;
		return p;
	}
	if (Accept (c, "layer"))
	{
		const int base = PoseRef (c), layer = PoseRef (c);
		const int p = AddPose (c, AG_P_LAYER, name);
		c->poses[p].i[0] = base;
		c->poses[p].i[1] = layer;
		for (;;)
		{
			if (Accept (c, "weight"))
				c->poses[p].i[2] = Expr (c);
			else if (Accept (c, "mask"))
			{
				char	  mask[ANIMGRAPH_NAME];
				const int mask_line = c->tok.line;
				Name (c, mask);
				c->blame = mask_line;
				int m = -1;
				for (int i = 0; i < c->nummasks; ++i)
					if (!strcmp (c->mask_names[i], mask)) m = i;
				if (m < 0) Error (c, "%s is not a mask", mask);
				c->blame = 0;
				c->poses[p].i[3] = m;
			}
			else if (Accept (c, "additive"))
				c->poses[p].flags |= AG_ADDITIVE;
			else
				break;
		}
		return p;
	}
	if (Accept (c, "timescale"))
	{
		const int child = PoseRef (c);
		const int rate = Expr (c);
		const int p = AddPose (c, AG_P_TIMESCALE, name);
		c->poses[p].i[0] = child;
		c->poses[p].i[1] = rate;
		return p;
	}
	/* another pose by name: the same node, under a second name */
	const int p = PoseRef (c);
	return p;
}

static void NamePose (compiler_t *c, const char *name, int pose)
{
	if (c->numposenames >= MOST) Error (c, "too many poses");
	snprintf (c->pose_names[c->numposenames].name, ANIMGRAPH_NAME, "%s", name);
	c->pose_names[c->numposenames].index = pose;
	++c->numposenames;
}

/* ---- statements ---- */

static void Machine (compiler_t *c)
{
	char name[ANIMGRAPH_NAME];
	Name (c, name);
	Fresh (c, name);
	if (c->nummachines >= 256) Error (c, "too many machines");
	Expect (c, "{");
	agmachine_t *m = &c->machines[c->nummachines];
	memset (m, 0, sizeof (*m));
	m->name = String (c, name);
	m->first_state = (uint32_t)c->numstates;
	pending_trans_t pending[256];
	int				numpending = 0;
	char			state_names[256][ANIMGRAPH_NAME];
	char			start[ANIMGRAPH_NAME] = "";
	int				start_line = 0;
	while (!Accept (c, "}"))
	{
		if (Accept (c, "state"))
		{
			char sname[ANIMGRAPH_NAME];
			Name (c, sname);
			for (uint32_t s = 0; s < m->numstates; ++s)
				if (!strcmp (state_names[s], sname)) Error (c, "machine %s has two states called %s", name, sname);
			if (m->numstates >= 256 || c->numstates >= MOST) Error (c, "too many states");
			const int pose = PoseRef (c);
			agstate_t *st = &c->states[c->numstates++];
			memset (st, 0, sizeof (*st));
			st->name = String (c, sname);
			st->pose = pose;
			st->root = AG_ROOT_IGNORE;
			if (Accept (c, "root"))
			{
				if (Accept (c, "ignore"))
					st->root = AG_ROOT_IGNORE;
				else if (Accept (c, "extract"))
					st->root = AG_ROOT_EXTRACT;
				else if (Accept (c, "drive"))
					st->root = AG_ROOT_DRIVE;
				else
					Error (c, "root ignore, extract or drive");
			}
			strcpy (state_names[m->numstates++], sname);
		}
		else if (Accept (c, "transition"))
		{
			if (numpending >= 256) Error (c, "too many transitions");
			pending_trans_t *t = &pending[numpending++];
			memset (t, 0, sizeof (*t));
			t->line = c->tok.line;
			t->condition = -1;
			t->duration = 0.2f;
			if (Accept (c, "*"))
				strcpy (t->from, "*");
			else
				Name (c, t->from);
			Expect (c, "->");
			Name (c, t->to);
			for (;;)
			{
				if (Accept (c, "when"))
					t->condition = Expr (c);
				else if (Accept (c, "over"))
					t->duration = (float)Number (c);
				else if (Accept (c, "after"))
					t->after = (float)Number (c);
				else if (Accept (c, "sync"))
					t->flags |= AG_T_SYNC;
				else if (Accept (c, "match"))
					t->flags |= AG_T_MATCH;
				else if (Accept (c, "smooth"))
					t->flags |= AG_T_SMOOTH;
				else
					break;
			}
			if (t->duration < 0.0f || t->after < 0.0f) Error (c, "times are not below 0");
		}
		else if (Accept (c, "start"))
		{
			start_line = c->tok.line;
			Name (c, start);
		}
		else
			Error (c, "state, transition or start expected in machine %s, not '%s'", name, c->tok.kind == T_END ? "the end" : c->tok.text);
	}
	if (!m->numstates) Error (c, "machine %s has no states", name);
	if (start[0])
	{
		int found = -1;
		for (uint32_t s = 0; s < m->numstates; ++s)
			if (!strcmp (state_names[s], start)) found = (int)s;
		if (found < 0)
		{
			c->blame = start_line;
			Error (c, "machine %s has no state %s", name, start);
		}
		m->start = (uint32_t)found;
	}
	m->first_trans = (uint32_t)c->numtrans;
	for (int i = 0; i < numpending; ++i)
	{
		const pending_trans_t *pt = &pending[i];
		int					   from = -1, to = -1;
		for (uint32_t s = 0; s < m->numstates; ++s)
		{
			if (!strcmp (state_names[s], pt->from)) from = (int)s;
			if (!strcmp (state_names[s], pt->to)) to = (int)s;
		}
		c->blame = pt->line;
		if (strcmp (pt->from, "*") && from < 0) Error (c, "machine %s has no state %s", name, pt->from);
		if (to < 0) Error (c, "machine %s has no state %s", name, pt->to);
		if (c->numtrans >= MOST) Error (c, "too many transitions");
		agtrans_t *t = &c->trans[c->numtrans++];
		t->from = from;
		t->to = (uint32_t)to;
		t->condition = pt->condition;
		t->duration = pt->duration;
		t->after = pt->after;
		t->flags = pt->flags;
	}
	c->blame = 0;
	m->numtrans = (uint32_t)c->numtrans - m->first_trans;
	const int node = AddPose (c, AG_P_MACHINE, name);
	c->poses[node].i[0] = c->nummachines++;
	NamePose (c, name, node);
}

static void Statement (compiler_t *c)
{
	char name[ANIMGRAPH_NAME];
	if (Accept (c, "graph"))
	{
		Name (c, c->name);
		return;
	}
	if (Accept (c, "param"))
	{
		Name (c, name);
		Fresh (c, name);
		if (c->numparams >= 256) Error (c, "too many parameters");
		agparam_t *p = &c->params[c->numparams];
		memset (p, 0, sizeof (*p));
		static const char *types[] = {"float", "bool", "id", "vector", "target"};
		int				   type = -1;
		for (int t = 0; t < AG_PARAM_TYPES; ++t)
			if (Is (c, types[t])) type = t;
		if (type < 0) Error (c, "param %s: float, bool, id, vector or target", name);
		Advance (c);
		p->type = (uint32_t)type;
		if (type == AG_PARAM_ID && c->tok.kind == T_STRING)
		{
			p->value[0] = (float)AnimGraph_Id (c->tok.text);
			Advance (c);
		}
		else if (type == AG_PARAM_VECTOR || type == AG_PARAM_TARGET)
		{
			if (c->tok.kind == T_NUMBER || Is (c, "-"))
				for (int k = 0; k < 3; ++k)
					p->value[k] = (float)Number (c);
		}
		else if (type == AG_PARAM_BOOL && (Is (c, "true") || Is (c, "false")))
		{
			p->value[0] = Is (c, "true");
			Advance (c);
		}
		else if (c->tok.kind == T_NUMBER || Is (c, "-"))
			p->value[0] = (float)Number (c);
		p->name = String (c, name);
		strcpy (c->param_names[c->numparams], name);
		c->param_value[c->numparams][0] = c->param_value[c->numparams][1] = c->param_value[c->numparams][2] = -1;
		++c->numparams;
		return;
	}
	if (Accept (c, "mask"))
	{
		Name (c, name);
		Fresh (c, name);
		if (c->nummasks >= 256) Error (c, "too many masks");
		if (c->tok.kind != T_STRING) Error (c, "mask %s \"joints\" expected", name);
		c->masks[c->nummasks].name = String (c, name);
		c->masks[c->nummasks].spec = String (c, c->tok.text);
		strcpy (c->mask_names[c->nummasks++], name);
		Advance (c);
		return;
	}
	if (Accept (c, "value"))
	{
		Name (c, name);
		Fresh (c, name);
		Expect (c, "=");
		const int v = Expr (c);
		if (c->numnamed >= MOST) Error (c, "too many values");
		snprintf (c->named_values[c->numnamed].name, ANIMGRAPH_NAME, "%s", name);
		c->named_values[c->numnamed++].index = v;
		return;
	}
	if (Accept (c, "pose"))
	{
		Name (c, name);
		Fresh (c, name);
		Expect (c, "=");
		const int before = c->numposes;
		const int p = PoseExpr (c, name);
		if (p == before) Rename (c, p, name);
		NamePose (c, name, p);
		return;
	}
	if (Accept (c, "machine"))
	{
		Machine (c);
		return;
	}
	if (Accept (c, "output"))
	{
		c->root = PoseRef (c);
		return;
	}
	Error (c, "graph, param, mask, value, pose, machine or output expected, not '%s'", c->tok.text);
}

/* ---- the file ---- */


static int Put (out_t *o, const void *p, size_t n)
{
	if (o->size + n > o->cap)
	{
		size_t cap = o->cap ? o->cap * 2 : 4096;
		while (cap < o->size + n)
			cap *= 2;
		uint8_t *grown = realloc (o->data, cap);
		if (!grown) return 0;
		o->data = grown;
		o->cap = cap;
	}
	memcpy (o->data + o->size, p, n);
	o->size += n;
	return 1;
}

static int PutU32 (out_t *o, uint32_t v)
{
	const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
	return Put (o, b, 4);
}

/* a chunk of 32-bit words (floats as their bits), with a count first if counted */
static int Chunk (out_t *o, const char *kind, const void *words, size_t numwords, int counted, uint32_t count)
{
	const uint32_t *w = words;
	if (!Put (o, kind, 4) || !PutU32 (o, (uint32_t)((numwords + (counted ? 1 : 0)) * 4))) return 0;
	if (counted && !PutU32 (o, count)) return 0;
	for (size_t i = 0; i < numwords; ++i)
		if (!PutU32 (o, w[i])) return 0;
	++o->chunks;
	return 1;
}

int AnimGraph_Compile (const char *source, uint8_t **out, size_t *out_size, char *error, size_t error_size)
{
	compiler_t *c = calloc (1, sizeof (*c));
	*out = NULL;
	*out_size = 0;
	if (!c) return 0;
	c->src = source ? source : "";
	c->line = 1;
	c->error = error;
	c->error_size = error_size;
	c->root = -1;
	snprintf (c->name, sizeof (c->name), "graph");
	c->values = calloc (MOST, sizeof (*c->values));
	c->named_values = calloc (MOST, sizeof (*c->named_values));
	c->poses = calloc (MOST, sizeof (*c->poses));
	c->pose_names = calloc (MOST, sizeof (*c->pose_names));
	c->kids = calloc (MOST, sizeof (*c->kids));
	c->tris = calloc (MOST, sizeof (*c->tris));
	c->clips = calloc (MOST, sizeof (*c->clips));
	c->states = calloc (MOST, sizeof (*c->states));
	c->trans = calloc (MOST, sizeof (*c->trans));
	out_t *volatile op = calloc (1, sizeof (out_t));
	volatile int ok = 0;
	if (!op) { free (c); return 0; }
#define o (*op)
	if (!c->values || !c->named_values || !c->poses || !c->pose_names || !c->kids || !c->tris || !c->clips || !c->states || !c->trans)
	{
		if (error && error_size) snprintf (error, error_size, "out of memory");
		goto done;
	}
	if (setjmp (c->fail)) goto done;
	String (c, "");
	Lex (c, &c->next);
	Advance (c);
	while (c->tok.kind != T_END)
		Statement (c);
	if (c->root < 0) Error (c, "no output: say which pose the graph gives (output NAME)");
	{
		const uint32_t name = String (c, c->name);
		uint32_t	  *clip_words = malloc (sizeof (uint32_t) * (size_t)(c->numclips + 1));
		if (!clip_words) Error (c, "out of memory");
		for (int i = 0; i < c->numclips; ++i)
			clip_words[i] = String (c, c->clips[i]);
		const uint32_t graph[2] = {name, (uint32_t)c->root};
		const char	   magic[4] = {'Q', 'M', 'D', 'G'};
		Put (&o, magic, 4);
		PutU32 (&o, ANIMGRAPH_VERSION);
		PutU32 (&o, 0); /* chunks: filled in below */
		PutU32 (&o, 0);
		/* STRS: bytes, padded */
		Put (&o, "STRS", 4);
		PutU32 (&o, (uint32_t)c->strs_size);
		Put (&o, c->strs, c->strs_size);
		while (o.size & 3)
			Put (&o, "", 1);
		++o.chunks;
		int good = Chunk (&o, "GRPH", graph, 2, 0, 0) && Chunk (&o, "PARM", c->params, (size_t)c->numparams * 5, 1, (uint32_t)c->numparams) &&
				   Chunk (&o, "VALU", c->values, (size_t)c->numvalues * 5, 1, (uint32_t)c->numvalues) &&
				   Chunk (&o, "POSE", c->poses, (size_t)c->numposes * 11, 1, (uint32_t)c->numposes) &&
				   Chunk (&o, "KIDS", c->kids, (size_t)c->numkids * 3, 1, (uint32_t)c->numkids) &&
				   Chunk (&o, "TRIS", c->tris, (size_t)c->numtris, 1, (uint32_t)(c->numtris / 3)) &&
				   Chunk (&o, "CLPS", clip_words, (size_t)c->numclips, 1, (uint32_t)c->numclips) &&
				   Chunk (&o, "MASK", c->masks, (size_t)c->nummasks * 2, 1, (uint32_t)c->nummasks) &&
				   Chunk (&o, "MACH", c->machines, (size_t)c->nummachines * 6, 1, (uint32_t)c->nummachines) &&
				   Chunk (&o, "STAT", c->states, (size_t)c->numstates * 4, 1, (uint32_t)c->numstates) &&
				   Chunk (&o, "TRAN", c->trans, (size_t)c->numtrans * 6, 1, (uint32_t)c->numtrans);
		free (clip_words);
		if (!good) Error (c, "out of memory");
		o.data[8] = (uint8_t)o.chunks;
		o.data[9] = (uint8_t)(o.chunks >> 8);
		/* what it says is checked as the engine will check it */
		animgraph_def_t *check = AnimGraph_Read (o.data, o.size, error, error_size);
		if (!check) goto done;
		AnimGraph_FreeDef (check);
		*out = o.data;
		*out_size = o.size;
		o.data = NULL;
		ok = 1;
	}
done:
	free (o.data);
	free (op);
#undef o
	free (c->strs);
	free (c->values);
	free (c->named_values);
	free (c->poses);
	free (c->pose_names);
	free (c->kids);
	free (c->tris);
	free (c->clips);
	free (c->states);
	free (c->trans);
	free (c);
	return ok;
}
