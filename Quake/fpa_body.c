/*
fpa_body.c: First-Person Angband: the player's own body, seen when he looks down (DESIGN.md
"One's own body in the first-person view"). One model of fifteen bones (game/tools/body_model.py),
without a head; its bones are worked out anew each frame, never played from a list: the feet stay
where they were set down on the ground until they are lifted, the hips ride on the legs, the chest
hangs under the eyes and turns with the strokes. What he holds has arms of its own (v_axe.mdl ...),
so the body's are drawn only when his hands are empty.

Included by fpa_link.c.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/

#include "fpa_axe_turns.h"

enum { B_PELVIS, B_BELLY, B_CHEST, B_THIGH, B_SHIN, B_FOOT, B_TOES, B_ARM, B_FORE, B_SIDE = 6, B_NUM = 15 };	// the right side's six after the left's

#define BODY_SOLE		0.35f		// the shoe's, under his foot
#define BODY_AHEAD		0.8f		// how far the view is behind his own eyes: the chest comes into sight as he looks down
#define BODY_OVER		4.f			// how far his head goes out over his chest when he looks straight down
static const vec3_t	body_eye = {3.73f, 0.f, 46.23f}, body_neck = {0.2f, 0.f, 42.06f}, body_hand = {5.26f, 12.90f, 31.77f};		// his marks as body_model.py prints them

typedef struct { float m[3][3]; } turn_t;		// columns: ahead, left, up

typedef struct
{
	float		at[2], yaw;			// where his ankle stands over the ground, and which way
	float		from[2], fromyaw;	// where it was lifted
	float		z;					// the ground there
	float		k;					// how far through a step of its own, standing; 1 none
	qboolean	down;
} bodyfoot_t;

static struct
{
	qboolean	on;
	double		time;
	float		pos[2], vel[2], phase, hipyaw, hipz, off, air, stance;		// off: how long he has been off the ground
	bodyfoot_t	foot[2];
	vec3_t		eye;
	bonepose_t	bones[B_NUM];
} body;

static entity_t	body_ent;
static vec3_t	body_joint[B_NUM];			// as he stands for his model
static cvar_t	fpa_body = {"fpa_body", "1", CVAR_NONE};		// 2: with chase_active too; 3 and more: a likeness of him goes on before the view, to look at, turned by a hundred degrees for each 1 over 3

static cvar_t	fpa_shadow = {"fpa_shadow", "1", CVAR_NONE};		// his own shadow: 1 the sun's from a picture of him, other lights' from rounded shapes; 2 all from the shapes; 0 none

static float BodySmooth (float a, float b, float x)
{
	x = CLAMP (0.f, (x - a) / (b - a), 1.f);
	return x * x * (3.f - 2.f * x);
}

static float BodyAngle (float a)		// -180 to 180
{
	return a - 360.f * floorf ((a + 180.f) / 360.f);
}

// turned to yaw, then leaned ahead, then to the left side (degrees)
static turn_t BodyTurn (float yaw, float lean, float side)
{
	turn_t	t;
	float	sy = sin (yaw * M_PI / 180), cy = cos (yaw * M_PI / 180), sp = sin (lean * M_PI / 180), cp = cos (lean * M_PI / 180), sr = sin (side * M_PI / 180), cr = cos (side * M_PI / 180);
	vec3_t	left = {-sy, cy, 0.f}, up = {sp * cy, sp * sy, cp};
	int		i;

	VectorSet (t.m[0], cp * cy, cp * sy, -sp);
	for (i = 0; i < 3; i++)
	{
		t.m[1][i] = left[i] * cr - up[i] * sr;
		t.m[2][i] = up[i] * cr + left[i] * sr;
	}
	return t;
}

// a limb along d, its front toward f
static turn_t BodyLimb (const vec3_t d, const vec3_t f)
{
	turn_t	t;
	float	k;

	VectorScale (d, -1.f, t.m[2]);
	VectorNormalize (t.m[2]);
	k = DotProduct (f, t.m[2]);
	VectorMA (f, -k, t.m[2], t.m[0]);
	VectorNormalize (t.m[0]);
	CrossProduct (t.m[2], t.m[0], t.m[1]);
	return t;
}

static void BodyAt (const turn_t *t, const vec3_t at, const vec3_t v, vec3_t out)
{
	int		i;
	for (i = 0; i < 3; i++)
		out[i] = at[i] + t->m[0][i] * v[0] + t->m[1][i] * v[1] + t->m[2][i] * v[2];
}

// a bone there: from where its corners are in the model to where they are now, by the player's place
static void BodyBone (int bone, const turn_t *t, const turn_t *was, const vec3_t at, float size)
{
	float	r[3][3], *m = body.bones[bone].mat;
	int		i, j, k;

	for (i = 0; i < 3; i++)
		for (j = 0; j < 3; j++)
			for (k = 0, r[i][j] = 0.f; k < 3; k++)
				r[i][j] += t->m[k][i] * (was ? was->m[k][j] : (k == j)) * size;
	for (i = 0; i < 3; i++)
	{
		VectorCopy (r[i], &m[i * 4]);
		m[i * 4 + 3] = at[i] - body_ent.origin[i] - DotProduct (r[i], body_joint[bone]);
	}
}

static float BodyFloor (float x, float y, float z)		// under a foot, no more than a step from where he stands
{
	vec3_t	a = {x, y, z + 20.f}, b = {x, y, z - 20.f}, hit;
	float	land = fpa_land.on ? FPA_LandUnder (x, y, 3.f) : FPA_NO_LAND;

	TraceLine (a, b, hit);
	if (hit[2] <= b[2] + 0.1f || hit[2] >= a[2] - 0.1f)
		hit[2] = z;
	if (land > z - 20.f && land < z + 20.f)
		hit[2] = hit[2] == z ? land : q_max (hit[2], land);
	return hit[2];
}

// the hip at H, the ankle at A: the thigh and the shin, their knee ahead
static void BodyLeg (int side, vec3_t H, vec3_t A, const vec3_t ahead)
{
	int		t = B_THIGH + side * B_SIDE;
	vec3_t	d, K, was;
	turn_t	now, bind;
	float	l1, l2, l, a, h, k;

	VectorSubtract (body_joint[t + 1], body_joint[t], d);
	l1 = VectorLength (d);
	VectorSubtract (body_joint[t + 2], body_joint[t + 1], d);
	l2 = VectorLength (d);
	VectorSubtract (A, H, d);
	l = VectorNormalize (d);
	if (l > (l1 + l2) * 0.998f)
	{
		l = (l1 + l2) * 0.998f;
		VectorMA (H, l, d, A);
	}
	a = (l1 * l1 - l2 * l2 + l * l) / (2.f * l);
	h = sqrt (q_max (0.f, l1 * l1 - a * a));
	k = DotProduct (ahead, d);
	VectorMA (ahead, -k, d, K);
	VectorNormalize (K);
	VectorScale (K, h, K);
	VectorMA (K, a, d, K);
	VectorAdd (K, H, K);
	VectorSet (was, 1.f, 0.f, 0.f);
	VectorSubtract (body_joint[t + 1], body_joint[t], d);
	bind = BodyLimb (d, was);
	VectorSubtract (K, H, d);
	now = BodyLimb (d, ahead);
	BodyBone (t, &now, &bind, H, 1.f);
	VectorSubtract (body_joint[t + 2], body_joint[t + 1], d);
	bind = BodyLimb (d, was);
	VectorSubtract (A, K, d);
	now = BodyLimb (d, ahead);
	BodyBone (t + 1, &now, &bind, K, 1.f);
}

static void BodyFrame (void)
{
	entity_t	*me = &cl_entities[cl.viewentity];
	float		dt = CLAMP (0.0, cl.time - body.time, 0.1), yaw = cl.viewangles[YAW], look = CLAMP (0.f, cl.viewangles[PITCH], 90.f) * M_PI / 180;
	float		c = cos (yaw * M_PI / 180), s = sin (yaw * M_PI / 180), speed, floor0 = me->origin[2] - 24.f + FPA_SnowRise (), axe = FPA_AxeFrame (), turn = 0.f, bent = 0.f;
	float		stride = 1.f, duty = 1.f, reach = 0.f, dir[2] = {c, s}, lean, over, want, spread, f, pitch[2], legs, apart;
	float		eyeoff, hips[2], base[2];
	vec3_t		P, N, C, B, H[2], A[2], v, ahead;
	turn_t		hip, chest, belly, foot, toes;
	qboolean	walks, jumped = !body.on || cl.time < body.time || cl.time - body.time > 0.5 || fabsf (me->origin[0] - body.pos[0]) + fabsf (me->origin[1] - body.pos[1]) > 64.f;
	int			i, j;

	if (body.on && cl.time == body.time)
		return;
	body.time = cl.time;
	VectorCopy (me->origin, body_ent.origin);

	// how fast he goes over the ground
	if (jumped)
		body.vel[0] = body.vel[1] = 0.f;
	else if (dt > 0.f)
		for (i = 0; i < 2; i++)
			body.vel[i] += ((me->origin[i] - body.pos[i]) / dt - body.vel[i]) * (1.f - exp (-dt * 14.f));
	body.pos[0] = me->origin[0];
	body.pos[1] = me->origin[1];
	speed = sqrt (body.vel[0] * body.vel[0] + body.vel[1] * body.vel[1]);
	walks = speed > 14.f;
	body.off = cl.onground || jumped ? 0.f : body.off + dt;		// (on uneven ground he leaves it for a moment at every other step)
	body.air = body.off > 0.14f ? q_min (1.f, body.air + dt * 6.f) : q_max (0.f, body.air - dt * 8.f);

	// the stroke he is in
	if (axe >= 0.f)
	{
		i = CLAMP (0, (int) axe, (int) countof (axe_turns) - 2);
		f = CLAMP (0.f, axe - i, 1.f);
		turn = (axe_turns[i][0] + (axe_turns[i + 1][0] - axe_turns[i][0]) * f) * (FPA_AxeLeft () ? -1.f : 1.f);
		bent = (axe_turns[i][1] + (axe_turns[i + 1][1] - axe_turns[i][1]) * f) / 100.f;
	}
	body.stance = axe > 0.f || FPA_DigLean () > 0.f ? 1.6f : q_max (0.f, body.stance - dt);		// he keeps his stand a while between strokes

	// under his eyes; bent out over his chest, his hips go back for it
	over = BODY_OVER * sin (look) * sin (look);
	eyeoff = body_eye[0] - BODY_AHEAD + over;
	base[0] = body.eye[0] - c * eyeoff;
	base[1] = body.eye[1] - s * eyeoff;
	f = (base[0] - me->origin[0]) * c + (base[1] - me->origin[1]) * s + body_eye[0] - BODY_AHEAD + over;		// how far he leans out to reach something
	want = f > 0.f ? q_min (f * 0.45f, 9.f) : 0.f;
	hips[0] = base[0] - c * want;
	hips[1] = base[1] - s * want;

	// the way he steps
	if (walks)
	{
		float	ms = speed / 28.f;
		dir[0] = body.vel[0] / speed;
		dir[1] = body.vel[1] / speed;
		stride = 2.f * (0.45f + 0.155f * ms) * 28.f;
		duty = 0.18f + 0.62f * exp (-0.25f * ms);
		reach = duty * stride;
		body.phase += speed * dt / stride;
		body.phase -= floorf (body.phase);
		f = BodyAngle (atan2 (dir[1], dir[0]) * 180 / M_PI - yaw);
		if (fabsf (f) > 100.f)
			f = BodyAngle (f + 180.f);
		want = yaw + CLAMP (-40.f, f * 0.55f, 40.f);
	}
	else
	{
		want = body.foot[0].yaw + BodyAngle (body.foot[1].yaw - body.foot[0].yaw) * 0.5f;
		want = yaw + CLAMP (-32.f, BodyAngle (want - yaw), 32.f);
	}
	if (jumped)
		body.hipyaw = want = yaw;
	body.hipyaw += BodyAngle (want - body.hipyaw) * (1.f - exp (-dt * 10.f));
	want = CLAMP (-45.f, BodyAngle (body.hipyaw - yaw), 45.f);
	body.hipyaw = yaw + want;

	// the feet
	spread = walks ? 2.4f - 0.9f * BodySmooth (60.f, 180.f, speed) : body.stance > 0.f ? 5.2f : 3.1f;
	legs = 5.3f * BodySmooth (40.f, 170.f, speed) + 2.f;
	for (i = 0; i < 2; i++)
	{
		bodyfoot_t	*ft = &body.foot[i], *other = &body.foot[1 - i];
		float		side = i ? -1.f : 1.f, u = body.phase + 0.5f * i, home[2], out = walks ? 3.f : 8.f, k, e, lift = 0.f;
		float		fy = (walks ? body.hipyaw : yaw) + side * out, hc = cos (body.hipyaw * M_PI / 180), hs = sin (body.hipyaw * M_PI / 180);

		pitch[i] = 0.f;
		apart = walks ? 0.f : body.stance > 0.f ? 3.8f * side * (FPA_AxeLeft () ? -1.f : 1.f) : 0.9f * side;		// the foot across from the raised axe ahead
		// (his feet don't slide as he looks up and down: they stand in between)
		k = walks ? 0.f : over - 0.5f * BODY_OVER;
		home[0] = hips[0] + c * (k + apart) - hs * side * spread;
		home[1] = hips[1] + s * (k + apart) + hc * side * spread;
		u -= floorf (u);
		if (jumped)
		{
			VectorSet (ft->at, home[0], home[1], fy);
			ft->k = 1.f;
			ft->down = true;
		}
		else if (body.air > 0.5f)
		{	// off the ground: they hang under him, one a little ahead
			e = 1.f - exp (-dt * 12.f);
			ft->at[0] += (home[0] + c * 3.f * side - ft->at[0]) * e + body.vel[0] * dt * (1.f - e);
			ft->at[1] += (home[1] + s * 3.f * side - ft->at[1]) * e + body.vel[1] * dt * (1.f - e);
			ft->yaw += BodyAngle (fy - ft->yaw) * e;
			ft->from[0] = ft->at[0];
			ft->from[1] = ft->at[1];
			ft->fromyaw = ft->yaw;
			ft->down = false;
			ft->k = 0.f;
			pitch[i] = 18.f;
		}
		else if (walks && u < duty)
		{
			k = u / duty;
			if (!ft->down && k > 0.4f)
				;			// (begun in the middle: he goes on with the step he is in)
			ft->down = true;
			ft->k = 1.f;
			f = (ft->at[0] - home[0]) * dir[0] + (ft->at[1] - home[1]) * dir[1];
			e = (0.5f - k) * reach - 0.04f * stride - f;		// how far off it is from where it would be
			if (fabsf (e) > 6.f)
			{
				ft->at[0] += dir[0] * (e - (e > 0.f ? 6.f : -6.f));
				ft->at[1] += dir[1] * (e - (e > 0.f ? 6.f : -6.f));
			}
			f = (ft->at[1] - home[1]) * dir[0] - (ft->at[0] - home[0]) * dir[1];
			if (fabsf (f) > 5.f)
			{
				f -= f > 0.f ? 5.f : -5.f;
				ft->at[0] += dir[1] * f;
				ft->at[1] -= dir[0] * f;
			}
			ft->from[0] = ft->at[0];
			ft->from[1] = ft->at[1];
			ft->fromyaw = ft->yaw;
			pitch[i] = -8.f * q_max (0.f, 1.f - k / 0.14f) + 28.f * pow (q_max (0.f, (k - 0.70f) / 0.30f), 1.5);
		}
		else if (walks)
		{	// swinging through, to where it will be under him in time
			k = (u - duty) / (1.f - duty);
			f = 0.5f * reach - 0.04f * stride + (1.f - k) * (1.f - duty) * stride;
			e = BodySmooth (0.f, 1.f, k);
			ft->down = false;
			ft->k = 0.f;
			ft->at[0] = ft->from[0] + (home[0] + dir[0] * f - ft->from[0]) * e;
			ft->at[1] = ft->from[1] + (home[1] + dir[1] * f - ft->from[1]) * e;
			ft->yaw = ft->fromyaw + BodyAngle (fy - ft->fromyaw) * e;
			lift = legs * pow (sin (M_PI * q_min (1.f, k * 1.08f)), 0.8);
			pitch[i] = (28.f + 4.f * legs) * (1.f - BodySmooth (0.f, 0.4f, k)) - 10.f * BodySmooth (0.7f, 1.f, k);
		}
		else
		{	// he stands: a foot is set anew only when it is well off, one after the other
			f = sqrt ((ft->at[0] - home[0]) * (ft->at[0] - home[0]) + (ft->at[1] - home[1]) * (ft->at[1] - home[1]));
			if (ft->k >= 1.f && other->k >= 1.f && (f > 4.f || fabsf (BodyAngle (fy - ft->yaw)) > 28.f))
			{
				ft->k = 0.f;
				ft->from[0] = ft->at[0];
				ft->from[1] = ft->at[1];
				ft->fromyaw = ft->yaw;
			}
			if (ft->k < 1.f)
			{
				ft->k = q_min (1.f, ft->k + dt / 0.34f);
				e = BodySmooth (0.f, 1.f, ft->k);
				ft->at[0] = ft->from[0] + (home[0] - ft->from[0]) * e;
				ft->at[1] = ft->from[1] + (home[1] - ft->from[1]) * e;
				ft->yaw = ft->fromyaw + BodyAngle (fy - ft->fromyaw) * e;
				lift = 1.8f * sin (M_PI * ft->k);
				pitch[i] = 14.f * sin (M_PI * ft->k);
			}
			ft->down = ft->k >= 1.f;
		}
		f = BodyFloor (ft->at[0], ft->at[1], floor0);
		ft->z = jumped ? f : ft->z + (f - ft->z) * (1.f - exp (-dt * 25.f));
		if (body.air > 0.f)
			ft->z += (floor0 - 1.5f - side - ft->z) * body.air;

		// the ankle, over the ball of the foot as the heel comes up
		foot = BodyTurn (ft->yaw, pitch[i], 0.f);
		VectorSubtract (body_joint[B_TOES + i * B_SIDE], body_joint[B_FOOT + i * B_SIDE], v);
		A[i][0] = ft->at[0] + cos (ft->yaw * M_PI / 180) * v[0];
		A[i][1] = ft->at[1] + sin (ft->yaw * M_PI / 180) * v[0];
		A[i][2] = ft->z + BODY_SOLE + lift + body_joint[B_TOES][2];
		VectorScale (v, -1.f, v);
		v[1] = 0.f;
		VectorCopy (A[i], N);
		BodyAt (&foot, N, v, A[i]);
	}

	// the hips: the forward foot's side ahead, as high as the legs that stand reach
	f = (body.foot[0].at[0] - body.foot[1].at[0]) * cos (body.hipyaw * M_PI / 180) + (body.foot[0].at[1] - body.foot[1].at[1]) * sin (body.hipyaw * M_PI / 180);
	f = CLAMP (-24.f, f, 24.f) * (walks ? 0.4f : 0.2f);
	lean = walks ? BodySmooth (60.f, 200.f, speed) * 9.f * (dir[0] * c + dir[1] * s) : 0.f;
	hip = BodyTurn (body.hipyaw - f, lean * 0.6f + 5.f * bent, 0.f);
	P[0] = hips[0];
	P[1] = hips[1];
	want = floor0 + BODY_SOLE + body_joint[B_PELVIS][2] - 0.35f - 0.8f * bent;
	for (i = 0; i < 2; i++)
		if (body.foot[i].down || body.air > 0.5f)
		{
			vec3_t	at = {P[0], P[1], 0.f};
			VectorSubtract (body_joint[B_THIGH + i * B_SIDE], body_joint[B_PELVIS], v);
			BodyAt (&hip, at, v, H[i]);
			VectorSubtract (body_joint[B_SHIN + i * B_SIDE], body_joint[B_THIGH + i * B_SIDE], v);
			f = VectorLength (v);
			VectorSubtract (body_joint[B_FOOT + i * B_SIDE], body_joint[B_SHIN + i * B_SIDE], v);
			f = 0.985f * (f + VectorLength (v));
			f = A[i][2] - H[i][2] + sqrt (q_max (100.f, f * f - (A[i][0] - H[i][0]) * (A[i][0] - H[i][0]) - (A[i][1] - H[i][1]) * (A[i][1] - H[i][1])));
			want = q_min (want, f);
		}
	want = q_max (want, floor0 + body_joint[B_PELVIS][2] - 9.f);
	body.hipz = jumped ? want - floor0 : body.hipz + (want - floor0 - body.hipz) * (1.f - exp (-dt * 18.f));
	P[2] = floor0 + body.hipz;
	BodyBone (B_PELVIS, &hip, NULL, P, 1.f);
	for (i = 0; i < 2; i++)
	{
		float	y = body.hipyaw + BodyAngle (body.foot[i].yaw - body.hipyaw) * 0.6f;
		VectorSubtract (body_joint[B_THIGH + i * B_SIDE], body_joint[B_PELVIS], v);
		BodyAt (&hip, P, v, H[i]);
		VectorSet (ahead, cos (y * M_PI / 180), sin (y * M_PI / 180), 0.15f);
		BodyLeg (i, H[i], A[i], ahead);
		foot = BodyTurn (body.foot[i].yaw, pitch[i], 0.f);
		BodyBone (B_FOOT + i * B_SIDE, &foot, NULL, A[i], 1.f);
		VectorSubtract (body_joint[B_TOES + i * B_SIDE], body_joint[B_FOOT + i * B_SIDE], v);
		BodyAt (&foot, A[i], v, N);
		toes = BodyTurn (body.foot[i].yaw, body.foot[i].down ? q_min (pitch[i], 0.f) : pitch[i] * 0.7f, 0.f);
		BodyBone (B_TOES + i * B_SIDE, &toes, NULL, N, 1.f);
	}

	// the chest hangs from under his eyes, wherever they go, and turns against the hips and with the strokes
	f = (body.foot[0].at[0] - body.foot[1].at[0]) * dir[0] + (body.foot[0].at[1] - body.foot[1].at[1]) * dir[1];
	f = walks ? CLAMP (-24.f, f, 24.f) * 0.35f : 0.f;
	lean += 5.f * sin (look) + 14.f * bent;
	chest = BodyTurn (yaw + turn * 0.8f + f, lean, 0.f);
	N[0] = base[0] + c * body_neck[0];
	N[1] = base[1] + s * body_neck[0];
	N[2] = body.eye[2] + body_neck[2] - body_eye[2] - 0.6f * sin (look);
	VectorSubtract (body_joint[B_CHEST], body_neck, v);
	BodyAt (&chest, N, v, C);
	BodyBone (B_CHEST, &chest, NULL, C, 1.f);
	belly = BodyTurn (body.hipyaw + BodyAngle (yaw + turn * 0.8f + f - body.hipyaw) * 0.45f, lean * 0.6f, 0.f);
	VectorSubtract (body_joint[B_BELLY], body_joint[B_PELVIS], v);
	BodyAt (&hip, P, v, B);
	VectorSubtract (body_joint[B_BELLY], body_joint[B_CHEST], v);
	BodyAt (&chest, C, v, N);
	for (i = 0; i < 3; i++)
		B[i] = 0.5f * (B[i] + N[i]);
	BodyBone (B_BELLY, &belly, NULL, B, 1.f);

	// his arms, when what he holds has none: hanging, swinging against the legs
	for (i = 0; i < 2; i++)
	{
		float	side = i ? -1.f : 1.f, swing, elbow, run = BodySmooth (60.f, 180.f, speed), high, low = tanf (DEG2RAD (r_refdef.fov_y * 0.5f + 13.f));
		vec3_t	d, thumb, was = {1.f, 0.f, 0.f}, E;
		turn_t	now, bind;
		int		a = B_ARM + i * B_SIDE;

		VectorSubtract (body_joint[a], body_joint[B_CHEST], v);
		BodyAt (&chest, C, v, N);
		if (cl.viewent.model && r_drawviewmodel.value)
		{
			BodyBone (a, &chest, NULL, N, 0.f);
			BodyBone (a + 1, &chest, NULL, N, 0.f);
			continue;
		}
		f = walks ? (body.foot[1 - i].at[0] - body.foot[i].at[0]) * dir[0] + (body.foot[1 - i].at[1] - body.foot[i].at[1]) * dir[1] : 0.f;
		swing = CLAMP (-24.f, f, 24.f) * (0.9f + 0.5f * run) + 3.f;
		elbow = 12.f + 62.f * run + q_max (0.f, swing) * 0.5f;
		for (high = 1.f; high > 0.f; high -= 0.05f)
		{	// he sees his hands only when he looks down (user, 2026-12-28): no higher than under the picture's lower edge as he looks ahead
			float	a = swing * high * M_PI / 180, b = (swing + elbow) * high * M_PI / 180, on = N[0] * c + N[1] * s - body.eye[0] * c - body.eye[1] * s, down = body.eye[2] - N[2];
			on += 6.2f * sinf (a) + 8.5f * sinf (b);
			down += 6.2f * cosf (a) + 8.5f * cosf (b);
			if (on < 1.f || down > on * low)
				break;
		}
		swing *= high;
		elbow *= high;
		for (j = 0; j < 2; j++)
		{
			float	g = (swing + j * elbow) * M_PI / 180, w = j ? -0.10f : 0.17f;
			for (f = 0.f; f < 3.f; f++)
			{
				d[(int) f] = chest.m[0][(int) f] * sin (g) - chest.m[2][(int) f] * cos (g) + chest.m[1][(int) f] * side * w;
				thumb[(int) f] = chest.m[0][(int) f] * cos (g) + chest.m[2][(int) f] * sin (g);		// ahead as he hangs it, up as it rises: not always ahead, or a raised hand rolls over
			}
			VectorNormalize (d);
			VectorSubtract (j ? body_hand : body_joint[B_FORE], j ? body_joint[B_FORE] : body_joint[B_ARM], v);
			v[1] *= side;
			bind = BodyLimb (v, was);
			now = BodyLimb (d, thumb);
			BodyBone (a + j, &now, &bind, N, 1.f);
			VectorMA (N, VectorLength (v), d, E);
			VectorCopy (E, N);
		}
	}
	body.on = true;
}

// view.c: how far the arms with what they hold stay behind the look as it goes down, degrees: at rest they are held before
// his body, not before his eyes; for a stroke they go to where he looks
float FPA_BodyArms (void)
{
	static float	rest = 1.f;
	float			strike, dt = CLAMP (0.f, host_frametime, 0.1f), down = cl.viewangles[PITCH] - 12.f;
	qboolean		busy = FPA_ShovelFrame () > 0.f || FPA_SwingFraction (&strike) >= 0.f;

	rest = busy ? q_max (0.f, rest - dt * 6.f) : q_min (1.f, rest + dt * 2.5f);
	return fpa_body.value && down > 0.f ? 0.68f * down * down / (down + 10.f) * BodySmooth (0.f, 1.f, rest) : 0.f;
}

// view.c, once the eyes' place is known
void FPA_BodyEye (const vec3_t eye)
{
	VectorCopy (eye, body.eye);
}

// r_alias.c: this model's bones, NULL for any other
const void *FPA_BodyPose (const entity_t *e, size_t *size)
{
	if (e != &body_ent)
		return NULL;
	*size = sizeof (body.bones);
	return body.bones;
}

static qboolean BodyReady (void)		// where he stands this frame, if he is to be seen
{
	entity_t	*e = &body_ent;

	if (!fpa_body.value || !r_drawentities.value || cl.stats[STAT_HEALTH] <= 0 || !e->model || (chase_active.value && fpa_body.value < 2.f) || cl.viewentity < 1)
	{
		body.on = false;
		return false;
	}
	BodyFrame ();
	VectorCopy (cl_entities[cl.viewentity].origin, e->origin);
	e->angles[YAW] = 0.f;
	if (fpa_body.value >= 3.f)
	{
		e->origin[0] += 80.f * cos (cl.viewangles[YAW] * M_PI / 180);
		e->origin[1] += 80.f * sin (cl.viewangles[YAW] * M_PI / 180);
		e->angles[YAW] = (fpa_body.value - 3.f) * 100.f;
	}
	return true;
}

void FPA_BodyDraw (void)		// gl_rmain.c, before what he holds
{
	entity_t	*e = &body_ent;

	if (BodyReady ())
		R_DrawAliasModels (&e, 1);
}

// him as rounded shapes, as he stands for his model: the bone, one end and how thick there, the other; the left side's go for the right too
static const struct { int bone; float a[4], b[4]; } body_shapes[] =
{
	{B_CHEST, {0.3f, 0.f, 42.f, 1.7f}, {0.8f, 0.f, 45.5f, 1.7f}},		// (his neck and his head: the model has none, so they stand first, and serve the picture too)
	{B_CHEST, {1.2f, 0.f, 46.f, 2.7f}, {0.8f, 0.f, 48.4f, 3.1f}},
	{B_PELVIS, {1.1f, -2.1f, 29.f, 3.6f}, {1.1f, 2.1f, 29.f, 3.6f}},
	{B_BELLY, {1.4f, -1.2f, 34.f, 3.4f}, {1.4f, 1.2f, 34.f, 3.4f}},
	{B_CHEST, {1.2f, -2.4f, 37.8f, 3.4f}, {1.2f, 2.4f, 37.8f, 3.4f}},
	{B_CHEST, {1.f, -3.8f, 40.8f, 2.9f}, {1.f, 3.8f, 40.8f, 2.9f}},
	{B_THIGH, {0.6f, 3.1f, 25.5f, 3.f}, {0.7f, 2.85f, 13.3f, 2.1f}},
	{B_SHIN, {0.5f, 2.85f, 13.3f, 2.1f}, {0.f, 3.f, 2.5f, 1.3f}},
	{B_FOOT, {-0.5f, 3.f, 1.f, 1.3f}, {3.5f, 3.f, 0.7f, 1.3f}},
	{B_TOES, {3.6f, 3.f, 0.4f, 1.2f}, {4.8f, 3.f, 0.3f, 1.f}},
	{B_ARM, {0.44f, 5.6f, 39.8f, 1.8f}, {0.39f, 9.36f, 34.9f, 1.5f}},
	{B_FORE, {0.39f, 9.36f, 34.9f, 1.4f}, {5.26f, 12.9f, 31.77f, 0.9f}},
	{B_FORE, {5.26f, 12.9f, 31.77f, 1.f}, {8.2f, 13.4f, 29.4f, 1.2f}},
};
#define BODY_WIDE		46.f		// from his middle to the end of what he holds
#define BODY_SUN_SIDE	512			// the sun's picture of him, texels

static GLuint	body_suntex, body_sunfbo;

static void BodyShape (int n, const float v[4], int bone, float side, float out[4])
{
	const float	*m = body.bones[bone].mat, a = body_ent.angles[YAW] * M_PI / 180;
	float		p[3];
	int			i;

	for (i = 0; i < 3; i++)
		p[i] = m[i * 4] * v[0] + m[i * 4 + 1] * v[1] * side + m[i * 4 + 2] * v[2] + m[i * 4 + 3];
	out[0] = body_ent.origin[0] + cos (a) * p[0] - sin (a) * p[1];
	out[1] = body_ent.origin[1] + sin (a) * p[0] + cos (a) * p[1];
	out[2] = body_ent.origin[2] + p[2];
	out[3] = v[3];
}

// gl_rmain.c, before the frame's numbers go to the card: what his shadow needs
void FPA_BodyShade (void)
{
	gpuframedata_t	*f = &r_framedata;
	int				i, k, n = 0;

	f->fpabodyat[3] = 0.f;
	f->fpabodyhow[0] = f->fpabodyhow[1] = 0;
	if (!fpa_shadow.value || !BodyReady ())
		return;
	VectorCopy (body_ent.origin, f->fpabodyat);
	f->fpabodyat[2] += 3.f;
	f->fpabodyat[3] = BODY_WIDE;
	for (i = 0; i < countof (body_shapes); i++)
		for (k = 0; k < (body_shapes[i].bone >= B_THIGH ? 2 : 1); k++)
		{
			int		bone = body_shapes[i].bone + k * B_SIDE;
			float	*m = body.bones[bone].mat;
			if (n * 2 + 2 > countof (f->fpabodyshape) || (!m[0] && !m[1] && !m[2]))		// (arms not his own aren't drawn)
				continue;
			BodyShape (n, body_shapes[i].a, bone, k ? -1.f : 1.f, f->fpabodyshape[n * 2]);
			BodyShape (n, body_shapes[i].b, bone, k ? -1.f : 1.f, f->fpabodyshape[n * 2 + 1]);
			n++;
		}
	f->fpabodyhow[0] = n;
	if (fpa_shadow.value == 1.f && gl_clipcontrol_able && f->fpasun[3] && f->fpasun[2] > 0.f && q_max (f->fpasuncolor[0], f->fpasuncolor[1]) > 0.002f)
	{	// across it to the right, up it, and toward the sun (0 to 1, the nearest the sun 1)
		vec3_t	ahead, right, up, any = {0.f, 0.f, 1.f};
		float	*m = f->fpabodysun;

		VectorScale (f->fpasun, -1.f, ahead);
		if (fabsf (ahead[2]) > 0.95f)
			VectorSet (any, 1.f, 0.f, 0.f);
		CrossProduct (ahead, any, right);
		VectorNormalize (right);
		CrossProduct (right, ahead, up);
		for (i = 0; i < 3; i++)
		{
			m[i * 4] = right[i] / BODY_WIDE;
			m[i * 4 + 1] = up[i] / BODY_WIDE;
			m[i * 4 + 2] = -0.5f * ahead[i] / BODY_WIDE;
			m[i * 4 + 3] = 0.f;
		}
		m[12] = -DotProduct (right, f->fpabodyat) / BODY_WIDE;
		m[13] = -DotProduct (up, f->fpabodyat) / BODY_WIDE;
		m[14] = 0.5f + 0.5f * DotProduct (ahead, f->fpabodyat) / BODY_WIDE;
		m[15] = 1.f;
		f->fpabodyhow[1] = 1;
	}
}

// gl_rmain.c, before anything is lit: him and what he holds, as the sun sees them
void FPA_BodySun (void)
{
	entity_t	*ents[2] = {&body_ent, &cl.viewent};
	GLint		was, view[4];
	float		mine[16];

	if (!r_framedata.fpabodyhow[1])
		return;
	GL_BeginGroup ("fpa body, as the sun sees it");
	glGetIntegerv (GL_FRAMEBUFFER_BINDING, &was);
	glGetIntegerv (GL_VIEWPORT, view);
	if (!body_sunfbo)
	{
		glGenTextures (1, &body_suntex);
		GL_BindNative (GL_TEXTURE28, GL_TEXTURE_2D, body_suntex);
		GL_ObjectLabelFunc (GL_TEXTURE, body_suntex, -1, "fpa body, as the sun sees it");
		glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, BODY_SUN_SIDE, BODY_SUN_SIDE, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		GL_GenFramebuffersFunc (1, &body_sunfbo);
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, body_sunfbo);
		GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, body_suntex, 0);
		glDrawBuffer (GL_NONE);
	}
	GL_BindNative (GL_TEXTURE28, GL_TEXTURE_2D, 0);
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, body_sunfbo);
	glViewport (0, 0, BODY_SUN_SIDE, BODY_SUN_SIDE);
	GL_SetState (GLS_DEFAULT_STATE);
	glClear (GL_DEPTH_BUFFER_BIT);

	memcpy (mine, r_matviewproj, sizeof (mine));		// (models are placed by this one, not the frame's)
	memcpy (r_matviewproj, r_framedata.fpabodysun, sizeof (mine));
	FPA_ShadowModels (ents, 1);
	if (cl.viewent.model && r_drawviewmodel.value && fpa_body.value < 3.f)
	{
		if (FPA_AxeLeft ())		// mirrored
			glFrontFace (GL_CCW);
		FPA_ShadowModels (ents + 1, 1);
		glFrontFace (GL_CW);
	}

	memcpy (r_matviewproj, mine, sizeof (mine));
	GL_BindFramebufferFunc (GL_FRAMEBUFFER, was);
	glViewport (view[0], view[1], view[2], view[3]);
	GL_BindNative (GL_TEXTURE28, GL_TEXTURE_2D, body_suntex);
	GL_EndGroup ();
}

void FPA_BodyStart (void)		// gl_rlight.c, with a map
{
	const aliashdr_t	*hdr;
	const boneinfo_t	*b;
	int					i, j;

	memset (&body_ent, 0, sizeof (body_ent));
	body.on = false;
	body_ent.model = Mod_ForName ("progs/v_body.mdl", false);
	body_ent.colormap = vid.colormap;
	body_ent.scale = ENTSCALE_DEFAULT;
	if (!body_ent.model || body_ent.model->type != mod_alias)
	{
		body_ent.model = NULL;
		return;
	}
	hdr = (const aliashdr_t *) Mod_Extradata (body_ent.model);
	if (hdr->poseverttype != PV_IQM || hdr->numbones != B_NUM)
	{
		Con_Warning ("progs/v_body.md5mesh isn't his body: %d bones\n", hdr->numbones);
		body_ent.model = NULL;
		return;
	}
	b = (const boneinfo_t *) ((const byte *) hdr + hdr->boneinfo);
	for (i = 0; i < B_NUM; i++)			// (each stands unturned)
		for (j = 0; j < 3; j++)
			body_joint[i][j] = -b[i].inverse.mat[j * 4 + 3];
}
