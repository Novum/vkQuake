/* The particle and link solver: falling, links of each kind, a pinned
 * particle, floors and walls, friction, coming to rest and being woken, a
 * bounded amount of work a call, and the same result however time is cut. */
#include "phys_body.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A room: a floor at z = 0, a wall at x = 100 facing back down x. */
typedef struct
{
	bool  floor, wall;
	int	  traces;
	float height; /* where the floor is */
} room_t;

static bool Room (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	room_t *room = user;
	(void)particle;
	++room->traces;
	float best = 2;
	if (room->floor && from[2] >= room->height && to[2] < room->height)
	{
		best = (from[2] - room->height) / (from[2] - to[2]);
		normal[0] = normal[1] = 0;
		normal[2] = 1;
	}
	if (room->wall && from[0] <= 100 && to[0] > 100)
	{
		const float hit = (100 - from[0]) / (to[0] - from[0]);
		if (hit < best)
		{
			best = hit;
			normal[0] = -1;
			normal[1] = normal[2] = 0;
		}
	}
	if (best > 1) return false;
	*fraction = best;
	return true;
}

static float Distance (const phys_particle_t *a, const phys_particle_t *b)
{
	return sqrtf (
		(a->position[0] - b->position[0]) * (a->position[0] - b->position[0]) + (a->position[1] - b->position[1]) * (a->position[1] - b->position[1]) +
		(a->position[2] - b->position[2]) * (a->position[2] - b->position[2]));
}

static phys_settings_t Still (void)
{
	phys_settings_t s;
	Phys_DefaultSettings (&s);
	s.drag = 0;
	s.most_steps = 100000;
	return s;
}

int main (void)
{
	phys_settings_t defaults;
	Phys_DefaultSettings (&defaults);
	assert (defaults.gravity[2] == -800 && defaults.step > 0 && defaults.most_steps == 4 && defaults.rounds > 0);
	Phys_DefaultSettings (NULL);

	/* A particle let go falls as things fall: 800 a second faster each
	 * second, 400 units in the first. One with no mass is where it was put. */
	{
		phys_particle_t p[2] = {{{0, 0, 1000}, {0, 0, 0}, 1, 0}, {{5, 5, 5}, {9, 9, 9}, 0, 0}};
		phys_body_t		body;
		Phys_Init (&body, p, 2, NULL, 0);
		const phys_settings_t s = Still ();
		assert (Phys_Advance (&body, &s, 1.0f, NULL, NULL) == 120);
		assert (fabsf (p[0].velocity[2] + 800) < 0.5f && fabsf (p[0].position[2] - 600) < 4 && p[0].position[0] == 0);
		assert (p[1].position[0] == 5 && p[1].position[2] == 5 && p[1].velocity[0] == 0);
		/* In air that drags it loses speed: a tenth of it a second here. */
		phys_particle_t	 q = {{0, 0, 0}, {100, 0, 0}, 1, 0};
		phys_settings_t	 thick = Still ();
		thick.drag = 0.1f;
		thick.gravity[2] = 0;
		Phys_Init (&body, &q, 1, NULL, 0);
		Phys_Advance (&body, &thick, 1.0f, NULL, NULL);
		assert (fabsf (q.velocity[0] - 90) < 0.05f);
	}

	/* A rod keeps two particles its length apart whichever way they are
	 * thrown; a rope lets them come together and no further apart than it
	 * is long; a strut only keeps them from coming nearer. */
	{
		const phys_settings_t s = Still ();
		for (int kind = 0; kind < 3; ++kind)
		{
			for (int apart = 0; apart < 2; ++apart)
			{
				phys_particle_t p[2] = {{{0, 0, 0}, {apart ? -300.0f : 300.0f, 0, 0}, 1, 0}, {{10, 0, 0}, {apart ? 300.0f : -300.0f, 40, 0}, 1, 0}};
				phys_link_t		link = {0, 1, kind == 1 ? 0 : 10, kind == 2 ? PHYS_NO_LIMIT : 10};
				phys_body_t		body;
				phys_settings_t weightless = s;
				weightless.gravity[2] = 0;
				Phys_Init (&body, p, 2, &link, 1);
				float nearest = 10, furthest = 10;
				for (int i = 0; i < 60; ++i)
				{
					Phys_Advance (&body, &weightless, 1.0f / 120, NULL, NULL);
					const float d = Distance (&p[0], &p[1]);
					if (d < nearest) nearest = d;
					if (d > furthest) furthest = d;
				}
				if (kind == 0) assert (nearest > 9.9f && furthest < 10.1f && Phys_WorstLink (&body) < 0.05f);
				if (kind == 1) assert (furthest < 10.1f && (apart || nearest < 6));
				if (kind == 2) assert (nearest > 9.9f && (!apart || furthest > 100));
			}
		}
		/* A link between a particle and itself, or to one there is not, does nothing. */
		phys_particle_t p[2] = {{{0, 0, 0}, {0, 0, 0}, 1, 0}, {{10, 0, 0}, {0, 0, 0}, 1, 0}};
		phys_link_t		odd[2] = {{0, 0, 5, 5}, {0, 9, 5, 5}};
		phys_body_t		body;
		phys_settings_t weightless = s;
		weightless.gravity[2] = 0;
		Phys_Init (&body, p, 2, odd, 2);
		Phys_Advance (&body, &weightless, 0.1f, NULL, NULL);
		assert (p[0].position[0] == 0 && p[1].position[0] == 10 && Phys_WorstLink (&body) == 0);
		/* Two on the very same spot that should be apart are parted. */
		phys_particle_t same[2] = {{{3, 3, 3}, {0, 0, 0}, 1, 0}, {{3, 3, 3}, {0, 0, 0}, 1, 0}};
		phys_link_t		rod = {0, 1, 4, 4};
		Phys_Init (&body, same, 2, &rod, 1);
		Phys_Advance (&body, &weightless, 0.1f, NULL, NULL);
		assert (fabsf (Distance (&same[0], &same[1]) - 4) < 0.05f);
	}

	/* A weight on a rod from a pinned particle swings: the rod keeps its
	 * length, the pin does not move, and the weight never comes back higher
	 * than it was let go. The heavier of two moves the less. */
	{
		phys_particle_t		  p[2] = {{{0, 0, 100}, {0, 0, 0}, 0, 0}, {{50, 0, 100}, {0, 0, 0}, 1, 0}};
		phys_link_t			  rod = {0, 1, 50, 50};
		phys_body_t			  body;
		const phys_settings_t s = Still ();
		Phys_Init (&body, p, 2, &rod, 1);
		float highest = -1000, lowest = 1000, worst = 0;
		for (int i = 0; i < 600; ++i)
		{
			Phys_Advance (&body, &s, 1.0f / 120, NULL, NULL);
			if (i > 10 && p[1].position[2] > highest) highest = p[1].position[2];
			if (p[1].position[2] < lowest) lowest = p[1].position[2];
			if (Phys_WorstLink (&body) > worst) worst = Phys_WorstLink (&body);
		}
		assert (p[0].position[0] == 0 && p[0].position[2] == 100 && worst < 0.5f && lowest < 52 && lowest > 49 && highest <= 100.5f && highest > 60);
		phys_particle_t unequal[2] = {{{0, 0, 0}, {0, 0, 0}, 1, 0}, {{10, 0, 0}, {0, 0, 0}, 0.1f, 0}};
		phys_link_t		longer = {0, 1, 21, 21};
		phys_settings_t weightless = s;
		weightless.gravity[2] = 0;
		Phys_Init (&body, unequal, 2, &longer, 1);
		Phys_Advance (&body, &weightless, 1.0f / 120, NULL, NULL);
		assert (fabsf (unequal[0].position[0] + 10) < 0.01f && fabsf (unequal[1].position[0] - 11) < 0.01f);
	}

	/* A particle dropped on a floor stops with its middle its radius above
	 * it, comes to rest, and from then on costs nothing and does not move. */
	{
		room_t			room = {true, false, 0};
		phys_particle_t p = {{0, 0, 100}, {0, 0, 0}, 1, 3};
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		s.most_steps = 100000;
		Phys_Init (&body, &p, 1, NULL, 0);
		float lowest = 100;
		for (int i = 0; i < 360 && !body.resting; ++i)
		{
			Phys_Advance (&body, &s, 1.0f / 120, Room, &room);
			if (p.position[2] < lowest) lowest = p.position[2];
		}
		assert (body.resting && lowest > 0 && fabsf (p.position[2] - 3) < 0.2f && p.velocity[2] == 0);
		const int	traces = room.traces;
		const float at = p.position[2];
		assert (Phys_Advance (&body, &s, 1.0f, Room, &room) == 0 && room.traces == traces && p.position[2] == at);
		/* A push wakes it. */
		const float up[3] = {0, 0, 200}, none[3] = {NAN, 0, 0};
		Phys_Push (&body, none);
		assert (body.resting);
		Phys_Push (&body, up);
		assert (!body.resting && Phys_Advance (&body, &s, 0.1f, Room, &room) == 12 && p.position[2] > 10);
		for (int i = 0; i < 600 && !body.resting; ++i) Phys_Advance (&body, &s, 1.0f / 120, Room, &room);
		assert (body.resting);
		Phys_PushParticle (&body, 5, up);
		assert (body.resting);
		Phys_PushParticle (&body, 0, up);
		assert (!body.resting && p.velocity[2] == 200);
	}

	/* Thrown at a wall and a floor it gets through neither, and ends in the
	 * corner between them. With no friction it slides on along the floor;
	 * with it, it stops. */
	{
		for (int grip = 0; grip < 2; ++grip)
		{
			room_t			room = {true, grip == 0, 0};
			phys_particle_t p = {{0, 0, 20}, {600, 0, -100}, 1, 0};
			phys_body_t		body;
			phys_settings_t s;
			Phys_DefaultSettings (&s);
			s.most_steps = 100000;
			s.drag = 0;
			s.friction = grip ? 0.3f : 0.0f;
			s.rest_time = 1000;
			Phys_Init (&body, &p, 1, NULL, 0);
			float furthest = 0, lowest = 20;
			for (int i = 0; i < 480; ++i)
			{
				Phys_Advance (&body, &s, 1.0f / 120, Room, &room);
				if (p.position[0] > furthest) furthest = p.position[0];
				if (p.position[2] < lowest) lowest = p.position[2];
			}
			assert (lowest >= 0);
			if (!grip) assert (furthest <= 100 && furthest > 99 && p.position[2] < 0.2f);
			else
				assert (fabsf (p.velocity[0]) < 1 && p.position[0] > 20 && p.position[0] < 300);
		}
	}

	/* A chain of rods hung from a pin and let swing settles without
	 * stretching, and a body of sixteen particles braced with rods, dropped
	 * and thrown at the wall, neither comes apart nor flies off. */
	{
		enum { LINKS = 12 };
		phys_particle_t chain[LINKS + 1];
		phys_link_t		rods[LINKS];
		for (int i = 0; i <= LINKS; ++i) chain[i] = (phys_particle_t){{(float)i * 8, 0, 300}, {0, 0, 0}, i ? 1.0f : 0.0f, 1};
		for (int i = 0; i < LINKS; ++i) rods[i] = (phys_link_t){(uint16_t)i, (uint16_t)(i + 1), 8, 8};
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		s.most_steps = 100000;
		s.rounds = 12;
		s.drag = 0.5f;
		Phys_Init (&body, chain, LINKS + 1, rods, LINKS);
		float worst = 0;
		for (int i = 0; i < 1800; ++i)
		{
			Phys_Advance (&body, &s, 1.0f / 120, NULL, NULL);
			if (Phys_WorstLink (&body) > worst) worst = Phys_WorstLink (&body);
		}
		assert (worst < 2.0f && Phys_WorstLink (&body) < 0.3f && fabsf (chain[LINKS].position[0]) < 6 && fabsf (chain[LINKS].position[2] - (300 - 8 * LINKS)) < 4);

		enum { SIDE = 4, COUNT = SIDE * SIDE };
		phys_particle_t lump[COUNT];
		static phys_link_t braces[COUNT * COUNT];
		uint32_t		brace_count = 0;
		for (int i = 0; i < COUNT; ++i) lump[i] = (phys_particle_t){{(float)(i % SIDE) * 6, (float)(i / SIDE) * 6, 60 + (float)(i % 3) * 5}, {400, 30, 0}, 1, 2};
		for (int i = 0; i < COUNT; ++i)
			for (int j = i + 1; j < COUNT; ++j)
			{
				const float d = Distance (&lump[i], &lump[j]);
				if (d < 13) braces[brace_count++] = (phys_link_t){(uint16_t)i, (uint16_t)j, d, d};
			}
		room_t room = {true, true, 0};
		Phys_DefaultSettings (&s);
		Phys_Init (&body, lump, COUNT, braces, brace_count);
		float fastest = 0;
		int	  frames = 0;
		for (; frames < 1200 && !body.resting; ++frames)
		{
			Phys_Advance (&body, &s, 1.0f / 72, Room, &room);
			for (int i = 0; i < COUNT; ++i)
			{
				const float speed = sqrtf (lump[i].velocity[0] * lump[i].velocity[0] + lump[i].velocity[1] * lump[i].velocity[1] + lump[i].velocity[2] * lump[i].velocity[2]);
				if (speed > fastest) fastest = speed;
				assert (lump[i].position[2] >= 0 && lump[i].position[0] <= 100.01f && isfinite (lump[i].position[1]));
			}
		}
		printf ("braced body of %d: at rest after %d frames, never faster than %.0f, worst link %.2f\n", COUNT, frames, fastest, Phys_WorstLink (&body));
		assert (body.resting && frames < 1200 && fastest < 900 && Phys_WorstLink (&body) < 1.5f);
	}

	/* A call does no more than its budget of steps and does not owe the
	 * rest; time is stepped in whole steps, so a second in 60 calls and in
	 * 240 is the same second. */
	{
		phys_particle_t p = {{0, 0, 0}, {0, 0, 0}, 1, 0};
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		Phys_Init (&body, &p, 1, NULL, 0);
		assert (Phys_Advance (&body, &s, 1.0f, NULL, NULL) == 4 && body.owed < s.step);
		assert (Phys_Advance (&body, &s, s.step * 0.4f, NULL, NULL) == 0 || body.owed < s.step);
		phys_particle_t slow = {{0, 0, 0}, {30, 0, 0}, 1, 0}, fast = {{0, 0, 0}, {30, 0, 0}, 1, 0};
		phys_body_t		a, b;
		s.most_steps = 16;
		Phys_Init (&a, &slow, 1, NULL, 0);
		Phys_Init (&b, &fast, 1, NULL, 0);
		int steps_a = 0, steps_b = 0;
		for (int i = 0; i < 60; ++i) steps_a += Phys_Advance (&a, &s, 1.0f / 60, NULL, NULL);
		for (int i = 0; i < 240; ++i) steps_b += Phys_Advance (&b, &s, 1.0f / 240, NULL, NULL);
		assert (abs (steps_a - steps_b) <= 1 && steps_a >= 119 && steps_a <= 120);
		if (steps_a == steps_b) assert (fabsf (slow.position[2] - fast.position[2]) < 1e-2f && fabsf (slow.position[0] - fast.position[0]) < 1e-3f);
	}

	/* Nothing, no time, a time that is no number, or more particles than a
	 * body may have: nothing is done. */
	{
		phys_particle_t p = {{0, 0, 0}, {0, 0, 0}, 1, 0};
		static phys_particle_t crowd[PHYS_MOST_PARTICLES + 1];
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		Phys_Init (&body, &p, 1, NULL, 0);
		assert (Phys_Advance (NULL, &s, 1, NULL, NULL) == 0 && Phys_Advance (&body, NULL, 1, NULL, NULL) == 0);
		assert (Phys_Advance (&body, &s, 0, NULL, NULL) == 0 && Phys_Advance (&body, &s, NAN, NULL, NULL) == 0 && Phys_Advance (&body, &s, -1, NULL, NULL) == 0);
		s.step = 0;
		assert (Phys_Advance (&body, &s, 1, NULL, NULL) == 0 && p.position[2] == 0);
		Phys_DefaultSettings (&s);
		for (int i = 0; i <= PHYS_MOST_PARTICLES; ++i) crowd[i].inverse_mass = 1;
		Phys_Init (&body, crowd, PHYS_MOST_PARTICLES + 1, NULL, 0);
		assert (Phys_Advance (&body, &s, 1, NULL, NULL) == 0 && crowd[0].position[2] == 0);
		Phys_Init (&body, NULL, 5, NULL, 5);
		assert (body.particle_count == 0 && body.link_count == 0 && Phys_Advance (&body, &s, 1, NULL, NULL) == 0);
		Phys_Init (NULL, &p, 1, NULL, 0);
		Phys_Push (NULL, s.gravity);
		assert (Phys_WorstLink (NULL) == 0);
	}
	/* What lies on a floor is not pushed into it by what is linked to it. A
	 * rod stands on end, its foot on the floor, and its top is struck
	 * downward: the foot stays on the floor through the rounds, so the rod
	 * ends the step its own length. Were the foot pushed under and put back
	 * afterwards, the rod would be left stretched by what the floor undid. */
	{
		room_t			room = {true, false, 0};
		phys_particle_t p[2] = {{{0, 0, 3}, {0, 0, 0}, 1, 3}, {{0, 0, 13}, {0, 0, 0}, 1, 0}};
		phys_link_t		rod = {0, 1, 10, 10};
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		s.rest_time = 1e9f;
		Phys_Init (&body, p, 2, &rod, 1);
		for (int i = 0; i < 4; ++i)
			Phys_Advance (&body, &s, s.step, Room, &room);
		assert (p[0].touching && p[0].surface[2] == 1 && fabsf (p[0].surface_at - 3) < 1e-3f && !p[1].touching);
		p[1].velocity[2] = -240;
		Phys_Advance (&body, &s, s.step, Room, &room);
		printf ("a rod struck down on a floor: foot at %.4f, %.4f from its length, its top at %.1f a second\n", p[0].position[2], Phys_WorstLink (&body), p[1].velocity[2]);
		assert (p[0].position[2] > 2.999f && Phys_WorstLink (&body) < 0.05f && fabsf (p[1].velocity[2]) < 10);
		/* The floor goes down under it, 5 units, and it is carried down
		 * with the floor: the surface it is held to goes too. It is at rest
		 * on the floor where the floor now is, and is not thrown up to
		 * where the floor was. */
		{
			const float down[3] = {0, 0, -5}, bad[3] = {0, NAN, 0};
			room.height = -5;
			Phys_Carry (&body, 0, down);
			Phys_Carry (&body, 1, down);
			Phys_Carry (&body, 0, bad);
			Phys_Carry (&body, 7, down);
			Phys_Carry (NULL, 0, down);
			assert (fabsf (p[0].position[2] + 2) < 1e-3f && fabsf (p[0].surface_at + 2) < 1e-3f && p[0].touching);
			p[0].velocity[2] = p[1].velocity[2] = 0;
			float highest = -100;
			for (int i = 0; i < 12; ++i)
			{
				Phys_Advance (&body, &s, s.step, Room, &room);
				if (p[0].position[2] > highest) highest = p[0].position[2];
				assert (fabsf (p[0].velocity[2]) < 8 && fabsf (p[1].velocity[2]) < 8);
			}
			assert (highest < -1.9f && fabsf (p[0].position[2] + 2) < 0.05f && p[0].touching && fabsf (p[0].surface_at + 2) < 0.05f);
			/* Put somewhere by hand, it is against nothing there until a step finds it is. */
			const float up[3] = {0, 0, 30};
			Phys_Place (&body, 0, up);
			Phys_Place (&body, 0, bad);
			Phys_Place (&body, 9, up);
			assert (p[0].position[2] == 30 && !p[0].touching);
			room.height = 0;
		}
		/* Off the floor it is against nothing, and is held to nothing. */
		p[0].position[2] = p[1].position[2] = 50;
		p[1].position[0] = 10;
		Phys_Advance (&body, &s, s.step, Room, &room);
		assert (!p[0].touching);
	}

	/* A limit on twist: two pairs of particles across an axis, a pair of
	 * hips and a pair of shoulders on a spine, each pair held to its end
	 * of the spine by rods. The upper pair may turn half a radian against
	 * the lower either way. */
	{
		enum { LOW, HIGH, LOW_A, LOW_B, HIGH_A, HIGH_B, COUNT };
		const float		bind[COUNT][3] = {{0, 0, 0}, {0, 0, 20}, {-5, 0, 0}, {5, 0, 0}, {-5, 0, 20}, {5, 0, 20}};
		phys_particle_t p[COUNT];
		phys_link_t		rods[7] = {{LOW, HIGH, 20, 20}, {LOW, LOW_A, 5, 5}, {LOW, LOW_B, 5, 5}, {LOW_A, LOW_B, 10, 10}, {HIGH, HIGH_A, 5, 5}, {HIGH, HIGH_B, 5, 5}, {HIGH_A, HIGH_B, 10, 10}};
		phys_twist_t	twist = {.low = LOW, .high = HIGH, .low_pair = {LOW_A, LOW_B}, .high_pair = {HIGH_A, HIGH_B}, .limit = 0.5f};
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		s.gravity[2] = 0;
		s.drag = 0;
		s.rest_time = 1e9f;
		s.rest_still = 0;
		s.most_steps = 100000;
		assert (Phys_MeasureTwist (&twist, bind, COUNT) && fabsf (twist.rest_cos - 1) < 1e-6f && fabsf (twist.rest_sin) < 1e-6f);
/* the upper pair turned by `angle` about the spine */
#define TURNED(angle) \
	do \
	{ \
		memset (p, 0, sizeof (p)); \
		for (int i = 0; i < COUNT; ++i) \
		{ \
			memcpy (p[i].position, bind[i], sizeof (bind[i])); \
			p[i].inverse_mass = 1; \
		} \
		for (int i = HIGH_A; i <= HIGH_B; ++i) \
		{ \
			p[i].position[0] = bind[i][0] * cosf (angle); \
			p[i].position[1] = bind[i][0] * sinf (angle); \
		} \
		Phys_Init (&body, p, COUNT, rods, 7); \
		Phys_SetTwists (&body, &twist, 1); \
	} while (0)
		/* Within the limit nothing is out and nothing is moved. */
		TURNED (0.4f);
		assert (fabsf (Phys_TwistAngle (&body, 0) - 0.4f) < 1e-4f && Phys_WorstTwist (&body) == 0);
		Phys_Advance (&body, &s, 0.25f, NULL, NULL);
		assert (fabsf (Phys_TwistAngle (&body, 0) - 0.4f) < 1e-3f && fabsf (p[LOW_B].position[1]) < 1e-3f);
		/* Turned 80 degrees it is brought back to the limit, the two pairs
		 * turning toward each other by as much: the lower pair has turned
		 * too, the middle of it all is where it was, and the rods are their
		 * lengths. The other way round it comes back to the other limit. */
		for (int way = -1; way <= 1; way += 2)
		{
			TURNED (1.396f * (float)way);
			assert (fabsf (Phys_TwistAngle (&body, 0) - 1.396f * (float)way) < 1e-3f && fabsf (Phys_WorstTwist (&body) - 0.896f) < 1e-3f);
			float before[3] = {0, 0, 0}, after[3] = {0, 0, 0};
			for (int i = 0; i < COUNT; ++i)
				for (int k = 0; k < 3; ++k)
					before[k] += p[i].position[k];
			float furthest = 0;
			for (int i = 0; i < 120; ++i)
			{
				Phys_Advance (&body, &s, 1.0f / 120, NULL, NULL);
				if (Phys_WorstLink (&body) > furthest) furthest = Phys_WorstLink (&body);
			}
			for (int i = 0; i < COUNT; ++i)
				for (int k = 0; k < 3; ++k)
					after[k] += p[i].position[k];
			const float lower = atan2f (p[LOW_B].position[1] - p[LOW_A].position[1], p[LOW_B].position[0] - p[LOW_A].position[0]);
			printf ("twist: turned %.0f degrees, the pairs lie %.1f apart after a second, the lower having turned %.1f; rods %.3f out at most\n", 80.0f * (float)way,
				Phys_TwistAngle (&body, 0) * 57.29578f, lower * 57.29578f, furthest);
			assert (fabsf (Phys_TwistAngle (&body, 0)) < 0.5f + 0.02f && Phys_TwistAngle (&body, 0) * (float)way > 0.2f && furthest < 0.3f);
			/* the middle of it all has gone nowhere to speak of: a seventh of a unit in a second of spinning */
			assert (lower * (float)way > 0.2f);
			for (int k = 0; k < 3; ++k)
				assert (fabsf (after[k] - before[k]) / COUNT < 0.15f);
		}
		/* A lower pair that cannot be moved leaves it all to the upper. */
		TURNED (1.396f);
		p[LOW_A].inverse_mass = p[LOW_B].inverse_mass = p[LOW].inverse_mass = 0;
		Phys_Advance (&body, &s, 1.0f, NULL, NULL);
		assert (fabsf (Phys_TwistAngle (&body, 0)) < 0.52f && p[LOW_B].position[1] == 0 && p[LOW_B].position[0] == 5);
		/* It is measured from how the pairs lay: pairs drawn a quarter turn
		 * apart are at nought there. */
		{
			float		 crossed[COUNT][3];
			phys_twist_t other = twist;
			memcpy (crossed, bind, sizeof (crossed));
			crossed[HIGH_A][0] = 0;
			crossed[HIGH_A][1] = -5;
			crossed[HIGH_B][0] = 0;
			crossed[HIGH_B][1] = 5;
			assert (Phys_MeasureTwist (&other, (const float (*)[3])crossed, COUNT) && fabsf (other.rest_cos) < 1e-6f && fabsf (other.rest_sin - 1) < 1e-6f);
			TURNED (1.5708f);
			Phys_SetTwists (&body, &other, 1);
			assert (fabsf (Phys_TwistAngle (&body, 0)) < 1e-3f && Phys_WorstTwist (&body) == 0);
			/* What cannot be measured: a pair along the spine, a spine of no length, a particle that is not there. */
			memcpy (crossed, bind, sizeof (crossed));
			crossed[HIGH_A][0] = crossed[HIGH_B][0] = 0;
			crossed[HIGH_B][2] = 30;
			const phys_twist_t was = other;
			assert (!Phys_MeasureTwist (&other, (const float (*)[3])crossed, COUNT));
			memcpy (crossed, bind, sizeof (crossed));
			crossed[HIGH][2] = 0;
			assert (!Phys_MeasureTwist (&other, (const float (*)[3])crossed, COUNT) && !Phys_MeasureTwist (&other, bind, HIGH_B) && !Phys_MeasureTwist (NULL, bind, COUNT));
			assert (!Phys_MeasureTwist (&other, NULL, COUNT) && !memcmp (&other, &was, sizeof (other)));
		}
		/* No more than a body may have, none of none, and none that is not there. */
		Phys_SetTwists (&body, &twist, PHYS_MOST_TWISTS + 3);
		assert (body.twist_count == PHYS_MOST_TWISTS);
		Phys_SetTwists (&body, &twist, 1);
		assert (Phys_TwistAngle (&body, 3) == 0 && Phys_TwistAngle (NULL, 0) == 0 && Phys_WorstTwist (NULL) == 0);
		Phys_SetTwists (&body, NULL, 1);
		assert (body.twist_count == 0 && Phys_WorstTwist (&body) == 0);
		Phys_SetTwists (NULL, &twist, 1);
#undef TURNED
	}

	/* Bones: stretches between particles, kept from passing through each
	 * other. How near two stretches come: crossed ones, by how far one is
	 * above the other; ones end to end, by the gap; ones side by side, by
	 * how far apart they run; and a stretch of no length is a place. */
	{
		const float a0[3] = {-10, 0, 0}, a1[3] = {10, 0, 0}, b0[3] = {0, -10, 7}, b1[3] = {0, 10, 7}, c0[3] = {14, 3, 0}, c1[3] = {30, 3, 0};
		const float d0[3] = {-10, 5, 0}, d1[3] = {10, 5, 0}, e[3] = {4, 0, 3};
		assert (fabsf (Phys_BonesApart (a0, a1, b0, b1) - 7) < 1e-4f && fabsf (Phys_BonesApart (a0, a1, c0, c1) - 5) < 1e-4f);
		assert (fabsf (Phys_BonesApart (a0, a1, d0, d1) - 5) < 1e-4f && fabsf (Phys_BonesApart (a0, a1, e, e) - 3) < 1e-4f && fabsf (Phys_BonesApart (e, e, b0, b1) - 4.0f * sqrtf (2)) < 1e-4f);
		assert (Phys_BonesApart (e, e, e, e) == 0 && Phys_BonesApart (NULL, a1, b0, b1) == 0);
		/* One bone is held still along x; another, across it and above, is
		 * thrown down at it. It stops on it, four units off, middle to
		 * middle, and level. Told to let the other through, or sharing an
		 * end with it, it goes on down. */
		for (int kind = 0; kind < 3; ++kind)
		{
			phys_particle_t p[4] = {{{-10, 0, 0}, {0, 0, 0}, 0, 0}, {{10, 0, 0}, {0, 0, 0}, 0, 0}, {{0, -10, 10}, {0, 0, -100}, 1, 0}, {{0, 10, 10}, {0, 0, -100}, 1, 0}};
			phys_link_t		rods[2] = {{0, 1, 20, 20}, {2, 3, 20, 20}};
			phys_bone_t		bones[2] = {{0, 1, 0}, {2, 3, kind == 1 ? 1u : 0u}};
			phys_body_t		body;
			phys_settings_t s;
			Phys_DefaultSettings (&s);
			s.gravity[2] = 0;
			s.drag = 0;
			s.rest_time = 1e9f;
			s.rest_still = 0;
			s.most_steps = 100000;
			if (kind == 2)
			{
				/* a corner: the second bone begins where the first ends */
				bones[1].a = 1;
				rods[1].a = 1;
				p[3].position[0] = 10;
				p[3].position[1] = 20;
				p[3].position[2] = 0;
			}
			Phys_Init (&body, p, 4, rods, 2);
			Phys_SetBones (&body, bones, 2, 4);
			assert (body.bone_count == 2 && body.bone_apart == 4);
			float deepest = 0, lowest = 100;
			for (int i = 0; i < 60; ++i)
			{
				Phys_Advance (&body, &s, 1.0f / 120, NULL, NULL);
				if (Phys_WorstBones (&body) > deepest) deepest = Phys_WorstBones (&body);
				if (p[2].position[2] < lowest) lowest = p[2].position[2];
			}
			if (kind == 0)
			{
				printf ("bones: one thrown at another came within %.2f of it, %.2f in at most, and went back up at %.0f a second\n", lowest, deepest, p[2].velocity[2]);
				assert (lowest > 3.4f && lowest < 4.1f && fabsf (p[2].position[2] - p[3].position[2]) < 0.05f && deepest < 1.0f && Phys_WorstBones (&body) == 0);
				/* it comes off slower than it came, and the one held still is where it was */
				assert (p[2].velocity[2] >= 0 && p[2].velocity[2] < 60 && Phys_WorstLink (&body) < 0.05f && p[0].position[2] == 0);
			}
			else if (kind == 1)
				assert (p[2].position[2] < -30 && deepest == 0);
			else
				/* it swings on round the end they share */
				assert (p[3].position[2] < -5 && deepest == 0);
		}
		/* No bones of none, of no thickness, or more than a body may have. */
		phys_body_t	 body;
		phys_bone_t	 bones[2] = {{0, 1, 0}, {2, 3, 0}};
		Phys_Init (&body, NULL, 0, NULL, 0);
		Phys_SetBones (&body, bones, 2, 0);
		assert (body.bone_count == 0 && Phys_WorstBones (&body) == 0);
		Phys_SetBones (&body, NULL, 2, 4);
		assert (body.bone_count == 0);
		Phys_SetBones (&body, bones, PHYS_MOST_BONES + 9, 4);
		assert (body.bone_count == PHYS_MOST_BONES);
		Phys_SetBones (NULL, bones, 2, 4);
	}

	/* Coming to rest. A particle that is shaken about a place, faster than
	 * a body at rest may go but never far from where it was, is at rest
	 * after the time a quiet body takes; one that goes steadily on, slower
	 * than it was shaken, never is. And a body most of which lies still
	 * while one part of it is swung far to and fro is at rest when its
	 * middle has been where it is for long enough, and not before. */
	{
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		s.gravity[2] = 0;
		s.drag = 0;
		s.most_steps = 100000;
		for (int steady = 0; steady < 2; ++steady)
		{
			phys_particle_t p = {{0, 0, 50}, {0, 0, 0}, 1, 0};
			phys_body_t		body;
			Phys_Init (&body, &p, 1, NULL, 0);
			int steps = 0;
			for (; steps < 600 && !body.resting; ++steps)
			{
				p.velocity[0] = steady ? 20.0f : (steps & 1 ? -40.0f : 40.0f);
				Phys_Advance (&body, &s, s.step, NULL, NULL);
			}
			if (steady) assert (!body.resting && p.position[0] > 90);
			else
				assert (body.resting && steps >= 70 && steps <= 76 && fabsf (p.position[0]) < 0.5f);
		}
		for (int patient = 0; patient < 2; ++patient)
		{
			enum { COUNT = 9 };
			phys_particle_t p[COUNT];
			phys_body_t		body;
			memset (p, 0, sizeof (p));
			for (int i = 0; i < COUNT; ++i)
			{
				p[i].position[0] = (float)i * 10;
				p[i].inverse_mass = 1;
			}
			Phys_Init (&body, p, COUNT, NULL, 0);
			s.rest_still = patient ? 0.0f : 3.0f;
			int steps = 0;
			for (; steps < 1200 && !body.resting; ++steps)
			{
				/* eight units each way, a hundred a second */
				p[COUNT - 1].velocity[2] = (steps / 10) & 1 ? -100.0f : 100.0f;
				Phys_Advance (&body, &s, s.step, NULL, NULL);
			}
			if (patient) assert (!body.resting);
			else
			{
				assert (body.resting && steps >= 355 && steps <= 365);
				/* Woken, it has all that time to wait again. */
				Phys_Wake (&body);
				p[COUNT - 1].velocity[2] = 100;
				Phys_Advance (&body, &s, s.step, NULL, NULL);
				assert (!body.resting && body.still < 0.1f);
			}
		}
		s.rest_still = 3.0f;
	}

	/* A hinge: a leg hung from three particles that are held still. The
	 * thigh goes down from the hip, the shin on down from the knee, bent a
	 * little so that the foot is behind the line of the thigh: the knee's
	 * axis is along -x, and the shin may swing back to -y and not forward. */
	{
		enum { F0, F1, F2, HIP, KNEE, FOOT, TOE, COUNT };
		const float		bind[COUNT][3] = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {3, 0, 0}, {3, 1, -12}, {3, 0, -24}, {3, 1.5f, -36}};
		phys_particle_t p[COUNT];
		const float		thigh = sqrtf (145), shin = sqrtf (145), foot = sqrtf (144 + 2.25f);
		phys_link_t		links[3] = {{HIP, KNEE, thigh, thigh}, {KNEE, FOOT, shin, shin}, {FOOT, TOE, foot, foot}};
		phys_hinge_t	hinges[2];
		phys_body_t		body;
		phys_settings_t s;
		Phys_DefaultSettings (&s);
		s.gravity[2] = 0;
		s.drag = 0;
		s.rest_time = 1e9f;
		s.most_steps = 100000;
#define LEG() \
	do \
	{ \
		memset (p, 0, sizeof (p)); \
		for (int i = 0; i < COUNT; ++i) \
		{ \
			memcpy (p[i].position, bind[i], sizeof (bind[i])); \
			p[i].inverse_mass = i > HIP ? 1.0f : 0.0f; \
		} \
		Phys_Init (&body, p, COUNT, links, 3); \
		Phys_SetHinges (&body, hinges, 2); \
	} while (0)
		memset (hinges, 0, sizeof (hinges));
		hinges[0] = (phys_hinge_t){.above = HIP, .at = KNEE, .below = FOOT, .frame = {F0, F1, F2}, .follows = -1};
		hinges[1] = (phys_hinge_t){.above = KNEE, .at = FOOT, .below = TOE, .follows = 0};
		float axis[3], second[3];
		assert (Phys_MeasureHinge (&hinges[0], bind, COUNT, NULL, axis));
		assert (fabsf (axis[0] + 1) < 1e-5f && fabsf (axis[1]) < 1e-5f && fabsf (axis[2]) < 1e-5f);
		/* The ankle bends the other way: its axis is the knee's turned right round. */
		assert (Phys_MeasureHinge (&hinges[1], bind, COUNT, axis, second));
		assert (fabsf (second[0] - 1) < 1e-5f && fabsf (hinges[1].turn_cos + 1) < 1e-5f && fabsf (hinges[1].turn_sin) < 1e-5f);
		/* As it was measured, nothing is out and nothing is moved. */
		LEG ();
		assert (Phys_WorstHinge (&body) < 1e-4f && Phys_HingeAxis (&body, 0, axis) && fabsf (axis[0] + 1) < 1e-5f);
		assert (Phys_HingeAxis (&body, 1, second) && fabsf (second[0] - 1) < 1e-5f && !Phys_HingeAxis (&body, 2, second));
		Phys_Advance (&body, &s, 0.5f, NULL, NULL);
		for (int i = 0; i < COUNT; ++i)
			assert (fabsf (p[i].position[0] - bind[i][0]) < 1e-3f && fabsf (p[i].position[1] - bind[i][1]) < 1e-3f && fabsf (p[i].position[2] - bind[i][2]) < 1e-3f);
		/* The foot put out to the side comes back into the plane the knee
		 * bends in, with the bones the length they were. */
		LEG ();
		p[FOOT].position[0] += 6;
		p[TOE].position[0] += 9;
		assert (Phys_WorstHinge (&body) > 5);
		Phys_Advance (&body, &s, 0.5f, NULL, NULL);
		printf ("hinge: a foot 6 out of its plane is %.4f out after half a second, links %.4f\n", Phys_WorstHinge (&body), Phys_WorstLink (&body));
		assert (Phys_WorstHinge (&body) < 0.05f && Phys_WorstLink (&body) < 0.05f);
		/* The thigh gave a little too, and took the axis with it: the foot is nearer under the knee, not on the old plane. */
		assert (fabsf (p[FOOT].position[0] - p[KNEE].position[0]) < 3.0f && fabsf (p[KNEE].position[0] - 3) > 0.2f);
		/* Thrown forward, the way a knee does not bend, the shin stops at
		 * straight; thrown back, it swings freely. */
		for (int back = 0; back < 2; ++back)
		{
			LEG ();
			p[FOOT].velocity[1] = p[TOE].velocity[1] = back ? -300.0f : 300.0f;
			/* The sine of how far the knee is bent the way it bends: below
			 * nought it is past straight. */
			float least = 1, most = -1, out = 0, sine = 0;
			for (int i = 0; i < 90; ++i)
			{
				Phys_Advance (&body, &s, 1.0f / 120, NULL, NULL);
				const float *h = p[HIP].position, *k = p[KNEE].position, *f = p[FOOT].position;
				const float	 u[3] = {k[0] - h[0], k[1] - h[1], k[2] - h[2]}, d[3] = {f[0] - k[0], f[1] - k[1], f[2] - k[2]};
				sine = -(u[1] * d[2] - u[2] * d[1]) / (thigh * shin);
				if (sine < least) least = sine;
				if (sine > most) most = sine;
				if (Phys_WorstHinge (&body) > out) out = Phys_WorstHinge (&body);
				assert (Phys_WorstLink (&body) < 0.5f);
			}
			printf ("hinge: thrown %s, the knee went from %.1f to %.1f degrees bent, and was %.2f out at most\n", back ? "back" : "forward", asinf (least) * 57.2958f,
				asinf (most > 1 ? 1 : most) * 57.2958f, out);
			/* Forward it is stopped at straight, give or take what one step
			 * carries it. Back it bends a long way and is never out, and
			 * swinging forward again it stops at straight too. */
			if (!back) assert (least > -0.2f && sine > -0.06f && most < 0.3f);
			else
				assert (most > 0.5f && out < 0.01f && least > -0.01f);
		}
		/* The hinge is carried by what it hangs from: all of it turned a
		 * quarter about z, the axis is turned too and nothing is out. */
		LEG ();
		for (int i = 0; i < COUNT; ++i)
		{
			p[i].position[0] = -bind[i][1];
			p[i].position[1] = bind[i][0];
		}
		assert (Phys_HingeAxis (&body, 0, axis) && fabsf (axis[0]) < 1e-5f && fabsf (axis[1] + 1) < 1e-5f && Phys_WorstHinge (&body) < 1e-4f);
		/* And by the least turn that takes its bone to where it lies. The
		 * thigh swung about the axis keeps the axis; swung out to the side,
		 * along x, the axis goes to where the thigh was. */
		LEG ();
		p[KNEE].position[1] = thigh;
		p[KNEE].position[2] = 0;
		assert (Phys_HingeAxis (&body, 0, axis) && fabsf (axis[0] + 1) < 1e-5f && fabsf (axis[1]) < 1e-5f);
		p[KNEE].position[0] = 3 + thigh;
		p[KNEE].position[1] = 0;
		assert (Phys_HingeAxis (&body, 0, axis) && fabsf (axis[0]) < 1e-5f && fabsf (axis[1] - 1 / thigh) < 1e-5f && fabsf (axis[2] + 12 / thigh) < 1e-5f);
		/* A thigh that points right back the way it did has no such turn:
		 * the hinge has no axis, the one that follows it has none, and a
		 * foot out to the side is left there. */
		LEG ();
		p[KNEE].position[1] = -1;
		p[KNEE].position[2] = 12;
		p[FOOT].position[0] = 3 + shin;
		p[FOOT].position[1] = -1;
		p[FOOT].position[2] = 12;
		p[TOE].position[0] = 3 + shin + foot;
		p[TOE].position[1] = -1;
		p[TOE].position[2] = 12;
		assert (!Phys_HingeAxis (&body, 0, axis) && !Phys_HingeAxis (&body, 1, axis) && Phys_WorstHinge (&body) == 0);
		Phys_Advance (&body, &s, 0.25f, NULL, NULL);
		assert (fabsf (p[FOOT].position[0] - 3 - shin) < 1e-3f && fabsf (p[TOE].position[2] - 12) < 1e-3f);
		/* What cannot be measured: three in a line, a frame in a line, one
		 * that follows nothing given, places that are not there. */
		{
			const float	 line[COUNT][3] = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {3, 0, 0}, {3, 0, -12}, {3, 0, -24}, {3, 0, -36}};
			const float	 flat[COUNT][3] = {{0, 0, 0}, {10, 0, 0}, {20, 0, 0}, {3, 0, 0}, {3, 1, -12}, {3, 0, -24}, {3, 1.5f, -36}};
			phys_hinge_t h = hinges[0], was = hinges[0];
			assert (!Phys_MeasureHinge (&h, line, COUNT, NULL, NULL) && !Phys_MeasureHinge (&h, flat, COUNT, NULL, NULL) && !Phys_MeasureHinge (&h, bind, FOOT, NULL, NULL));
			assert (!Phys_MeasureHinge (NULL, bind, COUNT, NULL, NULL) && !Phys_MeasureHinge (&h, NULL, COUNT, NULL, NULL) && !memcmp (&h, &was, sizeof (h)));
			h = hinges[1];
			assert (!Phys_MeasureHinge (&h, bind, COUNT, NULL, NULL));
			const float along[3] = {0, -1, -12};
			assert (!Phys_MeasureHinge (&h, bind, COUNT, along, NULL));
		}
		/* A hinge bends a limb and does not throw it: with the hip free
		 * too, a foot put out to the side is brought back by all three
		 * joints moving, and the middle of the three stays where it was. */
		{
			LEG ();
			Phys_SetHinges (&body, hinges, 1);
			p[HIP].inverse_mass = 1;
			p[FOOT].position[0] += 6;
			p[TOE].inverse_mass = 0;
			phys_link_t two[2] = {links[0], links[1]};
			body.links = two;
			body.link_count = 2;
			float before[3] = {0, 0, 0}, after[3] = {0, 0, 0};
			for (int i = HIP; i <= FOOT; ++i)
				for (int k = 0; k < 3; ++k)
					before[k] += p[i].position[k] / 3;
			Phys_Advance (&body, &s, 0.5f, NULL, NULL);
			for (int i = HIP; i <= FOOT; ++i)
				for (int k = 0; k < 3; ++k)
					after[k] += p[i].position[k] / 3;
			assert (Phys_WorstHinge (&body) < 0.05f && fabsf (p[HIP].position[0] - 3) > 0.2f);
			assert (fabsf (after[0] - before[0]) < 1e-3f && fabsf (after[1] - before[1]) < 1e-3f && fabsf (after[2] - before[2]) < 1e-3f);
			body.links = links;
			body.link_count = 3;
		}
		/* A hinge that follows another may lie at any angle to it: a toe
		 * that bends to the side has its axis near a quarter turn from the knee's. */
		{
			float		 aside[COUNT][3];
			phys_hinge_t toe = hinges[1];
			memcpy (aside, bind, sizeof (aside));
			aside[TOE][0] = 9;
			aside[TOE][1] = 0;
			aside[TOE][2] = -35;
			const float knee[3] = {-1, 0, 0};
			float		measured[3];
			assert (Phys_MeasureHinge (&toe, (const float (*)[3])aside, COUNT, knee, measured));
			assert (fabsf (toe.turn_cos) < 0.2f && fabsf (toe.turn_sin) > 0.97f && fabsf (measured[0]) < 0.2f && fabsf (measured[1]) > 0.97f);
			LEG ();
			const phys_hinge_t was = hinges[1];
			hinges[1] = toe;
			memcpy (p[TOE].position, aside[TOE], sizeof (aside[TOE]));
			assert (Phys_HingeAxis (&body, 1, axis) && fabsf (axis[0] - measured[0]) < 1e-4f && fabsf (axis[1] - measured[1]) < 1e-4f && fabsf (axis[2] - measured[2]) < 1e-4f);
			assert (Phys_WorstHinge (&body) < 1e-4f);
			hinges[1] = was;
		}
		/* A thigh that may turn about itself, by 45 degrees either way: the
		 * shin, bent a right angle, may point anywhere within that of the
		 * way the knee bends. At 30 degrees aside it is left alone, and the
		 * axis the knee is bending about is turned 30 degrees with it. At 70
		 * it is brought back within 45. */
		for (int wide = 0; wide < 2; ++wide)
		{
			const float aside = (wide ? 70.0f : 30.0f) / 57.29578f;
			LEG ();
			Phys_SetHinges (&body, hinges, 1);
			hinges[0].twist = 1;
			p[KNEE].position[1] = 0;
			p[KNEE].position[2] = -thigh;
			p[FOOT].position[0] = 3 - shin * sinf (aside);
			p[FOOT].position[1] = -shin * cosf (aside);
			p[FOOT].position[2] = -thigh;
			p[TOE].position[0] = p[FOOT].position[0];
			p[TOE].position[1] = p[FOOT].position[1];
			p[TOE].position[2] = -thigh - foot;
			assert (Phys_HingeAxis (&body, 0, axis));
			if (!wide)
			{
				assert (Phys_WorstHinge (&body) == 0 && fabsf (axis[0] + cosf (aside)) < 1e-4f && fabsf (axis[1] - sinf (aside)) < 1e-4f && fabsf (axis[2]) < 1e-4f);
				Phys_Advance (&body, &s, 0.25f, NULL, NULL);
				assert (fabsf (p[FOOT].position[0] - 3 + shin * sinf (aside)) < 1e-3f && fabsf (p[KNEE].position[2] + thigh) < 1e-3f);
			}
			else
			{
				assert (fabsf (Phys_WorstHinge (&body) - shin * sinf (25 / 57.29578f)) < 1e-3f);
				Phys_Advance (&body, &s, 1.0f, NULL, NULL);
				const float *k = p[KNEE].position, *f = p[FOOT].position, *h = p[HIP].position;
				/* across the thigh, the shin lies 45 degrees from where the hinge's own axis says it bends */
				assert (Phys_WorstHinge (&body) < 0.02f && Phys_WorstLink (&body) < 0.02f && Phys_HingeAxis (&body, 0, axis));
				const float up[3] = {(k[0] - h[0]) / thigh, (k[1] - h[1]) / thigh, (k[2] - h[2]) / thigh}, d[3] = {f[0] - k[0], f[1] - k[1], f[2] - k[2]};
				assert (fabsf (axis[0] * d[0] + axis[1] * d[1] + axis[2] * d[2]) < 0.05f && fabsf (axis[0] * up[0] + axis[1] * up[1] + axis[2] * up[2]) < 1e-3f);
				hinges[0].twist = 0;
				float plain[3];
				assert (Phys_HingeAxis (&body, 0, plain));
				printf ("hinge: a shin 70 degrees aside of a knee that may turn 45 is brought to %.1f\n", acosf (axis[0] * plain[0] + axis[1] * plain[1] + axis[2] * plain[2]) * 57.29578f);
				/* to within the 45, and carried a little further in by its own going */
				assert (axis[0] * plain[0] + axis[1] * plain[1] + axis[2] * plain[2] > 0.70f && axis[0] * plain[0] + axis[1] * plain[1] + axis[2] * plain[2] < 0.9f);
			}
			hinges[0].twist = 0;
		}
		/* No more hinges than a body may have are held to, and none of none. */
		Phys_SetHinges (&body, hinges, PHYS_MOST_HINGES + 5);
		assert (body.hinge_count == PHYS_MOST_HINGES);
		Phys_SetHinges (&body, NULL, 2);
		assert (body.hinge_count == 0 && Phys_WorstHinge (&body) == 0 && !Phys_HingeAxis (&body, 0, axis));
		Phys_SetHinges (NULL, hinges, 2);
		/* A body at rest is woken. */
		body.resting = true;
		body.quiet = 3;
		Phys_Wake (&body);
		Phys_Wake (NULL);
		assert (!body.resting && body.quiet == 0);
#undef LEG
	}
	puts ("PASS: bodies of particles and links");
	return 0;
}
