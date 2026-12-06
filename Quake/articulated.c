/* An articulated rigid body: composite-rigid-body forward dynamics over a
 * tree of one-axis joints. See articulated.h. Spatial algebra follows
 * Featherstone, "Rigid Body Dynamics Algorithms"; the frame of a link is at
 * its hinge, and the world is the parent of the root. */
#include "articulated.h"

#include <math.h>
#include <string.h>

/* ---- small vector and matrix helpers ---- */

static void cross3 (const float a[3], const float b[3], float out[3])
{
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

/* The 3x3 cross-product matrix of `a`, row-major, so that M * v = a x v. */
static void crossm (const float a[3], float out[9])
{
	out[0] = 0;
	out[1] = -a[2];
	out[2] = a[1];
	out[3] = a[2];
	out[4] = 0;
	out[5] = -a[0];
	out[6] = -a[1];
	out[7] = a[0];
	out[8] = 0;
}

static void matvec3 (const float m[9], const float v[3], float out[3])
{
	out[0] = m[0] * v[0] + m[1] * v[1] + m[2] * v[2];
	out[1] = m[3] * v[0] + m[4] * v[1] + m[5] * v[2];
	out[2] = m[6] * v[0] + m[7] * v[1] + m[8] * v[2];
}

static void matTvec3 (const float m[9], const float v[3], float out[3])
{
	out[0] = m[0] * v[0] + m[3] * v[1] + m[6] * v[2];
	out[1] = m[1] * v[0] + m[4] * v[1] + m[7] * v[2];
	out[2] = m[2] * v[0] + m[5] * v[1] + m[8] * v[2];
}

static void matmul3 (const float a[9], const float b[9], float out[9])
{
	float m[9];
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
			m[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
	memcpy (out, m, sizeof (m));
}

static void quat_mat (const float q[4], float m[9])
{
	const float x = q[0], y = q[1], z = q[2], w = q[3];
	const float xx = x * x, yy = y * y, zz = z * z, xy = x * y, xz = x * z, yz = y * z, wx = w * x, wy = w * y, wz = w * z;
	m[0] = 1 - 2 * (yy + zz);
	m[1] = 2 * (xy - wz);
	m[2] = 2 * (xz + wy);
	m[3] = 2 * (xy + wz);
	m[4] = 1 - 2 * (xx + zz);
	m[5] = 2 * (yz - wx);
	m[6] = 2 * (xz - wy);
	m[7] = 2 * (yz + wx);
	m[8] = 1 - 2 * (xx + yy);
}

static void mat_quat (const float m[9], float q[4])
{
	const float trace = m[0] + m[4] + m[8];
	if (trace > 0)
	{
		const float s = sqrtf (trace + 1.0f) * 2;
		q[3] = 0.25f * s;
		q[0] = (m[7] - m[5]) / s;
		q[1] = (m[2] - m[6]) / s;
		q[2] = (m[3] - m[1]) / s;
	}
	else if (m[0] > m[4] && m[0] > m[8])
	{
		const float s = sqrtf (1.0f + m[0] - m[4] - m[8]) * 2;
		q[3] = (m[7] - m[5]) / s;
		q[0] = 0.25f * s;
		q[1] = (m[1] + m[3]) / s;
		q[2] = (m[2] + m[6]) / s;
	}
	else if (m[4] > m[8])
	{
		const float s = sqrtf (1.0f + m[4] - m[0] - m[8]) * 2;
		q[3] = (m[2] - m[6]) / s;
		q[0] = (m[1] + m[3]) / s;
		q[1] = 0.25f * s;
		q[2] = (m[5] + m[7]) / s;
	}
	else
	{
		const float s = sqrtf (1.0f + m[8] - m[0] - m[4]) * 2;
		q[3] = (m[3] - m[1]) / s;
		q[0] = (m[2] + m[6]) / s;
		q[1] = (m[5] + m[7]) / s;
		q[2] = 0.25f * s;
	}
}

/* Rodrigues: a rotation by `angle` about the unit axis. */
static void axis_mat (const float axis[3], float angle, float m[9])
{
	const float c = cosf (angle), s = sinf (angle), t = 1 - c;
	m[0] = c + axis[0] * axis[0] * t;
	m[1] = axis[0] * axis[1] * t - axis[2] * s;
	m[2] = axis[0] * axis[2] * t + axis[1] * s;
	m[3] = axis[1] * axis[0] * t + axis[2] * s;
	m[4] = c + axis[1] * axis[1] * t;
	m[5] = axis[1] * axis[2] * t - axis[0] * s;
	m[6] = axis[2] * axis[0] * t - axis[1] * s;
	m[7] = axis[2] * axis[1] * t + axis[0] * s;
	m[8] = c + axis[2] * axis[2] * t;
}

static void quat_mul (float o[4], const float a[4], const float b[4])
{
	const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	o[0] = x;
	o[1] = y;
	o[2] = z;
	o[3] = w;
}

static void quat_normalize (float q[4])
{
	const float len = sqrtf (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (len > 1e-6f)
		for (int k = 0; k < 4; ++k)
			q[k] /= len;
}

/* The unit quaternion for a rotation by `angle` about `axis` (a unit axis). */
static void axis_quat (const float axis[3], float angle, float q[4])
{
	const float s = sinf (angle * 0.5f);
	q[0] = axis[0] * s;
	q[1] = axis[1] * s;
	q[2] = axis[2] * s;
	q[3] = cosf (angle * 0.5f);
}

/* Turns the quaternion `q` by the angular velocity `w` (in q's own frame) for
 * `dt` seconds: a right-multiply by exp(w dt / 2), robust for any magnitude. */
static void quat_spin (float q[4], const float w[3], float dt)
{
	const float wlen = sqrtf (w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
	if (wlen * dt < 1e-8f)
		return;
	const float axis[3] = {w[0] / wlen, w[1] / wlen, w[2] / wlen};
	float		dq[4], nq[4];
	axis_quat (axis, wlen * dt, dq);
	quat_mul (nq, q, dq);
	quat_normalize (nq);
	memcpy (q, nq, sizeof (nq));
}

/* The rotation vector (axis * angle) that turns `from` into `to`, expressed in
 * `from`'s frame. It is the log map of the short-way error rotation. */
static void quat_error (const float from[4], const float to[4], float err[3])
{
	float conj[4] = {-from[0], -from[1], -from[2], from[3]};
	float e[4];
	quat_mul (e, conj, to); /* e = conj(from) * to, in from's frame */
	if (e[3] < 0)
	{
		e[0] = -e[0];
		e[1] = -e[1];
		e[2] = -e[2];
		e[3] = -e[3];
	}
	const float vn = sqrtf (e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
	if (vn < 1e-6f)
	{
		err[0] = err[1] = err[2] = 0;
		return;
	}
	const float s = 2.0f * atan2f (vn, e[3]) / vn;
	err[0] = e[0] * s;
	err[1] = e[1] * s;
	err[2] = e[2] * s;
}

/* ---- 6-vector spatial algebra ---- */

/* The motion cross-product matrix: crm(m) * x = m x x, a motion cross. */
static void crm (const float m[6], float out[36])
{
	memset (out, 0, 36 * sizeof (float));
	float a[9], b[9];
	crossm (m, a);	   /* angular */
	crossm (m + 3, b); /* linear */
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
		{
			out[r * 6 + c] = a[r * 3 + c];				/* top-left */
			out[(r + 3) * 6 + c] = b[r * 3 + c];		/* bottom-left */
			out[(r + 3) * 6 + (c + 3)] = a[r * 3 + c]; /* bottom-right */
		}
}

/* The force cross-product matrix: crf(m) * f = m x* f = [w x n + v x f; w x f]. */
static void crf (const float m[6], float out[36])
{
	memset (out, 0, 36 * sizeof (float));
	float a[9], b[9];
	crossm (m, a);	   /* [w]x */
	crossm (m + 3, b); /* [v]x */
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
		{
			out[r * 6 + c] = a[r * 3 + c];				  /* top-left = [w]x */
			out[r * 6 + (c + 3)] = b[r * 3 + c];		  /* top-right = [v]x */
			out[(r + 3) * 6 + (c + 3)] = a[r * 3 + c];	  /* bottom-right = [w]x */
		}
}

/* The transform from a parent to a child at `r` in the parent, turned by E. */
static void xform (const float e[9], const float r[3], float out[36])
{
	memset (out, 0, 36 * sizeof (float));
	float er[9], rm[9];
	crossm (r, rm);
	matmul3 (e, rm, er); /* e * [r]x */
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 3; ++j)
		{
			out[i * 6 + j] = e[i * 3 + j];			  /* top-left = e */
			out[(i + 3) * 6 + j] = -er[i * 3 + j];	  /* bottom-left = -e[r]x */
			out[(i + 3) * 6 + (j + 3)] = e[i * 3 + j]; /* bottom-right = e */
		}
}

/* X^T, used to carry a force from the child to the parent. */
static void xformT (const float e[9], const float r[3], float out[36])
{
	memset (out, 0, 36 * sizeof (float));
	float er[9], rm[9];
	crossm (r, rm); /* [r]x */
	matmul3 (e, rm, er); /* e [r]x */
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 3; ++j)
		{
			out[i * 6 + j] = e[j * 3 + i];			   /* top-left = e^T */
			out[i * 6 + (j + 3)] = -er[j * 3 + i];	   /* top-right = [r]x e^T */
			out[(i + 3) * 6 + (j + 3)] = e[j * 3 + i]; /* bottom-right = e^T */
		}
}

/* The spatial inertia of a link about its frame origin, in its own frame. */
static void sinertia (float mass, const float com[3], const float inertia[3], float out[36])
{
	memset (out, 0, 36 * sizeof (float));
	float cm[9], cmt[9];
	crossm (com, cm);
	for (int i = 0; i < 9; ++i)
		cmt[i] = -cm[i]; /* [c]x^T */
	/* top-left = Ic + m ([c]x)([c]x)^T = Ic - m [c]x [c]x */
	float cc[9];
	matmul3 (cm, cm, cc);
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
			out[r * 6 + c] = (r == c ? inertia[r] : 0.0f) - mass * cc[r * 3 + c];
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
		{
			out[r * 6 + (c + 3)] = mass * cm[r * 3 + c];	 /* top-right = m [c]x */
			out[(r + 3) * 6 + c] = mass * cmt[r * 3 + c];	 /* bottom-left = m [c]x^T */
			out[(r + 3) * 6 + (c + 3)] = (r == c ? mass : 0); /* bottom-right = m I */
		}
}

static void m6vec (const float m[36], const float v[6], float out[6])
{
	for (int r = 0; r < 6; ++r)
	{
		float s = 0;
		for (int c = 0; c < 6; ++c)
			s += m[r * 6 + c] * v[c];
		out[r] = s;
	}
}

static void m6Tvec (const float m[36], const float v[6], float out[6])
{
	for (int r = 0; r < 6; ++r)
	{
		float s = 0;
		for (int c = 0; c < 6; ++c)
			s += m[c * 6 + r] * v[c];
		out[r] = s;
	}
}

static void m6mul (const float a[36], const float b[36], float out[36])
{
	float m[36];
	for (int r = 0; r < 6; ++r)
		for (int c = 0; c < 6; ++c)
		{
			float s = 0;
			for (int k = 0; k < 6; ++k)
				s += a[r * 6 + k] * b[k * 6 + c];
			m[r * 6 + c] = s;
		}
	memcpy (out, m, sizeof (m));
}

/* ---- the body ---- */

#define ART_DOF (6 + ART_MAX_LINKS) /* the most: a free root and a joint each */

static struct
{
	float rot[ART_MAX_LINKS][9];	 /* world = rot * local */
	float pos[ART_MAX_LINKS][3];	 /* the link's frame origin (the hinge) in the world */
	float xp[ART_MAX_LINKS][36];	 /* transform from parent to this link */
	float xpt[ART_MAX_LINKS][36];	 /* its transpose */
	float axis_world[ART_MAX_LINKS][3];
	float v[ART_MAX_LINKS][6];		 /* spatial velocity, in the link's frame */
	float a[ART_MAX_LINKS][6];		 /* spatial acceleration, in the link's frame */
	float I[ART_MAX_LINKS][36];		 /* spatial inertia, in the link's frame */
	float Ic[ART_MAX_LINKS][36];	 /* composite inertia */
	float S[ART_MAX_LINKS][6][6];	 /* joint subspace: columns are the joint's freedoms */
	int	  ndof[ART_MAX_LINKS];		 /* how many columns of S are used (6, 3, or 1) */
	float joint_inertia[ART_MAX_LINKS][3]; /* each link's inertia about its joint origin, by axis */
	float mass_matrix[ART_DOF][ART_DOF];
	float bias[ART_DOF], tau[ART_DOF], qdd[ART_DOF], qd[ART_DOF];
	int	  dof_of[ART_MAX_LINKS]; /* the first DOF index of each link's joint */
} art;

/* The number of freedoms a link's joint contributes. */
static int Art_LinkDof (const art_body_t *b, int i)
{
	if (i == 0)
		return b->root_free ? 6 : 0;
	return b->def[i].joint_type == ART_SPHERICAL ? 3 : (b->def[i].joint_type == ART_FIXED ? 0 : 1);
}

static int Art_Dof (const art_body_t *b)
{
	int d = 0;
	for (int i = 0; i < b->num_links; ++i)
		d += Art_LinkDof (b, i);
	return d;
}

void Art_Init (art_body_t *b, const art_linkdef_t *links, int n, bool root_free)
{
	memset (b, 0, sizeof (*b));
	if (!links || n < 1 || n > ART_MAX_LINKS) return;
	memcpy (b->def, links, (size_t)n * sizeof (art_linkdef_t));
	b->num_links = n;
	b->root_free = root_free;
	b->gravity[0] = b->gravity[1] = 0;
	b->gravity[2] = -9.81f;
	b->kp = 100.0f;
	b->kd = 20.0f;
	b->root_quat[3] = 1.0f;
	b->ground_z = 0.0f;
	b->contact_k = 2000.0f;
	b->contact_d = 100.0f;
	b->contact_mu = 1.0f;
	b->num_spheres = 0;
	for (int i = 1; i < n; ++i)
	{
		float len = sqrtf (links[i].axis[0] * links[i].axis[0] + links[i].axis[1] * links[i].axis[1] + links[i].axis[2] * links[i].axis[2]);
		if (len > 1e-6f)
			for (int k = 0; k < 3; ++k)
				b->def[i].axis[k] /= len;
	}
	/* The root's six freedoms come first, then each joint in link order. */
	int d = 0;
	art.dof_of[0] = 0;
	if (root_free) d = 6;
	for (int i = 1; i < n; ++i)
	{
		art.dof_of[i] = d;
		d += Art_LinkDof (b, i);
		b->ball_q[i][3] = 1.0f;		   /* a spherical joint starts at its bind orientation */
		b->ball_target[i][3] = 1.0f;
		/* The link's inertia about its joint origin, per axis (parallel axis
		 * theorem), so the PD can scale a uniform stiffness by it. */
		{
			const float *c = b->def[i].com;
			const float *in = b->def[i].inertia;
			art.joint_inertia[i][0] = in[0] + b->def[i].mass * (c[1] * c[1] + c[2] * c[2]);
			art.joint_inertia[i][1] = in[1] + b->def[i].mass * (c[0] * c[0] + c[2] * c[2]);
			art.joint_inertia[i][2] = in[2] + b->def[i].mass * (c[0] * c[0] + c[1] * c[1]);
		}
	}
}

/* Forward kinematics: every link's place, turn, and the joint transforms. */
static void Art_FK (const art_body_t *b)
{
	const int n = b->num_links;
	quat_mat (b->root_quat, art.rot[0]); /* world = rot * local */
	memcpy (art.pos[0], b->root_pos, sizeof (art.pos[0]));
	/* The root's transform from the world: the turn from world to root is
	 * rot^T, and the place is the root's. */
	float from_world[9];
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
			from_world[r * 3 + c] = art.rot[0][c * 3 + r];
	xform (from_world, art.pos[0], art.xp[0]);
	xformT (from_world, art.pos[0], art.xpt[0]);
	for (int i = 1; i < n; ++i)
	{
		const int p = b->def[i].parent;
		float	  e[9], ei[9], r[3];
		if (b->def[i].joint_type == ART_SPHERICAL)
		{
			quat_mat (b->ball_q[i], e); /* child -> parent */
			for (int row = 0; row < 3; ++row)
				for (int col = 0; col < 3; ++col)
					ei[row * 3 + col] = e[col * 3 + row]; /* parent -> child = transpose */
		}
		else if (b->def[i].joint_type == ART_FIXED)
		{
			memset (e, 0, sizeof (e));
			e[0] = e[4] = e[8] = 1.0f;
			memcpy (ei, e, sizeof (e));
		}
		else
		{
			axis_mat (b->def[i].axis, b->q[i], e); /* world = parent * turn(+q) */
			axis_mat (b->def[i].axis, -b->q[i], ei);
		}
		matmul3 (art.rot[p], e, art.rot[i]);
		matvec3 (art.rot[p], b->def[i].joint, r);
		for (int k = 0; k < 3; ++k)
			art.pos[i][k] = art.pos[p][k] + r[k];
		if (b->def[i].joint_type == ART_SPHERICAL)
			art.axis_world[i][0] = art.axis_world[i][1] = art.axis_world[i][2] = 0;
		else
			matvec3 (art.rot[p], b->def[i].axis, art.axis_world[i]);
		xform (ei, b->def[i].joint, art.xp[i]);
		xformT (ei, b->def[i].joint, art.xpt[i]);
	}
}

/* The joint subspace of each link, in its own frame. */
static void Art_Subspaces (const art_body_t *b)
{
	const int n = b->num_links;
	memset (art.S, 0, sizeof (art.S));
	for (int i = 0; i < n; ++i)
	{
		art.ndof[i] = Art_LinkDof (b, i);
		if (i == 0)
		{
			for (int d = 0; d < art.ndof[0]; ++d)
				art.S[0][d][d] = 1.0f; /* the root is free: a 6x6 identity */
		}
		else if (b->def[i].joint_type == ART_SPHERICAL)
		{
			for (int d = 0; d < 3; ++d)
				art.S[i][d][d] = 1.0f; /* S = [I; 0]: three angular freedoms */
		}
		else
		{
			for (int k = 0; k < 3; ++k)
				art.S[i][k][0] = b->def[i].axis[k]; /* S = [axis; 0] */
		}
	}
}

/* Velocities and inertias in the link frames. */
static void Art_VelocitiesAndInertias (const art_body_t *b)
{
	const int n = b->num_links;
	/* The root's spatial velocity, in its own frame: turn the world vector into it. */
	float ang[3], lin[3];
	matTvec3 (art.rot[0], b->root_angvel, ang);
	matTvec3 (art.rot[0], b->root_linvel, lin);
	if (!b->root_free)
		for (int k = 0; k < 3; ++k)
			ang[k] = lin[k] = 0;
	for (int k = 0; k < 3; ++k)
	{
		art.v[0][k] = ang[k];
		art.v[0][k + 3] = lin[k];
	}
	for (int i = 1; i < n; ++i)
	{
		float parent[6], sj[6];
		m6vec (art.xp[i], art.v[b->def[i].parent], parent);
		memset (sj, 0, sizeof (sj));
		if (b->def[i].joint_type == ART_SPHERICAL)
			for (int k = 0; k < 3; ++k)
				sj[k] = b->ball_omega[i][k]; /* S = [I; 0] */
		else
			for (int k = 0; k < 3; ++k)
				sj[k] = b->def[i].axis[k] * b->qdot[i]; /* S = [axis; 0] */
		for (int k = 0; k < 6; ++k)
			art.v[i][k] = parent[k] + sj[k];
	}
	for (int i = 0; i < n; ++i)
		sinertia (b->def[i].mass, b->def[i].com, b->def[i].inertia, art.I[i]);
}

/* The joint torques to hold the body as it is (gravity and Coriolis), by
 * inverse dynamics with the accelerations fixed. */
static void Art_Bias (const art_body_t *b)
{
	const int n = b->num_links;
	/* Gravity as a fictitious acceleration of the root. */
	float g[6] = {0, 0, 0, 0, 0, 0};
	float g_local[3];
	matTvec3 (art.rot[0], b->gravity, g_local);
	for (int k = 0; k < 3; ++k)
		g[k + 3] = -g_local[k];
	memcpy (art.a[0], g, sizeof (g));
	for (int i = 1; i < n; ++i)
	{
		float parent[6], cor[6], vc[36], sj[6];
		m6vec (art.xp[i], art.a[b->def[i].parent], parent);
		crm (art.v[i], vc);
		memset (sj, 0, sizeof (sj));
		for (int d = 0; d < art.ndof[i]; ++d)
		{
			const float qd = (b->def[i].joint_type == ART_SPHERICAL) ? b->ball_omega[i][d] : b->qdot[i];
			for (int k = 0; k < 6; ++k)
				sj[k] += art.S[i][k][d] * qd;
		}
		m6vec (vc, sj, cor);
		for (int k = 0; k < 6; ++k)
			art.a[i][k] = parent[k] + cor[k];
	}
	float f[ART_MAX_LINKS][6];
	memset (f, 0, sizeof (f));
	for (int i = n - 1; i >= 0; --i)
	{
		float iv[6], vf[6], cf[36], tmp[6];
		m6vec (art.I[i], art.a[i], iv);
		m6vec (art.I[i], art.v[i], vf);
		crf (art.v[i], cf);
		m6vec (cf, vf, tmp);
		for (int k = 0; k < 6; ++k)
			f[i][k] += iv[k] + tmp[k];
		if (i > 0)
		{
			float carried[6];
			m6Tvec (art.xp[i], f[i], carried);
			for (int k = 0; k < 6; ++k)
				f[b->def[i].parent][k] += carried[k];
		}
	}
	if (b->root_free)
		for (int k = 0; k < 6; ++k)
			art.bias[k] = f[0][k];
	for (int i = 1; i < n; ++i)
		for (int d = 0; d < art.ndof[i]; ++d)
		{
			float s = 0;
			for (int k = 0; k < 6; ++k)
				s += art.S[i][k][d] * f[i][k];
			art.bias[art.dof_of[i] + d] = s;
		}
}

/* The mass matrix, by the composite-rigid-body algorithm. */
static void Art_MassMatrix (const art_body_t *b)
{
	const int n = b->num_links;
	for (int i = 0; i < n; ++i)
		memcpy (art.Ic[i], art.I[i], sizeof (art.Ic[i]));
	for (int i = n - 1; i >= 1; --i)
	{
		const int	p = b->def[i].parent;
		float		xix[36], tmp[36];
		m6mul (art.xpt[i], art.Ic[i], tmp);
		m6mul (tmp, art.xp[i], xix);
		for (int k = 0; k < 36; ++k)
			art.Ic[p][k] += xix[k];
	}
	memset (art.mass_matrix, 0, sizeof (art.mass_matrix));
	for (int i = 0; i < n; ++i)
	{
		const int wi = art.ndof[i];
		for (int a = 0; a < wi; ++a)
		{
			float s[6];
			for (int k = 0; k < 6; ++k)
				s[k] = art.S[i][k][a];
			float f[6];
			m6vec (art.Ic[i], s, f);
			const int ii = art.dof_of[i] + a;
			int		  j = i;
			for (;;)
			{
				const int wj = art.ndof[j];
				for (int c = 0; c < wj; ++c)
				{
					float val = 0;
					for (int k = 0; k < 6; ++k)
						val += f[k] * art.S[j][k][c];
					const int jj = art.dof_of[j] + c;
					art.mass_matrix[ii][jj] = val;
					art.mass_matrix[jj][ii] = val;
				}
				if (j == 0) break;
				float up[6];
				m6Tvec (art.xp[j], f, up);
				memcpy (f, up, sizeof (f));
				j = b->def[j].parent;
			}
		}
	}
}

/* Penalty ground contact: each sphere that touches the plane pushes back with
 * a spring and damper; the force is carried to every joint it acts through.
 * Adds to art.tau, so it is called before the solve. */
static void Art_Contacts (const art_body_t *b)
{
	if (b->num_spheres <= 0 || b->contact_k <= 0.0f)
		return;
	const float mu = b->contact_mu;
	for (int s = 0; s < b->num_spheres; ++s)
	{
		const art_sphere_t *sp = &b->spheres[s];
		if (sp->link < 0 || sp->link >= b->num_links || sp->radius <= 0.0f)
			continue;
		const int l = sp->link;
		float	  cw[3], p[3];
		matvec3 (art.rot[l], sp->center, cw);
		for (int k = 0; k < 3; ++k)
			p[k] = art.pos[l][k] + cw[k];
		const float pen = sp->radius - (p[2] - b->ground_z);
		if (pen <= 0.0f)
			continue;
		/* The centre's velocity in the world. */
		float w[3], lin[3], arm[3], wxa[3], vp[3];
		matvec3 (art.rot[l], art.v[l], w);
		matvec3 (art.rot[l], art.v[l] + 3, lin);
		for (int k = 0; k < 3; ++k)
			arm[k] = p[k] - art.pos[l][k];
		cross3 (w, arm, wxa);
		for (int k = 0; k < 3; ++k)
			vp[k] = lin[k] + wxa[k];
		/* The normal force, up from the ground. */
		const float vn = vp[2];
		float		fn = b->contact_k * pen - b->contact_d * vn;
		if (fn < 0.0f)
			fn = 0.0f;
		float F[3] = {0, 0, fn};
		/* Coulomb friction against the tangent. */
		if (mu > 0.0f)
		{
			const float vmag = sqrtf (vp[0] * vp[0] + vp[1] * vp[1]);
			if (vmag > 1e-6f)
			{
				const float f = mu * fn / vmag;
				F[0] -= f * vp[0];
				F[1] -= f * vp[1];
			}
		}
		/* Carry the force up the chain to every joint it acts on. */
		int j = l;
		for (;;)
		{
			if (j == 0)
			{
				if (b->root_free)
				{
					float n_w[3], n_r[3], f_r[3], arm0[3];
					for (int k = 0; k < 3; ++k)
						arm0[k] = p[k] - b->root_pos[k];
					cross3 (arm0, F, n_w);
					matTvec3 (art.rot[0], n_w, n_r);
					matTvec3 (art.rot[0], F, f_r);
					for (int k = 0; k < 3; ++k)
					{
						art.tau[k] += n_r[k];
						art.tau[k + 3] += f_r[k];
					}
				}
				break;
			}
			float n_w[3];
			for (int k = 0; k < 3; ++k)
				arm[k] = p[k] - art.pos[j][k];
			cross3 (arm, F, n_w);
			if (b->def[j].joint_type == ART_SPHERICAL)
			{
				/* The whole torque, in the joint's frame, on all three freedoms. */
				float n_c[3];
				matTvec3 (art.rot[j], n_w, n_c);
				for (int k = 0; k < 3; ++k)
					art.tau[art.dof_of[j] + k] += n_c[k];
			}
			else if (b->def[j].joint_type == ART_REVOLUTE)
			{
				/* Only the component along the hinge axis. */
				art.tau[art.dof_of[j]] += art.axis_world[j][0] * n_w[0] + art.axis_world[j][1] * n_w[1] + art.axis_world[j][2] * n_w[2];
			}
			/* A fixed joint has no freedoms and passes the force through. */
			j = b->def[j].parent;
		}
	}
}

/* A small Gaussian solve of M x = rhs, in place. */
static bool Art_Solve (int n, float m[ART_DOF][ART_DOF], float rhs[ART_DOF])
{
	for (int col = 0; col < n; ++col)
	{
		int	   pivot = col;
		float  best = fabsf (m[col][col]);
		for (int r = col + 1; r < n; ++r)
			if (fabsf (m[r][col]) > best)
			{
				best = fabsf (m[r][col]);
				pivot = r;
			}
		if (best < 1e-12f) return false;
		if (pivot != col)
		{
			for (int c = 0; c < n; ++c)
			{
				float t = m[col][c];
				m[col][c] = m[pivot][c];
				m[pivot][c] = t;
			}
			float t = rhs[col];
			rhs[col] = rhs[pivot];
			rhs[pivot] = t;
		}
		for (int r = col + 1; r < n; ++r)
		{
			float f = m[r][col] / m[col][col];
			if (f == 0) continue;
			for (int c = col; c < n; ++c)
				m[r][c] -= f * m[col][c];
			rhs[r] -= f * rhs[col];
		}
	}
	for (int r = n - 1; r >= 0; --r)
	{
		float s = rhs[r];
		for (int c = r + 1; c < n; ++c)
			s -= m[r][c] * rhs[c];
		rhs[r] = s / m[r][r];
	}
	return true;
}

void Art_Step (art_body_t *b, float dt)
{
	if (!b || !(dt > 0) || !isfinite (dt) || b->num_links < 1) return;
	const int n = b->num_links, dof = Art_Dof (b);
	Art_FK (b);
	Art_Subspaces (b);
	Art_VelocitiesAndInertias (b);
	Art_Bias (b);
	Art_MassMatrix (b);

	/* The applied forces: a proportional-derivative hold on each joint, scaled
	 * by the link's own inertia about the joint (parallel axis theorem). A
	 * uniform stiffness and damping then behave alike on a heavy thigh and a
	 * light head, without depending on the floating root: `kp` is the square
	 * of the natural frequency and `kd` twice the damping ratio times it. */
	memset (art.tau, 0, sizeof (art.tau));
	for (int i = 1; i < n; ++i)
	{
		if (b->def[i].joint_type == ART_SPHERICAL)
		{
			float err[3];
			quat_error (b->ball_q[i], b->ball_target[i], err);
			for (int k = 0; k < 3; ++k)
				art.tau[art.dof_of[i] + k] = art.joint_inertia[i][k] * (b->kp * err[k] - b->kd * b->ball_omega[i][k]);
		}
		else if (b->def[i].joint_type == ART_REVOLUTE)
		{
			/* The inertia along the hinge axis. */
			const float *ax = b->def[i].axis;
			const float	 ieff = ax[0] * ax[0] * art.joint_inertia[i][0] + ax[1] * ax[1] * art.joint_inertia[i][1] + ax[2] * ax[2] * art.joint_inertia[i][2];
			art.tau[art.dof_of[i]] = ieff * (b->kp * (b->target[i] - b->q[i]) - b->kd * b->qdot[i]);
		}
	}
	Art_Contacts (b);

	/* M qdd = tau - bias. */
	float m[ART_DOF][ART_DOF];
	memcpy (m, art.mass_matrix, sizeof (m));
	for (int i = 0; i < dof; ++i)
		art.qdd[i] = art.tau[i] - art.bias[i];
	if (!Art_Solve (dof, m, art.qdd)) return;

	/* Integrate the joints. */
	for (int i = 1; i < n; ++i)
	{
		if (b->def[i].joint_type == ART_SPHERICAL)
		{
			for (int k = 0; k < 3; ++k)
				b->ball_omega[i][k] += art.qdd[art.dof_of[i] + k] * dt;
			/* Turn the joint by its angular velocity, which is in the child's
			 * frame, so the small rotation goes on the right. */
			quat_spin (b->ball_q[i], b->ball_omega[i], dt);
		}
		else if (b->def[i].joint_type == ART_REVOLUTE)
		{
			b->qdot[i] += art.qdd[art.dof_of[i]] * dt;
			b->q[i] += b->qdot[i] * dt;
		}
	}
	/* Integrate the root. */
	if (b->root_free)
	{
		/* The root's acceleration, in its own frame, turned back to the world. */
		float a_root[6];
		for (int k = 0; k < 6; ++k)
			a_root[k] = art.qdd[k];
		float ang[3], lin[3];
		matvec3 (art.rot[0], a_root, ang);
		matvec3 (art.rot[0], a_root + 3, lin);
		for (int k = 0; k < 3; ++k)
		{
			b->root_angvel[k] += ang[k] * dt;
			b->root_linvel[k] += lin[k] * dt;
			b->root_pos[k] += b->root_linvel[k] * dt;
		}
		/* Turn the root by its world-frame angular velocity (a left turn). */
		const float wlen = sqrtf (b->root_angvel[0] * b->root_angvel[0] + b->root_angvel[1] * b->root_angvel[1] + b->root_angvel[2] * b->root_angvel[2]);
		if (wlen * dt > 1e-8f)
		{
			const float axis[3] = {b->root_angvel[0] / wlen, b->root_angvel[1] / wlen, b->root_angvel[2] / wlen};
			float		dq[4], q[4];
			axis_quat (axis, wlen * dt, dq);
			quat_mul (q, dq, b->root_quat);
			quat_normalize (q);
			memcpy (b->root_quat, q, sizeof (q));
		}
	}
}

void Art_LinkTransform (const art_body_t *b, int i, float pos[3], float quat[4])
{
	if (!b || !pos || !quat || i < 0 || i >= b->num_links) return;
	Art_FK (b);
	memcpy (pos, art.pos[i], sizeof (art.pos[i]));
	mat_quat (art.rot[i], quat);
}

void Art_QuatLog (const float q[4], float out[3])
{
	const float identity[4] = {0, 0, 0, 1};
	quat_error (identity, q, out);
}

void Art_RotVecQuat (const float rv[3], float q[4])
{
	const float angle = sqrtf (rv[0] * rv[0] + rv[1] * rv[1] + rv[2] * rv[2]);
	if (angle < 1e-8f)
	{
		q[0] = q[1] = q[2] = 0;
		q[3] = 1;
		return;
	}
	const float s = sinf (angle * 0.5f) / angle;
	q[0] = rv[0] * s;
	q[1] = rv[1] * s;
	q[2] = rv[2] * s;
	q[3] = cosf (angle * 0.5f);
}

float Art_Energy (const art_body_t *b)
{
	if (!b || b->num_links < 1) return 0;
	Art_FK (b);
	Art_VelocitiesAndInertias (b);
	const int n = b->num_links;
	float e = 0;
	for (int i = 0; i < n; ++i)
	{
		/* The centre of mass in the world. */
		float com_w[3];
		matvec3 (art.rot[i], b->def[i].com, com_w);
		for (int k = 0; k < 3; ++k)
			com_w[k] += art.pos[i][k];
		/* Its velocity: the spatial velocity at the frame origin, carried to the COM. */
		float vcom[3];
		float arm[3] = {com_w[0] - art.pos[i][0], com_w[1] - art.pos[i][1], com_w[2] - art.pos[i][2]};
		float wxl[3], lin_w[3];
		/* v is in the link frame; turn it to the world. */
		matvec3 (art.rot[i], art.v[i], wxl);
		matvec3 (art.rot[i], art.v[i] + 3, lin_w);
		float cross[3];
		cross3 (wxl, arm, cross);
		for (int k = 0; k < 3; ++k)
			vcom[k] = lin_w[k] + cross[k];
		float ke = 0.5f * b->def[i].mass * (vcom[0] * vcom[0] + vcom[1] * vcom[1] + vcom[2] * vcom[2]);
		float wb[3];
		matTvec3 (art.rot[i], wxl, wb); /* angular velocity in the link frame */
		ke += 0.5f * (b->def[i].inertia[0] * wb[0] * wb[0] + b->def[i].inertia[1] * wb[1] * wb[1] + b->def[i].inertia[2] * wb[2] * wb[2]);
		e += ke - b->def[i].mass * (b->gravity[0] * com_w[0] + b->gravity[1] * com_w[1] + b->gravity[2] * com_w[2]);
	}
	return e;
}
