/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#ifndef GLQUAKE_H
#define GLQUAKE_H

void GL_BeginRendering (int *x, int *y, int *width, int *height);
void GL_EndRendering (void);
void GL_Set2D (void);

extern	int glx, gly, glwidth, glheight;

// r_local.h -- private refresh defs

#define ALIAS_BASE_SIZE_RATIO		(1.0 / 11.0)
					// normalizing factor so player model works out to about
					//  1 pixel per triangle
#define	MAX_LBM_HEIGHT		480

#define BACKFACE_EPSILON	0.01

extern vec3_t *r_pointfile;

void R_TimeRefresh_f (void);
void R_ReadPointFile_f (void);
texture_t *R_TextureAnimation (texture_t *base, int frame);

typedef enum {
	pt_static, pt_grav, pt_slowgrav, pt_fire, pt_explode, pt_explode2, pt_blob, pt_blob2,
	pt_spark, pt_chip, pt_drop, pt_smoke,	// fpa: a smashed torch, splashed water, a fire put out (R_FPAParticles)
	pt_grain, pt_mud, pt_dust, pt_lain		// fpa: thrown earth, dry and wet, its dust, and what of it has come to rest (R_FPAEarth)
} ptype_t;

// !!! if this is changed, it must be changed in d_ifacea.h too !!!
typedef struct particle_s
{
// driver-usable fields
	vec3_t		org;
	byte		color;
// drivers never touch the following fields
	byte		type;
	float		spawn;
	float		die;
	vec3_t		vel;
	float		ramp;
	float		size, open;		// fpa: of earth; whether the sky is over it
	vec3_t		was;			// fpa: where it was last seen not to have struck anything
} particle_t;

void R_FPAParticles (const vec3_t org, const vec3_t vel, float spread, int count, int kind);
particle_t *R_FPAEarth (const vec3_t org, const vec3_t vel, float spread, int kind, const byte *mat, float open);
void R_FPAEarthFrame (float (*move) (vec3_t from, vec3_t to, vec3_t at, vec3_t n), float (*open) (const vec3_t at));


//====================================================

extern	int		r_visframecount;	// ??? what difs?
extern	int		r_framecount;
extern	mplane_t	frustum[4];

extern	qboolean use_simd;

//
// view origin
//
extern	vec3_t	vup;
extern	vec3_t	vpn;
extern	vec3_t	vright;
extern	vec3_t	r_origin;

//
// screen size info
//
extern	refdef_t	r_refdef;
extern	mleaf_t		*r_viewleaf, *r_oldviewleaf;
extern	int		d_lightstylevalue[256];	// 8.8 fraction of base light value

extern	cvar_t	r_norefresh;
extern	cvar_t	r_drawentities;
extern	cvar_t	r_drawworld;
extern	cvar_t	r_drawviewmodel;
extern	cvar_t	r_speeds;
extern	cvar_t	r_pos;
extern	cvar_t	r_waterwarp;
extern	cvar_t	r_fullbright;
extern	cvar_t	r_lightmap;
extern	cvar_t	r_wateralpha;
extern	cvar_t	r_lavaalpha;
extern	cvar_t	r_telealpha;
extern	cvar_t	r_slimealpha;
extern	cvar_t	r_litwater;
extern	cvar_t	r_dynamic;
extern	cvar_t	r_novis;
extern	cvar_t	r_scale;

extern	cvar_t	r_oit;
extern	cvar_t	r_alphasort;

extern	cvar_t	gl_clear;
extern	cvar_t	gl_polyblend;
extern	cvar_t	gl_nocolors;
extern	cvar_t	gl_finish;

extern	cvar_t	gl_playermip;

extern int		gl_stencilbits;
extern	qboolean	gl_buffer_storage_able;
extern	qboolean	gl_multi_bind_able;
extern	qboolean	gl_bindless_able;
extern	qboolean	gl_clipcontrol_able;

extern	const char	*gl_vendor;
extern	const char	*gl_renderer;
extern	const char	*gl_version;

//==============================================================================

#define QGL_CORE_FUNCTIONS(x)\
	x(void,			DrawArraysInstanced, (GLenum mode, GLint first, GLsizei count, GLsizei primcount))\
	x(void,			DrawElementsInstanced, (GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount))\
	x(void,			VertexAttribDivisor, (GLuint index, GLuint divisor))\
	x(void,			DrawElementsIndirect, (GLenum mode, GLenum type, const void *indirect))\
	x(void,			MultiDrawElementsIndirect, (GLenum mode, GLenum type, const void *indirect, GLsizei drawcount, GLsizei stride))\
	x(void,			GenBuffers, (GLsizei n, GLuint *buffers))\
	x(void,			DeleteBuffers, (GLsizei n, const GLuint *buffers))\
	x(void,			BindBuffer, (GLenum target, GLuint buffer))\
	x(void,			BindBufferRange, (GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size))\
	x(void,			BufferData, (GLenum target, GLsizeiptr size, const GLvoid *data, GLenum usage))\
	x(void,			BufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid *data))\
	x(void,			CopyBufferSubData, (GLenum from, GLenum to, GLintptr fromofs, GLintptr toofs, GLsizeiptr size))\
	x(GLvoid*,		MapBuffer, (GLenum target, GLenum access))\
	x(GLboolean,	UnmapBuffer, (GLenum target))\
	x(void*,		MapBufferRange, (GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access))\
	x(void,			FlushMappedBufferRange, (GLenum target, GLintptr offset, GLsizeiptr length))\
	x(GLsync,		FenceSync, (GLenum condition, GLbitfield flags))\
	x(void,			DeleteSync, (GLsync sync))\
	x(GLenum,		ClientWaitSync, (GLsync sync, GLbitfield flags, GLuint64 timeout))\
	x(void,			WaitSync, (GLsync sync, GLbitfield flags, GLuint64 timeout))\
	x(GLuint,		CreateProgram, (void))\
	x(void,			DeleteProgram, (GLuint program))\
	x(void,			GetProgramiv, (GLuint program, GLenum pname, GLint *params))\
	x(void,			UseProgram, (GLuint program))\
	x(void,			LinkProgram, (GLuint program))\
	x(void,			GetProgramInfoLog, (GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog))\
	x(GLuint,		CreateShader, (GLenum type))\
	x(void,			DeleteShader, (GLuint shader))\
	x(void,			ShaderSource, (GLuint shader, GLsizei count, const GLchar* const *string, const GLint *length))\
	x(void,			CompileShader, (GLuint shader))\
	x(void,			GetShaderInfoLog, (GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog))\
	x(void,			GetShaderiv, (GLuint shader, GLenum pname, GLint *params))\
	x(void,			AttachShader, (GLuint program, GLuint shader))\
	x(void,			DetachShader, (GLuint program, GLuint shader))\
	x(void,			BindAttribLocation, (GLuint program, GLuint index, const GLchar *name))\
	x(void,			BindVertexArray, (GLuint array))\
	x(void,			GenVertexArrays, (GLsizei n, GLuint *arrays))\
	x(void,			DeleteVertexArrays, (GLsizei n, const GLuint *arrays))\
	x(void,			EnableVertexAttribArray, (GLuint index))\
	x(void,			DisableVertexAttribArray, (GLuint index))\
	x(void,			VertexAttribPointer, (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid *pointer))\
	x(void,			VertexAttribIPointer, (GLuint index, GLint size, GLenum type, GLsizei stride, const GLvoid *pointer))\
	x(GLint,		GetUniformLocation, (GLuint program, const GLchar *name))\
	x(void,			GetActiveUniform, (GLuint program, GLuint index, GLsizei bufSize, GLsizei *length, GLint *size, GLenum *type, GLchar *name))\
	x(void,			Uniform1i, (GLint location, GLint v0))\
	x(void,			Uniform3i, (GLint location, GLint v0, GLint v1, GLint v2))\
	x(void,			CopyImageSubData, (GLuint srcName, GLenum srcTarget, GLint srcLevel, GLint srcX, GLint srcY, GLint srcZ, GLuint dstName, GLenum dstTarget, GLint dstLevel, GLint dstX, GLint dstY, GLint dstZ, GLsizei srcWidth, GLsizei srcHeight, GLsizei srcDepth))\
	x(void,			MultiDrawArrays, (GLenum mode, const GLint *first, const GLsizei *count, GLsizei drawcount))\
	x(void,			Uniform4i, (GLint location, GLint v0, GLint v1, GLint v2, GLint v3))\
	x(void,			Uniform1f, (GLint location, GLfloat v0))\
	x(void,			Uniform2f, (GLint location, GLfloat v0, GLfloat v1))\
	x(void,			Uniform3f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2))\
	x(void,			Uniform4f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3))\
	x(void,			Uniform3fv, (GLint location, GLsizei count, const GLfloat *value))\
	x(void,			Uniform4fv, (GLint location, GLsizei count, const GLfloat *value))\
	x(void,			UniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose, const GLfloat *value))\
	x(void,			ActiveTexture, (GLenum texture))\
	x(void,			GenerateMipmap, (GLenum target))\
	x(void,			BindFramebuffer, (GLenum target, GLuint framebuffer))\
	x(void,			GenFramebuffers, (GLsizei n, GLuint *framebuffers))\
	x(void,			DeleteFramebuffers, (GLsizei n, const GLuint *framebuffers))\
	x(void,			FramebufferTexture2D, (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level))\
	x(void,			FramebufferTextureLayer, (GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer))\
	x(GLenum,		CheckFramebufferStatus, (GLenum target))\
	x(void,			BlitFramebuffer, (GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter))\
	x(void,			DrawBuffers, (GLsizei n, const GLenum *bufs))\
	x(void,			ClearBufferfv, (GLenum buffer, GLint drawbuffer, const GLfloat *value))\
	x(void,			BlendFunci, (GLuint buf, GLenum sfactor, GLenum dfactor))\
	x(void,			DebugMessageCallback, (GLDEBUGPROC callback, const void *userParam))\
	x(void,			ObjectLabel, (GLenum identifier, GLuint name, GLsizei length, const GLchar *label))\
	x(void,			PushDebugGroup, (GLenum source, GLuint id, GLsizei length, const char * message))\
	x(void,			PopDebugGroup, (void))\
	x(const GLubyte*,GetStringi, (GLenum name, GLuint index))\
	x(void,			TexStorage2D, (GLenum target, GLsizei levels, GLenum internalFormat, GLsizei width, GLsizei height))\
	x(void,			TexStorage3D, (GLenum target, GLsizei levels, GLenum internalFormat, GLsizei width, GLsizei height, GLsizei depth))\
	x(void,			TexStorage2DMultisample, (GLenum target, GLsizei samples, GLenum internalFormat, GLsizei width, GLsizei height, GLboolean fixedsamplelocations))\
	x(void,			MinSampleShading, (GLfloat value))\
	x(void,			TexImage3D, (GLenum target, GLint level, GLint internalFormat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format, GLenum type, const GLvoid *pixels))\
	x(void,			TexSubImage3D, (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const GLvoid *pixels))\
	x(void,			BindImageTexture, (GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer, GLenum access, GLenum format))\
	x(void,			MemoryBarrier, (GLbitfield barriers))\
	x(void,			DispatchCompute, (GLuint num_groups_x, GLuint num_groups_y, GLuint num_groups_z))\
	x(void,			DispatchComputeIndirect, (GLintptr indirect))\
	x(void,			ClearBufferSubData, (GLenum target, GLenum internalformat, GLintptr offset, GLsizeiptr size, GLenum format, GLenum type, const void *data))\
	x(void,			GenSamplers, (GLsizei n, GLuint *samplers))\
	x(void,			DeleteSamplers, (GLsizei n, const GLuint *samplers))\
	x(void,			SamplerParameteri, (GLuint sampler, GLenum pname, GLint param))\
	x(void,			SamplerParameterf, (GLuint sampler, GLenum pname, GLfloat param))\
	x(void,			BindSampler, (GLuint unit, GLuint sampler))\
	x(void,			GenQueries, (GLsizei n, GLuint *ids))\
	x(void,			DeleteQueries, (GLsizei n, const GLuint *ids))\
	x(void,			BeginQuery, (GLenum target, GLuint id))\
	x(void,			EndQuery, (GLenum target))\
	x(void,			GetQueryiv, (GLenum target, GLenum pname, GLint *params))\
	x(void,			GetQueryObjectiv, (GLuint id, GLenum pname, GLint *params))\
	x(void,			GetQueryObjectuiv, (GLuint id, GLenum pname, GLuint *params))\
	x(void,			QueryCounter, (GLuint id, GLenum target))\
	x(void,			GetQueryObjecti64v, (GLuint id, GLenum pname, GLint64 *params))\
	x(void,			GetQueryObjectui64v, (GLuint id, GLenum pname, GLuint64 *params))\

#define QGL_ARB_buffer_storage_FUNCTIONS(x)\
	x(void,			BufferStorage, (GLenum target, GLsizeiptr size, const void *data, GLbitfield flags))\

#define QGL_ARB_multi_bind_FUNCTIONS(x)\
	x(void,			BindBuffersRange, (GLenum target, GLuint first, GLsizei count, const GLuint *buffers, const GLintptr *offsets, const GLsizeiptr *sizes))\
	x(void,			BindTextures, (GLuint first, GLsizei count, const GLuint *textures))\
	x(void,			BindSamplers, (GLuint first, GLsizei count, const GLuint *samplers))\
	x(void,			BindImageTextures, (GLuint first, GLsizei count, const GLuint *textures))\

#define QGL_ARB_bindless_texture_FUNCTIONS(x)\
	x(GLuint64,		GetTextureHandleARB, (GLuint texture))\
	x(GLuint64,		GetTextureSamplerHandleARB, (GLuint texture, GLuint sampler))\
	x(void,			MakeTextureHandleResidentARB, (GLuint64 handle))\
	x(void,			MakeTextureHandleNonResidentARB, (GLuint64 handle))\

#define QGL_ARB_clip_control_FUNCTIONS(x)\
	x(void,			ClipControl, (GLenum origin, GLenum depth))\

#define GL_ZERO_TO_ONE		0x935F

#define QGL_ALL_FUNCTIONS(x)\
	QGL_CORE_FUNCTIONS(x)\
	QGL_ARB_buffer_storage_FUNCTIONS(x)\
	QGL_ARB_multi_bind_FUNCTIONS(x)\
	QGL_ARB_bindless_texture_FUNCTIONS(x)\
	QGL_ARB_clip_control_FUNCTIONS(x)\

#define QGL_DECLARE_FUNC(ret, name, args) extern ret (APIENTRYP GL_##name##Func) args;
QGL_ALL_FUNCTIONS(QGL_DECLARE_FUNC)
#undef QGL_DECLARE_FUNC

void GL_BeginGroup (const char *name);
void GL_EndGroup (void);
void FPA_DrawTimes (void);

//==============================================================================

// Note: in order to simplify state management we impose a few restrictions:
// - if a shader uses N vertex attributes their indices must be [0..N-1]
// - instanced vertex attributes, if any, must come first

// Total number of vertex attributes used (instanced + non-instanced)
#define GLS_ATTRIBS(n)				((n) << GLS_ATTRIBS_SHIFT)

// Number of instanced vertex attributes used
#define GLS_INSTANCED_ATTRIBS(n)	((n) << GLS_INSTANCED_ATTRIBS_SHIFT)

typedef enum {
	GLS_NO_ZTEST				= 1 << 0,
	GLS_NO_ZWRITE				= 1 << 1,

	GLS_BLEND_OPAQUE			= 0 << 2,
	GLS_BLEND_ALPHA				= 1 << 2,
	GLS_BLEND_ALPHA_OIT			= 2 << 2,
	GLS_BLEND_MULTIPLY			= 3 << 2,
	GLS_MASK_BLEND				= 3 << 2,

	GLS_CULL_BACK				= 0 << 4,
	GLS_CULL_NONE				= 1 << 4,
	GLS_CULL_FRONT				= 2 << 4,
	GLS_MASK_CULL				= 3 << 4,

	GLS_ATTRIBS_BITS			= 3,
	GLS_ATTRIBS_SHIFT			= 6,
	GLS_ATTRIBS_MAXCOUNT		= (1 << GLS_ATTRIBS_BITS) - 1,
	GLS_MASK_ATTRIBS			= GLS_ATTRIBS_MAXCOUNT << GLS_ATTRIBS_SHIFT,

	GLS_INSTANCED_ATTRIBS_SHIFT	= GLS_ATTRIBS_SHIFT + GLS_ATTRIBS_BITS,
	GLS_MASK_INSTANCED_ATTRIBS	= GLS_ATTRIBS_MAXCOUNT << GLS_INSTANCED_ATTRIBS_SHIFT,

	GLS_DEFAULT_STATE			= GLS_BLEND_OPAQUE | GLS_CULL_BACK | GLS_ATTRIBS (1),
} glstatebits_t;

extern unsigned glstate;
void GL_SetState (unsigned mask);
void GL_ResetState (void);

extern GLint ssbo_align; // SSBO alignment - 1
extern GLint ubo_align; // UBO alignment - 1

static inline size_t GL_AlignSSBO (size_t ofs) { return (ofs + ssbo_align) & ~ssbo_align; }
static inline size_t GL_AlignUBO (size_t ofs) { return (ofs + ubo_align) & ~ubo_align; }

//johnfitz -- anisotropic filtering
#define	GL_TEXTURE_MAX_ANISOTROPY_EXT		0x84FE
#define	GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT	0x84FF
extern	float		gl_max_anisotropy;
extern	qboolean	gl_anisotropy_able;

//johnfitz -- polygon offset
#define OFFSET_BMODEL 1
#define OFFSET_NONE 0
#define OFFSET_DECAL -1
#define OFFSET_FOG -2
#define OFFSET_SHOWTRIS -3
void GL_PolygonOffset (int);

typedef enum
{
	ZRANGE_FULL,
	ZRANGE_VIEWMODEL,
	ZRANGE_NEAR,
} zrange_t;
void GL_DepthRange (zrange_t range);

typedef enum
{
	ALPHAMODE_BASIC,
	ALPHAMODE_SORTED,
	ALPHAMODE_OIT,

	ALPHAMODE_COUNT
} alphamode_t;

alphamode_t R_GetAlphaMode (void);
alphamode_t R_GetEffectiveAlphaMode (void);
void R_SetAlphaMode (alphamode_t mode);

//johnfitz -- rendering statistics
extern int rs_brushpolys, rs_aliaspolys, rs_skypolys;
extern int rs_dynamiclightmaps, rs_brushpasses, rs_aliaspasses, rs_skypasses;

//johnfitz -- track developer statistics that vary every frame
extern cvar_t devstats;
typedef struct {
	int		packetsize;
	int		edicts;
	int		visedicts;
	int		efrags;
	int		tempents;
	int		beams;
	int		dlights;
	int		gpu_upload;
} devstats_t;
extern devstats_t dev_stats, dev_peakstats;

//ohnfitz -- reduce overflow warning spam
typedef struct {
	double	packetsize;
	double	efrags;
	double	beams;
	double	varstring;
} overflowtimes_t;
extern overflowtimes_t dev_overflows; //this stores the last time overflow messages were displayed, not the last time overflows occured
#define CONSOLE_RESPAM_TIME 3 // seconds between repeated warning messages

//johnfitz -- moved here from r_brush.c
extern int gl_lightmap_format, lightmap_bytes;

#define LMBLOCK_WIDTH	256	//FIXME: make dynamic. if we have a decent card there's no real reason not to use 4k or 16k (assuming there's no lightstyles/dynamics that need uploading...)
#define LMBLOCK_HEIGHT	256 //Alternatively, use texture arrays, which would avoid the need to switch textures as often.

typedef struct lightmap_s
{
	int			xofs;
	int			yofs;
} lightmap_t;
extern lightmap_t *lightmaps;
extern int lightmap_count;	//allocated lightmaps

extern qboolean r_fullbright_cheatsafe, r_lightmap_cheatsafe, r_drawworld_cheatsafe; //johnfitz

extern float	map_wateralpha, map_lavaalpha, map_telealpha, map_slimealpha; //ericw
extern float	map_fallbackalpha; //spike -- because we might want r_wateralpha to apply to teleporters while water itself wasn't watervised

#define NUMVERTEXNORMALS	162
extern const float	r_avertexnormals[NUMVERTEXNORMALS][3];

//johnfitz -- fog functions called from outside gl_fog.c
void Fog_ParseServerMessage (void);
float *Fog_GetColor (void);
float Fog_GetDensity (void);
void Fog_DisableGFog (void);
void Fog_SetupFrame (void);
void Fog_NewMap (void);
void Fog_Init (void);

extern float r_matview[16];
extern float r_matproj[16];
extern float r_matviewproj[16];

void R_NewGame (void);

#define LIGHT_TILES_X			32
#define LIGHT_TILES_Y			16
#define LIGHT_TILES_Z			32

typedef struct gpulight_s {
	float	pos[3];
	float	radius;
	float	color[3];
	float	minlight;
} gpulight_t;

typedef struct gpulightbuffer_s {
	float		lightstyles[MAX_LIGHTSTYLES];
	gpulight_t	lights[MAX_DLIGHTS];
} gpulightbuffer_t;

#define FPA_KEEP_REACH	6		// fpa: squares: a carried light that reaches further is traced (gl_rlight.c kept light)

typedef struct gpuframedata_s {
	float	viewproj[16];
	float	fogdata[4];
	float	skyfogdata[4];
	vec3_t	winddir;
	float	windphase;
	float	screendither;
	float	texturedither;
	float	_padding1[2];
	vec3_t	eyepos;
	float	time;
	float	zlogscale;
	float	zlogbias;
	int		numlights;
	int		_padding2;
	float	fpagrid[4];		// fpa: blocking grid origin (xyz) and cell size (w)
	int		fpagridsize[4];	// fpa: cells along x, y, z; w = 1 when lights are traced
	float	fpaprobe[4];		// fpa: first probe's position (xyz), spacing (w)
	int		fpaprobesize[4];	// fpa: probes along x, y, z; w = 1 when bounce is on
	float	fpabounce[4];		// fpa: bounce strength, ambient occlusion strength
	float	fpasun[4];			// fpa: toward the sun (xyz); w = 1 while the sky is ours
	float	fpasuncolor[4];		// fpa: the sun's direct light (rgb); w = lightning flash, 0-1
	float	fpamoon[4];			// fpa: toward the moon (xyz); w = phase (0 new, 0.5 full)
	float	fpamooncolor[4];	// fpa: the moon's direct light (rgb)
	float	fpaskylight[4];		// fpa: light from the open sky, for the probes (rgb); w = cloud cover
	float	fpaskyzenith[4];	// fpa: the sky overhead (rgb)
	float	fpaskyhorizon[4];	// fpa: the sky at the horizon (rgb); w = rain, 0-1
	float	fpaweather[4];		// fpa: snow 0-1, wind x, wind y (units a second), storm 0-1
	float	fpaclouds[4];		// fpa: toward where the upper wind blows (x, y, a unit vector), -, lying snow (cm)
	float	fpacloudpos[4];		// fpa: how far the low clouds have drifted (x, y, units), and the high ones (z, w)
	float	fpacloudsa[4];		// fpa: how much sky each kind of cloud covers (0-1): cumulus, stratocumulus, stratus, nimbostratus
	float	fpacloudsb[4];		// fpa: cumulonimbus, altocumulus, altostratus, cirrus
	float	fpacloudsc[4];		// fpa: cirrostratus, cirrocumulus, -, -
	float	fpaclearzenith[4];	// fpa: the open sky's own colors, with no cloud in it: overhead (rgb); how far east the low clouds' map stands from its cells, m
	float	fpaclearhorizon[4];	// fpa: and at the horizon (rgb); and north
	float	fpaskyview[4];		// fpa: the view's corner in its framebuffer (x, y), in town the height the sky starts at (0: no short cuts), the sky picture's pixel in screen pixels (w)
	float	fpanight[4];		// fpa: toward the stars' zero hour (the equinox point, xyz); how bright the sky overhead is without the moon, nanolamberts (w)
	float	fpanightb[4];		// fpa: the moon's light in the air (Krisciunas and Schaefer), the faintest star seen overhead (magnitude), a star's pixel in screen pixels, the moon's light 0-1
	float	fpaground[4];		// fpa: x: no lying snow above this is trodden; y: how far the grass has grown past fpaother, 0-1
	int		fpakeep[4];			// fpa: kept light (gl_rlight.c FPA_KeepFrame): a chunk's texels a side (0 off), tiles across the atlas, the carried light's first tile, its reach in squares (-1 not kept)
	int		fpakeepat[4];		// fpa: the carried light's square (x, y), the level's size in squares (z, w)
	unsigned	fpakeepmask[4];	// fpa: which of Lights are kept: wall torches (x, y), the carried and the small moving lights (z, w)
	float	fpakeepcarried[4];	// fpa: the carried light's color now; w = 1 while bounce is kept
	int		fpakeepbox[4];		// fpa: the squares (x, y first and last) round up to four small moving lights, kept as the carried one is
	float	fpakeepsmall[4][4];	// fpa: their colors now
	float	fpapattern[15][4];		// fpa: the clouds' patterns (gl_rlight.c FPA_CloudPatterns)
	float	fpasunstrips[65][4];	// fpa: gl_rlight.c FPA_BuildSunStrips
	int		fpaboxcount[4];			// fpa: how many doors and shutters stand in the light (gl_rlight.c FPA_SetBoxes), at most FPA_MAX_BOXES
	float	fpabox[48][4];			// fpa: each its middle, cosine; half its size, sine; its color
	float	fparain[4][4];			// fpa: the storms' rain near by, two of them (gl_rlight.c FPA_SetRain): its middle on the ground from the eye (x, y, meters), how far it reaches (m), how thick it is (0 none); its seed
	float	fpaland[4];				// fpa: the land's first corner (x, y), units a square (0: the map has none)
	float	fpadug[8][4];			// fpa: where land was dug or laid of late: its middle; the light's tick then, and 65536 for every 8 units it reaches (gl_rlight.c FPA_LandRelight)
	float	fpaother[4];			// fpa: the light's grid before this one, or the one being made: its corners (gl_rlight.c FPA_GrassGrows)
	float	fpabodyat[4];			// fpa: the player's body, for its shadow (fpa_body.c FPA_BodyShade): its middle, how far it reaches (0: none)
	int		fpabodyhow[4];			// fpa: how many rounded shapes it is; 1 when the sun's picture of it is there
	float	fpabodysun[16];			// fpa: from the world to that picture
	float	fpabodyshape[48][4];	// fpa: each shape its two ends, how thick at each
	float	fpasunmap[3][16];		// fpa: from the world to each shadow map (fpa_sunmap.c)
	float	fpasunmapat[4];			// fpa: a dot of each, units; how deep they are
	int		fpasunmaphow[4];		// fpa: how many there are (0: rays); 0 the sun's, 8 the moon's; looks at an edge; how many panes
} gpuframedata_t;

extern cvar_t fpa_light_trace;		// fpa: gl_rlight.c
extern cvar_t fpa_light_spots, fpa_light_rest;
extern cvar_t fpa_bounce;
extern cvar_t fpa_ao;
extern cvar_t fpa_haze, fpa_glow;
qboolean FPA_ThinWalls (void);
qboolean FPA_HazeOn (void);
float FPA_LightShare (int job);	// gl_rlight.c: how much of a round of it is to be looked at again this frame
float FPA_SnowRise (void);	// view.c: units a crust of snow holds you up
void FPA_DrawHaze (void);
extern cvar_t fpa_light_keep;
extern cvar_t fpa_light_chunk;
void FPA_LightKept (void);
void FPA_BuildLightGrid (void);
void FPA_ApartStop (void);
void FPA_SetFrameLightGrid (void);
void FPA_SkyInit (void);			// fpa: gl_fpasky.c
void FPA_SetupSky (void);
void FPA_SunMapInit (void);			// fpa: fpa_sunmap.c
void FPA_SunMapFrame (void);
void FPA_SunWorld (void);			// fpa: r_world.c
void FPA_SunPanes (entity_t *panes, int count);
void R_MarkAgain (void);
void FPA_SunStill (float least);	// fpa: r_alias.c
unsigned FPA_SunStood (void);
void ExtractFrustumPlane (float mvp[16], int axis, float ndcval, qboolean flip, mplane_t *out);
void FPA_CloudsNew (float seed);
void FPA_StormsLine (const char *s);
void FPA_SkyMapLine (const char *s);
void FPA_CloudsAt (const char *s);
void FPA_CloudsText (char *out, int size);
void FPA_DrawWeather (void);
qboolean FPA_UnderRoof (const vec3_t p);
void FPA_DrawSnow (int pass);		// 0 its depth, 1 its spots of light found, 2 drawn
void FPA_DrawGrass (void);
void FPA_DrawStraw (void);
enum {FPA_SEEN_GRASS, FPA_SEEN_PROPS, FPA_SEEN_WATER, FPA_SEEN_WOODS, FPA_SEEN_SETS};
qboolean FPA_Seen (int set, int i, const vec3_t lo, const vec3_t hi);	// whether to draw number i of a set, that stands in that box
void FPA_AskSeen (void);		// after what hides things is drawn
void FPA_GroundLine (const char *line);	// the server's "ground" and "quarter" lines
void FPA_DrawSkyPicture (void);
qboolean FPA_SpotsOn (void);
void FPA_FindSpots (void);
void FPA_BindSpots (void);
void FPA_DrawStill (int pass);	// r_alias.c: what stands still (FPA_IsProp): 0 its depth, 1 its spots of light found
qboolean FPA_IsProp (const struct entity_s *e);	// fpa_link.c
int FPA_PropNumber (const entity_t *e);	// which of them it is
void FPA_LightSpots (void);

extern gpulightbuffer_t r_lightbuffer;
extern gpuframedata_t r_framedata;

void R_AnimateLight (void);
void R_MarkSurfaces (void);
qboolean R_CullBox (vec3_t emins, vec3_t emaxs);
qboolean R_CullModelForEntity (entity_t *e);
void R_GetEntityBounds (const entity_t *e, vec3_t mins, vec3_t maxs);
void R_EntityMatrix (float matrix[16], vec3_t origin, vec3_t angles, unsigned char scale);

void R_InitParticles (void);
void R_DrawParticles (qboolean alpha);
void R_DrawParticles_ShowTris (void);
void CL_RunParticles (void);
void R_ClearParticles (void);

void R_TranslatePlayerSkin (int playernum);
void R_TranslateNewPlayerSkin (int playernum); //johnfitz -- this handles cases when the actual texture changes

void R_UploadFrameData (void);

void R_DrawBrushModels (entity_t **ents, int count);
void R_DrawBrushModels_Water (entity_t **ents, int count, qboolean translucent);
void R_DrawBrushModels_SkyLayers (entity_t **ents, int count);
void R_DrawBrushModels_SkyCubemap (entity_t **ents, int count);
void R_DrawBrushModels_SkyStencil (entity_t **ents, int count);
void R_DrawAliasModels (entity_t **ents, int count);
void R_DrawSpriteModels (entity_t **ents, int count);
void R_DrawBrushModels_ShowTris (entity_t **ents, int count);
void R_DrawAliasModels_ShowTris (entity_t **ents, int count);
void R_DrawSpriteModels_ShowTris (entity_t **ents, int count);
void R_DrawAliasModels_ShowSkel (entity_t **ents, int count);

entity_t **R_GetVisEntities (modtype_t type, qboolean translucent, int *outcount);

// Debug drawing
void R_SetDebugGeometryZTest (qboolean ztest);
void R_EmitLine (const vec3_t a, const vec3_t b, uint32_t color);
void R_EmitWirePoint (const vec3_t origin, uint32_t color);
void R_EmitWireBox (const vec3_t mins, const vec3_t maxs, uint32_t color);
void R_EmitArrow (const vec3_t from, const vec3_t to, uint32_t color);
void R_FlushDebugGeometry (void);

void R_ClearBoundingBoxes (void);

#define MAX_BMODEL_DRAWS		4096
#define MAX_BMODEL_INSTANCES	1024

typedef struct bmodel_draw_indirect_s {
	GLuint		count;
	GLuint		instanceCount;
	GLuint		firstIndex;
	GLuint		baseVertex;
	GLuint		baseInstance;
} bmodel_draw_indirect_t;

typedef struct bmodel_gpu_marksurf_s {
	GLuint		packedleafsky; // bit 0=sky; bits 1..31=leafindex
	GLuint		surfindex;
} bmodel_gpu_marksurf_t;

typedef struct bmodel_gpu_surf_s {
	vec4_t		plane;
	GLuint		framecount;
	GLuint		texnum;
	GLuint		numedges;
	GLuint		firstvert;
	vec3_t		mins;
	GLuint		padding0;
	vec3_t		maxs;
	GLuint		padding1;
} bmodel_gpu_surf_t;

void GL_BuildLightmaps (void);
void GL_SetSurfaceLight (msurface_t *surf, byte light);

void GL_DeleteBModelBuffers (void);
void GL_BuildBModelVertexBuffer (void);
void GL_BuildBModelMarkBuffers (void);
void GLMesh_LoadVertexBuffer (qmodel_t *m, aliashdr_t *hdr);
void GLMesh_LoadVertexBuffers (void);
void GLMesh_DeleteVertexBuffers (void);

int R_LightPoint (vec3_t p, float ofs, lightcache_t *cache);

#define WORLDSHADER_SOLID		0
#define WORLDSHADER_ALPHATEST	1
#define WORLDSHADER_WATER		2

#define ALIASSHADER_STANDARD	0
#define ALIASSHADER_DITHER		1
#define ALIASSHADER_NOPERSP		2

typedef struct glprogs_s {
	/* 2d */
	GLuint		gui;
	GLuint		viewblend;
	GLuint		warpscale[2];		// [warp]
	GLuint		postprocess[3];		// [palettize:off/dithered/direct]
	GLuint		oit_resolve[2];		// [msaa]

	/* 3d */
	GLuint		world[2][3][3];		// [OIT][standard/dithered/banded][solid/alpha test/water]
	GLuint		water[2][2];		// [OIT][dither]
	GLuint		skystencil;
	GLuint		skylayers[2];		// [dither]
	GLuint		skycubemap[2][2];	// [anim][dither]
	GLuint		skyboxside[2];		// [dither]
	GLuint		alias[2][3][2][3];	// [OIT][mode:standard/dithered/noperspective][alpha test][poseverttype]
	GLuint		fpa_prop[5][2][3];	// fpa: what stands still: [as alias's mode, its light by the spot; 3 finding the spots; 4 its depth alone][alpha test][poseverttype]
	GLuint		sprites[2];			// [dither]
	GLuint		particles[2][2];	// [OIT][dither]
	GLuint		debug3d;

	/* compute */
	GLuint		clear_indirect;
	GLuint		gather_indirect;
	GLuint		cull_mark;
	GLuint		cluster_lights;
	GLuint		fpa_depth;
	GLuint		fpa_thinworld[2][3][3];	// world, for maps with thin walls
	GLuint		fpa_spotworld[3];		// the same, its light worked out by the spot
	GLuint		fpa_spotfind;
	GLuint		fpa_water, fpa_mirror;	// water on the land, what stands in it (fpa_water.c)
	GLuint		fpa_landdepth, fpa_landfind, fpa_land[2];	// the land (fpa_land.c), its light by the pixel or by the spot
	GLuint		fpa_spots;
	GLuint		fpa_air;
	GLuint		fpa_haze, fpa_hazeblur[2], fpa_hazedraw;
	GLuint		fpa_seen;
	GLuint		fpa_probes;
	GLuint		fpa_keep;
	GLuint		fpa_keepbounce;
	GLuint		fpa_weather;
	GLuint		fpa_hail;
	GLuint		fpa_snowshape;	// how the lying snow stands, kept
	GLuint		fpa_snow[4];	// lit by the pixel, by the spot; finding its spots, its depth alone
	GLuint		fpa_grass, fpa_meadow, fpa_grasslight, fpa_grassstrips, fpa_flowers, fpa_straw, fpa_strawlight, fpa_waterlight, fpa_box, fpa_far, fpa_farshade, fpa_treepic, fpa_trees, fpa_treemodel, fpa_treelight;
	GLuint		fpa_stormbake[4];
	GLuint		fpa_sky;
	GLuint		fpa_skysun;
	GLuint		palette_init[3];	// [metric:naive/riemersma/oklab]
	GLuint		palette_postprocess;
} glprogs_t;

extern glprogs_t glprogs;

void GL_UseProgram (GLuint program);
void GL_ClearCachedProgram (void);
void GL_CreateShaders (void);
void GL_DeleteShaders (void);

typedef struct glframebufs_s {
	GLint			max_color_tex_samples;
	GLint			max_depth_tex_samples;
	GLint			max_samples; // lowest of max_color_tex_samples/max_depth_tex_samples

	struct {
		GLint		samples;
		GLuint		color_tex;
		GLuint		depth_stencil_tex;
		GLuint		fbo;
	}				scene;

	struct {
		GLuint		color_tex;
		GLuint		fbo;
	}				resolved_scene;

	struct {
		GLuint		color_tex;
		GLuint		depth_stencil_tex;
		GLuint		fbo;
	}				composite;

	struct {
		union {
			GLuint			mrt[2];
			struct {
				GLuint		accum_tex;
				GLuint		revealage_tex;
			};
		};
		GLuint		fbo_scene;
		GLuint		fbo_composite;
	}				oit;
} glframebufs_t;

extern glframebufs_t framebufs;

void GL_CreateFrameBuffers (void);
void GL_DeleteFrameBuffers (void);

void GLLight_CreateResources (void);
void GLLight_DeleteResources (void);

void GLPalette_CreateResources (void);
void GLPalette_DeleteResources (void);
void GLPalette_UpdateLookupTable (void);
int GLPalette_Postprocess (void);

void GL_MakeAliasModelDisplayLists (qmodel_t *m, aliashdr_t *hdr);

typedef struct skybox_s
{
	char			name[256];
	float			wind_dist;
	float			wind_yaw;
	float			wind_pitch;
	float			wind_period;
	gltexture_t		*textures[6];
	gltexture_t		*cubemap;
	byte			*cubemap_pixels;
	void			**cubemap_offsets;
} skybox_t;

extern skybox_t		*skybox;

void Sky_Init (void);
void Sky_ClearAll (void);
void Sky_DrawSky (void);
void Sky_NewMap (void);
void Sky_LoadTexture (qmodel_t *m, texture_t *mt);
void Sky_LoadTextureQ64 (qmodel_t *m, texture_t *mt);
void Sky_LoadSkyBox (const char *name);
void Sky_SetupFrame (void);
qboolean Sky_IsAnimated (void);

void GL_BindBuffer (GLenum target, GLuint buffer);
void GL_BindBufferRange (GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size);
void GL_BindBuffersRange (GLenum target, GLuint first, GLsizei count, const GLuint *buffers, const GLintptr *offsets, const GLsizeiptr *sizes);
GLuint GL_CreateBuffer (GLenum target, GLenum usage, const char *name, size_t size, const void *data);
void GL_DeleteBuffer (GLuint buffer);
void GL_ClearBufferBindings (void);

void GL_CreateFrameResources (void);
void GL_DeleteFrameResources (void);
void GL_Upload (GLenum target, const void *data, size_t numbytes, GLuint *outbuf, GLbyte **outofs);
void GL_ReserveDeviceMemory (GLenum target, size_t numbytes, GLuint *outbuf, size_t *outofs);
void GL_AcquireFrameResources (void);
void GL_ReleaseFrameResources (void);
#define GL_FRAMES_IN_FLIGHT 3
extern unsigned gl_frameserial;	// fpa
void GL_AddGarbageBuffer (GLuint handle);

qboolean GL_NeedsSceneEffects (void);
qboolean GL_NeedsPostprocess (void);
void GL_PostProcess (void);

float GL_WaterAlphaForTextureType (textype_t type);

#endif	/* GLQUAKE_H */
