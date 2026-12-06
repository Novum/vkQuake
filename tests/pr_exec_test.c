/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The QuakeC interpreter on programs assembled by hand: what each opcode
 * does, calls and returns, and a batch of calls made without leaving the
 * interpreter. Links the real interpreter and edict code; the linker drops
 * the engine functions they do not reach here. */
#include "quakedef.h"

#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

entity_state_t nullentitystate;
vec3_t		   vec3_origin;
server_t	   sv;
static jmp_buf expected_error;
static bool	   expecting_error;
static char	   last_error[512];

void SV_UnlinkEdict (edict_t *ent) { (void)ent; }
void *Mem_Alloc (const size_t size) { void *p = calloc (1, size); assert (p); return p; }
void Mem_Free (const void *p) { free ((void *)p); }
static int printed;
void Con_Printf (const char *format, ...) { (void)format; ++printed; }
void Con_Warning (const char *format, ...) { (void)format; }
void Con_DPrintf (const char *format, ...) { (void)format; }
void Con_SafePrintf (const char *format, ...) { (void)format; }
FUNC_NORETURN void Host_Error (const char *format, ...)
{
	va_list arguments;
	va_start (arguments, format);
	vsnprintf (last_error, sizeof (last_error), format, arguments);
	va_end (arguments);
	if (expecting_error) longjmp (expected_error, 1);
	fprintf (stderr, "unexpected error: %s\n", last_error);
	abort ();
}
FUNC_NORETURN void Sys_Error (const char *format, ...) { (void)format; abort (); }
int q_vsnprintf (char *str, size_t size, const char *format, va_list args) { return vsnprintf (str, size, format, args); }
int q_snprintf (char *str, size_t size, const char *format, ...)
{
	va_list arguments;
	va_start (arguments, format);
	const int n = vsnprintf (str, size, format, arguments);
	va_end (arguments);
	return n;
}
size_t q_strlcat (char *dst, const char *src, size_t size)
{
	const size_t used = strlen (dst);
	if (used < size) snprintf (dst + used, size - used, "%s", src);
	return used + strlen (src);
}
char *va (const char *format, ...)
{
	static char text[1024];
	va_list		arguments;
	va_start (arguments, format);
	vsnprintf (text, sizeof (text), format, arguments);
	va_end (arguments);
	return text;
}

#define GLOBALS	  4096
#define EDICTS	  16
#define FUNCTIONS 16
static qcvm_t	   *vm;
static dprograms_t	progs;
static dstatement_t statements[1024];
static dfunction_t	functions[FUNCTIONS];
static float		globals[GLOBALS];
static char			strings[256] = "\0alpha\0beta\0alpha";
static int			next_statement = 1, next_global = 1024;

static int *I (int global) { return (int *)&globals[global]; }
static float *F (int global) { return &globals[global]; }
/* Reserve globals for a program. */
static int G (int count) { int at = next_global; next_global += count; assert (next_global <= GLOBALS); return at; }
static int emit (int op, int a, int b, int c)
{
	assert (next_statement < (int)countof (statements));
	statements[next_statement] = (dstatement_t){(unsigned short)op, (short)a, (short)b, (short)c};
	return next_statement++;
}
static edict_t *E (int number) { return EDICT_NUM_NO_CHECK (number); }
static int field (size_t offset) { return (int)(offset / 4); }

/* A builtin that notes how it was called and returns twice its argument. */
static int	 builtin_calls, builtin_argc;
static float builtin_argument;
static void	 builtin_double (void)
{
	++builtin_calls; builtin_argc = qcvm->argc; builtin_argument = G_FLOAT (OFS_PARM0);
	G_FLOAT (OFS_RETURN) = 2 * G_FLOAT (OFS_PARM0);
}
/* A builtin that runs another program from inside this one. */
static func_t nested_function;
static void	  builtin_nested (void)
{
	const float saved = G_FLOAT (OFS_PARM0);
	PR_ExecuteProgram (nested_function);
	G_FLOAT (OFS_RETURN) = saved + G_FLOAT (OFS_RETURN);
}

static void setup (void)
{
	vm = calloc (1, sizeof (*vm));
	assert (vm);
	qcvm = vm;
	progs.numfunctions = FUNCTIONS; progs.numstatements = countof (statements); progs.entityfields = sizeof (entvars_t) / 4;
	progs.numglobals = GLOBALS;
	vm->progs = &progs; vm->functions = functions; vm->statements = statements; vm->globals = globals;
	vm->strings = strings; vm->stringssize = sizeof (strings);
	vm->edict_size = sizeof (edict_t); vm->max_edicts = EDICTS; vm->num_edicts = EDICTS;
	vm->edicts = calloc (EDICTS, sizeof (edict_t));
	assert (vm->edicts);
	pr_global_struct = (globalvars_t *)globals;
	for (int i = 0; i < (int)countof (vm->builtins); ++i) vm->builtins[i] = builtin_double;
	vm->builtins[2] = builtin_nested;
	vm->numbuiltins = countof (vm->builtins);
	functions[1].first_statement = -1; /* builtin_double */
	functions[2].first_statement = -2; /* builtin_nested */
}

/* One statement and a return: the result is left in the globals. */
static int	one_op_function = 3, one_op_statement;
static void run_one (int op, int a, int b, int c)
{
	statements[one_op_statement] = (dstatement_t){(unsigned short)op, (short)a, (short)b, (short)c};
	PR_ExecuteProgram (one_op_function);
}

static void test_opcodes (void)
{
	const int a = G (3), b = G (3), c = G (3);
	one_op_statement = emit (OP_DONE, 0, 0, 0);
	emit (OP_DONE, 0, 0, 0);
	functions[one_op_function].first_statement = one_op_statement;

	/* Arithmetic on floats, with the result's neighbours untouched. */
	static const struct { int op; float x, y, expected; } floats[] = {
		{OP_ADD_F, 1.5f, 2.25f, 3.75f}, {OP_SUB_F, 1.5f, 2.25f, -0.75f}, {OP_MUL_F, 1.5f, -4, -6}, {OP_DIV_F, 7, 2, 3.5f},
		{OP_BITAND, 12, 10, 8}, {OP_BITOR, 12, 3, 15}, {OP_BITAND, 7.9f, 3.9f, 3}, {OP_BITOR, 4.9f, 1.9f, 5},
		{OP_GE, 2, 2, 1}, {OP_GE, 1, 2, 0}, {OP_LE, 2, 2, 1}, {OP_LE, 3, 2, 0}, {OP_GT, 3, 2, 1}, {OP_GT, 2, 2, 0}, {OP_LT, 1, 2, 1}, {OP_LT, 2, 2, 0},
		{OP_AND, 1, 2, 1}, {OP_AND, 1, 0, 0}, {OP_AND, 0, 0, 0}, {OP_OR, 0, 2, 1}, {OP_OR, 0, 0, 0}, {OP_OR, 3, 0, 1},
		{OP_EQ_F, 2, 2, 1}, {OP_EQ_F, 2, 3, 0}, {OP_NE_F, 2, 3, 1}, {OP_NE_F, 2, 2, 0}};
	for (size_t i = 0; i < countof (floats); ++i)
	{
		*F (a) = floats[i].x; *F (b) = floats[i].y;
		*F (c) = -99; *F (c + 1) = 77; *F (c + 2) = 88;
		run_one (floats[i].op, a, b, c);
		assert (*F (c) == floats[i].expected && *F (c + 1) == 77 && *F (c + 2) == 88);
		assert (*F (a) == floats[i].x && *F (b) == floats[i].y);
	}
	/* Division by nothing is what the machine makes of it, not an error. */
	*F (a) = 1; *F (b) = 0; run_one (OP_DIV_F, a, b, c); assert (isinf (*F (c)));

	/* Vectors. */
	F (a)[0] = 1; F (a)[1] = 2; F (a)[2] = 3; F (b)[0] = 10; F (b)[1] = 20; F (b)[2] = 40;
	run_one (OP_ADD_V, a, b, c); assert (F (c)[0] == 11 && F (c)[1] == 22 && F (c)[2] == 43);
	run_one (OP_SUB_V, a, b, c); assert (F (c)[0] == -9 && F (c)[1] == -18 && F (c)[2] == -37);
	F (c)[1] = 5; F (c)[2] = 6;
	run_one (OP_MUL_V, a, b, c); assert (F (c)[0] == 170 && F (c)[1] == 5 && F (c)[2] == 6); /* a dot product is one float */
	run_one (OP_MUL_FV, a, b, c); assert (F (c)[0] == 10 && F (c)[1] == 20 && F (c)[2] == 40); /* a[0] times b */
	*F (b) = 3;
	run_one (OP_MUL_VF, a, b, c); assert (F (c)[0] == 3 && F (c)[1] == 6 && F (c)[2] == 9);
	F (b)[0] = 1; F (b)[1] = 2; F (b)[2] = 3;
	run_one (OP_EQ_V, a, b, c); assert (*F (c) == 1);
	run_one (OP_NE_V, a, b, c); assert (*F (c) == 0);
	F (b)[2] = 4;
	run_one (OP_EQ_V, a, b, c); assert (*F (c) == 0);
	run_one (OP_NE_V, a, b, c); assert (*F (c) == 1);
	F (b)[2] = 3; F (b)[0] = 9;
	run_one (OP_EQ_V, a, b, c); assert (*F (c) == 0);
	run_one (OP_NOT_V, a, 0, c); assert (*F (c) == 0);
	F (a)[0] = F (a)[1] = 0; F (a)[2] = 1; run_one (OP_NOT_V, a, 0, c); assert (*F (c) == 0);
	F (a)[2] = 0; run_one (OP_NOT_V, a, 0, c); assert (*F (c) == 1);

	/* Not, of each kind. */
	*F (a) = 0; run_one (OP_NOT_F, a, 0, c); assert (*F (c) == 1);
	*F (a) = 0.5f; run_one (OP_NOT_F, a, 0, c); assert (*F (c) == 0);
	*I (a) = 0; run_one (OP_NOT_FNC, a, 0, c); assert (*F (c) == 1);
	*I (a) = 5; run_one (OP_NOT_FNC, a, 0, c); assert (*F (c) == 0);
	*I (a) = 0; run_one (OP_NOT_ENT, a, 0, c); assert (*F (c) == 1); /* the world */
	*I (a) = EDICT_TO_PROG (E (3)); run_one (OP_NOT_ENT, a, 0, c); assert (*F (c) == 0);
	*I (a) = 0; run_one (OP_NOT_S, a, 0, c); assert (*F (c) == 1); /* the empty string */
	*I (a) = 1; run_one (OP_NOT_S, a, 0, c); assert (*F (c) == 0); /* "alpha" */

	/* Strings compare by what they say; entities and functions by which they are. */
	*I (a) = 1; *I (b) = 12; run_one (OP_EQ_S, a, b, c); assert (*F (c) == 1); /* two "alpha"s at different places */
	run_one (OP_NE_S, a, b, c); assert (*F (c) == 0);
	*I (b) = 7; run_one (OP_EQ_S, a, b, c); assert (*F (c) == 0); /* "beta" */
	run_one (OP_NE_S, a, b, c); assert (*F (c) != 0);
	*I (a) = 64; *I (b) = 64; run_one (OP_EQ_E, a, b, c); assert (*F (c) == 1); run_one (OP_NE_E, a, b, c); assert (*F (c) == 0);
	*I (b) = 65; run_one (OP_EQ_E, a, b, c); assert (*F (c) == 0); run_one (OP_NE_E, a, b, c); assert (*F (c) == 1);
	*I (a) = 4; *I (b) = 4; run_one (OP_EQ_FNC, a, b, c); assert (*F (c) == 1); run_one (OP_NE_FNC, a, b, c); assert (*F (c) == 0);
	*I (b) = 5; run_one (OP_EQ_FNC, a, b, c); assert (*F (c) == 0); run_one (OP_NE_FNC, a, b, c); assert (*F (c) == 1);

	/* Stores copy the bits, whatever they mean: to b, not c. */
	static const int stores[] = {OP_STORE_F, OP_STORE_ENT, OP_STORE_FLD, OP_STORE_S, OP_STORE_FNC};
	for (size_t i = 0; i < countof (stores); ++i)
	{
		*I (a) = 0x7fc12345 + (int)i; *I (b) = 0; *I (b + 1) = 11; *I (c) = 22;
		run_one (stores[i], a, b, c);
		assert (*I (b) == 0x7fc12345 + (int)i && *I (b + 1) == 11 && *I (c) == 22);
	}
	F (a)[0] = 1; F (a)[1] = 2; F (a)[2] = 3; F (b)[0] = F (b)[1] = F (b)[2] = 0;
	run_one (OP_STORE_V, a, b, c); assert (F (b)[0] == 1 && F (b)[1] == 2 && F (b)[2] == 3);

	/* Fields: load from an entity, take a field's address, store through it. */
	edict_t *third = E (3), *fourth = E (4);
	third->v.health = 42.5f; third->v.origin[0] = 7; third->v.origin[1] = 8; third->v.origin[2] = 9; third->v.frags = 3;
	fourth->v.health = -1;
	static const int loads[] = {OP_LOAD_F, OP_LOAD_FLD, OP_LOAD_ENT, OP_LOAD_S, OP_LOAD_FNC};
	for (size_t i = 0; i < countof (loads); ++i)
	{
		*I (a) = EDICT_TO_PROG (third); *I (b) = field (offsetof (entvars_t, health)); *F (c) = 0; *F (c + 1) = 55;
		run_one (loads[i], a, b, c);
		assert (*F (c) == 42.5f && *F (c + 1) == 55);
	}
	*I (b) = field (offsetof (entvars_t, origin));
	F (c)[0] = F (c)[1] = F (c)[2] = 0;
	run_one (OP_LOAD_V, a, b, c); assert (F (c)[0] == 7 && F (c)[1] == 8 && F (c)[2] == 9);
	*I (b) = field (offsetof (entvars_t, health));
	run_one (OP_ADDRESS, a, b, c);
	assert (*I (c) == (int)((byte *)&third->v.health - (byte *)vm->edicts));
	const int pointer = G (1);
	*I (pointer) = *I (c);
	static const int storeps[] = {OP_STOREP_F, OP_STOREP_ENT, OP_STOREP_FLD, OP_STOREP_S, OP_STOREP_FNC};
	for (size_t i = 0; i < countof (storeps); ++i)
	{
		*F (a) = 100 + (float)i;
		run_one (storeps[i], a, pointer, c);
		assert (third->v.health == 100 + (float)i && third->v.frags == 3 && fourth->v.health == -1);
	}
	*I (a) = EDICT_TO_PROG (fourth); *I (b) = field (offsetof (entvars_t, origin));
	run_one (OP_ADDRESS, a, b, pointer);
	F (a)[0] = 21; F (a)[1] = 22; F (a)[2] = 23;
	run_one (OP_STOREP_V, a, pointer, c);
	assert (fourth->v.origin[0] == 21 && fourth->v.origin[1] == 22 && fourth->v.origin[2] == 23 && third->v.origin[0] == 7);
	/* The world's fields cannot be addressed once the server is running. */
	*I (a) = 0; *I (b) = field (offsetof (entvars_t, health));
	sv.state = ss_loading; run_one (OP_ADDRESS, a, b, c);
	sv.state = ss_active;
	expecting_error = true;
	if (!setjmp (expected_error)) { run_one (OP_ADDRESS, a, b, c); assert (!"the world was addressed"); }
	expecting_error = false;
	assert (strstr (last_error, "Program error") || *last_error);
	vm->depth = 0; vm->localstack_used = 0; sv.state = ss_loading;

	/* State: this frame, that think, a tenth of a second on. */
	pr_global_struct->self = EDICT_TO_PROG (third); pr_global_struct->time = 5;
	*F (a) = 17; *I (b) = 9;
	run_one (OP_STATE, a, b, 0);
	assert (third->v.frame == 17 && third->v.think == 9 && fabsf (third->v.nextthink - 5.1f) < 1e-5f);

	/* An opcode that is not one. */
	expecting_error = true;
	if (!setjmp (expected_error)) { run_one (250, a, b, c); assert (!"a bad opcode ran"); }
	expecting_error = false;
	vm->depth = 0; vm->localstack_used = 0;
}

/* Branches, loops, calls with parameters and locals, and returns. */
static void test_control (void)
{
	/* float sum_to (float n): 0 + 1 + ... + n, by a loop. */
	const int n = G (1), sum = G (1), i = G (1), cond = G (1), one = G (1), zero = G (1);
	*F (one) = 1; *F (zero) = 0;
	const int sum_to = 4;
	functions[sum_to] = (dfunction_t){.first_statement = next_statement, .parm_start = n, .locals = 4, .numparms = 1, .parm_size = {1}};
	emit (OP_STORE_F, zero, sum, 0);
	emit (OP_STORE_F, zero, i, 0);
	const int loop = emit (OP_GT, i, n, cond);
	const int leave = emit (OP_IF, cond, 0, 0);
	emit (OP_ADD_F, sum, i, sum);
	emit (OP_ADD_F, i, one, i);
	const int back = emit (OP_GOTO, 0, 0, 0);
	statements[back].a = (short)(loop - back);
	statements[leave].b = (short)(next_statement - leave);
	emit (OP_RETURN, sum, 0, 0);
	G_FLOAT (OFS_PARM0) = 100;
	PR_ExecuteProgram (sum_to);
	assert (G_FLOAT (OFS_RETURN) == 5050 && vm->depth == 0 && vm->localstack_used == 0);

	/* float twice_sum (float n): calls sum_to twice and a builtin once; its
	 * own locals survive the calls. IFNOT skips when the value is nothing. */
	const int m = G (1), first = G (1), second = G (1), fn_sum = G (1), fn_double = G (1), skipped = G (1);
	*I (fn_sum) = sum_to; *I (fn_double) = 1; *F (skipped) = 0;
	const int twice_sum = 5;
	functions[twice_sum] = (dfunction_t){.first_statement = next_statement, .parm_start = m, .locals = 3, .numparms = 1, .parm_size = {1}};
	emit (OP_STORE_F, m, OFS_PARM0, 0);
	emit (OP_CALL1, fn_sum, 0, 0);
	emit (OP_STORE_F, OFS_RETURN, first, 0);
	emit (OP_STORE_F, m, OFS_PARM0, 0);
	emit (OP_CALL1, fn_sum, 0, 0);
	emit (OP_ADD_F, first, OFS_RETURN, second);
	const int skip = emit (OP_IFNOT, zero, 0, 0);
	emit (OP_STORE_F, one, skipped, 0); /* jumped over */
	statements[skip].b = (short)(next_statement - skip);
	const int stay = emit (OP_IFNOT, one, 0, 0);
	statements[stay].b = 5; /* not taken: one is something */
	emit (OP_STORE_F, second, OFS_PARM0, 0);
	emit (OP_CALL1, fn_double, 0, 0);
	emit (OP_RETURN, OFS_RETURN, 0, 0);
	emit (OP_DONE, 0, 0, 0);
	builtin_calls = 0;
	*F (first) = 123; /* a value of the caller's that the call must put back */
	G_FLOAT (OFS_PARM0) = 10;
	PR_ExecuteProgram (twice_sum);
	assert (G_FLOAT (OFS_RETURN) == 220 && builtin_calls == 1 && builtin_argc == 1 && builtin_argument == 110 && *F (skipped) == 0);
	assert (*F (first) == 123 && vm->depth == 0 && vm->localstack_used == 0);

	/* Vectors are returned whole, and parameters copied by their sizes. */
	const int v = G (3), scale = G (1), out = G (3);
	const int scaled = 6;
	functions[scaled] = (dfunction_t){.first_statement = next_statement, .parm_start = v, .locals = 7, .numparms = 2, .parm_size = {3, 1}};
	emit (OP_MUL_VF, v, scale, out);
	emit (OP_RETURN, out, 0, 0);
	G_FLOAT (OFS_PARM0) = 1; G_FLOAT (OFS_PARM0 + 1) = 2; G_FLOAT (OFS_PARM0 + 2) = 3; G_FLOAT (OFS_PARM1) = 4;
	PR_ExecuteProgram (scaled);
	assert (G_FLOAT (OFS_RETURN) == 4 && G_FLOAT (OFS_RETURN + 1) == 8 && G_FLOAT (OFS_RETURN + 2) == 12);

	/* A builtin may run a program of its own while this one waits. */
	const int fn_nested = G (1), arg = G (1);
	*I (fn_nested) = 2; nested_function = sum_to;
	const int outer = 7;
	functions[outer] = (dfunction_t){.first_statement = next_statement, .parm_start = arg, .locals = 1, .numparms = 1, .parm_size = {1}};
	emit (OP_STORE_F, arg, OFS_PARM0, 0);
	emit (OP_CALL1, fn_nested, 0, 0);
	emit (OP_ADD_F, OFS_RETURN, arg, OFS_RETURN);
	emit (OP_RETURN, OFS_RETURN, 0, 0);
	G_FLOAT (OFS_PARM0) = 4;
	PR_ExecuteProgram (outer);
	assert (G_FLOAT (OFS_RETURN) == 4 + 10 + 4 && vm->depth == 0 && vm->localstack_used == 0); /* arg + sum_to (4) + arg */

	/* Every size of call says how many arguments it passed. */
	const int fn_count = G (1);
	*I (fn_count) = 1;
	for (int args = 0; args <= 8; ++args)
	{
		const int caller = 12;
		functions[caller] = (dfunction_t){.first_statement = next_statement};
		emit (OP_CALL0 + args, fn_count, 0, 0);
		emit (OP_DONE, 0, 0, 0);
		builtin_argc = -1;
		PR_ExecuteProgram (caller);
		assert (builtin_argc == args);
	}

	/* Calling nothing, and running without end, are errors. */
	const int fn_null = G (1);
	*I (fn_null) = 0;
	const int calls_null = 8;
	functions[calls_null] = (dfunction_t){.first_statement = next_statement};
	emit (OP_CALL0, fn_null, 0, 0);
	emit (OP_DONE, 0, 0, 0);
	expecting_error = true;
	if (!setjmp (expected_error)) { PR_ExecuteProgram (calls_null); assert (!"a null function was called"); }
	vm->depth = 0; vm->localstack_used = 0;
	const int forever = 9;
	functions[forever] = (dfunction_t){.first_statement = next_statement};
	emit (OP_GOTO, 0, 0, 0);
	if (!setjmp (expected_error)) { PR_ExecuteProgram (forever); assert (!"an endless loop ended"); }
	vm->depth = 0; vm->localstack_used = 0;
	if (!setjmp (expected_error)) { PR_ExecuteProgram (0); assert (!"function zero ran"); }
	if (!setjmp (expected_error)) { PR_ExecuteProgram (FUNCTIONS); assert (!"a function past the end ran"); }
	expecting_error = false;
	vm->depth = 0; vm->localstack_used = 0;
}

/* A batch: one function, called for each of several entities in turn. */
typedef struct { int order[EDICTS], count, asked, visits; float time; bool stop_after_first; } batch_t;
static qboolean batch_next (void *context)
{
	batch_t *batch = context;
	++batch->asked;
	/* Between calls the interpreter is where it was before the batch. */
	assert (vm->depth == 0 && vm->localstack_used == 0);
	if (batch->visits == batch->count || (batch->stop_after_first && batch->visits == 1)) return false;
	G_INT (OFS_PARM0) = EDICT_TO_PROG (E (batch->order[batch->visits++]));
	G_FLOAT (OFS_PARM1) = batch->time;
	qcvm->argc = 2;
	return true;
}
static void test_batch (void)
{
	/* void tick (entity e, float t): e.health = e.health + t; e.frags = calls so far;
	 * counts its calls; calls a builtin with the new health. */
	const int e = G (1), t = G (1), value = G (1), pointer = G (1), calls = G (1), one = G (1);
	const int fld_health = G (1), fld_frags = G (1), fn_double = G (1), scratch = G (1);
	*F (one) = 1; *I (fld_health) = field (offsetof (entvars_t, health)); *I (fld_frags) = field (offsetof (entvars_t, frags)); *I (fn_double) = 1;
	const int tick = 10;
	functions[tick] = (dfunction_t){.first_statement = next_statement, .parm_start = e, .locals = 4, .numparms = 2, .parm_size = {1, 1}};
	emit (OP_LOAD_F, e, fld_health, value);
	emit (OP_ADD_F, value, t, value);
	emit (OP_ADDRESS, e, fld_health, pointer);
	emit (OP_STOREP_F, value, pointer, 0);
	emit (OP_ADD_F, calls, one, calls);
	emit (OP_ADDRESS, e, fld_frags, pointer);
	emit (OP_STOREP_F, calls, pointer, 0);
	emit (OP_STORE_F, value, OFS_PARM0, 0);
	emit (OP_CALL1, fn_double, 0, 0);
	emit (OP_STORE_F, OFS_RETURN, scratch, 0);
	emit (OP_DONE, 0, 0, 0);

	for (int i = 0; i < EDICTS; ++i) { E (i)->v.health = (float)(i * 10); E (i)->v.frags = 0; }
	batch_t batch = {.order = {5, 2, 9, 1, 14}, .count = 5, .time = 0.5f};
	*F (calls) = 0; builtin_calls = 0;
	/* The function's locals belong to whoever was running before the batch. */
	*F (e) = 1111; *F (t) = 2222; *F (value) = 3333; *F (pointer) = 4444;
	PR_ExecuteBatch (tick, batch_next, &batch);
	assert (batch.visits == 5 && batch.asked == 6 && *F (calls) == 5 && builtin_calls == 5);
	for (int i = 0; i < 5; ++i)
	{
		const int number = batch.order[i];
		assert (E (number)->v.health == (float)(number * 10) + 0.5f && E (number)->v.frags == (float)(i + 1)); /* each once, in order */
	}
	for (int i = 0; i < EDICTS; ++i)
		if (i != 5 && i != 2 && i != 9 && i != 1 && i != 14) assert (E (i)->v.health == (float)(i * 10) && E (i)->v.frags == 0);
	assert (builtin_argument == 140.5f && *F (scratch) == 281);
	assert (*F (e) == 1111 && *F (t) == 2222 && *F (value) == 3333 && *F (pointer) == 4444);
	assert (vm->depth == 0 && vm->localstack_used == 0);

	/* No calls at all: the function is not entered. */
	batch_t none = {.count = 0};
	*F (calls) = 0;
	PR_ExecuteBatch (tick, batch_next, &none);
	assert (none.asked == 1 && *F (calls) == 0 && vm->depth == 0);
	PR_ExecuteBatch (tick, NULL, NULL);
	assert (*F (calls) == 0);
	/* Stopping early stops. */
	batch_t early = {.order = {3, 4, 6}, .count = 3, .time = 1, .stop_after_first = true};
	PR_ExecuteBatch (tick, batch_next, &early);
	assert (early.visits == 1 && early.asked == 2 && *F (calls) == 1 && E (3)->v.health == 31 && E (4)->v.health == 40);

	/* One call's result is the same as PR_ExecuteProgram's. */
	E (7)->v.health = 70; *F (calls) = 0;
	G_INT (OFS_PARM0) = EDICT_TO_PROG (E (7)); G_FLOAT (OFS_PARM1) = 2; qcvm->argc = 2;
	PR_ExecuteProgram (tick);
	E (8)->v.health = 70;
	batch_t single = {.order = {8}, .count = 1, .time = 2};
	PR_ExecuteBatch (tick, batch_next, &single);
	assert (E (7)->v.health == 72 && E (8)->v.health == 72 && *F (calls) == 2);

	/* Each call of a batch has the runaway allowance of a call made alone:
	 * many long calls are not one endless loop. */
	const int n = G (1), i = G (1), cond = G (1), limit = G (1), zero = G (1), ran = G (1);
	*F (limit) = 300000; *F (zero) = 0;
	const int spin = 11;
	functions[spin] = (dfunction_t){.first_statement = next_statement, .parm_start = n, .locals = 3, .numparms = 1, .parm_size = {1}};
	emit (OP_STORE_F, zero, i, 0);
	const int loop = emit (OP_GE, i, limit, cond);
	const int leave = emit (OP_IF, cond, 0, 0);
	emit (OP_ADD_F, i, one, i);
	const int back = emit (OP_GOTO, 0, 0, 0);
	statements[back].a = (short)(loop - back);
	statements[leave].b = (short)(next_statement - leave);
	emit (OP_ADD_F, ran, one, ran);
	emit (OP_DONE, 0, 0, 0);
	batch_t many = {.count = EDICTS, .time = 0};
	for (int k = 0; k < EDICTS; ++k) many.order[k] = k;
	*F (ran) = 0;
	PR_ExecuteBatch (spin, batch_next, &many); /* 16 calls of 1.2 million statements: past the allowance of one */
	assert (*F (ran) == EDICTS && many.visits == EDICTS);

	/* A batch inside a program that is already running. */
	static batch_t inner;
	inner = (batch_t){.order = {12, 13}, .count = 2, .time = 3};
	E (12)->v.health = 0; E (13)->v.health = 0; *F (calls) = 0;
	vm->depth = 0;
	PR_ExecuteBatch (tick, batch_next, &inner);
	assert (E (12)->v.health == 3 && E (13)->v.health == 3 && *F (calls) == 2);
}

/* Tracing prints each instruction from the one after the builtin that
 * turned it on, and a new run starts with it off. */
static void builtin_traceon (void) { qcvm->trace = true; }
static void test_trace (void)
{
	const int fn_trace = G (1), x = G (1), one = G (1);
	*F (one) = 1;
	vm->builtins[3] = builtin_traceon;
	functions[13].first_statement = -3;
	*I (fn_trace) = 13;
	const int traced = 14;
	functions[traced] = (dfunction_t){.first_statement = next_statement};
	emit (OP_ADD_F, x, one, x);
	emit (OP_ADD_F, x, one, x);
	emit (OP_CALL0, fn_trace, 0, 0);
	emit (OP_ADD_F, x, one, x);
	emit (OP_ADD_F, x, one, x);
	emit (OP_ADD_F, x, one, x);
	emit (OP_DONE, 0, 0, 0);
	const int quiet = 15;
	functions[quiet] = (dfunction_t){.first_statement = next_statement};
	emit (OP_ADD_F, x, one, x);
	emit (OP_DONE, 0, 0, 0);
	*F (x) = 0; printed = 0;
	PR_ExecuteProgram (quiet);
	assert (!printed && *F (x) == 1);
	PR_ExecuteProgram (traced);
	const int lines = printed;
	assert (lines >= 4 && *F (x) == 6); /* four instructions after the call, each printed at least once */
	printed = 0;
	PR_ExecuteProgram (quiet);
	assert (!printed && *F (x) == 7);
	/* The same number of lines each time: nothing before the call is printed. */
	printed = 0; PR_ExecuteProgram (traced); assert (printed == lines);
	/* More instructions before the call print nothing more; more after it do. */
	const int longer = 14;
	functions[longer] = (dfunction_t){.first_statement = next_statement};
	for (int i = 0; i < 5; ++i) emit (OP_ADD_F, x, one, x);
	emit (OP_CALL0, fn_trace, 0, 0);
	for (int i = 0; i < 3; ++i) emit (OP_ADD_F, x, one, x);
	emit (OP_DONE, 0, 0, 0);
	printed = 0; PR_ExecuteProgram (longer); assert (printed == lines);
	functions[longer].first_statement = next_statement;
	emit (OP_CALL0, fn_trace, 0, 0);
	for (int i = 0; i < 6; ++i) emit (OP_ADD_F, x, one, x);
	emit (OP_DONE, 0, 0, 0);
	printed = 0; PR_ExecuteProgram (longer); assert (printed > lines);
}

/* --bench: the arithmetic of the ripple demo, as a batch over fifteen
 * entities, many times. Prints the time for each call and each instruction. */
typedef struct { int visits, count; } bench_t;
static qboolean bench_next (void *context)
{
	bench_t *bench = context;
	if (bench->visits == bench->count) return false;
	G_INT (OFS_PARM0) = EDICT_TO_PROG (E (1 + bench->visits++ % 15));
	G_FLOAT (OFS_PARM1) = 1.5f;
	return true;
}
static int benchmark (void)
{
	const int e = G (1), t = G (1), position = G (3), radius = G (1), temp = G (3), sink = G (3), fld_origin = G (1);
	const int k1 = G (1), k2 = G (1), k3 = G (1), k4 = G (1);
	*I (fld_origin) = field (offsetof (entvars_t, origin));
	*F (k1) = 2.0943951f; *F (k2) = 0.0245437f; *F (k3) = 24; *F (k4) = 160;
	const int arith = 4;
	functions[arith] = (dfunction_t){.first_statement = next_statement, .parm_start = e, .locals = 9, .numparms = 2, .parm_size = {1, 1}};
	emit (OP_LOAD_V, e, fld_origin, position);
	emit (OP_MUL_F, position, position, temp);
	emit (OP_MUL_F, position + 1, position + 1, temp + 1);
	emit (OP_ADD_F, temp, temp + 1, temp + 2);
	emit (OP_STORE_F, temp + 2, radius, 0);
	emit (OP_MUL_F, t, k1, temp);
	emit (OP_MUL_F, radius, k2, temp + 1);
	emit (OP_SUB_F, temp, temp + 1, temp + 2);
	emit (OP_MUL_F, k3, temp + 2, temp);
	emit (OP_ADD_F, k4, temp, temp + 1);
	emit (OP_STORE_F, temp + 1, position + 2, 0);
	emit (OP_STORE_V, position, sink, 0);
	emit (OP_DONE, 0, 0, 0);
	for (int i = 1; i < EDICTS; ++i) { E (i)->v.origin[0] = (float)i; E (i)->v.origin[1] = (float)(2 * i); }
	double best = 1e9;
	for (int round = 0; round < 5; ++round)
	{
		bench_t bench = {0, 4000000};
		struct timespec start, end;
		clock_gettime (CLOCK_MONOTONIC, &start);
		PR_ExecuteBatch (arith, bench_next, &bench);
		clock_gettime (CLOCK_MONOTONIC, &end);
		const double ns = ((double)(end.tv_sec - start.tv_sec) * 1e9 + (double)(end.tv_nsec - start.tv_nsec)) / bench.count;
		if (ns < best) best = ns;
	}
	printf ("%.2f ns per call, %.2f ns per instruction (13 a call), result %g\n", best, best / 13, *F (sink + 2));
	return 0;
}

int main (int argc, char **argv)
{
	setup ();
	if (argc == 2 && !strcmp (argv[1], "--bench")) return benchmark ();
	test_trace ();
	test_opcodes ();
	test_control ();
	test_batch ();
	puts ("QuakeC interpreter tests passed");
	return 0;
}
