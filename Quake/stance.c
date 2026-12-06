#include "stance.h"

#include <math.h>

/* The share of its wind a runner may spend before it begins to slow. */
#define STANCE_FRESH 0.6f

static float Clamp (float low, float value, float high)
{
	return value < low ? low : value > high ? high : value;
}

float Stance_Wind (float wind, bool running, bool moving, float seconds, const stance_speeds_t *s)
{
	if (!isfinite (wind)) wind = 1;
	wind = Clamp (0, wind, 1);
	if (!s || !(seconds > 0) || !isfinite (seconds)) return wind;
	if (!(s->lasts > 0) || !isfinite (s->lasts)) return 1;
	if (running && moving) wind -= seconds / s->lasts;
	else if (s->recovers > 0 && isfinite (s->recovers))
		wind += seconds / s->recovers * (moving ? 1.0f : 1.5f);
	else
		wind = 1;
	return Clamp (0, wind, 1);
}

float Stance_Speed (float wind, bool running, bool crouched, const stance_speeds_t *s)
{
	if (!s || !(s->walk > 0) || !isfinite (s->walk)) return 0;
	if (crouched) return s->walk * (s->crouch > 0 && isfinite (s->crouch) ? Clamp (0.05f, s->crouch, 1) : 1);
	if (!running) return s->walk;
	const float run = s->run > s->walk && isfinite (s->run) ? s->run : s->walk;
	const float tired = s->tired > s->walk && isfinite (s->tired) ? (s->tired < run ? s->tired : run) : s->walk;
	const float left = Clamp (0, (isfinite (wind) ? wind : 1) / STANCE_FRESH, 1), eased = left * left * (3 - 2 * left);
	return tired + (run - tired) * eased;
}

void Stance_Lean (float lean[2], const float want[2], float seconds, float whole)
{
	if (!lean || !want) return;
	for (int k = 0; k < 2; ++k)
	{
		const float to = isfinite (want[k]) ? Clamp (-1, want[k], 1) : 0;
		if (!isfinite (lean[k])) lean[k] = 0;
		if (!(whole > 0) || !isfinite (whole))
		{
			lean[k] = to;
			continue;
		}
		if (!(seconds > 0) || !isfinite (seconds)) continue;
		const float step = seconds / whole;
		lean[k] = to > lean[k] ? (to - lean[k] > step ? lean[k] + step : to) : (lean[k] - to > step ? lean[k] - step : to);
	}
}

void Stance_LeanMouse (float want[2], float *pace, const float moved[2], float seconds, float whole, float slow, float fast, float aim[2])
{
	if (aim) aim[0] = aim[1] = 0;
	if (!want || !pace || !moved || !aim || !isfinite (moved[0] + moved[1])) return;
	if (!(whole > 0.1f) || !isfinite (whole)) whole = 12;
	/* How fast the mouse is going, eased over a twenty-fifth of a second. */
	const float distance = sqrtf (moved[0] * moved[0] + moved[1] * moved[1]);
	if (seconds > 0 && isfinite (seconds))
	{
		const float speed = distance / seconds, blend = 1 - expf (-seconds / 0.04f);
		*pace = isfinite (*pace) ? *pace + (speed - *pace) * blend : speed;
	}
	float aiming = 0;
	if (isfinite (slow) && isfinite (fast) && fast > 0)
	{
		if (!(fast > slow)) aiming = *pace >= fast ? 1.0f : 0.0f;
		else
		{
			const float t = Clamp (0, (*pace - slow) / (fast - slow), 1);
			aiming = t * t * (3 - 2 * t);
		}
	}
	/* Right is right; up is the other way from down. What leaning has no
	 * room for is lost: a slow hand at the end of its lean turns nothing. */
	const float asked[2] = {moved[0] * (1 - aiming) / whole, -moved[1] * (1 - aiming) / whole};
	for (int k = 0; k < 2; ++k)
		want[k] = Clamp (-1, (isfinite (want[k]) ? want[k] : 0) + asked[k], 1);
	aim[0] = moved[0] * aiming;
	aim[1] = moved[1] * aiming;
}

void Stance_EaseAim (float owed[2], float seconds, float ease, float pay[2])
{
	if (pay) pay[0] = pay[1] = 0;
	if (!owed || !pay) return;
	for (int k = 0; k < 2; ++k)
		if (!isfinite (owed[k])) owed[k] = 0;
	float share = 1;
	if (ease > 0 && isfinite (ease))
	{
		if (!(seconds > 0) || !isfinite (seconds)) return;
		share = 1 - expf (-seconds / ease);
	}
	for (int k = 0; k < 2; ++k)
	{
		/* The last of it is paid whole: a debt is not left to dwindle for ever. */
		pay[k] = fabsf (owed[k]) < 0.002f ? owed[k] : owed[k] * share;
		owed[k] -= pay[k];
	}
}

void Stance_LeanOffset (const float lean[2], const float right[3], float side, float up, float down, float offset[3])
{
	const float across = lean && isfinite (lean[0]) ? Clamp (-1, lean[0], 1) : 0, rise = lean && isfinite (lean[1]) ? Clamp (-1, lean[1], 1) : 0;
	for (int k = 0; k < 3; ++k)
		offset[k] = right ? right[k] * across * side : 0;
	offset[2] += rise > 0 ? rise * up : rise * down;
}
