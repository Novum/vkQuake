#pragma once
#include "quakedef.h"

extern cvar_t sv_gameplayfix_elevators, sv_fastpushmove, sv_analyticphysics;
extern cvar_t sv_gravity, sv_maxvelocity, sv_fte_recursivehullckeck;

extern edict_t *player, *lift, *passenger;
extern qmodel_t models[4];
extern int		calls;

void ResetWorld (void);
void ResetRide (void);
void InitLift (edict_t *part, float x, float z);
void TestPushers (void);
void TestCollision (void);
void TestRogue (void);
void TestSaves (void);
void TestSectionCounts (void);
void TestRiderInterpolation (void);

func_t		  TestFunction (const char *name);
float		 *TestFloat (const char *name);
void		  SetHook (builtin_t hook);
extern func_t qc_idle, qc_callback;
extern float *qc_actions, *qc_steps, *qc_blocks;

#define CHECK(condition)                                                                                                                         \
	do                                                                                                                                           \
	{                                                                                                                                            \
		if (!(condition))                                                                                                                        \
		{                                                                                                                                        \
			fprintf (                                                                                                                            \
				stderr, "%s:%d failed %s (grid %g, analytic %g, FTE hull %g, %.0f Hz)\n", __FILE__, __LINE__, #condition, sv_fastpushmove.value, \
				sv_analyticphysics.value, sv_fte_recursivehullckeck.value, 1.0 / host_frametime);                                                \
			exit (1);                                                                                                                            \
		}                                                                                                                                        \
	} while (0)
