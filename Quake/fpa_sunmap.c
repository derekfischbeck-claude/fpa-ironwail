/*
Shadow maps for the sun and the moon (DESIGN.md "Shadow maps for the sun and moon, rays for the
rest"; a trial). Included by gl_rlight.c.

What stands in the light's window (the map's walls, the land, plants, trees and stones) is drawn as
the sun sees it, or the moon, into three pictures: a fine one round the eye, a coarser and wider one,
and one of the whole window. A spot asks them, not a ray, whether the sun shines on it (gl_shaders.h
FPA_SunMapSeen). They are kept, and drawn again when the sun or the eye has moved on or something
stands otherwise, one a frame. A window's glass is in pictures of its own, its color and its lead, so
any glass colors what comes through it, and other glass, or none, tells as soon as it is there
(fpa_glass). Doors and shutters are boxes, asked as before.
Fires, lamps and bounced light are rays as ever.
*/
#define SUNMAPS		3
#define SUNMAP_DEEP	24000.f		// units from the first thing in a picture to the last

static cvar_t	fpa_sunmap = {"fpa_sunmap", "3", CVAR_NONE};				// 0 rays; 1 low, 2 medium, 3 high, 4 max
// each 0: the level's own
static cvar_t	fpa_sunmap_size = {"fpa_sunmap_size", "0", CVAR_NONE};		// dots a side
static cvar_t	fpa_sunmap_near = {"fpa_sunmap_near", "0", CVAR_NONE};		// units the finest reaches
static cvar_t	fpa_sunmap_looks = {"fpa_sunmap_looks", "0", CVAR_NONE};	// at an edge
static cvar_t	fpa_sunmap_every = {"fpa_sunmap_every", "0", CVAR_NONE};	// degrees the sun goes on before it is drawn again
static cvar_t	fpa_sunmap_least = {"fpa_sunmap_least", "0", CVAR_NONE};	// units: lower plants throw no shadow (-1: all do)

static cvar_t	fpa_sunmap_edges = {"fpa_sunmap_edges", "0", CVAR_NONE};	// 1: rays find the soft edges the maps show

static const struct { int size, looks; float reach, every, least; } sunmap_levels[4] =
{
	{1024, 8, 500.f, 0.25f, 40.f},
	{2048, 12, 600.f, 0.15f, 20.f},
	{2048, 16, 450.f, 0.1f, 0.f},
	{4096, 24, 600.f, 0.05f, 0.f},
};

static GLuint	sunmap_tex[3], sunmap_fbo[2];	// what stands there; the panes; their glass
static int		sunmap_size;
static struct { qboolean there; vec3_t sun, at; float half; unsigned stood; } sunmaps[SUNMAPS];
static int		sunmap_drawn;		// so far, and what the processor took for them, for fpa_sunmap_times
static double	sunmap_took, sunmap_longest;
static struct { vec4_t corner[4], lead[2], glass; vec3_t mid; } sunmap_panes[64];
static unsigned	sunmap_reglazed;	// panes changed so far
static int		sunmap_numpanes;

static float SunMapOwn (const cvar_t *v, float level)
{
	return v->value ? q_max (v->value, 0.f) : level;
}

static void FPA_Glass_f (void);

// tests: what drawing the maps took of the processor since it was last asked
static void FPA_SunMapTimes_f (void)
{
	Con_Printf ("SUNMAPS drawn %d, processor ms each %.3f longest %.3f\n", sunmap_drawn, 1000. * sunmap_took / q_max (sunmap_drawn, 1), 1000. * sunmap_longest);
	sunmap_drawn = 0;
	sunmap_took = sunmap_longest = 0.;
}

void FPA_SunMapInit (void)
{
	Cvar_RegisterVariable (&fpa_sunmap);
	Cvar_RegisterVariable (&fpa_sunmap_size);
	Cvar_RegisterVariable (&fpa_sunmap_near);
	Cvar_RegisterVariable (&fpa_sunmap_looks);
	Cvar_RegisterVariable (&fpa_sunmap_every);
	Cvar_RegisterVariable (&fpa_sunmap_least);
	Cvar_RegisterVariable (&fpa_sunmap_edges);
	Cmd_AddCommand ("fpa_glass", FPA_Glass_f);
	Cmd_AddCommand ("fpa_sunmap_times", FPA_SunMapTimes_f);
}

static const vec4_t	sunmap_glass[] = {{0.952f, 1.f, 0.833f, 0.84f}, {1.f, 0.10f, 0.06f, 0.8f}, {0.10f, 0.25f, 1.f, 0.8f}, {1.f, 0.62f, 0.08f, 0.8f}, {1.f, 1.f, 1.f, -1.f}};

/*
=============
FPA_Glass_f

Tests: fpa_glass <red green blue lets-by> glazes the pane nearest to where you look, 0-1 each; fpa_glass
none breaks it; fpa_glass alone goes on to the next of a few
=============
*/
static void FPA_Glass_f (void)
{
	int		i, k, best = -1;
	float	most = 0.5f, *g;

	for (i = 0; i < sunmap_numpanes; i++)
	{
		vec3_t	to;
		float	far_, c;
		VectorSubtract (sunmap_panes[i].mid, r_refdef.vieworg, to);
		far_ = VectorNormalize (to);
		c = DotProduct (to, vpn) - far_ / 4000.f;
		if (c > most)
			most = c, best = i;
	}
	if (best < 0)
		return;
	g = sunmap_panes[best].glass;
	if (Cmd_Argc () == 5)
		for (i = 0; i < 4; i++)
			g[i] = CLAMP (0.f, atof (Cmd_Argv (i + 1)), 1.f);
	else
	{
		for (k = 0; k < (int) countof (sunmap_glass) && memcmp (g, sunmap_glass[k], sizeof (vec4_t)); k++)
			;
		k = Cmd_Argc () == 2 ? (int) countof (sunmap_glass) - 1 : (k + 1) % (int) countof (sunmap_glass);
		memcpy (g, sunmap_glass[k], sizeof (vec4_t));
	}
	sunmap_reglazed++;
}

// the map's windows, once
static void SunMapPanes (void)
{
	const char	*data = cl.worldmodel->entities;
	char		key[64], value[1024], cls[64], model[64];

	sunmap_numpanes = 0;
	while (data && (data = COM_Parse (data)) != NULL && com_token[0] == '{')
	{
		cls[0] = model[0] = 0;
		while ((data = COM_Parse (data)) != NULL && com_token[0] != '}')
		{
			q_strlcpy (key, com_token, sizeof (key));
			if ((data = COM_Parse (data)) == NULL)
				break;
			q_strlcpy (value, com_token, sizeof (value));
			if (!strcmp (key, "classname"))
				q_strlcpy (cls, value, sizeof (cls));
			else if (!strcmp (key, "model"))
				q_strlcpy (model, value, sizeof (model));
		}
		if (!strcmp (cls, "fpa_window") && model[0] == '*' && sunmap_numpanes < (int) countof (sunmap_panes))
		{
			int			i, k = atoi (model + 1);
			dmodel_t	*m;
			mtexinfo_t	*ti;
			vec3_t		n, along;
			float		half;
			if (k <= 0 || k >= cl.worldmodel->numsubmodels || !(m = &cl.worldmodel->submodels[k])->numfaces)
				continue;
			ti = FPA_BroadFace (m, n);
			VectorSet (along, -n[1], n[0], 0.f);		// (it stands upright)
			VectorNormalize (along);
			half = 0.5f * ((m->maxs[0] - m->mins[0]) * fabsf (along[0]) + (m->maxs[1] - m->mins[1]) * fabsf (along[1]));
			for (i = 0; i < 3; i++)
				sunmap_panes[sunmap_numpanes].mid[i] = 0.5f * (m->mins[i] + m->maxs[i]);
			for (i = 0; i < 4; i++)
			{
				float	*c = sunmap_panes[sunmap_numpanes].corner[i];
				VectorMA (sunmap_panes[sunmap_numpanes].mid, i & 1 ? half : -half, along, c);
				c[2] = i & 2 ? m->maxs[2] : m->mins[2];
				c[3] = 1.f;
			}
			for (i = 0; i < 4; i++)
			{
				sunmap_panes[sunmap_numpanes].lead[0][i] = ti->vecs[0][i] / cl.worldmodel->textures[ti->texnum]->width;
				sunmap_panes[sunmap_numpanes].lead[1][i] = ti->vecs[1][i] / cl.worldmodel->textures[ti->texnum]->height;
				sunmap_panes[sunmap_numpanes].glass[i] = sunmap_glass[0][i];
			}
			sunmap_numpanes++;
		}
	}
}

static void SunMapTextures (int size)
{
	int		i;

	for (i = 0; i < 2; i++)
	{
		int		side = i ? size / 2 : size;		// (the panes: only whether there is one)
		if (sunmap_tex[i])
			GL_DeleteNativeTexture (sunmap_tex[i]);
		glGenTextures (1, &sunmap_tex[i]);
		GL_BindNative (GL_TEXTURE0 + 32 + i, GL_TEXTURE_2D, sunmap_tex[i]);
		GL_ObjectLabelFunc (GL_TEXTURE, sunmap_tex[i], -1, i ? "fpa panes from the sun" : "fpa shadow maps");
		glTexImage2D (GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, side * SUNMAPS, side, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		if (!sunmap_fbo[i])
			GL_GenFramebuffersFunc (1, &sunmap_fbo[i]);
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, sunmap_fbo[i]);
		GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sunmap_tex[i], 0);
		if (i)
		{
			if (sunmap_tex[2])
				GL_DeleteNativeTexture (sunmap_tex[2]);
			glGenTextures (1, &sunmap_tex[2]);
			GL_BindNative (GL_TEXTURE0 + 34, GL_TEXTURE_2D, sunmap_tex[2]);
			GL_ObjectLabelFunc (GL_TEXTURE, sunmap_tex[2], -1, "fpa glass from the sun");
			glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, side * SUNMAPS, side, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			GL_FramebufferTexture2DFunc (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sunmap_tex[2], 0);
		}
		glDrawBuffer (i ? GL_COLOR_ATTACHMENT0 : GL_NONE);
		glClear (GL_DEPTH_BUFFER_BIT);
	}
	sunmap_size = size;
	memset (sunmaps, 0, sizeof (sunmaps));
}

static void SunMapSend (void)
{
	GLuint	buf;
	GLbyte	*ofs;

	GL_Upload (GL_UNIFORM_BUFFER, &r_framedata, sizeof (r_framedata), &buf, &ofs);
	GL_BindBufferRange (GL_UNIFORM_BUFFER, 0, buf, (GLintptr) ofs, sizeof (r_framedata));
}

// across it, up it, and toward the sun (0 to 1, the nearest the sun 1), its middle on a whole dot
static void SunMapMatrix (int which, const vec3_t sun, const vec3_t at, float half, float *m)
{
	vec3_t	ahead, right, up, any = {0.f, 0.f, 1.f};
	float	dot_ = 2.f * half / sunmap_size, x, y;
	int		i;

	VectorScale (sun, -1.f, ahead);
	if (fabsf (ahead[2]) > 0.95f)
		VectorSet (any, 1.f, 0.f, 0.f);
	CrossProduct (ahead, any, right);
	VectorNormalize (right);
	CrossProduct (right, ahead, up);
	x = floorf (DotProduct (right, at) / dot_) * dot_;
	y = floorf (DotProduct (up, at) / dot_) * dot_;
	for (i = 0; i < 3; i++)
	{
		m[i * 4] = right[i] / half;
		m[i * 4 + 1] = up[i] / half;
		m[i * 4 + 2] = sun[i] / SUNMAP_DEEP;
		m[i * 4 + 3] = 0.f;
	}
	m[12] = -x / half;
	m[13] = -y / half;
	m[14] = 0.5f - DotProduct (sun, at) / SUNMAP_DEEP;
	m[15] = 1.f;
	r_framedata.fpasunmapat[which] = dot_;
}

static void SunMapDraw (int which, const vec3_t sun, const vec3_t at, float half, unsigned stood, float least)
{
	float		*m = r_framedata.fpasunmap[which], mine[16], frame[16];
	mplane_t	planes[4];
	vec3_t		eye;
	int			i;
	double		began = Sys_DoubleTime ();

	SunMapMatrix (which, sun, at, half, m);
	memcpy (mine, r_matviewproj, sizeof (mine));
	memcpy (frame, r_framedata.viewproj, sizeof (frame));
	memcpy (planes, frustum, sizeof (planes));
	VectorCopy (r_refdef.vieworg, eye);
	memcpy (r_matviewproj, m, sizeof (mine));
	memcpy (r_framedata.viewproj, m, sizeof (frame));
	ExtractFrustumPlane (m, 0, 1.f, true, &frustum[0]);
	ExtractFrustumPlane (m, 0, -1.f, false, &frustum[1]);
	ExtractFrustumPlane (m, 1, -1.f, false, &frustum[2]);
	ExtractFrustumPlane (m, 1, 1.f, true, &frustum[3]);
	SunMapSend ();
	for (i = 0; i < 2; i++)
	{
		int		side = i ? sunmap_size / 2 : sunmap_size;
		GL_BindNative (GL_TEXTURE0 + 32 + i, GL_TEXTURE_2D, 0);
		GL_BindFramebufferFunc (GL_FRAMEBUFFER, sunmap_fbo[i]);
		glViewport (which * side, 0, side, side);
		glScissor (which * side, 0, side, side);
		GL_SetState (GLS_DEFAULT_STATE);
		glClear (GL_DEPTH_BUFFER_BIT);
		if (i)
		{
			static const float	none[4] = {0.f, 0.f, 0.f, 0.f};
			int		k;
			GL_ClearBufferfvFunc (GL_COLOR, 0, none);
			GL_UseProgram (glprogs.fpa_sunglass);
			GL_SetState (GLS_BLEND_OPAQUE | GLS_CULL_NONE | GLS_ATTRIBS (0));
			if (fpa_leadtexture)
				GL_BindNative (GL_TEXTURE14, GL_TEXTURE_2D, fpa_leadtexture);
			for (k = 0; k < sunmap_numpanes; k++)
			{
				GL_Uniform4fvFunc (0, 4, sunmap_panes[k].corner[0]);
				GL_Uniform4fvFunc (4, 2, sunmap_panes[k].lead[0]);
				GL_Uniform4fvFunc (6, 1, sunmap_panes[k].glass);
				glDrawArrays (GL_TRIANGLE_STRIP, 0, 4);
			}
		}
		else
		{
			VectorMA (at, 200000.f, sun, r_refdef.vieworg);		// (which faces look its way)
			FPA_SunWorld ();
			VectorCopy (eye, r_refdef.vieworg);
			FPA_DrawLand (0);
			FPA_SunStill (least);
		}
	}
	memcpy (r_matviewproj, mine, sizeof (mine));
	memcpy (r_framedata.viewproj, frame, sizeof (frame));
	memcpy (frustum, planes, sizeof (planes));

	VectorCopy (sun, sunmaps[which].sun);
	VectorCopy (at, sunmaps[which].at);
	sunmaps[which].half = half;
	sunmaps[which].stood = stood;
	sunmaps[which].there = true;
	sunmap_drawn++;
	began = Sys_DoubleTime () - began;
	sunmap_took += began;
	sunmap_longest = q_max (sunmap_longest, began);
}

/*
=============
FPA_SunMapFrame

Before anything is lit (gl_rmain.c R_RenderScene): what is out of date is drawn again, one a frame,
or all that would show the light wrong
=============
*/
void FPA_SunMapFrame (void)
{
	static qmodel_t	*map;
	static int		next, was;
	int				level = CLAMP (0, (int) fpa_sunmap.value, 4), how[4], i, k, size, numdrawn = 0;
	qboolean		moon = !(q_max (r_framedata.fpasuncolor[0], r_framedata.fpasuncolor[1]) > 0.002f);
	const float		*sun = moon ? r_framedata.fpamoon : r_framedata.fpasun;
	float			reach, every, least;
	unsigned		stood;
	GLint			fbo, view[4];

	memcpy (how, r_framedata.fpasunmaphow, sizeof (how));
	r_framedata.fpasunmaphow[0] = 0;
	if (level && gl_clipcontrol_able && FPA_SpotsOn () && r_framedata.fpasun[3] && sun[2] > 0.f
		&& (!moon || q_max (r_framedata.fpamooncolor[0], r_framedata.fpamooncolor[2]) > 0.002f))
	{
		level--;
		size = (int) CLAMP (256.f, SunMapOwn (&fpa_sunmap_size, (float) sunmap_levels[level].size), 5400.f);
		reach = SunMapOwn (&fpa_sunmap_near, sunmap_levels[level].reach);
		every = cosf (DEG2RAD (q_max (SunMapOwn (&fpa_sunmap_every, sunmap_levels[level].every), 0.03f)));
		least = SunMapOwn (&fpa_sunmap_least, sunmap_levels[level].least);
		glGetIntegerv (GL_FRAMEBUFFER_BINDING, &fbo);
		glGetIntegerv (GL_VIEWPORT, view);
		if (size != sunmap_size || map != cl.worldmodel || was != level)
		{
			if (map != cl.worldmodel)
				SunMapPanes ();
			map = cl.worldmodel;
			was = level;
			SunMapTextures (size);
		}
		stood = FPA_SunStood () + sunmap_reglazed * 7919u;
		for (i = 0; i < SUNMAPS; i++)
		{
			int			w = (next + i) % SUNMAPS;
			float		half = reach * (w ? 4.f : 1.f), far_, moved = 0.f;
			vec3_t		at;
			qboolean	must;

			VectorCopy (r_refdef.vieworg, at);
			if (w == 2)
			{	// all of the light's window
				vec3_t	lo, hi;
				FPA_LightBox (lo, hi);
				for (k = 0; k < 3; k++)
					at[k] = 0.5f * (lo[k] + hi[k]);
				half = 0.5f * sqrtf ((hi[0] - lo[0]) * (hi[0] - lo[0]) + (hi[1] - lo[1]) * (hi[1] - lo[1])) + 64.f;
			}
			far_ = DotProduct (sun, sunmaps[w].sun);
			for (k = 0; k < 3; k++)
				moved = q_max (moved, fabsf (at[k] - sunmaps[w].at[k]));
			must = !sunmaps[w].there || sunmaps[w].half != half || far_ < 0.99985f || moved > half * 0.5f;		// (a degree: the hour was set)
			if (!must && (numdrawn || (far_ >= every && moved <= half * 0.2f && sunmaps[w].stood == stood)))
				continue;
			if (!numdrawn)
			{
				GL_BeginGroup ("fpa light shadow maps");
				glEnable (GL_DEPTH_CLAMP);
				glEnable (GL_SCISSOR_TEST);
			}
			SunMapDraw (w, sun, at, half, stood, least);
			if (!numdrawn++)
				next = (w + 1) % SUNMAPS;
		}
		if (numdrawn)
		{
			glDisable (GL_DEPTH_CLAMP);
			glDisable (GL_SCISSOR_TEST);
			GL_BindFramebufferFunc (GL_FRAMEBUFFER, fbo);
			glViewport (view[0], view[1], view[2], view[3]);
			R_MarkAgain ();		// the world's faces were marked as the sun sees them
			GL_EndGroup ();
		}
		else
			GL_BindFramebufferFunc (GL_FRAMEBUFFER, fbo);
		r_framedata.fpasunmaphow[0] = SUNMAPS;
		r_framedata.fpasunmaphow[1] = moon ? 8 : 0;
		r_framedata.fpasunmaphow[2] = (int) CLAMP (4.f, SunMapOwn (&fpa_sunmap_looks, (float) sunmap_levels[level].looks), 48.f);
		if (fpa_sunmap_edges.value)
			r_framedata.fpasunmaphow[2] *= -1;
		r_framedata.fpasunmaphow[3] = sunmap_numpanes;
		r_framedata.fpasunmapat[3] = SUNMAP_DEEP;
		GL_BindNative (GL_TEXTURE0 + 32, GL_TEXTURE_2D, sunmap_tex[0]);
		GL_BindNative (GL_TEXTURE0 + 33, GL_TEXTURE_2D, sunmap_tex[1]);
		GL_BindNative (GL_TEXTURE0 + 34, GL_TEXTURE_2D, sunmap_tex[2]);
	}
	if (numdrawn || memcmp (how, r_framedata.fpasunmaphow, sizeof (how)))
		SunMapSend ();
}
