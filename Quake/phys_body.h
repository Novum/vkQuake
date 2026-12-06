/* A body of particles held together by links: the engine's own solver. No
 * engine dependencies.
 *
 * It is position based. Each step a particle is carried on by its speed and
 * by gravity; then the links pull particles to where the links allow them to
 * be, over a few rounds; then each particle is kept out of the world by a
 * trace the caller supplies. A particle that ended a step against a surface
 * is held to its side of it through the rounds of the next, so that what
 * pushes it into a floor is pushed back, and does not gain by the floor's
 * putting things right afterwards. What a particle's speed was is whatever
 * distance it ended up covering. That makes it cheap and hard to blow up: there are no
 * forces to grow without bound, only places to be.
 *
 * A link holds two particles a distance apart, and that is all a ball joint
 * needs. A hinge holds a third to the plane a knee or an elbow bends in, and
 * to the side of straight it bends to. A limit on twist keeps a chest from
 * turning right round on its pelvis. Bones, the stretches between particles,
 * keep a body out of itself.
 *
 * The model of particles and links, some of which only pull or only push, and
 * a bounded number of whole steps a frame, follows the contact solver in
 * OpenF4. Its barrier and Newton solve are not here: a ragdoll does not need
 * them, and many ragdolls could not afford them.
 */
#ifndef QUIVER_PHYS_BODY_H
#define QUIVER_PHYS_BODY_H
#include <stdbool.h>
#include <stdint.h>

typedef struct
{
	float position[3];
	float velocity[3]; /* units a second */
	float inverse_mass; /* 0: not moved by anything but the caller */
	float radius;		/* how far its middle is kept above a floor */
	/* The surface it was against at the end of the last step, kept by the
	 * solver: links and hinges do not push it through that. */
	float surface[3], surface_at;
	bool  touching;
	float settled[3]; /* where it was when the body last began to settle, kept by the solver */
} phys_particle_t;

/* Keeps two particles no nearer than `shortest` and no further than `longest`.
 * The same for both is a rod; a `shortest` of 0 is a rope; a `longest` of
 * PHYS_NO_LIMIT is a strut that only pushes. */
#define PHYS_NO_LIMIT 3.0e38f
typedef struct
{
	uint16_t a, b;
	float	 shortest, longest;
} phys_link_t;

/* A joint that bends one way in one plane. Of three particles in a row, the
 * one `below` the joint is kept in the plane across the hinge's axis, and on
 * the side of the bone above that the joint bends to.
 *
 * The axis lies across the bone from `above` to `at`, and has to be read from
 * something besides that bone, which has no way of its own to be turned about
 * itself. A hinge is hung from three particles that keep their places among
 * themselves, a pelvis or a chest: it remembers how its bone and its axis lay
 * to those three when it was measured, and its axis now is that one, carried
 * by the least turn that takes the bone from where it lay to where it lies.
 * Only a bone that points right back the way it did has no such turn, and a
 * hinge there holds nothing until it does not.
 *
 * Or it follows an earlier hinge, as an ankle follows its knee: its axis is
 * the other's, turned about its own bone by a fixed angle.
 *
 * The bone above a knee is a thigh, and a thigh turns about itself at the
 * hip. A hinge may be given that: the joint below it is then free anywhere
 * in a wedge about the way the hinge bends, as wide to either side as the
 * bone above may turn, and the axis the joint is bending about is the
 * hinge's own, turned as far as the joint below says the bone is turned. */
#define PHYS_MOST_HINGES 32
typedef struct
{
	uint16_t above, at, below;
	uint16_t frame[3]; /* what it is hung from: three particles off one line */
	int16_t	 follows;  /* an earlier hinge of the same body instead, or -1 */
	float	 bone[3];  /* hung: the bone's direction among the three, when measured */
	float	 axis[3];  /* hung: the axis among the three */
	float	 turn_cos, turn_sin; /* following: the angle from the other's axis to this one's, about the bone */
	float	 over;	/* the sine of how far past straight it may go: 0 for not at all */
	float	 twist; /* the tangent of how far the bone above may turn about itself, either way: 0 for not at all */
} phys_hinge_t;

/* Fills in what a hinge remembers, from the places of the particles in a
 * pose bent the way the joint is to bend. `above`, `at`, `below`, and
 * `frame` or `follows`, are set by the caller; `followed` is the axis of the
 * hinge it follows in that pose, or NULL. `axis`, if not NULL, is given this
 * one's. False, with nothing changed, if the three lie along a line, or the
 * frame's do, or the followed axis lies along the bone. */
bool Phys_MeasureHinge (phys_hinge_t *hinge, const float (*place)[3], uint32_t place_count, const float *followed, float axis[3]);

/* A limit on twist: a chest may turn only so far about the spine against
 * the pelvis below it. Two pairs of particles, each lying across the axis
 * from `low` to `high`, a pair of hips and a pair of shoulders, are kept
 * from turning about that axis against each other by more than `limit`
 * either way from how they lay when the limit was measured. A pair that
 * has turned too far is turned back about the axis, and the other pair the
 * other way, so that nothing is spun that was not spinning. */
#define PHYS_MOST_TWISTS 8
typedef struct
{
	uint16_t low, high;
	uint16_t low_pair[2], high_pair[2];
	float	 rest_cos, rest_sin; /* how the high pair lay to the low pair, about the axis, when measured */
	float	 limit;				 /* radians either way */
} phys_twist_t;

/* Fills in how the pairs lie to each other, from the places of the
 * particles. False, with nothing changed, if the axis has no length or a
 * pair lies along it. */
bool Phys_MeasureTwist (phys_twist_t *twist, const float (*place)[3], uint32_t place_count);

/* A bone: the stretch between two particles, with some thickness. Bones of
 * one body are kept from passing through each other. Two that share a
 * particle are let be, and so are those a bone is told to let through: ones
 * that lay nearer than their thickness when the body was made. */
#define PHYS_MOST_BONES 64
typedef struct
{
	uint16_t a, b;
	uint64_t lets; /* bit i set: bone i of the body may pass through this one */
} phys_bone_t;

typedef struct
{
	float gravity[3];	 /* units a second squared */
	float step;			 /* seconds each whole step covers; 1/120 is a good one */
	int	  most_steps;	 /* whole steps one call makes at most: time beyond that is dropped, not owed */
	int	  rounds;		 /* times the links are gone over in a step */
	float drag;			 /* share of its speed a particle loses each second in the air, 0 to 1 */
	float friction;		 /* share of its speed along a surface a particle in contact loses each step, 0 to 1 */
	float bounce;		 /* share of its speed into a surface a particle keeps, turned round, 0 to 1 */
	float rest_speed;	 /* a body all of whose particles are slower than this is coming to rest */
	float rest_drift;	 /* and so is one none of whose particles has gone further than this from where it was: it may quiver */
	float rest_time;	 /* and after this many seconds of either, is at rest */
	float rest_still;	 /* a body whose middle has gone no further than rest_drift in this many seconds is at rest, whatever parts of it do */
} phys_settings_t;

void Phys_DefaultSettings (phys_settings_t *settings);

/* What stops a particle: the way from `from` to `to`, both middles. True if
 * something is in the way, with how far along it was met (0 to 1) and the
 * surface's unit normal there. `from` is somewhere the particle may be.
 * `particle` is which one of the body's it is asked for. */
typedef bool (*phys_trace_fn) (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3]);

/* The most particles a body may have: one of more is not moved. */
#define PHYS_MOST_PARTICLES 64

typedef struct
{
	phys_particle_t *particles;
	phys_link_t		*links;
	phys_hinge_t	*hinges;
	phys_bone_t		*bones;
	phys_twist_t	*twists;
	uint32_t		 particle_count, link_count, hinge_count, bone_count, twist_count;
	float			 bone_apart; /* how near the middles of two bones may come */
	float			 owed;	/* seconds not yet stepped, less than one step */
	float			 quiet; /* seconds it has been coming to rest */
	float			 still; /* seconds its middle has been where it is */
	float			 middle[3];
	bool			 resting;
} phys_body_t;

/* A body over arrays the caller owns and keeps. */
void Phys_Init (phys_body_t *body, phys_particle_t *particles, uint32_t particle_count, phys_link_t *links, uint32_t link_count);
/* Gives it hinges, in an array the caller owns and keeps: no more than
 * PHYS_MOST_HINGES are held to. */
void Phys_SetHinges (phys_body_t *body, phys_hinge_t *hinges, uint32_t hinge_count);
/* Gives it limits on twist, in an array the caller owns and keeps: no more
 * than PHYS_MOST_TWISTS. */
void Phys_SetTwists (phys_body_t *body, phys_twist_t *twists, uint32_t twist_count);
/* How far a pair is turned against the other from how they were measured,
 * in radians, -pi to pi; and the furthest any is past its limit. */
float Phys_TwistAngle (const phys_body_t *body, uint32_t twist);
float Phys_WorstTwist (const phys_body_t *body);
/* Gives it bones that keep `apart` from each other, middle to middle, in an
 * array the caller owns and keeps: no more than PHYS_MOST_BONES. */
void Phys_SetBones (phys_body_t *body, phys_bone_t *bones, uint32_t bone_count, float apart);
/* How near two stretches come to each other, each from one place to another. */
float Phys_BonesApart (const float a0[3], const float a1[3], const float b0[3], const float b1[3]);
/* Moves the body on by `seconds`, in whole steps, with what is left kept for
 * the next call. A body at rest is not moved and costs nothing. Returns the
 * number of steps made. `trace` may be NULL for nothing in the way. */
int Phys_Advance (phys_body_t *body, const phys_settings_t *settings, float seconds, phys_trace_fn trace, void *user);
/* Adds to every particle's speed, or to one's, and wakes the body. */
void Phys_Push (phys_body_t *body, const float velocity[3]);
void Phys_PushParticle (phys_body_t *body, uint32_t particle, const float velocity[3]);
/* Wakes a body at rest, for one whose particles the caller has moved or
 * whose support may have gone. */
void Phys_Wake (phys_body_t *body);
/* A particle goes with what it lies on: it is moved by `by`, and the
 * surface it is held to is moved with it, so that a floor that goes down
 * under it does not leave it held up where the floor was. Its speed is as
 * it was: it is at rest on the thing that moved. */
void Phys_Carry (phys_body_t *body, uint32_t particle, const float by[3]);
/* A particle is put somewhere by the caller: it is against nothing there
 * until a step finds it to be. */
void Phys_Place (phys_body_t *body, uint32_t particle, const float at[3]);
/* The furthest any link is from what it allows, in units. */
float Phys_WorstLink (const phys_body_t *body);
/* The furthest any two bones are into each other, in units. */
float Phys_WorstBones (const phys_body_t *body);
/* The furthest any hinge's lower particle is out of its plane or past its
 * limit, in units. */
float Phys_WorstHinge (const phys_body_t *body);
/* The axis a hinge is bending about as the body lies, with the turn of the
 * bone above in it. False if it has none for the moment. */
bool Phys_HingeAxis (const phys_body_t *body, uint32_t hinge, float axis[3]);
#endif
