#include "phys_body.h"

#include <math.h>
#include <string.h>

/* How far a particle is put back from a surface it met, so that the next
 * trace starts in the open. */
#define PHYS_SKIN 0.05f
/* Times a particle may be stopped and sent along a surface in one step: a
 * floor and a wall, and the corner between them. */
#define PHYS_BUMPS 3
/* The furthest a hinge puts a joint back in one round, in units. */
#define PHYS_HINGE_MEND 0.3f
/* The furthest two bones are parted in one step, in units: enough to stop a
 * limb thrown at another. */
#define PHYS_BONE_MEND 1.0f

void Phys_DefaultSettings (phys_settings_t *s)
{
	if (!s) return;
	memset (s, 0, sizeof (*s));
	s->gravity[2] = -800.0f;
	s->step = 1.0f / 120.0f;
	s->most_steps = 4;
	s->rounds = 6;
	s->drag = 0.05f;
	s->friction = 0.3f;
	s->bounce = 0.1f;
	s->rest_speed = 6.0f;
	s->rest_drift = 1.5f;
	s->rest_time = 0.6f;
	s->rest_still = 3.0f;
}

void Phys_Init (phys_body_t *body, phys_particle_t *particles, uint32_t particle_count, phys_link_t *links, uint32_t link_count)
{
	if (!body) return;
	memset (body, 0, sizeof (*body));
	body->particles = particles;
	body->particle_count = particles ? particle_count : 0;
	body->links = links;
	body->link_count = links ? link_count : 0;
}

void Phys_SetHinges (phys_body_t *body, phys_hinge_t *hinges, uint32_t hinge_count)
{
	if (!body) return;
	body->hinges = hinges;
	body->hinge_count = hinges ? (hinge_count < PHYS_MOST_HINGES ? hinge_count : PHYS_MOST_HINGES) : 0;
}

void Phys_SetBones (phys_body_t *body, phys_bone_t *bones, uint32_t bone_count, float apart)
{
	if (!body) return;
	body->bones = bones;
	body->bone_count = bones && apart > 0 && isfinite (apart) ? (bone_count < PHYS_MOST_BONES ? bone_count : PHYS_MOST_BONES) : 0;
	body->bone_apart = body->bone_count ? apart : 0;
}

void Phys_SetTwists (phys_body_t *body, phys_twist_t *twists, uint32_t twist_count)
{
	if (!body) return;
	body->twists = twists;
	body->twist_count = twists ? (twist_count < PHYS_MOST_TWISTS ? twist_count : PHYS_MOST_TWISTS) : 0;
}

void Phys_Wake (phys_body_t *body)
{
	if (!body) return;
	body->resting = false;
	body->quiet = 0;
	body->still = 0;
}

void Phys_Carry (phys_body_t *body, uint32_t particle, const float by[3])
{
	if (!body || !by || particle >= body->particle_count || !isfinite (by[0] + by[1] + by[2])) return;
	phys_particle_t *p = &body->particles[particle];
	for (int axis = 0; axis < 3; ++axis)
	{
		p->position[axis] += by[axis];
		p->settled[axis] += by[axis];
	}
	p->surface_at += p->surface[0] * by[0] + p->surface[1] * by[1] + p->surface[2] * by[2];
}

void Phys_Place (phys_body_t *body, uint32_t particle, const float at[3])
{
	if (!body || !at || particle >= body->particle_count || !isfinite (at[0] + at[1] + at[2])) return;
	phys_particle_t *p = &body->particles[particle];
	memcpy (p->position, at, sizeof (p->position));
	p->touching = false;
}

void Phys_Push (phys_body_t *body, const float velocity[3])
{
	if (!body || !velocity || !isfinite (velocity[0] + velocity[1] + velocity[2])) return;
	for (uint32_t i = 0; i < body->particle_count; ++i)
		if (body->particles[i].inverse_mass > 0)
			for (int axis = 0; axis < 3; ++axis)
				body->particles[i].velocity[axis] += velocity[axis];
	body->resting = false;
	body->quiet = 0;
	body->still = 0;
}

void Phys_PushParticle (phys_body_t *body, uint32_t particle, const float velocity[3])
{
	if (!body || !velocity || particle >= body->particle_count || !isfinite (velocity[0] + velocity[1] + velocity[2])) return;
	if (body->particles[particle].inverse_mass > 0)
		for (int axis = 0; axis < 3; ++axis)
			body->particles[particle].velocity[axis] += velocity[axis];
	body->resting = false;
	body->quiet = 0;
	body->still = 0;
}

static float Phys_LinkError (const phys_body_t *body, const phys_link_t *link)
{
	if (link->a >= body->particle_count || link->b >= body->particle_count || link->a == link->b) return 0;
	const float *a = body->particles[link->a].position, *b = body->particles[link->b].position;
	const float	 x = b[0] - a[0], y = b[1] - a[1], z = b[2] - a[2], length = sqrtf (x * x + y * y + z * z);
	if (length < link->shortest) return link->shortest - length;
	if (length > link->longest) return length - link->longest;
	return 0;
}

float Phys_WorstLink (const phys_body_t *body)
{
	float worst = 0;
	if (!body) return 0;
	for (uint32_t i = 0; i < body->link_count; ++i)
	{
		const float error = Phys_LinkError (body, &body->links[i]);
		if (error > worst) worst = error;
	}
	return worst;
}

/* One round over the links: each moves its two particles, the lighter the
 * further, to where the link allows them. */
static void Phys_SolveLinks (phys_body_t *body, float (*place)[3])
{
	for (uint32_t i = 0; i < body->link_count; ++i)
	{
		const phys_link_t *link = &body->links[i];
		if (link->a >= body->particle_count || link->b >= body->particle_count || link->a == link->b) continue;
		const float wa = body->particles[link->a].inverse_mass, wb = body->particles[link->b].inverse_mass;
		if (!(wa + wb > 0)) continue;
		float	   *a = place[link->a], *b = place[link->b];
		float		x = b[0] - a[0], y = b[1] - a[1], z = b[2] - a[2];
		const float length = sqrtf (x * x + y * y + z * z);
		float		wanted;
		if (length < link->shortest) wanted = link->shortest;
		else if (length > link->longest)
			wanted = link->longest;
		else
			continue;
		if (length < 1e-6f)
		{
			/* On one spot there is no way to part them along: up will do. */
			x = y = 0;
			z = 1;
		}
		else
		{
			x /= length;
			y /= length;
			z /= length;
		}
		const float move = (length - wanted) / (wa + wb);
		a[0] += x * move * wa;
		a[1] += y * move * wa;
		a[2] += z * move * wa;
		b[0] -= x * move * wb;
		b[1] -= y * move * wb;
		b[2] -= z * move * wb;
	}
}

/* What is across the unit direction `bone` of `across`, as a unit vector,
 * and the third direction at right angles to both. False if `across` lies
 * along the bone. */
static bool Phys_AcrossBone (const float bone[3], const float across[3], float side[3], float third[3])
{
	const float along = across[0] * bone[0] + across[1] * bone[1] + across[2] * bone[2];
	const float whole = across[0] * across[0] + across[1] * across[1] + across[2] * across[2];
	float		length = 0;
	for (int axis = 0; axis < 3; ++axis)
	{
		side[axis] = across[axis] - bone[axis] * along;
		length += side[axis] * side[axis];
	}
	/* Within three degrees or so of the bone's line there is nothing to read. */
	if (!(whole > 1e-12f) || !(length > whole * 0.0025f)) return false;
	length = sqrtf (length);
	for (int axis = 0; axis < 3; ++axis)
		side[axis] /= length;
	third[0] = bone[1] * side[2] - bone[2] * side[1];
	third[1] = bone[2] * side[0] - bone[0] * side[2];
	third[2] = bone[0] * side[1] - bone[1] * side[0];
	return true;
}

static bool Phys_Direction (const float from[3], const float to[3], float out[3])
{
	const float x = to[0] - from[0], y = to[1] - from[1], z = to[2] - from[2], length = sqrtf (x * x + y * y + z * z);
	if (!(length > 1e-6f) || !isfinite (length)) return false;
	out[0] = x / length;
	out[1] = y / length;
	out[2] = z / length;
	return true;
}

static float Dot (const float a[3], const float b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void CrossInto (const float a[3], const float b[3], float out[3])
{
	const float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
	out[0] = x;
	out[1] = y;
	out[2] = z;
}

/* Three unit directions at right angles that three particles fix: along the
 * first to the second, across all three, and the third. False if they lie
 * along a line. */
static bool Phys_FrameOf (const float o[3], const float p[3], const float q[3], float frame[3][3])
{
	const float to_q[3] = {q[0] - o[0], q[1] - o[1], q[2] - o[2]};
	if (!Phys_Direction (o, p, frame[0])) return false;
	CrossInto (frame[0], to_q, frame[2]);
	const float spread = sqrtf (Dot (frame[2], frame[2])), reach = sqrtf (Dot (to_q, to_q));
	if (!(spread > reach * 0.02f) || !(spread > 1e-6f)) return false;
	for (int k = 0; k < 3; ++k)
		frame[2][k] /= spread;
	CrossInto (frame[2], frame[0], frame[1]);
	return true;
}

/* A hinge's axis as the particles lie in `place`: `followed` is the axis of
 * the hinge it follows, if it follows one. */
static bool Phys_AxisOf (const phys_hinge_t *hinge, float (*place)[3], uint32_t count, const float *followed, float axis[3])
{
	if (hinge->above >= count || hinge->at >= count || hinge->below >= count) return false;
	float bone[3];
	if (!Phys_Direction (place[hinge->above], place[hinge->at], bone)) return false;
	if (hinge->follows >= 0)
	{
		float side[3], third[3];
		if (!followed || !Phys_AcrossBone (bone, followed, side, third)) return false;
		for (int k = 0; k < 3; ++k)
			axis[k] = side[k] * hinge->turn_cos + third[k] * hinge->turn_sin;
		return true;
	}
	float frame[3][3], was[3] = {0, 0, 0}, carried[3] = {0, 0, 0};
	if (hinge->frame[0] >= count || hinge->frame[1] >= count || hinge->frame[2] >= count) return false;
	if (!Phys_FrameOf (place[hinge->frame[0]], place[hinge->frame[1]], place[hinge->frame[2]], frame)) return false;
	for (int k = 0; k < 3; ++k)
		for (int e = 0; e < 3; ++e)
		{
			was[k] += frame[e][k] * hinge->bone[e];
			carried[k] += frame[e][k] * hinge->axis[e];
		}
	/* The least turn that takes the bone from where it lay to where it lies
	 * takes the axis along. */
	const float cosine = Dot (was, bone);
	if (!(cosine > -0.995f)) return false;
	float about[3], swept[3];
	CrossInto (was, bone, about);
	CrossInto (about, carried, swept);
	const float along = Dot (about, carried) / (1 + cosine);
	float		turned[3], side[3], third[3];
	for (int k = 0; k < 3; ++k)
		turned[k] = carried[k] * cosine + swept[k] + about[k] * along;
	/* It is across the bone but for what rounding left. */
	if (!Phys_AcrossBone (bone, turned, side, third)) return false;
	for (int k = 0; k < 3; ++k)
		axis[k] = side[k];
	return true;
}

bool Phys_MeasureHinge (phys_hinge_t *hinge, const float (*place)[3], uint32_t count, const float *followed, float axis[3])
{
	if (!hinge || !place || hinge->above >= count || hinge->at >= count || hinge->below >= count) return false;
	float bone[3], next[3], bent[3];
	if (!Phys_Direction (place[hinge->above], place[hinge->at], bone) || !Phys_Direction (place[hinge->at], place[hinge->below], next)) return false;
	CrossInto (bone, next, bent);
	const float sine = sqrtf (Dot (bent, bent));
	if (!(sine > 1e-4f)) return false;
	for (int k = 0; k < 3; ++k)
		bent[k] /= sine;
	if (hinge->follows >= 0)
	{
		float side[3], third[3];
		if (!followed || !Phys_AcrossBone (bone, followed, side, third)) return false;
		hinge->turn_cos = Dot (bent, side);
		hinge->turn_sin = Dot (bent, third);
	}
	else
	{
		float frame[3][3];
		if (hinge->frame[0] >= count || hinge->frame[1] >= count || hinge->frame[2] >= count) return false;
		if (!Phys_FrameOf (place[hinge->frame[0]], place[hinge->frame[1]], place[hinge->frame[2]], frame)) return false;
		for (int e = 0; e < 3; ++e)
		{
			hinge->bone[e] = Dot (frame[e], bone);
			hinge->axis[e] = Dot (frame[e], bent);
		}
	}
	if (axis)
		for (int k = 0; k < 3; ++k)
			axis[k] = bent[k];
	return true;
}

/* One hinge as the particles lie in `place`. The joint below it may be
 * anywhere in a wedge about the way the hinge bends: as far to either side
 * as the bone above may turn about itself, and no further back than straight.
 * Returns how far out of that it is, in units; with `mend` it is put back.
 *
 * The axis the joint is bending about, the hinge's own turned as far as the
 * bone above is turned, is left in axes[index], for the hinges that follow
 * this one and for whoever draws it; known[index] says whether it has one. */
static float Phys_Hinge (const phys_body_t *body, uint32_t index, float (*place)[3], float (*axes)[3], bool *known, bool mend)
{
	const phys_hinge_t *hinge = &body->hinges[index];
	const float		   *followed = NULL;
	known[index] = false;
	if (hinge->follows >= 0)
	{
		if ((uint32_t)hinge->follows >= index || !known[hinge->follows]) return 0;
		followed = axes[hinge->follows];
	}
	float axis[3], bone[3], bends[3];
	if (!Phys_AxisOf (hinge, place, body->particle_count, followed, axis) || !Phys_Direction (place[hinge->above], place[hinge->at], bone)) return 0;
	CrossInto (axis, bone, bends);
	float	   *b = place[hinge->at], *c = place[hinge->below];
	const float lower[3] = {c[0] - b[0], c[1] - b[1], c[2] - b[2]};
	const float length = sqrtf (Dot (lower, lower)), over = hinge->over * length;
	/* Where the joint below is, across the bone above: `forward` the way the
	 * hinge bends, from as far back as it may go, and `aside` along its axis. */
	const float forward = Dot (lower, bends) + over, aside = Dot (lower, axis);
	const float twist = hinge->twist > 0 ? hinge->twist : 0, cosine = 1 / sqrtf (1 + twist * twist), sine = twist * cosine;
	const float side = aside < 0 ? -1.0f : 1.0f;
	const float out = fabsf (aside) * cosine - forward * sine, along = forward * cosine + fabsf (aside) * sine;
	float		mend_forward = 0, mend_aside = 0;
	if (out > 0 || forward < 0)
	{
		if (along > 0 && out > 0)
		{
			/* Beyond one edge of the wedge: back to that edge. */
			mend_forward = sine * out;
			mend_aside = -side * cosine * out;
		}
		else
		{
			/* Behind it altogether: back to straight. */
			mend_forward = -forward;
			mend_aside = -aside;
		}
	}
	const float wrong = sqrtf (mend_forward * mend_forward + mend_aside * mend_aside);
	if (mend && wrong > 0)
	{
		/* The joint below goes one way, the joint above with it, and the
		 * joint between them the other, each by as much as leaves the three
		 * with no push and no turn among them that they did not have: a
		 * hinge bends a limb, it does not throw it. */
		float	   *a = place[hinge->above];
		const float upper[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
		const float thigh = sqrtf (Dot (upper, upper)), ratio = thigh > 1e-6f ? length / thigh : 0;
		const float wa = body->particles[hinge->above].inverse_mass, wb = body->particles[hinge->at].inverse_mass, wc = body->particles[hinge->below].inverse_mass;
		const float weight = wc + wb * (1 + ratio) * (1 + ratio) + wa * ratio * ratio;
		/* A joint that is a long way out, one whose bone has swung round so
		 * far that its hinge now faces another way, comes back over a few
		 * steps and not in one: that would be a blow. */
		const float much = wrong > PHYS_HINGE_MEND ? PHYS_HINGE_MEND / wrong : 1;
		if (weight > 0)
			for (int k = 0; k < 3; ++k)
			{
				const float move = (bends[k] * mend_forward + axis[k] * mend_aside) * much / weight;
				c[k] += move * wc;
				b[k] -= move * wb * (1 + ratio);
				a[k] += move * wa * ratio;
			}
	}
	/* The turn of the bone above is read from where the joint below lies,
	 * once the joint is bent enough to say: a straight limb has none. */
	const float is_forward = forward + mend_forward - over, is_aside = aside + mend_aside;
	const float across = sqrtf (is_forward * is_forward + is_aside * is_aside);
	float		turn = 0;
	if (length > 1e-6f && across > length * 0.05f)
	{
		const float sure = (across / length - 0.05f) / 0.15f;
		turn = is_aside / across * (sure < 1 ? sure : 1);
	}
	const float keep = sqrtf (1 - turn * turn);
	for (int k = 0; k < 3; ++k)
		axes[index][k] = axis[k] * keep - bends[k] * turn;
	known[index] = true;
	return wrong;
}

/* One round over the hinges. */
static void Phys_SolveHinges (phys_body_t *body, float (*place)[3])
{
	float axes[PHYS_MOST_HINGES][3];
	bool  known[PHYS_MOST_HINGES];
	for (uint32_t i = 0; i < body->hinge_count && i < PHYS_MOST_HINGES; ++i)
		Phys_Hinge (body, i, place, axes, known, true);
}

float Phys_WorstHinge (const phys_body_t *body)
{
	float worst = 0;
	if (!body || !body->hinges || body->particle_count > PHYS_MOST_PARTICLES) return 0;
	float place[PHYS_MOST_PARTICLES][3], axes[PHYS_MOST_HINGES][3];
	bool  known[PHYS_MOST_HINGES];
	for (uint32_t i = 0; i < body->particle_count; ++i)
		memcpy (place[i], body->particles[i].position, sizeof (place[i]));
	for (uint32_t i = 0; i < body->hinge_count && i < PHYS_MOST_HINGES; ++i)
	{
		const float wrong = Phys_Hinge (body, i, place, axes, known, false);
		if (wrong > worst) worst = wrong;
	}
	return worst;
}

bool Phys_HingeAxis (const phys_body_t *body, uint32_t wanted, float axis[3])
{
	if (!body || !axis || !body->hinges || wanted >= body->hinge_count || wanted >= PHYS_MOST_HINGES || body->particle_count > PHYS_MOST_PARTICLES) return false;
	float place[PHYS_MOST_PARTICLES][3], axes[PHYS_MOST_HINGES][3];
	bool  known[PHYS_MOST_HINGES];
	for (uint32_t i = 0; i < body->particle_count; ++i)
		memcpy (place[i], body->particles[i].position, sizeof (place[i]));
	/* Those it follows come before it. */
	for (uint32_t i = 0; i <= wanted; ++i)
		Phys_Hinge (body, i, place, axes, known, false);
	if (!known[wanted]) return false;
	memcpy (axis, axes[wanted], sizeof (axes[wanted]));
	return true;
}

/* The axis of a twist, the two pairs as unit directions across it, and how
 * far the high pair is turned from the low about it, -pi to pi. */
static bool Phys_TwistNow (const phys_twist_t *twist, float (*place)[3], uint32_t count, float axis[3], float *angle)
{
	if (twist->low >= count || twist->high >= count || twist->low_pair[0] >= count || twist->low_pair[1] >= count || twist->high_pair[0] >= count ||
		twist->high_pair[1] >= count)
		return false;
	if (!Phys_Direction (place[twist->low], place[twist->high], axis)) return false;
	float pairs[2][3], side[3], third[3], lows[3], highs[3];
	for (int k = 0; k < 3; ++k)
	{
		pairs[0][k] = place[twist->low_pair[1]][k] - place[twist->low_pair[0]][k];
		pairs[1][k] = place[twist->high_pair[1]][k] - place[twist->high_pair[0]][k];
	}
	if (!Phys_AcrossBone (axis, pairs[0], lows, third) || !Phys_AcrossBone (axis, pairs[1], side, third)) return false;
	memcpy (highs, side, sizeof (highs));
	CrossInto (lows, highs, third);
	*angle = atan2f (Dot (axis, third), Dot (lows, highs));
	return true;
}

bool Phys_MeasureTwist (phys_twist_t *twist, const float (*place)[3], uint32_t count)
{
	float axis[3], angle;
	if (!twist || !place || !Phys_TwistNow (twist, (float (*)[3])place, count, axis, &angle)) return false;
	twist->rest_cos = cosf (angle);
	twist->rest_sin = sinf (angle);
	return true;
}

/* How far a twist is from how it was measured, -pi to pi. */
static bool Phys_TwistFrom (const phys_twist_t *twist, float (*place)[3], uint32_t count, float axis[3], float *from)
{
	float angle;
	if (!Phys_TwistNow (twist, place, count, axis, &angle)) return false;
	float turned = angle - atan2f (twist->rest_sin, twist->rest_cos);
	if (turned > 3.14159265f) turned -= 6.2831853f;
	if (turned < -3.14159265f) turned += 6.2831853f;
	*from = turned;
	return true;
}

/* A particle turned about an axis through a place, by an angle. */
static void Phys_TurnAbout (float at[3], const float through[3], const float axis[3], float angle)
{
	const float r[3] = {at[0] - through[0], at[1] - through[1], at[2] - through[2]}, c = cosf (angle), s = sinf (angle), along = Dot (axis, r);
	float		swept[3];
	CrossInto (axis, r, swept);
	for (int k = 0; k < 3; ++k)
		at[k] = through[k] + r[k] * c + swept[k] * s + axis[k] * along * (1 - c);
}

/* One round over the limits on twist. */
static void Phys_SolveTwists (phys_body_t *body, float (*place)[3])
{
	for (uint32_t i = 0; i < body->twist_count && i < PHYS_MOST_TWISTS; ++i)
	{
		const phys_twist_t *twist = &body->twists[i];
		float				axis[3], turned;
		if (!Phys_TwistFrom (twist, place, body->particle_count, axis, &turned)) continue;
		const float limit = twist->limit > 0 ? twist->limit : 0;
		if (fabsf (turned) <= limit) continue;
		float over = turned > 0 ? turned - limit : turned + limit;
		/* The pairs share it by how freely each turns, and neither goes
		 * further in a round than a hinge puts a joint back. */
		const phys_particle_t *p = body->particles;
		const float low = p[twist->low_pair[0]].inverse_mass + p[twist->low_pair[1]].inverse_mass, high = p[twist->high_pair[0]].inverse_mass + p[twist->high_pair[1]].inverse_mass;
		if (!(low + high > 0)) continue;
		float reach = 1e-3f;
		for (int k = 0; k < 2; ++k)
		{
			const uint16_t pair[2] = {twist->low_pair[k], twist->high_pair[k]};
			for (int which = 0; which < 2; ++which)
			{
				const float *o = place[which ? twist->high : twist->low], *at = place[pair[which]];
				const float	 r[3] = {at[0] - o[0], at[1] - o[1], at[2] - o[2]}, along = Dot (axis, r), out = sqrtf (fabsf (Dot (r, r) - along * along));
				if (out > reach) reach = out;
			}
		}
		const float most = PHYS_HINGE_MEND / reach;
		if (over > most) over = most;
		if (over < -most) over = -most;
		for (int k = 0; k < 2; ++k)
		{
			if (p[twist->high_pair[k]].inverse_mass > 0) Phys_TurnAbout (place[twist->high_pair[k]], place[twist->high], axis, -over * high / (low + high));
			if (p[twist->low_pair[k]].inverse_mass > 0) Phys_TurnAbout (place[twist->low_pair[k]], place[twist->low], axis, over * low / (low + high));
		}
	}
}

float Phys_TwistAngle (const phys_body_t *body, uint32_t wanted)
{
	if (!body || !body->twists || wanted >= body->twist_count || body->particle_count > PHYS_MOST_PARTICLES) return 0;
	float place[PHYS_MOST_PARTICLES][3], axis[3], turned = 0;
	for (uint32_t i = 0; i < body->particle_count; ++i)
		memcpy (place[i], body->particles[i].position, sizeof (place[i]));
	return Phys_TwistFrom (&body->twists[wanted], place, body->particle_count, axis, &turned) ? turned : 0;
}

float Phys_WorstTwist (const phys_body_t *body)
{
	float worst = 0;
	for (uint32_t i = 0; body && body->twists && i < body->twist_count; ++i)
	{
		const float limit = body->twists[i].limit > 0 ? body->twists[i].limit : 0, past = fabsf (Phys_TwistAngle (body, i)) - limit;
		if (past > worst) worst = past;
	}
	return worst;
}

/* Where two stretches come nearest each other: how far along each, 0 to 1,
 * and how far apart they are there. */
static float Phys_Nearest (const float a0[3], const float a1[3], const float b0[3], const float b1[3], float *along_a, float *along_b, float between[3])
{
	const float da[3] = {a1[0] - a0[0], a1[1] - a0[1], a1[2] - a0[2]}, db[3] = {b1[0] - b0[0], b1[1] - b0[1], b1[2] - b0[2]};
	const float r[3] = {a0[0] - b0[0], a0[1] - b0[1], a0[2] - b0[2]};
	const float aa = Dot (da, da), bb = Dot (db, db), f = Dot (db, r);
	float		s = 0, t = 0;
	if (aa <= 1e-9f && bb <= 1e-9f)
		;
	else if (aa <= 1e-9f)
		t = f / bb;
	else
	{
		const float c = Dot (da, r);
		if (bb <= 1e-9f) s = -c / aa;
		else
		{
			const float ab = Dot (da, db), denominator = aa * bb - ab * ab;
			if (denominator > 1e-9f) s = (ab * f - c * bb) / denominator;
			s = s < 0 ? 0 : s > 1 ? 1 : s;
			t = (ab * s + f) / bb;
			if (t < 0)
			{
				t = 0;
				s = -c / aa;
			}
			else if (t > 1)
			{
				t = 1;
				s = (ab - c) / aa;
			}
		}
	}
	s = s < 0 ? 0 : s > 1 ? 1 : s;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	for (int k = 0; k < 3; ++k)
		between[k] = (b0[k] + db[k] * t) - (a0[k] + da[k] * s);
	*along_a = s;
	*along_b = t;
	return sqrtf (Dot (between, between));
}

float Phys_BonesApart (const float a0[3], const float a1[3], const float b0[3], const float b1[3])
{
	float s, t, between[3];
	if (!a0 || !a1 || !b0 || !b1) return 0;
	return Phys_Nearest (a0, a1, b0, b1, &s, &t, between);
}

/* Whether two bones of a body are kept apart at all. */
static bool Phys_BonesMeet (const phys_body_t *body, uint32_t i, uint32_t j)
{
	const phys_bone_t *a = &body->bones[i], *b = &body->bones[j];
	const uint32_t	   n = body->particle_count;
	if (a->a >= n || a->b >= n || b->a >= n || b->b >= n) return false;
	if (a->a == b->a || a->a == b->b || a->b == b->a || a->b == b->b) return false;
	return !((a->lets >> j) & 1) && !((b->lets >> i) & 1);
}

/* Bones that have come nearer than they may are parted, each end by how
 * near the place they meet is to it. Returns the furthest any were in. */
static float Phys_PartBones (const phys_body_t *body, float (*place)[3], bool mend, bool *pressed)
{
	float worst = 0;
	for (uint32_t i = 0; i < body->bone_count; ++i)
		for (uint32_t j = i + 1; j < body->bone_count; ++j)
		{
			if (!Phys_BonesMeet (body, i, j)) continue;
			const phys_bone_t *a = &body->bones[i], *b = &body->bones[j];
			float			   s, t, between[3];
			const float		   apart = Phys_Nearest (place[a->a], place[a->b], place[b->a], place[b->b], &s, &t, between);
			if (!(apart < body->bone_apart)) continue;
			const float in = body->bone_apart - apart;
			if (in > worst) worst = in;
			if (!mend) continue;
			if (apart > 1e-5f)
				for (int k = 0; k < 3; ++k)
					between[k] /= apart;
			else
			{
				/* Through each other's middles: across both, or up. */
				const float da[3] = {place[a->b][0] - place[a->a][0], place[a->b][1] - place[a->a][1], place[a->b][2] - place[a->a][2]};
				const float db[3] = {place[b->b][0] - place[b->a][0], place[b->b][1] - place[b->a][1], place[b->b][2] - place[b->a][2]};
				CrossInto (da, db, between);
				const float length = sqrtf (Dot (between, between));
				if (length > 1e-6f)
					for (int k = 0; k < 3; ++k)
						between[k] /= length;
				else
				{
					between[0] = between[1] = 0;
					between[2] = 1;
				}
			}
			const float shares[4] = {1 - s, s, 1 - t, t};
			const float masses[4] = {body->particles[a->a].inverse_mass, body->particles[a->b].inverse_mass, body->particles[b->a].inverse_mass,
				body->particles[b->b].inverse_mass};
			const float weight = masses[0] * shares[0] * shares[0] + masses[1] * shares[1] * shares[1] + masses[2] * shares[2] * shares[2] + masses[3] * shares[3] * shares[3];
			if (!(weight > 0)) continue;
			/* What is deep in comes out over a few steps and not at a blow. */
			const float push = (in > PHYS_BONE_MEND ? PHYS_BONE_MEND : in) / weight;
			float	   *ends[4] = {place[a->a], place[a->b], place[b->a], place[b->b]};
			for (int e = 0; e < 4; ++e)
				for (int k = 0; k < 3; ++k)
					ends[e][k] += between[k] * push * masses[e] * shares[e] * (e < 2 ? -1.0f : 1.0f);
			if (pressed) pressed[a->a] = pressed[a->b] = pressed[b->a] = pressed[b->b] = true;
		}
	return worst;
}

float Phys_WorstBones (const phys_body_t *body)
{
	if (!body || !body->bones || !body->bone_count || body->particle_count > PHYS_MOST_PARTICLES) return 0;
	float place[PHYS_MOST_PARTICLES][3];
	for (uint32_t i = 0; i < body->particle_count; ++i)
		memcpy (place[i], body->particles[i].position, sizeof (place[i]));
	return Phys_PartBones (body, place, false, NULL);
}

/* Takes a particle from where it was to where it is wanted, stopping at
 * what is in the way and going on along it with what is left. `touched`
 * is set if anything was met, with the last surface's normal. */
static void Phys_Travel (uint32_t particle, const float from[3], float to[3], phys_trace_fn trace, void *user, const phys_settings_t *settings, bool *touched, float normal[3])
{
	float at[3] = {from[0], from[1], from[2]};
	*touched = false;
	for (int bump = 0; bump < PHYS_BUMPS; ++bump)
	{
		float fraction = 1, surface[3] = {0, 0, 1};
		if (!trace (user, particle, at, to, &fraction, surface) || !(fraction < 1)) break;
		if (!isfinite (fraction) || !isfinite (surface[0] + surface[1] + surface[2])) break;
		if (fraction < 0) fraction = 0;
		*touched = true;
		normal[0] = surface[0];
		normal[1] = surface[1];
		normal[2] = surface[2];
		/* To where it met the surface, a skin short of it. */
		float way[3] = {to[0] - at[0], to[1] - at[1], to[2] - at[2]}, rest[3];
		for (int axis = 0; axis < 3; ++axis)
		{
			at[axis] += way[axis] * fraction + surface[axis] * PHYS_SKIN;
			rest[axis] = way[axis] * (1 - fraction);
		}
		/* What is left of the way goes along the surface, a little of it
		 * thrown back off it. */
		const float into = rest[0] * surface[0] + rest[1] * surface[1] + rest[2] * surface[2];
		for (int axis = 0; axis < 3; ++axis)
			to[axis] = at[axis] + rest[axis] - surface[axis] * into * (1 + (into < 0 ? settings->bounce : 0));
	}
	if (!*touched) return;
	/* A step that could not be finished ends where it got to. */
	float fraction = 1, surface[3];
	if (trace (user, particle, at, to, &fraction, surface) && fraction < 1)
	{
		to[0] = at[0];
		to[1] = at[1];
		to[2] = at[2];
	}
}

static void Phys_Step (phys_body_t *body, const phys_settings_t *settings, phys_trace_fn trace, void *user, float (*place)[3])
{
	const float dt = settings->step, keep = powf (1 - (settings->drag < 0 ? 0 : settings->drag > 1 ? 1 : settings->drag), dt);
	for (uint32_t i = 0; i < body->particle_count; ++i)
	{
		phys_particle_t *p = &body->particles[i];
		for (int axis = 0; axis < 3; ++axis)
		{
			if (p->inverse_mass > 0) p->velocity[axis] = (p->velocity[axis] + settings->gravity[axis] * dt) * keep;
			place[i][axis] = p->position[axis] + (p->inverse_mass > 0 ? p->velocity[axis] * dt : 0);
		}
	}
	bool pressed[PHYS_MOST_PARTICLES] = {false};
	for (int round = 0; round < settings->rounds; ++round)
	{
		/* The bones are parted once, late, with rounds left for the links
		 * to take up what that did to them. */
		if (body->bones && body->bone_count && round == (settings->rounds > 2 ? settings->rounds - 2 : 0)) Phys_PartBones (body, place, true, pressed);
		if (body->twists && body->twist_count) Phys_SolveTwists (body, place);
		if (body->hinges && body->hinge_count) Phys_SolveHinges (body, place);
		Phys_SolveLinks (body, place);
		/* What lay against a surface stays on its side of it. */
		for (uint32_t i = 0; i < body->particle_count; ++i)
		{
			const phys_particle_t *p = &body->particles[i];
			if (!p->touching || !(p->inverse_mass > 0)) continue;
			const float under = place[i][0] * p->surface[0] + place[i][1] * p->surface[1] + place[i][2] * p->surface[2] - p->surface_at;
			if (!(under < 0)) continue;
			for (int axis = 0; axis < 3; ++axis)
				place[i][axis] -= p->surface[axis] * under;
		}
	}
	float fastest = 0;
	for (uint32_t i = 0; i < body->particle_count; ++i)
	{
		phys_particle_t *p = &body->particles[i];
		if (!(p->inverse_mass > 0))
		{
			p->velocity[0] = p->velocity[1] = p->velocity[2] = 0;
			continue;
		}
		bool  touched = false;
		float normal[3] = {0, 0, 1};
		if (trace)
		{
			Phys_Travel (i, p->position, place[i], trace, user, settings, &touched, normal);
			/* Its middle is kept its radius above a floor: bones have thickness,
			 * and a body lies on the ground, not in it. */
			if (p->radius > 0)
			{
				/* Looked for a little further than it is kept, so that one
				 * lying on a floor is known to be on it at every step. */
				const float reach = p->radius + PHYS_SKIN * 2, under[3] = {place[i][0], place[i][1], place[i][2] - reach};
				float		fraction = 1, floor[3] = {0, 0, 1};
				if (trace (user, i, place[i], under, &fraction, floor) && fraction < 1 && floor[2] > 0.7f)
				{
					const float gap = reach * (fraction < 0 ? 0 : fraction);
					if (gap < p->radius) place[i][2] += p->radius - gap;
					if (!touched)
					{
						normal[0] = floor[0];
						normal[1] = floor[1];
						normal[2] = floor[2];
					}
					touched = true;
				}
			}
		}
		float speed = 0;
		for (int axis = 0; axis < 3; ++axis)
		{
			p->velocity[axis] = (place[i][axis] - p->position[axis]) / dt;
			p->position[axis] = place[i][axis];
		}
		p->touching = touched;
		if (touched)
		{
			memcpy (p->surface, normal, sizeof (p->surface));
			p->surface_at = p->position[0] * normal[0] + p->position[1] * normal[1] + p->position[2] * normal[2];
			/* Along the surface it is slowed; into it, it does not go. */
			const float into = p->velocity[0] * normal[0] + p->velocity[1] * normal[1] + p->velocity[2] * normal[2];
			const float grip = settings->friction < 0 ? 0 : settings->friction > 1 ? 1 : settings->friction;
			for (int axis = 0; axis < 3; ++axis)
			{
				const float along = p->velocity[axis] - normal[axis] * into;
				p->velocity[axis] = along * (1 - grip) + normal[axis] * (into > 0 ? into : 0);
			}
		}
		if (pressed[i])
		{
			/* What lies against another part of the body rubs on it. */
			const float grip = settings->friction < 0 ? 0 : settings->friction > 1 ? 1 : settings->friction;
			for (int axis = 0; axis < 3; ++axis)
				p->velocity[axis] *= 1 - grip * 0.5f;
		}
		for (int axis = 0; axis < 3; ++axis)
			speed += p->velocity[axis] * p->velocity[axis];
		if (speed > fastest) fastest = speed;
	}
	/* A body that has gone nowhere for a good while is done, though some
	 * part of it still twitches between two joints that cannot both have
	 * their way. */
	if (settings->rest_still > 0 && settings->rest_drift > 0 && body->particle_count)
	{
		float middle[3] = {0, 0, 0};
		for (uint32_t i = 0; i < body->particle_count; ++i)
			for (int axis = 0; axis < 3; ++axis)
				middle[axis] += body->particles[i].position[axis] / (float)body->particle_count;
		const float d[3] = {middle[0] - body->middle[0], middle[1] - body->middle[1], middle[2] - body->middle[2]};
		/* Twice as far as a part may drift: a body rocks a little about where it lies. */
		if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > settings->rest_drift * settings->rest_drift * 4)
		{
			memcpy (body->middle, middle, sizeof (middle));
			body->still = 0;
		}
		else if ((body->still += dt) >= settings->rest_still)
			body->quiet = settings->rest_time;
	}
	/* A body is settling while all of it is slow, or while none of it has
	 * gone far from where it was when the settling began: one limb lying on
	 * another may quiver and go nowhere. */
	if (!(body->quiet > 0))
		for (uint32_t i = 0; i < body->particle_count; ++i)
			memcpy (body->particles[i].settled, body->particles[i].position, sizeof (body->particles[i].settled));
	bool drifted = !(settings->rest_drift > 0);
	for (uint32_t i = 0; i < body->particle_count && !drifted; ++i)
	{
		const phys_particle_t *p = &body->particles[i];
		const float			   d[3] = {p->position[0] - p->settled[0], p->position[1] - p->settled[1], p->position[2] - p->settled[2]};
		drifted = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > settings->rest_drift * settings->rest_drift;
	}
	if (fastest < settings->rest_speed * settings->rest_speed || !drifted || (settings->rest_still > 0 && body->still >= settings->rest_still))
	{
		body->quiet += dt;
		if (body->quiet >= settings->rest_time)
		{
			body->resting = true;
			for (uint32_t i = 0; i < body->particle_count; ++i)
				body->particles[i].velocity[0] = body->particles[i].velocity[1] = body->particles[i].velocity[2] = 0;
		}
	}
	else
	{
		/* A step that was not quiet takes back two that were: a body held
		 * where it is by joints that cannot all have their way, quiet most
		 * of the time, comes to rest in the end, and one that swings does not. */
		body->quiet -= dt * 2;
		if (body->quiet < 0) body->quiet = 0;
	}
}

int Phys_Advance (phys_body_t *body, const phys_settings_t *settings, float seconds, phys_trace_fn trace, void *user)
{
	if (!body || !settings || !body->particles || !body->particle_count || !(settings->step > 0) || !(seconds > 0) || !isfinite (seconds)) return 0;
	if (body->resting) return 0;
	/* The places of a step, on the stack for a body of ordinary size. */
	float place[PHYS_MOST_PARTICLES][3];
	if (body->particle_count > PHYS_MOST_PARTICLES) return 0;
	body->owed += seconds;
	int steps = 0;
	const int most = settings->most_steps > 0 ? settings->most_steps : 1;
	while (body->owed >= settings->step && steps < most && !body->resting)
	{
		Phys_Step (body, settings, trace, user, place);
		body->owed -= settings->step;
		++steps;
	}
	/* Time there was no budget for is let go: a hitch slows the body down
	 * for a moment, it does not make the next frame pay. */
	if (body->owed >= settings->step) body->owed = fmodf (body->owed, settings->step);
	return steps;
}
