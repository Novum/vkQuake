/* An articulated rigid body: a tree of links joined by revolute or spherical
 * joints, on a free or fixed root. No engine dependencies. This is the
 * forward-dynamics core for a physics character: it takes joint torques and
 * returns how the body moves, with a root that a policy can genuinely balance
 * and turn.
 *
 * A link is a rigid body of a mass, a centre of mass and an inertia about it,
 * joined to its parent by a revolute joint (a hinge about one axis) or a
 * spherical joint (three rotational freedoms). The root may be free in the
 * world, or welded to it. Dynamics are the composite-rigid-body algorithm,
 * integrated semi-implicitly; gravity acts on every link, and a
 * proportional-derivative controller holds each joint near a target (an angle
 * for a revolute joint, an orientation quaternion for a spherical one).
 *
 * The state is the root's place, orientation and velocity, and each joint's
 * angle and rate. The observation a policy sees, and the target it sets, are
 * the caller's to define on top of these.
 */
#ifndef QUIVER_ARTICULATED_H
#define QUIVER_ARTICULATED_H
#include <stdbool.h>

#define ART_MAX_LINKS   24
#define ART_MAX_SPHERES 48

/* A joint's kind. */
enum
{
	ART_REVOLUTE = 0, /* one rotational degree of freedom about `axis` */
	ART_SPHERICAL = 1, /* three rotational degrees of freedom */
	ART_FIXED = 2	  /* welded: no freedoms, the link only adds mass */
};

typedef struct
{
	int	  parent;	 /* -1 for the root */
	int	  joint_type; /* ART_REVOLUTE, ART_SPHERICAL or ART_FIXED */
	float joint[3];	 /* where the hinge is, in the parent's frame */
	float axis[3];	 /* the hinge's unit axis, in the parent's frame; unused for spherical or fixed */
	float com[3];	 /* the centre of mass, in the link's own frame */
	float mass;
	float inertia[3]; /* principal inertias about the centre of mass, in the link's own frame */
} art_linkdef_t;

/* A collision sphere that rides on a link and presses against the ground. */
typedef struct
{
	int	  link;	   /* the link the sphere rides on */
	float center[3]; /* in the link's frame */
	float radius;
} art_sphere_t;

typedef struct
{
	/* Fixed at the beginning. */
	art_linkdef_t def[ART_MAX_LINKS];
	int			  num_links; /* 1 or more; link 0 is the root */
	bool		  root_free; /* the root floats; else it is welded to the world */
	float		  gravity[3];

	/* State. */
	float root_pos[3];
	float root_quat[4];	/* (x, y, z, w) */
	float root_linvel[3];
	float root_angvel[3];
	float q[ART_MAX_LINKS];	 /* a revolute joint's angle, one for each link but the root */
	float qdot[ART_MAX_LINKS];

	/* A spherical joint's state: an orientation quaternion and an angular
	 * velocity in the link's own frame. Unused by revolute joints. */
	float ball_q[ART_MAX_LINKS][4];
	float ball_omega[ART_MAX_LINKS][3];

	/* Control: a proportional-derivative hold on each joint. A revolute joint
	 * targets an angle; a spherical joint targets an orientation quaternion.
	 * The torque is scaled by each freedom's effective inertia, so `kp` is the
	 * square of the natural frequency (1/s^2) and `kd` twice the damping ratio
	 * times it (1/s). */
	float target[ART_MAX_LINKS];
	float ball_target[ART_MAX_LINKS][4];
	float kp, kd;

	/* Ground contact: spheres that touch the plane at z = ground_z. When there
	 * is at least one sphere and contact_k > 0, a penalty spring and damper
	 * push back, and the force is carried through the chain to the joints it
	 * acts on (and to a free root). */
	art_sphere_t spheres[ART_MAX_SPHERES];
	int			 num_spheres;
	float		 ground_z;	 /* the plane the spheres rest on */
	float		 contact_k;	 /* normal stiffness */
	float		 contact_d;	 /* normal damping */
	float		 contact_mu; /* friction against the tangent */
} art_body_t;

/* Sets a body up from `n` links. The joint axes are normalized; the root's
 * own `joint`, `axis`, `com`, `mass` and `inertia` are its frame's. */
void Art_Init (art_body_t *b, const art_linkdef_t *links, int n, bool root_free);
/* Moves the body on by `dt` seconds. */
void Art_Step (art_body_t *b, float dt);
/* A link's place and orientation in the world, for drawing. */
void Art_LinkTransform (const art_body_t *b, int i, float pos[3], float quat[4]);
/* The kinetic energy: conserved when nothing does work on the body. */
float Art_Energy (const art_body_t *b);

/* The rotation vector (axis * angle) of a unit quaternion. */
void Art_QuatLog (const float q[4], float out[3]);
/* The unit quaternion of a rotation vector (axis * angle). */
void Art_RotVecQuat (const float rv[3], float q[4]);
#endif
