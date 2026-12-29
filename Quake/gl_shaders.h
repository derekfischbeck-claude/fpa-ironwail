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

////////////////////////////////////////////////////////////////
//
// Compile-time options
//
////////////////////////////////////////////////////////////////

#define LINEAR_SPACE_OIT			0
#define SHOW_ACTIVE_LIGHT_CLUSTERS	0
#define SHOW_WORLD_NORMALS			0

////////////////////////////////////////////////////////////////
//
// GUI
//
////////////////////////////////////////////////////////////////

static const char gui_vertex_shader[] =
"layout(location=0) in vec2 in_pos;\n"
"layout(location=1) in vec2 in_uv;\n"
"layout(location=2) in vec4 in_color;\n"
"\n"
"layout(location=0) centroid out vec2 out_uv;\n"
"layout(location=1) centroid out vec4 out_color;\n"
"\n"
"void main()\n"
"{\n"
"	gl_Position = vec4(in_pos, 0.0, 1.0);\n"
"	out_uv = in_uv;\n"
"	out_color = in_color;\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char gui_fragment_shader[] =
"layout(binding=0) uniform sampler2D Tex;\n"
"\n"
"layout(location=0) centroid in vec2 in_uv;\n"
"layout(location=1) centroid in vec4 in_color;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	out_fragcolor = texture(Tex, in_uv) * in_color;\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// View blend
//
////////////////////////////////////////////////////////////////

static const char viewblend_vertex_shader[] =
"void main()\n"
"{\n"
"	ivec2 v = ivec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
"	gl_Position = vec4(vec2(v) * 4.0 - 1.0, 0.0, 1.0);\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char viewblend_fragment_shader[] =
"layout(location=0) uniform vec4 Color;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	out_fragcolor = Color;\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// View warp/scale
//
////////////////////////////////////////////////////////////////

static const char warpscale_vertex_shader[] =
"layout(location=0) out vec2 out_uv;\n"
"\n"
"void main()\n"
"{\n"
"	ivec2 v = ivec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
"	out_uv = vec2(v) * 2.0;\n"
"	gl_Position = vec4(out_uv * 2.0 - 1.0, 0.0, 1.0);\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char warpscale_fragment_shader[] =
"layout(binding=0) uniform sampler2D Tex;\n"
"\n"
"layout(location=0) uniform vec4 UVScaleWarpTime; // xy=Scale z=Warp w=Time\n"
"layout(location=1) uniform vec4 BlendColor;\n"
"\n"
"layout(location=0) in vec2 in_uv;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	vec2 uv = in_uv;\n"
"	vec2 uv_scale = UVScaleWarpTime.xy;\n"
"\n"
"#if WARP\n"
"	float time = UVScaleWarpTime.w;\n"
"	float aspect = dFdy(uv.y) / dFdx(uv.x);\n"
"	vec2 warp_amp = UVScaleWarpTime.zz;\n"
"	warp_amp.y *= aspect;\n"
"	uv = warp_amp + uv * (1.0 - 2.0 * warp_amp); // remap to safe area\n"
"	uv += warp_amp * sin(vec2(uv.y / aspect, uv.x) * (3.14159265 * 8.0) + time);\n"
"#endif // WARP\n"
"\n"
"	out_fragcolor = texture(Tex, uv * uv_scale);\n"
"	out_fragcolor.rgb = mix(out_fragcolor.rgb, BlendColor.rgb, BlendColor.a);\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Postprocess (dithering, palettization, gamma/contrast)
//
////////////////////////////////////////////////////////////////

#define PALETTE_BUFFER \
"layout(std430, binding=0) restrict readonly buffer PaletteBuffer\n"\
"{\n"\
"	uint Palette[256];\n"\
"};\n"\
"\n"\
"uvec3 UnpackRGB8(uint c)\n"\
"{\n"\
"	return uvec3(c, c >> 8, c >> 16) & 255u;\n"\
"}\n"\
"\n"\

////////////////////////////////////////////////////////////////

#define NOISE_FUNCTIONS \
"// ALU-only 16x16 Bayer matrix\n"\
"float bayer01(ivec2 coord)\n"\
"{\n"\
"	coord &= 15;\n"\
"	coord.y ^= coord.x;\n"\
"	uint v = uint(coord.y | (coord.x << 8));	// 0  0  0  0 | x3 x2 x1 x0 |  0  0  0  0 | y3 y2 y1 y0\n"\
"	v = (v ^ (v << 2)) & 0x3333;				// 0  0 x3 x2 |  0  0 x1 x0 |  0  0 y3 y2 |  0  0 y1 y0\n"\
"	v = (v ^ (v << 1)) & 0x5555;				// 0 x3  0 x2 |  0 x1  0 x0 |  0 y3  0 y2 |  0 y1  0 y0\n"\
"	v |= v >> 7;								// 0 x3  0 x2 |  0 x1  0 x0 | x3 y3 x2 y2 | x1 y1 x0 y0\n"\
"	v = bitfieldReverse(v) >> 24;				// 0  0  0  0 |  0  0  0  0 | y0 x0 y1 x1 | y2 x2 y3 x3\n"\
"	return float(v) * (1.0/256.0);\n"\
"}\n"\
"\n"\
"float bayer(ivec2 coord)\n"\
"{\n"\
"	return bayer01(coord) - 0.5;\n"\
"}\n"\
"\n"\
"// Hash without Sine\n"\
"// https://www.shadertoy.com/view/4djSRW \n"\
/* Copyright (c)2014 David Hoskins.\
\
Permission is hereby granted, free of charge, to any person obtaining a copy\
of this software and associated documentation files (the "Software"), to deal\
in the Software without restriction, including without limitation the rights\
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\
copies of the Software, and to permit persons to whom the Software is\
furnished to do so, subject to the following conditions:\
\
The above copyright notice and this permission notice shall be included in all\
copies or substantial portions of the Software.\
\
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\
SOFTWARE.*/\
"float whitenoise01(vec2 p)\n"\
"{\n"\
"	vec3 p3 = fract(vec3(p.xyx) * .1031);\n"\
"	p3 += dot(p3, p3.yzx + 33.33);\n"\
"	return fract((p3.x + p3.y) * p3.z);\n"\
"}\n"\
"\n"\
"float whitenoise(vec2 p)\n"\
"{\n"\
"	return whitenoise01(p) - 0.5;\n"\
"}\n"\
"\n"\
"// Convert uniform distribution to triangle-shaped distribution\n"\
"// Input in [0..1], output in [-1..1]\n"\
"// Based on https://www.shadertoy.com/view/4t2SDh \n"\
"float tri(float x)\n"\
"{\n"\
"	float orig = x * 2.0 - 1.0;\n"\
"	uint signbit = floatBitsToUint(orig) & 0x80000000u;\n"\
"	x = sqrt(abs(orig)) - 1.;\n"\
"	x = uintBitsToFloat(floatBitsToUint(x) ^ signbit);\n"\
"	return x;\n"\
"}\n"\
"\n"\
"#define DITHER_NOISE(uv) tri(bayer01(ivec2(uv)))\n"\
"#define SCREEN_SPACE_NOISE() DITHER_NOISE(floor(gl_FragCoord.xy)+0.5)\n"\
"#define SUPPRESS_BANDING() bayer(ivec2(gl_FragCoord.xy))\n"\

////////////////////////////////////////////////////////////////

static const char postprocess_vertex_shader[] =
"void main()\n"
"{\n"
"	ivec2 v = ivec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
"	gl_Position = vec4(vec2(v) * 4.0 - 1.0, 0.0, 1.0);\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char postprocess_fragment_shader[] =
"layout(binding=0) uniform sampler2D GammaTexture;\n"
"layout(binding=1) uniform usampler3D PaletteLUT;\n"
"\n"
PALETTE_BUFFER
NOISE_FUNCTIONS
"\n"
"layout(location=0) uniform vec4 Params;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	float gamma = Params.x;\n"
"	float contrast = Params.y;\n"
"	float scale = Params.z;\n"
"	float dither = Params.w;\n"
"	out_fragcolor = texelFetch(GammaTexture, ivec2(gl_FragCoord), 0);\n"
"#if PALETTIZE == 1\n"
"	vec2 noiseuv = floor(gl_FragCoord.xy * scale) + 0.5;\n"
"	out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"	out_fragcolor.rgb += DITHER_NOISE(noiseuv) * dither;\n"
"	out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"#endif // PALETTIZE == 1\n"
"#if PALETTIZE\n"
"	ivec3 clr = ivec3(clamp(out_fragcolor.rgb, 0., 1.) * 127. + 0.5);\n"
"	uint remap = Palette[texelFetch(PaletteLUT, clr, 0).x];\n"
"	out_fragcolor.rgb = vec3(UnpackRGB8(remap)) * (1./255.);\n"
"#else\n"
"	out_fragcolor.rgb *= contrast;\n"
"	out_fragcolor = vec4(pow(out_fragcolor.rgb, vec3(gamma)), 1.0);\n"
"#endif // PALETTIZE\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Common shader snippets
//
////////////////////////////////////////////////////////////////

#define FRAMEDATA_BUFFER \
"layout(std140, binding=0) uniform FrameDataUBO\n"\
"{\n"\
"	mat4	ViewProj;\n"\
"	vec4	Fog;\n"\
"	vec4	SkyFog;\n"\
"	vec3	WindDir;\n"\
"	float	WindPhase;\n"\
"	float	ScreenDither;\n"\
"	float	TextureDither;\n"\
"	vec3	EyePos;\n"\
"	float	Time;\n"\
"	float	ZLogScale;\n"\
"	float	ZLogBias;\n"\
"	uint	NumLights;\n"\
"	vec4	FPAGrid;\n"\
"	ivec4	FPAGridSize;\n"\
"	vec4	FPAProbe;\n"\
"	ivec4	FPAProbeSize;\n"\
"	vec4	FPABounce;\n"\
"	vec4	FPASun;\n"\
"	vec4	FPASunColor;\n"\
"	vec4	FPAMoon;\n"\
"	vec4	FPAMoonColor;\n"\
"	vec4	FPASkyLight;\n"\
"	vec4	FPASkyZenith;\n"\
"	vec4	FPASkyHorizon;\n"\
"	vec4	FPAWeather;\n"\
"	vec4	FPAClouds;\n"\
"	vec4	FPACloudPos;\n"\
"	vec4	FPACloudsA;\n"\
"	vec4	FPACloudsB;\n"\
"	vec4	FPACloudsC;\n"\
"	vec4	FPAClearZenith;\n"\
"	vec4	FPAClearHorizon;\n"\
"	vec4	FPASkyView;\n"\
"	vec4	FPANight;\n"\
"	vec4	FPANightB;\n"\
"	vec4	FPAGround;\n"\
"	ivec4	FPAKeep;\n"\
"	ivec4	FPAKeepAt;\n"\
"	uvec4	FPAKeepMask;\n"\
"	vec4	FPAKeepCarried;\n"\
"	ivec4	FPAKeepBox;\n"\
"	vec4	FPAKeepSmall[4];\n"\
"	vec4	FPAPattern[15];\n"\
"	vec4	FPASunStrips[65];\n"\
"	ivec4	FPABoxCount;\n"\
"	vec4	FPABox[48];\n"\
"	vec4	FPARain[4];\n"\
"	vec4	FPALand;\n"\
"	vec4	FPADug[8];\n"\
"	vec4	FPAOther;\n"\
"	vec4	FPABodyAt;\n"\
"	ivec4	FPABodyHow;\n"\
"	mat4	FPABodySun;\n"\
"	vec4	FPABodyShape[48];\n"\
"	mat4	FPASunMap[3];\n"\
"	vec4	FPASunMapAt;\n"\
"	ivec4	FPASunMapHow;\n"\
"};\n"\
"\n"\
"// how much of a storm's rain falls at o, meters from the middle of it: all inside,\n"\
"// none past an uneven edge 100 m wide (gl_rlight.c FPA_RainEdge has the same)\n"\
"float FPA_RainEdge(vec2 o, float reach, float seed)\n"\
"{\n"\
"	reach += 120. * sin(o.x / 310. + seed) + 120. * sin(o.y / 270. + seed * 1.7) + 60. * sin((o.x + o.y) / 130.);\n"\
"	return smoothstep(-50., 50., reach - length(o));\n"\
"}\n"\
"// the storms' rain between the eye and p (from the eye, units), as fog\n"\
"float FPA_RainPath(vec3 p)\n"\
"{\n"\
"	float sum = 0.;\n"\
"	for (int i = 0; i < 4 && FPARain[i].w > 0.; i += 2)\n"\
"		for (int j = 0; j < 5; j++)\n"\
"			sum += FPARain[i].w * FPA_RainEdge(p.xy * ((float(j) + 0.5) / 140.) - FPARain[i].xy, FPARain[i].z, FPARain[i + 1].x);\n"\
"	return sum * length(p) / 140.;\n"\
"}\n"\
"vec3 ApplyFog(vec3 clr, vec3 p)\n"\
"{\n"\
"	float rain = FPA_RainPath(p);\n"\
"	float fog = exp2(-Fog.w * dot(p, p) - rain * rain);\n"\
"	fog = clamp(fog, 0.0, 1.0);\n"\
"	return mix(Fog.rgb, clr, fog);\n"\
"}\n"\
"\n"\

////////////////////////////////////////////////////////////////

#define LIGHT_BUFFER \
"#define LIGHT_TILES_X " QS_STRINGIFY (LIGHT_TILES_X) "\n"\
"#define LIGHT_TILES_Y " QS_STRINGIFY (LIGHT_TILES_Y) "\n"\
"#define LIGHT_TILES_Z " QS_STRINGIFY (LIGHT_TILES_Z) "\n"\
"#define MAX_LIGHTS    " QS_STRINGIFY (MAX_DLIGHTS)   "\n"\
"\n"\
"struct Light\n"\
"{\n"\
"	vec3	origin;\n"\
"	float	radius;\n"\
"	vec3	color;\n"\
"	float	minlight;\n"\
"};\n"\
"\n"\
"layout(std430, binding=0) restrict readonly buffer LightBuffer\n"\
"{\n"\
"	float	LightStyles[" QS_STRINGIFY (MAX_LIGHTSTYLES) "];\n"\
"	Light	Lights[];\n"\
"};\n"\
"\n"\
"float GetLightStyle(int index)\n"\
"{\n"\
"	float result;\n"\
"	if (index < " QS_STRINGIFY (MAX_LIGHTSTYLES) ")\n"\
"		result = LightStyles[index];\n"\
"	else\n"\
"		result = 1.0;\n"\
"	return result;\n"\
"}\n"\
"\n"\

////////////////////////////////////////////////////////////////

#define LIGHT_CLUSTER_IMAGE(mode) \
"layout(rg32ui, binding=0) uniform " mode " uimage3D LightClusters;\n"\

////////////////////////////////////////////////////////////////

// fpa: the light grid (gl_rlight.c FPA_BuildLightGrid): rgb the surface's
// color, a = 1 where solid
#define FPA_GRID_FUNCS \
"// fpa: every lamp, torch and fire lights every kind of surface by these two: how strongly at d\n"\
"// units from it (thinning out as it spreads, and nothing at its radius, without an edge), and by\n"\
"// how squarely it strikes, c the cosine: light that only grazes hardly lights, though what is\n"\
"// rough (straw, clay, snow, bark) catches more of it than what is smooth\n"\
"float FPA_LampFall(float d, float radius)\n"\
"{\n"\
"	float x = d * d / (radius * radius), edge = max(1. - x, 0.);\n"\
"	return radius / 256. * 1.1 * edge * edge / (1. + x);\n"\
"}\n"\
"float FPA_Facing(float c)\n"\
"{\n"\
"	return c > 0. ? 1.5 * c / (c + 0.5) : 0.;\n"\
"}\n"\
"// 0 in the world shader's version for maps without thin walls (every level): none of what\n"\
"// they need is in it, as only its being there costs a lot\n"\
"#ifndef FPA_THIN\n"\
"#define FPA_THIN 1\n"\
"#endif\n"\
"// how often FPA_Cast goes on through a cell of leaves\n"\
"#ifndef FPA_LEAVES\n"\
"#define FPA_LEAVES 0.\n"\
"#endif\n"\
"float FPA_Leaf = -1.;	// how much of the sky's own light the leaves have let by so far (FPA_SkyOpen)\n"\
"layout(binding=3) uniform sampler3D FPAGridTex;\n"\
"layout(binding=13) uniform usampler2D FPAFineTex;	// gl_rlight.c FPA_BuildFine\n"\
"layout(binding=14) uniform sampler2D FPALeadTex;	// a window's lead: 1 where it stands in the light\n"\
"\n"\
"// fpa: what the light last traced came through: old glass colors it, lead stops it\n"\
"vec3 FPA_Tint = vec3(1.);\n"\
"\n"\
"uint FPA_Word(uint i)\n"\
"{\n"\
"	return texelFetch(FPAFineTex, ivec2(int(i & 4095u), int(i >> 12)), 0).r;\n"\
"}\n"\
"vec4 FPA_Vec(uint i)\n"\
"{\n"\
"	return uintBitsToFloat(uvec4(FPA_Word(i), FPA_Word(i + 1u), FPA_Word(i + 2u), FPA_Word(i + 3u)));\n"\
"}\n"\
"bool FPA_IsMixed(float a)\n"\
"{\n"\
"	return FPA_THIN != 0 && a > 0.3 && a < 0.5;\n"\
"}\n"\
"\n"\
"// fpa: a cell a wall only partly fills, stepped through a unit at a time between t0 and\n"\
"// t1 along pa + d t (in cells); a window in it colors FPA_Tint. blur: how wide the light's\n"\
"// edge is, in units a unit of distance back to the window (negative: a flame of that size\n"\
"// at the ray's start)\n"\
"bool FPA_Fine(ivec3 cell, vec3 pa, vec3 d, float t0, float t1, float blur, out float th, out vec3 nrm)\n"\
"{\n"\
"	uint at = FPA_Word(uint(cell.x + FPAGridSize.x * (cell.y + FPAGridSize.y * cell.z)));\n"\
"	th = t0;\n"\
"	nrm = vec3(0.);\n"\
"	uint w = FPA_Word(at + 16u);\n"\
"	if (w != 0u)\n"\
"	{\n"\
"		vec4 plane = FPA_Vec(w);\n"\
"		vec3 o = FPAGrid.xyz + pa * FPAGrid.w, v = d * FPAGrid.w;\n"\
"		float dn = dot(plane.xyz, v), t = (plane.w - dot(plane.xyz, o)) / (abs(dn) > 1e-9 ? dn : 1e-9);\n"\
"		vec3 p = o + v * t;\n"\
"		if (t >= t0 && t < t1 && all(greaterThanEqual(p, FPA_Vec(w + 12u).xyz)) && all(lessThanEqual(p, FPA_Vec(w + 16u).xyz)))\n"\
"		{\n"\
"			vec4 us = FPA_Vec(w + 4u), vt = FPA_Vec(w + 8u);\n"\
"			float wide = blur >= 0. ? blur * t * length(v) : -blur * min((1. - t) / max(t, 0.01), 8.);\n"\
"			float lead = textureLod(FPALeadTex, vec2(dot(p, us.xyz) + us.w, dot(p, vt.xyz) + vt.w),\n"\
"				log2(max(wide * length(us.xyz) * float(textureSize(FPALeadTex, 0).x), 1.))).r;\n"\
"			FPA_Tint *= (1. - lead) * vec3(0.80, 0.84, 0.70);\n"\
"		}\n"\
"	}\n"\
"	vec3 e = (pa - vec3(cell)) * 8., v = d * 8.;\n"\
"	ivec3 s = ivec3(sign(v));\n"\
"	ivec3 c = clamp(ivec3(floor(e + v * t0 + vec3(s) * 1e-3)), ivec3(0), ivec3(7));\n"\
"	vec3 inv = 1. / max(abs(v), vec3(1e-6));\n"\
"	vec3 tm = mix(vec3(1e30), (vec3(c + max(s, ivec3(0))) - e) / mix(vec3(1.), v, notEqual(v, vec3(0.))), notEqual(v, vec3(0.)));\n"\
"	bool first = t0 == 0.;		// where the ray starts doesn't count\n"\
"	for (int i = 0; i < 24; i++)\n"\
"	{\n"\
"		int bit = c.x + 8 * c.y + 64 * c.z;\n"\
"		if (!first && (FPA_Word(at + uint(bit >> 5)) >> uint(bit & 31) & 1u) != 0u)\n"\
"			return true;\n"\
"		first = false;\n"\
"		int k = tm.x < tm.y && tm.x < tm.z ? 0 : tm.y < tm.z ? 1 : 2;\n"\
"		th = tm[k];\n"\
"		if (th >= t1)\n"\
"			return false;\n"\
"		nrm = vec3(0.);\n"\
"		nrm[k] = -float(s[k]);\n"\
"		c[k] += s[k];\n"\
"		tm[k] += inv[k];\n"\
"		if (c[k] < 0 || c[k] > 7)\n"\
"			return false;\n"\
"	}\n"\
"	return false;\n"\
"}\n"\
"\n"\
"bool FPA_InWall(ivec3 cell, vec3 p)\n"\
"{\n"\
"	if (FPA_THIN == 0 || FPAGridSize.w < 2 || !FPA_IsMixed(texelFetch(FPAGridTex, cell, 0).a))\n"\
"		return false;\n"\
"	ivec3 c = clamp(ivec3(floor(p - FPAGrid.xyz)) - cell * 8, ivec3(0), ivec3(7));\n"\
"	int bit = c.x + 8 * c.y + 64 * c.z;\n"\
"	return (FPA_Word(FPA_Word(uint(cell.x + FPAGridSize.x * (cell.y + FPAGridSize.y * cell.z))) + uint(bit >> 5)) >> uint(bit & 31) & 1u) != 0u;\n"\
"}\n"\
"\n"\
"// fpa: the doors and shutters, boxes turned as they stand now: where a + d t first\n"\
"// enters one before t = most (else most), which one, and the side it enters by\n"\
"float FPA_Boxes(vec3 a, vec3 d, float most, out int which, out vec3 nrm)\n"\
"{\n"\
"	which = -1;\n"\
"	nrm = vec3(0.);\n"\
"	for (int i = 0; i < FPABoxCount.x; i++)\n"\
"	{\n"\
"		vec4 at = FPABox[i * 3], hs = FPABox[i * 3 + 1];\n"\
"		vec3 o = a - at.xyz;\n"\
"		o = vec3(o.x * at.w + o.y * hs.w, o.y * at.w - o.x * hs.w, o.z);\n"\
"		vec3 v = vec3(d.x * at.w + d.y * hs.w, d.y * at.w - d.x * hs.w, d.z);\n"\
"		v = mix(vec3(1e-7), v, greaterThan(abs(v), vec3(1e-7)));\n"\
"		vec3 m = -o / v, k = abs(hs.xyz / v), n = m - k, f = m + k;\n"\
"		float enter = max(n.x, max(n.y, n.z)), leave = min(f.x, min(f.y, f.z));\n"\
"		if (enter > 0. && enter < leave && enter < most)\n"\
"		{\n"\
"			most = enter;\n"\
"			which = i;\n"\
"			vec3 q = -sign(v) * vec3(enter == n.x, enter == n.y, enter == n.z);\n"\
"			nrm = vec3(q.x * at.w - q.y * hs.w, q.y * at.w + q.x * hs.w, q.z);\n"\
"		}\n"\
"	}\n"\
"	return most;\n"\
"}\n"\
"\n"\
"// fpa: a ray's next cell; from an empty one, past all the empty cells round it at once\n"\
"// (s: what the grid holds there, its red the distance to the nearest cell that isn't)\n"\
"void FPA_Step(vec4 s, vec3 pa, vec3 d, ivec3 stp, vec3 inv, inout ivec3 cell, inout vec3 tmax, inout float t)\n"\
"{\n"\
"#if !FPA_THIN\n"\
"	if (tmax.x < tmax.y && tmax.x < tmax.z) { t = tmax.x; cell.x += stp.x; tmax.x += inv.x; }\n"\
"	else if (tmax.y < tmax.z) { t = tmax.y; cell.y += stp.y; tmax.y += inv.y; }\n"\
"	else { t = tmax.z; cell.z += stp.z; tmax.z += inv.z; }\n"\
"#else\n"\
"	int leap = s.a == 0. ? max(int(s.r * 255. + 0.5), 1) : 1;\n"\
"	vec3 tm = tmax + inv * float(leap - 1);\n"\
"	int k = tm.x < tm.y && tm.x < tm.z ? 0 : tm.y < tm.z ? 1 : 2;\n"\
"	t = tm[k];\n"\
"	if (leap > 1)\n"\
"	{\n"\
"		ivec3 n = clamp((ivec3(floor(pa + d * t)) - cell) * stp, ivec3(0), ivec3(leap - 1));\n"\
"		n[k] = leap - 1;\n"\
"		cell += n * stp;\n"\
"		tmax += inv * vec3(n);\n"\
"	}\n"\
"	cell[k] += stp[k];\n"\
"	tmax[k] += inv[k];\n"\
"#endif\n"\
"}\n"\
"\n"\
"// fpa: true if something solid lies between a (a light) and b (what it falls on):\n"\
"// cell by cell along the segment; whole cells holding a and b don't count, and a\n"\
"// partly filled one only up to a unit short of b\n"\
"bool FPA_Blocked(vec3 a, vec3 b)\n"\
"{\n"\
"	FPA_Tint = vec3(1.);\n"\
"	if (FPA_THIN != 0 && FPABoxCount.x > 0)\n"\
"	{\n"\
"		int which;\n"\
"		vec3 n;\n"\
"		if (FPA_Boxes(a, b - a, 1., which, n) < 1.)\n"\
"			return true;\n"\
"	}\n"\
"	vec3 pa = (a - FPAGrid.xyz) / FPAGrid.w;\n"\
"	vec3 pb = (b - FPAGrid.xyz) / FPAGrid.w;\n"\
"	vec3 d = pb - pa;\n"\
"	ivec3 cell = ivec3(floor(pa));\n"\
"	ivec3 last = ivec3(floor(pb));\n"\
"	ivec3 stp = ivec3(sign(d));\n"\
"	vec3 inv = 1.0 / max(abs(d), vec3(1e-6));\n"\
"	vec3 first = mix(pa - vec3(cell), vec3(cell) + 1.0 - pa, greaterThan(d, vec3(0.)));\n"\
"	vec3 tmax = mix(vec3(1e30), first * inv, notEqual(d, vec3(0.)));\n"\
"	bool fine = FPA_THIN != 0 && FPAGridSize.w > 1;\n"\
"	float t0 = 0., tend = 1. - 1. / max(length(b - a), 1.), th;\n"\
"	for (int i = 0; i < 256; i++)\n"\
"	{\n"\
"		float t = min(tmax.x, min(tmax.y, tmax.z));\n"\
"		vec4 g = vec4(1.);\n"\
"		if ((fine || (i > 0 && cell != last)) && all(greaterThanEqual(cell, ivec3(0))) && all(lessThan(cell, FPAGridSize.xyz)))\n"\
"		{\n"\
"			g = texelFetch(FPAGridTex, cell, 0);\n"\
"			float s = g.a;\n"\
"			vec3 n;\n"\
"			if (s > 0.5 && i > 0 && cell != last)\n"\
"				return true;\n"\
"			if (FPA_IsMixed(s) && FPA_Fine(cell, pa, d, t0, min(t, tend), -6., th, n))\n"\
"				return true;\n"\
"		}\n"\
"		if (t >= 1.0 || cell == last)\n"\
"			return false;\n"\
"		FPA_Step(g, pa, d, stp, inv, cell, tmax, t0);\n"\
"		if (t0 >= 1.0)\n"\
"			return false;\n"\
"	}\n"\
"	return false;\n"\
"}\n"\
"\n"\
"// fpa: steps from a along the unit direction dir, up to maxdist units, to the\n"\
"// first solid thing: where the ray meets it, the face's outward normal, the cell\n"\
"// (or a door: x = -1 - its number)\n"\
"bool FPA_Cast(vec3 a, vec3 dir, float maxdist, out vec3 hit, out vec3 nrm, out ivec3 hitcell)\n"\
"{\n"\
"	FPA_Tint = vec3(1.);\n"\
"	int which = -1;\n"\
"	vec3 boxnrm = vec3(0.);\n"\
"	if (FPA_THIN != 0 && FPABoxCount.x > 0)\n"\
"		maxdist = FPA_Boxes(a, dir, maxdist, which, boxnrm);\n"\
"	vec3 pa = (a - FPAGrid.xyz) / FPAGrid.w;\n"\
"	ivec3 cell = ivec3(floor(pa));\n"\
"	ivec3 stp = ivec3(sign(dir));\n"\
"	vec3 inv = 1.0 / max(abs(dir), vec3(1e-6));\n"\
"	vec3 first = mix(pa - vec3(cell), vec3(cell) + 1.0 - pa, greaterThan(dir, vec3(0.)));\n"\
"	vec3 tmax = mix(vec3(1e30), first * inv, notEqual(dir, vec3(0.)));\n"\
"	float tend = maxdist / FPAGrid.w;\n"\
"	float t = 0.;\n"\
"	hit = a;\n"\
"	nrm = vec3(0.);\n"\
"	hitcell = cell;\n"\
"	for (int i = 0; i < 256; i++)\n"\
"	{\n"\
"		if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, FPAGridSize.xyz)))\n"\
"			break;\n"\
"		vec4 g = texelFetch(FPAGridTex, cell, 0);\n"\
"		float s = g.a, th;\n"\
"		if (s > 0.5 && i > 0)\n"\
"		{\n"\
"			hit = a + dir * (t * FPAGrid.w);\n"\
"			hitcell = cell;\n"\
"			return true;\n"\
"		}\n"\
"		float t1 = min(min(tmax.x, min(tmax.y, tmax.z)), tend);\n"\
"		vec3 n;\n"\
"		// a crown lets some of the sky's own light by, cell after cell of leaves the less\n"\
"		bool by = FPA_LEAVES > 0. && s > 0.41 && s < 0.45 && fract(sin(dot(vec3(cell) + dir * 7., vec3(12.99, 78.23, 37.72))) * 43758.5) < FPA_LEAVES;\n"\
"		if (!by && FPA_IsMixed(s) && FPA_Fine(cell, pa, dir, t, t1, 0.5, th, n))\n"\
"		{\n"\
"			hit = a + dir * (th * FPAGrid.w);\n"\
"			hitcell = cell;\n"\
"			if (n != vec3(0.))\n"\
"				nrm = n;\n"\
"			return true;\n"\
"		}\n"\
"		ivec3 was = cell;\n"\
"		vec3 before = tmax;\n"\
"		FPA_Step(g, pa, dir, stp, inv, cell, tmax, t);\n"\
"		// the side it came in by: where the step ended\n"\
"		vec3 at = tmax - inv;\n"\
"		nrm = at.x == t && cell.x != was.x ? vec3(-float(stp.x), 0., 0.) : at.y == t && cell.y != was.y ? vec3(0., -float(stp.y), 0.) : vec3(0., 0., -float(stp.z));\n"\
"		if (t > tend)\n"\
"			break;\n"\
"	}\n"\
"	if (which < 0)\n"\
"		return false;\n"\
"	hit = a + dir * maxdist;\n"\
"	nrm = boxnrm;\n"\
"	hitcell = ivec3(-1 - which);\n"\
"	return true;\n"\
"}\n"\
"\n"\
"// fpa: the color of what FPA_Cast met\n"\
"vec3 FPA_ColorOf(ivec3 cell)\n"\
"{\n"\
"	return cell.x < 0 ? FPABox[(-1 - cell.x) * 3 + 2].rgb : texelFetch(FPAGridTex, cell, 0).rgb;\n"\
"}\n"\
"\n"\
"// fpa: a sky cell of the grid (gl_rlight.c FPA_SKY_ALPHA)\n"\
"bool FPA_IsSky(ivec3 cell)\n"\
"{\n"\
"	float a = cell.x < 0 ? 0. : texelFetch(FPAGridTex, cell, 0).a;\n"\
"	return a > 0.6 && a < 0.9;\n"\
"}\n"\
"\n"\
"// fpa: the sky's light met a leaf in a cell of nothing else: it goes on, dimmer\n"\
"bool FPA_LeafBy(float a)\n"\
"{\n"\
"	if (FPA_Leaf < 0. || a < 0.41)\n"\
"		return false;\n"\
"	FPA_Leaf *= 0.88;\n"\
"	return true;\n"\
"}\n"\
"\n"\
"// fpa: true if the first solid cell from a along the unit direction dir is sky:\n"\
"// the sky is open that way (the sun, the moon, rain falling)\n"\
"// past the grid's edge, in a wide land: nothing is known to stand in the way there\n"\
"bool FPA_Beyond(vec3 a)\n"\
"{\n"\
"	vec3 c = (a - FPAGrid.xyz) / FPAGrid.w;\n"\
"	return FPAGridSize.w == 3 && (any(lessThan(c, vec3(2., 2., 0.))) || any(greaterThan(c, vec3(FPAGridSize.xyz) - vec3(2., 2., 1.))));\n"\
"}\n"\
"bool FPA_SkyVisible(vec3 a, vec3 dir)\n"\
"{\n"\
"	FPA_Tint = vec3(1.);\n"\
"	if (FPA_Beyond(a))\n"\
"		return true;\n"\
"	if (FPA_THIN != 0 && FPABoxCount.x > 0)\n"\
"	{\n"\
"		int which;\n"\
"		vec3 n;\n"\
"		if (FPA_Boxes(a, dir, 1e6, which, n) < 1e6)\n"\
"			return false;\n"\
"	}\n"\
"	// in town the sky is a flat lid: a ray that must leave the grid, or run out of steps,\n"\
"	// before it gets that high never sees it (two cells and a few steps to spare)\n"\
"	if (FPASkyView.z > max(a.z, 0.) && dir.z > 0.)	// (0: none, and land may lie below 0)\n"\
"	{\n"\
"		vec2 run = abs(dir.xy) * ((FPASkyView.z - a.z) / FPAGrid.w);\n"\
"		vec2 at = (a.xy - FPAGrid.xy) / FPAGrid.w;\n"\
"		vec2 edge = mix(at, vec2(FPAGridSize.xy) - at, greaterThan(dir.xy, vec2(0.)));\n"\
"		if (run.x + run.y > 644. * dir.z || any(greaterThan(run, (edge + 2.) * dir.z)))\n"\
"			return false;\n"\
"	}\n"\
"	vec3 pa = (a - FPAGrid.xyz) / FPAGrid.w;\n"\
"	ivec3 cell = ivec3(floor(pa));\n"\
"	ivec3 stp = ivec3(sign(dir));\n"\
"	vec3 inv = 1.0 / max(abs(dir), vec3(1e-6));\n"\
"	vec3 first = mix(pa - vec3(cell), vec3(cell) + 1.0 - pa, greaterThan(dir, vec3(0.)));\n"\
"	vec3 tmax = mix(vec3(1e30), first * inv, notEqual(dir, vec3(0.)));\n"\
"	bool fine = FPA_THIN != 0 && FPAGridSize.w > 1;\n"\
"	float t = 0., th;\n"\
"	vec3 n;\n"\
"	if (fine && all(greaterThanEqual(cell, ivec3(0))) && all(lessThan(cell, FPAGridSize.xyz)) && FPA_IsMixed(texelFetch(FPAGridTex, cell, 0).a)\n"\
"		&& FPA_Fine(cell, pa, dir, 0., min(tmax.x, min(tmax.y, tmax.z)), 0.0093, th, n) && !FPA_LeafBy(texelFetch(FPAGridTex, cell, 0).a))\n"\
"		return false;\n"\
"	vec4 g = all(greaterThanEqual(cell, ivec3(0))) && all(lessThan(cell, FPAGridSize.xyz)) ? texelFetch(FPAGridTex, cell, 0) : vec4(1.);\n"\
"	for (int i = 0; i < 640; i++)\n"\
"	{\n"\
"		FPA_Step(g, pa, dir, stp, inv, cell, tmax, t);\n"\
"		if (any(lessThan(cell, ivec3(0))) || any(greaterThanEqual(cell, FPAGridSize.xyz)))\n"\
"			return FPAGridSize.w == 3;	// in a wide land out over the ground at its rim: nothing known to stand in the way\n"\
"		g = texelFetch(FPAGridTex, cell, 0);\n"\
"		float s = g.a;\n"\
"		if (s > 0.5)\n"\
"			return s < 0.9;\n"\
"		if (fine && FPA_IsMixed(s) && FPA_Fine(cell, pa, dir, t, min(tmax.x, min(tmax.y, tmax.z)), 0.0093, th, n) && !FPA_LeafBy(s))\n"\
"			return false;\n"\
"	}\n"\
"	return false;\n"\
"}\n"\
"\n"\
"// fpa: how much of the sky's own light comes down on a, some of it through leaves\n"\
"float FPA_SkyOpen(vec3 a)\n"\
"{\n"\
"	FPA_Leaf = 1.;\n"\
"	bool open = FPA_SkyVisible(a, normalize(vec3(0.15, -0.1, 1.)));\n"\
"	float much = open ? FPA_Leaf : 0.;\n"\
"	FPA_Leaf = -1.;\n"\
"	return much;\n"\
"}\n"\
"\n"\
"// fpa: the shadow maps (fpa_sunmap.c): the finest that holds p with so many units to spare (-1\n"\
"// none), and where in it p is: across it 0-1, how near the sun\n"\
"layout(binding=32) uniform sampler2D FPASunMapTex;\n"\
"layout(binding=33) uniform sampler2D FPASunPaneTex;\n"\
"vec3 FPA_MapFacing = vec3(0.);	// which way the surface faces, where that is known\n"\
"int FPA_SunMapAt(vec3 p, float spare, out vec3 m)\n"\
"{\n"\
"	float side = float(textureSize(FPASunMapTex, 0).y);\n"\
"	m = vec3(0.);\n"\
"	for (int i = 0; i < FPASunMapHow.x; i++)\n"\
"	{\n"\
"		float unit = 1. / (side * FPASunMapAt[i]);\n"\
"		m = (FPASunMap[i] * vec4(p + FPA_MapFacing * FPASunMapAt[i] * 0.7, 1.)).xyz;\n"\
"		m.xy = m.xy * 0.5 + 0.5;\n"\
"		if (all(lessThan(abs(m.xy - 0.5), vec2(0.5 - spare * unit - 2. / side))))\n"\
"			return i;\n"\
"	}\n"\
"	return -1;\n"\
"}\n"\
"// is a window's pane between p and the sun, or so near that way that its frame may be?\n"\
"bool FPA_SunPane(int i, vec3 m, float wide)\n"\
"{\n"\
"	if (FPASunMapHow.w == 0)\n"\
"		return false;\n"\
"	float unit = wide / (float(textureSize(FPASunMapTex, 0).y) * FPASunMapAt[i]);\n"\
"	for (int k = 0; k < 9; k++)\n"\
"		if (textureLod(FPASunPaneTex, vec2((float(i) + m.x + float(k % 3 - 1) * unit) / 3., m.y + float(k / 3 - 1) * unit), 0.).r > m.z + 1. / FPASunMapAt.w)\n"\
"			return true;\n"\
"	return false;\n"\
"}\n"\
"layout(binding=34) uniform sampler2D FPASunGlassTex;	// the panes' color, and how much they let by (a), lead and all\n"\
"// the color of the glass between p and the sun, or the moon (each map is of one of them)\n"\
"vec3 FPA_GlassHue(vec3 p)\n"\
"{\n"\
"	vec3 m;\n"\
"	int which = FPASunMapHow.x > 0 ? FPA_SunMapAt(p, 4., m) : -1;\n"\
"	if (which < 0)\n"\
"		return vec3(0.952, 1., 0.833);\n"\
"	float unit = 1. / (float(textureSize(FPASunMapTex, 0).y) * FPASunMapAt[which]);\n"\
"	vec4 sum = vec4(0.);\n"\
"	for (int k = 0; k < 9; k++)\n"\
"	{\n"\
"		vec4 c = textureLod(FPASunGlassTex, vec2((float(which) + m.x + float(k % 3 - 1) * 2. * unit) / 3., m.y + float(k / 3 - 1) * 2. * unit), 0.);\n"\
"		sum += vec4(c.rgb * (c.a + 0.01), c.a + 0.01) * step(0.001, c.r + c.g + c.b);\n"\
"	}\n"\
"	return sum.a > 0. ? sum.rgb / sum.a : vec3(0.952, 1., 0.833);\n"\
"}\n"\
"// how much of the sun's disc (or the moon's) p sees, 0-1, glass: through a window's; -1: rays must say.\n"\
"// A thing hides some of it only if it stands within the cone from p to the disc, so slopes don't shade\n"\
"// themselves\n"\
"float FPA_SunMapSeen(vec3 p, out bool glass)\n"\
"{\n"\
"	glass = false;\n"\
"	if (FPA_Beyond(p))\n"\
"		return 1.;\n"\
"	vec3 m;\n"\
"	int which = FPA_SunMapAt(p, 20., m), looks = abs(FPASunMapHow.z);\n"\
"	if (which < 0)\n"\
"		return -1.;\n"\
"	bool pane = FPA_SunPane(which, m, 12.);\n"\
"	float dot_ = FPASunMapAt[which], unit = 1. / (float(textureSize(FPASunMapTex, 0).y) * dot_), least = dot_ * 1.5 + 0.5;\n"\
"	float deep = 0., n = 0., got = 0., through = 0.;\n"\
"	for (int i = 0; i < looks; i++)\n"\
"	{	// what stands there, and how far off\n"\
"		float a = float(i) * 2.39996, r = float(i) / float(looks - 1);\n"\
"		r *= r * 18.;\n"\
"		vec2 at = m.xy + vec2(cos(a), sin(a)) * r * unit;\n"\
"		at.x = (float(which) + at.x) / 3.;\n"\
"		float d = (textureLod(FPASunMapTex, at, 0.).r - m.z) * FPASunMapAt.w;\n"\
"		if (d > max(least, r * 50.))\n"\
"			deep += d, n += 1.;\n"\
"	}\n"\
"	if (n == 0. && !pane)\n"\
"		return 1.;\n"\
"	float soft = n == 0. ? dot_ * 0.6 : clamp(deep / n * 0.0175, dot_ * 0.6, 18.);\n"\
"	for (int i = 0; i < looks; i++)\n"\
"	{\n"\
"		float a = float(i) * 2.39996, r = sqrt((float(i) + 0.5) / float(looks)) * soft;\n"\
"		vec2 at = m.xy + vec2(cos(a), sin(a)) * r * unit;\n"\
"		at.x = (float(which) + at.x) / 3.;\n"\
"		if ((textureLod(FPASunMapTex, at, 0.).r - m.z) * FPASunMapAt.w >= max(least, min(r, soft) * 28.))\n"\
"			continue;\n"\
"		if (pane && textureLod(FPASunPaneTex, at, 0.).r > m.z + 1. / FPASunMapAt.w)\n"\
"			got += textureLod(FPASunGlassTex, at, 0.).a, through += 1.;\n"\
"		else\n"\
"			got += 1.;\n"\
"	}\n"\
"	glass = through > 0.;\n"\
"	if (FPASunMapHow.z < 0 && !glass && got > 0. && got < float(looks))\n"\
"		return -1.;		// (fpa_sunmap_edges: rays find a shadow's edge)\n"\
"	return got / float(looks);\n"\
"}\n"\
"\n"\
"// fpa: true if the sun shines on a; near you and with the sun low, the strips say\n"\
"// (gl_rlight.c FPA_BuildSunStrips)\n"\
"bool FPA_SunVisible(vec3 a)\n"\
"{\n"\
"	if (FPASunMapHow.x > 0 && FPASunMapHow.y == 0)\n"\
"	{\n"\
"		vec3 m;\n"\
"		int which = FPA_Beyond(a) ? -1 : FPA_SunMapAt(a, 1., m);\n"\
"		if (which >= 0)\n"\
"		{\n"\
"			int door;\n"\
"			vec3 n;\n"\
"			FPA_Tint = vec3(1.);\n"\
"			if (FPA_THIN != 0 && FPABoxCount.x > 0 && FPA_Boxes(a, FPASun.xyz, 1e6, door, n) < 1e6)\n"\
"				return false;\n"\
"			vec2 at = vec2((float(which) + m.x) / 3., m.y);\n"\
"			if (FPASunMapHow.w > 0 && textureLod(FPASunPaneTex, at, 0.).r > m.z + 1. / FPASunMapAt.w)\n"\
"			{\n"\
"				vec4 c = textureLod(FPASunGlassTex, at, 0.);\n"\
"				FPA_Tint = c.rgb * c.a;\n"\
"			}\n"\
"			return (textureLod(FPASunMapTex, at, 0.).r - m.z) * FPASunMapAt.w <= FPASunMapAt[which] * 1.5 + 0.5;\n"\
"		}\n"\
"	}\n"\
"	vec4 s = FPASunStrips[0];\n"\
"	if (s.w != 0. && a.z >= 0.1 && a.z < FPASkyView.z)\n"\
"	{\n"\
"		vec2 at = (a.xy - FPAGrid.xy) / FPAGrid.w - s.xy;\n"\
"		float x = at.x * s.w;\n"\
"		int strip = int(floor(2. * (at.y - x * s.z)));\n"\
"		if (strip >= 0 && strip < 64 && abs(x) <= 7.)\n"\
"		{\n"\
"			vec2 stops = FPASunStrips[strip + 1].xy;\n"\
"			float run = abs(FPASun.x) * (FPASkyView.z - a.z) / (FPAGrid.w * FPASun.z);\n"\
"			if (stops.y > x + 1. && stops.y < x + run - 1. && stops.y < 650.)\n"\
"				return false;\n"\
"			if (x + run + 1. < stops.x && run * (1. + abs(s.z)) < 632.)\n"\
"				return true;\n"\
"		}\n"\
"	}\n"\
"	return FPA_SkyVisible(a, FPASun.xyz);\n"\
"}\n"\

#define FPA_PROBE_READ \
"layout(binding=4) uniform sampler3D FPAProbeTex;\n"\
"\n"\
"// fpa: how strongly the player's own light falls on a point, v from its flame. It dies away\n"\
"// softly, never at a line, the same in every direction. torch: 1 for a torch, whose edge is\n"\
"// ragged by the texel and stays put (the flicker is the whole light's, CL_CarriedLight), 0 for\n"\
"// a lantern\n"\
"float FPA_FlameHash(vec3 p)\n"\
"{\n"\
"	p = fract(p * vec3(.1031, .1030, .0973));\n"\
"	p += dot(p, p.yxz + 33.33);\n"\
"	return fract((p.x + p.y) * p.z);\n"\
"}\n"\
"float FPA_FlameFall(vec3 v, vec3 p, float radius, float torch)\n"\
"{\n"\
"	float x = length(v) / radius;\n"\
"	if (x >= 1.)\n"\
"		return 0.;\n"\
"	// a quarter unit off, so a surface on a whole unit doesn't fall between two\n"\
"	float y = torch > 0. ? x / (0.82 + 0.12 * (FPA_FlameHash(floor(p + 0.25) + 500.) - 0.5)) : x;\n"\
"	float edge = max(0., 1. - y * y);\n"\
"	return radius / 256. * edge * edge / (1. + x * x * 7.);\n"\
"}\n"\
"\n"\
"// fpa: bounce light arriving at a surface at p facing n, from the probes\n"\
"// around a point half a probe spacing in front of it (each keeps light from six\n"\
"// directions); probes inside walls or behind the surface are skipped\n"\
"// where walls are thin, the probes round a point just in front of it, and only those\n"\
"// seen from its cell (gl_rlight.c FPA_FindSeen)\n"\
"layout(binding=15) uniform usampler3D FPASeenTex;\n"\
"// a face that looks down close to the ground has no probe in front of it: on models it\n"\
"// takes the light of those round it instead (true there), not black\n"\
"#ifndef FPA_UNDERSIDES\n"\
"#define FPA_UNDERSIDES false\n"\
"#endif\n"\
"vec3 FPA_Bounce(vec3 p, vec3 n)\n"\
"{\n"\
"	vec3 in_grid = (p - FPAGrid.xyz) / FPAGrid.w;\n"\
"	if (FPAGridSize.w == 3 && (any(lessThan(in_grid.xy, vec2(2.))) || any(greaterThan(in_grid.xy, vec2(FPAGridSize.xy) - 2.))))\n"\
"		return FPASkyLight.rgb * (0.6 + 0.4 * n.z) + FPASunColor.rgb * max(FPASun.z, 0.) * vec3(0.05, 0.05, 0.03);	// as the wide land is lit\n"\
"	bool fine = FPA_THIN != 0 && FPAGridSize.w > 1;\n"\
"	vec3 from = p + n * (fine ? 6. : FPAProbe.w * 0.5), g = (from - FPAProbe.xyz) / FPAProbe.w;\n"\
"	ivec3 b = ivec3(floor(g));\n"\
"	uint seen = 255u;\n"\
"	bool door = false;		// one near enough to stand between\n"\
"	for (int i = 0; FPA_THIN != 0 && i < FPABoxCount.x; i++)\n"\
"		door = door || distance(p, FPABox[i * 3].xyz) < length(FPABox[i * 3 + 1].xyz) + FPAProbe.w * 2.;\n"\
"	if (fine)\n"\
"		seen = texelFetch(FPASeenTex, clamp(ivec3(floor((from - FPAGrid.xyz) / FPAGrid.w)), ivec3(0), FPAGridSize.xyz - 1), 0).r;\n"\
"	vec3 f = g - vec3(b);\n"\
"	ivec3 bins = ivec3(n.x > 0. ? 0 : 1, n.y > 0. ? 2 : 3, n.z > 0. ? 4 : 5);\n"\
"	vec3 n2 = n * n;\n"\
"	vec3 sum = vec3(0.), sum2 = vec3(0.);\n"\
"	float wsum = 0., wsum2 = 0.;\n"\
"	for (int i = 0; i < 8; i++)\n"\
"	{\n"\
"		ivec3 c = ivec3(i & 1, (i >> 1) & 1, (i >> 2) & 1);\n"\
"		ivec3 q = b + c;\n"\
"		if (any(lessThan(q, ivec3(0))) || any(greaterThanEqual(q, FPAProbeSize.xyz)))\n"\
"			continue;\n"\
"		vec3 pp = FPAProbe.xyz + vec3(q) * FPAProbe.w;\n"\
"		bool front = dot(pp - p, n) >= 0.;\n"\
"		if (!front && !FPA_UNDERSIDES)\n"\
"			continue;\n"\
"		if ((seen >> uint(i) & 1u) == 0u)\n"\
"			continue;\n"\
"		if (door)\n"\
"		{\n"\
"			int which;\n"\
"			vec3 side;\n"\
"			if (FPA_Boxes(p + n, pp - p - n, 1., which, side) < 1.)\n"\
"				continue;\n"\
"		}\n"\
"		vec3 wv = mix(vec3(1.) - f, f, vec3(c));\n"\
"		float w = wv.x * wv.y * wv.z + 1e-4;\n"\
"		ivec3 base = ivec3(q.x * 6, q.y, q.z);\n"\
"		vec4 bx = texelFetch(FPAProbeTex, base + ivec3(bins.x, 0, 0), 0);\n"\
"		if (bx.a < 0.5)\n"\
"			continue;\n"\
"		vec3 by = texelFetch(FPAProbeTex, base + ivec3(bins.y, 0, 0), 0).rgb;\n"\
"		vec3 bz = texelFetch(FPAProbeTex, base + ivec3(bins.z, 0, 0), 0).rgb;\n"\
"		vec3 l = w * (n2.x * bx.rgb + n2.y * by + n2.z * bz);\n"\
"		if (front) { sum += l; wsum += w; }\n"\
"		else { sum2 += l; wsum2 += w; }\n"\
"	}\n"\
"	return wsum > 0. ? sum / wsum : wsum2 > 0. ? sum2 / wsum2 : vec3(0.);\n"\
"}\n"\
"\n"\
"layout(binding=5) uniform sampler3D FPAOccTex;\n"\
"\n"\
"// fpa: how open a texel is, from how much of the grid around a point just in\n"\
"// front of it is solid (FPA_BuildOpenness: a 5-cell box average, smoothly\n"\
"// read): 1 on an open flat surface, less in corners and nooks\n"\
"float FPA_Openness(vec3 p, vec3 n)\n"\
"{\n"\
"	vec3 uvw = ((p + n * 4.) - FPAGrid.xyz) / (FPAGrid.w * vec3(FPAGridSize.xyz));\n"\
"	float occ = texture(FPAOccTex, uvw).r;\n"\
"	return clamp(1. - (occ - 0.4) * 2., 0.2, 1.);\n"\
"}\n"\
"// a cut in a trunk is smaller than the grid can tell from wood: where no light is found at all, that\n"\
"// of the air beside it, as much as gets in\n"\
"vec3 FPA_BounceIn(vec3 p, vec3 n)\n"\
"{\n"\
"	vec3 b = FPA_Bounce(p, n);\n"\
"	b *= mix(1., FPA_Openness(p, n), FPABounce.y);\n"\
"	if (max(b.r, max(b.g, b.b)) < 0.012)\n"\
"		for (int i = 0; i < 4; i++)\n"\
"		{\n"\
"			vec3 d = vec3(i & 1, 1 - (i & 1), 0.) * (i < 2 ? 1. : -1.);\n"\
"			b = max(b, FPA_Bounce(p + d * 22., d) * (0.3 + 0.2 * dot(d, n)));\n"\
"		}\n"\
"	return b;\n"\
"}\n"\

////////////////////////////////////////////////////////////////

// fpa: our sky by time of day and weather (gl_rlight.c FPA_SetupSky), drawn in
// the shader: a placeholder until the painted sky layers exist (DESIGN.md "Day
// and night, with skies to match")
#define FPA_UNREFRACT_FUNCS \
"// where a direction seen through the air truly points: the bending undone\n"\
"// (Bennett's formula, from the seen height), as gl_rlight.c FPA_Refract lifts\n"\
"// the sun and moon; so the stars, the moon and a low sun's disc are drawn where\n"\
"// the bent light puts them, the sun squashed on the horizon\n"\
"vec3 FPA_Unrefract(vec3 a)\n"\
"{\n"\
"	float e = degrees(asin(clamp(a.z, -1., 1.))), t;\n"\
"	if (e > -0.353)\n"\
"		t = e - 1. / (60. * tan(radians(e + 7.31 / (e + 4.4))));\n"\
"	else\n"\
"		t = min(e, (e - 0.9705) / 1.3235);	// the lift easing off, gone 3 degrees down\n"\
"	float c = length(a.xy);\n"\
"	vec2 xy = c > 1e-6 ? a.xy / c : vec2(1., 0.);\n"\
"	return vec3(xy * cos(radians(t)), sin(radians(t)));\n"\
"}\n"\
"\n"\

#define FPA_SKY_FUNCS \
"float FPA_Hash(vec3 p)\n"\
"{\n"\
"	p = fract(p * vec3(0.1031, 0.1030, 0.0973));\n"\
"	p += dot(p, p.yzx + 33.33);\n"\
"	return fract((p.x + p.y) * p.z);\n"\
"}\n"\
"\n"\
"// the clouds' pattern where they are being drawn (gl_rlight.c FPA_CloudPatterns):\n"\
"// the noise is moved by whole cells, 0-1023 each way, so its scale and grain stay\n"\
"// the same; at a circle's edge one pattern eases into the other\n"\
"vec2 FPA_PatA = vec2(0.), FPA_PatB = vec2(0.);\n"\
"float FPA_PatT = 0.;\n"\
"vec2 FPA_PatCells(float seed)\n"\
"{\n"\
"	return vec2(floor(seed / 1024.), mod(seed, 1024.));\n"\
"}\n"\
"// g: low, middle or high clouds; at: how far they are over the ground, units\n"\
"void FPA_Pattern(int g, vec2 at)\n"\
"{\n"\
"	vec4 own = FPAPattern[g * 5];\n"\
"	FPA_PatT = 0.;\n"\
"	FPA_PatA = FPA_PatCells(own.x);\n"\
"	for (int i = int(own.y); i > 0; i--)\n"\
"	{\n"\
"		vec4 c = FPAPattern[g * 5 + i];\n"\
"		float t = smoothstep(own.z, own.z * 1.15, length(at - c.xy));\n"\
"		if (t <= 0.)\n"\
"			continue;\n"\
"		if (FPA_PatT > 0.)		// an older circle, under the edge of a newer\n"\
"		{\n"\
"			if (t > 0.5)\n"\
"			{\n"\
"				FPA_PatA = FPA_PatCells(c.z);\n"\
"				return;\n"\
"			}\n"\
"			continue;\n"\
"		}\n"\
"		FPA_PatB = FPA_PatCells(c.z);\n"\
"		if (t >= 1.)\n"\
"		{\n"\
"			FPA_PatA = FPA_PatB;\n"\
"			return;\n"\
"		}\n"\
"		FPA_PatT = t;\n"\
"	}\n"\
"}\n"\
"\n"\
"float FPA_NoiseCells(vec2 i, vec2 f)\n"\
"{\n"\
"	float a = FPA_Hash(vec3(i, 1.)), b = FPA_Hash(vec3(i + vec2(1., 0.), 1.));\n"\
"	float c = FPA_Hash(vec3(i + vec2(0., 1.), 1.)), d = FPA_Hash(vec3(i + vec2(1., 1.), 1.));\n"\
"	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"\
"}\n"\
"\n"\
"float FPA_Noise(vec2 x)\n"\
"{\n"\
"	vec2 i = floor(x), f = fract(x);\n"\
"	f = f * f * (3. - 2. * f);\n"\
"	float n = FPA_NoiseCells(i + FPA_PatA, f);\n"\
"	return FPA_PatT > 0. ? mix(n, FPA_NoiseCells(i + FPA_PatB, f), FPA_PatT) : n;\n"\
"}\n"\
"\n"\
"// how much of a pattern to keep where px of its cells fall in one sky pixel: all\n"\
"// while a cell spans three pixels, none by one and a quarter. Finer than that a\n"\
"// pixel lands on a grain or beside it by chance, and as the view turns or the\n"\
"// clouds drift the grains blink like stars; its average shows there instead\n"\
"float FPA_Keep(float px)\n"\
"{\n"\
"	return 1. - smoothstep(0.33, 0.8, px);\n"\
"}\n"\
"// several octaves of noise, 0-1; px: cells a sky pixel\n"\
"float FPA_Fbm(vec2 p, float px)\n"\
"{\n"\
"	float s = 0., a = 0.5;\n"\
"	for (int i = 0; i < 4; i++)\n"\
"	{\n"\
"		float k = FPA_Keep(px);\n"\
"		s += a * (k > 0. ? mix(0.5, FPA_Noise(p), k) : 0.5);\n"\
"		p = p * 2.03 + vec2(17.1, 9.3);\n"\
"		px *= 2.03;\n"\
"		a *= 0.5;\n"\
"	}\n"\
"	return s / 0.9375;\n"\
"}\n"\
"\n"\
"// small rounded puffs of about one size, side by side in rows (altocumulus,\n"\
"// cirrocumulus): one a cell, a little out of place, melting into its neighbors\n"\
"// where the field is thick (g near 1) and shrinking to crumbs at its thin edges.\n"\
"// x how much puff is here, yz which way the nearest one's middle lies\n"\
"vec3 FPA_PuffsOf(vec2 p, vec2 cells)\n"\
"{\n"\
"	vec2 i = floor(p) + cells, f = fract(p), to = vec2(0.);\n"\
"	float s = 0.;\n"\
"	for (int y = -1; y <= 1; y++)\n"\
"		for (int x = -1; x <= 1; x++)\n"\
"		{\n"\
"			vec2 g = vec2(x, y);\n"\
"			vec2 o = g + 0.5 - f + (vec2(FPA_Hash(vec3(i + g, 7.)), FPA_Hash(vec3(i + g, 11.))) - 0.5) * vec2(0.36, 0.44);\n"\
"			float r = 0.8 + 0.4 * FPA_Hash(vec3(i + g, 13.));\n"\
"			float v = max(r - dot(o * o, vec2(1.25, 0.8)) / 0.95, 0.);\n"\
"			v *= v * v;\n"\
"			s += v;\n"\
"			to += v * o;\n"\
"		}\n"\
"	return vec3(pow(s, 1. / 3.), to / (s + 0.02));\n"\
"}\n"\
"\n"\
"// x how much cloud, y its shading: gray below where it is thick, lit on the\n"\
"// sun's side; sd the way to the sun, px cells a sky pixel\n"\
"vec2 FPA_ScaleCloud(vec2 p, vec2 sd, float g, float px)\n"\
"{\n"\
"	float thin = smoothstep(0.02, 0.2, g), k = FPA_Keep(px);\n"\
"	vec2 far = vec2(0.73 * g * thin, 0.86);	// the puffs' average, measured over the pattern\n"\
"	if (k <= 0. || thin <= 0.)\n"\
"		return far;\n"\
"	vec2 q = p + vec2(FPA_Noise(p * 0.22 + vec2(31., 0.)), FPA_Noise(p * 0.22 + vec2(0., 47.))) * 1.5;	// rows that wander\n"\
"	float rough = mix(0., FPA_Noise(p * 2.3 + 3.7) - 0.5, FPA_Keep(px * 2.3)) * 0.62 + mix(0., FPA_Noise(p * 5.1 + 7.1) - 0.5, FPA_Keep(px * 5.1)) * 0.42;\n"\
"	vec3 d = FPA_PuffsOf(q, FPA_PatA);\n"\
"	if (FPA_PatT > 0.)\n"\
"		d = mix(d, FPA_PuffsOf(q, FPA_PatB), FPA_PatT);\n"\
"	float m = d.x + rough * 0.5 - (1.08 - 0.43 * g);	// as much cloud as the field asks: 0.73 g of it\n"\
"	float body = smoothstep(-0.1, 0.34, m) * thin;\n"\
"	float shade = clamp(0.95 - 0.44 * smoothstep(0.05, 0.6, m) - 0.5 * dot(d.yz, sd) + rough * 0.45, 0.5, 1.12);\n"\
"	return mix(far, vec2(body, shade), k);\n"\
"}\n"\
"// the distance to the nearest of points scattered one a cell: puffs and cells\n"\
"float FPA_CellsOf(vec2 p, vec2 cells)\n"\
"{\n"\
"	p += vec2(FPA_Noise(p * 0.7), FPA_Noise(p * 0.7 + 5.2)) * 0.8 - 0.4;\n"\
"	vec2 i = floor(p) + cells, f = fract(p);\n"\
"	float d = 8.;\n"\
"	for (int y = -1; y <= 1; y++)\n"\
"		for (int x = -1; x <= 1; x++)\n"\
"		{\n"\
"			vec2 g = vec2(x, y);\n"\
"			vec2 o = vec2(FPA_Hash(vec3(i + g, 7.)), FPA_Hash(vec3(i + g, 11.))) * 0.8 + 0.1;\n"\
"			d = min(d, length(g + o - f) / (0.75 + 0.5 * FPA_Hash(vec3(i + g, 13.))));\n"\
"		}\n"\
"	return d;\n"\
"}\n"\
"float FPA_Cells(vec2 p)\n"\
"{\n"\
"	float d = FPA_CellsOf(p, FPA_PatA);\n"\
"	return FPA_PatT > 0. ? mix(d, FPA_CellsOf(p, FPA_PatB), FPA_PatT) : d;\n"\
"}\n"\
"\n"\
"// Where the clouds are (gl_rlight.c FPA_PlaceClouds): over each place round the\n"\
"// town, how much of the sky each kind covers: cumulus, stratocumulus,\n"\
"// nimbostratus, altocumulus; altostratus, cirrus, cirrostratus, cirrocumulus\n"\
"layout(binding=21) uniform sampler2DArray FPACloudMap;\n"\
"float FPA_ReachHeight(float dz, float z);\n"\
"vec2 FPA_PlaceOf(vec2 m)	// meters east and north of the town\n"\
"{\n"\
"	return clamp(m / 256000. + 0.5, 0.5 / 64., 1. - 0.5 / 64.);\n"\
"}\n"\
"vec4 FPA_PlaceA(vec2 m)\n"\
"{\n"\
"	return textureLod(FPACloudMap, vec3(FPA_PlaceOf(m), 0.), 0.);\n"\
"}\n"\
"vec4 FPA_PlaceB(vec2 m)\n"\
"{\n"\
"	return textureLod(FPACloudMap, vec3(FPA_PlaceOf(m), 1.), 0.);\n"\
"}\n"\
"// a color of the open sky under so much gray cloud (0-1)\n"\
"vec3 FPA_Under(vec3 c, float gray)\n"\
"{\n"\
"	return mix(c, dot(c, vec3(0.333)) * vec3(1., 1., 1.04) * (1. - 0.6 * FPAWeather.w), gray * 0.95);\n"\
"}\n"\
"float FPA_GrayHere = 0.;	// how gray the sky is where the cloud in hand stands\n"\
"vec3 FPA_HazeHere = vec3(0.);	// the air far off this way, which all that is far fades into\n"\
"vec3 FPA_RainVeil()	// the air full of rain or snow under a low gray sheet\n"\
"{\n"\
"	return FPA_Under(mix(FPAClearHorizon.rgb, FPAClearZenith.rgb, 0.4), 1.) * 0.72;\n"\
"}\n"\
"vec3 FPA_Haze(vec3 d)\n"\
"{\n"\
"	// taken from a wide stretch of the country that way, so one shower makes no stripe\n"\
"	vec2 m = d.xy / max(length(d.xy), 1e-3) * 24000., side = vec2(-m.y, m.x) * 0.35;\n"\
"	vec4 a = vec4(0.), b = vec4(0.);\n"\
"	for (int i = 1; i < 5; i++)\n"\
"		for (int j = -1; j < 2; j++)\n"\
"		{\n"\
"			a += FPA_PlaceA((m + side * float(j)) * float(i)) / 12.;\n"\
"			b += FPA_PlaceB((m + side * float(j)) * float(i)) / 12.;\n"\
"		}\n"\
"	return mix(FPA_Under(FPAClearHorizon.rgb, 1. - (1. - 0.9 * a.y) * (1. - 0.8 * b.x) * (1. - max(FPACloudsA.z, FPACloudsB.x))), FPA_RainVeil(), a.z);\n"\
"}\n"\
"// so much of a cloud's own color is left through the air, t meters off\n"\
"float FPA_Clearness(float t)\n"\
"{\n"\
"	return exp(-t / 70000.);\n"\
"}\n"\
"\n"\
"// the sun's light on a cloud layer, by the sun's height (FPASun.z) over the\n"\
"// layer's own horizon (dip: higher clouds stay lit after sunset): white high\n"\
"// up, gold low, orange and pink at the horizon; rgb, and how lit (0-1)\n"\
"vec4 FPA_CloudSun(float dip)\n"\
"{\n"\
"	float z = FPASun.z + dip;\n"\
"	vec3 c = mix(vec3(0.95, 0.42, 0.45), vec3(1., 0.52, 0.3), smoothstep(-0.03, 0.02, z));\n"\
"	c = mix(c, vec3(1., 0.78, 0.5), smoothstep(0.02, 0.1, z));\n"\
"	c = mix(c, vec3(1., 0.97, 0.92), smoothstep(0.1, 0.3, z));\n"\
"	return vec4(c, smoothstep(-0.03, 0.02, z) * (1. - 0.6 * FPA_GrayHere * smoothstep(0., 0.3, FPASun.z)));\n"\
"}\n"\
"\n"\
"// what brings a cloud's brightest down under white, their shading kept: only\n"\
"// the sun is white\n"\
"float FPA_UnderWhite(float m)\n"\
"{\n"\
"	return m > 0.5 ? (0.5 + 0.38 * (1. - exp(-(m - 0.5) / 0.5))) / m : 1.;\n"\
"}\n"\
"\n"\
"// one layer's color: the open sky's light, and the sun's by how lit it is,\n"\
"// shaded on the side away from the sun (shade) and darker where it is thick\n"\
"vec3 FPA_CloudColor(vec4 sun, float shade, float dark, float cs)\n"\
"{\n"\
"	vec3 amb = FPA_Under(mix(FPAClearHorizon.rgb, FPAClearZenith.rgb, 0.5), FPA_GrayHere);\n"\
"	amb = mix(vec3(dot(amb, vec3(0.333))), amb, 0.3);\n"\
"	vec3 c = amb * 0.75 + sun.rgb * 0.8 * sun.a * shade * (1. - dark);\n"\
"	c += sun.rgb * pow(max(cs, 0.), 6.) * 0.35 * sun.a;\n"\
"	c += FPAMoonColor.rgb * 3.;\n"\
"	c *= (1. - dark) * (1. - 0.4 * FPAWeather.w);\n"\
"	return c * FPA_UnderWhite(max(c.r, max(c.g, c.b)));\n"\
"}\n"\
"\n"\
"// how much a density covers at a given cover (0 none, 1 all)\n"\
"float FPA_Cover(float n, float cover, float soft)\n"\
"{\n"\
"	float t = mix(0.9, 0.12, cover);\n"\
"	return smoothstep(t, t + soft, n);\n"\
"}\n"\
"\n"\
"// The clouds, in three layers each drifting with the wind at its height (low\n"\
"// with the wind a few hundred meters up, high with the upper wind, middle\n"\
"// between), in the sky's own coarse pixels, each as thick as the map has it where\n"\
"// it is seen; the most there is of each kind anywhere on the\n"\
"// sky: FPACloudsA (cumulus, stratocumulus, stratus, nimbostratus), FPACloudsB\n"\
"// (cumulonimbus, altocumulus, altostratus, cirrus), FPACloudsC\n"\
"// (cirrostratus, cirrocumulus); FPAClouds.xy the upper wind's direction\n"\
"vec3 FPA_PixR = vec3(0.), FPA_PixU = vec3(0.);	// a sky pixel's step right and up, from the picture's main()\n"\
"// how far one sky pixel reaches on a flat layer's plane (d.xy / (d.z + k))\n"\
"float FPA_LayerPixel(vec3 d, float k)\n"\
"{\n"\
"	vec2 a = d.xy / (d.z + k);\n"\
"	vec3 r = d + FPA_PixR, u = d + FPA_PixU;\n"\
"	return max(length(r.xy / (max(r.z, 0.) + k) - a), length(u.xy / (max(u.z, 0.) + k) - a));\n"\
"}\n"\
"\n"\
"// the sun through the clouds (DESIGN.md, the sun's disc): how thick all the\n"\
"// cloud on the way is (its optical depth: 1 lets a third of the straight light\n"\
"// through, 3 a twentieth), and how blurred the sun is by it (altostratus shows\n"\
"// it as through ground glass, says the WMO)\n"\
"float FPA_Thick = 0., FPA_Behind = 1.;\n"\
"float FPA_SunAngle = 180.;	// how far the sun is from here, degrees\n"\
"vec3 FPA_GlowColor = vec3(0.);\n"\
"// a cloud's color with the sun's light coming through it from behind (tau its\n"\
"// thickness here): a cloud sends light on nearly straight, so near the sun a\n"\
"// thin cloud or a thick one's edge shines, and a thick middle stays dark\n"\
"vec3 FPA_Lit(vec3 c, float tau)\n"\
"{\n"\
"	float near = 0.75 * exp(-max(FPA_SunAngle - 2., 0.) / 3.) + 0.3 * exp(-FPA_SunAngle / 11.);\n"\
"	return mix(c, max(c, FPA_GlowColor), clamp(near * tau * exp(1. - tau), 0., 1.));\n"\
"}\n"\
"vec3 FPA_Cumulus(vec3 col, vec3 d);\n"\
"vec3 FPA_BehindRain(vec3 col);\n"\
"float FPA_PastRain(float t);\n"\
"vec3 FPA_Clouds(vec3 col, vec3 d, float h, float cs)\n"\
"{\n"\
"	vec2 sd = length(FPASun.xy) > 1e-3 ? normalize(FPASun.xy) : vec2(1., 0.);\n"\
"	vec2 w = length(FPAClouds.xy) > 1e-3 ? normalize(FPAClouds.xy) : vec2(1., 0.);\n"\
"	// where this way meets each layer's height\n"\
"	float thigh = FPA_ReachHeight(h, 9000.), tmid = FPA_ReachHeight(h, 4000.), tlow = FPA_ReachHeight(h, 1500.);\n"\
"	vec4 mid = FPA_PlaceA(d.xy * tmid), midb = FPA_PlaceB(d.xy * tmid), high = FPA_PlaceB(d.xy * thigh), lows = FPA_PlaceA(d.xy * tlow);\n"\
"	FPA_GrayHere = 0.;\n"\
"	FPA_HazeHere = FPA_Haze(d);\n"\
"\n"\
"	// high: cirrus streaks along the upper wind, a milky cirrostratus veil\n"\
"	// with its 22-degree halo, fine cirrocumulus grains\n"\
"	if (high.y + high.z + high.w > 0.01)\n"\
"	{\n"\
"		// about 9 km up: six times as far as the low clouds, so its shapes look\n"\
"		// small and fine, and it drifts slowly across the sky\n"\
"		vec2 uv = d.xy / (h + 0.08) * 4. - FPACloudPos.zw * 0.0000147;\n"\
"		FPA_Pattern(2, d.xy / (h + 0.08) * (4. / 0.0000147));\n"\
"		vec4 sun = FPA_CloudSun(0.06);\n"\
"		vec3 c = FPA_CloudColor(sun, 1., 0., cs);\n"\
"		float a = 0., px = FPA_LayerPixel(d, 0.08) * 4., tau = 0.;\n"\
"		if (high.y > 0.01)\n"\
"		{\n"\
"			vec2 q = vec2(dot(uv, w), dot(uv, vec2(-w.y, w.x)));\n"\
"			// short curved fibrous wisps (mares' tails) in scattered patches,\n"\
"			// combed out along the upper wind\n"\
"			float patchy = smoothstep(0.4, 0.62, FPA_Fbm(uv * 0.3 + 3., px * 0.3) + high.y * 0.4 - 0.15);\n"\
"			vec2 r = q * 1.6;\n"\
"			r.y += 1.5 * FPA_Fbm(r * 0.35 + 7., px * 0.56);\n"\
"			float fib = FPA_Fbm(vec2(r.x * 0.9, r.y * 3.5), px * 5.6);\n"\
"			float n = FPA_Fbm(r * 0.8, px * 1.3) * 0.6 + fib * 0.4;\n"\
"			a = max(a, FPA_Cover(n, high.y * 0.85, 0.25) * patchy * 0.75);\n"\
"		}\n"\
"		if (high.z > 0.01)\n"\
"			a = max(a, high.z * 0.35 * (0.8 + 0.2 * FPA_Fbm(uv * 0.7, px * 0.7)));\n"\
"		if (high.w > 0.01)\n"\
"		{\n"\
"			vec2 q = vec2(dot(uv, w), dot(uv, vec2(-w.y, w.x)));\n"\
"			float g = clamp(FPA_Fbm(uv * 0.5, px * 0.5) * 1.6 - 1.05 + high.w, 0., 1.);\n"\
"			vec2 sc = FPA_ScaleCloud(q * vec2(18., 22.) + vec2(0., 0.9 * sin(q.x * 4.5)), vec2(dot(sd, w), dot(sd, vec2(-w.y, w.x))), g, px * 22.);	// grains under a degree (WMO)\n"\
"			a = max(a, sc.x * 0.7);\n"\
"		}\n"\
"		a = mix(min(high.y * 0.5 + high.z * 0.35 + high.w * 0.4, 1.), a, smoothstep(0.03, 0.3, h));\n"\
"		// thin ice cloud: the sun shows clear through it\n"\
"		tau = 1.3 * a;\n"\
"		FPA_Thick += tau;\n"\
"		c = FPA_Lit(mix(c, col, 0.2), tau);\n"\
"		col = mix(col, mix(FPA_HazeHere, c, FPA_Clearness(thigh * 0.4)), a * 0.85);\n"\
"		float ang = acos(clamp(cs, -1., 1.));\n"\
"		// the 22-degree halo: faint, a thin reddish inner edge fading out into\n"\
"		// the veil, broken where the veil thins; only in a thick enough veil\n"\
"		float r = ang - 0.384;\n"\
"		float ring = r < 0. ? exp(-r * r / 0.000036) : exp(-r / 0.03);\n"\
"		vec3 tint = mix(vec3(1., 0.78, 0.62), vec3(0.95, 0.95, 1.), smoothstep(0., 0.03, r));\n"\
"		float broken = smoothstep(0.35, 0.75, FPA_Fbm(uv * 0.6 + 11., px * 0.6));\n"\
"		col += tint * ring * broken * smoothstep(0.3, 0.9, high.z) * 0.045 * sun.a;\n"\
"	}\n"\
"\n"\
"	// middle: altocumulus in rows of small puffs (a mackerel sky), and the\n"\
"	// gray altostratus veil\n"\
"	if (mid.w + midb.x > 0.01)\n"\
"	{\n"\
"		FPA_GrayHere = midb.x;\n"\
"		vec2 uv = d.xy / (h + 0.1) * 2.2 - (FPACloudPos.xy + FPACloudPos.zw) * 0.5 * 0.000021;	// about 4 km up\n"\
"		FPA_Pattern(1, d.xy / (h + 0.1) * (2.2 / 0.000021));\n"\
"		vec4 sun = FPA_CloudSun(0.035);\n"\
"		float a = 0., shade = 1., dark = 0., px = FPA_LayerPixel(d, 0.1) * 2.2, tau = 0.;\n"\
"		if (midb.x > 0.01)\n"\
"		{\n"\
"			float n = FPA_Fbm(uv * 0.5, px * 0.5);\n"\
"			// ragged where it thins out: the edge of the sheet\n"\
"			float as = mix(midb.x, smoothstep(0.25, 0.75, midb.x + (n - 0.5) * 4.8 * midb.x * (1. - midb.x)), 0.6);\n"\
"			a = min(as * 1.3, 1.) * (0.85 + 0.15 * n);\n"\
"			tau = as * (1.5 + 5. * as) * (0.5 + n);\n"\
"			dark = 0.4 * as;\n"\
"		}\n"\
"		if (mid.w > 0.01)\n"\
"		{\n"\
"			vec2 q = vec2(dot(uv, w), dot(uv, vec2(-w.y, w.x)));\n"\
"			// in wavy rows across the wind, closing up where the field is thick\n"\
"			float g = clamp(FPA_Fbm(uv * 0.3, px * 0.3) * 1.6 - 1.05 + mid.w, 0., 1.);\n"\
"			vec2 sc = FPA_ScaleCloud(q * vec2(8., 10.) + vec2(0., 0.5 * sin(q.x * 1.3)), vec2(dot(sd, w), dot(sd, vec2(-w.y, w.x))), g, px * 10.);\n"\
"			tau += 6. * sc.x * sc.x;\n"\
"			shade = mix(shade, sc.y, sc.x);\n"\
"			a = max(a, sc.x * 0.95);\n"\
"		}\n"\
"		a = mix(max(min(midb.x * 1.3, 1.), mid.w * 0.6), a, smoothstep(0.02, 0.15, h));\n"\
"		FPA_Thick += tau;\n"\
"		col = mix(col, FPA_Lit(mix(FPA_HazeHere, FPA_CloudColor(sun, shade, dark, cs), FPA_Clearness(tmid)), tau), a);\n"\
"	}\n"\
"\n"\
"	// cumulus, stratocumulus and storms, as volumes (the sky picture's compute shader)\n"\
"	col = FPA_Cumulus(col, d);\n"\
"\n"\
"	// low: flat gray stratus, dark\n"\
"	// nimbostratus with ragged scud, and the cumulonimbus's dark base\n"\
"	float far = lows.y * smoothstep(28000., 48000., tlow);	// stratocumulus past where its lumps are drawn\n"\
"	if (FPACloudsA.z + lows.z + FPACloudsB.x + far > 0.01)\n"\
"	{\n"\
"		FPA_GrayHere = 1. - (1. - FPA_PlaceB(d.xy * tlow).x) * (1. - max(max(FPACloudsA.z, lows.z), max(FPACloudsB.x, far)));\n"\
"		vec2 uv = d.xy / (h + 0.12) * 1.2 - FPACloudPos.xy * 0.000032;	// about 1.5 km up\n"\
"		FPA_Pattern(0, d.xy / (h + 0.12) * (1.2 / 0.000032));\n"\
"		vec4 sun = FPA_CloudSun(0.015);\n"\
"		float a = 0., shade = 1., dark = 0., px = FPA_LayerPixel(d, 0.12) * 1.2, tau = 0.;\n"\
"		float big = FPA_Fbm(uv * 0.7, px * 0.7), puff = 1. - FPA_Cells(uv * 1.6);\n"\
"		float tosun = FPA_Fbm((uv + sd * 0.06) * 0.7, px * 0.7) * 0.5 + (1. - FPA_Cells((uv + sd * 0.06) * 1.6)) * 0.5;\n"\
"		float lump = big * 0.5 + puff * 0.5;\n"\
"		float lit = clamp(0.6 + (lump - tosun) * 6., 0.25, 1.2);\n"\
"		if (FPACloudsA.z > 0.01)		// stratus\n"\
"		{\n"\
"			float st = min(FPACloudsA.z * 1.4, 1.) * (0.9 + 0.1 * FPA_Fbm(uv * 0.3, px * 0.3));\n"\
"			a = max(a, st);\n"\
"			tau += 6. * st * st;\n"\
"			dark = max(dark, 0.45 * st);\n"\
"		}\n"\
"		if (far > 0.01)\n"\
"		{\n"\
"			a = max(a, far);\n"\
"			tau += 4. * far;\n"\
"			dark = max(dark, 0.35 * far);\n"\
"		}\n"\
"		if (lows.z > 0.01)		// nimbostratus, scud racing under it\n"\
"		{\n"\
"			float scud = FPA_Fbm(uv * 1.5 - FPACloudPos.xy * 0.00004, px * 1.5);	// scud lower and faster\n"\
"			float ns = mix(lows.z, smoothstep(0.2, 0.7, lows.z + (big - 0.5) * 4. * lows.z * (1. - lows.z)), 0.6);\n"\
"			ns = min(ns * 1.4, 1.);\n"\
"			a = max(a, ns);\n"\
"			tau += 30. * ns * ns;	// it blots out the sun (WMO)\n"\
"			dark = max(dark, (0.55 + 0.15 * smoothstep(0.5, 0.75, scud)) * ns);\n"\
"		}\n"\
"		if (FPACloudsB.x > 0.01)		// cumulonimbus's base\n"\
"		{\n"\
"			float cb = smoothstep(0.3, 0.6, big + FPACloudsB.x - 0.5);\n"\
"			a = max(a, cb);\n"\
"			tau += 40. * cb;\n"\
"			dark = max(dark, (0.7 + 0.1 * puff) * cb);\n"\
"		}\n"\
"		a = mix(max(max(max(FPACloudsA.z, min(lows.z * 1.4, 1.)), FPACloudsB.x), far), a, smoothstep(0.02, 0.15, h));\n"\
"		FPA_Thick += tau;\n"\
"		col = mix(col, FPA_Lit(mix(FPA_HazeHere, FPA_CloudColor(sun, shade, dark, cs), FPA_Clearness(tlow)), tau), a * FPA_PastRain(tlow));\n"\
"	}\n"\
"\n"\
"	// the rain or snow falling from the low gray sheet: a dim veil under it, from\n"\
"	// where it falls, so clear air this side of it stays clear\n"\
"	if (FPACloudsA.w > 0.01)\n"\
"	{\n"\
"		float most = min(FPA_ReachHeight(h, 1200.), 80000.), wet = 0., wetfar = 0.;\n"\
"		for (int i = 0; i < 8; i++)\n"\
"		{\n"\
"			float t = (float(i) + 0.5) / 8.;\n"\
"			float m = FPA_PlaceA(d.xy * most * t * t).z * 2. * t / 8. * most / 18000.;\n"\
"			wet += m;\n"\
"			wetfar += m * t * t * most;\n"\
"		}\n"\
"		if (wet > 0.01)\n"\
"		{\n"\
"			col = mix(mix(FPA_HazeHere, FPA_RainVeil(), FPA_Clearness(wetfar / wet)), col, 1. - (1. - exp(-wet)) * FPA_PastRain(wetfar / wet));\n"\
"			FPA_Thick += wet;\n"\
"		}\n"\
"	}\n"\
"\n"\
"	return FPA_BehindRain(col);\n"\
"}\n"\
FPA_UNREFRACT_FUNCS \
"#if !FPA_SUNPASS\n"\
"layout(std430, binding=6) restrict readonly buffer FPASunBuffer { float FPASunThrough; };\n"\
"vec3 FPA_SkyColor(vec3 dir)\n"\
"{\n"\
"	vec3 d = normalize(vec3(dir.xy, dir.z / 3.)); // the layer shader flattens the sphere\n"\
"	float h = d.z;\n"\
"	vec3 dt = FPA_Unrefract(d), st = FPA_Unrefract(FPASun.xyz), mt = FPA_Unrefract(FPAMoon.xyz);	// where they truly point\n"\
"	// the open sky, whatever clouds are drawn over it; far off, the air under them\n"\
"	vec3 col = FPA_Haze(d);\n"\
"	col = h < 0. ? col * (1. + h) : mix(col, FPAClearZenith.rgb, sqrt(clamp(h, 0., 1.)));\n"\
"\n"\
"	// the Milky Way: the stars too faint to see one by one (the rest are drawn over\n"\
"	// this picture: the sky layers shader), a band round the sky, widest and brightest\n"\
"	// toward the Archer (Sagittarius) and in the Swan (Cygnus), split by dark dust from\n"\
"	// the Swan down; gone in moonlight or twilight, as in life\n"\
"	float milky = smoothstep(5.2, 6.3, FPANightB.y);\n"\
"	if (h > 0. && milky > 0.)\n"\
"	{\n"\
"		const vec3 P = vec3(0., 0.6884, 0.7254);	// the pole, 46.5 degrees up in the north\n"\
"		vec3 e = vec3(dot(dt, FPANight.xyz), dot(dt, cross(P, FPANight.xyz)), dot(dt, P));\n"\
"		// along the band and off it, degrees (the IAU's galactic pole and center)\n"\
"		vec3 g = vec3(dot(e, vec3(-0.054876, -0.873437, -0.483835)), dot(e, vec3(0.494109, -0.444830, 0.746982)), dot(e, vec3(-0.867666, -0.198076, 0.455984)));\n"\
"		float l = degrees(atan(g.y, g.x)), b = degrees(asin(clamp(g.z, -1., 1.)));\n"\
"		float heart = exp(-l * l / 900.), swan = exp(-(l - 78.) * (l - 78.) / 120.);\n"\
"		vec3 q = g * 9.;\n"\
"		float n = FPA_Fbm(q.xy + q.z * 1.7, 0.02), m = FPA_Fbm(q.yz * 2.3 + q.x * 1.3 + 5., 0.05);\n"\
"		float wide = 6. + 6. * heart + 5. * (n - 0.5);\n"\
"		float band = exp(-b * b / (wide * wide)) * (0.4 + 0.6 * heart + 0.35 * swan) * (0.55 + 0.9 * m);\n"\
"		// the dust: from the Swan, along the middle, to the Archer\n"\
"		float off = b - 1. - 5. * (n - 0.5) - 3. * smoothstep(40., 10., l);\n"\
"		band *= 1. - 0.7 * exp(-off * off / 7.) * smoothstep(-25., 0., l) * (1. - smoothstep(70., 95., l));\n"\
"		float air = 1. / max(h + 0.15 * pow(max(degrees(asin(h)) + 3.885, 0.1), -1.253), 0.02);	// how much air it shines through\n"\
"		col += vec3(0.085, 0.086, 0.095) * band * milky * pow(10., -0.1 * (air - 1.));\n"\
"	}\n"\
"	// the moon, lit by its phase on the side toward the sun; its dark side\n"\
"	// shows only at night, faintly (earthshine), never against the day sky, whose\n"\
"	// blue is all in front of it: by day the moon only adds its light to that\n"\
"	const float R = 0.0262;	// 3 degrees across (user, 2026-12-25: 4.6, the sun's, too big, 2 too small); the real one's half a degree is two of our sky's pixels\n"\
"	float cm = dot(dt, mt), dark = 1. - smoothstep(-0.2, -0.05, FPASun.z);\n"\
"	// its light in the air round it by night: tight against it, then wide and faint\n"\
"	if (cm > 0.8 && FPANightB.w * dark > 0.)\n"\
"	{\n"\
"		float am = degrees(acos(min(cm, 1.)));\n"\
"		col += vec3(0.86, 0.9, 1.) * (0.3 * exp(-max(am - 1.5, 0.) / 0.8) + 0.1 * exp(-am / 5.)) * sqrt(FPANightB.w) * dark;\n"\
"	}\n"\
"	if (cm > 0.9995 && h > -0.03)\n"\
"	{\n"\
"		vec3 tosun = st - mt * dot(st, mt);\n"\
"		vec3 right = dot(tosun, tosun) > 1e-6 ? normalize(tosun) : normalize(cross(mt, vec3(0., 0., 1.)));\n"\
"		vec3 up = cross(right, mt);\n"\
"		vec2 q = vec2(dot(dt, right), dot(dt, up)) / R;\n"\
"		float rim = sqrt(max(0., 1. - q.y * q.y)), edge = cos(6.2831853 * FPAMoon.w) * rim;\n"\
"		// a crescent thinner than a sky pixel is drawn one wide and as much fainter,\n"\
"		// an unbroken curve, not the odd pixel it happens to cross\n"\
"		float px = max(1.4 * max(length(FPA_PixR), length(FPA_PixU)) / R, 1e-4);\n"\
"		float lit = clamp((q.x - min(edge, rim - px)) * 1.4 / px + 0.5, 0., 1.);	// by how much of a pixel is, so its edge never jumps\n"\
"		// its light falls off toward the shadow side, as on any rough ball lit from\n"\
"		// one side, and is even to the edge when full (Lommel and Seeliger's law); a\n"\
"		// crescent of a few pixels keeps its whole light\n"\
"		float turn = 6.2831853 * FPAMoon.w, z = sqrt(max(0., 1. - dot(q, q))), sunny = max(0., q.x * abs(sin(turn)) - z * cos(turn));\n"\
"		float shade = mix(1., min(1., 5. * sunny / max(sunny + z, 1e-3)), smoothstep(1., 3., (rim - edge) / px));\n"\
"		float round_ = clamp((1. - length(q)) * 1.4 / px + 0.5, 0., 1.);	// its edge by how much of a pixel it fills\n"\
"		// lost in the sun's light when near it: never seen within 7 degrees even after\n"\
"		// sunset (Danjon's limit), and by day not before it stands well clear\n"\
"		float day = smoothstep(-0.12, 0.05, FPASun.z);\n"\
"		float seen = clamp((rim - edge) / px, 0., 1.) * smoothstep(mix(7., 20., day), mix(14., 45., day), degrees(acos(clamp(dot(st, mt), -1., 1.))));\n"\
"		vec2 g = floor(q * 6.) / 6.;\n"\
"		FPA_Behind = 1. - round_;	// no star shows through it\n"\
"		col = mix(col, max(col, vec3(0.03, 0.036, 0.05)), dark * round_);\n"\
"		if (lit > 0.)\n"\
"		{\n"\
"			// by night the brightest thing in the sky, its seas a little darker, orange low down\n"\
"			vec3 face = mix(vec3(1.02, 1., 0.93) * mix(vec3(1.), vec3(0.95, 0.66, 0.4), exp(-max(h, 0.) * 14.)), vec3(0.84, 0.83, 0.76), day);\n"\
"			// its seas where they are, north up toward the pole: on the left the Ocean\n"\
"			// of Storms, the Sea of Rains above, Clouds and Moisture below; on the right\n"\
"			// Serenity, Tranquility, Fertility, and Crises by itself near the edge\n"\
"			vec3 west = normalize(cross(mt, vec3(0., 0.6884, 0.7254)));\n"\
"			vec2 m = vec2(dot(dt, west), dot(dt, cross(west, mt))) / R;\n"\
"			const vec4 SEAS[9] = vec4[9](vec4(-0.23, 0.54, 0.3, 0.26), vec4(-0.76, 0.3, 0.2, 0.34), vec4(-0.62, -0.02, 0.24, 0.24), vec4(-0.27, -0.36, 0.23, 0.19), vec4(-0.57, -0.41, 0.12, 0.12),\n"\
"				vec4(0.26, 0.47, 0.17, 0.17), vec4(0.5, 0.14, 0.23, 0.19), vec4(0.74, -0.12, 0.13, 0.2), vec4(0.82, 0.29, 0.09, 0.12));\n"\
"			float sea = 0.;\n"\
"			for (int i = 0; i < 9; i++)\n"\
"				sea = max(sea, smoothstep(1.35, 0.75, length((m - SEAS[i].xy) / SEAS[i].zw)));\n"\
"			face *= (1. - 0.24 * sea) * (0.94 + 0.08 * FPA_Noise(g * 2.5 + 7.));\n"\
"			col = mix(col, mix(mix(col, face, shade), col + (1. - col) * face * shade * 0.52, day), seen * lit * round_);\n"\
"		}\n"\
"	}\n"\
"\n"\
"	// the sun (DESIGN.md \"The sun's disc\"): a disc 4.6 degrees across, the\n"\
"	// moon's size, warm and brightest high up, deep orange and dimmer low down; crisp\n"\
"	// low down, melting into its own glare high up, where it can't be looked at\n"\
"	float cs = dot(d, FPASun.xyz);\n"\
"	float low = smoothstep(0., 0.34, FPASun.z);	// 0 on the horizon, 1 from 20 degrees up\n"\
"	vec3 suncol = mix(vec3(1., 0.4, 0.1), vec3(1., 0.95, 0.8), low);\n"\
"	float sa = degrees(acos(clamp(dot(dt, st), -1., 1.)));\n"\
"	float up = step(-0.1, FPASun.z);\n"\
"	FPA_SunAngle = sa;\n"\
"	FPA_GlowColor = mix(vec3(1., 0.6, 0.28), vec3(0.98, 0.94, 0.82), low) * smoothstep(-0.1, 0., FPASun.z);\n"\
"\n"\
"	// the disc, far behind every cloud: they are drawn over it, as over the blue\n"\
"	// (user, 2026-12-22); blurred as if by ground glass where altostratus veils it\n"\
"	float rim = sa / 2.3, soft = mix(mix(0.04, 0.5, low), 1.3, smoothstep(0.05, 0.5, FPA_PlaceB(FPASun.xy * FPA_ReachHeight(max(FPASun.z, 0.), 4000.)).x));\n"\
"	vec3 disc = mix(suncol, suncol * vec3(1., 0.8, 0.65), rim * rim) * mix(0.85, 1.5, low);\n"\
"	float ondisc = (1. - smoothstep(2.3 - soft, 2.3 + soft, sa)) * up;\n"\
"	col = mix(col, min(disc, 1.), ondisc);\n"\
"	if (h > 0.)\n"\
"		col = FPA_Clouds(col, d, h, cs);\n"\
"	else\n"\
"	{\n"\
"		// past the edge of the land: the rain that stands on the horizon goes on down\n"\
"		FPA_HazeHere = FPA_Haze(d);\n"\
"		col = FPA_Cumulus(col, d);\n"\
"	}\n"\
"	// even a white cloud is far dimmer than the sun behind it: thin ones are grayer on\n"\
"	// the disc; thick ones near it too, easing off around it (no outline through them),\n"\
"	// and not where the sky hides the sun anyway\n"\
"	float thick = smoothstep(1.4, 3.5, FPA_Thick);\n"\
"	float against = mix(ondisc * (1. - exp(-1.5 * FPA_Thick)), exp(-max(sa - 2.5, 0.) / 2.5) * up * smoothstep(0., 0.3, FPASunThrough), thick);\n"\
"	col *= 1. - 0.22 * against;\n"\
"\n"\
"	// its glare is in the eye, so it lies over the clouds too, by how much of the sun\n"\
"	// gets through them (FPASunThrough): bright and tight round the disc, weaker on a\n"\
"	// cloud in front of it, then warm and wide, along the horizon when the sun is low\n"\
"	float de = degrees(asin(clamp(d.z, -1., 1.)) - asin(clamp(FPASun.z, -1., 1.)));\n"\
"	float sh = sqrt(sa * sa + mix(3., 0., low) * de * de);\n"\
"	float glare = 0.6 * exp(-max(sa - 2., 0.) / 1.6) + mix(0.1, 0.4, low) * exp(-sh / mix(3., 7., low));\n"\
"	col = mix(col, max(col, mix(vec3(1., 0.45, 0.15), vec3(1., 0.93, 0.72), low)), min(glare, 1.) * up * FPASunThrough * (1. - against));\n"\
"	return col + vec3(0.75, 0.8, 1.) * FPASunColor.w * 0.9;\n"\
"}\n"\
"#endif\n"\

////////////////////////////////////////////////////////////////

#define DRAW_ELEMENTS_INDIRECT_COMMAND \
"struct DrawElementsIndirectCommand\n"\
"{\n"\
"	uint	count;\n"\
"	uint	instanceCount;\n"\
"	uint	firstIndex;\n"\
"	uint	baseVertex;\n"\
"	uint	baseInstance;\n"\
"};\n"\

////////////////////////////////////////////////////////////////

#define WORLD_DRAW_BUFFER \
DRAW_ELEMENTS_INDIRECT_COMMAND \
"\n"\
"layout(std430, binding=1) buffer DrawIndirectBuffer\n"\
"{\n"\
"	DrawElementsIndirectCommand cmds[];\n"\
"};\n"\

////////////////////////////////////////////////////////////////

#define WORLD_CALLDATA_BUFFER \
"struct Call\n"\
"{\n"\
"	uint	flags;\n"\
"	float	wateralpha;\n"\
"#if BINDLESS\n"\
"	uvec2	txhandle;\n"\
"	uvec2	fbhandle;\n"\
"#else\n"\
"	int		baseinstance;\n"\
"	int		padding;\n"\
"#endif // BINDLESS\n"\
"};\n"\
"const uint\n"\
"	CF_USE_POLYGON_OFFSET = 1u,\n"\
"	CF_USE_FULLBRIGHT = 2u,\n"\
"	CF_NOLIGHTMAP = 4u\n"\
";\n"\
"\n"\
"layout(std430, binding=1) restrict readonly buffer CallBuffer\n"\
"{\n"\
"	Call call_data[];\n"\
"};\n"\
"\n"\
"#if BINDLESS\n"\
"	#define GET_INSTANCE_ID(call) (gl_BaseInstanceARB + gl_InstanceID)\n"\
"#else\n"\
"	#define GET_INSTANCE_ID(call) (call.baseinstance + gl_InstanceID)\n"\
"#endif\n"\

////////////////////////////////////////////////////////////////

#define WORLD_INSTANCEDATA_BUFFER \
"struct Instance\n"\
"{\n"\
"	vec4	mat[3];\n"\
"	float	alpha;\n"\
"};\n"\
"\n"\
"layout(std430, binding=2) restrict readonly buffer InstanceBuffer\n"\
"{\n"\
"	Instance instance_data[];\n"\
"};\n"\
"\n"\
"vec3 Transform(vec3 p, Instance instance)\n"\
"{\n"\
"	mat4x3 world = transpose(mat3x4(instance.mat[0], instance.mat[1], instance.mat[2]));\n"\
"	return mat3(world[0], world[1], world[2]) * p + world[3];\n"\
"}\n"\
"\n"\

////////////////////////////////////////////////////////////////

#define WORLD_VERTEX_BUFFER \
"layout(location=0) in vec3 in_pos;\n"\
"layout(location=1) in vec4 in_uv;\n"\
"layout(location=2) in float in_lmofs;\n"\
"layout(location=3) in ivec4 in_styles;\n"\
"\n"\

////////////////////////////////////////////////////////////////

#define BINDLESS_VERTEX_HEADER \
"#if BINDLESS\n"\
"	#extension GL_ARB_shader_draw_parameters : require\n"\
"	#define DRAW_ID			gl_DrawIDARB\n"\
"#else\n"\
"	layout(location=0) uniform int DrawID;\n"\
"	#define DRAW_ID			DrawID\n"\
"#endif\n"\
"\n"\

////////////////////////////////////////////////////////////////

#define OIT_OUTPUT(output_name) \
"#define OUT_COLOR " QS_STRINGIFY (output_name) "\n"\
"#if OIT\n"\
"	vec4 OUT_COLOR;\n"\
"	layout(location=0) out vec4 out_accum;\n"\
"	layout(location=1) out float out_reveal;\n"\
"\n"\
"	vec3 GammaToLinear(vec3 v)\n"\
"	{\n"\
"#if " QS_STRINGIFY (LINEAR_SPACE_OIT) "\n"\
"		return v*v;\n"\
"#else\n"\
"		return v;\n"\
"#endif\n"\
"	}\n"\
"\n"\
"	void main_body();\n"\
"\n"\
"	void main()\n"\
"	{\n"\
"		main_body();\n"\
"		OUT_COLOR = clamp(OUT_COLOR, 0.0, 1.0);\n"\
"		vec4 color = vec4(GammaToLinear(OUT_COLOR.rgb), OUT_COLOR.a);\n"\
"		float z = 1./gl_FragCoord.w;\n"\
"#if " QS_STRINGIFY (LINEAR_SPACE_OIT) "\n"\
"		float weight = clamp(color.a * color.a * 0.03 / (1e-5 + pow(z/2e5, 2.0)), 1e-2, 3e3);\n"\
"#else\n"\
"		float weight = clamp(color.a * color.a * 0.03 / (1e-5 + pow(z/1e7, 1.0)), 1e-2, 3e3);\n"\
"#endif\n"\
"		out_accum = vec4(color.rgb, color.a * weight);\n"\
"		out_accum.rgb *= out_accum.a;\n"\
"		out_reveal = color.a;\n"\
"	}\n"\
"\n"\
"	#define main main_body\n"\
"#else\n"\
"	layout(location=0) out vec4 OUT_COLOR;\n"\
"#endif // OIT\n"\

////////////////////////////////////////////////////////////////
//
// World
//
////////////////////////////////////////////////////////////////

// fpa: the land's heights (fpa_land.c FPA_LandFrame), a texel for every corner of its squares:
// the height, how it slopes along x and y; FPALand.z: units a square, 0 where a map has none
// how tall the grass stands for the light's grid there, 0-1 (gl_rlight.c FPA_GrassGrows): lower
// toward its edge, and toward the edge of the grid before or after it
#define FPA_STANDS \
"float FPA_Stands(vec2 xy)\n"\
"{\n"\
"	vec2 a = min(xy - FPAGrid.xy, FPAGrid.xy + FPAGrid.w * vec2(FPAGridSize.xy) - xy), b = min(xy - FPAOther.xy, FPAOther.zw - xy);\n"\
"	vec2 e = smoothstep(2., 30., vec2(min(a.x, a.y), min(b.x, b.y)) / FPAGrid.w);\n"\
"	return e.x * mix(e.y, 1., FPAGround.y);\n"\
"}\n"\

// how much of the lying snow's height stands at xy. Where the farm's own land (fine: its box) lies
// past the light's grid none does (a house's floor may be there): it rises as the grass grows in.
// The wide land has all of it, near and far (fpa_far_vertex_shader), so nothing changes as the grid moves;
// and so has fine land that is only a window of it
#define FPA_SNOW_SHARE \
FPA_STANDS \
"float FPA_SnowShare(vec2 xy, vec4 fine)\n"\
"{\n"\
"	if (FPALand.w > 0.)\n"\
"		return 1.;\n"\
"	vec2 o = max(fine.xy - xy, xy - fine.zw);\n"\
"	return mix(FPA_Stands(xy), 1., smoothstep(0., 128., max(o.x, o.y)));\n"\
"}\n"\

// fine land that is a window of the wide land (fpa_land.c FPA_LandFollow) goes over into that toward its
// edge, unit by unit: whether the wide land shows there. FPALand.w: how far off its last is; 0: it is no window
// (with FPA_STANDS before it): and toward the edge of the light's grid, past which it would lie dark and without its snow
#define FPA_LAND_FADES \
"float FPA_LandOut(vec2 xy)\n"\
"{\n"\
"	return FPALand.w > 0. ? max(smoothstep(FPALand.w - 320., FPALand.w, distance(xy, EyePos.xy)), FPAGridSize.w == 3 ? 1. - smoothstep(0., 0.5, FPA_Stands(xy)) : 0.) : 0.;\n"\
"}\n"\
"bool FPA_LandGone(vec2 xy)\n"\
"{\n"\
"	vec3 q = fract(floor(xy).xyx * vec3(0.1031, 0.1030, 0.0973));\n"\
"	q += dot(q, q.yzx + 33.33);\n"\
"	return FPA_LandOut(xy) > fract((q.x + q.y) * q.z) * 0.998 + 0.001;\n"\
"}\n"\

#define FPA_LAND_READ \
"layout(binding=24) uniform sampler2D FPALandTex;\n"\
"vec4 FPA_Land(vec2 xy)	// smoothly read\n"\
"{\n"\
"	return textureLod(FPALandTex, ((xy - FPALand.xy) / FPALand.z + 0.5) / vec2(textureSize(FPALandTex, 0)), 0.);\n"\
"}\n"\
"float FPA_LandHigh(vec2 xy)	// as its triangles are drawn\n"\
"{\n"\
"	vec2 g = clamp((xy - FPALand.xy) / FPALand.z, vec2(0.), vec2(textureSize(FPALandTex, 0) - 1) - 0.001), f = fract(g);\n"\
"	ivec2 c = ivec2(g);\n"\
"	float a = texelFetch(FPALandTex, c, 0).r, b = texelFetch(FPALandTex, c + 1, 0).r;\n"\
"	float s = texelFetch(FPALandTex, c + (f.x > f.y ? ivec2(1, 0) : ivec2(0, 1)), 0).r;\n"\
"	return f.x > f.y ? a + f.x * (s - a) + f.y * (b - s) : a + f.y * (s - a) + f.x * (b - s);\n"\
"}\n"\
"// the ground at a point of a column whose ground is about that high: a floor over the land is not the land\n"\
"float FPA_GroundHigh(vec2 xy, float column)\n"\
"{\n"\
"	vec2 g = (xy - FPALand.xy) / FPALand.z;\n"\
"	if (FPALand.z == 0. || any(lessThan(g, vec2(0.))) || any(greaterThan(g, vec2(textureSize(FPALandTex, 0) - 1))))\n"\
"		return column;\n"\
"	float z = FPA_LandHigh(xy);\n"\
"	return abs(z - column) < 12. ? z : column;\n"\
"}\n"\

////////////////////////////////////////////////////////////////

static const char world_vertex_shader[] =
BINDLESS_VERTEX_HEADER
FRAMEDATA_BUFFER
LIGHT_BUFFER
WORLD_CALLDATA_BUFFER
WORLD_INSTANCEDATA_BUFFER
WORLD_VERTEX_BUFFER
"\n"
"layout(location=0) flat out uint out_flags;\n"
"layout(location=1) flat out float out_alpha;\n"
"layout(location=2) out vec3 out_pos;\n"
"#if MODE == " QS_STRINGIFY (WORLDSHADER_ALPHATEST) "\n"
"	layout(location=3) centroid out vec2 out_uv;\n"
"#else\n"
"	layout(location=3) out vec2 out_uv;\n"
"#endif\n"
"layout(location=4) centroid out vec2 out_lmuv;\n"
"layout(location=5) out float out_depth;\n"
"layout(location=6) noperspective out vec2 out_coord;\n"
"layout(location=7) flat out vec4 out_styles;\n"
"layout(location=8) flat out float out_lmofs;\n"
"#if BINDLESS\n"
"	layout(location=9) flat out uvec4 out_samplers;\n"
"#endif\n"
"\n"
"invariant gl_Position;	// fpa: the same to the bit in the depth pass\n"
"void main()\n"
"{\n"
"	Call call = call_data[DRAW_ID];\n"
"	int instance_id = GET_INSTANCE_ID(call);\n"
"	Instance instance = instance_data[instance_id];\n"
"	out_pos = Transform(in_pos, instance);\n"
"	gl_Position = ViewProj * vec4(out_pos, 1.0);\n"
"#if REVERSED_Z\n"
"	const float ZBIAS = -1./1024;\n"
"#else\n"
"	const float ZBIAS =  1./1024;\n"
"#endif\n"
"	if ((call.flags & CF_USE_POLYGON_OFFSET) != 0u)\n"
"		gl_Position.z += ZBIAS;\n"
"	out_uv = in_uv.xy;\n"
"	out_lmuv = in_uv.zw;\n"
"	out_depth = gl_Position.w;\n"
"	out_coord = (gl_Position.xy / gl_Position.w * 0.5 + 0.5) * vec2(LIGHT_TILES_X, LIGHT_TILES_Y);\n"
"	out_flags = call.flags;\n"
"#if MODE == " QS_STRINGIFY (WORLDSHADER_WATER) "\n"
"	out_alpha = instance.alpha < 0.0 ? call.wateralpha : instance.alpha;\n"
"#else\n"
"	out_alpha = instance.alpha < 0.0 ? 1.0 : instance.alpha;\n"
"#endif\n"
"	out_styles.x = GetLightStyle(in_styles.x);\n"
"	if (in_styles.y == 255)\n"
"		out_styles.yzw = vec3(-1.);\n"
"	else if (in_styles.z == 255)\n"
"		out_styles.yzw = vec3(GetLightStyle(in_styles.y), -1., -1.);\n"
"	else\n"
"		out_styles.yzw = vec3\n"
"		(\n"
"			GetLightStyle(in_styles.y),\n"
"			GetLightStyle(in_styles.z),\n"
"			GetLightStyle(in_styles.w)\n"
"		);\n"
"	if ((call.flags & CF_NOLIGHTMAP) != 0u)\n"
"		out_styles.xy = vec2(1., -1.);\n"
"	out_lmofs = in_lmofs;\n"
"#if BINDLESS\n"
"	out_samplers.xy = call.txhandle;\n"
"	if ((call.flags & CF_USE_FULLBRIGHT) != 0u)\n"
"		out_samplers.zw = call.fbhandle;\n"
"	else\n"
"		out_samplers.zw = out_samplers.xy;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////

// fpa: wants FRAMEDATA_BUFFER
#define FPA_BODY_FUNCS \
"// The player's own body in the light (fpa_body.c FPA_BodyShade): how much of a light toward dir, far\n"\
"// off, gets by it to p; wide: how far across the light is, by its distance. The sun from a small\n"\
"// picture of him taken from where it stands, or him as rounded shapes; any other light by the shapes\n"\
"layout(binding=28) uniform sampler2D FPABodyTex;\n"\
"float FPA_Body(vec3 p, vec3 dir, float far, float wide)\n"\
"{\n"\
"	if (FPABodyAt.w <= 0.)\n"\
"		return 1.;\n"\
"	vec3 o = FPABodyAt.xyz - p;\n"\
"	float t = dot(o, dir), v = 1.;\n"\
"	vec3 off = o - dir * t;\n"\
"	float r = FPABodyAt.w + max(t, 0.) * wide;\n"\
"	if (t < -FPABodyAt.w || t > far + FPABodyAt.w || dot(off, off) > r * r)\n"\
"		return 1.;\n"\
"	int shapes = FPABodyHow.x;\n"\
"	if (FPABodyHow.y != 0 && far > 1e5)\n"\
"	{\n"\
"		vec3 m = (FPABodySun * vec4(p, 1.)).xyz;\n"\
"		vec2 at = m.xy * 0.5 + 0.5;\n"\
"		float one = 0.5 / FPABodyAt.w, deep = 0., n = 0., gone = 0.;	// a unit across the picture, and deep in it\n"\
"		float near = max(m.z + 0.4 * one, 1e-4);	// (nothing there: 0)\n"\
"		for (int i = 0; i < 12; i++)\n"\
"		{	// what stands there, and how far off\n"\
"			float a = float(i) * 2.39996, d = textureLod(FPABodyTex, at + sqrt((float(i) + 0.5) / 12.) * vec2(cos(a), sin(a)) * one * 1.2, 0.).r;\n"\
"			if (d > near)\n"\
"				deep += d - m.z, n += 1.;\n"\
"		}\n"\
"		float soft = max(deep / max(n, 1.) * wide, 0.3 * one);\n"\
"		for (int i = 0; i < 16 && n > 0.; i++)\n"\
"		{\n"\
"			float a = float(i) * 2.39996;\n"\
"			gone += step(near, textureLod(FPABodyTex, at + sqrt((float(i) + 0.5) / 16.) * vec2(cos(a), sin(a)) * soft, 0.).r);\n"\
"		}\n"\
"		v = 1. - gone / 16.;\n"\
"		shapes = 2;	// only his neck and head, which the model lacks\n"\
"	}\n"\
"	for (int i = 0; i < shapes; i++)\n"\
"	{	// where the way to the light comes nearest to it\n"\
"		vec4 a = FPABodyShape[i * 2], b = FPABodyShape[i * 2 + 1];\n"\
"		vec3 ba = b.xyz - a.xyz, pa = p - a.xyz;\n"\
"		float bb = dot(ba, ba), bd = dot(ba, dir), pd = dot(pa, dir), pb = dot(pa, ba);\n"\
"		float s = clamp((pb - pd * bd) / max(bb - bd * bd, 1e-3), 0., 1.), k = clamp(s * bd - pd, 0., far);\n"\
"		s = clamp((pb + k * bd) / bb, 0., 1.);\n"\
"		float e = max(k * wide, 0.3), d = length(pa + dir * k - ba * s) - mix(a.w, b.w, s);\n"\
"		v = min(v, smoothstep(-e, e, d));\n"\
"	}\n"\
"	return v;\n"\
"}\n"\
"float FPA_BodyLamp(vec3 p, vec3 lamp, float minlight)	// a lamp, a fire, a torch; the player's own light (minlight < 0) is in his hand\n"\
"{\n"\
"	vec3 to = lamp - p;\n"\
"	float d = max(length(to), 1e-3);\n"\
"	return minlight < 0. ? 1. : FPA_Body(p, to / d, d, 2.5 / max(d, 3.));\n"\
"}\n"

// fpa: remembered light, for the world shader and the spots' (fpa_spots_compute_shader)
#define FPA_REMEMBER_FUNCS \
"uvec4 fpa_mem = uvec4(0u, 0u, ~0u, ~0u);\n"\
"uint fpa_sunmoon = 0xffffu, fpa_since = 0u;\n"\
"uint fpa_was = 0xffffu;		// fpa_sunmoon before it grew old\n"\
"bool fpa_know = false, fpa_learned = false;\n"\
"\n"\
"// did a door move, or was land dug or laid, across the way from p along d (up to d itself) since this was kept?\n"\
"bool FPA_DoorMoved(vec3 p, vec3 d)\n"\
"{\n"\
"	for (int i = 0; i < FPABoxCount.x; i++)\n"\
"	{\n"\
"		if ((uint(FPABoxCount.y) - uint(FPABox[i * 3 + 2].w) & 0xffffu) > (uint(FPABoxCount.y) - fpa_since & 0xffffu))\n"\
"			continue;\n"\
"		vec3 o = FPABox[i * 3].xyz - p;\n"\
"		float t = clamp(dot(o, d) / dot(d, d), 0., 1.), r = 2.2 * length(FPABox[i * 3 + 1].xyz);\n"\
"		vec3 off = o - d * t;\n"\
"		if (dot(off, off) < r * r)\n"\
"			return true;\n"\
"	}\n"\
"	for (int i = 0; i < 8 && FPADug[i].w > 0.; i++)\n"\
"	{\n"\
"		uint w = uint(FPADug[i].w);\n"\
"		if ((uint(FPABoxCount.y) - w & 0xffffu) > (uint(FPABoxCount.y) - fpa_since & 0xffffu))\n"\
"			continue;\n"\
"		vec3 o = FPADug[i].xyz - p;\n"\
"		float t = clamp(dot(o, d) / dot(d, d), 0., 1.), r = float(w >> 16u) * 8.;\n"\
"		vec3 off = o - d * t;\n"\
"		if (dot(off, off) < r * r)\n"\
"			return true;\n"\
"	}\n"\
"	return false;\n"\
"}\n"\
"// Whether p, remembered since fpa_since, is to be looked at again. The card lights 64 spots together\n"\
"// and waits for the slowest, so what lies together looks again together, each 16 units at its own\n"\
"// time, or a few that look would hold up every lot of them. Kept for 128 and over: only a rough\n"\
"// look yet, or long out of view\n"\
"bool FPA_LookAgain(vec3 p)\n"\
"{\n"\
"	uvec3 lot = uvec3(ivec3(floor(p / 16.)) + 4096);\n"\
"	uint now = uint(FPABoxCount.y), age = now - fpa_since & 0xffffu, at = now + (lot.x * 73u + lot.y * 151u + lot.z * 37u);\n"\
"	return age < 128u ? (at & 127u) < age : (at & 31u) < 2u;\n"\
"}\n"\
"void FPA_Forget()\n"\
"{\n"\
"	fpa_was = fpa_sunmoon;\n"\
"	fpa_mem.zw = uvec2(~0u);\n"\
"	fpa_sunmoon = 0xffffu;\n"\
"	fpa_since = uint(FPABoxCount.y);\n"\
"}\n"\
"// The sun and the moon are discs, not points: what stands near throws a sharp shadow, what stands\n"\
"// far a soft one, and as they move its edge fades over the ground instead of jumping spot by spot.\n"\
"// How much of the disc p sees, 0-127; 128 and up: through old glass, 0-126 of it. Its rays are spread\n"\
"// over time: one at first sight (1, 126), each spot's to a place of its own, so that together they are\n"\
"// as bright as they will be, only grainy; two to its rim a moment later, and then, while\n"\
"// all is lit (127) or dark (0), one a look, to another place on the rim each time, which tells when an\n"\
"// edge comes. Where one is, six over the disc, joined to what the last look said\n"\
"bool fpa_rough = false, fpa_roughly = false;	// one ray will do for now; and it did\n"\
"uint FPA_DiscSeen(uint which, vec3 p, vec3 dir)\n"\
"{\n"\
"	fpa_roughly = fpa_roughly || fpa_rough;\n"\
"	uint was = fpa_was >> which & 255u, when = uint(FPABoxCount.y) / 60u;\n"\
"	vec3 own = fract(floor(p + 0.25) * vec3(.1031, .1030, .0973));\n"\
"	own += dot(own, own.yxz + 33.33);\n"\
"	own.x = fract((own.x + own.y) * own.z);\n"\
"	bool lit = was == 126u || was == 127u, agree = true;\n"\
"	int n = fpa_rough ? 0 : was == 0u || was == 127u ? 1 : was == 1u || was == 126u ? 2 : was == 255u ? 3 : 0;\n"\
"	vec3 r = normalize(cross(dir, abs(dir.z) < 0.9 ? vec3(0., 0., 1.) : vec3(1., 0., 0.))) * 0.0175, u = cross(r, dir);\n"\
"	float seen = 0., glass = 0.;\n"\
"	for (int i = 3 - n; i < 9; i++)\n"\
"	{\n"\
"		if (i == 3 && n > 0 && agree)\n"\
"			return lit ? 127u : 0u;\n"\
"		float a = i < 3 ? float(n == 1 ? int(when % 3u) : i) * 2.0944 : float((i - 3) * 2 + int(when & 1u)) * 2.39996;\n"\
"		a = fpa_rough ? own.x * 6.2832 : a;\n"\
"		float m = fpa_rough ? sqrt(fract(own.x * 57.)) : i < 3 ? 1. : sqrt((float((i - 3) * 2 + int(when & 1u)) + 0.5) / 12.);\n"\
"		bool see = FPA_SkyVisible(p, normalize(dir + (r * cos(a) + u * sin(a)) * m)), old = see && FPA_Tint.g < 1.;\n"\
"		if (fpa_rough)\n"\
"			return !see ? 1u : old ? 128u + uint(clamp(FPA_Tint.g, 0., 1.) * 126.) : 126u;\n"\
"		if (i < 3)\n"\
"		{\n"\
"			lit = i == 0 && n == 3 ? see : lit;\n"\
"			if (see != lit || old)\n"\
"			{\n"\
"				agree = false;\n"\
"				i = 2;\n"\
"			}\n"\
"			continue;\n"\
"		}\n"\
"		seen += see ? 1. : 0.;\n"\
"		glass += old ? FPA_Tint.g : 0.;\n"\
"	}\n"\
"	if (glass > 0.)\n"\
"		return 128u + uint(glass / 6. * 126.);\n"\
"	float v = seen / 6. * 127., w = float(was);\n"\
"	if (was < 2u || was > 125u || abs(v - w) > 43.)\n"\
"		return uint(v + 0.5);\n"\
"	return seen == 0. && was < 32u ? 0u : seen == 6. && was > 95u ? 127u : uint((v + w) * 0.5 + 0.5);\n"\
"}\n"\
"vec3 FPA_Unpack(uint v, vec3 p)\n"\
"{\n"\
"	return v < 128u ? vec3(float(v) / 127.) : float(v - 128u) / 126. * FPA_GlassHue(p);\n"\
"}\n"\
"// how much of the disc the doors and shutters leave: nothing else moves so near\n"\
"float FPA_SunDoors(vec3 p, vec3 dir)\n"\
"{\n"\
"	bool near_ = false;\n"\
"	for (int i = 0; FPA_THIN != 0 && i < FPABoxCount.x; i++)\n"\
"	{\n"\
"		vec3 o = FPABox[i * 3].xyz - p;\n"\
"		float t = max(dot(o, dir), 0.), r = length(FPABox[i * 3 + 1].xyz) + t * 0.0175;\n"\
"		o -= dir * t;\n"\
"		near_ = near_ || dot(o, o) < r * r;\n"\
"	}\n"\
"	if (!near_)\n"\
"		return 1.;\n"\
"	vec3 r = normalize(cross(dir, abs(dir.z) < 0.9 ? vec3(0., 0., 1.) : vec3(1., 0., 0.))) * 0.0175, u = cross(r, dir), n;\n"\
"	float seen = 0.;\n"\
"	int which;\n"\
"	for (int i = 0; i < 6; i++)\n"\
"	{\n"\
"		float a = float(i) * 2.39996;\n"\
"		seen += FPA_Boxes(p, normalize(dir + (r * cos(a) + u * sin(a)) * sqrt((float(i) + 0.5) / 6.)), 1e6, which, n) < 1e6 ? 0. : 1.;\n"\
"	}\n"\
"	return seen / 6.;\n"\
"}\n"\
"// the sun (which 0) or the moon (8) on p, facing the side it comes from\n"\
"vec3 FPA_Sky(uint which, vec3 p, vec3 dir)\n"\
"{\n"\
"#if !FPA_REMEMBER\n"\
"	return (which == 0u ? FPA_SunVisible(p) : FPA_SkyVisible(p, dir)) ? FPA_Tint : vec3(0.);\n"\
"#else\n"\
"	uint v = fpa_sunmoon >> which & 255u;\n"\
"	if (FPASunMapHow.x > 0 && uint(FPASunMapHow.y) == which)\n"\
"	{	// a shadow map\n"\
"		bool glass;\n"\
"		float seen = FPA_SunMapSeen(p, glass);\n"\
"		if (seen >= 0.)\n"\
"		{\n"\
"			uint now = uint((seen > 0. ? seen * FPA_SunDoors(p, dir) : 0.) * (glass ? 126. : 127.) + 0.5) + (glass ? 128u : 0u);\n"\
"			if (now != v)\n"\
"			{\n"\
"				fpa_sunmoon = fpa_sunmoon & ~(255u << which) | now << which;\n"\
"				fpa_learned = true;\n"\
"			}\n"\
"			return FPA_Unpack(now, p);\n"\
"		}\n"\
"	}\n"\
"	if (v == 255u || FPA_DoorMoved(p, dir * 1500.))\n"\
"	{\n"\
"		if (v != 255u)\n"\
"		{\n"\
"			FPA_Forget();\n"\
"			fpa_was = 0xffffu;\n"\
"		}\n"\
"		v = FPA_DiscSeen(which, p, dir);\n"\
"		fpa_sunmoon = fpa_sunmoon & ~(255u << which) | v << which;\n"\
"		fpa_learned = !FPA_Beyond(p);	// (off the grid all is taken for open sky: kept, a house would stay lit by it once the grid has come)\n"\
"	}\n"\
"	return FPA_Unpack(v, p);\n"\
"#endif\n"\
"}\n"\
"// a flame is no point: a shadow's edge is as soft as it is tall, and sways as it leans. Which of\n"\
"// seven places up it p sees is kept (a bit each); where the flame is brightest just now says what\n"\
"// that comes to, so the shadows move with no ray walked again. 128 and up: through old glass, where\n"\
"// the flame's middle alone tells, or the lead between the panes would blur\n"\
"vec3 FPA_FlameAt(int k)\n"\
"{\n"\
"	return k == 3 ? vec3(0.) : vec3(cos(float(k) * 2.4) * 1.8, sin(float(k) * 2.4) * 1.8, float(k - 3) * 2.);\n"\
"}\n"\
"uint FPA_FlameSeen(vec3 light, vec3 p)\n"\
"{\n"\
"	if (fpa_rough)\n"\
"	{\n"\
"		fpa_roughly = true;\n"\
"		bool lit = !FPA_Blocked(light, p);\n"\
"		return !lit ? 0u : FPA_Tint.g < 1. ? 128u + uint(clamp(FPA_Tint.g, 0., 1.) * 126.) : 127u;\n"\
"	}\n"\
"	uint bits = 0u;\n"\
"	float glass = 0.;\n"\
"	bool tinted = false;\n"\
"	for (int i = 0; i < 7; i++)\n"\
"	{\n"\
"		int k = i * 3 % 7;		// its foot, middle and tip first: where they agree so do the rest\n"\
"		if (!FPA_Blocked(light + FPA_FlameAt(k), p))\n"\
"		{\n"\
"			bits |= 1u << k;\n"\
"			tinted = tinted || FPA_Tint.g < 1.;\n"\
"			glass = k == 3 ? FPA_Tint.g : glass;\n"\
"		}\n"\
"		if (i == 2 && (bits == 0u || bits == 73u))\n"\
"			return bits == 0u ? 0u : tinted ? 128u + uint(glass * 126.) : 127u;\n"\
"	}\n"\
"	return !tinted ? bits : glass > 0. ? 128u + uint(glass * 126.) : 0u;\n"\
"}\n"\
"vec3 FPA_FlameNow(uint v, int number)\n"\
"{\n"\
"	if (v == 0u || v == 127u)\n"\
"		return vec3(v == 0u ? 0. : 1.);\n"\
"	if (v >= 128u)\n"\
"		return float(v - 128u) / 126. * vec3(0.952, 1., 0.833);\n"\
"	float t = Time + float(number) * 7.3, lit = 0., all_ = 0.;\n"\
"	vec3 c = vec3(sin(t * 4.3) + 0.6 * sin(t * 9.7 + 1.), sin(t * 5.1 + 2.) + 0.6 * sin(t * 8.3), 1.3 * sin(t * 6.1) + 0.9 * sin(t * 13.7 + 0.7) + 0.5 * sin(t * 23.9)) * vec3(1.1, 1.1, 2.1);\n"\
"	for (int k = 0; k < 7; k++)\n"\
"	{\n"\
"		vec3 d = FPA_FlameAt(k) - c;\n"\
"		float w = exp(-dot(d, d) / 13.);\n"\
"		all_ += w;\n"\
"		lit += (v >> k & 1u) != 0u ? w : 0.;\n"\
"	}\n"\
"	return vec3(lit / all_);\n"\
"}\n"\
"// a light on p; number: which fixed light, from 0, or -1 for one that isn't\n"\
"vec3 FPA_From(vec3 light, vec3 p, int number)\n"\
"{\n"\
"#if !FPA_REMEMBER\n"\
"	return FPA_Blocked(light, p) ? vec3(0.) : FPA_Tint;\n"\
"#else\n"\
"	bool keep = number >= 0 && number < 8;\n"\
"	int half_ = keep ? 2 + number / 4 : 2, at = keep ? number % 4 * 8 : 0;\n"\
"	uint v = keep ? fpa_mem[half_] >> at & 255u : 255u;\n"\
"	if (v == 255u || FPA_DoorMoved(p, light - p))\n"\
"	{\n"\
"		if (v != 255u)\n"\
"		{\n"\
"			FPA_Forget();\n"\
"			fpa_was = 0xffffu;\n"\
"#ifdef FPA_ROUGH\n"\
"			fpa_rough = true;	// a door swings by: many at once, every frame\n"\
"#endif\n"\
"		}\n"\
"		if (!keep)\n"\
"			return FPA_Blocked(light, p) ? vec3(0.) : FPA_Tint;\n"\
"		v = FPA_FlameSeen(light, p);\n"\
"		fpa_mem[half_] = fpa_mem[half_] & ~(255u << at) | v << at;\n"\
"		fpa_learned = !FPA_Beyond(p);	// (off the grid all is taken for open sky: kept, a house would stay lit by it once the grid has come)\n"\
"	}\n"\
"	return FPA_FlameNow(v, number);\n"\
"#endif\n"\
"}\n"\

// fpa: light by the spot (gl_rlight.c FPA_LightSpots): a spot is about a unit of a surface,
// or a pixel's worth where that is more. A table keeps where each is, what it is known to see
// of the sun and the fixed lights, and its light; the spots in view this frame are listed
#define FPA_SPOTS_BUFFER \
"const uint FPA_SPOTS_MAX = 1048576u;	// gl_rlight.c FPA_SPOTS_MAX\n"\
"struct FPASpot\n"\
"{\n"\
"	vec3	pos;\n"\
"	uint	normal;\n"\
"	uint	sunmoon;	// the frame it was learned | the sun | the moon (FPA_REMEMBER_FUNCS)\n"\
"	uint	fixedA, fixedB;	// eight fixed lights (on snow fixedB is what the player's body leaves of the light)\n"\
"	uint	open;		// to the sky straight above: 0, 1, 2 not known\n"\
"};\n"\
"layout(std430, binding=4) restrict coherent buffer FPASpotBuffer\n"\
"{\n"\
"	uint	FPASpotGroups[3];	// how the light pass is sent off\n"\
"	uint	FPASpotCount;\n"\
"	uvec2	FPASpotName[FPA_SPOTS_MAX];	// which spot, the frame last seen\n"\
"	uint	FPASpotLight[FPA_SPOTS_MAX];	// 10 bits a color, square roots; bit 30 open above (on snow the bounce alone)\n"\
"	uint	FPASpotList[FPA_SPOTS_MAX];\n"\
"	FPASpot	FPASpots[FPA_SPOTS_MAX];\n"\
"};\n"\

// fpa: this pixel's spot, for the world, the land and the models that stand still (FPA_PROP 1,
// 2 with leaves) and the snow (3): from fpa_at, fpa_pos and fpa_front
#define FPA_FIND_SPOT \
"#ifndef FPA_PROP\n"\
"#define FPA_PROP 0\n"\
"#endif\n"\
"#ifndef FPA_LAND\n"\
"#define FPA_LAND 0\n"\
"#endif\n"\
"	{\n"\
"		// this pixel's spot: a cell a unit wide, or a pixel where that is more, and how it faces\n"\
"		float wide = sqrt(length(dFdx(fpa_at)) * length(dFdy(fpa_at)));\n"\
"#if FPA_PROP == 2\n"\
"		uint level = uint(max(ceil(log2(max(wide * 1.4, 1e-3))), 1.)), frame = uint(FPABoxCount.w);	// leaves: two units\n"\
"#else\n"\
"		uint level = uint(max(ceil(log2(max(wide, 1e-3))), 0.)), frame = uint(FPABoxCount.w);\n"\
"#endif\n"\
"		ivec3 c = ivec3(floor((fpa_pos + fpa_front * 0.3) / float(1u << level)));\n"\
"		uvec3 k = uvec3(c + 16384), f = uvec3(ivec3(round(fpa_front * 32.)) + 32);\n"\
"#if FPA_LAND || FPA_PROP == 3\n"\
"		uint way = 127u | level << 21 | uint(FPA_PROP) << 28;	// its slope is where it is\n"\
"#else\n"\
"		uint way = f.x | f.y << 7 | f.z << 14 | level << 21 | uint(FPA_PROP) << 28;\n"\
"#endif\n"\
"		uint n = k.x * 0x9E3779B1u ^ k.y * 0x5BD1E995u ^ (k.z & 0xffffu | uint(FPABoxCount.z) << 16) * 0x85EBCA77u ^ way * 0xC2B2AE3Du;	// (each by itself: joined, a cell far off lost its y, and a whole line of spots shared 16 places)\n"\
"		n = (n ^ n >> 15) * 0xC2B2AE3Du;\n"\
"		n ^= n >> 13;\n"\
"		uint name = max((k.x * 0x27D4EB2Fu ^ k.y * 0x165667B1u ^ k.z * 0x9E3779B1u) + way * 0x2C1B3C6Du + uint(FPABoxCount.z), 1u);\n"\
"		// its place: one of eight side by side, or of eight more elsewhere. A new spot takes\n"\
"		// the one longest unseen: the frame is claimed first, then the name written, so no two\n"\
"		// spots can take the same place. A pixel that loses looks again (the winner may be its own spot)\n"\
"		uint slot = ~0u, base[2] = uint[2](n & FPA_SPOTS_MAX - 8u, (n * 0x7FEB352Du >> 7) & FPA_SPOTS_MAX - 8u);\n"\
"		bool first = false;\n"\
"		for (int tries = 0; tries < 4 && slot == ~0u; tries++)\n"\
"		{\n"\
"			uint oldest = 0u, best = 0u, was = 0u;\n"\
"			for (uint i = 0u; i < 16u && slot == ~0u; i++)\n"\
"			{\n"\
"				uint at = base[i >> 3] + (i & 7u);\n"\
"				uvec2 e = FPASpotName[at];\n"\
"				if (e.x == name)\n"\
"				{\n"\
"					slot = at;\n"\
"					first = e.y != frame && atomicCompSwap(FPASpotName[at].y, e.y, frame) == e.y;\n"\
"				}\n"\
"				else if (frame - e.y > oldest)\n"\
"					oldest = frame - e.y, best = at, was = e.y;\n"\
"			}\n"\
"			if (slot == ~0u && oldest > 0u && atomicCompSwap(FPASpotName[best].y, was, frame) == was)\n"\
"			{\n"\
"				FPASpotName[best].x = name;\n"\
"				slot = best;\n"\
"				first = true;\n"\
"				// where its light is worked out: its cell's middle laid on the surface, so it is\n"\
"				// the same for every pixel, unless that is in a wall\n"\
"				vec3 p = (vec3(c) + 0.5) * float(1u << level);\n"\
"#if FPA_PROP\n"\
"				p -= fpa_flat * dot(p - fpa_at, fpa_flat);\n"\
"#else\n"\
"				p -= fpa_front * dot(p - fpa_at, fpa_front);\n"\
"				ivec3 g = clamp(ivec3(floor((p + fpa_front - FPAGrid.xyz) / FPAGrid.w)), ivec3(0), FPAGridSize.xyz - 1);\n"\
"				if (texelFetch(FPAGridTex, g, 0).a > 0.5 || FPA_InWall(g, p + fpa_front))\n"\
"					p = fpa_pos;\n"\
"#endif\n"\
"				FPASpots[slot].pos = p;\n"\
"				vec3 o = fpa_front / dot(abs(fpa_front), vec3(1.));\n"\
"				FPASpots[slot].normal = packSnorm2x16(o.z >= 0. ? o.xy : (1. - abs(o.yx)) * mix(vec2(-1.), vec2(1.), greaterThanEqual(o.xy, vec2(0.))));\n"\
"				FPASpots[slot].sunmoon = (frame & 0xffffu) << 16 | 0xffffu;\n"\
"				FPASpots[slot].fixedA = FPASpots[slot].fixedB = ~0u;\n"\
"				FPASpots[slot].open = 2u | uint(FPA_PROP) << 2;\n"\
"			}\n"\
"		}\n"\
"		if (slot == ~0u)\n"\
"			slot = base[0];\n"\
"		// the first pixel to reach it this frame puts it on the list\n"\
"		if (first)\n"\
"		{\n"\
"#if FPA_LAND\n"\
"			// where it is now: digging may have moved it\n"\
"			vec2 xy = (vec2(c.xy) + 0.5) * float(1u << level);\n"\
"			vec4 l = FPA_Land(xy);\n"\
"			vec3 o = FPA_LandFront(xy, l.yz);\n"\
"			o /= dot(abs(o), vec3(1.));\n"\
"			FPASpots[slot].pos = vec3(xy, l.x + 0.1);\n"\
"			FPASpots[slot].normal = packSnorm2x16(o.xy);\n"\
"#endif\n"\
"			uint i = atomicAdd(FPASpotCount, 1u);\n"\
"			FPASpotList[i] = slot;\n"\
"			if ((i & 63u) == 0u)\n"\
"				atomicAdd(FPASpotGroups[0], 1u);\n"\
"		}\n"\
"		imageStore(FPASpotPic, ivec2(gl_FragCoord.xy), uvec4(slot));\n"\
"	}\n"\

// fpa: the land (fpa_land.c FPA_DrawLand), with the world's own fragment shader
static const char fpa_land_vertex_shader[] =
FRAMEDATA_BUFFER
LIGHT_BUFFER
FPA_LAND_READ
"layout(std430, binding=2) restrict readonly buffer FPAPatchBuffer\n"
"{\n"
"	vec4 Patches[];	// each patch's first corner\n"
"};\n"
"layout(binding=0) uniform sampler2D Tex;\n"
"layout(location=0) flat out uint out_flags;\n"
"layout(location=1) flat out float out_alpha;\n"
"layout(location=2) out vec3 out_pos;\n"
"layout(location=3) out vec2 out_uv;\n"
"layout(location=4) centroid out vec2 out_lmuv;\n"
"layout(location=5) out float out_depth;\n"
"layout(location=6) noperspective out vec2 out_coord;\n"
"layout(location=7) flat out vec4 out_styles;\n"
"layout(location=8) flat out float out_lmofs;\n"
"\n"
"invariant gl_Position;\n"
"void main()\n"
"{\n"
"	ivec2 c = min(ivec2(Patches[gl_InstanceID].xy) + ivec2(gl_VertexID % 9, gl_VertexID / 9), textureSize(FPALandTex, 0) - 1);\n"
"	out_pos = vec3(FPALand.xy + vec2(c) * FPALand.z, texelFetch(FPALandTex, c, 0).r);\n"
"	gl_Position = ViewProj * vec4(out_pos, 1.);\n"
"	out_uv = vec2(out_pos.x, -out_pos.y) / vec2(textureSize(Tex, 0));\n"
"	out_lmuv = vec2(0.);\n"
"	out_depth = gl_Position.w;\n"
"	out_coord = (gl_Position.xy / gl_Position.w * 0.5 + 0.5) * vec2(LIGHT_TILES_X, LIGHT_TILES_Y);\n"
"	out_flags = 0u;\n"
"	out_alpha = 1.;\n"
"	out_styles = vec4(0., -1., -1., -1.);	// no baked light\n"
"	out_lmofs = 0.;\n"
"}\n";

// fpa: the wide land round the fine land, in rings (fpa_far.c)
static const char fpa_far_vertex_shader[] =
FRAMEDATA_BUFFER
"#define FAR_N 160\n"
"#define FAR_LEVELS 9\n"
"#define FAR_CELL 16.\n"
"layout(std430, binding=2) restrict readonly buffer FPAPatchBuffer\n"
"{\n"
"	vec4 Patches[];	// each patch's first corner in its ring's squares, the ring; then the box the ring inside it fills\n"
"};\n"
"layout(binding=0) uniform sampler2DArray Heights;\n"
"layout(binding=3) uniform sampler2DArray Waters;	// how high the water stands at each corner (far below: none)\n"
"layout(location=0) uniform vec4 Fine;	// the fine land's box, drawn by itself\n"
"layout(location=0) out vec3 out_pos;\n"
"layout(location=1) flat out vec4 out_in;\n"
"layout(location=2) flat out float out_ring;\n"
FPA_SNOW_SHARE
FPA_LAND_FADES
"// the ground or the water over it at a ring's corner, and how high the snow lies there\n"
"vec2 Top(ivec2 c, int ring)\n"
"{\n"
"	ivec3 t = ivec3((c % FAR_N + FAR_N) % FAR_N, ring);\n"
"	float z = texelFetch(Heights, t, 0).r, level = texelFetch(Waters, t, 0).r, deep = FPAClouds.w * 0.28 * smoothstep(8., 15., FPAClouds.w);\n"
"	return vec2(max(z, level), deep * smoothstep(0., 7., z - level));	// (the waters lie flat over it)\n"
"}\n"
"void main()\n"
"{\n"
"	vec4 p = Patches[gl_InstanceID * 2];\n"
"	ivec2 c = ivec2(p.xy) + ivec2(gl_VertexID % 9, gl_VertexID / 9), odd = c & 1;\n"
"	int ring = int(p.z);\n"
"	float cell = FAR_CELL * float(1 << ring);\n"
"	vec2 top = Top(c, ring), at = vec2(c) * cell, off = abs(at - EyePos.xy) / cell;\n"
"	// toward its edge a ring takes on the shape of the next, so no crack or jump shows\n"
"	float w = clamp((max(off.x, off.y) - 48.) / 20., 0., 1.);\n"
"	if (w > 0. && ring < FAR_LEVELS - 1)\n"
"		top = mix(top, 0.5 * (Top((c - odd) / 2, ring + 1) + Top((c + odd) / 2, ring + 1)), w);\n"
"	if (top.y > 0.)\n"
"	{	// lying snow: as high as it stands round the player (fpa_snow_vertex_shader), which covers this there\n"
"		if (FPAGridSize.w == 3)\n"
"		{\n"
"			vec2 a = min(at - FPAGrid.xy, FPAGrid.xy + FPAGrid.w * vec2(FPAGridSize.xy) - at);\n"
"			float in_ = min(a.x, a.y);\n"
"			top.y = (top.y * FPA_SnowShare(at, Fine) - 1.5 * smoothstep(0., 32., in_)) * (1. - smoothstep(64., 96., in_));\n"
"		}\n"
"		top.x += max(top.y, 0.);\n"
"	}\n"
"	if (FPALand.w > 0.)	// under the fine land's edge, where both are drawn\n"
"		top.x -= 3. * (1. - FPA_LandOut(at));\n"
"	out_pos = vec3(at, top.x);\n"
"	out_in = Patches[gl_InstanceID * 2 + 1];\n"
"	out_ring = p.z;\n"
"	gl_Position = ViewProj * vec4(out_pos, 1.);\n"
"}\n";

#define FPA_SNOW_NOISE \
"// fpa: a number 0-1 for a point of the ground, and smooth noise from it (the\n"\
"// lying snow's patches)\n"\
"float FPA_SnowHash(vec2 p)\n"\
"{\n"\
"	vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));\n"\
"	q += dot(q, q.yzx + 33.33);\n"\
"	return fract((q.x + q.y) * q.z);\n"\
"}\n"\
"\n"\
"float FPA_SnowNoise(vec2 x)\n"\
"{\n"\
"	vec2 i = floor(x), f = fract(x);\n"\
"	f = f * f * (3. - 2. * f);\n"\
"	return mix(mix(FPA_SnowHash(i), FPA_SnowHash(i + vec2(1., 0.)), f.x),\n"\
"		mix(FPA_SnowHash(i + vec2(0., 1.)), FPA_SnowHash(i + vec2(1., 1.)), f.x), f.y);\n"\
"}\n"\
"\n"\

// what the bare grounds are drawn as, near and far
#define FPA_GROUND_LOOKS \
"// fpa: bare earth, with small stones trodden into it\n"\
"vec3 FPA_Earth(vec2 g)\n"\
"{\n"\
"	vec3 earth = mix(vec3(0.14, 0.118, 0.088), vec3(0.315, 0.27, 0.205), FPA_SnowHash(floor(g) + 31.) * 0.4 + FPA_SnowNoise(g / 6. + 3.) * 0.3 + FPA_SnowNoise(g / 28. + 8.) * 0.3);\n"\
"	float stone = FPA_SnowHash(floor(g / 2.) + 77.);\n"\
"	return mix(earth, vec3(0.215, 0.20, 0.175) * (0.7 + 0.6 * FPA_SnowHash(floor(g) + 5.)), step(0.972, stone));\n"\
"}\n"\
"// dried out: plates a hand or two wide, curled a little at their rims, with dark cracks between them, finer ones across\n"\
"vec3 FPA_Cracked(vec2 g)\n"\
"{\n"\
"	vec3 col = mix(vec3(0.235, 0.192, 0.132), vec3(0.345, 0.288, 0.205), FPA_SnowNoise(g / 21. + 5.) * 0.45 + FPA_SnowNoise(g / 5. + 9.) * 0.2 + FPA_SnowHash(floor(g) + 3.) * 0.35);\n"\
"	vec2 bend = vec2(FPA_SnowNoise(g / 4.), FPA_SnowNoise(g / 4. + 31.)) * 1.6;\n"\
"	for (int i = 0; i < 2; i++)\n"\
"	{\n"\
"		vec2 q = (g + bend) / (i == 0 ? 11. : 4.6) + float(i) * 23.7, c = floor(q);\n"\
"		float a = 9., b = 9., who = 0.;\n"\
"		for (int k = 0; k < 9; k++)\n"\
"		{\n"\
"			vec2 o = c + vec2(k % 3, k / 3) - 1.;\n"\
"			float h = FPA_SnowHash(o + 7.), d = length(q - o - 0.15 - 0.7 * vec2(h, FPA_SnowHash(o + 43.)));\n"\
"			if (d < a)\n"\
"				b = a, a = d, who = h;\n"\
"			else\n"\
"				b = min(b, d);\n"\
"		}\n"\
"		float gap = (b - a) * (i == 0 ? 11. : 4.6), wide = i == 0 ? 0.9 : 0.45;\n"\
"		if (i == 0)\n"\
"			col *= (0.90 + 0.2 * who) * (1. + 0.12 * smoothstep(wide * 3.5, wide * 1.2, gap));\n"\
"		else if (who < 0.55)\n"\
"			continue;\n"\
"		col *= mix(i == 0 ? 0.42 : 0.68, 1., smoothstep(wide * 0.5, wide * 1.3, gap));\n"\
"	}\n"\
"	return col;\n"\
"}\n"\
"// under thick trees: old leaves over one another, needles, twigs, black mold between\n"\
"vec3 FPA_Litter(vec2 g)\n"\
"{\n"\
"	vec3 col = mix(vec3(0.078, 0.063, 0.045), vec3(0.146, 0.116, 0.080), FPA_SnowHash(floor(g) + 19.) * 0.55 + FPA_SnowNoise(g / 13. + 2.) * 0.45);\n"\
"	for (int i = 0; i < 3; i++)\n"\
"	{\n"\
"		float a = 0.4 + float(i) * 1.1;\n"\
"		vec2 q = vec2(g.x * cos(a) + g.y * sin(a), g.y * cos(a) - g.x * sin(a)) / 3.6 + float(i) * vec2(11.3, 7.9), c = floor(q);\n"\
"		float h = FPA_SnowHash(c + 61.), t = h * 6.2832, k = fract(h * 17.);\n"\
"		vec2 d = (q - c - 0.5 - 0.25 * (vec2(k, fract(h * 29.)) - 0.5)) * 3.6;\n"\
"		d = vec2(d.x * cos(t) + d.y * sin(t), d.y * cos(t) - d.x * sin(t));\n"\
"		if (fract(h * 53.) < 0.55 && abs(d.y) < (k < 0.4 ? 0.36 : 1.05 * (1. - d.x * d.x / 3.)) && abs(d.x) < 1.75)\n"\
"			col = mix(vec3(0.135, 0.107, 0.075), vec3(0.235, 0.186, 0.126), fract(h * 91.)) * (abs(d.y) < 0.3 ? 0.8 : 1.) * (0.8 + 0.35 * FPA_SnowHash(floor(g) + 27.));\n"\
"	}\n"\
"	return col;\n"\
"}\n"\
"// sand: pale, its grains apart, in soft ripples\n"\
"vec3 FPA_SandLook(vec2 g)\n"\
"{\n"\
"	float n = FPA_SnowHash(floor(g) + 11.) * 0.5 + FPA_SnowNoise(g / 5. + 2.) * 0.2 + FPA_SnowNoise(g / 34. + 6.) * 0.3;\n"\
"	float ripple = sin(g.y * 0.75 + g.x * 0.2 + FPA_SnowNoise(g / 26.) * 9.) * 0.05 * FPA_SnowNoise(g / 60. + 4.);\n"\
"	return mix(vec3(0.235, 0.195, 0.135), vec3(0.37, 0.315, 0.225), clamp(n + ripple, 0., 1.));\n"\
"}\n"\
"// stony ground: stones of every size close together, earth between them\n"\
"vec3 FPA_StonyLook(vec2 g)\n"\
"{\n"\
"	vec3 col = FPA_Earth(g) * 0.75;\n"\
"	for (int i = 0; i < 2; i++)\n"\
"	{\n"\
"		float s = i == 0 ? 3. : 7.;\n"\
"		vec2 q = g / s + float(i) * 17.3, c = floor(q);\n"\
"		float best = 9., who = 0.;\n"\
"		for (int k = 0; k < 9; k++)\n"\
"		{\n"\
"			vec2 o = c + vec2(k % 3, k / 3) - 1.;\n"\
"			float h = FPA_SnowHash(o + 3.);\n"\
"			float d = length((q - o - 0.2 - 0.6 * vec2(h, FPA_SnowHash(o + 9.))) * vec2(1., 1. + 0.5 * h)) / (0.35 + 0.3 * fract(h * 7.));\n"\
"			if (d < best)\n"\
"				best = d, who = fract(h * 31.);\n"\
"		}\n"\
"		if (best < 1. && (i == 0 || who > 0.45))\n"\
"			col = mix(vec3(0.20, 0.19, 0.17), vec3(0.40, 0.375, 0.33), who) * (1.1 - 0.5 * best * best) * (0.85 + 0.3 * FPA_SnowHash(floor(g) + 41.));\n"\
"	}\n"\
"	return col;\n"\
"}\n"\
"// and those as seen from somewhere: every dot of them, and from some 25 m on ever less, till they are what they are on the whole\n"\
"float FPA_Dots(vec3 at)\n"\
"{\n"\
"	return 1. - smoothstep(700., 2600., distance(at, EyePos));\n"\
"}\n"\
"float FPA_Broad(vec2 g)\n"\
"{\n"\
"	return 0.86 + 0.14 * FPA_SnowNoise(g / 34. + 6.) + 0.14 * FPA_SnowNoise(g / 190. + 3.);\n"\
"}\n"\
"vec3 FPA_EarthSeen(vec2 g, float cracks, float dots)\n"\
"{\n"\
"	vec3 whole = mix(vec3(0.227, 0.194, 0.147), vec3(0.265, 0.219, 0.154), cracks) * (dots < 1. ? FPA_Broad(g) : 1.);\n"\
"	return dots > 0. ? mix(whole, cracks > 0. ? mix(FPA_Earth(g), FPA_Cracked(g), cracks) : FPA_Earth(g), dots) : whole;\n"\
"}\n"\
"vec3 FPA_SandSeen(vec2 g, float dots)\n"\
"{\n"\
"	return dots < 1. ? mix(vec3(0.302, 0.255, 0.180) * FPA_Broad(g), FPA_SandLook(g), dots) : FPA_SandLook(g);\n"\
"}\n"\
"vec3 FPA_StonySeen(vec2 g, float dots)\n"\
"{\n"\
"	vec3 whole = vec3(0.248, 0.229, 0.198) * (dots < 1. ? FPA_Broad(g) : 1.);\n"\
"	return dots > 0. ? mix(whole, FPA_StonyLook(g), dots) : whole;\n"\
"}\n"\
"vec3 FPA_LitterSeen(vec2 g, float dots)\n"\
"{\n"\
"	vec3 whole = vec3(0.133, 0.106, 0.073) * (dots < 1. ? FPA_Broad(g) : 1.);\n"\
"	return dots > 0. ? mix(whole, FPA_Litter(g), dots) : whole;\n"\
"}\n"\


// how the wide land's grounds meet at a spot, and where grass grows: the same sums as fpa_far.c FarLook
#define FPA_GROUNDS \
"float Fall(float a, float b, float x)	// 0 at a, 1 at b, whichever is more\n"\
"{\n"\
"	x = clamp((x - a) / (b - a), 0., 1.);\n"\
"	return x * x * (3. - 2. * x);\n"\
"}\n"\
"struct Look { float grass, straw, earth, sand, stony, cracked, litter; };\n"\
"// there: road, forest, fields; more: swamp, stone, hills, desert; hand: how dry, how near water, less grass, more\n"\
"Look FPA_LookOf(vec4 there, vec4 more, vec4 hand, float z, float patch_, float field, float clump, float tuft, float soft)\n"\
"{\n"\
"	Look o;\n"\
"	float some = Fall(0., 0.1, hand.x) * Fall(1., 0.9, hand.x);\n"\
"	float q = hand.x + some * (0.30 * (field - 0.5) + 0.22 * (patch_ - 0.5));\n"\
"	o.straw = Fall(0.10, 0.42, q);\n"\
"	float give = Fall(0.70, 0.30, q);\n"\
"	o.sand = Fall(0.60, 0.78, q);\n"\
"	float bare = Fall(0.40, 0.58, q) * (1. - o.sand);\n"\
"	o.cracked = Fall(0.32, 0.5, q) * (1. - o.sand);\n"\
"	float rock = more.y + Fall(0., 0.15, more.y) * (0.5 * (field - 0.5) + 0.4 * (patch_ - 0.5));\n"\
"	o.stony = Fall(0.5, 0.85, rock);\n"\
"	give *= 1. - 0.9 * Fall(0.4, 0.8, rock);\n"\
"	float wet = more.x + Fall(0., 0.15, more.x) * (0.5 * (patch_ - 0.5) + 0.3 * (field - 0.5));\n"\
"	give *= 1. - 0.62 * Fall(0.3, 0.75, wet);\n"\
"	float wood = there.z + Fall(0., 0.15, there.z) * (0.6 * (field - 0.5) + 0.4 * (patch_ - 0.5));\n"\
"	o.litter = 0.9 * Fall(0.45, 0.85, wood) * (1. - o.sand) * (1. - o.stony);\n"\
"	give *= 1. - 0.95 * o.litter;\n"\
"	give *= Fall(9800., 8200., z + 900. * (field - 0.5));\n"\
"	give += (1. - give) * hand.w;\n"\
"	give *= 1. - hand.z;\n"\
"	o.litter *= 1. - hand.w;\n"\
"	bare *= 1. - hand.w;\n"\
"	o.straw *= 1. - 0.6 * hand.w;\n"\
"	bare = max(bare, hand.z * 0.85 * (1. - max(o.sand, max(o.stony, o.litter))));\n"\
"	q = 0.12 + 0.68 * (0.75 * clump + 0.25 * tuft);\n"\
"	o.grass = give > 0.98 ? 1. : Fall(q - 0.12 - soft, q + 0.2 + soft, give) * (0.35 + 0.65 * give);\n"\
"	o.earth = bare;\n"\
"	return o;\n"\
"}\n"\

static const char fpa_far_fragment_shader[] =
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
"#define FAR_N 160\n"
"#define FAR_LEVELS 9\n"
"#define FAR_CELL 16.\n"
"layout(binding=0) uniform sampler2DArray Heights;\n"
"layout(binding=1) uniform sampler2DArray Map;	// the way to the nearest road, forest, fields; swamp, stone, hills, desert; how dry, how near water, less grass, more\n"
"layout(binding=2) uniform sampler2DArray Shades;\n"
"layout(binding=3) uniform sampler2DArray Waters;	// how high the water stands at each corner, and how much of it is seen\n"
"layout(binding=9) uniform sampler2D FPAGrassLight;	// the light on the ground round the player: the sun's share, all else\n"
"layout(location=0) uniform vec4 Fine;	// the fine land's box, drawn by itself\n"
"layout(location=1) uniform vec4 Place;	// the map's first corner, and how far apart they are\n"
"layout(location=3) uniform vec4 Meadow;	// the grass round the player, on the whole: how brown, how much it covers, how dead\n"
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) flat in vec4 in_in;\n"
"layout(location=2) flat in float in_ring;\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"float Hash(vec2 p)\n"
"{\n"
"	uvec2 u = uvec2(ivec2(p) + 1048576);\n"
"	uint h = (u.x * 1597334677u) ^ (u.y * 3812015801u);\n"
"	h = (h ^ h >> 15) * 2246822519u;\n"
"	return float((h ^ h >> 13) & 0xffffu) / 65535.;\n"
"}\n"
"float Noise(vec2 x)\n"
"{\n"
"	vec2 i = floor(x), f = fract(x);\n"
"	f = f * f * (3. - 2. * f);\n"
"	return mix(mix(Hash(i), Hash(i + vec2(1., 0.)), f.x), mix(Hash(i + vec2(0., 1.)), Hash(i + 1.), f.x), f.y);\n"
"}\n"
FPA_STANDS
FPA_SNOW_NOISE
FPA_GROUND_LOOKS
FPA_GROUNDS
"float At(sampler2DArray t, vec2 xy, float cell)\n"
"{\n"
"	return textureLod(t, vec3((xy / cell + 0.5) / float(FAR_N), in_ring), 0.).r;\n"
"}\n"
"float Level(vec2 xy)	// two waters never mix, but one that runs downhill is smooth\n"
"{\n"
"	vec2 f = fract(xy);\n"
"	vec4 l = textureGather(Waters, vec3((floor(xy) + 1.) / float(FAR_N), in_ring));	// (0,1) (1,1) (1,0) (0,0)\n"
"	if (max(max(l.x, l.y), max(l.z, l.w)) - min(min(l.x, l.y), min(l.z, l.w)) < 28.)\n"
"		return mix(mix(l.w, l.z, f.x), mix(l.x, l.y, f.x), f.y);\n"
"	return f.y < 0.5 ? (f.x < 0.5 ? l.w : l.z) : (f.x < 0.5 ? l.x : l.y);\n"
"}\n"
"void main()\n"
"{\n"
"	if ((distance(in_pos.xy, EyePos.xy) < FPALand.w - 330. && (FPAGridSize.w != 3 || FPA_Stands(in_pos.xy) > 0.6)) || (all(greaterThan(in_pos.xy, in_in.xy)) && all(lessThan(in_pos.xy, in_in.zw)))\n"
"		|| (all(greaterThan(in_pos.xy, Fine.xy + 6.)) && all(lessThan(in_pos.xy, Fine.zw - 6.))))\n"
"		discard;\n"
"	float cell = FAR_CELL * exp2(in_ring), away = length(in_pos - EyePos);\n"
"	vec2 off = abs(in_pos.xy - EyePos.xy) / cell;\n"
"	float e = cell * (1. + clamp((max(off.x, off.y) - 48.) / 20., 0., 1.));\n"
"	vec2 xy = floor(in_pos.xy) + 0.5;\n"
"	vec2 slope = vec2(At(Heights, xy + vec2(e, 0.), cell) - At(Heights, xy - vec2(e, 0.), cell),\n"
"		At(Heights, xy + vec2(0., e), cell) - At(Heights, xy - vec2(0., e), cell)) / (2. * e);\n"
"	vec3 front = normalize(vec3(-slope, 1.));\n"
"	// the grain of the ground, each size of it fading out where the eye can't tell it any more\n"
"	float px = max(length(dFdx(in_pos)), length(dFdy(in_pos)));\n"
"	vec4 seen = 1. - smoothstep(vec4(0.7, 4., 20., 110.), vec4(2., 12., 60., 330.), vec4(px));\n"
"	// (squares of 4, 16 and 64 units: tussocks, clumps, stands, as rough far off as the grass is near by)\n"
"	vec3 far = 1. - smoothstep(vec3(3., 11., 44.), vec3(8., 32., 130.), vec3(px));\n"
"	float rough = (Hash(floor(xy / 4.)) - 0.5) * far.x * 0.36 + (Hash(floor(xy / 16.) + 31.) - 0.5) * far.y * mix(0.08, 0.34, smoothstep(0.6, 3., px)) + (Hash(floor(xy / 64.) + 77.) - 0.5) * far.z * 0.28 * smoothstep(3., 11., px);\n"
"	float grain = mix(0.5, Hash(floor(xy)), seen.x), tuft = mix(0.5, Noise(xy / 7.), seen.y), patch_ = mix(0.5, Noise(xy / 34. + 7.), seen.z);\n"
"	float field = mix(0.5, Noise(xy / 190. + 3.), seen.w), wide = Noise(xy / 1400. + 11.), wider = Noise(xy / 6200. + 5.);\n"
"	vec2 mapat = ((xy - Place.xy) / Place.z + 0.5) / vec2(textureSize(Map, 0).xy);\n"
"	vec4 there = textureLod(Map, vec3(mapat, 0.), 0.), more = textureLod(Map, vec3(mapat, 1.), 0.), hand = textureLod(Map, vec3(mapat, 2.), 0.);\n"
"	float ground = At(Heights, xy, cell), level = Level(xy / cell);\n"
"	vec2 told = 1. - smoothstep(vec2(20., 110.), vec2(60., 330.), vec2(sqrt(length(dFdx(in_pos)) * length(dFdy(in_pos)))));\n"
"	Look look = FPA_LookOf(there, more, hand, in_pos.z, mix(0.5, Noise(xy / 34. + 7.), told.x), mix(0.5, Noise(xy / 190. + 3.), told.y), mix(0.5, Noise(xy / 26. + 17.), told.x), tuft, 0.25 * (1. - told.x));\n"
"	// meadow: greener and rank where it lies low and damp, thin and straw-colored on the heights\n"
"	float dry = clamp(look.straw * 0.6 - 0.12 * hand.y + 0.24 + 0.5 * (wide - 0.5) + 0.5 * (field - 0.5) + 0.45 * (wider - 0.5) + 0.25 * (patch_ - 0.5) + 0.7 * rough + 0.2 * more.z, 0., 1.);\n"
"	float near_ = FPAGridSize.w == 3 ? FPA_Stands(xy) : 0.;	// round the player its blades stand\n"
"	vec3 col = mix(vec3(0.068, 0.078, 0.044), vec3(0.165, 0.138, 0.086), dry);\n"
"	// elsewhere the same grass from afar: as green or as brown as the year has made it\n"
"	vec3 blades = mix(vec3(0.185, 0.198, 0.115), vec3(0.285, 0.252, 0.170), clamp(max(Meadow.x - 0.2 * hand.y, look.straw) + 0.9 * (dry - 0.45), 0., 1.));\n"
"	blades = mix(blades, vec3(0.29, 0.255, 0.185), clamp(Meadow.z * 1.35, 0., 1.));\n"
"	blades *= mix(1., 0.68, smoothstep(0.1, 0.6, dot(EyePos - in_pos, front) / away));	// (looked down on, the shade between them shows)\n"
"	col = mix(col, blades, Meadow.y * look.grass * (1. - 0.75 * near_ * (1. - smoothstep(350., 1100., distance(EyePos, in_pos)))));\n"
"	// round the towns, strips of field: stubble, turned earth, green rye\n"
"	if (there.w > 0.01)\n"
"	{\n"
"		vec2 big = floor((xy + 500. * (Noise(xy / 2600.) - 0.5)) / vec2(4200., 3400.));\n"
"		vec2 way = Hash(big) < 0.5 ? vec2(0.97, 0.24) : vec2(-0.24, 0.97);\n"
"		float strip = Hash(vec2(floor(dot(xy, way) / 310.), big.x * 7. + big.y));\n"
"		vec3 crop = strip < 0.3 ? vec3(0.150, 0.124, 0.074) : strip < 0.55 ? vec3(0.092, 0.075, 0.054) : strip < 0.75 ? vec3(0.076, 0.090, 0.046) : col;\n"
"		col = mix(col, crop * (0.9 + 0.2 * Hash(big + strip)), step(0.5, there.w + 0.9 * (field - 0.5) + 0.7 * (wide - 0.5)) * 0.8 * (1. - smoothstep(60., 260., px)));\n"
"	}\n"
"	// swamp: sedge and black mud between the pools\n"
"	col = mix(col, mix(vec3(0.088, 0.076, 0.056), vec3(0.150, 0.138, 0.084), smoothstep(0.35, 0.65, 0.5 * patch_ + 0.5 * field)), 0.5 * more.x);\n"
"	col *= (0.62 + 0.36 * tuft + 0.40 * grain) * (1. + 1.5 * rough);\n"
"	col = mix(col, mix(vec3(0.030, 0.036, 0.024), vec3(0.070, 0.078, 0.042), 0.5 * patch_ + 0.5 * tuft), there.z * smoothstep(1500., 6000., away));\n"
"	// the bare grounds, as they are drawn underfoot (world_fragment_shader), each dot of them till the eye can't tell it, then what they are on the whole\n"
"	float dots = FPA_Dots(in_pos), ragged = mix(0.5, FPA_SnowNoise(xy / 4.) * 0.4 + FPA_SnowNoise(xy / 13. + 3.) * 0.35 + FPA_SnowHash(floor(xy) + 91.) * 0.25, dots);\n"
"	float bare = 1. - smoothstep(0.04, 0.6, look.grass), clods = mix(0.5, FPA_SnowNoise(xy / 9.) * 0.5 + FPA_SnowNoise(xy / 23.) * 0.35 + FPA_SnowHash(floor(xy)) * 0.15, dots);\n"
"	float soft = 0.15 * (1. - dots);\n"
"	vec4 shows = smoothstep(vec4(ragged * 0.75 - soft), vec4(ragged * 0.75 + 0.25 + soft), vec4(look.earth, look.sand, look.stony, look.litter));\n"
"	shows.x = max(shows.x, 0.95 * smoothstep(clods * 0.7 - soft, clods * 0.7 + 0.3 + soft, bare));\n"
"	if (shows.w > 0.)\n"
"		col = mix(col, FPA_LitterSeen(xy, dots), shows.w * (1. - smoothstep(1500., 6000., away) * there.z));\n"
"	if (shows.x > 0.)\n"
"		col = mix(col, FPA_EarthSeen(xy, smoothstep(0.05, 0.5, look.cracked), dots), shows.x * (1. - shows.w));\n"
"	if (shows.y > 0.)\n"
"		col = mix(col, FPA_SandSeen(xy, dots), shows.y);\n"
"	if (shows.z > 0.)\n"
"		col = mix(col, FPA_StonySeen(xy, dots), shows.z);\n"
"	// earth shows on steep sides, stone on the steepest and on the high mountains\n"
"	float steep = length(slope) + 0.25 * (patch_ - 0.5) + 0.18 * (tuft - 0.5);\n"
"	float height = in_pos.z + 2600. * (wide - 0.5) + 900. * (field - 0.5);\n"
"	vec3 earth = mix(vec3(0.095, 0.080, 0.060), vec3(0.205, 0.172, 0.128), clamp(0.4 * grain + 0.3 * tuft + 0.3 * field + 1.2 * rough, 0., 1.));\n"
"	// stone lies in beds that tilt; gullies and scree run down across them\n"
"	float beds = Noise(vec2((in_pos.z + 0.22 * in_pos.x - 0.13 * in_pos.y) / 150. + 5. * field + 2. * patch_, wide * 9.)), scree = Noise(xy / 420. + 3. * wide);\n"
"	vec3 stone = mix(vec3(0.072, 0.068, 0.062), vec3(0.26, 0.245, 0.215), clamp(0.18 * grain + 0.14 * tuft + 0.14 * patch_ + 0.34 * beds + 0.24 * scree + 1.2 * rough - 0.04, 0., 1.));\n"
"	col = mix(col, earth, smoothstep(0.55, 0.75, steep + 0.5 * rough + 0.3 * (field - 0.5)));\n"
"	col = mix(col, stone, max(smoothstep(0.8, 1.05, steep), more.y * smoothstep(5500., 9500., height)));\n"
"	// the shore's gravel, and the roads: a cart's width of trodden earth\n"
"	col = mix(col, stone * 0.8, smoothstep(15., 3., ground - level + 12. * (patch_ - 0.5)) * (1. - more.x));\n"
"	float road = length(there.xy) * 3200.;\n"
"	if (length(there.xy) < 0.5)\n"
"	{	// trodden bare, whatever ground it goes over (fpa_far.c FPA_FarMats)\n"
"		vec3 way = FPA_EarthSeen(xy, smoothstep(0.05, 0.5, look.cracked), dots);\n"
"		way = mix(way, FPA_SandSeen(xy, dots) * 0.84, shows.y);\n"
"		way = mix(way, FPA_StonySeen(xy, dots), 0.55 * shows.z);\n"
"		col = mix(col, way, smoothstep(76. + px, 52., road + 34. * (patch_ - 0.5) + 14. * (tuft - 0.5)) * min(1., 90. / px));\n"
"	}\n"
"	// snow that never goes, high up\n"
"	float cap = smoothstep(13200., 15200., height + 2600. * front.y + 2600. * (scree - 0.5) + 2400. * (beds - 0.5) + 1500. * rough) * smoothstep(0.56, 0.72, front.z + 0.12 * (beds - 0.5) + 0.2 * rough);\n"
"	col = mix(col, vec3(0.72, 0.74, 0.78) * (0.84 + 0.12 * scree + 0.12 * patch_ + 0.3 * rough), cap);\n"
"	float snow = 0.;\n"
"	if (FPAClouds.w > 0.5 && front.z > 0.35)\n"
"	{\n"
"		float n = Noise(xy / 72.) * 0.6 + Noise(xy / 19. + 5.3) * 0.3 + grain * 0.1, c = pow(clamp(FPAClouds.w / 15., 0., 1.), 0.6) * smoothstep(0.35, 0.65, front.z), k = c * 1.2 - 0.1;\n"
"		float soft = 0.025 + 0.5 * smoothstep(8., 60., px);\n"
"		snow = (1. - smoothstep(k - soft, k + soft, n)) * (0.7 + 0.3 * c);\n"
"		col = mix(col, vec3(0.95, 0.96, 1.) * (0.72 + 0.28 * (0.6 * Noise(xy / 150. + 9.1) + 0.4 * patch_)) * (0.86 + 0.14 * grain), snow);\n"
"	}\n"
"	// the light: the sun or the moon where no hill stands before it, and the sky's\n"
"	float shade = At(Shades, xy, cell), lit = smoothstep(-6. - 0.4 * cell, 6. + 0.4 * cell, in_pos.z - shade);\n"
"	vec3 sun = FPASunColor.rgb * max(dot(FPASun.xyz, front), 0.) + FPAMoonColor.rgb * max(dot(FPAMoon.xyz, front), 0.);\n"
"	vec3 light = sun * lit + vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * front.z);\n"
"	light += (FPASkyLight.rgb * (0.6 + 0.4 * front.z) + (FPASunColor.rgb * max(FPASun.z, 0.)) * vec3(0.05, 0.05, 0.03)) * FPABounce.x;\n"
"	if (FPAGridSize.w == 3)\n"
"	{	// near the player as the grass is lit: trees' shadows, torches\n"
"		if (near_ > 0.)\n"
"		{\n"
"			vec4 l = textureLod(FPAGrassLight, (xy - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy)), 0.);\n"
"			light = mix(light, FPASunColor.rgb * max(dot(FPASun.xyz, front), 0.) * lit * l.a + l.rgb + vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * front.z), near_);\n"
"		}\n"
"	}\n"
"	light = min(light, 1.) * 2.;\n"
"	light = mix(light, min(light, 0.6) + 0.35 * (1. - exp(-max(light - 0.6, 0.) / 0.35)), snow);\n"
"	col = clamp(col * light, 0., 1.);\n"
"	if (ground < level)\n"
"	{	// a lake, a river or the sea: the sky in it, broken by small waves, over dark water\n"
"		vec3 land = col;\n"
"		vec3 eye = (in_pos - EyePos) / away;\n"
"		vec2 t = xy + Time * vec2(9., 14.);\n"
"		vec2 wave = vec2(Noise(t / 11.) - Noise(t / 11. + vec2(0.4, 0.)), Noise(t / 11. + 9.) - Noise(t / 11. + vec2(9., 9.4))) * seen.y * 0.35\n"
"			+ vec2(Noise(t / 60.) - Noise(t / 60. + vec2(0.3, 0.)), Noise(t / 60. + 5.) - Noise(t / 60. + vec2(5., 5.3))) * seen.z * 0.22;\n"
"		vec3 up = normalize(vec3(wave, 1.)), back = reflect(eye, up);\n"
"		back.z = abs(back.z);\n"
"		float mirror = 0.02 + 0.98 * pow(1. - max(dot(-eye, up), 0.), 5.);\n"
"		mirror *= 0.75;	// waves too small to see turn some of it away\n"
"		vec3 deep = mix(vec3(0.060, 0.062, 0.042), vec3(0.020, 0.032, 0.034), smoothstep(0., 130., level - ground)) * light;\n"
"		col = mix(deep, mix(FPASkyHorizon.rgb, FPASkyZenith.rgb, smoothstep(0., 0.6, back.z)), mirror);\n"
"		col += (FPASunColor.rgb * pow(max(dot(back, FPASun.xyz), 0.), 180.) * step(0., FPASun.z) + FPAMoonColor.rgb * pow(max(dot(back, FPAMoon.xyz), 0.), 180.)) * 1.5 * lit;\n"
"		col = mix(land, col, textureLod(Waters, vec3((xy / cell + 0.5) / float(FAR_N), in_ring), 0.).g);	// a river narrower than the squares here\n"
"	}\n"
"	// the air between: far hills pale toward the sky behind them\n"
"	float air = 1. - exp(-pow(away / 28. / 9000., 1.15));\n"
"	col = mix(col, mix(FPASkyHorizon.rgb, FPASkyZenith.rgb, 0.25), air);\n"
"	out_fragcolor = vec4(ApplyFog(col, in_pos - EyePos), 1.);\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"}\n";

// how high the shadow of the hills stands over each corner of a ring
static const char fpa_farshade_compute_shader[] =
"#define FAR_N 160\n"
"#define FAR_LEVELS 9\n"
"#define FAR_CELL 16.\n"
"layout(local_size_x=8, local_size_y=8) in;\n"
"layout(binding=0) uniform sampler2DArray Heights;\n"
"layout(r32f, binding=0) uniform writeonly image2DArray Shades;\n"
"layout(location=0) uniform int Ring;\n"
"layout(location=1) uniform vec4 Toward;	// the sun, and how far the highest land stands over the lowest\n"
"layout(location=2) uniform vec4 Mid[FAR_LEVELS];	// each ring's middle, in its squares, and how wide those are\n"
"void main()\n"
"{\n"
"	ivec2 t = ivec2(gl_GlobalInvocationID.xy), m = ivec2(Mid[Ring].xy) - FAR_N / 2;\n"
"	ivec2 c = m + ((t - m) % FAR_N + FAR_N) % FAR_N;	// the corner kept there\n"
"	float cell = Mid[Ring].z, high = -1e5, flat_ = length(Toward.xy);\n"
"	vec2 at = vec2(c) * cell;\n"
"	if (Toward.z > 0. && flat_ > 0.01)\n"
"	{\n"
"		vec2 dir = Toward.xy / flat_;\n"
"		float up = Toward.z / flat_, d = cell * 1.5;\n"
"		int ring = Ring;\n"
"		for (int i = 0; i < 56; i++, d *= 1.12, d += cell * 0.5)\n"
"		{\n"
"			vec2 p = at + dir * d;\n"
"			while (ring < FAR_LEVELS - 1 && (Mid[ring].z < d * 0.06 || any(greaterThan(abs(p / Mid[ring].z - Mid[ring].xy), vec2(float(FAR_N / 2 - 2))))))\n"
"				ring++;\n"
"			if (any(greaterThan(abs(p / Mid[ring].z - Mid[ring].xy), vec2(float(FAR_N / 2 - 2)))) || d * up > Toward.w)\n"
"				break;\n"
"			high = max(high, textureLod(Heights, vec3((p / Mid[ring].z + 0.5) / float(FAR_N), float(ring)), 0.).r - d * up);\n"
"		}\n"
"	}\n"
"	imageStore(Shades, ivec3(t, Ring), vec4(high));\n"
"}\n";

// fpa: a tree's picture from one side, and trees drawn as those (fpa_trees.c)
static const char fpa_treepic_vertex_shader[] =
"layout(location=0) in vec2 in_uv;\n"
"layout(std430, binding=2) restrict readonly buffer BlendShapeBuffer\n"
"{\n"
"	uvec2 PackedPosNor[];\n"
"};\n"
"layout(location=0) uniform vec4 Scale;	// the model's, and its half width\n"
"layout(location=1) uniform vec4 Origin;	// and whether near is 1\n"
"layout(location=2) uniform vec4 Side;	// where it is seen from\n"
"layout(location=3) uniform vec4 High;	// its lowest and highest\n"
"layout(location=0) out vec2 out_uv;\n"
"layout(location=1) out vec3 out_nrm;\n"
"layout(location=2) out float out_near;\n"
"void main()\n"
"{\n"
"	uvec2 data = PackedPosNor[gl_VertexID];\n"
"	vec3 p = vec3((data.xxx >> uvec3(0, 8, 16)) & 255u) * Scale.xyz + Origin.xyz;\n"
"	float near = dot(p.xy, Side.xy) / (Scale.w * 1.5);\n"
"	out_uv = in_uv;\n"
"	out_near = near * 0.5 + 0.5;\n"
"	out_nrm = unpackSnorm4x8(data.y).xyz;\n"
"	gl_Position = vec4(dot(p.xy, vec2(-Side.y, Side.x)) / Scale.w, 2. * (p.z - High.x) / (High.y - High.x) - 1., Origin.w > 0.5 ? 0.5 + 0.5 * near : -near, 1.);\n"
"}\n";

static const char fpa_treepic_fragment_shader[] =
"layout(binding=0) uniform sampler2D Tex;\n"
"layout(location=0) in vec2 in_uv;\n"
"layout(location=1) in vec3 in_nrm;\n"
"layout(location=2) in float in_near;\n"
"layout(location=0) out vec4 out_color;\n"
"layout(location=1) out vec4 out_face;	// how it faces, how near it is\n"
"void main()\n"
"{\n"
"	vec4 c = textureLod(Tex, in_uv, 0.);\n"
"	if (c.a < 0.666)\n"
"		discard;\n"
"	vec3 n = normalize(in_nrm);\n"
"	out_color = vec4(sqrt(c.rgb), 1.);\n"
"	out_face = vec4(n * 0.5 + 0.5, in_near);\n"
"}\n";

// how much of the sun, the moon and the sky comes to a place of a far tree, half as wide as that, seen that way
#define FPA_TREE_LIGHT \
"layout(binding=2) uniform sampler2DArray Shades;\n"\
"layout(location=19) uniform int Hills;\n"\
"layout(location=20) uniform vec4 Mid[9];\n"\
"vec3 FPA_TreeLight(vec3 at, vec3 way, float wide, float shades)\n"\
"{\n"\
"	vec3 light = vec3(1.), in_grid = (at - FPAGrid.xyz) / FPAGrid.w;\n"\
"	if (FPASun.w != 0. && FPAGridSize.w != 0 && all(greaterThan(in_grid, vec3(1.))) && all(lessThan(in_grid, vec3(FPAGridSize.xyz) - 1.)))\n"\
"	{\n"\
"		vec3 out_ = at + way * wide * 0.35;\n"\
"		light.x = FPASun.z > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(out_ + FPASun.xyz * (9. + 0.35 * wide)) ? 1. : 0.;\n"\
"		light.y = FPAMoon.z > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_SkyVisible(out_ + FPAMoon.xyz * (9. + 0.35 * wide), FPAMoon.xyz) ? 1. : 0.;\n"\
"		light.z = mix(1., 0.35 + 0.65 * FPA_SkyOpen(at + vec3(0., 0., 9.)), 0.4 + 0.6 * shades);\n"\
"	}\n"\
"	if (Hills != 0)\n"\
"		for (int i = 0; i < 9; i++)\n"\
"			if (all(lessThan(abs(at.xy / Mid[i].z - Mid[i].xy), vec2(70.))))\n"\
"			{\n"\
"				float shade = textureLod(Shades, vec3((at.xy / Mid[i].z + 0.5) / 160., float(i)), 0.).r;\n"\
"				light.x *= smoothstep(-6. - 0.4 * Mid[i].z, 6. + 0.4 * Mid[i].z, at.z - shade);\n"\
"				break;\n"\
"			}\n"\
"	return light;\n"\
"}\n"
// how far off it is a picture and no model, 0-1, by how large it is: it goes over bit by bit
#define FPA_TREE_GOES \
"layout(location=31) uniform float Full;	// times that size (fpa_trees.c TreeFull)\n"\
"float FPA_TreeGoes(float size, float far)\n"\
"{\n"\
"	float till = min(size * Full, 8000.);\n"\
"	return till > 0. ? smoothstep(0.86 * till, till, far) : 1.;\n"\
"}\n"
// where in the crown a dot is: the side to the sun and the top are lit, what lies deep or behind is dark.
// side: how far from the middle, up: 0 its foot, 1 its top
#define FPA_TREE_SHADE \
"layout(location=19) uniform int Hills;\n"\
"vec4 FPA_TreeShade(vec3 color, vec3 n, vec3 in_crown, float side, float up, vec2 clumps, float dice, bool clumped, vec3 falls, float shades, vec3 pos)\n"\
"{\n"\
"	float clump = 0.3 * (dice - 0.5);\n"\
"	if (clumped)\n"\
"	{	// clumps of leaves before one another\n"\
"		vec2 bi = floor(clumps), bf = smoothstep(0., 1., clumps - bi);\n"\
"		vec4 h4 = fract(sin(vec4(dot(bi, vec2(12.99, 78.23)), dot(bi + vec2(1., 0.), vec2(12.99, 78.23)), dot(bi + vec2(0., 1.), vec2(12.99, 78.23)), dot(bi + 1., vec2(12.99, 78.23)))) * 437.585);\n"\
"		clump += 1.3 * (mix(mix(h4.x, h4.y, bf.x), mix(h4.z, h4.w, bf.x), bf.y) - 0.5);\n"\
"	}\n"\
"	// (set by the same trees lit dot by dot, chat 107: with less, far trees had half the sun of near ones)\n"\
"	float own = smoothstep(-0.68, 0.36, dot(in_crown, FPASun.xyz) + clump), open = 0.13 + 0.8 * smoothstep(-0.7, 1.15, in_crown.z + 0.35 * length(in_crown.xy) + clump);\n"\
"	float ownm = smoothstep(-0.25, 0.95, dot(in_crown, FPAMoon.xyz) + clump);\n"\
"	// the trunk below the crown stands in the open, all but for a high sun\n"\
"	float trunk = (1. - smoothstep(0.1, 0.3, up)) * (1. - smoothstep(0.25, 0.5, side));\n"\
"	open = max(open, 0.6 * trunk);\n"\
"	own = max(own, trunk * (0.75 - 0.5 * max(FPASun.z, 0.)));\n"\
"	open = mix(0.9, open, shades);\n"\
"	own = mix(1., own, shades);\n"\
"	vec3 light = FPASunColor.rgb * max(dot(FPASun.xyz, n), 0.) * falls.x * own\n"\
"		+ FPAMoonColor.rgb * max(dot(FPAMoon.xyz, n), 0.) * falls.y * ownm\n"\
"		+ vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * n.z) * falls.z * open\n"\
"		+ (FPASkyLight.rgb * (0.6 + 0.4 * n.z) + FPASunColor.rgb * max(FPASun.z, 0.) * vec3(0.05, 0.05, 0.03)) * FPABounce.x * open;\n"\
"	color = clamp(color * min(light, 1.) * 2., 0., 1.);\n"\
"	float away = length(pos), air = Hills != 0 ? 1. - exp(-pow(away / 28. / 9000., 1.15)) : 0.;\n"\
"	color = mix(color, mix(FPASkyHorizon.rgb, FPASkyZenith.rgb, 0.25), air);\n"\
"	color = ApplyFog(color, pos);\n"\
"	return vec4(color + vec3(SUPPRESS_BANDING() * ScreenDither), 1.);\n"\
"}\n"\
"float FPA_ScreenDice()\n"\
"{\n"\
"	return fract(52.9829189 * fract(dot(floor(gl_FragCoord.xy), vec2(0.06711056, 0.00583715))));\n"\
"}\n"

static const char fpa_trees_vertex_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
FPA_TREE_LIGHT
FPA_TREE_GOES
"struct Tree { vec4 at; vec4 box; };	// its foot, facing; picture, half width, height, how big\n"
"layout(std430, binding=2) restrict readonly buffer FPATreeBuffer { Tree Trees[]; };\n"
"layout(location=0) uniform int Wide;	// the wide land's own: their pictures are found by kind\n"
"layout(location=1) uniform vec4 Kinds[16];\n"
"layout(location=30) uniform vec4 Models;	// in this box the wide land's trees are models\n"
"layout(location=0) out vec3 out_uv;	// and how far between the two sides it is seen from\n"
"layout(location=1) flat out ivec3 out_side;	// those, the picture\n"
"layout(location=2) out vec3 out_pos;\n"
"layout(location=3) out vec4 out_light;	// how much of the sun, the moon and the sky comes here; how far up it is\n"
"layout(location=4) flat out vec3 out_turn;	// and how much shade it throws on itself: a tree all of it, a low bush little\n"
"layout(location=5) flat out float out_goes;\n"
"void main()\n"
"{\n"
"	int each = Wide == 2 ? 6 : 24, k = gl_VertexID % 6;	// two triangles, or eight, a tree\n"
"	Tree t = Trees[gl_VertexID / each];\n"
"	float layer = Wide != 0 ? Kinds[int(t.box.x)].x : t.box.x, up = float((gl_VertexID % each) / 6 + (k == 2 || k > 3 ? 1 : 0)) / (Wide == 2 ? 1. : 4.), side = k == 1 || k == 2 || k == 4 ? 1. : -1.;\n"
"	vec2 to = EyePos.xy - t.at.xy;\n"
"	float far = length(to);\n"
"	vec3 way = vec3(to / max(far, 1.), 0.), right = vec3(-way.y, way.x, 0.);\n"
"	float wide = t.box.y * t.box.w, high = t.box.z * t.box.w;\n"
"	vec3 foot = t.at.xyz - vec3(0., 0., Wide != 0 ? 6. * t.box.w : 0.), p = foot + right * side * wide + vec3(0., 0., up * high);\n"
"	float angle = (atan(way.y, way.x) - t.at.w) / 6.2831853 * 8., low = floor(angle);\n"
"	bool hard = Wide == 0 && fract(layer) > 0.25;	// a stone, a boat, a fence: two of its sides at once would show it twice\n"
"	out_uv = vec3(side * 0.5 + 0.5, up, hard ? step(0.5, angle - low) : angle - low);\n"
"	out_side = ivec3(int(low) & 7, (int(low) + 1) & 7, int(layer));\n"
"	out_turn = vec3(cos(t.at.w), sin(t.at.w), hard ? 0. : smoothstep(30., 230., high));\n"
"	out_pos = p - EyePos;\n"
"	out_goes = Wide == 2 ? 1. : FPA_TreeGoes(max(wide, high), far);\n"
"	gl_Position = layer < 0. || out_goes <= 0. || (Wide != 0 && (far > 86000. || (all(greaterThan(t.at.xy, Models.xy)) && all(lessThan(t.at.xy, Models.zw))))) ? vec4(2., 2., 2., 0.) : ViewProj * vec4(p, 1.);\n"
"	if (gl_Position.w == 0.)\n"
"		return;\n"
"	// its light, at a few places of it\n"
"	vec3 at = foot + right * side * wide * 0.55 + vec3(0., 0., (0.12 + 0.8 * up) * high);\n"
"	out_light = vec4(FPA_TreeLight(at, way, wide, out_turn.z), up);\n"
"}\n";

static const char fpa_trees_fragment_shader[] =
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
FPA_TREE_SHADE
"layout(binding=0) uniform sampler2DArray Colors;\n"
"layout(binding=1) uniform sampler2DArray Faces;\n"
"layout(location=0) in vec3 in_uv;\n"
"layout(location=1) flat in ivec3 in_side;\n"
"layout(location=2) in vec3 in_pos;\n"
"layout(location=3) in vec4 in_light;\n"
"layout(location=4) flat in vec3 in_turn;\n"
"layout(location=5) flat in float in_goes;\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"void main()\n"
"{\n"
"	if (in_goes < 1. && FPA_ScreenDice() >= in_goes)\n"
"		discard;\n"
"	// each dot is of the one side or the other, so it turns without a jump\n"
"	vec2 dot_ = floor(in_uv.xy * 160.);\n"
"	uvec2 die = uvec2(dot_) * uvec2(1597334677u, 3812015801u);\n"
"	uint thrown = (die.x ^ die.y) * 2246822519u;\n"
"	float dice = float((thrown ^ thrown >> 15) & 0xffffu) / 65535.;\n"
"	int side = in_uv.z > 0.2 + 0.6 * dice ? in_side.y : in_side.x;\n"
"	vec2 in_cell = clamp(in_uv.xy, 0.004, 0.996), px = vec2(length(dFdx(in_uv.xy)), length(dFdy(in_uv.xy))) * 160.;\n"
"	float level = clamp(log2(max(px.x, px.y)) - 0.25, 0., 4.);\n"
"	vec3 uv = vec3((vec2(side & 3, side >> 2) + in_cell) / vec2(4., 2.), float(in_side.z));\n"
"	vec4 c = textureLod(Colors, uv, level);\n"
"	if (c.a < 0.42)\n"
"		discard;\n"
"	vec3 color = c.rgb / c.a;\n"
"	color *= color;\n"
"	vec4 f = textureLod(Faces, uv, level) / vec4(vec3(c.a), 1.);\n"
"	vec3 n = normalize(f.xyz * 2. - 1. + 1e-3);\n"
"	n = normalize(vec3(n.x * in_turn.x - n.y * in_turn.y, n.x * in_turn.y + n.y * in_turn.x, n.z));\n"
"	vec3 way = normalize(vec3(-in_pos.xy, 0.) + 1e-3), right = vec3(-way.y, way.x, 0.);\n"
"	vec3 in_crown = right * (in_uv.x * 2. - 1.) + way * (f.w * 3. - 1.5) + vec3(0., 0., in_uv.y * 2. - 1.1);\n"
"	out_fragcolor = FPA_TreeShade(color, n, in_crown, abs(in_uv.x * 2. - 1.), in_uv.y, dot_ / 6., dice, level < 2., in_light.xyz, in_turn.z, in_pos);\n"
"}\n";

// fpa: a tree farther off than the models lit dot by dot, and nearer than the pictures: its model, lit as its picture is
#define FPA_TREE_MODEL \
"struct Tree { vec4 at; vec4 box; vec4 lies; };	// where it stands, facing; half width, lowest, height, how big; how the ground it lies along rises\n"\
"layout(std430, binding=3) restrict readonly buffer FPATreeBuffer { Tree Trees[]; };\n"

// what light comes to it, at four places round it and four heights: for all its corners it would be a hundred times the work
static const char fpa_treelight_compute_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
FPA_TREE_LIGHT
FPA_TREE_MODEL
"layout(local_size_x=16) in;\n"
"layout(std430, binding=4) restrict writeonly buffer FPATreeLightBuffer { vec4 Lights[]; };\n"
"void main()\n"
"{\n"
"	Tree t = Trees[gl_WorkGroupID.x];\n"
"	uint k = gl_LocalInvocationIndex;\n"
"	vec2 to = EyePos.xy - t.at.xy, corner = vec2(k & 1u, k >> 1 & 1u) * 2. - 1.;\n"
"	vec3 at = t.at.xyz + vec3(corner * 0.55 * t.box.x, t.box.y + (0.12 + 0.8 * float(k >> 2) / 3.) * t.box.z);\n"
"	Lights[gl_WorkGroupID.x * 16u + k] = vec4(FPA_TreeLight(at, vec3(to / max(length(to), 1.), 0.), t.box.x, t.lies.z), 0.);\n"
"}\n";

static const char fpa_treemodel_vertex_shader[] =
FRAMEDATA_BUFFER
FPA_TREE_GOES
FPA_TREE_MODEL
"layout(std430, binding=2) restrict readonly buffer BlendShapeBuffer { uvec2 PackedPosNor[]; };\n"
"layout(std430, binding=4) restrict readonly buffer FPATreeLightBuffer { vec4 Lights[]; };\n"
"layout(location=0) in vec2 in_uv;\n"
"layout(location=0) uniform vec4 Scale;	// the model's\n"
"layout(location=1) uniform vec4 Origin;\n"
"layout(location=2) uniform int First;\n"
"layout(location=0) out vec2 out_uv;\n"
"layout(location=1) out vec3 out_nrm;\n"
"layout(location=2) out vec3 out_pos;\n"
"layout(location=3) out vec4 out_light;	// and how far up it is\n"
"layout(location=4) out vec4 out_crown;	// where in it, and its clumps' second number\n"
"layout(location=5) flat out vec2 out_goes;	// and how much shade it throws on itself\n"
"void main()\n"
"{\n"
"	Tree t = Trees[First + gl_InstanceID];\n"
"	uvec2 data = PackedPosNor[gl_VertexID];\n"
"	vec3 p = (vec3((data.xxx >> uvec3(0, 8, 16)) & 255u) * Scale.xyz + Origin.xyz) * t.box.w, n = unpackSnorm4x8(data.y).xyz;\n"
"	mat2 turn = mat2(cos(t.at.w), sin(t.at.w), -sin(t.at.w), cos(t.at.w));\n"
"	float up = (p.z - t.box.y) / t.box.z;\n"
"	p.z += dot(p.xy, t.lies.xy);\n"
"	p.xy = turn * p.xy;\n"
"	n.xy = turn * n.xy;\n"
"	vec2 to = EyePos.xy - t.at.xy;\n"
"	float far = length(to);\n"
"	out_uv = in_uv;\n"
"	out_nrm = n;\n"
"	out_pos = p + t.at.xyz - EyePos;\n"
"	out_goes = vec2(FPA_TreeGoes(max(t.box.x, t.box.z), far), t.lies.z);\n"
"	out_crown = vec4(p.xy / t.box.x, up * 2. - 1.1, t.box.z / t.box.x);\n"
"	vec3 at = clamp(vec3(p.xy / t.box.x * 0.5 + 0.5, up * 3.), vec3(0.), vec3(1., 1., 3.));\n"
"	int row = min(int(at.z), 2), k = (First + gl_InstanceID) * 16 + row * 4;\n"
"	vec3 low = mix(mix(Lights[k].xyz, Lights[k + 1].xyz, at.x), mix(Lights[k + 2].xyz, Lights[k + 3].xyz, at.x), at.y);\n"
"	vec3 high = mix(mix(Lights[k + 4].xyz, Lights[k + 5].xyz, at.x), mix(Lights[k + 6].xyz, Lights[k + 7].xyz, at.x), at.y);\n"
"	out_light = vec4(mix(low, high, at.z - float(row)), up);\n"
"	gl_Position = ViewProj * vec4(p + t.at.xyz, 1.);\n"
"}\n";

static const char fpa_treemodel_fragment_shader[] =
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
FPA_TREE_SHADE
"layout(binding=0) uniform sampler2D Tex;\n"
"layout(location=0) in vec2 in_uv;\n"
"layout(location=1) in vec3 in_nrm;\n"
"layout(location=2) in vec3 in_pos;\n"
"layout(location=3) in vec4 in_light;\n"
"layout(location=4) in vec4 in_crown;\n"
"layout(location=5) flat in vec2 in_goes;\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"void main()\n"
"{\n"
"	vec4 c = texture(Tex, in_uv);\n"
"	if (c.a < 0.666 || (in_goes.x > 0. && FPA_ScreenDice() < in_goes.x))\n"
"		discard;\n"
"	uvec2 die = uvec2(ivec2(floor(in_uv * vec2(textureSize(Tex, 0))))) * uvec2(1597334677u, 3812015801u);\n"
"	uint thrown = (die.x ^ die.y) * 2246822519u;\n"
"	float dice = float((thrown ^ thrown >> 15) & 0xffffu) / 65535.;\n"
"	vec2 clumps = vec2(dot(in_crown.xy, vec2(0.8, 0.6)) + 3., in_light.w * 0.5 * in_crown.w + dot(in_crown.xy, vec2(-0.3, 0.4))) * 13.;\n"
"	out_fragcolor = FPA_TreeShade(c.rgb, normalize(in_nrm), in_crown.xyz, length(in_crown.xy), in_light.w, clumps, dice, true, in_light.xyz, in_goes.y, in_pos);\n"
"}\n";

// fpa: water on the land (fpa_water.c FPA_DrawWater)
// What light falls on the water at the land's corners, a patch of them at a time
static const char fpa_waterlight_compute_shader[] =
FRAMEDATA_BUFFER
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
FPA_LAND_READ
"layout(local_size_x=9, local_size_y=9) in;\n"
"layout(std430, binding=2) restrict readonly buffer FPAPatchBuffer { vec4 Patches[]; };\n"
"layout(binding=26) uniform sampler2D FPAWaterTex;\n"
"layout(rgba16f, binding=0) uniform writeonly image2D Light_;\n"
"layout(location=0) uniform ivec4 From;	// where the first corner's is (fpa_water.c FPA_WaterLightAt)\n"
"// what light falls there\n"
"vec3 Lit(vec3 p, vec3 n)\n"
"{\n"
"	vec3 total = vec3(0.);\n"
"	float ds = dot(FPASun.xyz, n), dm = dot(FPAMoon.xyz, n);\n"
"	if (ds > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(p + n))\n"
"		total += FPASunColor.rgb * ds * FPA_Tint;\n"
"	if (dm > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_SkyVisible(p + n, FPAMoon.xyz))\n"
"		total += FPAMoonColor.rgb * dm * FPA_Tint;\n"
"	total += vec3(0.8, 0.85, 1.) * FPASunColor.w * 0.7;\n"
"	if (FPAProbeSize.w != 0)\n"
"		total += FPA_Bounce(p, n) * FPABounce.x;\n"
"	return total;\n"
"}\n"
"void main()\n"
"{\n"
"	ivec2 c = ivec2(Patches[gl_WorkGroupID.x].xy) + ivec2(gl_LocalInvocationID.xy);\n"
"	if (any(greaterThanEqual(c, textureSize(FPAWaterTex, 0))))\n"
"		return;\n"
"	vec3 p = vec3(FPALand.xy + vec2(c) * FPALand.z, texelFetch(FPAWaterTex, c, 0).x), at = vec3(p.xy, max(p.z, FPA_LandHigh(p.xy)) + 1.5);\n"
"	vec3 light = Lit(at, vec3(0., 0., 1.));\n"
"	for (uint i = 0u; i < NumLights; i++)\n"
"	{\n"
"		Light l = Lights[i];\n"
"		vec3 d = l.origin - p;\n"
"		float len = length(d);\n"
"		if (len >= l.radius || d.z < 0. || FPA_Blocked(l.origin, at))\n"
"			continue;\n"
"		light += (l.minlight < 0. ? FPA_FlameFall(-d, p, l.radius, 0.) : FPA_LampFall(len, l.radius)) * l.color * (0.4 + 0.6 * d.z / len);\n"
"	}\n"
"	imageStore(Light_, (c + From.xy) % imageSize(Light_), vec4(light, 1.));\n"
"}\n";

static const char fpa_water_vertex_shader[] =
FRAMEDATA_BUFFER
"layout(std430, binding=2) restrict readonly buffer FPAPatchBuffer\n"
"{\n"
"	vec4 Patches[];	// each patch's first corner\n"
"};\n"
"layout(binding=26) uniform sampler2D FPAWaterTex;	// its surface, depth, speed east and north\n"
"layout(location=0) out vec3 out_pos;\n"
"layout(location=1) out vec2 out_flow;\n"
"layout(location=2) out vec3 out_light;	// what light falls on it: muddy water shows no sharp shadow\n"
"layout(location=3) out float out_breaks;	// how steeply it falls, piles up or shears there: past stones, over them\n"
"layout(binding=30) uniform sampler2D FPAWaterLight;	// what light falls on it (fpa_waterlight_compute_shader)\n"
"layout(location=12) uniform ivec4 From;	// where the first corner's is\n"
"void main()\n"
"{\n"
"	ivec2 c = min(ivec2(Patches[gl_InstanceID].xy) + ivec2(gl_VertexID % 9, gl_VertexID / 9), textureSize(FPAWaterTex, 0) - 1);\n"
"	vec4 s = texelFetch(FPAWaterTex, c, 0);\n"
"	out_pos = vec3(FPALand.xy + vec2(c) * FPALand.z, s.x);\n"
"	out_flow = s.zw;\n"
"	out_breaks = 0.;\n"
"	for (int i = 0; i < 4; i++)\n"
"	{\n"
"		vec4 o = texelFetch(FPAWaterTex, clamp(c + ivec2(i == 0 ? 1 : i == 1 ? -1 : 0, i == 2 ? 1 : i == 3 ? -1 : 0), ivec2(0), textureSize(FPAWaterTex, 0) - 1), 0);\n"
"		if (o.y > 0. && s.y > 0.)\n"
"			out_breaks = max(out_breaks, max(abs(o.x - s.x) * 0.45, length(o.zw - s.zw) * 0.035));\n"
"		else if (s.y > 0.)\n"
"			out_breaks = max(out_breaks, length(s.zw) * 0.018);\n"
"	}\n"
"	out_light = texelFetch(FPAWaterLight, (c + From.xy) % textureSize(FPAWaterLight, 0), 0).rgb;\n"
"	gl_Position = ViewProj * vec4(out_pos, 1.);\n"
"}\n";

static const char fpa_water_fragment_shader[] =
FRAMEDATA_BUFFER
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
FPA_LAND_READ
FPA_STANDS
FPA_LAND_FADES
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) in vec2 in_flow;\n"
"layout(location=2) in vec3 in_light;\n"
"layout(location=3) in float in_breaks;\n"
"layout(binding=28) uniform sampler2D FPARippleTex;	// waves and foam round the player (fpa_water.c FPA_RippleStep)\n"
"layout(location=4) uniform vec3 Ripples;	// where they begin, one over how wide they are; 0: none\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"// what stands in the water is worked out first, for one pixel of four, of nine on a high screen (FPA_MIRROR 1)\n"
"#if FPA_MIRROR\n"
"#else\n"
"layout(binding=27) uniform sampler2D FPAMirrorTex;\n"
"layout(location=0) uniform vec3 Corner;	// the picture's first pixel; the mirror has one of how many each way\n"
"#endif\n"
"float Hash(vec2 p)\n"
"{\n"
"	vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));\n"
"	q += dot(q, q.yzx + 33.33);\n"
"	return fract((q.x + q.y) * q.z);\n"
"}\n"
"// smooth noise and how it slopes\n"
"vec3 Lumps(vec2 x)\n"
"{\n"
"	vec2 i = floor(x), f = fract(x), u = f * f * (3. - 2. * f), du = 6. * f * (1. - f);\n"
"	float a = Hash(i), b = Hash(i + vec2(1., 0.)), c = Hash(i + vec2(0., 1.)), d = Hash(i + vec2(1., 1.));\n"
"	return vec3(a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y, du * (vec2(b - a, c - a) + (a - b - c + d) * u.yx));\n"
"}\n"
"// what light falls there\n"
"vec3 Lit(vec3 p, vec3 n)\n"
"{\n"
"	vec3 total = vec3(0.);\n"
"	float ds = dot(FPASun.xyz, n), dm = dot(FPAMoon.xyz, n);\n"
"	if (ds > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(p + n))\n"
"		total += FPASunColor.rgb * ds * FPA_Tint;\n"
"	if (dm > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_SkyVisible(p + n, FPAMoon.xyz))\n"
"		total += FPAMoonColor.rgb * dm * FPA_Tint;\n"
"	total += vec3(0.8, 0.85, 1.) * FPASunColor.w * 0.7;\n"
"	if (FPAProbeSize.w != 0)\n"
"		total += FPA_Bounce(p, n) * FPABounce.x;\n"
"	return total;\n"
"}\n"
"#if FPA_MIRROR\n"
"layout(binding=29) uniform sampler2D FPADepthTex;	// the scene's: water behind something needs no mirror\n"
"layout(binding=27) uniform sampler2D FPAMirrorWas;	// the last frame's mirror\n"
"layout(location=5) uniform mat4 ViewWas;\n"
"layout(location=10) uniform vec2 Wide;	// how much of the picture is used\n"
"layout(location=9) uniform int Turn;	// which blocks are worked out anew; -1: all\n"
"layout(location=0) uniform ivec4 Hide;	// the picture's first pixel; 1 or -1: which way is nearer; 0 not to be looked at; one of how many pixels each way\n"
"#endif\n"
"void main()\n"
"{\n"
"#if FPA_MIRROR\n"
"	if (Hide.z != 0)\n"
"	{\n"
"		ivec2 c = ivec2(gl_FragCoord.xy) * Hide.w + Hide.xy;\n"
"		int o = Hide.w - 1;\n"
"		vec4 z = vec4(texelFetch(FPADepthTex, c, 0).r, texelFetch(FPADepthTex, c + ivec2(o, 0), 0).r, texelFetch(FPADepthTex, c + ivec2(0, o), 0).r, texelFetch(FPADepthTex, c + o, 0).r);\n"
"		float own = 2. * fwidth(gl_FragCoord.z);\n"
"		if (Hide.z > 0 ? min(min(z.x, z.y), min(z.z, z.w)) > gl_FragCoord.z + own : max(max(z.x, z.y), max(z.z, z.w)) < gl_FragCoord.z - own)\n"
"			discard;\n"
"	}\n"
"	ivec2 block = ivec2(gl_FragCoord.xy) >> 3 & 1;\n"
"	if (Turn >= 0 && (block.x ^ block.y) + block.y * 2 != Turn)\n"
"	{\n"
"		vec4 w = ViewWas * vec4(in_pos, 1.);\n"
"		vec2 at = (w.xy / max(w.w, 1e-3) * 0.5 + 0.5) * Wide;\n"
"		if (w.w > 1. && all(greaterThanEqual(at, vec2(0.))) && all(lessThan(at, Wide)))\n"
"		{\n"
"			vec4 kept = texelFetch(FPAMirrorWas, ivec2(at), 0);\n"
"			if (kept.a != 0.)\n"
"			{\n"
"				out_fragcolor = kept;\n"
"				return;\n"
"			}\n"
"		}\n"
"	}\n"
"#endif\n"
"	float deep = in_pos.z - FPA_LandHigh(in_pos.xy), out_ = FPA_LandOut(in_pos.xy);\n"
"	if (out_ >= 1.)\n"
"		discard;\n"
"	// everything in it by the unit, as the world's own grain is\n"
"	vec2 g = floor(in_pos.xy) + 0.5;\n"
"	if (deep < (FPA_MIRROR != 0 ? 0. : 0.1 + 0.4 * Hash(g)))\n"
"		discard;\n"
"	vec3 from = in_pos - EyePos;\n"
"	float far = length(from), speed = length(in_flow);\n"
"	vec3 v = from / far;\n"
"	// ripples: carried along by the stream in two turns that take over from each other, so they\n"
"	// never stretch; a little of the wind's on still water\n"
"	vec2 slope = vec2(0.);\n"
"	float foam = 0., wind = clamp(length(WindDir.xy), 0., 1.);\n"
"	vec2 along = speed > 0.5 ? in_flow / speed : vec2(1., 0.);\n"
"	for (int k = 0; k < 2; k++)\n"
"	{\n"
"		float t = Time * 0.7 + float(k) * 0.5, turn = fract(t), share = 1. - abs(2. * turn - 1.);\n"
"		vec2 q = g - in_flow * (turn - 0.5) / 0.7 + floor(t) * 7.7 + float(k) * 31.;\n"
"		vec3 a = Lumps(q / 9.), b = Lumps(q / 3.7 + 11.);\n"
"		slope += share * (a.yz / 9. * 1.6 + b.yz / 3.7 * 0.7);\n"
"		// white water lies in streaks along the stream: noise smeared that way\n"
"		if (FPA_MIRROR == 0 && speed > 9.)\n"
"			for (int i = -2; i < 3; i++)\n"
"				foam += share * 0.2 * (Lumps((q + along * float(i) * 2.2) / 2.3).x * 0.65 + a.x * 0.35);\n"
"	}\n"
"	float rush = smoothstep(8., 55., speed);\n"
"	slope *= 0.10 + 0.9 * rush;\n"
"	slope += (Lumps(g / 13. + Time * vec2(0.5, 0.35)).yz / 13. + Lumps(g / 5.3 - Time * vec2(0.55, -0.7)).yz / 5.3) * (0.25 + 0.5 * wind);\n"
"	// drops of rain: rings that widen and are gone\n"
"	float rain = FPASkyHorizon.w;\n"
"	if (rain > 0. && far < 700.)\n"
"		for (int k = 0; k < 2; k++)\n"
"		{\n"
"			vec2 q = g / 7. + float(k) * 0.5, c = floor(q);\n"
"			float h = Hash(c + float(k) * 91.), t = Time * 1.6 + h * 9., n = floor(t);\n"
"			if (Hash(c + n * 3.1) > 0.15 + 0.7 * min(rain, 1.))\n"
"				continue;\n"
"			vec2 o = (q - c - 0.3 - 0.4 * vec2(Hash(c + n), Hash(c - n))) * 7.;\n"
"			float r = length(o), at = fract(t) * 4.;\n"
"			slope += o / max(r, 0.3) * (1. - smoothstep(0.4, 1., abs(r - at))) * 0.5 * (1. - fract(t));\n"
"		}\n"
"	slope *= 1. / (1. + far / 900.);\n"
"#if FPA_MIRROR\n"
"	slope *= 1. - 0.9 * smoothstep(150., 600., far);	// far off a bank is mirrored whole, not in specks of it\n"
"#endif\n"
"	float churned = 0.;\n"
"	vec2 waves = vec2(0.);\n"
"	vec2 fine = floor(in_pos.xy * 2.) * 0.5 + 0.25, rp = (fine - Ripples.xy) * Ripples.z;	// drawn finer than the ground: it comes close to the eye\n"
"	if (Ripples.z > 0. && all(greaterThan(rp, vec2(0.01))) && all(lessThan(rp, vec2(0.99))))\n"
"	{\n"
"		vec2 e = vec2(2. * Ripples.z, 0.);\n"
"		waves = vec2(textureLod(FPARippleTex, rp + e.xy, 0.).r - textureLod(FPARippleTex, rp - e.xy, 0.).r, textureLod(FPARippleTex, rp + e.yx, 0.).r - textureLod(FPARippleTex, rp - e.yx, 0.).r) * 0.25;\n"
"		slope += waves;\n"
"		churned = textureLod(FPARippleTex, rp, 0.).g;\n"
"	}\n"
"	vec3 n = normalize(vec3(-slope, 1.));\n"
"	bool under = v.z > 0.;\n"
"	float edge = max(dot(-v, n), 0.), bright = 0.03 + 0.97 * pow(1. - edge, 5.);\n"
"#if !FPA_MIRROR\n"
"	ivec2 at = ivec2(gl_FragCoord.xy - Corner.xy) / int(Corner.z);\n"
"	vec4 back = texelFetch(FPAMirrorTex, at, 0);\n"
"	for (int i = 0; i < 4 && back.a == 0.; i++)	// at its edge: a neighbor's\n"
"	{\n"
"		ivec2 b = at + ivec2(i & 1, i >> 1) * 2 - 1;\n"
"		vec4 c = texelFetch(FPAMirrorTex, b, 0);\n"
"		if (c.a != 0.)\n"
"			back = c;\n"
"	}\n"
"	vec3 light = in_light;\n"
"	if (back.a == 0.)\n"
"		back.rgb = mix(FPASkyHorizon.rgb, FPASkyZenith.rgb, 0.4);\n"
"	light = min(light, 1.) * 2.;\n"
"	light = min(light, 0.6) + 0.35 * (1. - exp(-max(light - 0.6, 0.) / 0.35));\n"
"	// what is seen through it: less the longer the way down, brown-green with what is stirred up\n"
"	float way = deep * 1.33 / max(abs(v.z) * 0.75 + 0.33, 0.33);\n"
"	float hides = 1. - exp(-way * 0.065);\n"
"	vec3 murk = mix(vec3(0.16, 0.15, 0.085), vec3(0.085, 0.10, 0.06), smoothstep(6., 34., deep)) * light;\n"
"	if (under)\n"
"	{	// from below: the sky in a round window overhead, past its edge only the water again\n"
"		vec3 c = mix(murk * 1.6, mix(FPASkyHorizon.rgb, FPASkyZenith.rgb, 0.5) * vec3(0.62, 0.7, 0.5), smoothstep(0.5, 0.75, v.z + (slope.x + slope.y) * 0.6));\n"
"		out_fragcolor = vec4(ApplyFog(c, from), 0.95);\n"
"		return;\n"
"	}\n"
"	float a = bright + (1. - bright) * hides;\n"
"	vec3 c = (back.rgb * bright + murk * (1. - bright) * hides) / a;\n"
"	// where it hurries over the stones it breaks white\n"
"	float breaks = smoothstep(0.25, 1.1, in_breaks);\n"
"	float white = smoothstep(0.56, 0.68, foam * (0.75 + 0.35 * rush + 0.24 * breaks)) * max(smoothstep(20., 50., speed), breaks) * (0.4 + 0.6 * Hash(g + floor(Time * 6.)));\n"
"	// seen from above, waves show by the light they gather and spread, more than by the sky in them\n"
"	float gather = clamp(dot(waves, normalize(vec2(0.8, 0.6) - 2. * FPASun.xy)) * 2.4, -1., 1.) * exp(-far / 300.);\n"
"	gather *= gather > 0. ? 0.25 + 1.1 * Lumps((fine - in_flow * Time * 0.4) / 2.1).x * Lumps((fine + Time * vec2(3., 2.)) / 4.7).x * 2. : 1.;\n"
"	gather = floor(abs(gather) * 6. + Hash(fine) * 0.8) / 6. * sign(gather);\n"
"	c = gather > 0. ? mix(c, (FPASkyHorizon.rgb * 0.5 + 0.25) * light, clamp(gather, 0., 0.6)) : c * (1. + 0.6 * gather);\n"
"	a += (1. - a) * abs(gather) * 0.45;\n"
"	white = max(white, 0.7 * smoothstep(0.35, 0.85, churned * (0.55 + 0.9 * Hash(fine + floor(Time * 8.)))));\n"
"	c = mix(c, (0.62 + 0.3 * breaks) * vec3(1., 1.02, 1.) * light, white * (0.7 + 0.2 * breaks));\n"
"	a = max(a, white * (0.7 + 0.2 * breaks)) * smoothstep(0., 1.6, deep + 0.4);\n"
"	out_fragcolor = vec4(ApplyFog(c, from), a * (1. - out_));\n"
"#else\n"
"	vec3 r = reflect(v, n), back;\n"
"	r.z = abs(r.z) + 0.01;\n"
"	r = normalize(r);\n"
"	vec3 hit, side;\n"
"	ivec3 cell;\n"
"	back = mix(FPASkyHorizon.rgb, FPASkyZenith.rgb, sqrt(r.z));\n"
"	if (bright > 0.06 && !under && FPA_Cast(in_pos + vec3(0., 0., 0.5), r, 1400., hit, side, cell) && !FPA_IsSky(cell))\n"
"	{\n"
"		// the bank, the trees and the house stand in it, by the grid the light goes through\n"
"		vec3 l = min(Lit(hit, side), 1.) * 2.;\n"
"		back = ApplyFog(FPA_ColorOf(cell) * (min(l, 0.6) + 0.35 * (1. - exp(-max(l - 0.6, 0.) / 0.35))) * (0.8 + 0.4 * Hash(floor(hit.xy + hit.zz))), hit - EyePos);\n"
"	}\n"
"	else\n"
"	{\n"
"		float glint = pow(max(dot(r, FPASun.xyz), 0.), 350.) * step(0., FPASun.z);\n"
"		if (glint > 0.02 && FPA_SunVisible(in_pos + vec3(0., 0., 1.)))\n"
"			back += FPASunColor.rgb * glint * 3.;\n"
"		back += FPAMoonColor.rgb * pow(max(dot(r, FPAMoon.xyz), 0.), 250.) * 2.;\n"
"	}\n"
"	for (uint i = 0u; i < NumLights; i++)\n"
"	{\n"
"		vec3 d = Lights[i].origin - in_pos;\n"
"		float len = length(d);\n"
"		if (len < Lights[i].radius)\n"
"			back += Lights[i].color * pow(max(dot(r, d / len), 0.), 300.) * (1. - len / Lights[i].radius) * 1.5;\n"
"	}\n"
"	out_fragcolor = vec4(back, 1.);\n"
"#endif\n"
"}\n";

// fpa: how near the land is, where it isn't the wide land's
// fpa: a window as the sun sees it (fpa_sunmap.c): its glass's color, and how much it lets by
static const char fpa_sunglass_vertex_shader[] =
FRAMEDATA_BUFFER
"layout(location=0) uniform vec4 Corner[4];\n"
"layout(location=4) uniform vec4 Lead[2];	// where its texture lies\n"
"layout(location=0) out vec2 uv;\n"
"void main()\n"
"{\n"
"	vec4 p = vec4(Corner[gl_VertexID].xyz, 1.);\n"
"	uv = vec2(dot(Lead[0], p), dot(Lead[1], p));\n"
"	gl_Position = ViewProj * p;\n"
"}\n";
static const char fpa_sunglass_fragment_shader[] =
"layout(location=6) uniform vec4 Glass;		// a: how much it lets by; under 0: that, and no lead (broken)\n"
"layout(binding=14) uniform sampler2D LeadTex;\n"
"layout(location=0) in vec2 uv;\n"
"layout(location=0) out vec4 color;\n"
"void main()\n"
"{\n"
"	color = vec4(Glass.rgb, Glass.a < 0. ? -Glass.a : Glass.a * (1. - texture(LeadTex, uv).r));\n"
"}\n";

static const char fpa_landdepth_fragment_shader[] =
FRAMEDATA_BUFFER
FPA_STANDS
FPA_LAND_FADES
"layout(location=2) in vec3 in_pos;\n"
"void main()\n"
"{\n"
"	if (FPA_LandGone(in_pos.xy))\n"
"		discard;\n"
"}\n";

// fpa: only how near the world is, drawn before its light is worked out
static const char fpa_depth_fragment_shader[] =
"void main()\n"
"{\n"
"}\n";

static const char world_fragment_shader[] =
"#ifndef FPA_LAND\n"
"#define FPA_LAND 0		// 1: the land (fpa_land.c)\n"
"#endif\n"
"#if FPA_LAND\n"
"#undef BINDLESS\n"
"#define BINDLESS 0\n"
"#endif\n"
"#if BINDLESS\n"
"	#extension GL_ARB_bindless_texture : require\n"
"#else\n"
"	layout(binding=0) uniform sampler2D Tex;\n"
"	layout(binding=1) uniform sampler2D FullbrightTex;\n"
"#endif\n"
"layout(binding=2) uniform sampler2D LMTex;\n"
"\n"
FRAMEDATA_BUFFER
LIGHT_BUFFER
LIGHT_CLUSTER_IMAGE("readonly")
"\n"
FPA_GRID_FUNCS
FPA_PROBE_READ
WORLD_CALLDATA_BUFFER
WORLD_INSTANCEDATA_BUFFER
NOISE_FUNCTIONS
"\n"
"// fpa: kept light (gl_rlight.c FPA_KeepFrame): each square's faces: the tile, the\n"
"// lights in its four channels, what is kept (1 the carried light and bounce, 2 the\n"
"// torches); the tiles; bounce, 9 points a side; the torches' colors now\n"
"layout(binding=10) uniform usampler2D FPAKeepIndex;\n"
"layout(binding=6) uniform sampler2D FPATreadTex;	// how trodden the lying snow is, or the grass pressed, and how worn the grass, 0-1 (gl_rlight.c FPA_Tread)\n"
"layout(binding=16) uniform sampler2D FPAGrassTex;	// how thick the grass stands (0 where there can be none), how tall, its kind, how brown (gl_rlight.c FPA_GroundFrame)\n"
"#if FPA_LAND\n"
FPA_LAND_READ
FPA_STANDS
FPA_LAND_FADES
"layout(binding=25) uniform sampler2D FPALandMat;	// earth, sand, stony ground: how much of each shows (fpa_land.h FPA_EARTH)\n"
"layout(binding=26) uniform sampler2D FPAWaterTex;	// fpa_water.c: the water's surface, depth, speed\n"
"layout(binding=31) uniform sampler2D FPACalmTex;	// without its waves\n"
"#endif\n"
"layout(binding=11) uniform sampler2D FPAKeepAtlas;\n"
"layout(binding=12) uniform sampler2D FPAKeepBounce;\n"
"layout(std140, binding=2) uniform FPATorchUBO\n"
"{\n"
"	vec4 FPATorch[256];\n"
"};\n"
"\n"
"vec4 FPA_KeepTile(int tile, ivec2 c)\n"
"{\n"
"	return texelFetch(FPAKeepAtlas, ivec2(tile % FPAKeep.y, tile / FPAKeep.y) * (128 / FPAKeep.x) + c, 0);\n"
"}\n"
"\n"
FPA_SNOW_NOISE
"layout(location=0) flat in uint in_flags;\n"
"layout(location=1) flat in float in_alpha;\n"
"layout(location=2) in vec3 in_pos;\n"
"#if MODE == " QS_STRINGIFY (WORLDSHADER_ALPHATEST) "\n"
"	layout(location=3) centroid in vec2 in_uv;\n"
"#else\n"
"	layout(location=3) in vec2 in_uv;\n"
"#endif\n"
"layout(location=4) centroid in vec2 in_lmuv;\n"
"layout(location=5) in float in_depth;\n"
"layout(location=6) noperspective in vec2 in_coord;\n"
"layout(location=7) flat in vec4 in_styles;\n"
"layout(location=8) flat in float in_lmofs;\n"
"#if BINDLESS\n"
"	layout(location=9) flat in uvec4 in_samplers;\n"
"#endif\n"
"\n"
OIT_OUTPUT (out_fragcolor)
"\n"
"#ifndef FPA_SPOTS\n"
"#define FPA_SPOTS 0\n"
"#endif\n"
"#if FPA_SPOTS\n"
FPA_SPOTS_BUFFER
"layout(early_fragment_tests) in;\n"
"layout(r32ui, binding=6) uniform restrict uimage2D FPASpotPic;	// each pixel's spot, its place in the table\n"
"#define FPA_REMEMBER 0\n"
"#elif MODE == 0 && FPA_THIN\n"
"// fpa: remembered light. What stands between a spot and the sun, the moon or a fixed\n"
"// light hardly ever changes, so it is traced once and kept, by a number made from\n"
"// where the spot is and how it faces, for a second or two (the sun moves on), or until\n"
"// a door swings through that light. x: the spot, y: the frame | the sun | the moon,\n"
"// z, w: eight fixed lights; 255 where not yet known.\n"
"layout(early_fragment_tests) in;\n"
"layout(rgba32ui, binding=3) uniform restrict uimage2D FPACache;\n"
"#define FPA_REMEMBER 1\n"
"#else\n"
"#define FPA_REMEMBER 0\n"
"#endif\n"
"\n"
FPA_REMEMBER_FUNCS
FPA_GROUND_LOOKS
"#if FPA_LAND\n"
"vec4 FPA_LandGround(vec2 xy)\n"
"{\n"
"	return textureLod(FPALandMat, ((xy - FPALand.xy) / FPALand.z + 0.5) / vec2(textureSize(FPALandMat, 0)), 0.);\n"
"}\n"
"// dug or thrown up: how much a place is so, 0-1. Its earth is broken: clods of two sizes and crumbs,\n"
"// up to two units high (they are only shaded so, the land's corners are eight units apart)\n"
"float FPA_Dug(vec4 land)\n"
"{\n"
"	return smoothstep(0.25, 1.3, abs(land.w - land.x));\n"
"}\n"
"float FPA_Clods(vec2 g)\n"
"{\n"
"	float high = 0.;\n"
"	for (int i = 0; i < 2; i++)\n"
"	{\n"
"		vec2 q = g / (i == 0 ? 5.7 : 2.4) + float(i) * 19.7, c = floor(q);\n"
"		float most = 0.;\n"
"		for (int k = 0; k < 9; k++)\n"
"		{\n"
"			vec2 o = c + vec2(k % 3, k / 3) - 1.;\n"
"			float a = FPA_SnowHash(o + 13.), b = FPA_SnowHash(o + 29.), r = 0.3 + 0.5 * fract(a * 7. + b * 3.);\n"
"			vec2 d = q - o - 0.15 - 0.7 * vec2(a, b);\n"
"			d = vec2(d.x + d.y * (a - 0.5), d.y * (1. + 0.6 * b));	// no two the same shape\n"
"			most = max(most, r - dot(d, d) / r);\n"
"		}\n"
"		high += most * (i == 0 ? 1.9 : 0.8);\n"
"	}\n"
"	return high;\n"
"}\n"
"// how much of the sky the banks round a hole hide, finer than the light's grid can tell: 1 none\n"
"float FPA_InHole(vec3 p)\n"
"{\n"
"	const vec2 way[6] = vec2[6](vec2(1., 0.), vec2(0.5, 0.866), vec2(-0.5, 0.866), vec2(-1., 0.), vec2(-0.5, -0.866), vec2(0.5, -0.866));\n"
"	float hid = 0.;\n"
"	for (int i = 0; i < 6; i++)\n"
"		hid += min(max(max((FPA_Land(p.xy + way[i] * 9.).x - p.z) / 9., (FPA_Land(p.xy + way[i] * 20.).x - p.z) / 20.), 0.), 1.2);\n"
"	return 1. / (1. + 0.2 * hid);\n"
"}\n"
"// how a spot of it faces: bare ground is rough\n"
"vec3 FPA_LandFront(vec2 xy, vec2 slope)\n"
"{\n"
"	float dug = FPA_Dug(FPA_Land(xy));\n"
"	if (dug > 0.)\n"
"	{\n"
"		vec2 g = floor(xy) + 0.5;\n"
"		float h = FPA_Clods(g);\n"
"		// (no steeper in all than 0.5 or the land itself: by a torch alone, the sides turned from it are black)\n"
"		float most = max(length(slope), 0.5);\n"
"		slope += dug * clamp(vec2(FPA_Clods(g + vec2(1., 0.)) - h, FPA_Clods(g + vec2(0., 1.)) - h) * 0.6, -0.4, 0.4);\n"
"		slope *= min(1., most / max(length(slope), 1e-3));\n"
"	}\n"
"	vec4 m = FPA_LandGround(xy);\n"
"	vec2 rough = (vec2(FPA_SnowHash(floor(xy)), FPA_SnowHash(floor(xy) + 57.)) - 0.5) * 0.35 + (vec2(FPA_SnowNoise(xy / 3.), FPA_SnowNoise(xy / 3. + 23.)) - 0.5) * 0.5;\n"
"	return normalize(vec3(-slope + rough * clamp(m.r + 0.45 * m.g + 1.2 * m.b, 0., 1.) * (1. - 0.7 * dug), 1.));	// (dug, its clods are its roughness)\n"
"}\n"
"#endif\n"
"void main()\n"
"{\n"
"#if " QS_STRINGIFY (SHOW_WORLD_NORMALS) "\n"
"	out_fragcolor = vec4(0.5 + 0.5 * normalize(cross(dFdx(in_pos), dFdy(in_pos))), 0.75);\n"
"	return;\n"
"#endif\n"
"	vec3 fullbright = vec3(0.);\n"
"	vec2 uv = in_uv;\n"
"#if MODE == " QS_STRINGIFY (WORLDSHADER_WATER) "\n"
"	uv = uv * 2.0 + 0.125 * sin(uv.yx * (3.14159265 * 2.0) + Time);\n"
"#endif\n"
"#if BINDLESS\n"
"	sampler2D Tex = sampler2D(in_samplers.xy);\n"
"	sampler2D FullbrightTex;\n"
"	if ((in_flags & CF_USE_FULLBRIGHT) != 0u)\n"
"	{\n"
"		FullbrightTex = sampler2D(in_samplers.zw);\n"
"		fullbright = texture(FullbrightTex, uv).rgb;\n"
"	}\n"
"#else\n"
"	if ((in_flags & CF_USE_FULLBRIGHT) != 0u)\n"
"		fullbright = texture(FullbrightTex, uv).rgb;\n"
"#endif\n"
"#if DITHER >= 2\n"
"	vec4 result = texture(Tex, uv, -1.0);\n"
"#elif DITHER\n"
"	vec4 result = texture(Tex, uv, -0.5);\n"
"#else\n"
"	vec4 result = texture(Tex, uv);\n"
"#endif\n"
"\n"
"	// fpa: the centre of the texture pixel this point falls in, so traced light and its\n"
"	// falloff step along the texture's own pixels; and the side the surface faces\n"
"#if FPA_LAND\n"
"	if (FPA_LandGone(in_pos.xy))\n"
"		discard;\n"
"	vec3 fpa_pos = vec3(floor(in_pos.xy) + 0.5, in_pos.z);\n"
"	vec4 fpa_l = FPA_Land(fpa_pos.xy);\n"
"	fpa_pos.z += dot(fpa_l.yz, fpa_pos.xy - in_pos.xy);\n"
"	vec3 fpa_front = normalize(vec3(-fpa_l.yz, 1.));\n"
"	const float fpa_groundis = 1e6;	// all of it is the ground\n"
"#else\n"
"	float fpa_groundis = FPAGround.x;\n"
"	vec3 fpa_pos = in_pos;\n"
"	{\n"
"		vec2 t = in_uv * vec2(textureSize(Tex, 0));\n"
"		vec2 tx = dFdx(t), ty = dFdy(t);\n"
"		float det = tx.x * ty.y - tx.y * ty.x;\n"
"		if (abs(det) > 1e-8)\n"
"		{\n"
"			vec2 dt = floor(t) + 0.5 - t;\n"
"			vec2 s = vec2(ty.y * dt.x - ty.x * dt.y, tx.x * dt.y - tx.y * dt.x) / det;\n"
"			s = clamp(s, vec2(-64.), vec2(64.));\n"
"			fpa_pos = in_pos + dFdx(in_pos) * s.x + dFdy(in_pos) * s.y;\n"
"		}\n"
"	}\n"
"	vec3 fpa_front = normalize(cross(dFdx(in_pos), dFdy(in_pos)));\n"
"	if (dot(EyePos - in_pos, fpa_front) < 0.)\n"
"		fpa_front = -fpa_front;\n"
"#endif\n"
"\n"
"#if FPA_SPOTS == 2\n"
"	vec3 fpa_at = in_pos;\n"
FPA_FIND_SPOT
"	return;\n"
"#endif\n"
"#if FPA_SPOTS == 1\n"
"	uint fpa_spot = FPASpotLight[imageLoad(FPASpotPic, ivec2(gl_FragCoord.xy)).r];\n"
"#endif\n"
"#if FPA_REMEMBER\n"
"	ivec2 fpa_slot;\n"
"	if (FPAGridSize.w > 1)\n"
"	{\n"
"		// spots a unit wide, or a pixel where that is more\n"
"		float wide = sqrt(length(dFdx(in_pos)) * length(dFdy(in_pos)));\n"
"		uint level = uint(max(ceil(log2(max(wide, 1e-3))), 0.));\n"
"		vec3 a = abs(fpa_front);\n"
"		uint side = a.x > a.y && a.x > a.z ? (fpa_front.x > 0. ? 0u : 1u) : a.y > a.z ? (fpa_front.y > 0. ? 2u : 3u) : (fpa_front.z > 0. ? 4u : 5u);\n"
"		uvec3 k = uvec3(ivec3(floor((fpa_pos + fpa_front * 0.3) / float(1u << level))) + 16384);\n"
"		uint n = k.x * 0x9E3779B1u ^ k.y * 0x5BD1E995u ^ (k.z & 0xffffu | side << 16 | level << 20 | uint(FPABoxCount.z) << 24) * 0x85EBCA77u;\n"
"		n = (n ^ n >> 15) * 0xC2B2AE3Du;\n"
"		n ^= n >> 13;\n"
"		fpa_slot = ivec2(n & 2047u, n >> 11 & 2047u);\n"
"		uint name = (k.x * 0x27D4EB2Fu ^ k.y * 0x165667B1u ^ k.z * 0x9E3779B1u) + side + level * 8u + uint(FPABoxCount.z) * 256u;\n"
"		uvec4 was = imageLoad(FPACache, fpa_slot);\n"
"		fpa_know = true;\n"
"		fpa_since = was.y >> 16;\n"
"		if (was.x == name && !FPA_LookAgain(fpa_pos))\n"
"		{\n"
"			fpa_mem = was;\n"
"			fpa_sunmoon = was.y & 0xffffu;\n"
"		}\n"
"		else\n"
"		{\n"
"			fpa_was = was.x == name ? was.y & 0xffffu : 0xffffu;\n"
"			fpa_mem.x = name;\n"
"			fpa_since = uint(FPABoxCount.y);\n"
"			fpa_rough = fpa_was == 0xffffu;\n"
"		}\n"
"	}\n"
"#endif\n"
"	// fpa: grass pressed by steps, darker till it springs back, and worn off a way often\n"
"	// walked, first between the tufts, down to the earth (gl_rlight.c FPA_Tread)\n"
"	vec2 fpa_trod = vec2(0.);\n"
"	if (fpa_front.z > (FPA_LAND != 0 ? 0.6 : 0.9) && fpa_pos.z < fpa_groundis)\n"
"	{\n"
"		fpa_trod = textureLod(FPATreadTex, (fpa_pos.xy - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy)), 0.).rg;\n"
"		// grass dried out is straw, down to its roots; where it is thin or dead the earth shows\n"
"		float fpa_bare = 0.;\n"
"		vec4 grows = fpa_pos.z < fpa_groundis - 22. ? texelFetch(FPAGrassTex, ivec2(floor((fpa_pos.xy - FPAGrid.xy) / FPAGrid.w)), 0) : vec4(0.);\n"
"		if (grows.r > 0.)\n"
"		{\n"
"			vec4 lies = textureLod(FPAGrassTex, (fpa_pos.xy - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy)), 0.);\n"
"			float grain = FPA_SnowHash(floor(fpa_pos.xy));\n"
"			// the painted grass is only what lies between the standing blades: quiet, and in their shade\n"
"			result.rgb = mix(result.rgb, textureLod(Tex, uv, 4.).rgb, 0.5) * (0.88 + 0.24 * grain) * (1. - 0.4 * lies.r * smoothstep(0.03, 0.25, lies.g));\n"
"			float lum = dot(result.rgb, vec3(0.3, 0.59, 0.11));\n"
"			float n = FPA_SnowNoise(fpa_pos.xy / 11.) * 0.8 + grain * 0.2;\n"
"			result.rgb = mix(result.rgb, lum * vec3(1.42, 1.23, 0.84), 0.85 * smoothstep(n * 0.7, n * 0.7 + 0.3, lies.a));\n"
"			// the squares' edges ragged\n"
"			vec2 off = vec2(FPA_SnowNoise(fpa_pos.xy / 6.), FPA_SnowNoise(fpa_pos.xy / 6. + 41.)) - 0.5;\n"
"			float by = texelFetch(FPAGrassTex, clamp(ivec2(floor((fpa_pos.xy + off * 14. - FPAGrid.xy) / FPAGrid.w)), ivec2(0), FPAGridSize.xy - 1), 0).r;\n"
"			fpa_bare = 1. - smoothstep(0.04, 0.6, max(lies.r, by > 0. ? by : grows.r));\n"
"		}\n"
"		if (max(fpa_trod.g, fpa_bare) > 0. && fpa_pos.z < fpa_groundis - 22.)	// the ground itself, not boards laid on it\n"
"		{\n"
"			vec2 g = fpa_pos.xy;\n"
"			float n = FPA_SnowNoise(g / 5.) * 0.45 + FPA_SnowHash(floor(g)) * 0.35 + FPA_SnowNoise(g / 17.) * 0.2;\n"
"#if FPA_LAND\n"
"			vec3 earth = FPA_EarthSeen(g, smoothstep(0.05, 0.5, 1. - 2. * FPA_LandGround(g).a), FPA_Dots(fpa_pos));\n"
"#else\n"
"			vec3 earth = FPA_Earth(g);\n"
"#endif\n"
"			float wear = smoothstep(n * 0.8, n * 0.8 + 0.12, fpa_trod.g);\n"
"			// where nothing grows, in soft patches that run together\n"
"			n = FPA_SnowNoise(g / 9.) * 0.5 + FPA_SnowNoise(g / 23.) * 0.35 + FPA_SnowHash(floor(g)) * 0.15;\n"
"			result.rgb = mix(result.rgb, earth, max(wear, 0.95 * smoothstep(n * 0.7, n * 0.7 + 0.3, fpa_bare)));\n"
"		}\n"
"		else if (fpa_trod.g > 0. && fpa_pos.z < fpa_groundis - 17.)	// a wet foot's print on boards, or a snowy one's (gl_rlight.c FPA_BoardPrint)\n"
"		{\n"
"			float k = min(fpa_trod.g * 1.3, 1.) * (0.55 + 0.45 * FPA_SnowHash(floor(fpa_pos.xy) + 13.));\n"
"			result.rgb = FPAClouds.w < 1. ? mix(result.rgb, result.rgb * vec3(0.36, 0.31, 0.26), k) : mix(result.rgb, vec3(0.60, 0.62, 0.67), k * 0.8);\n"
"		}\n"
"		if (FPAClouds.w < 1. && fpa_pos.z < fpa_groundis - 22.)\n"
"			result.rgb = mix(result.rgb, (result.rgb * 0.35 + textureLod(Tex, uv, 4.).rgb * 0.65) * 0.5, min(fpa_trod.r * 1.2, 1.) * (1. - smoothstep(0.3, 0.7, fpa_trod.g)));	// laid flat: its blades no longer stand apart\n"
"	}\n"
"#if FPA_LAND\n"
"	bool fpa_drowned;\n"
"	float fpa_soaked = 0.;\n"
"	{\n"
"		// what shows where there is no turf, the edges ragged; on a steep side the grain runs down it\n"
"		vec2 g = fpa_front.z > 0.6 ? fpa_pos.xy : vec2(abs(fpa_front.x) > abs(fpa_front.y) ? fpa_pos.y : fpa_pos.x, fpa_pos.z);\n"
"		vec4 m = FPA_LandGround(fpa_pos.xy);\n"
"		m.r = max(m.r, (1. - m.g - m.b) * (1. - smoothstep(0.55, 0.72, fpa_front.z)));	// too steep for turf to hold\n"
"		float n = FPA_SnowNoise(g / 4.) * 0.4 + FPA_SnowNoise(g / 13. + 3.) * 0.35 + FPA_SnowHash(floor(g) + 91.) * 0.25;\n"
"		vec3 k = smoothstep(vec3(n * 0.75), vec3(n * 0.75 + 0.25), m.rgb);\n"
"		float dots = FPA_Dots(fpa_pos);\n"
"		if (m.a > 0.52)\n"
"			result.rgb = mix(result.rgb, FPA_LitterSeen(g, dots), smoothstep(n * 0.7, n * 0.7 + 0.25, 2. * m.a - 1.));\n"
"		if (k.r > 0.)\n"
"			result.rgb = mix(result.rgb, FPA_EarthSeen(g, smoothstep(0.05, 0.5, 1. - 2. * m.a), dots), k.r);\n"
"		if (k.g > 0.)\n"
"			result.rgb = mix(result.rgb, FPA_SandSeen(g, dots) * mix(1., 0.84, smoothstep(0.55, 0.9, min(m.r, m.g))), k.g);\n"
"		if (k.b > 0.)\n"
"			result.rgb = mix(result.rgb, FPA_StonySeen(g, dots), k.b);\n"
"		float dug = FPA_Dug(fpa_l) * max(k.r, max(k.g, k.b));\n"
"		if (dug > 0.)\n"
"		{	// damp and darker the deeper; dark in the cracks; where the turf is cut, its black rim of roots\n"
"			float deep = fpa_l.w - fpa_l.x, high;\n"
"			vec2 fine = (floor((fpa_front.z > 0.6 ? in_pos.xy : g + vec2(0., in_pos.z - fpa_pos.z)) * 2.) + 0.5) / 2.;	// half a unit a dot\n"
"			high = FPA_Clods(fine);\n"
"			vec3 c = result.rgb * mix(1.05, 0.82, smoothstep(0., 9., deep)) * (0.6 + 0.58 * smoothstep(0.1, 1.5, high)) * (0.86 + 0.28 * FPA_SnowHash(fine * 2. + 5.));\n"
"			float rim = smoothstep(0.2, 0.7, deep + n * 0.8) * (1. - smoothstep(1.1, 2.2, deep + n * 0.8)) * clamp(1.3 - m.r - m.g - m.b + 0.35, 0., 1.);\n"
"			c = mix(c, vec3(0.085, 0.072, 0.045) * (0.7 + 0.7 * FPA_SnowHash(floor(g) + 63.)), rim * 0.75);\n"
"			result.rgb = mix(result.rgb, c * FPA_InHole(fpa_pos), dug);\n"
"		}\n"
"		// dark with wet under water and a hand above it\n"
"		vec2 fpa_wat = ((fpa_pos.xy - FPALand.xy) / FPALand.z + 0.5) / vec2(textureSize(FPAWaterTex, 0));\n"
"		vec4 w = textureLod(FPAWaterTex, fpa_wat, 0.);\n"
"		vec4 calm = textureLod(FPACalmTex, fpa_wat, 0.);\n"
"		fpa_drowned = calm.x > fpa_pos.z;\n"
"		// what was dug near the ground water is wet: a hand above it in sand and gravel, farther in earth (fpa_water.c FPA_WaterSlow)\n"
"		if (dug > 0. && calm.w > -50.)\n"
"		{\n"
"			float rise = mix(20., 5., clamp(m.g + m.b, 0., 1.)) * (0.8 + 0.4 * n), over = -calm.w;\n"
"			fpa_soaked = dug * smoothstep(rise, rise * 0.35, over);\n"
"			result.rgb *= mix(vec3(1.), vec3(0.74, 0.69, 0.64), fpa_soaked);\n"
"		}\n"
"		if (w.x > fpa_pos.z - 2.9)\n"
"			result.rgb *= mix(1., 0.62, smoothstep(-2.8, 0.2, w.x - fpa_pos.z + (n - 0.5) * 2.) * max(max(k.r, k.g), max(k.b, 0.4)));\n"
"	}\n"
"#endif\n"
"	// fpa: lying snow (the server's depth in cm, FPAClouds.w) on what faces up\n"
"	// and is open to the sky straight above: patches in a dusting, the ground\n"
"	// hidden from about 15 cm; less on a slope, none on a wall\n"
"	float fpa_snow = 0.;\n"
"	if (FPAClouds.w > 0.5 && FPAGridSize.w != 0 && fpa_front.z > 0.35\n"
"#if FPA_SPOTS == 1\n"
"		&& (fpa_spot & 1u << 30) != 0u)\n"
"#else\n"
"		&& FPA_SkyVisible(fpa_pos + fpa_front, vec3(0., 0., 1.)))\n"
"#endif\n"
"	{\n"
"		vec2 g = fpa_pos.xy;\n"
"		float n = FPA_SnowNoise(g / 72.) * 0.6 + FPA_SnowNoise(g / 19. + 5.3) * 0.3 + FPA_SnowHash(floor(g / 2.)) * 0.1;\n"
"		// deep snow lies on steeper slopes too: no peak of the noise shows through on a roof\n"
"		float c = pow(clamp(FPAClouds.w / 15., 0., 1.), 0.6) * smoothstep(0.35, mix(0.75, 0.55, clamp(FPAClouds.w / 15., 0., 1.)), fpa_front.z);\n"
"		float k = c * 1.2 - 0.1;\n"
"		float a = (1. - smoothstep(k - 0.025, k + 0.025, n)) * (0.7 + 0.3 * c);\n"
"		// trodden (gl_rlight.c FPA_Tread): a thin cover wears through to the ground, a deep one only packs, unless it was cleared\n"
"		a *= 1. - mix(min(fpa_trod.r * 1.6, 1.), smoothstep(0.92, 1., fpa_trod.r), smoothstep(4., 12., FPAClouds.w));\n"
"		// soft drifts and a coarse grain, so deep snow is not one flat sheet\n"
"		float drift = FPA_SnowNoise(g / 150. + 9.1) * 0.6 + FPA_SnowNoise(g / 45. + 2.7) * 0.4;\n"
"		vec3 snow = vec3(0.95, 0.96, 1.) * (0.72 + 0.28 * drift) * (0.86 + 0.14 * FPA_SnowHash(floor(g / 2.) + 17.));\n"
"#if FPA_LAND\n"
"		a = fpa_drowned ? 0. : a;\n"
"#endif\n"
"		result.rgb = mix(result.rgb, snow, a);\n"
"		fpa_snow = a;\n"
"	}\n"
"\n"
"#if MODE == " QS_STRINGIFY (WORLDSHADER_ALPHATEST) "\n"
"	// Note: for alpha-tested surfaces we need to compute the plane equation before discard is called,\n"
"	// otherwise we would get incorrect results for edge pixels due to invalid derivatives.\n"
"	vec4 plane;\n"
"	plane.xyz = normalize(cross(dFdx(in_pos), dFdy(in_pos)));\n"
"	plane.w = dot(in_pos, plane.xyz);\n"
"	if (result.a < 0.666)\n"
"		discard;\n"
"#endif\n"
"\n"
"	vec2 lmuv = in_lmuv;\n"
"#if DITHER\n"
"	vec2 lmsize = vec2(textureSize(LMTex, 0).xy) * 16.;\n"
"	lmuv = (floor(lmuv * lmsize) + 0.5) / lmsize;\n"
"#endif // DITHER\n"
"	vec4 lm0 = textureLod(LMTex, lmuv, 0.);\n"
"	vec3 total_light;\n"
"	if (in_styles.y < 0.) // single style fast path\n"
"		total_light = in_styles.x * lm0.xyz;\n"
"	else\n"
"	{\n"
"		vec4 lm1 = textureLod(LMTex, vec2(lmuv.x + in_lmofs, lmuv.y), 0.);\n"
"		if (in_styles.z < 0.) // 2 styles\n"
"		{\n"
"			total_light =\n"
"				in_styles.x * lm0.xyz +\n"
"				in_styles.y * lm1.xyz;\n"
"		}\n"
"		else // 3 or 4 lightstyles\n"
"		{\n"
"			vec4 lm2 = textureLod(LMTex, vec2(lmuv.x + in_lmofs * 2., lmuv.y), 0.);\n"
"			total_light = vec3\n"
"			(\n"
"				dot(in_styles, lm0),\n"
"				dot(in_styles, lm1),\n"
"				dot(in_styles, lm2)\n"
"			);\n"
"		}\n"
"	}\n"
"\n"
"#if FPA_SPOTS == 1\n"
"	vec3 fpa_lit = vec3(uvec3(fpa_spot, fpa_spot >> 10, fpa_spot >> 20) & 1023u) / 1023.;\n"
"	total_light += max(min(fpa_lit * fpa_lit, 1. - total_light), 0.);\n"
"#else\n"
"	// fpa: on a square's own faces the wall torches', the carried light's and the\n"
"	// bounce light were worked out by the chunk and are only read here\n"
"	uvec4 fpa_kept = uvec4(0u);\n"
"	ivec2 fpa_sq, fpa_chunk;\n"
"	vec2 fpa_uv;\n"
"	int fpa_face;\n"
"	uvec2 fpa_mask = uvec2(0u);\n"
"	vec3 fpa_keptlight = vec3(0.);\n"
"	if (FPAKeep.x != 0)\n"
"	{\n"
"		vec3 a = abs(fpa_front);\n"
"		int ax = a.x > 0.5 ? 0 : a.y > 0.5 ? 1 : 2;\n"
"		vec3 q = fpa_pos;\n"
"		q[ax] = in_pos[ax] + fpa_front[ax];\n"
"		fpa_face = ax * 2 + (fpa_front[ax] < 0. ? 1 : 0);\n"
"		fpa_sq = ivec2(floor(q.xy / 128.));\n"
"		if (a[ax] > 0.99 && abs(in_pos[ax] - 128. * floor(in_pos[ax] / 128. + 0.5)) < 0.25\n"
"			&& all(greaterThanEqual(fpa_sq, ivec2(0))) && all(lessThan(fpa_sq, FPAKeepAt.zw)))\n"
"		{\n"
"			fpa_uv = ax == 0 ? q.yz : ax == 1 ? q.xz : q.xy;\n"
"			fpa_uv -= 128. * floor(fpa_uv / 128.);\n"
"			fpa_chunk = min(ivec2(fpa_uv) / FPAKeep.x, ivec2(128 / FPAKeep.x - 1));\n"
"			fpa_kept = texelFetch(FPAKeepIndex, ivec2(fpa_sq.x, fpa_sq.y * 6 + fpa_face), 0);\n"
"		}\n"
"		if ((fpa_kept.w & 2u) != 0u)\n"
"		{\n"
"			fpa_mask = FPAKeepMask.xy;\n"
"			if (fpa_kept.x != 0u)\n"
"			{\n"
"				vec4 v = FPA_KeepTile(int(fpa_kept.x) - 1, fpa_chunk);\n"
"				fpa_keptlight = v.x * FPATorch[fpa_kept.y & 255u].rgb + v.y * FPATorch[fpa_kept.y >> 8].rgb +\n"
"					v.z * FPATorch[fpa_kept.z & 255u].rgb + v.w * FPATorch[fpa_kept.z >> 8].rgb;\n"
"			}\n"
"		}\n"
"		if ((fpa_kept.w & 1u) != 0u)\n"
"		{\n"
"			fpa_mask |= FPAKeepMask.zw;\n"
"			ivec2 d = abs(fpa_sq - FPAKeepAt.xy);\n"
"			if (all(greaterThanEqual(fpa_sq, FPAKeepBox.xy)) && all(lessThanEqual(fpa_sq, FPAKeepBox.zw)))\n"
"			{\n"
"				// the small moving lights, after the carried light's tiles\n"
"				const int N = 2 * " QS_STRINGIFY (FPA_KEEP_REACH) " + 1;\n"
"				vec4 v = FPA_KeepTile(FPAKeep.z + (N * N + (fpa_sq.y % N) * N + fpa_sq.x % N) * 6 + fpa_face, fpa_chunk);\n"
"				for (int i = 0; i < 4; i++)\n"
"					fpa_keptlight += v[i] * FPAKeepSmall[i].rgb;\n"
"			}\n"
"			if (max(d.x, d.y) <= FPAKeep.w)\n"
"			{\n"
"				int N = 2 * FPAKeep.w + 1;\n"
"				int slot = ((fpa_sq.y % N) * N + fpa_sq.x % N) * 6 + fpa_face;\n"
"				fpa_keptlight += FPA_KeepTile(FPAKeep.z + slot, fpa_chunk).x * FPAKeepCarried.rgb;\n"
"			}\n"
"		}\n"
"	}\n"
"\n"
"	if (NumLights > 0u)\n"
"	{\n"
"		uint i, ofs;\n"
"		ivec3 cluster_coord;\n"
"		cluster_coord.x = int(floor(in_coord.x));\n"
"		cluster_coord.y = int(floor(in_coord.y));\n"
"		cluster_coord.z = int(floor(log2(in_depth) * ZLogScale + ZLogBias));\n"
"		uvec2 clusterdata = imageLoad(LightClusters, cluster_coord).xy & ~fpa_mask;\n"
"		if ((clusterdata.x | clusterdata.y) != 0u)\n"
"		{\n"
"#if " QS_STRINGIFY (SHOW_ACTIVE_LIGHT_CLUSTERS) "\n"
"			int cluster_idx = cluster_coord.x + cluster_coord.y * LIGHT_TILES_X + cluster_coord.z * LIGHT_TILES_X * LIGHT_TILES_Y;\n"
"			total_light = vec3(ivec3((cluster_idx + 1) * 0x45d9f3b) >> ivec3(0, 8, 16) & 255) / 255.0;\n"
"#endif // SHOW_ACTIVE_LIGHT_CLUSTERS\n"
"#if MODE != " QS_STRINGIFY (WORLDSHADER_ALPHATEST) "\n"
"			// For non-alpha-tested geometry it is safe to defer the plane equation computation until it is actually needed\n"
"			vec4 plane;\n"
"			plane.xyz = normalize(cross(dFdx(in_pos), dFdy(in_pos)));\n"
"			plane.w = dot(in_pos, plane.xyz);\n"
"#endif\n"
"			vec3 dynamic_light = vec3(0.);\n"
"			for (i = 0u, ofs = 0u; i < 2u; i++, ofs += 32u)\n"
"			{\n"
"				uint mask = clusterdata[i];\n"
"				while (mask != 0u)\n"
"				{\n"
"					int j = findLSB(mask);\n"
"					mask ^= 1u << j;\n"
"					Light l = Lights[ofs + j];\n"
"					vec3 to = l.origin - fpa_pos;\n"
"					float d = length(to);\n"
"					if (d >= l.radius)\n"
"						continue;\n"
"					if (FPAGridSize.w != 0)\n"
"					{\n"
"						// fpa: an opaque surface is lit only from its front, and only if\n"
"						// nothing solid stands between the light and this point\n"
"						if (dot(l.origin - in_pos, fpa_front) <= 0.)\n"
"							continue;\n"
"						// fixed lights are numbered from 0.001 on (R_PushDlights)\n"
"						FPA_Tint = FPA_From(l.origin, fpa_pos + fpa_front, l.minlight > 0. && l.minlight < 0.5 ? int(l.minlight * 1000. + 0.5) - 1 : -1);\n"
"						if (FPA_Tint == vec3(0.))\n"
"							continue;\n"
"					}\n"
"					if (l.minlight < 0.)	// fpa: the player's own light\n"
"						dynamic_light += FPA_Tint * FPA_FlameFall(fpa_pos - l.origin, fpa_pos, l.radius, -1. - l.minlight) * l.color;\n"
"					else\n"
"						dynamic_light += FPA_LampFall(d, l.radius) * FPA_Facing(abs(dot(to, plane.xyz)) / max(d, 1e-3)) * l.color * FPA_Tint;\n"
"				}\n"
"			}\n"
"			fpa_keptlight += dynamic_light;\n"
"		}\n"
"	}\n"
"	total_light += max(min(fpa_keptlight, 1. - total_light), 0.);\n"
"	if (FPASun.w != 0. && FPAGridSize.w != 0)\n"
"	{\n"
"		// fpa: the sun and the moon, each a light from one direction, where the grid\n"
"		// is open to the sky toward them; a lightning flash where it is open above\n"
"		vec3 sky = vec3(0.);\n"
"		float ds = dot(FPASun.xyz, fpa_front);\n"
"		vec3 fpa_side = fpa_front;\n"
"		if (in_alpha < 1. && ds < 0.)	// glass glows with the sun behind it\n"
"			ds = -ds, fpa_side = -fpa_front;\n"
"		if (ds > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002)\n"
"			sky += FPASunColor.rgb * ds * FPA_Sky(0u, fpa_pos + fpa_side, FPASun.xyz);\n"
"		float dm = dot(FPAMoon.xyz, fpa_front);\n"
"		if (dm > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002)\n"
"			sky += FPAMoonColor.rgb * dm * FPA_Sky(8u, fpa_pos + fpa_front, FPAMoon.xyz);\n"
"		if (FPASunColor.w > 0.)\n"
"			sky += FPA_SkyOpen(fpa_pos + fpa_front) * vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * max(fpa_front.z, 0.));\n"
"		total_light += max(min(sky, 1. - total_light), 0.);\n"
"	}\n"
"#if FPA_REMEMBER\n"
"	if (fpa_roughly)\n"
"		fpa_since = uint(FPABoxCount.y) - 128u & 0xffffu;	// looked at well in a moment\n"
"	if (fpa_learned && fpa_know)\n"
"		imageStore(FPACache, fpa_slot, uvec4(fpa_mem.x, fpa_since << 16 | fpa_sunmoon, fpa_mem.zw));\n"
"#endif\n"
"	if (FPAProbeSize.w != 0)\n"
"	{\n"
"		// fpa: bounce light from the probes, darkened where the texel is shut in\n"
"		vec3 bounce;\n"
"		if (FPAKeepCarried.w != 0. && (fpa_kept.w & 1u) != 0u)\n"
"			bounce = textureLod(FPAKeepBounce, (vec2(fpa_sq.x, fpa_sq.y * 6 + fpa_face) * 9. + 0.5\n"
"				+ (vec2(fpa_chunk) + 0.5) * float(FPAKeep.x) / 16.) / vec2(textureSize(FPAKeepBounce, 0)), 0.).rgb;\n"
"		else\n"
"		{\n"
"			bounce = FPA_Bounce(fpa_pos, fpa_front);\n"
"			if (FPABounce.y > 0.)\n"
"				bounce *= mix(1., FPA_Openness(fpa_pos, fpa_front), FPABounce.y);\n"
"		}\n"
"		bounce *= FPABounce.x;\n"
"		total_light += max(min(bounce, 1. - total_light), 0.);\n"
"	}\n"
"#endif // FPA_SPOTS == 1\n"
"#if DITHER >= 2\n"
"	total_light = floor(total_light * 63. + 0.5) * (2./63.);\n"
"#else\n"
"	total_light *= 2.0;\n"
"#endif\n"
"	// fpa: the light on snow eased off above 0.6, at most 0.95, so sunlit snow\n"
"	// stays below white and its grain still shows\n"
"	total_light = mix(total_light, min(total_light, 0.6) + 0.35 * (1. - exp(-max(total_light - 0.6, 0.) / 0.35)), fpa_snow);\n"
"#if MODE != " QS_STRINGIFY (WORLDSHADER_ALPHATEST) "\n"
"	result.rgb = mix(result.rgb, result.rgb * total_light, result.a);\n"
"#else\n"
"	result.rgb *= total_light;\n"
"#endif\n"
"	result.rgb += fullbright;\n"
"#if FPA_LAND\n"
"	if (fpa_soaked > 0.)\n"
"	{	// wet earth shines, clod by clod: the sky at a slant, and the sun\n"
"		vec3 v = normalize(in_pos - EyePos), up = normalize(fpa_front + 0.25 * vec3(FPA_SnowHash(floor(fpa_pos.xy) + 7.) - 0.5, FPA_SnowHash(floor(fpa_pos.xy) + 31.) - 0.5, 0.)), r = reflect(v, up);\n"
"		float wet = fpa_soaked * (0.35 + 0.65 * FPA_SnowHash(floor(in_pos.xy * 2.) + 3.));\n"
"		result.rgb += total_light * vec3(0.8, 0.9, 1.) * wet * (0.03 + 0.5 * pow(1. - max(dot(-v, up), 0.), 4.)) * smoothstep(-0.1, 0.3, r.z);\n"
"		float glint = pow(max(dot(r, FPASun.xyz), 0.), 40.) * step(0., FPASun.z) * wet;\n"
"		if (glint > 0.02 && FPA_SunVisible(fpa_pos + fpa_front))\n"
"			result.rgb += FPASunColor.rgb * glint * 0.3;\n"
"	}\n"
"#endif\n"
"	result = clamp(result, 0.0, 1.0);\n"
"	result.rgb = ApplyFog(result.rgb, in_pos - EyePos);\n"
"\n"
"	result.a = in_alpha; // FIXME: This will make almost transparent things cut holes though heavy fog\n"
"	out_fragcolor = result;\n"
"#if DITHER == 1\n"
"	vec3 dpos = fwidth(in_pos);\n"
"	float farblend = clamp(max(dpos.x, max(dpos.y, dpos.z)) * 0.5 - 0.125, 0., 1.);\n"
"	farblend *= farblend;\n"
"	out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"	float luma = dot(out_fragcolor.rgb, vec3(.25, .625, .125));\n"
"	float nearnoise = tri(whitenoise01(lmuv * lmsize)) * luma * TextureDither;\n"
"	float farnoise = Fog.w > 0. ? SCREEN_SPACE_NOISE() * ScreenDither : 0.;\n"
"	out_fragcolor.rgb += mix(nearnoise, farnoise, farblend);\n"
"	out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"#endif // DITHER == 1\n"
"#if DITHER >= 2\n"
"	// nuke extra precision in 10-bit framebuffer\n"
"	out_fragcolor.rgb = floor(out_fragcolor.rgb * 255. + 0.5) * (1./255.);\n"
"#elif DITHER == 0\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Water
//
////////////////////////////////////////////////////////////////

static const char water_vertex_shader[] =
BINDLESS_VERTEX_HEADER
FRAMEDATA_BUFFER
WORLD_CALLDATA_BUFFER
WORLD_INSTANCEDATA_BUFFER
WORLD_VERTEX_BUFFER
"\n"
"layout(location=0) flat out float out_alpha;"
"layout(location=1) out vec2 out_uv;\n"
"layout(location=2) out vec3 out_pos;\n"
"#if BINDLESS\n"
"	layout(location=3) flat out uvec2 out_sampler;\n"
"#endif\n"
"\n"
"void main()\n"
"{\n"
"	Call call = call_data[DRAW_ID];\n"
"	int instance_id = GET_INSTANCE_ID(call);\n"
"	Instance instance = instance_data[instance_id];\n"
"	vec3 pos = Transform(in_pos, instance);\n"
"	gl_Position = ViewProj * vec4(pos, 1.0);\n"
"	out_uv = in_uv.xy;\n"
"	out_pos = pos - EyePos;\n"
"	out_alpha = instance.alpha < 0.0 ? call.wateralpha : instance.alpha;\n"
"#if BINDLESS\n"
"	out_sampler = call.txhandle;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char water_fragment_shader[] =
"#if BINDLESS\n"
"	#extension GL_ARB_bindless_texture : require\n"
"#else\n"
"	layout(binding=0) uniform sampler2D Tex;\n"
"#endif\n"
"\n"
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
"\n"
"layout(location=0) flat in float in_alpha;\n"
"layout(location=1) in vec2 in_uv;\n"
"layout(location=2) in vec3 in_pos;\n"
"#if BINDLESS\n"
"	layout(location=3) flat in uvec2 in_sampler;\n"
"#endif\n"
"\n"
OIT_OUTPUT (out_fragcolor)
"\n"
"void main()\n"
"{\n"
"	vec2 uv = in_uv * 2.0 + 0.125 * sin(in_uv.yx * (3.14159265 * 2.0) + Time);\n"
"#if BINDLESS\n"
"	sampler2D Tex = sampler2D(in_sampler);\n"
"#endif\n"
"	vec4 result = texture(Tex, uv);\n"
"	result.rgb = ApplyFog(result.rgb, in_pos);\n"
"	result.a *= in_alpha;\n"
"	out_fragcolor = result;\n"
"#if DITHER\n"
"	if (Fog.w > 0.)\n"
"	{\n"
"		out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"		out_fragcolor.rgb += SCREEN_SPACE_NOISE() * ScreenDither;\n"
"		out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"	}\n"
"#else\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Sky stencil mark
//
////////////////////////////////////////////////////////////////

static const char skystencil_vertex_shader[] =
BINDLESS_VERTEX_HEADER
FRAMEDATA_BUFFER
WORLD_CALLDATA_BUFFER
WORLD_INSTANCEDATA_BUFFER
WORLD_VERTEX_BUFFER
"\n"
"void main()\n"
"{\n"
"	Call call = call_data[DRAW_ID];\n"
"	int instance_id = GET_INSTANCE_ID(call);\n"
"	Instance instance = instance_data[instance_id];\n"
"	gl_Position = ViewProj * vec4(Transform(in_pos, instance), 1.0);\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Sky layers
//
////////////////////////////////////////////////////////////////

static const char sky_layers_vertex_shader[] =
BINDLESS_VERTEX_HEADER
FRAMEDATA_BUFFER
WORLD_CALLDATA_BUFFER
WORLD_INSTANCEDATA_BUFFER
WORLD_VERTEX_BUFFER
"\n"
"layout(location=0) out vec3 out_dir;\n"
"#if BINDLESS\n"
"	layout(location=1) flat out uvec4 out_samplers;\n"
"#endif\n"
"\n"
"void main()\n"
"{\n"
"	Call call = call_data[DRAW_ID];\n"
"	int instance_id = GET_INSTANCE_ID(call);\n"
"	Instance instance = instance_data[instance_id];\n"
"	vec3 pos = Transform(in_pos, instance);\n"
"	gl_Position = ViewProj * vec4(pos, 1.0);\n"
"	out_dir = pos - EyePos;\n"
"	out_dir.z *= 3.0; // flatten the sphere\n"
"#if BINDLESS\n"
"	out_samplers.xy = call.txhandle;\n"
"	out_samplers.zw = call.fbhandle;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char sky_layers_fragment_shader[] =
"#if BINDLESS\n"
"	#extension GL_ARB_bindless_texture : require\n"
"#else\n"
"	layout(binding=0) uniform sampler2D SolidLayer;\n"
"	layout(binding=1) uniform sampler2D AlphaLayer;\n"
"#endif\n"
"\n"
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
FPA_UNREFRACT_FUNCS
"\n"
"layout(location=0) in vec3 in_dir;\n"
"#if BINDLESS\n"
"	layout(location=1) flat in uvec4 in_samplers;\n"
"#endif\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"layout(binding=9) uniform sampler2D FPASkyPicture;	// fpa: the sky, drawn coarse (gl_rlight.c FPA_DrawSkyPicture)\n"
"layout(binding=23) uniform sampler2D FPAStarTex;	// gl_rlight.c FPA_MakeStars\n"
"\n"
"// the real stars (DESIGN.md, Real stars), over the sky's color c, by how much of\n"
"// their light the clouds let through. Each is a point: it lights the one screen\n"
"// pixel it falls in, by its own light, and only a bright one's glare spreads to the\n"
"// pixels round it. It is lost where its light, dimmed by the air it comes through,\n"
"// is less than the eye can tell from the sky there, by twilight and moonlight\n"
"vec3 FPA_ToLight(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045))); }\n"
"vec3 FPA_FromLight(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1. / 2.4)) - 0.055, greaterThan(c, vec3(0.0031308))); }\n"
"vec3 FPA_Stars(vec3 c, float let)\n"
"{\n"
"	vec3 d = normalize(vec3(in_dir.xy, in_dir.z / 3.));	// the vertex shader flattens the sphere\n"
"	vec3 dt = FPA_Unrefract(d), pr = dFdx(dt), pu = dFdy(dt);\n"
"	if (d.z < 0.002 || let < 0.01 || FPANightB.y < -2.)\n"
"		return c;\n"
"	const vec3 P = vec3(0., 0.6884, 0.7254);	// the pole\n"
"	vec3 X = FPANight.xyz, Y = cross(P, X), e = vec3(dot(dt, X), dot(dt, Y), dot(dt, P)), a = abs(e);\n"
"	int axis = a.x > a.y ? (a.x > a.z ? 0 : 2) : (a.y > a.z ? 1 : 2);\n"
"	ivec2 q = clamp(ivec2((vec2(e[(axis + 1) % 3], e[(axis + 2) % 3]) / a[axis] * 0.5 + 0.5) * 64.), ivec2(0), ivec2(63));\n"
"	int at = ((axis * 2 + int(e[axis] < 0.)) * 64 + q.y) * 64 + q.x;\n"
"	vec2 list = texelFetch(FPAStarTex, ivec2(at & 255, at >> 8), 0).xy;\n"
"	if (list.y == 0.)\n"
"		return c;\n"
"	float up = degrees(asin(d.z)), air = 1. / (d.z + 0.50572 * pow(up + 6.07995, -1.6364));	// Kasten and Young\n"
"	// the moonlit sky this way, and the faintest star seen in it (gl_rlight.c FPA_SetNight)\n"
"	float cm = clamp(dot(d, FPAMoon.xyz), -1., 1.);\n"
"	float sky = FPANight.w + FPANightB.x * (229087. * (1.06 + cm * cm) + pow(10., 6.15 - degrees(acos(cm)) / 40.));\n"
"	float v = 20.7233 - log(sky / 34.08) / 0.92104, faintest = v > 18. ? 0.426 * v - 2.875 : 4.793 - 0.6 * (18. - v);\n"
"	float rr = dot(pr, pr), uu = dot(pu, pu), ru = dot(pr, pu), det = 1. / max(rr * uu - ru * ru, 1e-20);\n"
"	vec3 sum = vec3(0.);\n"
"	for (int i = 0; i < int(list.y); i++)\n"
"	{\n"
"		int j = int(list.x) + i;\n"
"		vec4 s = texelFetch(FPAStarTex, ivec2(j & 255, j >> 8), 0);\n"
"		vec3 o = s.x * X + s.y * Y + s.z * P - dt;\n"
"		vec2 k = vec2(dot(o, pr), dot(o, pu));\n"
"		k = floor(vec2(uu * k.x - ru * k.y, rr * k.y - ru * k.x) * det + 0.5) / FPANightB.z;	// pixels from the one it falls in\n"
"		float r = dot(k, k);\n"
"		if (r > 12.)\n"
"			continue;\n"
"		float mag = floor(s.w / 512.) / 100. - 2., bv = mod(s.w, 512.) / 100. - 1.;\n"
"		float m = mag + 0.25 * (air - 1.);\n"
"		float light = pow(10., -0.4 * (m - 2.1)) * pow(1. + 2.3 * r, -1.75) * smoothstep(-0.3, 0.7, faintest - m);\n"
"		// its color: blue-white to orange, told by the eye only in the brighter ones\n"
"		vec3 tint = bv < 0.4 ? mix(vec3(0.62, 0.74, 1.), vec3(1., 0.98, 0.96), clamp((bv + 0.3) / 0.7, 0., 1.)) : mix(vec3(1., 0.98, 0.96), vec3(1., 0.62, 0.32), clamp((bv - 0.4) / 1.4, 0., 1.));\n"
"		tint = mix(tint, vec3(0.94, 0.96, 1.), smoothstep(1.5, 4.5, mag)) * mix(vec3(1.), vec3(1., 0.8, 0.6), clamp((air - 2.) / 12., 0., 1.));\n"
"		sum += tint * light;\n"
"	}\n"
"	return FPA_FromLight(min(FPA_ToLight(c) + sum * let, 1.));\n"
"}\n"
"void main()\n"
"{\n"
"#if BINDLESS\n"
"	sampler2D SolidLayer = sampler2D(in_samplers.xy);\n"
"	sampler2D AlphaLayer = sampler2D(in_samplers.zw);\n"
"#endif\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		ivec2 q = ivec2(floor((gl_FragCoord.xy - FPASkyView.xy) / FPASkyView.w));\n"
"		vec4 sky = texelFetch(FPASkyPicture, clamp(q, ivec2(0), textureSize(FPASkyPicture, 0) - 1), 0);\n"
"		out_fragcolor = vec4(FPA_Stars(sky.rgb, sky.a), 1.);\n"
"		return;\n"
"	}\n"
"	vec2 uv = normalize(in_dir).xy * (189.0 / 64.0);\n"
"	vec4 result = texture(SolidLayer, uv + Time / 16.0);\n"
"	vec4 layer = texture(AlphaLayer, uv + Time / 8.0);\n"
"	result.rgb = mix(result.rgb, layer.rgb, layer.a);\n"
"	result.rgb = mix(result.rgb, SkyFog.rgb, SkyFog.a);\n"
"	out_fragcolor = result;\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Skybox cubemap
//
////////////////////////////////////////////////////////////////

static const char sky_cubemap_vertex_shader[] =
BINDLESS_VERTEX_HEADER
FRAMEDATA_BUFFER
WORLD_CALLDATA_BUFFER
WORLD_INSTANCEDATA_BUFFER
WORLD_VERTEX_BUFFER
"\n"
"layout(location=0) out vec3 out_dir;\n"
"\n"
"void main()\n"
"{\n"
"	Call call = call_data[DRAW_ID];\n"
"	int instance_id = GET_INSTANCE_ID(call);\n"
"	Instance instance = instance_data[instance_id];\n"
"	vec3 pos = Transform(in_pos, instance);\n"
"	gl_Position = ViewProj * vec4(pos, 1.0);\n"
"	out_dir.x = -(pos.y - EyePos.y);\n"
"	out_dir.y =  (pos.z - EyePos.z);\n"
"	out_dir.z =  (pos.x - EyePos.x);\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char sky_cubemap_fragment_shader[] =
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
"\n"
"layout(binding=2) uniform samplerCube Skybox;\n"
"\n"
"layout(location=0) in vec3 in_dir;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"#if ANIM\n"
"	float t1 = WindPhase;\n"
"	float t2 = fract(t1) - 0.5;\n"
"	float blend = abs(t1 * 2.0);\n"
"	vec3 dir = normalize(in_dir);\n"
"	vec4 base = texture(Skybox, in_dir);\n"
"	vec4 layer1 = texture(Skybox, dir + t1 * WindDir);\n"
"	vec4 layer2 = texture(Skybox, dir + t2 * WindDir);\n"
"	layer1.a *= 1.0 - blend;\n"
"	layer2.a *= blend;\n"
"	layer1.rgb *= layer1.a;\n"
"	layer2.rgb *= layer2.a;\n"
"	vec4 combined = layer1 + layer2;\n"
"	out_fragcolor = vec4(base.rgb * (1.0 - combined.a) + combined.rgb, 1);\n"
"#else\n"
"	out_fragcolor = texture(Skybox, in_dir);\n"
"#endif\n"
"	out_fragcolor.rgb = mix(out_fragcolor.rgb, SkyFog.rgb, SkyFog.a);\n"
"#if DITHER\n"
"	out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"	out_fragcolor.rgb += SCREEN_SPACE_NOISE() * ScreenDither;\n"
"	out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"#else\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Skybox side
//
////////////////////////////////////////////////////////////////

static const char sky_boxside_vertex_shader[] =
"layout(location=0) uniform mat4 MVP;\n"
"layout(location=1) uniform vec3 EyePos;\n"
"\n"
"layout(location=0) in vec3 in_dir;\n"
"layout(location=1) in vec2 in_uv;\n"
"\n"
"layout(location=0) out vec3 out_dir;\n"
"layout(location=1) out vec2 out_uv;\n"
"\n"
"void main()\n"
"{\n"
"	gl_Position = MVP * vec4(EyePos + in_dir, 1.0);\n"
"	gl_Position.z = gl_Position.w; // map to far plane\n"
"	out_dir = in_dir;\n"
"	out_uv = in_uv;\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char sky_boxside_fragment_shader[] =
"layout(binding=0) uniform sampler2D Tex;\n"
"\n"
NOISE_FUNCTIONS
"\n"
"layout(location=2) uniform vec4 Fog;\n"
"layout(location=3) uniform float ScreenDither;\n"
"\n"
"layout(location=0) in vec3 in_dir;\n"
"layout(location=1) in vec2 in_uv;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	out_fragcolor = texture(Tex, in_uv);\n"
"	out_fragcolor.rgb = mix(out_fragcolor.rgb, Fog.rgb, Fog.w);\n"
"#if DITHER\n"
"	out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"	out_fragcolor.rgb += SCREEN_SPACE_NOISE() * ScreenDither;\n"
"	out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"#else\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Alias models
//
////////////////////////////////////////////////////////////////

#define ALIAS_INSTANCE_BUFFER \
"struct InstanceData\n"\
"{\n"\
"	vec4	WorldMatrix[3];\n"\
"	vec4	LightColor; // xyz=LightColor w=Alpha\n"\
"	int		Pose1;\n"\
"	int		Pose2;\n"\
"	float	Blend;\n"\
"	int		Padding;\n"\
"};\n"\
"\n"\
"layout(std430, binding=1) restrict readonly buffer InstanceBuffer\n"\
"{\n"\
"	mat4	ViewProj;\n"\
"	vec3	EyePos;\n"\
"	vec4	Fog;\n"\
"	float	ScreenDither;\n"\
"	int		FPAHim;	// fpa: 1 the player's body stands in its light, 0 it is him or what he holds\n"\
"	InstanceData instances[];\n"\
"};\n"\

////////////////////////////////////////////////////////////////

static const char alias_vertex_shader[] =
ALIAS_INSTANCE_BUFFER
"\n"
"struct PoseVertex\n"
"{\n"
"	vec3 pos;\n"
"	vec3 nor;\n"
"};\n"
"\n"
"#if POSEVERTTYPE == 1 // PV_IQM (Skeletal)\n"
"	layout(location=0) in vec3 in_pos;\n"
"	layout(location=1) in vec4 in_nor;\n"
"	layout(location=2) in vec2 in_uv;\n"
"	layout(location=3) in vec4 in_weights;\n"
"	layout(location=4) in ivec4 in_indices;\n"
"\n"
"	layout(std430, binding=2) restrict readonly buffer PoseBuffer\n"
"	{\n"
"		mat3x4 BonePoses[];\n"
"	};\n"
"\n"
"	PoseVertex GetPoseVertex(uint pose)\n"
"	{\n"
"		mat3x4 blendmat = BonePoses[pose + in_indices.x] * in_weights.x;\n"
"		blendmat += BonePoses[pose + in_indices.y] * in_weights.y;\n"
"		if (in_weights.z + in_weights.w > 0.0)\n"
"		{\n"
"			blendmat += BonePoses[pose + in_indices.z] * in_weights.z;\n"
"			blendmat += BonePoses[pose + in_indices.w] * in_weights.w;\n"
"		}\n"
"		mat4x3 anim = transpose(blendmat);\n"
"		return PoseVertex((anim * vec4(in_pos, 1.0)).xyz, (anim * vec4(in_nor.xyz, 0.0)).xyz);\n"
"	}\n"
"\n"
"#else // PV_QUAKE1 || PV_MD3\n"
"	layout (location = 0) in vec2 in_uv;\n"
"\n"
"	layout(std430, binding=2) restrict readonly buffer BlendShapeBuffer\n"
"	{\n"
"		uvec2 PackedPosNor[];\n"
"	};\n"
"\n"
"	PoseVertex GetPoseVertex (uint pose)\n"
"	{\n"
"		uvec2 data = PackedPosNor[pose + gl_VertexID];\n"
"#if POSEVERTTYPE == 2 // PV_MD3\n"
"		PoseVertex ret;\n"
"		ret.pos = vec3((ivec3(data.xxy >> uvec3(0, 16, 0)) & 65535) - 32768);\n"
"		vec2 spherical = vec2((data.yy >> uvec2(16, 24)) & 255) * (2.0 * 3.14159265 / 255.0);\n"
"		float sinlat = sin(spherical.x);\n"
"		float coslat = cos(spherical.x);\n"
"		float sinlng = sin(spherical.y);\n"
"		float coslng = cos(spherical.y);\n"
"		ret.nor.x = coslng * sinlat;\n"
"		ret.nor.y = sinlng * sinlat;\n"
"		ret.nor.z = coslat;\n"
"		return ret;\n"
"#else // PV_QUAKE1\n"
"		return PoseVertex(vec3((data.xxx >> uvec3(0, 8, 16)) & 255), unpackSnorm4x8(data.y).xyz);\n"
"#endif // POSEVERTTYPE\n"
"	}\n"
"\n"
"#endif // POSEVERTTYPE check\n"
"\n"
"float r_avertexnormal_dot(vec3 vertexnormal, vec3 dir) // from MH \n"
"{\n"
"	float d = dot(vertexnormal, dir);\n"
"	if (d < 0.0)\n"
"		return 1.0 + d * (13.0 / 44.0);\n"
"	else\n"
"		return 1.0 + d;\n"
"}\n"
"\n"
"#if MODE == " QS_STRINGIFY (ALIASSHADER_NOPERSP) "\n"
"	layout(location=0) noperspective out vec2 out_texcoord;\n"
"#else\n"
"	layout(location=0) out vec2 out_texcoord;\n"
"#endif\n"
"layout(location=1) out vec4 out_color;\n"
"layout(location=2) out vec3 out_pos;\n"
"layout(location=3) out vec3 out_nrm;	// fpa: the world normal\n"
"layout(location=4) out vec3 out_light;	// fpa: the lightmap's light under the model\n"
"invariant gl_Position;	// fpa: its depth is drawn first\n"
"\n"
"void main()\n"
"{\n"
"	InstanceData inst = instances[gl_InstanceID];\n"
"	out_texcoord = in_uv;\n"
"	PoseVertex pose1 = GetPoseVertex(inst.Pose1);\n"
"	PoseVertex pose2 = GetPoseVertex(inst.Pose2);\n"
"	mat4x3 worldmatrix = transpose(mat3x4(inst.WorldMatrix[0], inst.WorldMatrix[1], inst.WorldMatrix[2]));\n"
"	vec3 lerpedVert = (worldmatrix * vec4(mix(pose1.pos, pose2.pos, inst.Blend), 1.0)).xyz;\n"
"	gl_Position = ViewProj * vec4(lerpedVert, 1.0);\n"
"	out_pos = lerpedVert - EyePos;\n"
"	// transform world X and Z axes to local space\n"
"	mat3 orientation = mat3(normalize(worldmatrix[0].xyz), normalize(worldmatrix[1].xyz), normalize(worldmatrix[2].xyz));\n"
"	orientation = transpose(orientation);\n"
"	vec3 shadevector = (orientation[0] + orientation[2]) / sqrt(2.0);\n"
"	float dot1 = r_avertexnormal_dot(pose1.nor, shadevector);\n"
"	float dot2 = r_avertexnormal_dot(pose2.nor, shadevector);\n"
"	out_color = clamp(inst.LightColor * vec4(vec3(mix(dot1, dot2, inst.Blend)), 1.0), 0.0, 1.0);\n"
"	uint overbright = floatBitsToUint(Fog.w) >> 31;\n"
"	out_color.rgb = ldexp(out_color.rgb, ivec3(overbright));\n"
"	out_nrm = mix(pose1.nor, pose2.nor, inst.Blend) * orientation;	// turned only: the model's box scale would bend them\n"
"	out_light = inst.LightColor.rgb;\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char alias_fragment_shader[] =
// fpa: the frame's data for the traced light, its names that the instance
// buffer uses too kept apart
"#define ViewProj FD_ViewProj\n"
"#define Fog FD_Fog\n"
"#define EyePos FD_EyePos\n"
"#define ScreenDither FD_ScreenDither\n"
FRAMEDATA_BUFFER
"#undef ViewProj\n"
"#undef Fog\n"
"#undef EyePos\n"
"#undef ScreenDither\n"
LIGHT_BUFFER
FPA_GRID_FUNCS
"#define FPA_UNDERSIDES true\n"
FPA_PROBE_READ
ALIAS_INSTANCE_BUFFER
FPA_BODY_FUNCS
NOISE_FUNCTIONS
"\n"
"layout(binding=0) uniform sampler2D Tex;\n"
"layout(binding=1) uniform sampler2D FullbrightTex;\n"
"\n"
"#if MODE == " QS_STRINGIFY (ALIASSHADER_NOPERSP) "\n"
"	layout(location=0) noperspective in vec2 in_texcoord;\n"
"#else\n"
"	layout(location=0) in vec2 in_texcoord;\n"
"#endif\n"
"layout(location=1) in vec4 in_color;\n"
"layout(location=2) in vec3 in_pos;\n"
"layout(location=3) in vec3 in_nrm;\n"
"layout(location=4) in vec3 in_light;\n"
"\n"
OIT_OUTPUT (out_fragcolor)
"\n"
"#ifndef FPA_SPOTS\n"
"#define FPA_SPOTS 0	// 1 its light is read by the spot, 2 the spots are found, 3 its depth alone\n"
"#endif\n"
"#if FPA_SPOTS == 1 || FPA_SPOTS == 2\n"
FPA_SPOTS_BUFFER
"layout(r32ui, binding=6) uniform restrict uimage2D FPASpotPic;	// each pixel's spot, its place in the table\n"
"layout(early_fragment_tests) in;\n"
"#endif\n"
"\n"
"// plants and stones stand in the light's grid themselves (fpa_link.c FPA_PlantBits): light is looked for a little off, so a leaf doesn't shade itself\n"
"#if ALPHATEST\n"
"#define FPA_OWN 9.\n"
"#else\n"
"#define FPA_OWN 0.\n"
"#endif\n"
"// fpa: the light on a model at world point p facing n, as the world shader\n"
"// lights a surface: the lightmap under it, torches (from its front, not\n"
"// through walls), the sun and the moon where the sky is open toward them,\n"
"// a lightning flash, the probes' bounce\n"
"vec3 FPA_ModelLight(vec3 p, vec3 n)\n"
"{\n"
"	vec3 total = in_light * (200. / 255.);\n"
"	vec3 dyn = vec3(0.);\n"
"	for (uint i = 0u; i < NumLights; i++)\n"
"	{\n"
"		Light l = Lights[i];\n"
"		vec3 d = l.origin - p;\n"
"		float len = length(d);\n"
"		float ndl = dot(d, n) / max(len, 1e-3);\n"
"		if (ndl <= 0. || len >= l.radius || FPA_Blocked(l.origin, p + n + d * (min(FPA_OWN, len * 0.5) / max(len, 1e-3))))\n"
"			continue;\n"
"		float fall = l.minlight < 0. ? FPA_FlameFall(p - l.origin, p, l.radius, -1. - l.minlight) : FPA_LampFall(len, l.radius);\n"
"		if (FPAHim != 0)\n"
"			fall *= FPA_BodyLamp(p + n * 0.5, l.origin, l.minlight);\n"
"		dyn += fall * (0.4 + 0.6 * ndl) * l.color * FPA_Tint;\n"
"	}\n"
"	total += max(min(dyn, 1. - total), 0.);\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		vec3 sky = vec3(0.);\n"
"		float ds = dot(FPASun.xyz, n);\n"
"		if (ds > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(p + n + FPASun.xyz * FPA_OWN))\n"
"			sky += FPASunColor.rgb * ds * FPA_Tint * (FPAHim != 0 ? FPA_Body(p + n * 0.5, FPASun.xyz, 1e6, 0.0175) : 1.);\n"
"		float dm = dot(FPAMoon.xyz, n);\n"
"		if (dm > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_SkyVisible(p + n + FPAMoon.xyz * FPA_OWN, FPAMoon.xyz))\n"
"			sky += FPAMoonColor.rgb * dm * FPA_Tint * (FPAHim != 0 ? FPA_Body(p + n * 0.5, FPAMoon.xyz, 1e5, 0.0175) : 1.);\n"
"		if (FPASunColor.w > 0.)\n"
"			sky += FPA_SkyOpen(p + n + vec3(0., 0., FPA_OWN)) * vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * max(n.z, 0.));\n"
"		total += max(min(sky, 1. - total), 0.);\n"
"	}\n"
"	if (FPAProbeSize.w != 0)\n"
"	{\n"
"		vec3 bounce = FPA_BounceIn(p, n) * FPABounce.x;\n"
"		total += max(min(bounce, 1. - total), 0.);\n"
"	}\n"
"	return total * 2.;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"#if FPA_SPOTS == 2\n"
"	vec3 fpa_at = in_pos, fpa_pos = in_pos + EyePos, fpa_flat = normalize(cross(dFdx(in_pos), dFdy(in_pos)));\n"
"	vec3 fpa_front = normalize(round(normalize(in_nrm) * 8.));\n"
"	fpa_at = fpa_pos;\n"
FPA_FIND_SPOT
"	return;\n"
"#endif\n"
"	vec2 uv = in_texcoord;\n"
"#if MODE == " QS_STRINGIFY (ALIASSHADER_NOPERSP) "\n"
"	uv -= 0.5 / vec2(textureSize(Tex, 0).xy);\n"
"	vec4 result = textureLod(Tex, uv, 0.);\n"
"#else\n"
"	vec4 result = texture(Tex, uv);\n"
"#endif\n"
"#if ALPHATEST && FPA_SPOTS != 1\n"
"	if (result.a < 0.666)\n"
"		discard;\n"
"#endif\n"
"#if FPA_SPOTS == 3\n"
"	return;\n"
"#endif\n"
"	vec3 light = in_color.rgb;\n"
"#if FPA_SPOTS == 1\n"
"	uint fpa_spot = FPASpotLight[imageLoad(FPASpotPic, ivec2(gl_FragCoord.xy)).r];\n"
"	light = vec3(uvec3(fpa_spot, fpa_spot >> 10, fpa_spot >> 20) & 1023u) / 1023.;\n"
"	light *= light * 2.;\n"
"#else\n"
"	if (FPAGridSize.w != 0)\n"
"		light = FPA_ModelLight(in_pos + EyePos, normalize(in_nrm));\n"
"#endif\n"
"#if ALPHATEST\n"
"	result.rgb *= light;\n"
"#else\n"
"	result.rgb = mix(result.rgb, result.rgb * light, result.a);\n"
"#endif\n"
"#if POSEVERTTYPE == 2 \n"
"	result.a *= in_color.a;\n"
"#else\n"
"	result.a = in_color.a;\n"
"#endif\n"
"#if MODE == " QS_STRINGIFY (ALIASSHADER_NOPERSP) "\n"
"	result.rgb += textureLod(FullbrightTex, uv, 0.).rgb;\n"
"#else\n"
"	result.rgb += texture(FullbrightTex, uv).rgb;\n"
"#endif\n"
"	result.rgb = clamp(result.rgb, 0.0, 1.0);\n"
"	float rain = FPA_RainPath(in_pos);\n"
"	float fog = exp2(abs(Fog.w) * -dot(in_pos, in_pos) - rain * rain);\n"\
"	fog = clamp(fog, 0.0, 1.0);\n"
"	result.rgb = mix(Fog.rgb, result.rgb, fog);\n"
"	out_fragcolor = result;\n"
"#if MODE == " QS_STRINGIFY (ALIASSHADER_DITHER) " || MODE == " QS_STRINGIFY (ALIASSHADER_NOPERSP) "\n"
"	// Note: sign bit is used as overbright flag\n"
"	if (abs(Fog.w) > 0.)\n"
"	{\n"
"		out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"		out_fragcolor.rgb += SCREEN_SPACE_NOISE() * ScreenDither;\n"
"		out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"	}\n"
"#else\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Sprites
//
////////////////////////////////////////////////////////////////

static const char sprites_vertex_shader[] =
FRAMEDATA_BUFFER
"\n"
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) in vec2 in_uv;\n"
"\n"
"layout(location=0) out vec2 out_uv;\n"
"layout(location=1) out vec3 out_pos;\n"
"\n"
"void main()\n"
"{\n"
"	gl_Position = ViewProj * vec4(in_pos, 1.0);\n"
"	out_pos = in_pos - EyePos;\n"
"	out_uv = in_uv;\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char sprites_fragment_shader[] =
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
"\n"
"layout(binding=0) uniform sampler2D Tex;\n"
"\n"
"layout(location=0) in vec2 in_uv;\n"
"layout(location=1) in vec3 in_pos;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	vec4 result = texture(Tex, in_uv);\n"
"	if (result.a < 0.666)\n"
"		discard;\n"
"	result.rgb = ApplyFog(result.rgb, in_pos);\n"
"	out_fragcolor = result;\n"
"#if DITHER\n"
"	if (Fog.w > 0.)\n"
"	{\n"
"		out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"		out_fragcolor.rgb += SCREEN_SPACE_NOISE() * ScreenDither;\n"
"		out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"	}\n"
"#else\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Particles
//
////////////////////////////////////////////////////////////////

static const char particles_vertex_shader[] =
FRAMEDATA_BUFFER
"\n"
"layout(location=0) in vec4 in_at;	// where, and fpa: how big\n"
"layout(location=1) in vec4 in_color;\n"
"\n"
"layout(location=0) out vec2 out_uv;\n"
"layout(location=1) out vec4 out_color;\n"
"layout(location=2) out vec3 out_pos;\n"
"layout(location=3) flat out float out_puff;	// fpa: 0, 1 smoke, more than that dust, and its own number\n"
"\n"
"layout(location=0) uniform vec3 Params;\n"
"#define ProjScale	Params.xy\n"
"#define UVScale	Params.z\n"
"\n"
"void main()\n"
"{\n"
"	// figure the current corner: (-1, -1), (-1, 1), (1, -1) or (1, 1)\n"
"	uvec2 flipsign = uvec2(gl_VertexID, gl_VertexID >> 1) << 31;\n"
"	vec2 corner = uintBitsToFloat(floatBitsToUint(-1.0) ^ flipsign);\n"
"\n"
"	// project the center of the particle\n"
"	vec3 in_pos = in_at.xyz;\n"
"	gl_Position = ViewProj * vec4(in_pos, 1.0);\n"
"\n"
"	// hack a scale up to keep particles from disappearing\n"
"	float depthscale = max(1.0 + gl_Position.w * 0.004, 1.08);\n"
"	// fpa: smoke (pt_smoke) says in its alpha how much of its life is left, and swells\n"
"	bool smoke = in_color.a < 1.;\n"
"	depthscale *= abs(in_at.w);\n"
"	out_puff = !smoke ? 0. : in_at.w > 0. ? 1. : 2. + fract(in_at.w * 97.);\n"
"	if (smoke)\n"
"		depthscale *= 2. + 7. * (1. - in_color.a);\n"
"\n"
"	// perform the billboarding\n"
"	gl_Position.xy += ProjScale * uintBitsToFloat(floatBitsToUint(vec2(depthscale)) ^ flipsign);\n"
"\n"
"	out_pos = in_pos - EyePos; // FIXME: use corner position\n"
"	out_uv = corner * (smoke ? 1. : UVScale);\n"
"	out_color = in_color;\n"
"#if OIT\n"
"	if (!smoke)\n"
"		out_color.a *= 0.9;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char particles_fragment_shader[] =
FRAMEDATA_BUFFER
NOISE_FUNCTIONS
"\n"
"layout(location=0) in vec2 in_uv;\n"
"layout(location=1) in vec4 in_color;\n"
"layout(location=2) in vec3 in_pos;\n"
"layout(location=3) flat in float in_puff;\n"
"\n"
OIT_OUTPUT (out_fragcolor)
"\n"
"void main()\n"
"{\n"
"	out_fragcolor = in_color;\n"
"	out_fragcolor.rgb = ApplyFog(out_fragcolor.rgb, in_pos);\n"
"	float radius = length(in_uv);\n"
"	if (in_puff > 1.)	// dust: specks that go with their puff and drift apart as it swells\n"
"	{\n"
"		vec2 cell = floor(in_uv * 11.);\n"
"		if (fract(sin(dot(vec3(cell, in_puff * 61.), vec3(12.9898, 78.233, 37.719))) * 43758.5453) >= 0.5 * in_color.a * (1. - radius * radius))\n"
"			discard;\n"
"		out_fragcolor.a = 1.;\n"
"	}\n"
"	else if (in_puff > 0.)	// smoke: a round puff, thinning, its texels two pixels wide\n"
"	{\n"
"		if (fract(52.98 * fract(dot(floor(gl_FragCoord.xy * 0.5), vec2(0.0671, 0.00584)))) >= 0.4 * min(in_color.a * 1.5, 1.) * (1. - radius * radius))\n"
"			discard;\n"
"		out_fragcolor.a = 1.;\n"
"	}\n"
"	float pixel = fwidth(radius);\n"
"	out_fragcolor.a *= clamp((1. - radius) / pixel, 0., 1.);\n"
"#if DITHER\n"
"	if (Fog.w > 0.)\n"
"	{\n"
"		out_fragcolor.rgb = sqrt(out_fragcolor.rgb);\n"
"		out_fragcolor.rgb += SCREEN_SPACE_NOISE() * ScreenDither;\n"
"		out_fragcolor.rgb *= out_fragcolor.rgb;\n"
"	}\n"
"#else\n"
"	out_fragcolor.rgb += SUPPRESS_BANDING() * ScreenDither;\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Debug 3D
//
////////////////////////////////////////////////////////////////

static const char debug3d_vertex_shader[] =
FRAMEDATA_BUFFER
"\n"
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) in vec4 in_color;\n"
"\n"
"layout(location=0) out vec4 out_color;\n"
"\n"
"void main()\n"
"{\n"
"	gl_Position = ViewProj * vec4(in_pos, 1.0);\n"
"	out_color = in_color;\n"
"}\n";

////////////////////////////////////////////////////////////////

static const char debug3d_fragment_shader[] =
"\n"
"layout(location=0) in vec4 in_color;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"void main()\n"
"{\n"
"	out_fragcolor = in_color;\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// OIT resolve
//
////////////////////////////////////////////////////////////////

static const char oit_resove_vertex_shader[] =
"void main()\n"
"{\n"
"	ivec2 v = ivec2(gl_VertexID & 1, gl_VertexID >> 1);\n"
"	gl_Position = vec4(vec2(v) * 4.0 - 1.0, 0.0, 1.0);\n"
"}\n";

static const char oit_resove_fragment_shader[] =
"layout(early_fragment_tests) in;\n"
"\n"
"#if MSAA\n"
"	#define Sampler				sampler2DMS\n"
"	#define FetchSample(s, c)	texelFetch(s, c, gl_SampleID)\n"
"#else\n"
"	#define Sampler				sampler2D\n"
"	#define FetchSample(s, c)	texelFetch(s, c, 0)\n"
"#endif\n"
"\n"
"layout(binding=0) uniform Sampler TexAccum;\n"
"layout(binding=1) uniform Sampler TexReveal;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"vec3 LinearToGamma(vec3 v)\n"
"{\n"
"#if " QS_STRINGIFY (LINEAR_SPACE_OIT) "\n"
"	return sqrt(clamp(v, 0.0, 1.0));\n"
"#else\n"
"	return clamp(v, 0.0, 1.0);\n"
"#endif\n"
"}\n"
"\n"
"// get the max value between three values\n"
"float max3(vec3 v)\n"
"{\n"
"	return max(max(v.x, v.y), v.z);\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	ivec2 coords = ivec2(gl_FragCoord.xy);\n"
"	float revealage = FetchSample(TexReveal, coords).r;\n"
"	// Note: we're using the stencil buffer to discard pixels with no contribution\n"
"	//if (revealage >= 0.999)\n"
"	//	discard;\n"
"\n"
"	vec4 accumulation = FetchSample(TexAccum, coords);\n"
"	// suppress overflow\n"
"	if (isinf(max3(abs(accumulation.rgb))))\n"
"		accumulation.rgb = vec3(accumulation.a);\n"
"\n"
"	vec3 average_color = accumulation.rgb / max(accumulation.a, 1e-5);\n"
"	out_fragcolor = vec4(LinearToGamma(average_color), 1.0 - revealage);\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// COMPUTE SHADERS
//
////////////////////////////////////////////////////////////////
//
// Clear indirect draws
//
////////////////////////////////////////////////////////////////

static const char clear_indirect_compute_shader[] =
"layout(local_size_x=64) in;\n"
"\n"
WORLD_DRAW_BUFFER
"\n"
"void main()\n"
"{\n"
"	uint thread_id = gl_GlobalInvocationID.x;\n"
"	if (thread_id < cmds.length())\n"
"		cmds[thread_id].count = 0u;\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Gather indirect draws
//
////////////////////////////////////////////////////////////////

static const char gather_indirect_compute_shader[] =
"layout(local_size_x=64) in;\n"
"\n"
DRAW_ELEMENTS_INDIRECT_COMMAND
"\n"
"layout(std430, binding=5) restrict readonly buffer DrawIndirectSrcBuffer\n"
"{\n"
"	DrawElementsIndirectCommand src_cmds[];\n"
"};\n"
"\n"
"layout(std430, binding=6) restrict writeonly buffer DrawIndirectDstBuffer\n"
"{\n"
"	DrawElementsIndirectCommand dst_cmds[];\n"
"};\n"
"\n"
"struct DrawRemap\n"
"{\n"
"	uint src_call;\n"
"	uint instance_data;\n"
"};\n"
"\n"
"layout(std430, binding=7) restrict readonly buffer DrawRemapBuffer\n"
"{\n"
"	DrawRemap remap_data[];\n"
"};\n"
"\n"
"#define MAX_INSTANCES " QS_STRINGIFY (MAX_BMODEL_INSTANCES) "u\n"
"\n"
"void main()\n"
"{\n"
"	uint thread_id = gl_GlobalInvocationID.x;\n"
"	uint num_calls = remap_data.length();\n"
"	if (thread_id >= num_calls)\n"
"		return;\n"
"	DrawRemap remap = remap_data[thread_id];\n"
"	DrawElementsIndirectCommand cmd = src_cmds[remap.src_call];\n"
"	cmd.baseInstance = remap.instance_data / MAX_INSTANCES;\n"
"	cmd.instanceCount = (remap.instance_data % MAX_INSTANCES) + 1u;\n"
"	if (cmd.count == 0u)\n"
"		cmd.instanceCount = 0u;\n"
"	dst_cmds[thread_id] = cmd;\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Cull/mark: leaf vis/frustum culling, surface backface culling,
// index buffer + draw indirect buffer updates
//
////////////////////////////////////////////////////////////////

static const char cull_mark_compute_shader[] =
"layout(local_size_x=64) in;\n"
"\n"
DRAW_ELEMENTS_INDIRECT_COMMAND
"\n"
"// Note: some old Intel drivers error out on shaders\n"
"// that perform atomic operations on SSBO struct members.\n"
"// As a work-around, we use uints and manual indexing.\n"
"layout(std430, binding=1) buffer DrawIndirectBuffer\n"
"{\n"
"	//DrawElementsIndirectCommand cmds[];\n"
"	uint rawcmds[];\n"
"};\n"
"\n"
"#define CMD_COUNT(base)			rawcmds[base]\n"
"#define CMD_INSTANCE_COUNT(base)	rawcmds[base + 1]\n"
"#define CMD_FIRST_INDEX(base)		rawcmds[base + 2]\n"
"#define CMD_BASE_VERTEX(base)		rawcmds[base + 3]\n"
"#define CMD_BASE_INSTANCE(base)	rawcmds[base + 4]\n"
"#define SIZEOF_CMD					5 /* uints */\n"
"\n"
"layout(std430, binding=2) restrict writeonly buffer IndexBuffer\n"
"{\n"
"	uint indices[];\n"
"};\n"
"\n"
"layout(std430, binding=3) restrict readonly buffer VisBuffer\n"
"{\n"
"	uint vis[];\n"
"};\n"
"\n"
"struct MarkSurface\n"
"{\n"
"	uint packedleafsky; // bit 0=sky; 1..31=leafindex\n"
"	uint surfindex;\n"
"};\n"
"\n"
"layout(std430, binding=4) restrict readonly buffer MarkSurfaceBuffer\n"
"{\n"
"	MarkSurface marksurfs[];\n"
"};\n"
"\n"
"struct Surface\n"
"{\n"
"	vec4	plane;\n"
"	uint	framecount;\n"
"	uint	texnum;\n"
"	uint	numedges;\n"
"	uint	firstvert;\n"
"	vec3	mins;\n"
"	uint	_pad0;\n"
"	vec3	maxs;\n"
"	uint	_pad1;\n"
"};\n"
"\n"
"// Same issue as above\n"
"layout(std430, binding=5) restrict buffer SurfaceBuffer\n"
"{\n"
"	//Surface surfaces[];\n"
"	uvec4 rawsurfaces[];\n"
"};\n"
"\n"
"#define SURF_PLANE(base)			uintBitsToFloat(rawsurfaces[base])\n"
"#define SURF_FRAMECOUNT(base)		rawsurfaces[base + 1].x\n"
"#define SURF_TEXNUM(base)			rawsurfaces[base + 1].y\n"
"#define SURF_NUMEDGES(base)		rawsurfaces[base + 1].z\n"
"#define SURF_FIRSTVERT(base)		rawsurfaces[base + 1].w\n"
"#define SURF_MINS(base)			uintBitsToFloat(rawsurfaces[base + 2].xyz)\n"
"#define SURF_MAXS(base)			uintBitsToFloat(rawsurfaces[base + 3].xyz)\n"
"#define SIZEOF_SURFACE				4 /* uvec4s */\n"
"\n"
"layout(std140, binding=1) uniform FrameCullUBO\n"
"{\n"
"	vec4	frustum[4];\n"
"	vec3	vieworg;\n"
"	uint	oldskyleaf;\n"
"	uint	framecount;\n"
"};\n"
"\n"
"void main()\n"
"{\n"
"	uint thread_id = gl_GlobalInvocationID.x;\n"
"	if (thread_id >= marksurfs.length())\n"
"		return;\n"
"	MarkSurface mark = marksurfs[thread_id];\n"
"\n"
"	// sky culling: when r_oldskyleaf is 0, surfaces inside a sky leaf are skipped\n"
"	if ((mark.packedleafsky & 1u) > oldskyleaf)\n"
"		return;\n"
"\n"
"	// vis culling\n"
"	uint leaf = mark.packedleafsky >> 1u;\n"
"	uint visible = vis[leaf >> 5u] & (1u << (leaf & 31u));\n"
"	if (visible == 0u)\n"
"		return;\n"
"\n"
"	uint surfbase = mark.surfindex * uint(SIZEOF_SURFACE);\n"
"\n"
"	// backface culling\n"
"	vec4 surfplane = SURF_PLANE(surfbase);\n"
"	if (dot(surfplane.xyz, vieworg) < surfplane.w)\n"
"		return;\n"
"\n"
"	// frustum culling\n"
"	vec3 mins = SURF_MINS(surfbase);\n"
"	vec3 maxs = SURF_MAXS(surfbase);\n"
"	for (uint i = 0u; i < 4u; i++)\n"
"	{\n"
"		vec4 plane = frustum[i];\n"
"		vec3 v;\n"
"		v.x = plane.x < 0.0 ? mins.x : maxs.x;\n"
"		v.y = plane.y < 0.0 ? mins.y : maxs.y;\n"
"		v.z = plane.z < 0.0 ? mins.z : maxs.z;\n"
"		if (dot(plane.xyz, v) < plane.w)\n"
"			return;\n"
"	}\n"
"\n"
"	// surfaces can appear in multiple leaves\n"
"	// check if this is the first time this surface has passed culling this frame\n"
"	if (atomicExchange(SURF_FRAMECOUNT(surfbase), framecount) == framecount)\n"
"		return;\n"
"\n"
"	// surface is visible, append its triangles to the index buffer\n"
"	// and update the draw command corresponding to its texture number\n"
"	uint texnum = SURF_TEXNUM(surfbase);\n"
"	uint numedges = SURF_NUMEDGES(surfbase);\n"
"	uint firstvert = SURF_FIRSTVERT(surfbase);\n"
"	uint cmdbase = texnum * uint(SIZEOF_CMD);\n"
"	// some bsps out there have faces with < 2 edges, which would cause underflow below\n"
"	numedges = max(numedges, 2u);\n"
"	uint ofs = CMD_FIRST_INDEX(cmdbase) + atomicAdd(CMD_COUNT(cmdbase), 3u * (numedges - 2u));\n"
"	for (uint i = 2u; i < numedges; i++)\n"
"	{\n"
"		indices[ofs++] = firstvert;\n"
"		indices[ofs++] = firstvert + i - 1u;\n"
"		indices[ofs++] = firstvert + i;\n"
"	}\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Light clustering
//
////////////////////////////////////////////////////////////////

static const char cluster_lights_compute_shader[] =
"layout(local_size_x=8, local_size_y=8, local_size_z=1) in;\n"
"\n"
FRAMEDATA_BUFFER
LIGHT_BUFFER
"\n"
LIGHT_CLUSTER_IMAGE("writeonly")
"\n"
"layout(std140, binding=1) uniform InputUBO\n"
"{\n"
"	mat4	TransposedProj;\n"
"	mat4	View;\n"
"};\n"
"\n"
"shared vec4 local_lights[MAX_LIGHTS]; // xyz = view space pos; w = radius\n"
"\n"
"vec4 cluster_planes[6]; // view space; facing outside\n"
"vec3 cluster_center;\n"
"vec3 cluster_half_size;\n"
"\n"
"vec4 ExtractFrustumPlane(int axis, float ndcval, float side)\n"
"{\n"
"	vec4 plane = TransposedProj[axis] - ndcval * TransposedProj[3];\n"
"	return inversesqrt(dot(plane.xyz, plane.xyz)) * side * plane;\n"
"}\n"
"\n"
"void ComputeClusterPlanes(uvec3 gid)\n"
"{\n"
"	const float TileSizeX = 2.0 / float(LIGHT_TILES_X);\n"
"	const float TileSizeY = 2.0 / float(LIGHT_TILES_Y);\n"
"	float x0 = -1.0 + float(gid.x) * TileSizeX;\n"
"	float y0 = -1.0 + float(gid.y) * TileSizeY;\n"
"	float z0 = exp2((float(gid.z) - ZLogBias) / ZLogScale);\n"
"	cluster_planes[0] = ExtractFrustumPlane(0, x0,             -1.0);      // left\n"
"	cluster_planes[1] = ExtractFrustumPlane(0, x0 + TileSizeX,  1.0);      // right\n"
"	cluster_planes[2] = ExtractFrustumPlane(1, y0,             -1.0);      // bottom\n"
"	cluster_planes[3] = ExtractFrustumPlane(1, y0 + TileSizeY,  1.0);      // top\n"
"	cluster_planes[4] = vec4(-1.0, 0.0, 0.0,  z0);                         // near\n"
"	cluster_planes[5] = vec4( 1.0, 0.0, 0.0, -z0 * exp2(1.0 / ZLogScale)); // far\n"
"}\n"
"\n"
"float PointPlaneDistance(vec3 p, vec4 plane)\n"
"{\n"
"	return dot(p, plane.xyz) + plane.w;\n"
"}\n"
"\n"
"vec3 IntersectDepthPlane(vec3 dir, float depth)\n"
"{\n"
"	return vec3(depth, (depth / dir.x) * dir.yz);\n"
"}\n"
"\n"
"void ComputeClusterExtents()\n"
"{\n"
"	vec3 bl = cross(cluster_planes[2].xyz, cluster_planes[0].xyz); // bottom-left\n"
"	vec3 tr = cross(cluster_planes[3].xyz, cluster_planes[1].xyz); // top-right\n"
"	float depth_near = cluster_planes[4].w;\n"
"	float depth_far = -cluster_planes[5].w;\n"
"	vec3 p0 = IntersectDepthPlane(bl, depth_near);\n"
"	vec3 p1 = IntersectDepthPlane(bl, depth_far);\n"
"	vec3 p2 = IntersectDepthPlane(tr, depth_near);\n"
"	vec3 p3 = IntersectDepthPlane(tr, depth_far);\n"
"	vec3 cluster_mins = vec3(depth_near, min(min(p0.yz, p1.yz), min(p2.yz, p3.yz)));\n"
"	vec3 cluster_maxs = vec3(depth_far,  max(max(p0.yz, p1.yz), max(p2.yz, p3.yz)));\n"
"	cluster_center = (cluster_mins + cluster_maxs) * 0.5;\n"
"	cluster_half_size = (cluster_maxs - cluster_mins) * 0.5;\n"
"}\n"
"\n"
"bool LightTouchesCluster(vec4 l)\n"
"{\n"
"#if 1\n"
"	vec3 delta = max(abs(l.xyz - cluster_center) - cluster_half_size, 0.0);\n"
"	if (dot(delta, delta) >= l.w * l.w)\n"
"		return false;\n"
"#endif\n"
"#if 0\n"
"	for (int i = 0; i < 6; i++)\n"
"		if (PointPlaneDistance(l.xyz, cluster_planes[i]) > l.w)\n"
"			return false;\n"
"#endif\n"
"	return true;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	uvec3 gid = gl_GlobalInvocationID;\n"
"	if (any(greaterThanEqual(gid, uvec3(LIGHT_TILES_X, LIGHT_TILES_Y, LIGHT_TILES_Z))))\n"
"		return;\n"
"	uint numlights = NumLights;\n"
"	if (numlights == 0u)\n"
"	{\n"
"		imageStore(LightClusters, ivec3(gid), uvec4(0u));\n"
"		return;\n"
"	}\n"
"	uint groupsize = gl_WorkGroupSize.x * gl_WorkGroupSize.y * gl_WorkGroupSize.z;\n"
"	uint numpasses = (numlights + (groupsize - 1u)) / groupsize;\n"
"	uint i, j, ofs;\n"
"	for (i = 0u, ofs = 0u; i < numpasses; i++, ofs += groupsize)\n"
"	{\n"
"		uint index = gl_LocalInvocationIndex + ofs;\n"
"		if (index < numlights)\n"
"		{\n"
"			Light l = Lights[index];\n"
"			local_lights[index] = vec4((View * vec4(l.origin, 1.0)).xyz, l.radius);\n"
"		}\n"
"	}\n"
"	memoryBarrierShared();\n"
"	barrier();\n"
"\n"
"	ComputeClusterPlanes(gid);\n"
"	ComputeClusterExtents();\n"
"\n"
"	uint clustermask[MAX_LIGHTS / 32];\n"
"	for (i = 0u; i < clustermask.length(); i++)\n"
"		clustermask[i] = 0u;\n"
"	for (i = 0u; i < numlights; i++)\n"
"		if (LightTouchesCluster(local_lights[i]))\n"
"			clustermask[i >> 5u] |= 1u << (i & 31u);\n"
"	imageStore(LightClusters, ivec3(gid), uvec4(clustermask[0], clustermask[1], 0u, 0u));\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Palette initialization
//
////////////////////////////////////////////////////////////////

static const char palette_init_compute_shader[] =
"layout(local_size_x=128) in;\n"
"\n"
"layout(location=0) uniform int Offset;\n"
"\n"
PALETTE_BUFFER
"\n"
"layout(r8ui, binding=0) uniform writeonly uimage3D PaletteLUT;\n"
"\n"
"vec3 sRGBToLinearRGB(vec3 v)\n"
"{\n"
"	return mix(v / 12.92, pow((v + 0.055) / 1.055, vec3(2.4)), greaterThan(v, vec3(0.04045)));\n"
"}\n"
"\n"
"// A perceptual color space for image processing - Bjorn Ottosson\n"
"// https://bottosson.github.io/posts/oklab/ \n"
"vec3 LinearRGBToOKLab(vec3 c)\n"
"{\n"
"	float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;\n"
"	float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;\n"
"	float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;\n"
"\n"
"	float l_ = pow(l, 1./3.);\n"
"	float m_ = pow(m, 1./3.);\n"
"	float s_ = pow(s, 1./3.);\n"
"\n"
"	return vec3(\n"
"		0.2104542553*l_ + 0.7936177850*m_ - 0.0040720468*s_,\n"
"		1.9779984951*l_ - 2.4285922050*m_ + 0.4505937099*s_,\n"
"		0.0259040371*l_ + 0.7827717662*m_ - 0.8086757660*s_\n"
"	);\n"
"}\n"
"\n"
"vec3 NormalizeColor(uvec3 clr8)\n"
"{\n"
"	vec3 clr = vec3(clr8) * (1./255.);\n"
"#if MODE >= 1\n"
"	clr = sRGBToLinearRGB(clr);\n"
"	#if MODE >= 2\n"
"		clr = LinearRGBToOKLab(clr);\n"
"	#endif\n"
"#endif\n"
"	return clr;\n"
"}\n"
"\n"
"float ColorDistanceSquared(vec3 c0, vec3 c1)\n"
"{\n"
"	vec3 delta = c1 - c0;\n"
"#if MODE == 1\n"
"	// Colour metric - Thiadmer Riemersma\n"
"	// https://www.compuphase.com/cmetric.htm \n"
"	float rmean = (c0.r + c1.r) * 0.5;\n"
"	return dot(delta * delta, vec3(2. + rmean, 4., 3. - rmean));\n"
"#elif MODE == 2\n"
"	delta.x *= 1.25; // lightness\n"
"	delta.z *= 1.5;  // blue-yellow\n"
"#endif\n"
"	return dot(delta, delta);\n"
"}\n"
"\n"
"shared vec3 palcolors[256];\n"
"\n"
"void main()\n"
"{\n"
"	uint groupsize = gl_WorkGroupSize.x * gl_WorkGroupSize.y * gl_WorkGroupSize.z;\n"
"	uint numpasses = (256 + (groupsize - 1u)) / groupsize;\n"
"	uint i, ofs;\n"
"	for (i = 0u, ofs = 0u; i < numpasses; i++, ofs += groupsize)\n"
"	{\n"
"		uint idx = gl_LocalInvocationIndex + ofs;\n"
"		if (idx < 256u)\n"
"			palcolors[idx] = NormalizeColor(UnpackRGB8(Palette[idx]));\n"
"	}\n"
"	memoryBarrierShared();\n"
"	barrier();\n"
"\n"
"	uvec3 gid = gl_GlobalInvocationID + UnpackRGB8(uint(Offset));\n"
"	vec3 target = NormalizeColor((gid << 1) + (gid >> 6));\n"
"	uint bestidx = 0;\n"
"	float bestdist = 1e+32;\n"
"	for (i = 0u; i < 256u; i++)\n"
"	{\n"
"		vec3 candidate = palcolors[i];\n"
"		float dist = ColorDistanceSquared(target, candidate);\n"
"		if (dist < bestdist)\n"
"		{\n"
"			bestidx = i;\n"
"			bestdist = dist;\n"
"		}\n"
"	}\n"
"	imageStore(PaletteLUT, ivec3(gid), uvec4(bestidx, 0, 0, 0));\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// Palette postprocess (color blending, gamma, contrast)
//
////////////////////////////////////////////////////////////////

static const char palette_postprocess_compute_shader[] =
"layout(local_size_x=64) in;\n"
"\n"
"layout(location=0) uniform vec2 GammmaContrast;\n"
"layout(location=1) uniform vec4 BlendColor;\n"
"\n"
PALETTE_BUFFER
"\n"
"layout(std430, binding=1) restrict writeonly buffer DstPaletteBuffer\n"
"{\n"
"	uint DstPalette[256];\n"
"};\n"
"\n"
"void main()\n"
"{\n"
"	float gamma = GammmaContrast.x;\n"
"	float contrast = GammmaContrast.y;\n"
"	uint idx = gl_GlobalInvocationID.x;\n"
"	if (idx >= 256u)\n"
"		return;\n"
"	vec3 color = vec3(UnpackRGB8(Palette[idx])) * (1./255.);\n"
"	color = mix(color, BlendColor.rgb, BlendColor.a);\n"
"	color *= contrast;\n"
"	color = pow(color, vec3(gamma));\n"
"	uvec3 dst = uvec3(clamp(color, 0., 1.) * 255. + .5);\n"
"	DstPalette[idx] = dst.r | (dst.g << 8) | (dst.b << 16) | 0xff000000u;\n"
"}\n";

#define FPA_STORM_COMMON \
"// Storm clouds (cumulonimbus) as volumes (DESIGN.md \"Storm clouds\"), meters, each\n"\
"// from the storm list (gl_rlight.c FPA_SetStorms). What a storm looks like is\n"\
"// worked out ahead into a block of its own, FPA_STORMVOX cells: how far each cell\n"\
"// is from the cloud's surface (inside positive), how gray the cloud is there, how\n"\
"// much sun reaches it and how much sky; a few slices a frame, as storms grow and\n"\
"// the sun moves slowly. A pixel then needs only a few looks into it.\n"\
"const int FPA_STORMS = 8;\n"\
"const vec3 FPA_STORMVOX = vec3(96., 96., 56.);\n"\
"const float FPA_STORMBASE = 2300., FPA_STORMLOW = 2060., FPA_STORMHIGH = 14380.;\n"\
"const float FPA_STORMFAR = 1500.;	// the farthest from the surface that is kept\n"\
"// the low clouds, cumulus and stratocumulus, worked out ahead the same way: a\n"\
"// block 24 km across that repeats, FPA_FIELDVOX cells, drifting with the wind\n"\
"const vec3 FPA_FIELDVOX = vec3(192., 192., 40.);\n"\
"const float FPA_FIELDWIDE = 24000., FPA_FIELDBASE = 1100., FPA_FIELDLOW = 1000., FPA_FIELDHIGH = 4400., FPA_FIELDFAR = 900.;\n"

////////////////////////////////////////////////////////////////
//
// fpa: storm clouds worked out ahead (gl_rlight.c FPA_BakeStorms): FPA_PASS 0 their
// shape, 1 the light on it
//
////////////////////////////////////////////////////////////////

static const char fpa_storm_compute_shader[] =
FRAMEDATA_BUFFER
FPA_STORM_COMMON
"layout(local_size_x=8, local_size_y=8) in;\n"
"\n"
"layout(location=0) uniform vec4 Slices;	// the first of the atlas, the storm's own first\n"
"layout(location=1) uniform vec4 Storm[4];	// its skirt's radius, tower's radius, how high it stands when grown (meters over its base), half its block's width;\n"
"	// how much its crown swells, side turrets, how frayed, seed; how old, grown; how far its billows have risen; how much of its height it has; how it leans, across for 1 up\n"
"layout(binding=7) uniform sampler3D FPACloudShape;\n"
"#if FPA_PASS == 0 || FPA_PASS == 2\n"
"layout(rg8, binding=2) uniform writeonly image3D Out;\n"
"#else\n"
"layout(binding=17) uniform sampler3D FPAStormShape;\n"
"layout(rg8, binding=2) uniform writeonly image3D Out;\n"
"#endif\n"
"\n"
"float sat(float x) { return clamp(x, 0., 1.); }\n"
"\n"
"#if FPA_PASS == 0\n"
"float Seq = 0.;\n"
"float Rand()\n"
"{\n"
"	Seq += 1.;\n"
"	return fract(sin(Seq * 12.9898 + Storm[1].w * 7.233) * 43758.5453);\n"
"}\n"
"\n"
"// one tower: a stack of rounded billows, wide low down, smaller toward a rounded\n"
"// top, each a little off the line; lobes the bulges on them. tall its full height;\n"
"// at grown (0-1) of it the low billows are in their places and the rest are packed\n"
"// under the top, rising to theirs, so it climbs without a jump\n"
"float Turret(vec3 p, vec2 at, float tall, float grown, float rad, float taper, float head, vec2 lobes)\n"
"{\n"
"	float d = -FPA_STORMFAR * 2.;\n"
"	int n = clamp(int(tall / 420.), 4, 28);\n"
"	for (int i = 0; i < n; i++)\n"
"	{\n"
"		float f = (float(i) + 0.5) / float(n);\n"
"		float r = rad * (1. - taper * f) * (0.58 + 0.42 * Rand()) * (1. + head * sat((f - 0.6) / 0.4));\n"
"		float up = tall * min(f, grown * (0.55 + 0.45 * f));\n"
"		float z = FPA_STORMBASE + max(0.5 * r, up - 0.2 * r);\n"
"		float a = Rand() * 6.2832, o = sqrt(-2. * log(max(Rand(), 0.02))) * 0.32 * rad * (1. - 0.5 * f);\n"
"		vec3 v = p - vec3(at + vec2(cos(a), sin(a)) * o + Storm[3].xy * (z - FPA_STORMBASE), z);\n"
"		v.z *= 1.1;\n"
"		d = max(d, r - length(v) + r * (0.6 * (lobes.x - 0.5) + 0.3 * (lobes.y - 0.5)));\n"
"	}\n"
"	return d;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	ivec3 c = ivec3(gl_GlobalInvocationID.xy, int(Slices.y) + int(gl_WorkGroupID.z));\n"
"	vec3 u = (vec3(c) + 0.5) / FPA_STORMVOX;\n"
"	vec3 p = vec3((u.xy * 2. - 1.) * Storm[0].w, mix(FPA_STORMLOW, FPA_STORMHIGH, u.z));\n"
"	float srad = Storm[0].x, trad = Storm[0].y, tall = Storm[0].z, old = Storm[2].x;\n"
"	// its own piece of the noise; the billows rise slowly through it\n"
"	vec3 q = p + vec3(Storm[1].w * 911., Storm[1].w * 577., -Storm[2].z);\n"
"	float big = 0.6 * textureLod(FPACloudShape, q * vec3(1., 1., 0.8) / 9000., 0.6).r + 0.4 * textureLod(FPACloudShape, q / 3200., 2.).r;\n"
"	float fine = textureLod(FPACloudShape, q.yxz / 2000., 2.5).r;\n"
"	vec2 lobes = vec2(big, fine);\n"
"\n"
"	float d = Turret(p, vec2(0.), tall, Storm[2].w, trad, 0.05 + 0.3 * fract(Storm[1].w * 0.37), Storm[1].x, lobes);\n"
"	int subs = int(Storm[1].y);\n"
"	float out_ = smoothstep(0.2, 0.75, Storm[2].y);	// they come out of it as it grows\n"
"	for (int i = 0; i < subs; i++)	// the top broken into heads at uneven heights\n"
"	{\n"
"		float a = Rand() * 6.2832, o = trad * (0.45 + 0.3 * Rand());\n"
"		d = max(d, Turret(p, vec2(cos(a), sin(a)) * o * out_, tall * (0.6 + 0.36 * Rand()), Storm[2].w * out_,\n"
"			trad * (0.4 + 0.22 * Rand()), 0.2, 0., lobes));\n"
"	}\n"
"	// the skirt: low lumpy cloud well beyond the tower, rounded and lumpy at its edge\n"
"	float r = length(p.xy) / (0.8 + 0.4 * textureLod(FPACloudShape, vec3(p.xy / 21000. + Storm[1].w * 0.37, 0.5), 1.).r);	// no round brim\n"
"	float e = (srad - r) + 2200. * (big - 0.5) + 1300. * (fine - 0.5);\n"
"	float t = FPA_STORMBASE + (1100. + 3800. * sat(1. - r / srad) + 3600. * (big - 0.5)) * sqrt(sat(e / 1500.)) + 700. * (fine - 0.5);\n"
"	float sk = min(e, t - p.z);\n"
"	float rim = sat(1. - e / 900.) * step(d, sk);\n"
"	d = max(d, sk);\n"
"	// its underside: uneven, and curling up toward the edge\n"
"	d = min(d, p.z - FPA_STORMBASE - 1100. * max(textureLod(FPACloudShape, vec3(p.xy / 5200. + Storm[1].w * 0.13, 0.15), 1.).r - 0.42, 0.) - 1100. * smoothstep(0.62, 1.05, r / srad));\n"
"	// an old storm frays and thins away\n"
"	d -= max(old - 0.4, 0.) * 1.67 * (700. + 3400. * (1. - big) + 1500. * (1. - fine)) * (0.3 + 0.7 * old);\n"
"	imageStore(Out, ivec3(c.xy, int(Slices.x) + int(gl_WorkGroupID.z)), vec4(d / (2. * FPA_STORMFAR) + 0.5, (1. - 0.6 * rim) * (0.1 + 0.9 * smoothstep(0.1, 0.65, Storm[2].y)), 0., 0.));	// a young one is white\n"
"}\n"
"#elif FPA_PASS == 2\n"
"// Storm[0]: how much cumulus (0-1), how much stratocumulus, the clock (minutes), -\n"
"float Hash(vec3 v)\n"
"{\n"
"	v = fract(v * vec3(0.1031, 0.1030, 0.0973));\n"
"	v += dot(v, v.yzx + 33.33);\n"
"	return fract((v.x + v.y) * v.z);\n"
"}\n"
"// cumulus of one size, one to a cell of the ground (n cells a side): a flat base\n"
"// (the march cuts it) under a heap of billows, each growing and shrinking again in\n"
"// its own time; bulge the lumps on them\n"
"float Heaps(vec3 p, float n, float size, float cover, float salt, float bulge)\n"
"{\n"
"	float w = FPA_FIELDWIDE / n, d = -FPA_FIELDFAR;\n"
"	vec2 at = floor(p.xy / w);\n"
"	for (int y = -1; y <= 1; y++)\n"
"		for (int x = -1; x <= 1; x++)\n"
"		{\n"
"			vec2 c = at + vec2(x, y), k = mod(c, n);\n"
"			vec3 h = vec3(k, salt);\n"
"			float life = Hash(h + 3.1), phase = fract(Storm[0].z / (16. + 14. * life) + Hash(h + 5.7));\n"
"			float grown = smoothstep(0., 0.3, phase) * (1. - smoothstep(0.7, 1., phase));\n"
"			// from nothing to nothing, by its time and by how much there is of them\n"
"			grown *= smoothstep(-0.04, 0.04, cover - Hash(h));\n"
"			if (grown < 0.02)\n"
"				continue;\n"
"			float s = size * (0.55 + 0.75 * Hash(h + 9.3)) * (0.3 + 0.7 * grown) * smoothstep(0., 0.12, grown), tall = (0.35 + 1.5 * cover) * (0.5 + 0.9 * Hash(h + 11.9)) * (0.4 + 0.6 * grown);\n"
"			vec2 o = (c + 0.5 + (vec2(Hash(h + 1.3), Hash(h + 2.9)) - 0.5) * 0.7) * w;\n"
"			if (length(p.xy - o) > s * 2.6 + FPA_FIELDFAR)\n"
"				continue;\n"
"			float turn = 6.2832 * Hash(h + 7.7);\n"
"			for (int i = 0; i < 9; i++)\n"
"			{\n"
"				float f = float(i), u = Hash(h + 20. + f * 3.7), v = Hash(h + 21.3 + f * 2.3);\n"
"				// six round the foot, drawn out one way, three heaped on them\n"
"				float a = f * 2.4 + u * 1.4, out_ = i == 0 ? 0. : i < 6 ? (0.4 + 0.5 * v) * s : 0.35 * v * s, r = s * (i == 0 ? 0.72 : i < 6 ? 0.38 + 0.28 * u : 0.5 - 0.09 * (f - 6.));\n"
"				vec2 e = vec2(cos(a) * 1.35, sin(a) * 0.8) * out_;\n"
"				e = vec2(e.x * cos(turn) - e.y * sin(turn), e.x * sin(turn) + e.y * cos(turn));\n"
"				float z = FPA_FIELDBASE + (i < 6 ? 0.25 * r : (0.35 + 0.62 * (f - 5.) * tall) * s * 0.55);\n"
"				vec3 q = p - vec3(o + e, z);\n"
"				d = max(d, r - length(q) + bulge * r);\n"
"			}\n"
"		}\n"
"	return d;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	ivec3 c = ivec3(gl_GlobalInvocationID.xy, int(Slices.x) + int(gl_WorkGroupID.z));\n"
"	vec3 u = (vec3(c) + 0.5) / FPA_FIELDVOX;\n"
"	vec3 p = vec3(u.xy * FPA_FIELDWIDE, mix(FPA_FIELDLOW, FPA_FIELDHIGH, u.z));\n"
"	float a = textureLod(FPACloudShape, p / 6000., 1.).r, b = textureLod(FPACloudShape, p / 2400., 2.).r;\n"
"	float d = -FPA_FIELDFAR, sc = -FPA_FIELDFAR;	// kept apart: each wears away by how much there is of it at the place\n"
"	if (Storm[0].x > 0.01)\n"
"	{\n"
"		float cover = Storm[0].x, bulge = 1.1 * (0.6 * a + 0.4 * b - 0.5);\n"
"		d = Heaps(p, 7., 820. + 620. * cover, 0.12 + 0.85 * cover, 1., bulge);\n"
"		d = max(d, Heaps(p, 13., 440., 0.1 + 0.55 * cover, 40., bulge));\n"
"	}\n"
"	if (Storm[0].y > 0.01)\n"
"	{\n"
"		// stratocumulus: low rolls and lumps close together, 1.4 to 2 km up, breaking\n"
"		// up along their edges where there is less of it, their undersides lumpy too\n"
"		float cover = Storm[0].y;\n"
"		vec2 g = p.xy + 700. * vec2(sin(6.2832 * p.y / 12000.), sin(6.2832 * p.x / 8000.));\n"
"		float lump = 0.45 * textureLod(FPACloudShape, vec3(g / vec2(8000., 4800.), 0.2), 0.5).r + 0.35 * textureLod(FPACloudShape, vec3(g.yx / 3000., 0.6), 1.).r\n"
"			+ 0.2 * textureLod(FPACloudShape, vec3(g / 1600., 0.4), 2.).r;\n"
"		float big = textureLod(FPACloudShape, vec3(p.xy / 24000., 0.8), 0.).r;\n"
"		float th = (lump - mix(0.62, 0.13, cover) + 0.35 * (big - 0.5)) * 1500.;	// how thick here, meters\n"
"		th = min(th, 420. + 500. * lump);\n"
"		float mid = 1560. + 0.3 * max(th, 0.);\n"
"		sc = min(th * 0.8, (th * 0.62 - abs(p.z - mid) * (p.z < mid ? 1.7 : 1.)) + 120. * (b - 0.5));\n"
"	}\n"
"	imageStore(Out, c, vec4(vec2(d, sc) / (2. * FPA_FIELDFAR) + 0.5, 0., 0.));\n"
"}\n"
"#elif FPA_PASS == 3\n"
"float Inside(vec3 p)\n"
"{\n"
"	vec3 u = vec3(p.xy / FPA_FIELDWIDE, (p.z - FPA_FIELDLOW) / (FPA_FIELDHIGH - FPA_FIELDLOW));\n"
"	if (u.z > 1. || p.z < FPA_FIELDBASE)\n"
"		return 0.;\n"
"	vec2 s = textureLod(FPAStormShape, u, 0.).rg;\n"
"	return sat((max(s.r, s.g) - 0.5) * 2. * FPA_FIELDFAR / 160. + 0.3);\n"
"}\n"
"void main()\n"
"{\n"
"	ivec3 c = ivec3(gl_GlobalInvocationID.xy, int(Slices.x) + int(gl_WorkGroupID.z));\n"
"	vec3 u = (vec3(c) + 0.5) / FPA_FIELDVOX;\n"
"	vec3 p = vec3(u.xy * FPA_FIELDWIDE, mix(FPA_FIELDLOW, FPA_FIELDHIGH, u.z));\n"
"	float od = 0., st = 90., q = 0.;\n"
"	for (int i = 0; i < 7; i++)\n"
"	{\n"
"		od += Inside(p + FPASun.xyz * (q + st * 0.5)) * st;\n"
"		q += st;\n"
"		st *= 1.5;\n"
"	}\n"
"	float sky = Inside(p + vec3(0., 0., 180.)) * 250. + Inside(p + vec3(0., 0., 600.)) * 600.;\n"
"	vec2 light = vec2(exp(-od * 0.019) * 0.7 + exp(-od * 0.004) * 0.3, exp(-sky * 0.0009));\n"
"	// its fourth root: the dark end in fine steps, or they showed as hard edges\n"
"	imageStore(Out, c, vec4(sqrt(sqrt(light)), 0., 0.));\n"
"}\n"
"#else\n"
"float Slot;\n"
"float Inside(vec3 p)	// how much cloud, 0-1, in the storm's own frame\n"
"{\n"
"	vec3 u = vec3(p.xy / (2. * Storm[0].w) + 0.5, (p.z - FPA_STORMLOW) / (FPA_STORMHIGH - FPA_STORMLOW));\n"
"	if (any(lessThan(u, vec3(0.))) || any(greaterThan(u, vec3(1.))) || p.z < FPA_STORMBASE)\n"
"		return 0.;\n"
"	u.z = (Slot + clamp(u.z * FPA_STORMVOX.z, 0.5, FPA_STORMVOX.z - 0.5)) / (FPA_STORMVOX.z * float(FPA_STORMS));\n"
"	return sat((textureLod(FPAStormShape, u, 0.).r - 0.5) * 2. * FPA_STORMFAR / 260. + 0.3);\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	ivec3 c = ivec3(gl_GlobalInvocationID.xy, int(Slices.y) + int(gl_WorkGroupID.z));\n"
"	vec3 u = (vec3(c) + 0.5) / FPA_STORMVOX;\n"
"	vec3 p = vec3((u.xy * 2. - 1.) * Storm[0].w, mix(FPA_STORMLOW, FPA_STORMHIGH, u.z));\n"
"	Slot = (Slices.x - Slices.y);\n"
"	float od = 0., st = 160., q = 0.;\n"
"	for (int i = 0; i < 9; i++)\n"
"	{\n"
"		od += Inside(p + FPASun.xyz * (q + st * 0.5)) * st;\n"
"		q += st;\n"
"		st *= 1.45;\n"
"	}\n"
"	float sky = 0.;\n"
"	sky += Inside(p + vec3(0., 0., 400.)) * 400. + Inside(p + vec3(0., 0., 1500.)) * 1500. + Inside(p + vec3(0., 0., 4000.)) * 4000.;\n"
"	imageStore(Out, ivec3(c.xy, int(Slices.x) + int(gl_WorkGroupID.z)),\n"
"		vec4(exp(-od * 0.0175) * 0.6 + exp(-od * 0.0007) * 0.4, exp(-sky * 0.00021), 0., 0.));\n"
"}\n"
"#endif\n";

////////////////////////////////////////////////////////////////
//
// fpa: the sky, drawn coarse and cut to its palette (gl_rlight.c FPA_DrawSkyPicture)
//
////////////////////////////////////////////////////////////////

static const char fpa_sky_compute_shader[] =
FRAMEDATA_BUFFER
FPA_SKY_FUNCS
FPA_STORM_COMMON
"layout(local_size_x=8, local_size_y=8) in;\n"
"\n"
"layout(location=0) uniform vec4 FPAViewDir[3];	// ahead; right and up, each times the tangent of half the view\n"
"layout(location=3) uniform vec4 FPAPicSize;	// the picture's width and height; the view's, in screen pixels\n"
"layout(binding=7) uniform sampler3D FPACloudShape;	// billowed noise, the clouds' shapes\n"
"layout(binding=8) uniform sampler3D FPACloudDetail;	// finer billows, eating at their edges\n"
"layout(rgba8, binding=2) uniform writeonly image2D FPAPicture;\n"
"layout(binding=0) uniform sampler2D FPADepth;	// what is drawn so far\n"
"layout(location=38) uniform float FPAFarthest;	// where nothing is\n"
"\n"
"// a 4 by 4 ordered pattern (Bayer's), 0-15\n"
"const float FPA_BAYER[16] = float[16](0., 8., 2., 10., 12., 4., 14., 6., 3., 11., 1., 9., 15., 7., 13., 5.);\n"
"\n"
"float FPA_HG(float c, float g)\n"
"{\n"
"	return (1. - g * g) / (12.566 * pow(1. + g * g - 2. * g * c, 1.5));\n"
"}\n"
"\n"
"layout(binding=17) uniform sampler3D FPAStormShape;\n"
"layout(binding=18) uniform sampler3D FPAStormLight;\n"
"layout(binding=19) uniform sampler3D FPAFieldShape;\n"
"layout(binding=20) uniform sampler3D FPAFieldLight;\n"
"// four for each storm: where it is from the eye (x, y, meters), half its block's\n"
"// width, its place in the blocks; how frayed, how far its rain reaches, how hard it\n"
"// rains, seed; how far its rain drifts for each meter it falls (x, y), -, -; its\n"
"// lightning's place in it (x, y, z) and how bright\n"
"layout(location=4) uniform vec4 FPAStorm[FPA_STORMS * 4];\n"
"layout(location=36) uniform int FPAStormCount;\n"
"layout(location=37) uniform float FPAStormRise;	// how far their billows have risen, meters\n"
"\n"
"const float FPA_EARTH = 6371000.;\n"
"// how far along d the air is z meters over the ground, which curves away\n"
"float FPA_ReachHeight(float dz, float z)\n"
"{\n"
"	return FPA_EARTH * (sqrt(dz * dz + 2. * z / FPA_EARTH) - dz);\n"
"}\n"
"\n"
"vec3 FPA_Bolt = vec3(0.);	// lightning to the ground\n"
"vec4 FPA_StormRain = vec4(0., 0., 0., 1.);	// the storms' rain: its color, what it lets through\n"
"float FPA_StormRainAt = 1e9;	// how far off it is, meters\n"
"\n"
"vec3 FPA_StormPlace(int i, vec3 p)	// in the blocks\n"
"{\n"
"	vec4 s = FPAStorm[i * 4];\n"
"	float z = (p.z - FPA_STORMLOW) / (FPA_STORMHIGH - FPA_STORMLOW) * FPA_STORMVOX.z;\n"
"	return vec3((p.xy - s.xy) / (2. * s.z) + 0.5, (s.w * FPA_STORMVOX.z + clamp(z, 0.5, FPA_STORMVOX.z - 0.5)) / (FPA_STORMVOX.z * float(FPA_STORMS)));\n"
"}\n"
"float FPA_StormSurface(int i, vec3 p)\n"
"{\n"
"	return (textureLod(FPAStormShape, FPA_StormPlace(i, p), 0.).r - 0.5) * 2. * FPA_STORMFAR;\n"
"}\n"
"// the cauliflower on a cloud, meters out (or in): bulges of two sizes, as fine as a\n"
"// sky pixel shows; q its own frame, size 1 on a storm\n"
"float FPA_Bulge(vec3 q, float px, float size)\n"
"{\n"
"	q /= size;\n"
"	px /= size;\n"
"	float a = textureLod(FPACloudDetail, q / 2100., max(log2(px / 66.), 0.)).r - 0.42;\n"
"	float b = textureLod(FPACloudDetail, q.yzx / 700., max(log2(px / 22.), 0.)).r - 0.42;\n"
"	return (a * 760. + b * 300.) * size;\n"
"}\n"
"float FPA_StormBulge(int i, vec3 p, float px)\n"
"{\n"
"	vec4 k = FPAStorm[i * 4 + 1];\n"
"	vec3 q = vec3(p.xy - FPAStorm[i * 4].xy, p.z - FPAStormRise) + k.w * 313.;\n"
"	float near = clamp(2. - px / 20., 0., 1.);\n"
"	return (FPA_Bulge(q, px, 1.) + (near > 0. ? near * 190. * (textureLod(FPACloudDetail, q.zxy / 240., max(log2(px / 7.5), 0.)).r - 0.42) : 0.)) * (1. - 0.5 * k.x);\n"
"}\n"
"\n"
"// the low clouds' block at p, by the pattern there (FPA_Pattern)\n"
"vec3 FPA_FieldPlace(vec3 p, vec2 pat)\n"
"{\n"
"	return vec3((p.xy - FPACloudPos.xy / 28. + pat * 97.) / FPA_FIELDWIDE, (p.z - FPA_FIELDLOW) / (FPA_FIELDHIGH - FPA_FIELDLOW));\n"
"}\n"
"vec2 FPA_Field(sampler3D s, vec3 p)\n"
"{\n"
"	vec2 v = textureLod(s, FPA_FieldPlace(p, FPA_PatA), 0.).rg;\n"
"	return FPA_PatT > 0. ? mix(v, textureLod(s, FPA_FieldPlace(p, FPA_PatB), 0.).rg, FPA_PatT) : v;\n"
"}\n"
"// the light in it, along smooth curves from cell to cell (a cubic B-spline, by four\n"
"// looks): straight ramps drew the cells' squares on a dark cloud's underside\n"
"vec2 FPA_LightCells(vec3 u)\n"
"{\n"
"	vec2 x = u.xy * FPA_FIELDVOX.xy - 0.5, f = fract(x), i = x - f + 0.5, e = 1. - f;\n"
"	vec2 g0 = (e * e * e + 4. - 6. * f * f + 3. * f * f * f) / 6., g1 = 1. - g0;\n"
"	vec2 a = (i - 1. + (4. - 6. * f * f + 3. * f * f * f) / 6. / g0) / FPA_FIELDVOX.xy, b = (i + 1. + f * f * f / 6. / g1) / FPA_FIELDVOX.xy;\n"
"	return g0.y * (g0.x * textureLod(FPAFieldLight, vec3(a, u.z), 0.).rg + g1.x * textureLod(FPAFieldLight, vec3(b.x, a.y, u.z), 0.).rg)\n"
"		+ g1.y * (g0.x * textureLod(FPAFieldLight, vec3(a.x, b.y, u.z), 0.).rg + g1.x * textureLod(FPAFieldLight, vec3(b, u.z), 0.).rg);\n"
"}\n"
"vec2 FPA_LightIn(vec3 p)\n"
"{\n"
"	vec2 v = FPA_LightCells(FPA_FieldPlace(p, FPA_PatA));\n"
"	if (FPA_PatT > 0.)\n"
"		v = mix(v, FPA_LightCells(FPA_FieldPlace(p, FPA_PatB)), FPA_PatT);\n"
"	v *= v;	// kept as its fourth root\n"
"	return v * v;\n"
"}\n"
"// How far in from its surface, meters, each kind is worn away where there is less of\n"
"// it than the block was made with (the numbers fit how much ground cumulus of either\n"
"// cover stands over), and how gray what is there now is\n"
"vec2 FPA_Worn = vec2(0.);\n"
"float FPA_FieldGray = 0., FPA_ScHere = 0.;\n"
"void FPA_WearAt(vec2 m)\n"
"{\n"
"	// their own map, going along with them (gl_rlight.c FPA_CarryLowClouds)\n"
"	vec2 c = textureLod(FPACloudMap, vec3(FPA_PlaceOf(m - vec2(FPAClearZenith.w, FPAClearHorizon.w)), 2.), 0.).xy;\n"
"	FPA_ScHere = c.y;\n"
"	FPA_Worn = vec2(750., 515.) * max(FPACloudsA.xy - c, 0.) + 900. * (1. - smoothstep(vec2(0.), vec2(0.1, 0.15), c));\n"
"}\n"
"float FPA_FieldSurface(vec3 p)\n"
"{\n"
"	vec2 v = (FPA_Field(FPAFieldShape, p) - 0.5) * 2. * FPA_FIELDFAR - FPA_Worn;\n"
"	float s = max(v.x, v.y);\n"
"	FPA_FieldGray = v.y > v.x ? 0.25 + 0.45 * FPA_ScHere : 0.;\n"
"	// none where a storm stands, and sky between it and the storm's skirt\n"
"	for (int i = 0; i < FPAStormCount; i++)\n"
"		s = min(s, length(p.xy - FPAStorm[i * 4].xy) - 0.93 * FPAStorm[i * 4].z);\n"
"	return s;\n"
"}\n"
"float FPA_FieldBulge(vec3 p, float px)\n"
"{\n"
"	vec3 q = vec3(p.xy - FPACloudPos.xy / 28. + FPA_PatA * 97., p.z);\n"
"	// near enough, small hard bulges on the bulges\n"
"	float near = clamp(2. - px / 12., 0., 1.);\n"
"	return FPA_Bulge(q, px, 0.42) + (near > 0. ? near * 85. * (textureLod(FPACloudDetail, q.zxy / 105., max(log2(px / 3.3), 0.)).r - 0.42) : 0.);\n"
"}\n"
"// the storms, the cumulus and the stratocumulus along d: their light, and how much\n"
"// gets through them. From where a ray meets the cloud's height it steps as far as\n"
"// the nearest cloud is, so empty air costs little\n"
"// a crooked line's way across, meters, at height z: wide bends, and small ones on them\n"
"float FPA_Crook(float z, float seed)\n"
"{\n"
"	float s = 0., much = 260., size = 420.;\n"
"	for (int i = 0; i < 4; i++)\n"
"	{\n"
"		float a = z / size + seed, k = floor(a), f = a - k;\n"
"		s += much * (mix(fract(sin(k * 127.1 + float(i) * 31.7) * 43758.5), fract(sin((k + 1.) * 127.1 + float(i) * 31.7) * 43758.5), f) - 0.5);\n"
"		much *= 0.42;\n"
"		size *= 0.4;\n"
"	}\n"
"	return s;\n"
"}\n"
"// storm i's lightning to the ground, seen along d: a thin bright crooked line from the\n"
"// base down, a branch or two dying out in the air, and a little glow round it\n"
"vec3 FPA_BoltAt(int i, vec3 d, float pix)\n"
"{\n"
"	vec4 l = FPAStorm[i * 4 + 2];\n"
"	vec2 b = FPAStorm[i * 4 + 3].xy;\n"
"	float far = length(b);\n"
"	vec2 to = b / far;\n"
"	float on = dot(d.xy, to);\n"
"	if (on < 0.1)\n"
"		return vec3(0.);\n"
"	float t = far / on, side = (d.y * to.x - d.x * to.y) * t, z = d.z * t + far * far / (2. * FPA_EARTH);\n"
"	if (z > FPA_STORMBASE + 150. || abs(side) > 2500.)\n"
"		return vec3(0.);\n"
"	float wide = max(far * pix * 0.55, 7.), at = side - FPA_Crook(z, l.w);\n"
"	float v = exp(-at * at / (wide * wide));\n"
"	for (int j = 1; j <= 2; j++)\n"
"	{\n"
"		float from = FPA_STORMBASE * (0.95 - 0.3 * float(j)), down = from - z, s = j == 1 ? 1. : -1.;\n"
"		if (down < 0. || down > 520.)\n"
"			continue;\n"
"		at = side - FPA_Crook(from, l.w) - s * down * 0.75 - (FPA_Crook(z, l.w + 7. * float(j)) - FPA_Crook(from, l.w + 7. * float(j)));\n"
"		v = max(v, 0.6 * (1. - down / 520.) * exp(-at * at / (wide * wide)));\n"
"	}\n"
"	at = side - FPA_Crook(z, l.w);\n"
"	v += 0.16 * exp(-abs(at) / 160.);\n"
"	return vec3(0.86, 0.9, 1.) * v * l.z * exp(-far / 70000.);\n"
"}\n"
"// a stretch of cloud marched through: its light and what it lets through; adds how thick it is\n"
"vec4 FPA_CloudDone(vec3 acc, float trans, inout float thick)\n"
"{\n"
"	if (trans <= 0.03)\n"
"	{\n"
"		acc /= 1. - trans;\n"
"		trans = 0.;\n"
"	}\n"
"	float tau = -2. * log(max(trans, 1e-6));\n"
"	thick += tau;\n"
"	if (trans < 0.999)\n"
"		acc = FPA_Lit(acc / (1. - trans), tau) * (1. - trans);\n"
"	return vec4(acc, trans);\n"
"}\n"
"vec4 FPA_Volumes(vec3 d)\n"
"{\n"
"	bool field = FPACloudsA.x + FPACloudsA.y > 0.01;\n"
"	bool below = d.z <= 0.;	// only the rain, as it is at the horizon\n"
"	field = field && !below;\n"
"	d.z = max(d.z, 0.);\n"
"	if (FPAStormCount == 0 && !field)\n"
"		return vec4(0., 0., 0., 1.);\n"
"	float tl = FPA_ReachHeight(d.z, FPA_FIELDBASE), tb = FPA_ReachHeight(d.z, FPA_STORMBASE), te = FPA_ReachHeight(d.z, FPA_STORMHIGH);\n"
"	float lo[FPA_STORMS], hi[FPA_STORMS], t0 = 1e9, t1 = 0., a = max(dot(d.xy, d.xy), 1e-5);\n"
"	float dark = 0.4 * FPAWeather.w;\n"
"	FPA_GrayHere = 1. - (1. - 0.8 * FPA_PlaceB(d.xy * min(tl, 30000.)).x) * (1. - 0.8 * FPA_PlaceA(d.xy * min(tl, 30000.)).z);\n"
"	vec4 slow = FPA_CloudSun(0.02), shigh = FPA_CloudSun(0.07);	// the tops see the sun longer\n"
"	vec3 amb = FPA_Under(mix(FPAClearHorizon.rgb, FPAClearZenith.rgb, 0.6), FPA_GrayHere);\n"
"	amb = mix(vec3(dot(amb, vec3(0.333))), amb, 0.45) * 0.85 + FPAMoonColor.rgb * 3.;\n"
"	ivec2 bp = ivec2(gl_GlobalInvocationID.xy) & 3;\n"
"	float jit = (FPA_BAYER[bp.y * 4 + bp.x] + 0.5) / 16.;\n"
"	float pix = max(length(FPA_PixR), length(FPA_PixU));\n"
"\n"
"	float th = FPA_ReachHeight(d.z, FPA_FIELDHIGH);\n"
"	field = field && tl < 48000.;\n"
"	if (field)\n"
"	{\n"
"		t0 = tl;\n"
"		t1 = min(th, 48000.);\n"
"	}\n"
"	float fieldend = t1;\n"
"	float wet = 0., wetfar = 0., wetlit = 0., wetseen = 0.;\n"
"	for (int i = 0; i < FPAStormCount; i++)\n"
"	{\n"
"		vec4 s = FPAStorm[i * 4], k = FPAStorm[i * 4 + 1], l = FPAStorm[i * 4 + 2];\n"
"		float b = dot(s.xy, d.xy), cc = dot(s.xy, s.xy), v = b * b - a * (cc - s.z * s.z);\n"
"		lo[i] = 1e9;\n"
"		hi[i] = -1.;\n"
"		if (v > 0. && !below)\n"
"		{\n"
"			v = sqrt(v);\n"
"			lo[i] = max((b - v) / a, tb);\n"
"			hi[i] = min((b + v) / a, te);\n"
"			if (lo[i] < hi[i])\n"
"			{\n"
"				t0 = min(t0, lo[i]);\n"
"				t1 = max(t1, hi[i]);\n"
"			}\n"
"		}\n"
"		// its rain, under the base, so nearer than any cloud\n"
"		if (k.z > 0.01)\n"
"		{\n"
"			float w = k.y + 450. + length(l.xy) * FPA_STORMBASE;	// it leans\n"
"			v = b * b - a * (cc - w * w);\n"
"			if (v <= 0.)\n"
"				continue;\n"
"			v = sqrt(v);\n"
"			float ra = max((b - v) / a, 0.), rb = min((b + v) / a, tb);\n"
"			if (ra >= rb)\n"
"				continue;\n"
"			float hard = 0.0032 * pow(k.z, 0.63);	// rain dims what is behind it by its rate to the 0.63 (Atlas 1953), a little less here\n"
"			if (below)	// land would hide the foot of a far one\n"
"				hard *= 1. - smoothstep(5000., 12000., ra);\n"
"			// closer looks near its front, where most of what is seen of it is\n"
"			for (int j = 0; j < 14; j++)\n"
"			{\n"
"				float u = (float(j) + jit) / 14., t = ra + (rb - ra) * u * u, rd = 2. * u * (rb - ra) / 14.;\n"
"				vec3 p = vec3(d.xy * t, d.z * t + a * t * t / (2. * FPA_EARTH));\n"
"				vec2 o = p.xy - s.xy - l.xy * (FPA_STORMBASE - p.z);	// where these drops left the cloud\n"
"				float r = length(o), h = clamp(p.z / FPA_STORMBASE, 0., 1.);\n"
"				vec2 n = o + k.w * 71.;\n"
"				float shafts = 0.55 * textureLod(FPACloudShape, vec3(n / 5200., 0.3), 0.).r + 0.45 * textureLod(FPACloudShape, vec3(n.x / 3400., n.y / 3400., 0.7), 0.).r;\n"
"				float streak = textureLod(FPACloudDetail, vec3(n / 700., p.z / 40000.), max(log2(t * pix / 22.), 0.)).r;\n"
"				float m = FPA_RainEdge(o, k.y, k.w) * (0.45 + 0.55 * clamp(1. - r / k.y, 0., 1.));\n"
"				m *= mix(0.3, 1., smoothstep(0.4, 0.56, shafts)) * (0.5 + streak) * (0.7 + 0.3 * h);\n"
"				m *= hard * rd;\n"
"				wetseen += m * exp(-wet) * (streak + shafts);\n"
"				wet += m;\n"
"				wetfar += m * t;\n"
"				vec4 f = FPAStorm[i * 4 + 3];\n"
"				if (f.w > 0.)\n"
"					wetlit += m * f.w * exp(-dot(p.xy - f.xy, p.xy - f.xy) / 6e6);\n"
"			}\n"
"		}\n"
"	}\n"
"	if (wet > 0.001)\n"
"	{\n"
"		wetfar /= wet;\n"
"		float fd = exp(-wetfar / 70000.), th = 1. - exp(-wet);\n"
"		// lighter than the underside it falls from, so its curtains show against it\n"
"		// and streaked by the shafts in front, or a thick one would be a flat gray wall\n"
"		vec3 c = amb * mix(0.8, 0.52, th) * (1.3 - 0.35 * wetseen / th) * (1. - 0.3 * dark) * (1. + 2.5 * FPASunColor.w * FPAWeather.w);\n"
"		c += vec3(0.8, 0.85, 1.) * 0.4 * wetlit / wet;\n"
"		FPA_StormRain = vec4(mix(FPA_HazeHere, c, fd) * th, 1. - th);\n"
"		FPA_StormRainAt = wetfar;\n"
"	}\n"
"\n"
"	for (int i = 0; i < FPAStormCount; i++)\n"
"		if (FPAStorm[i * 4 + 2].z > 0. && !below)\n"
"			FPA_Bolt += FPA_BoltAt(i, d, pix);\n"
"\n"
"	vec3 acc = vec3(0.);\n"
"	float trans = 1., cs = dot(d, FPASun.xyz);\n"
"	float phase = (0.7 * FPA_HG(cs, 0.6) + 0.3 * FPA_HG(cs, -0.2)) * 12.566;\n"
"	float t = t0, tau = 0.;\n"
"	vec4 front = vec4(0., 0., 0., 1.);	// the clouds nearer than the rain\n"
"	bool rained = wet <= 0.001;\n"
"	for (int n = 0; n < 120 && t < t1 && trans > 0.03; n++)\n"
"	{\n"
"		vec3 p = vec3(d.xy * t, d.z * t + a * t * t / (2. * FPA_EARTH));\n"
"		if (!rained && t > wetfar)\n"
"		{\n"
"			front = FPA_CloudDone(acc, trans, tau);\n"
"			acc = vec3(0.);\n"
"			trans = 1.;\n"
"			rained = true;\n"
"		}\n"
"		float sd = -1e5, px = t * pix, lowgray = 0.;\n"
"		int at = -1;\n"
"		for (int i = 0; i < FPAStormCount; i++)\n"
"		{\n"
"			if (t >= hi[i])\n"
"				continue;\n"
"			float s = t < lo[i] ? (t - lo[i]) * 1.8 - 10. : FPA_StormSurface(i, p);\n"
"			if (s > sd)\n"
"			{\n"
"				sd = s;\n"
"				at = t < lo[i] ? -1 : i;\n"
"			}\n"
"		}\n"
"		if (field && t < fieldend)\n"
"		{\n"
"			FPA_Pattern(0, p.xy * 28.);\n"
"			FPA_WearAt(p.xy);\n"
"			float s = FPA_FieldSurface(p);\n"
"			lowgray = FPA_FieldGray;\n"
"			if (s > sd)\n"
"			{\n"
"				sd = s;\n"
"				at = FPA_STORMS;\n"
"			}\n"
"		}\n"
"		bool low = at == FPA_STORMS;	// cumulus or stratocumulus\n"
"		if (at < 0 || sd < (low ? -180. : -420.))\n"
"		{\n"
"			t += max(-sd * (low ? 0.75 : 0.55), max(low ? 40. : 60., px));\n"
"			continue;\n"
"		}\n"
"		float soft = low ? 0. : FPAStorm[at * 4 + 1].x;\n"
"		sd += low ? FPA_FieldBulge(p, px) : FPA_StormBulge(at, p, px);\n"
"		float rho = clamp(sd / (low ? clamp(px * 5., 45., 130.) : clamp(px * 14., 120., 240.) * (1. + 3. * soft)), 0., 1.);\n"
"		float dt = sd < -90. ? max(-sd * 0.5, 45.) : max(low ? clamp(px * 2.5, 22., 50.) : clamp(px * 6., 50., 80.), px * 0.8) * (n == 0 ? jit + 0.5 : 1.);\n"
"		if (rho > 0.01)\n"
"		{\n"
"			float base = low ? FPA_FIELDBASE : FPA_STORMBASE, h = clamp((p.z - base) / (12500. - base), 0., 1.);\n"
"			vec3 to = p + FPASun.xyz * (low ? 200. : 420.);\n"
"			vec2 li = low ? FPA_LightIn(to) : textureLod(FPAStormLight, FPA_StormPlace(at, to), 0.).rg;\n"
"			if (low)	// less shade where the block's other clouds are worn away\n"
"				li = pow(li, vec2(1. / (1. + min(FPA_Worn.x, FPA_Worn.y) / 250.)));\n"
"			// the bulges shade one another: the way out toward the sun\n"
"			vec3 n1 = p + FPASun.xyz * (low ? 80. : 160.);\n"
"			float near = low ? clamp((FPA_FieldSurface(n1) + FPA_FieldBulge(n1, px)) / 150., 0., 1.)\n"
"				: clamp((FPA_StormSurface(at, n1) + FPA_StormBulge(at, n1, px)) / 260., 0., 1.);\n"
"			float tol = li.x * (0.3 + 0.7 * exp(-near * 2.));\n"
"			float sky = low ? FPA_LightIn(p).g : textureLod(FPAStormLight, FPA_StormPlace(at, p), 0.).g;\n"
"			float gray = low ? lowgray : textureLod(FPAStormShape, FPA_StormPlace(at, p), 0.).g;\n"
"			vec4 sun = mix(slow, shigh, h);\n"
"			// a cumulus' own height, dark at its base and bright at its top\n"
"			float up = low ? clamp((p.z - FPA_FIELDBASE) / 1100., 0., 1.) : 0.45 * h;\n"
"			vec3 c = sun.rgb * sun.a * 5. * (1. - dark) * tol * phase * 0.23 + amb * (low ? 0.56 + 0.36 * up : 0.5 + up) * (low ? 0.6 + 0.4 * sky : 0.4 + 0.6 * sky);\n"
"			float m = max(c.r, max(c.g, c.b));\n"
"			if (m > 0.6)\n"
"				c *= (0.6 + 0.34 * (1. - exp(-(m - 0.6) / 0.45))) / m;\n"
"			c *= 1. - gray * (low ? 0.55 : 0.72 * pow(1. - h, 0.9));\n"
"			// its own lightning, lighting it from inside\n"
"			vec4 f = low ? vec4(0.) : FPAStorm[at * 4 + 3];\n"
"			if (f.w > 0.)\n"
"			{\n"
"				vec3 v = p - f.xyz;\n"
"				c += vec3(0.8, 0.85, 1.) * f.w * (0.9 * exp(-dot(v, v) / 5e6) + 0.4 * exp(-dot(v, v) / 5e7));\n"
"			}\n"
"			// the air on the way\n"
"			float fd = exp(-t / 70000.);\n"
"			c = mix(FPA_HazeHere, c, fd);\n"
"			float al = 1. - exp(-rho * (low ? clamp(0.3 / px, 0.035, 0.06) : 0.035) * (1. - 0.6 * soft) * dt);\n"
"			if (low)\n"
"				al *= 1. - smoothstep(30000., 48000., t);\n"
"			acc += trans * al * c;\n"
"			trans *= 1. - al;\n"
"		}\n"
"		t += dt;\n"
"	}\n"
"	vec4 back = FPA_CloudDone(acc, trans, tau);\n"
"	if (!rained)	// no cloud beyond it\n"
"	{\n"
"		front = back;\n"
"		back = vec4(0., 0., 0., 1.);\n"
"	}\n"
"	FPA_Thick += tau + wet;\n"
"	FPA_Bolt *= front.a;\n"
"	vec4 r = FPA_StormRain;\n"
"	return vec4(front.rgb + front.a * (r.rgb + r.a * back.rgb), front.a * r.a * back.a);\n"
"}\n"
"\n"
"vec3 FPA_Cumulus(vec3 col, vec3 d)\n"
"{\n"
"	vec4 v = FPA_Volumes(d);\n"
"	return v.rgb + col * v.a;\n"
"}\n"
"// how much shows of something t meters off drawn after the storms: their rain hides\n"
"// what is beyond it\n"
"float FPA_PastRain(float t)\n"
"{\n"
"	return mix(1., FPA_StormRain.a, smoothstep(0.7, 1.3, t / FPA_StormRainAt));\n"
"}\n"
"vec3 FPA_BehindRain(vec3 col)\n"
"{\n"
"	return col + FPA_Bolt * (0.45 + 0.55 * FPA_StormRain.a);\n"
"}\n"
"\n"
"// the sky's colors cut to its palette, the nearest by eye (OKLab, as the\n"
"// palette's software look does), no smoothing; between the nearest two\n"
"// colors by an ordered 4 by 4 pattern (Bayer's), so a gradient steps in\n"
"// dithered bands as 256-color skies did\n"
"vec3 FPA_OKLab(vec3 c)\n"
"{\n"
"	c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThan(c, vec3(0.04045)));\n"
"	vec3 lms = vec3(dot(c, vec3(0.4122214708, 0.5363325363, 0.0514459929)),\n"
"		dot(c, vec3(0.2119034982, 0.6806995451, 0.1073969566)),\n"
"		dot(c, vec3(0.0883024619, 0.2817188376, 0.6299787005)));\n"
"	lms = pow(lms, vec3(1. / 3.));\n"
"	return vec3(dot(lms, vec3(0.2104542553, 0.7936177850, -0.0040720468)),\n"
"		dot(lms, vec3(1.9779984951, -2.4285922050, 0.4505937099)),\n"
"		dot(lms, vec3(0.0259040371, 0.7827717662, -0.8086757660)));\n"
"}\n"
"\n"
"// the cut: an even grid of colors in OKLab (40 steps of lightness, fine\n"
"// steps of hue), each pixel dithered to its nearest corners by the 4x4\n"
"// Bayer, as a 256-color game stepped its sky; neighboring colors are always\n"
"// close, so the sky's fades never jump to another hue in rings\n"
"vec3 FPA_SkyCut(vec3 c, ivec2 px)\n"
"{\n"
"	const vec3 S = vec3(1. / 40., 0.02, 0.02);\n"
"	ivec2 q = px & 3;\n"
"	vec3 g = FPA_OKLab(clamp(c, 0., 1.)) / S, f = floor(g);\n"
"	vec3 k = (f + step(vec3((FPA_BAYER[q.y * 4 + q.x] + 0.5) / 16.), g - f)) * S;\n"
"	vec3 lms = vec3(k.x + 0.3963377774 * k.y + 0.2158037573 * k.z,\n"
"		k.x - 0.1055613458 * k.y - 0.0638541728 * k.z,\n"
"		k.x - 0.0894841775 * k.y - 1.2914855480 * k.z);\n"
"	lms = lms * lms * lms;\n"
"	vec3 rgb = clamp(vec3(dot(lms, vec3(4.0767416621, -3.3077115913, 0.2309699292)),\n"
"		dot(lms, vec3(-1.2684380046, 2.6097574011, -0.3413193965)),\n"
"		dot(lms, vec3(-0.0041960863, -0.7034186147, 1.7076147010))), 0., 1.);\n"
"	return mix(rgb * 12.92, 1.055 * pow(rgb, vec3(1. / 2.4)) - 0.055, greaterThan(rgb, vec3(0.0031308)));\n"
"}\n"
"\n"
"#if FPA_SUNPASS\n"
"// how much of the sun gets through the clouds to the eye: 64 places over its\n"
"// disc, once a frame, for its glare\n"
"layout(std430, binding=6) restrict writeonly buffer FPASunBuffer { float FPASunThrough; };\n"
"shared float Through[64];\n"
"void main()\n"
"{\n"
"	uint i = gl_LocalInvocationIndex;\n"
"	vec3 s = FPASun.xyz, r = normalize(cross(s, vec3(0., 0., 1.))), u = cross(r, s);\n"
"	float a = float(i) * 2.39996, m = sqrt((float(i) + 0.5) / 64.) * 0.04;	// 2.3 degrees\n"
"	vec3 d = normalize(s + (r * cos(a) + u * sin(a)) * m);\n"
"	FPA_PixR = r * 0.003;\n"
"	FPA_PixU = u * 0.003;\n"
"	if (d.z > 0. && s.z > -0.1)\n"
"		FPA_Clouds(vec3(0.), d, d.z, 1.);\n"
"	Through[i] = exp(-0.5 * FPA_Thick);\n"
"	barrier();\n"
"	if (i == 0u)\n"
"	{\n"
"		float t = 0.;\n"
"		for (int k = 0; k < 64; k++)\n"
"			t += Through[k];\n"
"		FPASunThrough = t / 64.;\n"
"	}\n"
"}\n"
"#else\n"
"void main()\n"
"{\n"
"	ivec2 px = ivec2(gl_GlobalInvocationID.xy);\n"
"	if (px.x >= int(FPAPicSize.x) || px.y >= int(FPAPicSize.y))\n"
"		return;\n"
"	if (FPASkyView.w == 4. && FPAFarthest >= 0.)\n"
"	{	// none where something hides all of it\n"
"		vec2 at = FPASkyView.xy + vec2(px * 4), one = 1. / vec2(textureSize(FPADepth, 0));\n"
"		bool seen = false;\n"
"		for (int i = 0; i < 4; i++)\n"
"			seen = seen || any(equal(textureGather(FPADepth, (at + 1. + 2. * vec2(i & 1, i >> 1)) * one), vec4(FPAFarthest)));\n"
"		if (!seen)\n"
"			return;\n"
"	}\n"
"	vec2 s = (vec2(px) + 0.5) * FPASkyView.w / FPAPicSize.zw * 2. - 1.;\n"
"	vec3 dir = normalize(FPAViewDir[0].xyz + s.x * FPAViewDir[1].xyz + s.y * FPAViewDir[2].xyz);\n"
"	vec2 ds = 2. * FPASkyView.w / FPAPicSize.zw;	// one sky pixel, in s\n"
"	FPA_PixR = normalize(FPAViewDir[0].xyz + (s.x + ds.x) * FPAViewDir[1].xyz + s.y * FPAViewDir[2].xyz) - dir;\n"
"	FPA_PixU = normalize(FPAViewDir[0].xyz + s.x * FPAViewDir[1].xyz + (s.y + ds.y) * FPAViewDir[2].xyz) - dir;\n"
"	vec3 c = FPA_SkyColor(vec3(dir.xy, dir.z * 3.));\n"
"	imageStore(FPAPicture, px, vec4(FPA_SkyCut(c, px), exp(-FPA_Thick) * FPA_Behind));\n"
"}\n"
"#endif\n";

// what lies or grows at a wall's foot takes its light from here, not from in the wall: how far
// to step from xy to be 14 units off it (wants FPASnowTex)
#define FPA_OFF_WALL \
"vec3 FPA_OffWall(vec2 xy)\n"\
"{\n"\
"	vec2 o = 1. / (FPAGrid.w * vec2(FPAGridSize.xy)), at = (xy - FPAGrid.xy) * o;\n"\
"	float r = textureLod(FPASnowTex, at, 0.).r;\n"\
"	if (r >= 14.)\n"\
"		return vec3(0.);\n"\
"	o *= FPAGrid.w;\n"\
"	vec2 away = vec2(textureLod(FPASnowTex, at + vec2(o.x, 0.), 0.).r - textureLod(FPASnowTex, at - vec2(o.x, 0.), 0.).r,\n"\
"		textureLod(FPASnowTex, at + vec2(0., o.y), 0.).r - textureLod(FPASnowTex, at - vec2(0., o.y), 0.).r);\n"\
"	return length(away) > 0.1 ? vec3(normalize(away) * (14. - r), 0.) : vec3(0.);\n"\
"}\n"\

////////////////////////////////////////////////////////////////
//
// fpa: light by the spot (gl_rlight.c FPA_LightSpots): each spot in view lit once, by the
// same sums as the world shader's
//
////////////////////////////////////////////////////////////////

static const char fpa_spots_compute_shader[] =
FRAMEDATA_BUFFER
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
FPA_SPOTS_BUFFER
"#define FPA_REMEMBER 1\n"
"#define FPA_ROUGH 1\n"
FPA_REMEMBER_FUNCS
FPA_BODY_FUNCS
"layout(binding=8) uniform sampler2D FPASnowTex;\n"
FPA_OFF_WALL
"layout(local_size_x=64) in;\n"
"void main()\n"
"{\n"
"	uint i = gl_GlobalInvocationID.x;\n"
"	if (i >= FPASpotCount)\n"
"		return;\n"
"	uint slot = FPASpotList[i];\n"
"	FPASpot s = FPASpots[slot];\n"
"	vec3 p = s.pos, n;\n"
"	n.xy = unpackSnorm2x16(s.normal);\n"
"	n.z = 1. - abs(n.x) - abs(n.y);\n"
"	if (n.z < 0.)\n"
"		n.xy = (1. - abs(n.yx)) * mix(vec2(-1.), vec2(1.), greaterThanEqual(n.xy, vec2(0.)));\n"
"	n = normalize(n);\n"
"\n"
"	FPA_MapFacing = n;\n"
"	// what it is known to see, for a second or two (the sun moves on)\n"
"	uint frame = uint(FPABoxCount.y);\n"
"	fpa_mem = uvec4(0u, 0u, s.fixedA, s.fixedB);\n"
"	fpa_sunmoon = s.sunmoon & 0xffffu;\n"
"	fpa_since = s.sunmoon >> 16;\n"
"	fpa_rough = (s.fixedA & s.fixedB) == ~0u && fpa_sunmoon == 0xffffu;	// new to the eye: many of them come at once\n"
"	if (FPA_LookAgain(p))\n"
"	{\n"
"		FPA_Forget();	// (what it knew was a real look: fpa_rough stays)\n"
"		s.open &= 255u;\n"
"	}\n"
"	// a plant or a stone stands in the grid itself: light is looked for a little off, so it\n"
"	// doesn't shade itself; and how much of the sky gets down to it is remembered too\n"
"	uint prop = s.open >> 2 & 3u;\n"
"	if (prop == 3u)\n"
"	{	// lying snow: what it sees of the sun and the moon, and the bounce; its own shader adds them up by the pixel\n"
"		if (max(FPASunColor.r, FPASunColor.g) > 0.002)\n"
"			FPA_Sky(0u, p + n * 2., FPASun.xyz);\n"
"		if (max(FPAMoonColor.r, FPAMoonColor.b) > 0.002)\n"
"			FPA_Sky(8u, p + n * 2., FPAMoon.xyz);\n"
"		if (fpa_roughly)\n"
"			fpa_since = frame - 128u & 0xffffu;	// looked at well in a moment\n"
"		if (fpa_learned)\n"
"			FPASpots[slot].sunmoon = fpa_since << 16 | fpa_sunmoon;\n"
"		vec3 bounce = FPAProbeSize.w != 0 ? FPA_Bounce(p + FPA_OffWall(p.xy), normalize(n + vec3(0., 0., 1.))) * FPABounce.x : vec3(0.);	// more of the sky than of what stands beside: that is snow too\n"
"		uvec3 b = uvec3(sqrt(clamp(bounce, 0., 1.)) * 1023. + 0.5);\n"
"		FPASpotLight[slot] = b.r | b.g << 10 | b.b << 20;\n"
"		// what the player's body leaves of the sun, the moon and the lamps, where other ground keeps its lamps\n"
"		vec4 body = vec4(FPA_Body(p + n * 0.5, FPASun.xyz, 1e6, 0.0175), FPA_Body(p + n * 0.5, FPAMoon.xyz, 1e5, 0.0175), 1., 1.);\n"
"		float all_ = 0., left = 0., least = 1.;\n"
"		for (uint j = 0u; j < NumLights; j++)\n"
"			if (distance(p, Lights[j].origin) < Lights[j].radius)\n"
"				least = min(least, FPA_BodyLamp(p + n * 0.5, Lights[j].origin, Lights[j].minlight));\n"
"		for (uint j = 0u; j < NumLights && least < 1.; j++)\n"
"		{\n"
"			Light l = Lights[j];\n"
"			float d = distance(p, l.origin);\n"
"			if (d >= l.radius || FPA_Blocked(l.origin, p + n * 2.))\n"
"				continue;\n"
"			float v = (l.minlight < 0. ? FPA_FlameFall(p - l.origin, p, l.radius, 0.) : FPA_LampFall(d, l.radius)) * (l.color.r + l.color.g + l.color.b);\n"
"			all_ += v;\n"
"			left += v * FPA_BodyLamp(p + n * 0.5, l.origin, l.minlight);\n"
"		}\n"
"		if (all_ > 0.)\n"
"			body.z = left / all_;\n"
"		FPASpots[slot].fixedB = packUnorm4x8(body);\n"
"		return;\n"
"	}\n"
"	float own = prop == 0u ? 0. : prop == 1u ? 2. : 9.;\n"
"\n"
"	vec3 light = vec3(0.);\n"
"	for (uint j = 0u; j < NumLights; j++)\n"
"	{\n"
"		Light l = Lights[j];\n"
"		float dist = dot(l.origin - p, n);	// lit only from its front\n"
"		if (dist <= 0.)\n"
"			continue;\n"
"		float d = length(p - l.origin), v;\n"
"		if (d >= l.radius)\n"
"			continue;\n"
"		if (l.minlight < 0.)	// the player's own light\n"
"			v = FPA_FlameFall(p - l.origin, p, l.radius, -1. - l.minlight);\n"
"		else\n"
"			v = FPA_LampFall(d, l.radius) * FPA_Facing(dist / max(d, 1e-3));\n"
"		if (v <= 0.)\n"
"			continue;\n"
"		// fixed lights are numbered from 0.001 on (R_PushDlights)\n"
"		light += FPA_BodyLamp(p + n, l.origin, l.minlight) * v * l.color * FPA_From(l.origin, p + n + (own > 0. ? (l.origin - p) * min(own / max(length(l.origin - p), 1e-3), 0.5) : vec3(0.)), l.minlight > 0. && l.minlight < 0.5 ? int(l.minlight * 1000. + 0.5) - 1 : -1);\n"
"	}\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		float ds = dot(FPASun.xyz, n), dm = dot(FPAMoon.xyz, n);\n"
"		if (ds > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002)\n"
"			light += FPASunColor.rgb * ds * FPA_Sky(0u, p + n + FPASun.xyz * own, FPASun.xyz) * FPA_Body(p + n * 0.5, FPASun.xyz, 1e6, 0.0175);\n"
"		if (dm > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002)\n"
"			light += FPAMoonColor.rgb * dm * FPA_Sky(8u, p + n + FPAMoon.xyz * own, FPAMoon.xyz) * FPA_Body(p + n * 0.5, FPAMoon.xyz, 1e5, 0.0175);\n"
"		float open = 1.;\n"
"		if (prop != 0u && FPASunColor.w > 0.)\n"
"		{\n"
"			if (s.open >> 8 == 0u)\n"
"			{\n"
"				s.open |= 1u + uint(FPA_SkyOpen(p + n + vec3(0., 0., own)) * 254. + 0.5) << 8;\n"
"				if (!FPA_Beyond(p))\n"
"					FPASpots[slot].open = s.open;\n"
"			}\n"
"			open = float((s.open >> 8) - 1u) / 254.;\n"
"		}\n"
"		else if (FPASunColor.w > 0.)\n"
"			open = FPA_SkyOpen(p + n);\n"
"		if (FPASunColor.w > 0.)\n"
"			light += open * vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * max(n.z, 0.));\n"
"	}\n"
"	if (FPAProbeSize.w != 0)\n"
"	{\n"
"		vec3 bounce = prop != 0u ? FPA_BounceIn(p, n) : FPA_Bounce(p, n) * mix(1., FPA_Openness(p, n), FPABounce.y);\n"
"		light += bounce * FPABounce.x;\n"
"	}\n"
"	if (s.open == 2u && FPAClouds.w > 0.5 && n.z > 0.35 && !FPA_Beyond(p))\n"
"		FPASpots[slot].open = s.open = FPA_SkyVisible(p + n, vec3(0., 0., 1.)) ? 1u : 0u;	// for lying snow\n"
"	if (fpa_roughly)\n"
"		fpa_since = frame - 128u & 0xffffu;	// looked at well in a moment\n"
"	if (fpa_learned)\n"
"	{\n"
"		FPASpots[slot].sunmoon = fpa_since << 16 | fpa_sunmoon;\n"
"		FPASpots[slot].fixedA = fpa_mem.z;\n"
"		FPASpots[slot].fixedB = fpa_mem.w;\n"
"	}\n"
"	uvec3 c = uvec3(sqrt(min(light, vec3(1.))) * 1023. + 0.5);\n"
"	FPASpotLight[slot] = c.r | c.g << 10 | c.b << 20 | (s.open == 1u ? 1u << 30 : 0u);\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: light probes (gl_rlight.c FPA_UpdateProbes)
//
////////////////////////////////////////////////////////////////

static const char fpa_probes_compute_shader[] =
"#define FPA_LEAVES 0.6\n"
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
"layout(local_size_x=64) in;\n"
"\n"
"struct FPALight\n"
"{\n"
"	vec3	origin;\n"
"	float	radius;\n"
"	vec3	color;\n"
"	float	minlight;\n"
"};\n"
"\n"
"layout(std430, binding=4) restrict readonly buffer FPALightBuffer\n"
"{\n"
"	FPALight FPALights[];\n"
"};\n"
"\n"
"layout(std430, binding=5) restrict readonly buffer ProbeListBuffer\n"
"{\n"
"	int ProbeList[];\n"
"};\n"
"\n"
"layout(rgba16f, binding=1) uniform restrict image3D FPAProbes;\n"
"layout(binding=15) uniform usampler3D FPASeenTex;\n"
"\n"
"layout(std140, binding=1) uniform FPAProbeJobUBO\n"
"{\n"
"	ivec4	Job;	// -, how many probes, frame number, number of lights\n"
"};\n"
"\n"
"const int RAYS = 32;\n"
"\n"
"// direct light at a surface point p facing n, as the world shader lights it\n"
"vec3 FPA_DirectAt(vec3 p, vec3 n)\n"
"{\n"
"	vec3 sum = vec3(0.);\n"
"	for (int j = 0; j < Job.w; j++)\n"
"	{\n"
"		FPALight l = FPALights[j];\n"
"		float dist = dot(l.origin - p, n);\n"
"		if (dist <= 0.)\n"
"			continue;\n"
"		float d = length(l.origin - p), v = FPA_LampFall(d, l.radius) * FPA_Facing(dist / max(d, 1e-3));\n"
"		if (v <= 0.)\n"
"			continue;\n"
"		if (FPA_Blocked(l.origin, p + n))\n"
"			continue;\n"
"		sum += v * l.color * FPA_Tint;\n"
"	}\n"
"	// the sun and the moon where the sky is open toward them\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		float ds = dot(FPASun.xyz, n);\n"
"		if (ds > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(p + n))\n"
"			sum += FPASunColor.rgb * ds * FPA_Tint;\n"
"		float dm = dot(FPAMoon.xyz, n);\n"
"		if (dm > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_SkyVisible(p + n, FPAMoon.xyz))\n"
"			sum += FPAMoonColor.rgb * dm * FPA_Tint;\n"
"	}\n"
"	return min(sum, vec3(1.));\n"
"}\n"
"\n"
"// the bounce light the probes already hold at a surface point p facing n (the\n"
"// probe nearest a point half a spacing in front of it): light bounced before,\n"
"// so it goes on bouncing, a bounce more each time the probes are refreshed\n"
"vec3 FPA_ProbeLight(vec3 p, vec3 n)\n"
"{\n"
"	ivec3 q = ivec3(floor((p + n * (FPAProbe.w * 0.5) - FPAProbe.xyz) / FPAProbe.w + 0.5));\n"
"	if (FPAGridSize.w > 1)	// the nearest of those seen from here\n"
"	{\n"
"		vec3 from = p + n * 6., g = (from - FPAProbe.xyz) / FPAProbe.w, f = fract(g);\n"
"		uint seen = texelFetch(FPASeenTex, clamp(ivec3(floor((from - FPAGrid.xyz) / FPAGrid.w)), ivec3(0), FPAGridSize.xyz - 1), 0).r;\n"
"		float best = -1.;\n"
"		for (int i = 0; i < 8; i++)\n"
"		{\n"
"			ivec3 c = ivec3(i & 1, (i >> 1) & 1, (i >> 2) & 1);\n"
"			vec3 w = mix(vec3(1.) - f, f, vec3(c));\n"
"			if ((seen >> uint(i) & 1u) != 0u && w.x * w.y * w.z > best)\n"
"			{\n"
"				best = w.x * w.y * w.z;\n"
"				q = ivec3(floor(g)) + c;\n"
"			}\n"
"		}\n"
"		if (best < 0.)\n"
"			return vec3(0.);\n"
"	}\n"
"	if (any(lessThan(q, ivec3(0))) || any(greaterThanEqual(q, FPAProbeSize.xyz)))\n"
"		return vec3(0.);\n"
"	ivec3 base = ivec3(q.x * 6, q.y, q.z);\n"
"	vec4 bx = imageLoad(FPAProbes, base + ivec3(n.x > 0. ? 0 : 1, 0, 0));\n"
"	if (bx.a < 0.5)\n"
"		return vec3(0.);\n"
"	vec3 by = imageLoad(FPAProbes, base + ivec3(n.y > 0. ? 2 : 3, 0, 0)).rgb;\n"
"	vec3 bz = imageLoad(FPAProbes, base + ivec3(n.z > 0. ? 4 : 5, 0, 0)).rgb;\n"
"	vec3 n2 = n * n;\n"
"	return n2.x * bx.rgb + n2.y * by + n2.z * bz;\n"
"}\n"
"\n"
"// a lane a ray, two probes a group: a probe's rays walked one after another\n"
"// held up the whole picture (a millisecond for a dozen probes)\n"
"shared vec3 RayDir[64], RayLight[64];\n"
"shared bool Open[2];\n"
"\n"
"void main()\n"
"{\n"
"	int lane = int(gl_LocalInvocationID.x), half_ = lane / RAYS, i = lane % RAYS;\n"
"	int k = int(gl_WorkGroupID.x) * 2 + half_;\n"
"	int idx = k < Job.y ? ProbeList[k] & 0x3fffffff : 0;	// (the bit above: it has no light yet that is worth keeping)\n"
"	ivec3 q = ivec3(idx % FPAProbeSize.x, (idx / FPAProbeSize.x) % FPAProbeSize.y, idx / (FPAProbeSize.x * FPAProbeSize.y));\n"
"	vec3 pos = FPAProbe.xyz + vec3(q) * FPAProbe.w;\n"
"	ivec3 cell = ivec3(floor((pos - FPAGrid.xyz) / FPAGrid.w));\n"
"	bool open = k < Job.y && all(greaterThanEqual(cell, ivec3(0))) && all(lessThan(cell, FPAGridSize.xyz)) &&\n"
"		texelFetch(FPAGridTex, cell, 0).a <= 0.5 && !FPA_InWall(cell, pos);\n"
"	vec3 d = vec3(0.), L = vec3(0.);\n"
"	if (open)\n"
"	{\n"
"		float turn = fract(float(Job.z) * 0.6180339 + float(idx) * 0.1234567);\n"
"		float z = 1. - (2. * float(i) + 1.) / float(RAYS);\n"
"		float r = sqrt(max(0., 1. - z * z));\n"
"		float a = (float(i) + turn) * 2.3999632;\n"
"		vec3 hit, nrm;\n"
"		ivec3 hc;\n"
"		d = vec3(cos(a) * r, sin(a) * r, z);\n"
"		// a ray that reaches the sky brings back the sky's light (gl_rlight.c\n"
"		// FPA_SetupSky); one that meets a surface, what bounces off it: the\n"
"		// light falling on it directly and the bounce light already there\n"
"		if (FPA_Cast(pos, d, 1024., hit, nrm, hc))\n"
"		{\n"
"			vec3 through = FPA_Tint;\n"
"			L = FPASun.w != 0. && FPA_IsSky(hc) ? FPASkyLight.rgb :\n"
"				FPA_ColorOf(hc) * (FPA_DirectAt(hit, nrm) + FPA_ProbeLight(hit, nrm));\n"
"			L *= through;\n"
"		}\n"
"		else if (FPAGridSize.w == 3 && d.z > 0.)\n"
"			L = FPASkyLight.rgb * FPA_Tint;	// far over a wide land and nothing met: the sky\n"
"	}\n"
"	RayDir[lane] = d;\n"
"	RayLight[lane] = L;\n"
"	if (i == 0)\n"
"		Open[half_] = open;\n"
"	barrier();\n"
"\n"
"	// the first twelve lanes each add up one of the two probes' six directions\n"
"	if (lane >= 12)\n"
"		return;\n"
"	half_ = lane / 6;\n"
"	int b = lane % 6;\n"
"	k = int(gl_WorkGroupID.x) * 2 + half_;\n"
"	if (k >= Job.y)\n"
"		return;\n"
"	idx = ProbeList[k] & 0x3fffffff;\n"
"	ivec3 at = ivec3((idx % FPAProbeSize.x) * 6 + b, (idx / FPAProbeSize.x) % FPAProbeSize.y, idx / (FPAProbeSize.x * FPAProbeSize.y));\n"
"	if (!Open[half_])\n"
"	{\n"
"		imageStore(FPAProbes, at, vec4(0.));\n"
"		return;\n"
"	}\n"
"	vec3 sum = vec3(0.);\n"
"	for (i = 0; i < RAYS; i++)\n"
"	{\n"
"		float c = RayDir[half_ * RAYS + i][b / 2];\n"
"		sum += RayLight[half_ * RAYS + i] * max((b & 1) == 0 ? c : -c, 0.);\n"
"	}\n"
"	// blended into what the probe had, so it settles without flicker\n"
"	vec4 old = imageLoad(FPAProbes, at);\n"
"	imageStore(FPAProbes, at, vec4(mix(old.rgb, sum * (4. / float(RAYS)), old.a > 0.5 && ProbeList[k] < 0x40000000 ? 0.2 : 1.0), 1.));\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: which of the eight probes round it each cell sees (gl_rlight.c FPA_FindSeen)
//
////////////////////////////////////////////////////////////////

static const char fpa_seen_compute_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
"layout(local_size_x=8, local_size_y=8, local_size_z=1) in;\n"
"layout(rg8ui, binding=2) uniform restrict writeonly uimage3D Seen;\n"
"layout(location=0) uniform ivec3 From;	// the first cell, and the layer\n"
"\n"
"void main()\n"
"{\n"
"	ivec3 cell = From + ivec3(gl_GlobalInvocationID.xy, 0);\n"
"	if (any(greaterThanEqual(cell, FPAGridSize.xyz)))\n"
"		return;\n"
"	// deep in the ground nothing asks; far from everything nothing stands between\n"
"	vec4 g = texelFetch(FPAGridTex, cell, 0);\n"
"	if (g.a > 0.5)\n"
"	{\n"
"		bool deep = true;\n"
"		for (int i = 0; i < 6; i++)\n"
"			deep = deep && texelFetch(FPAGridTex, clamp(cell + ivec3(i == 0, i == 1, i == 2) - ivec3(i == 3, i == 4, i == 5), ivec3(0), FPAGridSize.xyz - 1), 0).a > 0.5;\n"
"		if (deep)\n"
"		{\n"
"			imageStore(Seen, cell, uvec4(0u));\n"
"			return;\n"
"		}\n"
"	}\n"
"	bool open_ = g.a == 0. && g.r * 255. > 5.5;\n"
"	// from its middle, or the open unit nearest that\n"
"	vec3 lo = FPAGrid.xyz + vec3(cell) * FPAGrid.w, from = lo + 4.5;\n"
"	if (FPA_InWall(cell, from))\n"
"	{\n"
"		float best = 1e9;\n"
"		uint at = FPA_Word(uint(cell.x + FPAGridSize.x * (cell.y + FPAGridSize.y * cell.z))), bits = 0u;\n"
"		for (int i = 0; i < 512; i++)\n"
"		{\n"
"			if ((i & 31) == 0)\n"
"				bits = FPA_Word(at + uint(i >> 5));\n"
"			vec3 p = lo + vec3(i & 7, i >> 3 & 7, i >> 6) + 0.5, d = p - lo - 4.;\n"
"			if ((bits >> uint(i & 31) & 1u) == 0u && dot(d, d) < best)\n"
"			{\n"
"				best = dot(d, d);\n"
"				from = p;\n"
"			}\n"
"		}\n"
"	}\n"
"	ivec3 b = ivec3(floor((lo + 4. - FPAProbe.xyz) / FPAProbe.w));\n"
"	uint seen = 0u;\n"
"	for (int i = 0; i < 8; i++)\n"
"	{\n"
"		ivec3 q = b + ivec3(i & 1, i >> 1 & 1, i >> 2);\n"
"		if (open_ || !FPA_Blocked(from, FPAProbe.xyz + vec3(q) * FPAProbe.w))\n"
"			seen |= 1u << uint(i);\n"
"	}\n"
"	// under a plant's lowest leaves every one above can be hidden: those seen from over the leaves then, not black\n"
"	bool leaves = false;\n"
"	for (int i = 0; i < 36 && !leaves && (seen & 240u) == 0u; i++)	// (FPA_LEAF_ALPHA)\n"
"		leaves = abs(texelFetch(FPAGridTex, clamp(cell + ivec3(i % 3 - 1, i / 3 % 3 - 1, i / 9), ivec3(0), FPAGridSize.xyz - 1), 0).a * 255. - 110.) < 0.5;\n"
"	// (each of its rays waits for the last, and the picture for them all: few of them, for the four probes above)\n"
"	for (int up = 2; up < 12 && leaves && (seen & 240u) == 0u; up += 2)\n"
"	{\n"
"		vec3 p = lo + vec3(4.5, 4.5, 4.5 + 4. * float(up));\n"
"		ivec3 c = min(ivec3(floor((p - FPAGrid.xyz) / FPAGrid.w)), FPAGridSize.xyz - 1);\n"
"		if (c.z > cell.z && texelFetch(FPAGridTex, c, 0).a > 0.5)\n"
"			break;\n"
"		for (int i = 4; i < 8 && !FPA_InWall(c, p); i++)\n"
"			if (!FPA_Blocked(p, FPAProbe.xyz + vec3(b + ivec3(i & 1, i >> 1 & 1, i >> 2)) * FPAProbe.w))\n"
"				seen |= 1u << uint(i);\n"
"	}\n"
"	// and how still its air is, 0-255: under a roof, and with little of the sky open around\n"
"	// it. Dust and smoke hang in a room and at the back of a shed, not under the eaves\n"
"	uint still = 0u;\n"
"	FPA_Leaf = 1.;	// (a tree is no roof: asked under every one of them, this was four fifths of the whole)\n"
"	bool roof = !FPA_SkyVisible(from, normalize(vec3(0.02, 0.03, 1.)));\n"
"	FPA_Leaf = -1.;\n"
"	if (roof)\n"
"	{\n"
"		float open = 0.;\n"
"		for (int k = 0; k < 48 && open < 0.2; k++)	// evenly over the half of the directions that point up; under an eave enough of them are soon found open\n"
"		{\n"
"			int i = k * 29 % 48;\n"
"			float z = (float(i) + 0.5) / 48., a = float(i) * 2.3999632;\n"
"			if (FPA_SkyVisible(from, vec3(sqrt(1. - z * z) * vec2(cos(a), sin(a)), z)))\n"
"				open += 1. / 48.;\n"
"		}\n"
"		still = uint(255. * (1. - smoothstep(0.06, 0.2, open)) + 0.5);\n"
"	}\n"
"	imageStore(Seen, cell, uvec4(seen, still, 0u, 0u));\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: the light in still air, kept for the haze (gl_rlight.c FPA_KeepAir)
//
////////////////////////////////////////////////////////////////

static const char fpa_air_compute_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
"layout(local_size_x=64) in;\n"
"layout(rgba8, binding=2) uniform restrict writeonly image3D Air;\n"
"layout(binding=15) uniform usampler3D FPASeenTex;\n"
"layout(location=0) uniform int First;\n"
"layout(location=3) uniform ivec3 Lo;		// the part of the map done now: its first cell, its size\n"
"layout(location=4) uniform ivec3 Size;\n"
"layout(location=1) uniform vec4 Fixed[2];	// where, and its reach\n"
"// a lane a ray's start, four cells a group: walked one after another, a cell's rays held\n"
"// up the whole picture (a millisecond)\n"
"shared vec4 Got[64];\n"
"shared bool Open[64];\n"
"\n"
"void main()\n"
"{\n"
"	int lane = int(gl_LocalInvocationID.x), k = lane & 15;\n"
"	// every so many cells, not a slab of the map at once: each frame's share holds as much of the house\n"
"	uint all_4 = uint(Size.x * Size.y * Size.z + 3) / 4u, leap = all_4 > 4000000u ? 257u : 1009u;\n"
"	leap += all_4 % leap == 0u ? 4u : 0u;		// (261 and 1013 then)\n"
"	int i = int((uint(First) / 4u + gl_WorkGroupID.x) % all_4 * leap % all_4) * 4 + (lane >> 4);\n"
"	ivec3 cell = Lo + ivec3(i % Size.x, i / Size.x % Size.y, i / (Size.x * Size.y));\n"
"	bool still = cell.z < FPAGridSize.z && texelFetch(FPASeenTex, cell, 0).g != 0u;\n"
"	// from 16 places spread through it, so a beam narrower than a cell still tells\n"
"	vec3 p = FPAGrid.xyz + (vec3(cell) + fract((float(k) + 0.5) * vec3(0.8191725, 0.6710436, 0.5497005))) * FPAGrid.w;\n"
"	bool open = still && !FPA_InWall(cell, p);\n"
"	vec4 sum = vec4(0.);\n"
"	if (open)\n"
"	{\n"
"		if (max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(p))\n"
"			sum[any(lessThan(FPA_Tint, vec3(1.))) ? 1 : 0] = max(FPA_Tint.r, max(FPA_Tint.g, FPA_Tint.b));	// (through glass)\n"
"		for (int j = 0; j < 2; j++)\n"
"			if (distance(Fixed[j].xyz, p) < Fixed[j].w * 0.8 && !FPA_Blocked(Fixed[j].xyz, p))\n"
"				sum[j + 2] = FPA_Tint.g;\n"
"	}\n"
"	Got[lane] = sum;\n"
"	Open[lane] = open;\n"
"	barrier();\n"
"	if (k != 0 || cell.z >= FPAGridSize.z)\n"
"		return;\n"
"	float all_ = 0.;\n"
"	sum = vec4(0.);\n"
"	for (int j = 0; j < 16; j++)\n"
"		if (Open[lane + j])\n"
"		{\n"
"			sum += Got[lane + j];\n"
"			all_ += 1.;\n"
"		}\n"
"	sum /= max(all_, 1.);\n"
"	imageStore(Air, cell, sum);\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: haze in the light, and bright openings glowing (gl_rlight.c FPA_DrawHaze)
//
////////////////////////////////////////////////////////////////

static const char fpa_haze_compute_shader[] =
FRAMEDATA_BUFFER
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
"layout(local_size_x=8, local_size_y=8) in;\n"
"layout(rgba16f, binding=4) uniform restrict writeonly image2D OutA;\n"
"layout(rgba16f, binding=5) uniform restrict writeonly image2D OutB;\n"
"layout(location=0) uniform vec4 Size;	// the small picture's size; the view's corner\n"
"\n"
"layout(location=1) uniform vec4 Eye[3];	// forward (w: the projection's), right, up, to the picture's edge\n"
"layout(location=4) uniform vec4 How;	// the projection's other number, 1 if depth runs 0-1, haze, glow\n"
"layout(binding=0) uniform sampler2D Depth;\n"
"layout(binding=1) uniform sampler2D Scene;\n"
"layout(binding=2) uniform sampler3D Air;	// what of the sun and the first fixed lights each cell gets (fpa_air_compute_shader)\n"
"layout(location=5) uniform int Kept;		// 0: traced here instead\n"
"\n"
"// how still the air is there, 0-1 (fpa_seen_compute_shader)\n"
"float Still(vec3 p)\n"
"{\n"
"	ivec3 c = ivec3(floor((p - FPAGrid.xyz) / FPAGrid.w));\n"
"	return all(greaterThanEqual(c, ivec3(0))) && all(lessThan(c, FPAGridSize.xyz)) ? float(texelFetch(FPASeenTex, c, 0).g) / 255. : 0.;\n"
"}\n"
"\n"
"// what of the lights is scattered toward the eye by a point of dusty air\n"
"vec3 Lit(vec3 p, vec3 dir)\n"
"{\n"
"	vec3 sum = vec3(0.);\n"
"	vec4 air = Kept != 0 ? textureLod(Air, (p - FPAGrid.xyz) / (FPAGrid.w * vec3(FPAGridSize.xyz)), 0.) : vec4(0.);\n"
"	bool sun = FPASun.w != 0. && max(FPASunColor.r, FPASunColor.g) > 0.002;\n"
"	if (Kept != 0)\n"
"		FPA_Tint = air.x + (air.y > 0. ? air.y * FPA_GlassHue(p) : vec3(0.));\n"
"	else if (sun)\n"
"		sun = FPA_SunVisible(p);\n"
"	if (sun)\n"
"	{\n"
"		float c = dot(dir, FPASun.xyz);		// brighter looking toward it\n"
"		sum += FPASunColor.rgb * FPA_Tint * (0.55 + 0.9 * c * c + 0.9 * pow(max(c, 0.), 6.));\n"
"	}\n"
"	for (uint i = 0u; i < min(NumLights, 4u); i++)\n"
"	{\n"
"		Light l = Lights[i];\n"
"		float len = distance(l.origin, p);\n"
"		if (len >= l.radius * 0.8)\n"
"			continue;\n"
"		// fixed lights are numbered from 0.001 on (R_PushDlights)\n"
"		int number = Kept != 0 && l.minlight > 0. && l.minlight < 0.0025 ? int(l.minlight * 1000. + 0.5) - 1 : -1;\n"
"		if (number >= 0)\n"
"			FPA_Tint = vec3(air[number + 2]);\n"
"		else if (FPA_Blocked(l.origin, p))\n"
"			continue;\n"
"		sum += l.color * FPA_Tint * (l.radius * 0.8 - len) / 256. * 0.16;\n"
"	}\n"
"	return sum;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	ivec2 px = ivec2(gl_GlobalInvocationID.xy);\n"
"	if (any(greaterThanEqual(px, ivec2(Size.xy))))\n"
"		return;\n"
"	ivec2 full = ivec2(Size.zw) + px * 8 + 4;\n"
"	float z = texelFetch(Depth, full, 0).r;\n"
"	z = (How.y != 0. ? z : z * 2. - 1.) - Eye[0].w;\n"
"	float far = How.x / (abs(z) > 1e-7 ? z : 1e-7);\n"
"	if (far <= 0. || far > 8000.)\n"
"		far = 8000.;\n"
"	vec2 s = (vec2(px) + 0.5) / Size.xy * 2. - 1.;\n"
"	vec3 ray = Eye[0].xyz + s.x * Eye[1].xyz + s.y * Eye[2].xyz;\n"
"	float len = length(ray);\n"
"	vec3 dir = ray / len;\n"
"	float most = min(far * len, 420.);\n"
"\n"
"	// the air's dust and smoke is where it is still; out of doors it is clear. Eight steps, each\n"
"	// pixel's a little off its neighbors', smoothed after\n"
"	vec3 haze = vec3(0.);\n"
"	float jitter = float((px.x & 3) * 4 + (px.y & 3) ^ (px.x & 1) * 5) / 16. + 1. / 32.;\n"
"	const int STEPS = 8;\n"
"	for (int i = 0; i < STEPS && How.z > 0.; i++)\n"
"	{\n"
"		float t = (float(i) + fract(jitter)) / float(STEPS) * most;\n"
"		vec3 p = EyePos + dir * t;\n"
"		float still = Still(p);\n"
"		if (still > 0.)\n"
"			haze += Lit(p, dir) * still;\n"
"	}\n"
"	haze *= How.z * most / float(STEPS);\n"
"	imageStore(OutA, px, vec4(haze, far));\n"
"\n"
"	// glow: the day seen from under a roof, the fire seen from the night\n"
"	vec3 glow = vec3(0.);\n"
"	if (How.w > 0.)\n"
"	{\n"
"		bool in_ = Still(EyePos) > 0.5, there = far < 2000. && Still(EyePos + ray * max(far - 3., 0.)) > 0.5;\n"
"		if (in_ != there)\n"
"		{\n"
"			for (int i = 0; i < 4; i++)\n"
"				glow += texelFetch(Scene, full + ivec2(i & 1, i >> 1) * 4 - 2, 0).rgb * 0.25;\n"
"			if (!in_)\n"
"				glow *= 1.6 * (1. - smoothstep(-0.1, 0.1, FPASun.z));\n"
"		}\n"
"	}\n"
"	imageStore(OutB, px, vec4(glow * How.w, 1.));\n"
"}\n";

// smooths the haze over the 4 by 4 pixels its steps differ in, not across an edge, and
// spreads the glow: PASS 0 along x, 1 along y
static const char fpa_hazeblur_compute_shader[] =
"layout(local_size_x=8, local_size_y=8) in;\n"
"layout(rgba16f, binding=4) uniform restrict writeonly image2D OutA;\n"
"layout(rgba16f, binding=5) uniform restrict writeonly image2D OutB;\n"
"layout(location=0) uniform vec4 Size;	// the small picture's size; the view's corner\n"
"\n"
"layout(binding=0) uniform sampler2D InA;\n"
"layout(binding=1) uniform sampler2D InB;\n"
"\n"
"void main()\n"
"{\n"
"	ivec2 px = ivec2(gl_GlobalInvocationID.xy), top = ivec2(Size.xy) - 1;\n"
"	if (any(greaterThan(px, top)))\n"
"		return;\n"
"	ivec2 along = PASS == 0 ? ivec2(1, 0) : ivec2(0, 1);\n"
"	vec4 here = texelFetch(InA, px, 0);\n"
"	vec4 sum = vec4(0.);\n"
"	for (int i = -2; i <= 2; i++)\n"
"	{\n"
"		vec4 v = texelFetch(InA, clamp(px + along * i, ivec2(0), top), 0);\n"
"		float w = (abs(i) == 2 ? 0.5 : 1.) * exp(-abs(v.w - here.w) / (here.w * 0.05 + 2.));\n"
"		sum += vec4(v.rgb, 1.) * w;\n"
"	}\n"
"	imageStore(OutA, px, vec4(sum.rgb / sum.w, here.w));\n"
"	// a sharp heart and a wide faint skirt\n"
"	vec3 glow = vec3(0.);\n"
"	float all_ = 0.;\n"
"	for (int i = -12; i <= 12; i++)\n"
"	{\n"
"		float w = exp(-float(i * i) / 4.5) + 0.25 * exp(-float(i * i) / 50.);\n"
"		ivec2 q = px + along * i;\n"
"		if (all(greaterThanEqual(q, ivec2(0))) && all(lessThanEqual(q, top)))\n"
"			glow += texelFetch(InB, q, 0).rgb * w;\n"
"		all_ += w;\n"
"	}\n"
"	imageStore(OutB, px, vec4(glow / all_, 1.));\n"
"}\n";

static const char fpa_hazedraw_fragment_shader[] =
"layout(binding=0) uniform sampler2D InA;\n"
"layout(binding=1) uniform sampler2D InB;\n"
"layout(binding=2) uniform sampler2D Depth;\n"
"layout(location=0) uniform vec4 Size;\n"
"layout(location=1) uniform vec4 How;	// the projection's two numbers, 1 if depth runs 0-1\n"
"layout(location=0) out vec4 out_color;\n"
"\n"
"void main()\n"
"{\n"
"	vec2 at = gl_FragCoord.xy - Size.zw;\n"
"	float z = texelFetch(Depth, ivec2(gl_FragCoord.xy), 0).r;\n"
"	z = (How.z != 0. ? z : z * 2. - 1.) - How.x;\n"
"	float far = How.y / (abs(z) > 1e-7 ? z : 1e-7);\n"
"	if (far <= 0. || far > 8000.)\n"
"		far = 8000.;\n"
"	vec2 g = (at - 4.) / 8.;\n"
"	ivec2 b = ivec2(floor(g));\n"
"	vec2 r = g - vec2(b);\n"
"	vec3 sum = vec3(0.);\n"
"	float all_ = 0.;\n"
"	for (int i = 0; i < 4; i++)\n"
"	{\n"
"		ivec2 c = ivec2(i & 1, i >> 1);\n"
"		vec4 v = texelFetch(InA, clamp(b + c, ivec2(0), ivec2(Size.xy) - 1), 0);\n"
"		vec2 w2 = mix(1. - r, r, vec2(c));\n"
"		float w = (w2.x * w2.y + 0.01) * exp(-abs(v.w - far) / (far * 0.05 + 2.)) + 1e-5;\n"
"		sum += v.rgb * w;\n"
"		all_ += w;\n"
"	}\n"
"	sum = sum / all_ + texture(InB, at / 8. / vec2(textureSize(InB, 0))).rgb;\n"
"	// laid over the picture, never past white\n"
"	float a = min(max(sum.r, max(sum.g, sum.b)), 1.);\n"
"	if (a < 0.002)\n"
"		discard;\n"
"	out_color = vec4(sum / max(max(sum.r, max(sum.g, sum.b)), 1e-4), a);\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: kept light (gl_rlight.c FPA_KeepFrame)
//
////////////////////////////////////////////////////////////////

#define FPA_KEEP_FACES \
"layout(local_size_x=64) in;\n"\
"\n"\
"// a face of a square (0 +x, 1 -x, 2 +y, 3 -y, 4 +z, 5 -z: the way it faces)\n"\
"struct Face\n"\
"{\n"\
"	uint	tile;		// its place in the atlas\n"\
"	uint	square;		// x | y << 16\n"\
"	uint	face;		// | how many lights << 8\n"\
"	uint	lights;		// their numbers, 8 bits each\n"\
"};\n"\
"layout(std430, binding=4) restrict readonly buffer FaceBuffer\n"\
"{\n"\
"	Face Faces[];\n"\
"};\n"\
"\n"\
"// the point (u, v), in units, of a face\n"\
"vec3 FPA_FacePoint(Face f, vec2 uv, out vec3 n)\n"\
"{\n"\
"	int face = int(f.face & 255u), ax = face >> 1;\n"\
"	vec3 sq = vec3(float(f.square & 65535u), float(f.square >> 16), 0.) * 128.;\n"\
"	bool pos = (face & 1) == 0;\n"\
"	n = vec3(0.);\n"\
"	n[ax] = pos ? 1. : -1.;\n"\
"	vec3 p = ax == 0 ? vec3(0., uv) : ax == 1 ? vec3(uv.x, 0., uv.y) : vec3(uv, 0.);\n"\
"	p[ax] = pos ? 0. : 128.;\n"\
"	return sq + p;\n"\
"}\n"\

static const char fpa_keep_compute_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
FPA_KEEP_FACES
"layout(std140, binding=1) uniform KeepUBO\n"
"{\n"
"	ivec4	Job;			// how many faces, a chunk's texels a side, tiles across the atlas, 1 for the carried light, 2 for the small moving ones\n"
"	vec4	Torch[261];		// place, reach (negative for a lantern's falloff); after the torches the carried light and the small moving ones\n"
"};\n"
"layout(rgba8, binding=2) uniform restrict writeonly image2D KeepAtlas;\n"
"\n"
"void main()\n"
"{\n"
"	int T = 128 / Job.y, id = int(gl_GlobalInvocationID.x) + int(gl_GlobalInvocationID.y) * 4096;\n"
"	int k = id / (T * T), t = id % (T * T);\n"
"	if (k >= Job.x)\n"
"		return;\n"
"	Face f = Faces[k];\n"
"	ivec2 c = ivec2(t % T, t / T);\n"
"	vec3 n, p = FPA_FacePoint(f, (vec2(c) + 0.5) * float(Job.y), n);\n"
"	vec4 v = vec4(0.);\n"
"	int count = int(f.face >> 8);\n"
"	for (int i = 0; i < count; i++)\n"
"	{\n"
"		vec4 l = Torch[(Job.w != 0 ? 255 + Job.w : 0) + int((f.lights >> (i * 8)) & 255u)];\n"
"		float reach = abs(l.w);\n"
"		if (dot(l.xyz - p, n) <= 0.)\n"
"			continue;\n"
"		float s = FPA_FlameFall(p - l.xyz, p, reach, l.w > 0. ? 1. : 0.) * 256. / reach;\n"
"		if (s > 0.002 && !FPA_Blocked(l.xyz, p + n))\n"
"			v[i] = Job.w == 0 ? s * FPA_Facing(dot(l.xyz - p, n) / length(l.xyz - p)) : s;\n"
"	}\n"
"	imageStore(KeepAtlas, ivec2(int(f.tile) % Job.z, int(f.tile) / Job.z) * T + c, v);\n"
"}\n";

static const char fpa_keepbounce_compute_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
FPA_KEEP_FACES
"layout(std140, binding=1) uniform KeepUBO\n"
"{\n"
"	ivec4	Job;			// how many faces\n"
"};\n"
"layout(rgba16f, binding=2) uniform restrict writeonly image2D KeepBounce;\n"
"\n"
"// 9 points a side, edge to edge, so neighbors meet\n"
"void main()\n"
"{\n"
"	int id = int(gl_GlobalInvocationID.x) + int(gl_GlobalInvocationID.y) * 4096;\n"
"	int k = id / 81, t = id % 81;\n"
"	if (k >= Job.x)\n"
"		return;\n"
"	Face f = Faces[k];\n"
"	ivec2 c = ivec2(t % 9, t / 9);\n"
"	vec3 n, p = FPA_FacePoint(f, clamp(vec2(c) * 16., vec2(0.5), vec2(127.5)), n);\n"
"	vec3 b = FPA_Bounce(p, n);\n"
"	if (FPABounce.y > 0.)\n"
"		b *= mix(1., FPA_Openness(p, n), FPABounce.y);\n"
"	ivec2 at = ivec2(int(f.square & 65535u), int(f.square >> 16) * 6 + int(f.face & 255u)) * 9 + c;\n"
"	imageStore(KeepBounce, at, vec4(b, 1.));\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: falling rain and snow (gl_rlight.c FPA_DrawWeather)
//
////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////
//
// fpa: lying snow raised in drifts and banks (gl_rlight.c FPA_DrawSnow)
//
////////////////////////////////////////////////////////////////

static const char fpa_snowshape_compute_shader[] =
"layout(binding=31) uniform sampler2D FPAWaterTex;	// its calm surface and depth, the snow heaped up there (fpa_water.c FPA_WaterCalm)\n"
FRAMEDATA_BUFFER
FPA_LAND_READ
"layout(local_size_x=8, local_size_y=8) in;\n"
"layout(location=0) uniform vec4 Params;		// toward where the drifting wind came from (xy), its strength 0-1, the snow's depth (cm)\n"
"layout(location=1) uniform vec4 Params2;	// quads a side of each ring, which ring, posts, rings\n"
"layout(location=2) uniform vec4 Posts[64];	// fpa: props' posts standing in the snow near the eye: x, y, radius, height (fpa_link.c FPA_SnowPosts)\n"
"layout(location=66) uniform vec4 Ring;		// its corner (xy), units a quad\n"
"layout(binding=8) uniform sampler2D FPASnowTex;	// a column of the grid each (gl_rlight.c FPA_BuildSnowField): how far to what stands in the snow, how far to open sky, the ground's height, its kind\n"
"layout(std430, binding=3) restrict writeonly buffer FPASnowShapeBuffer { vec4 Shape[]; };	// each ring's points: the ground, how high the snow stands on it untrodden, its slope (the normal's xy)\n"
"\n"
"// a point of the ground, and smooth noise from it\n"
"float FPA_SnowHash(vec2 p)\n"
"{\n"
"	vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));\n"
"	q += dot(q, q.yzx + 33.33);\n"
"	return fract((q.x + q.y) * q.z);\n"
"}\n"
"\n"
"float FPA_SnowNoise(vec2 x)\n"
"{\n"
"	vec2 i = floor(x), f = fract(x);\n"
"	f = f * f * (3. - 2. * f);\n"
"	return mix(mix(FPA_SnowHash(i), FPA_SnowHash(i + vec2(1., 0.)), f.x),\n"
"		mix(FPA_SnowHash(i + vec2(0., 1.)), FPA_SnowHash(i + vec2(1., 1.)), f.x), f.y);\n"
"}\n"
"\n"
"float FPA_Shape(float f)\n"
"{\n"
"	f = clamp(f, 0., 1.);\n"
"	return f * f * (3. - 2. * f);\n"
"}\n"
"\n"
"// the field at a point, smoothly read\n"
"vec4 FPA_Field(vec2 xy)\n"
"{\n"
"	return texture(FPASnowTex, (xy - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy)));\n"
"}\n"
"\n"
"// the snow's height over the ground at a point: the even cover with its\n"
"// hummocks; one rounded mound round whatever stands in the snow, out to about\n"
"// 1.4 m; the drift in its lee, as wide as it close behind and narrowing as it\n"
"// tails off downwind; ripples across the wind\n"
"float FPA_SnowHeight(vec2 xy, float base, float depth, float hmax, float hbank, float s)\n"
"{\n"
"	vec2 u = Params.xy;\n"
"	float h = max(hbank, hmax * 0.5) * FPA_Shape(1. - FPA_Field(xy).r / 48.);\n"
"	if (hmax > 0.5 && s < 40.)\n"
"	{\n"
"		float L = clamp(hmax * 5., 32., 128.);\n"
"		for (int k = 1; k <= 17; k++)\n"
"		{\n"
"			float d = float(k) * 8.;\n"
"			if (d > L + 8.)\n"
"				break;\n"
"			float t = (d - 8.) / L;\n"
"			float side = FPA_Shape(1. - FPA_Field(xy + u * d).r / (20. + 28. * (1. - t)));\n"
"			h = max(h, hmax * 0.8 * side * FPA_Shape(1. - t));\n"
"		}\n"
"	}\n"
"	// round each post: a low mound, a short drift tailing off downwind and a\n"
"	// scoop on its windward side, at the post's own size\n"
"	vec2 side = vec2(-u.y, u.x);\n"
"	float mh = min(depth, 20.) * 0.35 * (0.4 + 0.6 * Params.z);\n"
"	for (int i = 0; i < int(Params2.z) && s < 12.; i++)\n"
"	{\n"
"		vec2 d = xy - Posts[i].xy;\n"
"		float r = Posts[i].z, len = length(d);\n"
"		if (len > r * 24.)\n"
"			continue;\n"
"		// each post its own: the drift's size, length and a turn of the eddy\n"
"		// behind it, from where it stands; ragged edges from the ground's noise\n"
"		float k1 = FPA_SnowHash(Posts[i].xy), k2 = FPA_SnowHash(Posts[i].xy + 7.3), k3 = FPA_SnowHash(Posts[i].xy + 19.1);\n"
"		float turn = (k3 - 0.5) * 0.6;\n"
"		vec2 uu = vec2(u.x * cos(turn) - u.y * sin(turn), u.x * sin(turn) + u.y * cos(turn));\n"
"		float along = -dot(d, uu), across = abs(dot(d, vec2(-uu.y, uu.x)));\n"
"		float ph = mh * (0.5 + 0.9 * k1);\n"
"		float rag = 0.65 + 0.7 * FPA_SnowNoise(xy / 7. + k2 * 40.);\n"
"		float L = r * (6. + 16. * Params.z) * (0.5 + 0.9 * k2) * (0.8 + 0.4 * rag);\n"
"		h += ph * FPA_Shape(1. - (len - r) / (r * (4. + 3. * k3) * rag));\n"
"		if (along > 0.)\n"
"			h += ph * 1.2 * FPA_Shape(1. - along / L) * FPA_Shape(1. - across / (r * rag * (1.2 + 3.5 * k1 * (1. - along / L))));\n"
"		else\n"
"			h -= ph * 0.6 * Params.z * FPA_Shape(-along / max(len, 1e-3)) * FPA_Shape(1. - (len - r) / (r * 3.));\n"
"	}\n"
"	float hum = base > 0. ? depth * 0.3 * (FPA_SnowNoise(xy / 70.) - 0.5) : 0.;\n"
"	float rip = Params.z * smoothstep(10., 30., Params.w) * 0.9 * sin(dot(xy, u) / 10. + FPA_SnowNoise(xy / 40.) * 6.) * FPA_SnowNoise(xy / 90. + 3.);\n"
"	return base + hum + h + rip;\n"
"}\n"
"\n"
FPA_SNOW_SHARE
"// A ring's points, kept till the eye has moved it on or its turn comes round (gl_rlight.c FPA_ShapeSnow):\n"
"// each stands at the snow's height over the ground under it, fading in under a roof from the nearest\n"
"// open sky (about 2 m), hidden where there is no ground\n"
"void main()\n"
"{\n"
"	int n = int(Params2.x), ring = int(Params2.y);\n"
"	ivec2 at = ivec2(gl_GlobalInvocationID.xy);\n"
"	if (max(at.x, at.y) > n)\n"
"		return;\n"
"	float s = Ring.z, half_ = float(n / 2) * s;\n"
"	vec2 xy = Ring.xy + vec2(at) * s;\n"
"	float depth = Params.w * 0.28;	// 28 units a metre\n"
"	float base = depth * smoothstep(8., 15., Params.w);\n"
"	float hmax = min(depth * 3.5, 48.) * (0.25 + 0.75 * Params.z);	// to about 1.7 m behind a wall\n"
"	float hbank = min(depth * 0.8, 14.);\n"
"	float fade = ring + 1 < int(Params2.w) ? 1. : 1. - smoothstep(0.75, 1., length(xy - EyePos.xy) / half_);\n"
"\n"
"	ivec2 c = ivec2(floor((xy - FPAGrid.xy) / FPAGrid.w));\n"
"	vec4 col = vec4(0.);\n"
"	bool in_grid = all(greaterThanEqual(c, ivec2(0))) && all(lessThan(c, FPAGridSize.xy));\n"
"	if (in_grid)\n"
"		col = texelFetch(FPASnowTex, c, 0);\n"
"	float h = in_grid ? -4. : -1e4, gz = col.a > 0.5 ? FPA_GroundHigh(xy, col.b) : EyePos.z - 46.;\n"
"	vec3 nrm = vec3(0., 0., 1.);\n"
"	if (col.a > 0.5)\n"
"	{\n"
"		// open ground 1, under a roof 2, in what stands in the snow 3 (hidden by it), 4 with shelter behind\n"
"		float e = col.a > 1.5 && col.a < 2.5 ? 0.8 * FPA_Shape(1. - FPA_Field(xy).g / 56.) : 1.;\n"
"		e *= fade;\n"
"		h = FPA_SnowHeight(xy, base, depth, hmax, hbank, s) * e;\n"
"		float hx = FPA_SnowHeight(xy + vec2(3., 0.), base, depth, hmax, hbank, s) * e;\n"
"		float hy = FPA_SnowHeight(xy + vec2(0., 3.), base, depth, hmax, hbank, s) * e;\n"
"		nrm = normalize(vec3(-(hx - h) / 3., -(hy - h) / 3., 1.));\n"
"		if (FPALand.z != 0.)\n"
"		{\n"
"			vec4 fine = vec4(FPALand.xy, FPALand.xy + vec2(textureSize(FPAWaterTex, 0) - 1) * FPALand.z);\n"
"			if (FPAGridSize.w == 3)\n"
"				h *= FPA_SnowShare(xy, fine);\n"
"			if (all(greaterThanEqual(xy, fine.xy)) && all(lessThanEqual(xy, fine.zw)))\n"
"			{	// none on a stream, and it slopes down to its edge\n"
"				vec2 size = vec2(textureSize(FPAWaterTex, 0)), at_ = ((xy - FPALand.xy) / FPALand.z + 0.5) / size;\n"
"				float laid = textureLod(FPAWaterTex, at_, 0.).z;	// heaped up there\n"
"				if (laid > 0.02)\n"
"				{\n"
"					vec2 one = 1. / size;\n"
"					vec2 up_ = vec2(textureLod(FPAWaterTex, at_ + vec2(one.x, 0.), 0.).z - textureLod(FPAWaterTex, at_ - vec2(one.x, 0.), 0.).z,\n"
"						textureLod(FPAWaterTex, at_ + vec2(0., one.y), 0.).z - textureLod(FPAWaterTex, at_ - vec2(0., one.y), 0.).z) / (2. * FPALand.z);\n"
"					h = max(h, 0.) + laid;\n"
"					nrm = normalize(vec3(nrm.xy / nrm.z - up_, 1.));\n"
"				}\n"
"				float w = textureLod(FPAWaterTex, at_, 0.).x, near_ = 0.;	// (on dry ground w is a little under it)\n"
"				for (int i = 0; i < 9; i++)\n"
"				{\n"
"					float r = i == 0 ? 0. : i < 5 ? 8. : 20.;\n"
"					vec2 o = i % 4 == 0 ? vec2(r, 0.) : i % 4 == 1 ? vec2(-r, 0.) : i % 4 == 2 ? vec2(0., r) : vec2(0., -r);\n"
"					if (textureLod(FPAWaterTex, at_ + o / FPALand.z / size, 0.).y > 0.01)\n"
"						near_ = max(near_, i < 5 ? 1. : 0.5);\n"
"				}\n"
"				h = near_ > 0. ? w > gz - 0.3 ? -4. : h * mix(1., smoothstep(0., 7., gz - w), near_) : h;\n"
"			}\n"
"		}\n"
"		if (FPAGridSize.w == 3 && h > 0.)\n"
"		{	// where the light's grid ends it is as even as the wide land's\n"
"			vec2 a = min(xy - FPAGrid.xy, FPAGrid.xy + FPAGrid.w * vec2(FPAGridSize.xy) - xy);\n"
"			float even = 1. - smoothstep(48., 240., min(a.x, a.y));\n"
"			h = mix(h, min(h, base), even);\n"
"			nrm = normalize(mix(nrm, vec3(0., 0., 1.), even));\n"
"		}\n"
"	}\n"
"	Shape[(ring * (n + 1) + at.y) * (n + 1) + at.x] = vec4(gz, h, nrm.xy);\n"
"}\n";

static const char fpa_snow_vertex_shader[] =
FRAMEDATA_BUFFER
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
"\n"
"layout(location=0) uniform vec4 Params;		// quads a side of each ring, which ring\n"
"layout(location=1) uniform vec4 Rings[8];	// each one's corner (xy), units a quad\n"
"layout(std430, binding=3) restrict readonly buffer FPASnowShapeBuffer { vec4 Shape[]; };	// fpa_snowshape_compute_shader\n"
"layout(binding=8) uniform sampler2D FPASnowTex;	// a column of the grid each (gl_rlight.c FPA_BuildSnowField)\n"
"\n"
"layout(location=0) out vec3 out_pos;\n"
"layout(location=1) out vec3 out_nrm;\n"
"layout(location=2) out float out_h;\n"
"layout(location=3) out vec2 out_tread;	// how high it would stand untrodden; how trodden it is round here\n"
"layout(location=4) flat out vec4 out_hole;	// what the next finer ring covers\n"
"layout(location=5) out vec3 out_dyn;	// the torches' and lanterns' light here (a shadow test each: too dear by the pixel)\n"
"layout(location=6) out vec3 out_from;	// and where most of it comes from\n"
FPA_OFF_WALL
"layout(binding=6) uniform sampler2D FPATreadTex;	// how trodden, 0-1 (gl_rlight.c FPA_Tread)\n"
"\n"
"invariant gl_Position;	// its depth is drawn first\n"
"// Rings of quads round the eye, fixed to the world, each twice as coarse and as wide as the\n"
"// one inside it, which it leaves out. Its shape is kept; the footprints and the lamps are looked up here\n"
"void main()\n"
"{\n"
"	int n = int(Params.x), ring = int(Params.y);\n"
"	float s = Rings[ring].z;\n"
"	ivec2 at = ivec2(gl_VertexID % (n + 1), gl_VertexID / (n + 1));\n"
"	// along its rim only the points the coarser ring has too, so no crack opens\n"
"	if (at.x == 0 || at.x == n)\n"
"		at.y &= ~1;\n"
"	if (at.y == 0 || at.y == n)\n"
"		at.x &= ~1;\n"
"	vec2 xy = Rings[ring].xy + vec2(at) * s;\n"
"	out_hole = ring > 0 ? vec4(Rings[ring - 1].xy, Rings[ring - 1].xy + float(n / 2) * s) : vec4(1., 1., 0., 0.);\n"
"	vec4 kept = Shape[(ring * (n + 1) + at.y) * (n + 1) + at.x];\n"
"	float gz = kept.x, h = kept.y;\n"
"	out_nrm = vec3(kept.zw, sqrt(max(1. - dot(kept.zw, kept.zw), 0.)));\n"
"	out_tread = vec2(0.);\n"
"	out_dyn = out_from = vec3(0.);\n"
"	if (h > -3.9)\n"
"	{\n"
"		vec2 one = 1. / (FPAGrid.w * vec2(FPAGridSize.xy)), uv = (xy - FPAGrid.xy) * one;\n"
"		float t = 0.;\n"
"		for (int i = 0; i < 4; i++)\n"
"			t += 0.25 * textureLod(FPATreadTex, uv + (vec2(i & 1, i >> 1) * 6. - 3.) * one, 0.).r;\n"
"		out_tread = vec2(h, t);\n"
"		h = h < 0.8 ? h : max(h * (1. - t), 0.6);	// (which of it is bare the fragments say, by the unit)\n"
"#if FPA_SPOTS < 2\n"
"		vec4 see = ViewProj * vec4(xy, gz, 1.);\n"
"		if (see.w > -s * 2. - 60. && abs(see.x) < see.w * 1.1 + s * 4. + 100.)	// nothing for what is out of view\n"
"		{\n"
"			vec3 p = vec3(xy, gz + max(h, 0.) + 2.) + FPA_OffWall(xy);\n"
"			float sum = 0.;\n"
"			for (uint i = 0u; i < NumLights; i++)\n"
"			{\n"
"				Light l = Lights[i];\n"
"				vec3 d = l.origin - p;\n"
"				float len = length(d);\n"
"				if (len >= l.radius || FPA_Blocked(l.origin, p))\n"
"					continue;\n"
"				vec3 lit = (l.minlight < 0. ? FPA_FlameFall(-d, p, l.radius, 0.) : FPA_LampFall(len, l.radius)) * l.color * FPA_Tint;\n"
"				float w = lit.r + lit.g + lit.b;\n"
"				out_dyn += lit;\n"
"				out_from += d * w / max(len, 1.);\n"
"				sum += w;\n"
"			}\n"
"			out_from /= max(sum, 1e-4);\n"
"		}\n"
"#endif\n"
"	}\n"
"	out_pos = vec3(xy, gz + h);\n"
"	out_h = kept.y;\n"
"	gl_Position = ViewProj * vec4(out_pos, 1.);\n"
"}\n";

static const char fpa_snow_fragment_shader[] =
FRAMEDATA_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
"#if FPA_SPOTS == 1 || FPA_SPOTS == 2	// its light by the spot: read; found. (3 its depth alone, 0 lit by the pixel)\n"
FPA_SPOTS_BUFFER
"layout(r32ui, binding=6) uniform restrict uimage2D FPASpotPic;	// each pixel's spot, its place in the table\n"
"layout(early_fragment_tests) in;\n"
"#endif\n"
"\n"
"layout(binding=8) uniform sampler2D FPASnowTex;\n"
FPA_OFF_WALL
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) in vec3 in_nrm;\n"
"layout(location=2) in float in_h;\n"
"layout(location=3) in vec2 in_tread;\n"
"layout(location=4) flat in vec4 in_hole;\n"
"layout(location=5) in vec3 in_dyn;\n"
"layout(location=6) in vec3 in_from;\n"
"layout(binding=6) uniform sampler2D FPATreadTex;\n"
"\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"\n"
"float FPA_SnowHash(vec2 p)\n"
"{\n"
"	vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));\n"
"	q += dot(q, q.yzx + 33.33);\n"
"	return fract((q.x + q.y) * q.z);\n"
"}\n"
"\n"
"float FPA_SnowNoise(vec2 x)\n"
"{\n"
"	vec2 i = floor(x), f = fract(x);\n"
"	f = f * f * (3. - 2. * f);\n"
"	return mix(mix(FPA_SnowHash(i), FPA_SnowHash(i + vec2(1., 0.)), f.x),\n"
"		mix(FPA_SnowHash(i + vec2(0., 1.)), FPA_SnowHash(i + vec2(1., 1.)), f.x), f.y);\n"
"}\n"
"\n"
"// lit as the world is (gl_shaders.h world shader): the sun and the moon where\n"
"// the sky is open toward them, the flash, the probes' bounce; the light eased\n"
"// below white as on the flat snow\n"
"void main()\n"
"{\n"
"	float bare = textureLod(FPATreadTex, (floor(in_pos.xy) + 0.5 - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy)), 0.).r;\n"
"	if (in_h < 0.8 || in_h * (1. - bare) < 0.4 || (all(greaterThan(in_pos.xy, in_hole.xy)) && all(lessThan(in_pos.xy, in_hole.zw))))\n"
"		discard;\n"
"	// none in a sheltered column, though the quad leans in from the wall\n"
"	vec4 col = texelFetch(FPASnowTex, ivec2(floor((in_pos.xy - FPAGrid.xy) / FPAGrid.w)), 0);\n"
"	if (col.a > 3.5 || (col.a > 1.5 && col.a < 2.5 && col.g > 60.))\n"
"		discard;\n"
"#if FPA_SPOTS == 2\n"
"	#define FPA_PROP 3\n"
"	vec3 fpa_at = in_pos, fpa_pos = in_pos, fpa_front = normalize(in_nrm), fpa_flat = fpa_front;\n"
FPA_FIND_SPOT
"#else\n"
"#if FPA_SPOTS != 3\n"
"	vec3 n = normalize(in_nrm);\n"
"	vec2 g = in_pos.xy;\n"
"	// footprints, by the snow's own grain: their sides catch the light, their floors lie in shade\n"
"	float hollow = 0.;\n"
"	vec3 flat_ = n;\n"
"	{\n"
"		vec2 one = 1. / (FPAGrid.w * vec2(FPAGridSize.xy)), uv = (floor(g) + 0.5 - FPAGrid.xy) * one;\n"
"		float t = textureLod(FPATreadTex, uv, 0.).r;\n"
"		vec2 dt = vec2(textureLod(FPATreadTex, uv + vec2(one.x, 0.), 0.).r - textureLod(FPATreadTex, uv - vec2(one.x, 0.), 0.).r,\n"
"			textureLod(FPATreadTex, uv + vec2(0., one.y), 0.).r - textureLod(FPATreadTex, uv - vec2(0., one.y), 0.).r);\n"
"		flat_ = n;\n"
"		n = normalize(vec3(n.xy + dt * 0.28 * min(in_tread.x, 10.), n.z));\n"
"		// deeper than what is round it, not merely low: a trough's sides aren't in shade\n"
"		float round_ = 0.;\n"
"		for (int i = 0; i < 4 && t > 0.; i++)\n"
"			round_ += 0.25 * textureLod(FPATreadTex, uv + (vec2(i & 1, i >> 1) * 10. - 5.) * one, 0.).r;\n"
"		// its floor sees less sky, but snow lights snow: a print is never black\n"
"		hollow = min(max(t - round_, 0.) * min(in_tread.x / 6., 2.) * 0.8, 0.3) + 0.1 * t;\n"
"	}\n"
"	float drift = FPA_SnowNoise(g / 150. + 9.1) * 0.6 + FPA_SnowNoise(g / 45. + 2.7) * 0.4;\n"
"	vec3 snow = vec3(0.95, 0.96, 1.) * (0.72 + 0.28 * drift) * (0.86 + 0.14 * FPA_SnowHash(floor(g / 2.) + 17.));\n"
"\n"
"	vec3 total = vec3(0.);\n"
"#if FPA_SPOTS == 1\n"
"	uint slot = imageLoad(FPASpotPic, ivec2(gl_FragCoord.xy)).r, sky = FPASpots[slot].sunmoon, light = FPASpotLight[slot];\n"
"	uvec2 seen = uvec2(sky, sky >> 8) & 255u;	// as FPA_Unpack; 255 not known\n"
"	vec3 sun = seen.x < 128u ? vec3(float(seen.x) / 127.) : seen.x == 255u ? vec3(1.) : float(seen.x - 128u) / 126. * FPA_GlassHue(in_pos);\n"
"	vec3 moon = seen.y < 128u ? vec3(float(seen.y) / 127.) : seen.y == 255u ? vec3(1.) : float(seen.y - 128u) / 126. * FPA_GlassHue(in_pos);\n"
"	vec3 bounce = vec3(uvec3(light, light >> 10, light >> 20) & 1023u) / 1023.;\n"
"	bounce *= bounce;\n"
"	vec4 body = unpackUnorm4x8(FPASpots[slot].fixedB);	// what he leaves of it: of the sun, the moon, the lamps\n"
"	sun *= body.x;\n"
"	moon *= body.y;\n"
"#else\n"
"	vec3 p = in_pos + n * 2.;\n"
"	vec3 sun = max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_SunVisible(p) ? FPA_Tint : vec3(0.);\n"
"	vec3 moon = max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_SkyVisible(p, FPAMoon.xyz) ? FPA_Tint : vec3(0.);\n"
"	vec3 bounce = FPAProbeSize.w != 0 ? FPA_Bounce(in_pos + FPA_OffWall(in_pos.xy), normalize(n + vec3(0., 0., 1.))) * FPABounce.x : vec3(0.);\n"
"#endif\n"
"	// light comes through snow: a print's far side is never quite in shade\n"
"	float ds = mix(max(dot(FPASun.xyz, n), 0.), dot(FPASun.xyz, flat_), 0.45);\n"
"	if (ds > 0.)\n"
"		total += FPASunColor.rgb * ds * sun;\n"
"	float dm = mix(max(dot(FPAMoon.xyz, n), 0.), dot(FPAMoon.xyz, flat_), 0.45);\n"
"	if (dm > 0.)\n"
"		total += FPAMoonColor.rgb * dm * moon;\n"
"	if (FPASunColor.w > 0.)\n"
"		total += vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * max(n.z, 0.));\n"
"	total = min(total, vec3(1.));\n"
"	total += max(min(bounce, 1. - total), 0.);\n"
"	// torches and lanterns, worked out at the corners: shaped here by the snow's own slope\n"
"	if (in_dyn.r + in_dyn.g + in_dyn.b > 0.)\n"
"	{\n"
"		vec3 from = normalize(in_from + vec3(0., 0., max(1. - length(in_from), 0.) + 1e-3));\n"
"		vec2 ndl = vec2(dot(from, n), dot(from, flat_));\n"
"		vec3 dyn = in_dyn * mix(FPA_Facing(ndl.x), FPA_Facing(ndl.y), 0.45);\n"
"#if FPA_SPOTS == 1\n"
"		dyn *= body.z;\n"
"#endif\n"
"		total += max(min(dyn, 1. - total), 0.);\n"
"	}\n"
"	// the open sky lights what faces up best, so drifts show even in flat light\n"
"	total *= 2. * (0.72 + 0.28 * n.z * n.z) * (1. - min(hollow, 0.6));\n"
"	total = min(total, 0.6) + 0.35 * (1. - exp(-max(total - 0.6, 0.) / 0.35));\n"
"	out_fragcolor = vec4(ApplyFog(snow * total, in_pos - EyePos), 1.);\n"
"#endif\n"
"#endif\n"
"}\n";

////////////////////////////////////////////////////////////////
//
// fpa: standing grass (gl_rlight.c FPA_DrawGrass): the light on it, kept by the column of
// the grid; and the blades, all made here
//
////////////////////////////////////////////////////////////////

// what a column of grass or a corner of straw keeps (as a spot does): the bounce light and how
// open the sky is, 8 bits each; what it is known to see (FPA_REMEMBER_FUNCS)
#define FPA_KEPT_FUNCS \
"uint FPA_KeepBounce(vec3 bounce, float open)\n"\
"{\n"\
"	return packUnorm4x8(vec4(sqrt(clamp(bounce, 0., 1.)), open));\n"\
"}\n"\
"vec3 FPA_KeptBounce(uint k)\n"\
"{\n"\
"	vec3 b = unpackUnorm4x8(k).rgb;\n"\
"	return b * b;\n"\
"}\n"\
"void FPA_Recall(uvec4 kept)\n"\
"{\n"\
"	fpa_mem = kept;\n"\
"	fpa_sunmoon = kept.y & 0xffffu;\n"\
"	fpa_since = kept.y >> 16;\n"\
"}\n"\
"uvec4 FPA_Kept(uint bounce)\n"\
"{\n"\
"	return uvec4(bounce, fpa_since << 16 | fpa_sunmoon, fpa_mem.zw);\n"\
"}\n"

static const char fpa_grasslight_compute_shader[] =
FRAMEDATA_BUFFER
FPA_BODY_FUNCS
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
"#define FPA_REMEMBER 1\n"
FPA_REMEMBER_FUNCS
FPA_KEPT_FUNCS
"#ifndef FPA_GRASS_STRIPS\n"
"layout(local_size_x=8, local_size_y=8) in;\n"
"#else\n"
"layout(local_size_x=8, local_size_y=2) in;\n"
"#endif\n"
"layout(binding=7) uniform sampler2D FPAGrassTex;	// each column of the grid: grass there\n"
"layout(binding=8) uniform sampler2D FPASnowTex;\n"
FPA_OFF_WALL
"layout(rgba16f, binding=6) uniform restrict writeonly image2D FPAGrassLight;\n"
"layout(rgba32ui, binding=5) uniform restrict uimage2D FPAGrassKept;\n"
"layout(location=0) uniform vec4 Job;	// the first column (xy), how far to the next, whether all is to be looked at again or only added up\n"
"void main()\n"
"{\n"
"	ivec2 c = ivec2(gl_GlobalInvocationID.xy);\n"
"#ifdef FPA_GRASS_STRIPS\n"
"	int strip = int(Job.x) + int(gl_WorkGroupID.z);	// first strip plus layer, wrapping at the padded height in Job.y\n"
"	int k = strip * 7 & 15;\n"
"	c = c * 4 + ivec2(k & 3, (k >> 2) + (strip >> 4) * 32);\n"
"	if (c.y >= int(Job.y)) c.y -= int(Job.y);\n"
"#else\n"
"	c = ivec2(Job.xy) + c * int(Job.z);\n"
"#endif\n"
"	if (any(lessThan(c, ivec2(0))) || any(greaterThanEqual(c, FPAGridSize.xy)))\n"
"		return;\n"
"	if (FPAGridSize.w != 3)	// wide land uses this light even where there is no grass\n"
"	{	// a blade's light is blended from the columns round it\n"
"		float any_ = 0.;\n"
"		for (int i = 0; i < 9; i++)\n"
"			any_ += texelFetch(FPAGrassTex, clamp(c + ivec2(i % 3, i / 3) - 1, ivec2(0), FPAGridSize.xy - 1), 0).r;\n"
"		if (any_ == 0.)\n"
"			return;\n"
"	}\n"
"	vec3 p = vec3(FPAGrid.xy + (vec2(c) + 0.5) * FPAGrid.w, texelFetch(FPASnowTex, c, 0).b + 5.);\n"
"	p += FPA_OffWall(p.xy);\n"
"	uvec4 kept = imageLoad(FPAGrassKept, c);\n"
"	FPA_Recall(kept);\n"
"	if (Job.w > 0.)\n"
"	{\n"
"		FPA_Forget();\n"
"		kept.x = FPA_KeepBounce(FPAProbeSize.w != 0 ? FPA_Bounce(p, vec3(0., 0., 1.)) * FPABounce.x : vec3(0.), 0.);\n"
"	}\n"
"	vec3 light = FPA_KeptBounce(kept.x);\n"
"	for (uint j = 0u; j < NumLights; j++)\n"
"	{\n"
"		Light l = Lights[j];\n"
"		float d = length(p - l.origin), v;\n"
"		if (d >= l.radius)\n"
"			continue;\n"
"		if (l.minlight < 0.)	// the player's own light\n"
"			v = FPA_FlameFall(p - l.origin, p, l.radius, 0.);\n"
"		else\n"
"			v = FPA_LampFall(d, l.radius);\n"
"		if (v > 0.)\n"
"			light += FPA_BodyLamp(p, l.origin, l.minlight) * v * l.color * FPA_From(l.origin, p, l.minlight > 0. && l.minlight < 0.5 ? int(l.minlight * 1000. + 0.5) - 1 : -1);\n"
"	}\n"
"	float sun = 0.;\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		if (FPASun.z > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_Sky(0u, p, FPASun.xyz) != vec3(0.))\n"
"			sun = 1.;\n"
"		if (FPAMoon.z > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_Sky(8u, p, FPAMoon.xyz) != vec3(0.))\n"
"			light += FPAMoonColor.rgb * FPAMoon.z * FPA_Body(p, FPAMoon.xyz, 1e5, 0.0175);\n"
"	}\n"
"	if (fpa_learned || Job.w > 0.)\n"
"		imageStore(FPAGrassKept, c, FPA_Kept(kept.x));\n"
"	imageStore(FPAGrassLight, c, vec4(light, sun));\n"
"}\n";

#define FPA_WIND_AT \
"layout(binding=22) uniform sampler2D FPACalmTex;	// how much of the wind is blocked (gl_rlight.c FPA_WindShelter)\n" \
"float FPA_WindAt(vec2 xy)	// the share of it that blows there\n" \
"{\n" \
"	float cell = FPAGrid.w * max(1., round(32. / FPAGrid.w));\n" \
"	return 1. - textureLod(FPACalmTex, (xy - FPAGrid.xy) / (cell * vec2(textureSize(FPACalmTex, 0))), 0.).r;\n" \
"}\n"

#define FPA_BLADE_FUNCS \
"uint FPA_Mix(uint h)\n" \
"{\n" \
"	h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;\n" \
"	return h;\n" \
"}\n" \
"// four numbers 0-1 for a place and a salt\n" \
"vec4 FPA_Rand(ivec2 p, uint salt)\n" \
"{\n" \
"	uint h = FPA_Mix(uint(p.x) * 0x9E3779B1u ^ uint(p.y) * 0x85EBCA77u ^ salt * 0xC2B2AE3Du), g = FPA_Mix(h + 0x9E3779B9u);\n" \
"	return vec4(h & 0xffffu, h >> 16, g & 0xffffu, g >> 16) / 65535.;\n" \
"}\n" \
"float FPA_Smooth(vec2 x)\n" \
"{\n" \
"	ivec2 i = ivec2(floor(x));\n" \
"	vec2 f = fract(x);\n" \
"	f = f * f * (3. - 2. * f);\n" \
"	return mix(mix(FPA_Rand(i, 7u).x, FPA_Rand(i + ivec2(1, 0), 7u).x, f.x),\n" \
"		mix(FPA_Rand(i + ivec2(0, 1), 7u).x, FPA_Rand(i + ivec2(1, 1), 7u).x, f.x), f.y);\n" \
"}\n"

static const char fpa_grass_vertex_shader[] =
FRAMEDATA_BUFFER
FPA_BODY_FUNCS
FPA_LAND_READ
"layout(std430, binding=2) restrict readonly buffer FPAPatchBuffer\n"
"{\n"
"	vec2 Patches[];\n"
"};\n"
"layout(location=0) uniform vec4 Wind;	// how far the gusts have gone (xy), how hard it blows, 0-1, the nearest patch's number here\n"
"layout(location=1) uniform vec4 Params;	// blades a patch at its fullest, units a patch, how near it is full, how far it reaches\n"
"layout(location=2) uniform vec4 Params2;	// a pixel's size at one unit, how dead 0-1, how much has fallen 0-1, whether the meadow past the light's window is drawn too\n"
"#ifdef FPA_GRASS_FAR\n"
"// past the window (fpa_meadow.c): its look from a coarser map, the ground and the light the wide land's\n"
"layout(location=3) uniform vec4 Meadow;	// that map's first corner, units a square, squares each way\n"
"layout(location=20) uniform vec4 Mid[9];\n"
"layout(binding=0) uniform sampler2DArray Heights;\n"
"layout(binding=2) uniform sampler2DArray Shades;\n"
"#endif\n"
"layout(binding=6) uniform sampler2D FPATreadTex;\n"
"layout(binding=7) uniform sampler2D FPAGrassTex;	// how thick (0 none), meters tall, its kind * 64, how brown (fpa_ground.c FPA_GroundLook)\n"
"layout(binding=8) uniform sampler2D FPASnowTex;\n"
"layout(binding=9) uniform sampler2D FPAGrassLight;\n"
"\n"
"layout(location=0) out vec3 out_pos;\n"
"layout(location=1) out vec3 out_color;\n"
"layout(location=2) out vec2 out_grain;	// units up the blade, its number\n"
"\n"
FPA_WIND_AT
FPA_STANDS
FPA_BLADE_FUNCS
"#ifdef FPA_GRASS_FAR\n"
"float FPA_FarCorner(ivec2 c, int ring)\n"
"{\n"
"	return texelFetch(Heights, ivec3((c % 160 + 160) % 160, ring), 0).r;\n"
"}\n"
"// a ring's corner as fpa_far_vertex_shader has it\n"
"float FPA_FarCornerSeen(ivec2 c, int ring)\n"
"{\n"
"	float z = FPA_FarCorner(c, ring);\n"
"	vec2 off = abs(vec2(c) - EyePos.xy / Mid[ring].z);\n"
"	float w = clamp((max(off.x, off.y) - 48.) / 20., 0., 1.);\n"
"	ivec2 odd = c & 1;\n"
"	return w > 0. && ring < 8 ? mix(z, 0.5 * (FPA_FarCorner((c - odd) / 2, ring + 1) + FPA_FarCorner((c + odd) / 2, ring + 1)), w) : z;\n"
"}\n"
"int FPA_FarRing(vec2 xy)\n"
"{\n"
"	for (int i = 0; i < 8; i++)\n"
"		if (all(lessThan(abs(xy / Mid[i].z - Mid[i].xy), vec2(72.))))\n"
"			return i;\n"
"	return 8;\n"
"}\n"
"float FPA_FarHigh(vec2 xy)	// as its triangles are drawn\n"
"{\n"
"	int ring = FPA_FarRing(xy);\n"
"	vec2 g = xy / Mid[ring].z, f = fract(g);\n"
"	ivec2 c = ivec2(floor(g));\n"
"	float a = FPA_FarCornerSeen(c, ring), b = FPA_FarCornerSeen(c + 1, ring), s = FPA_FarCornerSeen(c + (f.x > f.y ? ivec2(1, 0) : ivec2(0, 1)), ring);\n"
"	return f.x > f.y ? a + f.x * (s - a) + f.y * (b - s) : a + f.y * (s - a) + f.x * (b - s);\n"
"}\n"
"#endif\n"
"\n"
"// Seven points a blade: two at its foot, two up it, two higher, its tip. Everything about it\n"
"// follows from its patch and its number\n"
"void main()\n"
"{\n"
"	int b = gl_VertexID / 7, v = gl_VertexID % 7;\n"
"	vec2 org = Patches[gl_InstanceID + int(Wind.w)];\n"
"	gl_Position = vec4(0., 0., -2., 1.);\n"
"	out_pos = out_color = vec3(0.);\n"
"	out_grain = vec2(0.);\n"
"\n"
"	vec4 r0 = FPA_Rand(ivec2(org), 1u), r = FPA_Rand(ivec2(org), uint(b) + 100u), q = FPA_Rand(ivec2(org), uint(b) + 5000u);\n"
"	vec2 xy = org + fract(r0.xy + float(b + 1) * vec2(0.7548776662, 0.5698402910)) * Params.y;\n"
"\n"
"	// farther off fewer blades stand, and wider: each dwindles away before its turn to go\n"
"#ifdef FPA_GRASS_FAR\n"
"	float ground = FPA_FarHigh(xy);\n"
"#else\n"
"	float ground = FPA_GroundHigh(xy, FPAGround.x - 24.);\n"
"#endif\n"
"	float dist = distance(vec3(xy, ground), EyePos);\n"
"	float full = min(1., pow(Params.z / dist, 1.5));\n"
"	float stand = clamp((full * 1.3 - (float(b) + 0.5) / Params.x) / (0.3 * full), 0., 1.);\n"
"	stand *= 1. - smoothstep(0.75, 1., dist / Params.w);\n"
"\n"
"	// tufts\n"
"	xy += (q.zw - 0.5) * 3.;\n"
"	vec2 bend = 11. * sin(xy.yx / vec2(13., 17.) + 2. * sin(xy / vec2(31., 23.)));	// no rows of them\n"
"	xy += bend;\n"
"	ivec2 c = ivec2(0, int(floor(xy.y / 11.)));\n"
"	float slip = FPA_Rand(c, 3u).x * 13.;\n"
"	c.x = int(floor((xy.x - slip) / 13.));\n"
"	vec4 t4 = FPA_Rand(c, 2u);\n"
"	vec2 mid = (vec2(c) + 0.1 + 0.8 * t4.xy) * vec2(13., 11.) + vec2(slip, 0.), out_ = xy - mid;\n"
"	xy = mid + out_ * 0.86 - bend;\n"
"	float whose = fract(q.y * 7.3 + q.x * 11.1) * 0.98 + 0.01;	// toward the window's edge ever more blades are the meadow's\n"
"#ifdef FPA_GRASS_FAR\n"
"	vec2 uv = (xy - Meadow.xy) / (Meadow.z * Meadow.w);\n"
"	if (stand <= 0. || any(lessThan(uv, vec2(0.))) || any(greaterThan(uv, vec2(1.))) || (FPAGridSize.w == 3 && FPA_Stands(xy) > whose))\n"
"		return;\n"
"	ivec2 g = ivec2(floor((xy - Meadow.xy) / Meadow.z));\n"
"	if (texelFetch(FPAGrassTex, g, 0).r == 0.)\n"
"		return;\n"
"	vec4 lies = textureLod(FPAGrassTex, uv, 0.);\n"
"	float wall = 1000.;\n"
"	vec2 trod = vec2(0.);\n"
"#else\n"
"	ivec2 g = ivec2(floor((xy - FPAGrid.xy) / FPAGrid.w));\n"
"	if (stand <= 0. || any(lessThan(g, ivec2(0))) || any(greaterThanEqual(g, FPAGridSize.xy)) || texelFetch(FPAGrassTex, g, 0).r == 0.)\n"
"		return;\n"
"	vec4 col = texelFetch(FPASnowTex, g, 0);\n"
"	if (col.a < 0.5 || col.a > 2.5)\n"
"		return;\n"
"	vec2 uv = (xy - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy));\n"
"	float wall = textureLod(FPASnowTex, uv, 0.).r;\n"
"	if (FPAGridSize.w == 3)\n"
"	{	// lower towards where the light's grid ends; and past the fine land on the wide land's slopes\n"
"		float in_ = FPA_Stands(xy);\n"
"		if (Params2.w > 0. && in_ <= whose)\n"
"			return;\n"
"		if (Params2.w == 0.)\n"
"			stand *= in_;\n"
"		col.b = textureLod(FPASnowTex, uv, 0.).b;\n"
"	}\n"
"	vec4 lies = textureLod(FPAGrassTex, uv, 0.);\n"
"	vec2 trod = textureLod(FPATreadTex, uv, 0.).rg;\n"
"#endif\n"
"\n"
"	// as thick and as tall as the ground has let it grow (fpa_ground.c), shorter near the house,\n"
"	// where people walk; a tuft is all one kind, the kinds' edges ragged\n"
"	if (fract(q.y * 13.7 + q.x * 5.3) > lies.r * 1.12)\n"
"		return;\n"
"#ifdef FPA_GRASS_FAR\n"
"	vec4 kin = texelFetch(FPAGrassTex, clamp(ivec2(floor((mid - bend + (t4.zw - 0.5) * 14. - Meadow.xy) / Meadow.z)), ivec2(0), ivec2(Meadow.w) - 1), 0);\n"
"#else\n"
"	vec4 kin = texelFetch(FPAGrassTex, clamp(ivec2(floor((mid - bend + (t4.zw - 0.5) * 14. - FPAGrid.xy) / FPAGrid.w)), ivec2(0), FPAGridSize.xy - 1), 0);\n"
"#endif\n"
"	if (kin.r == 0.)\n"
"		kin = texelFetch(FPAGrassTex, g, 0);\n"
"	int sort = int(kin.b * 255. + 0.5) >> 6;	// 0 fescue, 1 meadow grass, 2 cocksfoot, 3 Yorkshire fog\n"
"	float h = lies.g * 28. * mix(0.6, 1., max(smoothstep(30., 150., wall), 0.7 * (1. - smoothstep(2., 14., wall))));\n"
"	float tall = min(h / 15., 1.);\n"
"	h = max(h, 1.) * (0.65 + 0.55 * t4.z) * (0.6 + 0.7 * r.x);\n"
"	// trodden flat, worn away (gl_rlight.c FPA_Tread)\n"
"	if (trod.g > 0.1 + 0.6 * r.y)\n"
"		return;\n"
"	h *= 1. - 0.7 * trod.g;\n"
"	float press = trod.r;\n"
"	// dead through the winter, most of it falls over\n"
"	if (q.x < 0.62 * Params2.z)\n"
"		press = max(press, smoothstep(0., 0.2, 0.62 * Params2.z - q.x));\n"
"\n"
"	// what it is: a blade, a stalk with its seed head\n"
"	int kind = 0;\n"
"	if (r.z < (sort == 2 ? 0.09 : 0.05) && tall > 0.35)\n"
"		kind = 1;\n"
"	h *= stand * (kind == 1 ? 1.45 : 1.);\n"
"\n"
"	// how it leans: its own way, out of its tuft, and before the wind, in gusts that travel\n"
"	float a = r.y * 6.2831853;\n"
"	vec2 lean = (vec2(cos(a), sin(a)) * 0.22 + out_ * 0.03) * (1.6 - 0.6 * tall);\n"
"	vec2 blow = length(FPAWeather.yz) > 0.01 ? normalize(FPAWeather.yz) : vec2(1., 0.);\n"
"	float gust = FPA_Smooth((xy - Wind.xy) / 110.) * 0.65 + FPA_Smooth((xy - Wind.xy * 1.25) / 37.) * 0.35;\n"
"	float reach = min(h / 13., 1.3), hard = Wind.z;\n"
"#ifndef FPA_GRASS_FAR\n"
"	hard *= FPA_WindAt(xy);\n"
"#endif\n"
"	lean += blow * hard * (0.15 + 1.25 * gust * gust) * reach;\n"
"	lean += (vec2(-blow.y, blow.x) * 0.5 + blow) * sin(Time * (3. + 4. * r.w) + r.z * 40.) * (0.02 + 0.12 * hard * gust) * reach;\n"
"	float phi = length(lean);\n"
"	vec2 way = lean / max(phi, 1e-3);\n"
"	phi = min(phi, 1.25);\n"
"\n"
"	const float T[14] = float[14](0., 0., 0.4, 0.4, 0.75, 0.75, 1.,  0., 0., 0.78, 0.78, 0.88, 0.88, 1.);\n"
"	const float W[14] = float[14](0.8, 0.8, 1., 1., 0.62, 0.62, 0.,  0.45, 0.45, 0.4, 0.4, 1.25, 1.25, 0.1);\n"
"	float t = T[kind * 7 + v], w = W[kind * 7 + v];\n"
"	// far off it is one straight triangle (gl_rlight.c FPA_GRASS_COARSE), and is so before it is\n"
"	// drawn so: as broad and as light in all as the bent one, or a line goes through the meadow\n"
"	float far = smoothstep(260., 480., dist);\n"
"	w = mix(w, (kind == 1 ? 0.99 : 1.44) * (1. - t), far);\n"
"	float up = mix(phi * mix(t, 1., far), 1.5, press);\n"
"#ifdef FPA_GRASS_FAR\n"
"	vec3 p = vec3(xy, FPA_FarHigh(xy));\n"
"#else\n"
"	vec3 p = vec3(xy, FPA_GroundHigh(xy, col.b));\n"
"#endif\n"
"	p.xy += way * h * t * sin(up);\n"
"	p.z += h * t * cos(up) + 0.5 * press;\n"
"\n"
"	// it turns its face partly to you, so none is seen only edge on\n"
"	vec2 to = normalize(xy - EyePos.xy), side = vec2(-to.y, to.x);\n"
"	vec2 own = vec2(cos(a * 3.), sin(a * 3.));\n"
"	own *= dot(own, side) < 0. ? -1. : 1.;\n"
"	vec2 face = normalize(side + own * 0.7);\n"
"	float wide = max((0.34 + 0.34 * q.y) * (sort == 0 ? 0.75 : sort == 2 ? 1.45 : sort == 3 ? 1.1 : 1.) * pow(full, -0.6), 1.3 * Params2.x * dist);\n"
"	wide = max(wide * mix(0.5, 1., min(h / 6., 1.)), 1.3 * Params2.x * dist);	// short grass is fine grass\n"
"	p.xy += face * wide * w * 0.5 * ((v & 1) == 0 && v < 6 ? -1. : v == 6 ? 0. : 1.);\n"
"\n"
"	// its color: olive, grey-green and straw, a tuft much alike, its foot in the dark\n"
"	vec3 green = mix(vec3(0.185, 0.21, 0.115), vec3(0.275, 0.29, 0.16), t4.w * 0.6 + q.z * 0.4);\n"
"	green = mix(green, vec3(0.20, 0.245, 0.165), step(0.7, t4.x) * 0.7);\n"
"	green = sort == 0 ? mix(green, vec3(0.215, 0.24, 0.175), 0.6) : sort == 2 ? green * vec3(0.80, 0.93, 0.92) : sort == 3 ? mix(green, vec3(0.285, 0.32, 0.225), 0.6) : green;\n"
"	// dead grass bleaches: buff, grayer here and browner there\n"
"	vec3 straw = mix(vec3(0.27, 0.232, 0.158), vec3(0.385, 0.342, 0.245), q.z);\n"
"	straw *= mix(vec3(0.80, 0.785, 0.76), vec3(1.02, 1.03, 1.06), FPA_Smooth(xy / 47.) * 0.7 + t4.w * 0.3);\n"
"	straw *= sort == 0 ? vec3(0.96, 0.99, 1.06) : sort == 2 ? vec3(0.93, 0.92, 0.88) : vec3(1.);\n"
"	float dry = max(step(0.9, q.w), smoothstep(q.w * 0.7, q.w * 0.7 + 0.3, lies.a));	// blade by blade\n"
"	dry = max(dry, 0.45 * t * t * tall);\n"
"	vec3 c3 = mix(green, straw, dry);\n"
"	if (kind == 1 && t > 0.5)\n"
"		c3 = mix(vec3(0.38, 0.32, 0.21), vec3(0.33, 0.265, 0.20), t4.y);\n"
"	// a hard frost under snow: pale, then brown straw\n"
"	float gone = smoothstep(0., 0.55, Params2.y * 1.35 - q.z * 0.35);\n"
"	c3 = mix(c3, mix(vec3(0.40, 0.39, 0.27), straw * vec3(0.88, 0.86, 0.86), smoothstep(0.45, 1., Params2.y)), gone);\n"
"	c3 *= mix(mix(0.8, 0.38, min(h / 7., 1.) * lies.r), 1.12, mix(smoothstep(0., 0.65, t), mix(0.405, 1., t), far));	// thin and short, it lets the light in\n"
"	c3 = mix(c3, c3 * 0.7, press);\n"
"	c3 = mix(c3, vec3(0.80, 0.82, 0.86), 0.45 * t * smoothstep(0.5, 3., FPAClouds.w) * step(0.4, q.y));\n"
"\n"
"	// the light where it stands; the sun also through it, from behind\n"
"#ifdef FPA_GRASS_FAR\n"
"	int ring = FPA_FarRing(p.xy);\n"
"	float shade = textureLod(Shades, vec3((p.xy / Mid[ring].z + 0.5) / 160., float(ring)), 0.).r;\n"
"	float lit = smoothstep(-6. - 0.4 * Mid[ring].z, 6. + 0.4 * Mid[ring].z, p.z - shade);\n"
"	vec4 light = vec4((FPASkyLight.rgb + FPASunColor.rgb * max(FPASun.z, 0.) * vec3(0.05, 0.05, 0.03)) * FPABounce.x + FPAMoonColor.rgb * max(FPAMoon.z, 0.) * lit, lit);\n"
"#else\n"
"	vec4 light = textureLod(FPAGrassLight, uv, 0.);\n"
"#endif\n"
"	vec3 l = light.rgb;\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		vec3 eye = normalize(p - EyePos), n = vec3(-face.y, face.x, 0.6);\n"
"		float ds = mix(max(FPASun.z, 0.), abs(dot(normalize(n), FPASun.xyz)), 0.4);\n"
"		ds += 0.45 * t * pow(max(dot(eye, FPASun.xyz), 0.), 3.);\n"
"		l += FPASunColor.rgb * ds * light.a * FPA_Body(p, FPASun.xyz, 1e6, 0.0175);\n"
"		l += vec3(0.8, 0.85, 1.) * FPASunColor.w * 0.8;\n"
"	}\n"
"	out_color = c3 * min(l, vec3(1.)) * 2.;\n"
"	out_grain = vec2(t * h, q.w * 64. + r.x);\n"
"	out_pos = p;\n"
"	gl_Position = ViewProj * vec4(p, 1.);\n"
"}\n";

static const char fpa_grass_fragment_shader[] =
FRAMEDATA_BUFFER
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) in vec3 in_color;\n"
"layout(location=2) in vec2 in_grain;\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"void main()\n"
"{\n"
"	// grain up the blade, as coarse as the world's own\n"
"	vec3 q = fract(vec3(floor(in_grain.x * 0.9), floor(in_grain.y * 8.), 3.) * vec3(0.1031, 0.1030, 0.0973));\n"
"	q += dot(q, q.yzx + 33.33);\n"
"	vec3 c = in_color * (0.78 + 0.4 * fract((q.x + q.y) * q.z));\n"
"	out_fragcolor = vec4(ApplyFog(c, in_pos - EyePos), 1.);\n"
"}\n";

// What is hidden isn't drawn (gl_rlight.c FPA_Seen): a box, asked of the depth already there
static const char fpa_box_vertex_shader[] =
FRAMEDATA_BUFFER
"layout(std430, binding=2) restrict readonly buffer FPABoxBuffer { vec4 Boxes[]; };\n"
"layout(location=0) flat out int out_which;\n"
"void main()\n"
"{\n"
"	const int C[36] = int[36](0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1, 7, 5);\n"
"	int c = C[gl_VertexID];\n"
"	gl_Position = ViewProj * vec4(mix(Boxes[gl_InstanceID * 2].xyz, Boxes[gl_InstanceID * 2 + 1].xyz, vec3(c & 1, c >> 1 & 1, c >> 2)), 1.);\n"
"	out_which = gl_InstanceID;\n"
"}\n";

static const char fpa_box_fragment_shader[] =
"layout(early_fragment_tests) in;\n"
"layout(std430, binding=3) buffer FPASeenBuffer { uint Seen[]; };\n"
"layout(location=0) flat in int in_which;\n"
"void main()\n"
"{\n"
"	if (Seen[in_which] == 0u)\n"
"		Seen[in_which] = 1u;\n"
"}\n";

// A straw roof (gl_rlight.c FPA_DrawStraw): the light at the corners of its squares, and the
// straws, each made here as a blade of grass is; the grass's fragment shader draws them
static const char fpa_strawlight_compute_shader[] =
FRAMEDATA_BUFFER
FPA_BODY_FUNCS
LIGHT_BUFFER
FPA_GRID_FUNCS
FPA_PROBE_READ
"#define FPA_REMEMBER 1\n"
FPA_REMEMBER_FUNCS
FPA_KEPT_FUNCS
"layout(local_size_x=64) in;\n"
"struct Corner { vec4 at, n; };	// where, how much straw is there still 0-1; which way it faces, how loose an edge 0-1\n"
"layout(std430, binding=2) restrict readonly buffer FPACornerBuffer { Corner Corners[]; };\n"
"layout(std430, binding=3) restrict writeonly buffer FPAStrawLightBuffer { vec4 StrawLight[]; };	// the light there, whether the sun shines on it\n"
"layout(std430, binding=4) restrict buffer FPAStrawKeptBuffer { uvec4 StrawKept[]; };\n"
"layout(location=0) uniform ivec3 Job;	// the first corner; 1 if all is to be looked at again, or it is only added up\n"
"void main()\n"
"{\n"
"	uint i = gl_GlobalInvocationID.x + uint(Job.x);\n"
"	if (i >= uint(Corners.length()))\n"
"		return;\n"
"	// the thatch stands in the grid itself: light is looked for a little off it\n"
"	const float OWN = 7.;\n"
"	vec3 n = Corners[i].n.xyz, p = Corners[i].at.xyz + n * 2.;\n"
"	uvec4 kept = StrawKept[i];\n"
"	FPA_Recall(kept);\n"
"	if (Job.y != 0)\n"
"	{\n"
"		FPA_Forget();\n"
"		kept.x = FPA_KeepBounce(FPAProbeSize.w != 0 ? FPA_Bounce(p, n) * FPABounce.x : vec3(0.), FPA_SkyOpen(p + vec3(0., 0., OWN)));\n"
"	}\n"
"	vec3 light = FPA_KeptBounce(kept.x);\n"
"	for (uint j = 0u; j < NumLights; j++)\n"
"	{\n"
"		Light l = Lights[j];\n"
"		vec3 to = l.origin - p;\n"
"		float d = length(to), face = dot(to, n) / max(d, 1e-3), v;\n"
"		if (d >= l.radius || face <= -0.2)	// a straw stands off a little, and catches light from beside it\n"
"			continue;\n"
"		if (l.minlight < 0.)	// the player's own light\n"
"			v = FPA_FlameFall(-to, p, l.radius, 0.);\n"
"		else\n"
"			v = FPA_LampFall(d, l.radius);\n"
"		v *= min(1., 0.35 + face);\n"
"		if (v > 0.)\n"
"			light += FPA_BodyLamp(p, l.origin, l.minlight) * v * l.color * FPA_From(l.origin, p + to * (min(OWN, d * 0.5) / max(d, 1e-3)), l.minlight > 0. && l.minlight < 0.5 ? int(l.minlight * 1000. + 0.5) - 1 : -1);\n"
"	}\n"
"	float sun = 0.;\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		if (FPASun.z > 0. && max(FPASunColor.r, FPASunColor.g) > 0.002 && FPA_Sky(0u, p + FPASun.xyz * OWN, FPASun.xyz) != vec3(0.))\n"
"			sun = 1.;\n"
"		float moon = dot(FPAMoon.xyz, n);\n"
"		if (moon > 0. && max(FPAMoonColor.r, FPAMoonColor.b) > 0.002 && FPA_Sky(8u, p + FPAMoon.xyz * OWN, FPAMoon.xyz) != vec3(0.))\n"
"			light += FPAMoonColor.rgb * moon;\n"
"		if (FPASunColor.w > 0.)\n"
"			light += float(kept.x >> 24) / 255. * vec3(0.8, 0.85, 1.) * FPASunColor.w * (0.55 + 0.45 * max(n.z, 0.));\n"
"	}\n"
"	if (fpa_learned || Job.y != 0)\n"
"		StrawKept[i] = FPA_Kept(kept.x);\n"
"	StrawLight[i] = vec4(light, sun);\n"
"}\n";

static const char fpa_straw_vertex_shader[] =
FRAMEDATA_BUFFER
FPA_BODY_FUNCS
"struct Corner { vec4 at, n; };\n"
"layout(std430, binding=2) restrict readonly buffer FPACornerBuffer { Corner Corners[]; };\n"
"layout(std430, binding=3) restrict readonly buffer FPAStrawLightBuffer { vec4 StrawLight[]; };\n"
"layout(std430, binding=5) restrict readonly buffer FPAStrawBuffer { ivec4 Squares[]; };	// each one's four corners\n"
"layout(location=0) uniform vec4 Wind;	// as the grass's\n"
"layout(location=1) uniform vec4 Params;	// straws to a square unit at their fullest, how near it is full, a pixel's size at one unit, how wet 0-1\n"
"layout(location=0) out vec3 out_pos;\n"
"layout(location=1) out vec3 out_color;\n"
"layout(location=2) out vec2 out_grain;\n"
"\n"
FPA_WIND_AT
FPA_BLADE_FUNCS
"\n"
"// Six points a straw: two at its root, two up it, two at its blunt end. It lies down its square's\n"
"// slope, its root under the ones above and its end over the ones below, as straw is laid\n"
"void main()\n"
"{\n"
"	int b = gl_VertexID / 6, v = gl_VertexID % 6;\n"
"	ivec4 sq = Squares[gl_InstanceID + int(Wind.w)];\n"
"	Corner c0 = Corners[sq.x], c1 = Corners[sq.y], c2 = Corners[sq.z], c3 = Corners[sq.w];\n"
"	gl_Position = vec4(0., 0., -2., 1.);\n"
"	out_pos = out_color = vec3(0.);\n"
"	out_grain = vec2(0.);\n"
"\n"
"	vec4 r0 = FPA_Rand(sq.xy, 21u), r = FPA_Rand(sq.xy, uint(b) + 100u), q = FPA_Rand(sq.xy, uint(b) + 5000u), s = FPA_Rand(sq.xy, uint(b) + 9000u);\n"
"	vec2 f = fract(r0.xy + float(b + 1) * vec2(0.7548776662, 0.5698402910));\n"
"	vec4 w = vec4((1. - f.x) * (1. - f.y), (1. - f.x) * f.y, f.x * (1. - f.y), f.x * f.y);\n"
"	vec4 at = c0.at * w.x + c1.at * w.y + c2.at * w.z + c3.at * w.w, face = c0.n * w.x + c1.n * w.y + c2.n * w.z + c3.n * w.w;\n"
"	vec3 n = normalize(face.xyz);\n"
"	float loose = face.w, dist = distance(at.xyz, EyePos);\n"
"\n"
"	// farther off there are fewer, and wider; as many as the square is large, and has left\n"
"	float full = min(1., Params.y / dist) * min(1., sqrt(350. / dist));	// (FPA_StrawFull)\n"
"	float many = 0.5 * length(cross(c3.at.xyz - c0.at.xyz, c2.at.xyz - c1.at.xyz)) * Params.x * full * (1. + 0.6 * loose);\n"
"	if (float(b) + r0.z >= many || r0.w * 0.2 + q.w * 0.8 > at.w)\n"
"		return;\n"
"\n"
"	// which way: down the slope, none quite straight, a few gone astray, any way at all along a ridge\n"
"	vec3 down = n * n.z - vec3(0., 0., 1.);\n"
"	float slope = length(down);\n"
"	vec3 across = slope > 0.05 ? cross(n, down / slope) : vec3(1., 0., 0.);\n"
"	down = cross(across, n);\n"
"	float turn = (r.x + r.y + s.x - 1.5) * (0.75 + 0.35 * loose) + (r.z - 0.5) * 6.28 * (1. - smoothstep(0.1, 0.35, slope));\n"
"	if (s.y < 0.05)\n"
"		turn += (s.z - 0.5) * 2.6;\n"
"	vec3 way = down * cos(turn) + across * sin(turn);\n"
"\n"
"	// an edge's ends stand out, hang, and are of every length\n"
"	float len = mix(6., 11.5, r.w);\n"
"	len = mix(len, 3.5 + 9. * q.x * q.x + (s.w < 0.05 ? 9. * s.z : 0.), smoothstep(0.1, 0.8, loose));\n"
"	float up = mix(0.04 + 0.13 * q.y * q.y, 0.15 + 0.85 * q.y, loose);\n"
"	if (s.y < 0.05)\n"
"		up += 0.25;\n"
"\n"
"	const float T[6] = float[6](0., 0., 0.55, 0.55, 1., 1.);\n"
"	float t = T[v], run = t * len, high = 0.9 * s.x, bend = 0.010 + 0.022 * loose;\n"
"	// far off it is straight, one piece for two (gl_rlight.c FPA_STRAW_COARSE), and is so before it\n"
"	// is drawn so: out of the thatch or the snow as far up, as wide and as light as the bent one, or a line shows on the roof\n"
"	float far = smoothstep(200., 320., dist);\n"
"	vec3 p = at.xyz + way * run + n * (mix(mix(-0.7, 0.15 + high, min(t * 2., 1.)), mix(-0.35 * (0.15 + high) / (0.5 + high), 0.15 + high, t), far) + up * run);\n"
"	p.z -= bend * mix(run * run, len * (run - 0.248 * (len - run)), far);\n"
"\n"
"	// lying snow: it is over the lower ones, and what sticks out wears a little\n"
"	float snow = FPAClouds.w * smoothstep(0.1, 0.5, n.z), deep = snow * (0.75 + 0.5 * FPA_Smooth(at.xy / 23. + at.z / 31.));\n"
"	if (fract(q.z * 7.3 + r.x * 3.1) < 0.93 * smoothstep(1.5, 7., deep) * (1. - loose))\n"
"		return;\n"
"	vec2 blow = length(FPAWeather.yz) > 0.01 ? normalize(FPAWeather.yz) : vec2(1., 0.);\n"
"	float gust = FPA_Smooth((p.xy - Wind.xy) / 110.);\n"
"	p.xy += blow * (Wind.z * FPA_WindAt(p.xy) * gust * (0.6 + 0.4 * sin(Time * (4. + 5. * r.w) + r.z * 40.)) * (0.02 + 0.10 * loose) * t * run);\n"
"\n"
"	vec3 eye = normalize(p - EyePos), side = normalize(cross(way, n) + n * (q.y - 0.5));\n"
"	float wide = max((0.20 + 0.24 * q.x) / full, 1.25 * Params.z * dist);\n"
"	wide = min(wide, (0.7 - 0.35 * full) * len);\n"
"	vec3 flat_ = cross(way, eye);	// it is round: as wide from any side\n"
"	side = normalize(mix(side, dot(flat_, side) < 0. ? -flat_ : flat_, 0.6));\n"
"	p += side * wide * mix(v < 4 ? 0.5 : 0.36, mix(0.577, 0.36, t), far) * ((v & 1) == 0 ? -1. : 1.);\n"
"\n"
"	// the grass's own straw, bleached by the weather, each its own shade; the ends in the light, the rest under others\n"
"	vec3 straw = mix(vec3(0.27, 0.232, 0.158), vec3(0.385, 0.342, 0.245), q.z);\n"
"	straw = mix(straw, vec3(0.43, 0.345, 0.19), 0.55 * r.y * r.y);\n"
"	straw = mix(straw, vec3(0.20, 0.175, 0.14), step(0.86, s.z) * 0.7);\n"
"	straw *= mix(vec3(0.84, 0.83, 0.81), vec3(1.04), FPA_Smooth(at.xy / 41. + at.zz / 53.));\n"
"	straw *= mix(mix(0.36, 1.08, smoothstep(0., 0.8, t)), mix(0.6, 1.08, t), far) * mix(0.72, 1.12, high / 0.9);\n"
"	straw *= vec3(0.86, 0.85, 0.86) * (1. - 0.42 * Params.w);\n"
"	straw = mix(straw, vec3(0.80, 0.82, 0.86), 0.75 * t * smoothstep(0.3, 2.5, deep) * step(0.25, q.y));\n"
"\n"
"	vec4 light = StrawLight[sq.x] * w.x + StrawLight[sq.y] * w.y + StrawLight[sq.z] * w.z + StrawLight[sq.w] * w.w;\n"
"	vec3 l = light.rgb;\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		vec3 m = normalize(n + cross(way, n) * (r.z - 0.5) * 1.1 - way * (up - 0.1));	// its own face\n"
"		l += FPASunColor.rgb * (max(dot(m, FPASun.xyz), 0.) * 0.9 + 0.1) * light.a * FPA_Body(at.xyz, FPASun.xyz, 1e6, 0.0175);\n"
"	}\n"
"	out_color = straw * min(l, vec3(1.)) * 2.;\n"
"	out_grain = vec2(run, q.w * 64. + r.x);\n"
"	out_pos = p;\n"
"	gl_Position = ViewProj * vec4(p, 1.);\n"
"}\n";

// The wildflowers (gl_rlight.c FPA_DrawFlowers): up to four plants to a flowered square, each
// put together from flat pieces as the kind's list says (game/tools/make_flowers.py): stem,
// stalks, leaves, and heads that lie, stand or hang; it stands among the blades and sways as they do
static const char fpa_flower_vertex_shader[] =
FRAMEDATA_BUFFER
FPA_BODY_FUNCS
FPA_LAND_READ
"#define PIECES 14\n"
"struct Square { vec2 at; uint what; float tall; };	// a plant's square, its middle; kind (6 bits) and which plant in it, open, grown, root, a byte each; the grass's height there, meters\n"
"layout(std430, binding=2) restrict readonly buffer FPASquareBuffer { Square Squares[]; };\n"
"layout(std430, binding=3) restrict readonly buffer FPAKindBuffer { vec4 Kinds[]; };	// 2 + PIECES * 2 a kind\n"
"layout(location=0) uniform vec4 Wind;	// how far the gusts have gone (xy), how hard it blows, 0-1, the first plant's number here\n"
"layout(location=1) uniform vec4 Params;	// a pixel's size at one unit, how far it reaches\n"
"layout(binding=6) uniform sampler2D FPATreadTex;\n"
"layout(binding=8) uniform sampler2D FPASnowTex;\n"
"layout(binding=9) uniform sampler2D FPAGrassLight;\n"
"\n"
"layout(location=0) out vec3 out_pos;\n"
"layout(location=1) out vec3 out_light;\n"
"layout(location=2) out vec4 out_uv;	// in the sheet, or -1 and the color\n"
"\n"
FPA_WIND_AT
FPA_STANDS
FPA_BLADE_FUNCS
"\n"
"vec3 Foot;\n"
"vec2 Way;	// the lean's\n"
"float Phi, High;\n"
"// how far up the stem, how far out from it and which way\n"
"vec3 At(float t, vec2 off)\n"
"{\n"
"	float up = Phi * t;\n"
"	return Foot + vec3(Way * High * t * sin(up) + off, High * t * cos(up));\n"
"}\n"
"void main()\n"
"{\n"
"	int piece = gl_VertexID >> 2;\n"
"	vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1 & 1);\n"
"	Square s = Squares[gl_InstanceID + int(Wind.w)];\n"
"	int b = int(s.what >> 6 & 3u), k = int(s.what & 63u) * (2 + PIECES * 2);\n"
"	float open = float(s.what >> 8 & 255u) / 255., grown = float(s.what >> 16 & 255u) / 255., root = float(s.what >> 24) / 255.;\n"
"	vec4 k0 = Kinds[k], k1 = Kinds[k + 1];	// its height, how many to a square, how far a stem may sway, how much it stretches with the grass; its stem's color, how wide\n"
"	vec4 a = Kinds[k + 2 + piece * 2], z = Kinds[k + 3 + piece * 2];\n"
"	gl_Position = vec4(0., 0., -2., 1.);\n"
"	out_pos = out_light = vec3(0.);\n"
"	out_uv = vec4(0.);\n"
"\n"
"	vec4 r = FPA_Rand(ivec2(s.at), uint(b) + 11u), q = FPA_Rand(ivec2(s.at), uint(b) + 51u), e = FPA_Rand(ivec2(s.at), uint(b * PIECES + piece) + 91u);\n"
"	int mode = int(a.x);	// 0 none, 1 a stalk, 2 standing, 3 lying, 4 hanging; + 8 only in flower\n"
"	bool blossom = mode >= 8;\n"
"	mode &= 7;\n"
"	float opens = clamp((open * 1.15 - r.x) / 0.15, 0., 1.);	// one after another\n"
"	if (mode == 0 || grown <= 0.02 || (float(b) + q.w * 0.9) >= k0.y * (0.35 + 0.65 * root) || (blossom && opens <= 0.))\n"
"		return;\n"
"\n"
"	vec2 xy = s.at + (r.yz - 0.5) * 13.;\n"
"	ivec2 g = ivec2(floor((xy - FPAGrid.xy) / FPAGrid.w));\n"
"	vec4 col = texelFetch(FPASnowTex, clamp(g, ivec2(0), FPAGridSize.xy - 1), 0);\n"
"	if (col.a < 0.5 || col.a > 2.5)\n"
"		return;\n"
"	vec2 uv = (xy - FPAGrid.xy) / (FPAGrid.w * vec2(FPAGridSize.xy));\n"
"	vec2 trod = textureLod(FPATreadTex, uv, 0.).rg;\n"
"	if (trod.g > 0.1 + 0.4 * r.w)\n"
"		return;\n"
"	Foot = vec3(xy, FPA_GroundHigh(xy, col.b));\n"
"	float dist = distance(Foot, EyePos);\n"
"	High = k0.x * 28. * (0.75 + 0.45 * q.x) * (0.6 + 0.4 * root);\n"
"	High = max(High, min(s.tall * 28. * (0.85 + 0.3 * q.y), k0.x * 28. * k0.w)) * grown;	// it reaches for the light through tall grass\n"
"	if (FPAGridSize.w == 3)\n"
"		High *= FPA_Stands(xy);\n"
"	if (High < 0.5)\n"
"		return;\n"
"\n"
"	// how it leans: its own way, and before the wind, in the gusts that bend the blades\n"
"	float turn = q.z * 6.2831853;\n"
"	vec2 blow = length(FPAWeather.yz) > 0.01 ? normalize(FPAWeather.yz) : vec2(1., 0.);\n"
"	float gust = FPA_Smooth((xy - Wind.xy) / 110.) * 0.65 + FPA_Smooth((xy - Wind.xy * 1.25) / 37.) * 0.35;\n"
"	float reach = min(High / 13., 1.3) * k0.z, hard = Wind.z * FPA_WindAt(xy);\n"
"	vec2 lean = vec2(cos(turn * 3.), sin(turn * 3.)) * 0.14;\n"
"	lean += blow * hard * (0.12 + 0.9 * gust * gust) * reach;\n"
"	lean += (vec2(-blow.y, blow.x) * 0.5 + blow) * sin(Time * (2.2 + 2. * r.w) + r.z * 40.) * (0.015 + 0.10 * hard * gust) * reach;\n"
"	Phi = length(lean);\n"
"	Way = lean / max(Phi, 1e-3);\n"
"	Phi = min(Phi + 1.3 * trod.r, 1.4);\n"
"\n"
"	// the piece: t up the stem, out from it (shares of its height), which way (turns)\n"
"	float t = a.y, way = turn + a.w * 6.2831853 + (e.x - 0.5) * 0.7;\n"
"	vec2 dir = vec2(cos(way), sin(way)), off = dir * a.z * High;\n"
"	vec3 p = At(t, off), to = normalize(p - EyePos), side = normalize(vec3(-to.y, to.x, 0.));\n"
"	vec2 size = z.xy * (0.85 + 0.3 * e.y) * mix(0.55, 1., grown);\n"
"	if (blossom)\n"
"		size *= 0.45 + 0.55 * opens;\n"
"	vec3 n = vec3(0., 0., 1.), color = vec3(1.);\n"
"	float shade = 1., px = 1.3 * Params.x * dist;\n"
"	if (mode == 1)\n"
"	{	// a stalk, from z.y up the stem to where the head is; the stem itself is one\n"
"		vec3 from = At(z.y, vec2(0.));\n"
"		if (px > z.x * 6.)\n"
"			return;\n"
"		p = mix(from, p, c.y) + side * (c.x - 0.5) * max(z.x, px);\n"
"		out_uv = vec4(-1., k1.rgb);\n"
"		shade = mix(0.45, 1., smoothstep(0., 0.6, mix(z.y, t, c.y)));\n"
"		n = -to;\n"
"	}\n"
"	else\n"
"	{\n"
"		// too small to see one by one: fewer, each a pixel wide\n"
"		float wide = max(min(size.x, size.y), px);\n"
"		if (e.z > pow(min(size.x, size.y) / wide, 2.) || dist > Params.y * (0.7 + 0.3 * e.w))\n"
"			return;\n"
"		size *= wide / min(size.x, size.y);\n"
"		if (mode == 3)\n"
"		{	// its face tilted z.z from straight up, and a little toward you\n"
"			n = normalize(vec3(dir * sin(z.z), cos(z.z)) - to * 0.25);\n"
"			vec3 u = normalize(cross(abs(n.z) < 0.95 ? vec3(0., 0., 1.) : vec3(dir, 0.), n)), v = cross(n, u);\n"
"			p += u * (c.x - 0.5) * size.x + v * (c.y - 0.5) * size.y;\n"
"		}\n"
"		else\n"
"		{	// standing or hanging, turned to you, and tipped back a little when seen from above\n"
"			vec3 up = normalize(vec3(-to.xy * 0.45 * to.z, 1.) + vec3(Way * Phi * 0.6 * (mode == 2 ? 1. : -0.3), 0.));\n"
"			p += side * (c.x - 0.5) * size.x * (e.w < 0.5 ? -1. : 1.) + up * (mode == 2 ? c.y : c.y - 1.) * size.y;\n"
"			n = normalize(vec3(-to.xy, 0.7));\n"
"		}\n"
"		vec4 tile = vec4(mod(z.w, 16.), floor(z.w / 16.), 16., Kinds[1].x);	// tiles across and down\n"
"		out_uv = vec4((tile.xy + vec2(c.x, 1. - c.y)) / tile.zw, 0., 0.);\n"
"		shade = blossom ? 1. : mix(0.55, 1., smoothstep(0., 0.5, (p.z - col.b) / max(High, 1.)));\n"
"	}\n"
"\n"
"	vec4 light = textureLod(FPAGrassLight, uv, 0.);\n"
"	vec3 l = light.rgb;\n"
"	if (FPASun.w != 0.)\n"
"	{\n"
"		float ds = mix(max(FPASun.z, 0.), abs(dot(n, FPASun.xyz)), 0.45) + 0.3 * pow(max(dot(to, FPASun.xyz), 0.), 3.);\n"
"		l += FPASunColor.rgb * ds * light.a * FPA_Body(p, FPASun.xyz, 1e6, 0.0175);\n"
"		l += vec3(0.8, 0.85, 1.) * FPASunColor.w * 0.8;\n"
"	}\n"
"	out_light = min(l, vec3(1.)) * 2. * shade * (0.9 + 0.2 * q.y);\n"
"	out_pos = p;\n"
"	gl_Position = ViewProj * vec4(p, 1.);\n"
"}\n";

static const char fpa_flower_fragment_shader[] =
FRAMEDATA_BUFFER
"layout(binding=7) uniform sampler2D Sheet;\n"
"layout(location=0) in vec3 in_pos;\n"
"layout(location=1) in vec3 in_light;\n"
"layout(location=2) in vec4 in_uv;\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"void main()\n"
"{\n"
"	vec4 c = in_uv.x < 0. ? vec4(in_uv.yzw, 1.) : texture(Sheet, in_uv.xy);\n"
"	if (c.a < 0.4)\n"
"		discard;\n"
"	out_fragcolor = vec4(ApplyFog(c.rgb * in_light, in_pos - EyePos), 1.);\n"
"}\n";

static const char fpa_weather_vertex_shader[] =
FRAMEDATA_BUFFER
FPA_LAND_READ
LIGHT_BUFFER
FPA_GRID_FUNCS
"\n"
"layout(location=0) uniform vec4 Params;	// a pixel in clip space (xy), rain drops, snow flakes\n"
"layout(location=1) uniform vec4 Params2;	// least light and the flash (rgb), pixels a unit at distance 1\n"
"#if FPA_HAIL\n"
"layout(location=2) uniform vec4 Params3;	// mm: the largest stone falling, and lying; the usual ground's height; lying stones' squares to a side\n"
"layout(binding=8) uniform sampler2D FPAGroundTex;	// each column's ground (z) and what is there (w): 1 open to the sky\n"
"layout(binding=9) uniform sampler2D FPATopTex;	// how high what stands there reaches over the usual ground\n"
"#endif\n"
"layout(binding=4) uniform sampler3D FPAProbeTex;\n"
"layout(binding=6) uniform sampler2D FPARoofTex;	// the roof's underside over each column: thin ones slip between the grid's cells (gl_rlight.c FPA_GroundShelter); the layers of leaf and branch there, and their height\n"
"\n"
"// the light round a point, from all sides: the nearest probe's six directions\n"
"// (sky, sun on the ground, torches, windows and what bounces off the walls), so\n"
"// a drop glints near a light and is dark where the street is dark\n"
"vec3 FPA_LightRound(vec3 p)\n"
"{\n"
"	if (FPAProbeSize.w == 0)\n"
"		return vec3(0.);\n"
"	ivec3 q = ivec3(floor((p - FPAProbe.xyz) / FPAProbe.w + 0.5));\n"
"	if (any(lessThan(q, ivec3(0))) || any(greaterThanEqual(q, FPAProbeSize.xyz)))\n"
"		return vec3(0.);\n"
"	ivec3 base = ivec3(q.x * 6, q.y, q.z);\n"
"	vec3 sum = vec3(0.);\n"
"	for (int i = 0; i < 6; i++)\n"
"		sum += texelFetch(FPAProbeTex, base + ivec3(i, 0, 0), 0).rgb;\n"
"	return sum * (FPABounce.x / 6.);\n"
"}\n"
"\n"
"layout(location=0) out vec4 out_color;\n"
"\n"
"// a number 0-1 from a drop's number and a salt (an integer hash: sin() hashes\n"
"// lose their precision at large numbers and bunch the drops together)\n"
"float FPA_WHash(int id, int salt)\n"
"{\n"
"	uint h = uint(id) * 0x9E3779B1u ^ uint(salt) * 0x85EBCA6Bu;\n"
"	h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;\n"
"	return float(h >> 8) / 16777216.;\n"
"}\n"
"\n"
"#if FPA_HAIL\n"
"layout(location=1) out vec3 out_at;	// where in the stone (xy), and whether it shows as one (1), is a blur as it falls (-1) or too small for either (0)\n"
"\n"
"// where a stone from the sky lands: the ground, or the top of the roof or wall there\n"
"float FPA_HailTop(vec2 xy, out bool roof)\n"
"{\n"
"	ivec2 c = ivec2(floor((xy - FPAGrid.xy) / FPAGrid.w));\n"
"	roof = false;\n"
"	if (any(lessThan(c, ivec2(0))) || any(greaterThanEqual(c, FPAGridSize.xy)))\n"
"		return -1e6;\n"
"	vec4 g = texelFetch(FPAGroundTex, c, 0);\n"
"	roof = g.w > 1.5;\n"
"	return g.w < 0.5 ? -1e6 : roof ? Params3.z + texelFetch(FPATopTex, c, 0).r : FPA_GroundHigh(xy, g.z);\n"
"}\n"
"\n"
"vec3 FPA_HailCrown(vec2 xy)\n"
"{\n"
"	return texelFetch(FPARoofTex, ivec2(floor((xy - FPAGrid.xy) / FPAGrid.w)), 0).rgb;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"	int id = gl_InstanceID, falling = int(Params.z);\n"
"	vec3 p, tail;\n"
"	float d;	// the stone across, mm\n"
"	float fade = 1., least = 0.75;\n"
"	bool seen = true;\n"
"	if (id < falling)\n"
"	{\n"
"		// one stone after another from each number: it falls on a place of its own,\n"
"		// bounces twice and lies a moment (what stays is the lying stones' part)\n"
"		const float H = 512., G = 274.;\n"
"		float B = (id & 1) != 0 ? 640. : 240.;\n"
"		d = mix(4., max(Params3.x, 4.), pow(FPA_WHash(id, 9), 3.));\n"
"		float speed = 220. * sqrt(d), T = H / speed + 1.1, turn = Time / T + FPA_WHash(id, 1);\n"
"		int k = id + int(floor(turn)) * 65537;\n"
"		float u = fract(turn) * T - H / speed;\n"
"		vec2 lo = EyePos.xy - B, xy = lo + mod(vec2(FPA_WHash(k, 2), FPA_WHash(k, 3)) * 2. * B - lo, vec2(2. * B));\n"
"		bool roof;\n"
"		float top = FPA_HailTop(xy, roof);\n"
"		seen = top > -1e5;\n"
"		vec3 vel = vec3(FPAWeather.yz * 0.6, -speed);\n"
"		p = vec3(xy, top);\n"
"		tail = p;\n"
"		if (u < 0.)\n"
"		{\n"
"			p += vel * u;\n"
"			tail = p - vel * 0.005;\n"
"		}\n"
"		else\n"
"		{\n"
"			float up = sqrt(2. * G * 28. * (0.04 + 0.4 * FPA_WHash(k, 4) * FPA_WHash(k, 5))), a = FPA_WHash(k, 6) * 6.2832;\n"
"			float t1 = 2. * up / G, t2 = t1 * 0.45, u2 = u - t1;\n"
"			p.z += u < t1 ? u * (up - 0.5 * G * u) : u2 < t2 ? u2 * (up * 0.45 - 0.5 * G * u2) : 0.;\n"
"			p.xy += vec2(cos(a), sin(a)) * (12. + 40. * FPA_WHash(k, 7)) * min(u, t1 + t2);\n"
"			seen = seen && (!roof || u < t1 + t2);\n"
"			tail = p;\n"
"		}\n"
"		vec3 crown = FPA_HailCrown(p.xy);\n"
"		if (p.z < crown.b && FPA_WHash(k, 8) > exp(-crown.g))\n"
"			seen = false;	// a tree's leaves and branches caught it\n"
"		fade = 1. - smoothstep(B * 0.6, B * 0.98, length(p.xy - EyePos.xy));\n"
"	}\n"
"	else\n"
"	{\n"
"		// lying: one place in each small square of ground, taken as more fall, the\n"
"		// last to come the first to melt; bigger squares farther off\n"
"		id -= falling;\n"
"		int n = int(Params3.w), ring = id / (n * n);\n"
"		float cell = ring == 0 ? 4. : 11.;\n"
"		id -= ring * n * n;\n"
"		ivec2 q = ivec2(id % n, id / n) - n / 2 + ivec2(floor(EyePos.xy / cell));\n"
"		int k = q.x * 73856093 ^ q.y * 19349663 ^ (ring + 1) * 83492791;\n"
"		float left = Params.w - FPA_WHash(k, 1);\n"
"		p = vec3((vec2(q) + vec2(FPA_WHash(k, 2), FPA_WHash(k, 3))) * cell, 0.);\n"
"		float away = length(p.xy - EyePos.xy), edge = 0.5 * float(n) * 4.;\n"
"		bool roof;\n"
"		p.z = FPA_HailTop(p.xy, roof);\n"
"		vec3 crown = FPA_HailCrown(p.xy);\n"
"		seen = left > 0. && !roof && p.z > -1e5 && (ring == 0 ? away < edge : away >= edge)\n"
"			&& (p.z >= crown.b || FPA_WHash(k, 8) < exp(-crown.g));\n"
"		d = mix(4., max(Params3.y, 4.), pow(FPA_WHash(k, 9), 3.)) * smoothstep(0., 0.15, left);\n"
"		tail = p;\n"
"		fade = 1. - smoothstep(0.7, 1., away / (0.5 * float(n) * 11.));\n"
"		least = 0.5;\n"
"	}\n"
"	float r = d * 0.014;	// 28 units to the meter\n"
"	p.z += r;\n"
"	tail.z += r;\n"
"	vec4 a = ViewProj * vec4(p, 1.), b = ViewProj * vec4(tail, 1.);\n"
"	if (!seen || fade <= 0. || a.w < 2. || b.w < 2.)\n"
"	{\n"
"		gl_Position = vec4(0., 0., 0., -1.);\n"
"		out_color = vec4(0.);\n"
"		out_at = vec3(0.);\n"
"		return;\n"
"	}\n"
"	vec3 lit = Params2.rgb + FPA_LightRound(p) + FPASunColor.rgb * 0.3;\n"
"	for (uint j = 0u; j < NumLights; j++)\n"
"	{\n"
"		float x = length(p - Lights[j].origin) / Lights[j].radius;\n"
"		if (Lights[j].minlight < 0. && x < 1.)	// the player's own light, falling off as on the ground (FPA_FlameFall)\n"
"			lit += Lights[j].radius / 512. * (1. - x * x) * (1. - x * x) / (1. + x * x * 7.) * Lights[j].color;\n"
"	}\n"
"	lit = min(lit, vec3(1.2));\n"
"	float px = r * Params2.w / a.w;		// how many pixels its half is\n"
"	fade *= mix(clamp(px / least, 0.35, 1.), 1., step(least, px));\n"
"	px = max(px, least);\n"
"	vec2 sgn = vec2((gl_VertexID & 1) != 0 ? 1. : -1., (gl_VertexID & 2) != 0 ? 1. : -1.);\n"
"	vec2 along = (b.xy / b.w - a.xy / a.w) / Params.xy;\n"
"	vec2 up = length(along) > 0.5 ? normalize(along) : vec2(0., 1.);\n"
"	gl_Position = sgn.y < 0. ? a : b;\n"
"	gl_Position.xy += (up * sgn.y + vec2(up.y, -up.x) * sgn.x) * Params.xy * px * gl_Position.w;\n"
"	out_at = vec3(sgn, px <= 1.5 ? 0. : length(along) < px ? 1. : -1.);\n"
"	out_color = vec4(vec3(0.86, 0.9, 0.95) * min(lit * 2.3 + 0.03, vec3(1.15)), (id < falling && length(along) > px ? 0.7 : 0.95) * fade);\n"
"}\n"
"#else\n"
"// Each instance is one drop or flake, placed from its number and the time in a box\n"
"// round the eye (it wraps round as the eye moves), drawn only where the grid\n"
"// above it is open to the sky\n"
"void main()\n"
"{\n"
"	int id = gl_InstanceID;\n"
"	bool rain = id < int(Params.z);\n"
"	float k = float(id) * 1.731 + (rain ? 0. : 5000.);\n"
"	const float B = 640., H = 512.;\n"
"	vec3 s = vec3(FPA_WHash(id, 1), FPA_WHash(id, 2), FPA_WHash(id, 3));\n"
"	vec3 vel = rain ? vec3(FPAWeather.yz, -(560. + 240. * FPA_WHash(id, 4)))\n"
"		: vec3(FPAWeather.yz * 0.7, -(48. + 30. * FPA_WHash(id, 4)));\n"
"	vec3 p = vec3(s.xy * 2. * B, s.z * H) + vel * Time;\n"
"	if (!rain)\n"
"		p.xy += 12. * vec2(sin(Time * 1.3 + k), cos(Time * 0.9 + k * 1.7));\n"
"	vec3 lo = EyePos - vec3(B, B, H * 0.45);\n"
"	p = lo + mod(p - lo, vec3(2. * B, 2. * B, H));\n"
"	vec3 tail = p - vel * 0.03;\n"
"\n"
"	bool open = false;\n"
"	if (FPAGridSize.w != 0)\n"
"	{\n"
"		ivec3 c = ivec3(floor((p - FPAGrid.xyz) / FPAGrid.w));\n"
"		if (all(greaterThanEqual(c, ivec3(0))) && all(lessThan(c, FPAGridSize.xyz)) && texelFetch(FPAGridTex, c, 0).a < 0.5\n"
"			&& p.z > texelFetch(FPARoofTex, c.xy, 0).r)\n"
"			for (int i = 0; i < 96; i++)\n"
"			{\n"
"				c.z++;\n"
"				if (c.z >= FPAGridSize.z)\n"
"					break;\n"
"				float a = texelFetch(FPAGridTex, c, 0).a;\n"
"				if (a > 0.5)\n"
"				{\n"
"					open = a < 0.9;\n"
"					break;\n"
"				}\n"
"			}\n"
"	}\n"
"	// under a tree or a bush: by its leaves and branches there, few or many, some\n"
"	// drops get through between them, and a third or so of the rest drips off them,\n"
"	// more off bare wood than off leaves (in the\n"
"	// middle of a crown real broadleaved trees catch 42 to 68% in leaf and 20 to 40%\n"
"	// bare, conifers 52 to 67%: Forests 14, 144)\n"
"	if (open)\n"
"	{\n"
"		vec3 crown = texelFetch(FPARoofTex, ivec3(floor((p - FPAGrid.xyz) / FPAGrid.w)).xy, 0).rgb;\n"
"		float gaps = exp(-crown.g);\n"
"		if (p.z < crown.b)\n"
"			open = FPA_WHash(id, 5) < gaps + (1. - gaps) * mix(0.3, 0.6, gaps);\n"
"	}\n"
"	// a drop shows the light round it, the sun's through any gap in the cloud\n"
"	vec3 lit = min(Params2.rgb + FPA_LightRound(p) + FPASunColor.rgb * 0.3, vec3(1.2));\n"
"	vec4 a = ViewProj * vec4(p, 1.), b = ViewProj * vec4(tail, 1.);\n"
"	if (!open || a.w < 2. || b.w < 2.)\n"
"	{\n"
"		gl_Position = vec4(0., 0., 0., -1.);\n"
"		out_color = vec4(0.);\n"
"		return;\n"
"	}\n"
"	float fade = 1. - smoothstep(B * 0.55, B * 0.95, length(p.xy - EyePos.xy));\n"
"	int corner = gl_VertexID & 3;\n"
"	vec2 sgn = vec2((corner & 1) != 0 ? 1. : -1., (corner & 2) != 0 ? 1. : -1.);\n"
"	if (rain)\n"
"	{\n"
"		// a thin streak from the drop back along its fall\n"
"		vec2 sa = a.xy / a.w, sb = b.xy / b.w;\n"
"		vec2 along = (sb - sa) / Params.xy;\n"
"		vec2 dir2 = length(along) > 0.01 ? normalize(along) : vec2(0., 1.);\n"
"		vec2 side = vec2(-dir2.y, dir2.x) * Params.xy * 0.75;\n"
"		gl_Position = sgn.y < 0. ? a : b;\n"
"		gl_Position.xy += side * sgn.x * gl_Position.w;\n"
"		out_color = vec4(vec3(0.85, 0.88, 0.95) * min(lit * 2.2, vec3(1.2)), 0.6 * fade);\n"
"	}\n"
"	else\n"
"	{\n"
"		// a flake: a small square, a pixel or a few\n"
"		float px = clamp(2.4 * Params2.w / a.w, 1., 6.);\n"
"		gl_Position = a;\n"
"		gl_Position.xy += sgn * Params.xy * px * 0.5 * a.w;\n"
"		out_color = vec4(vec3(0.93, 0.94, 0.96) * min(lit * 3. + 0.08, vec3(1.25)), 0.9 * fade);\n"
"	}\n"
"}\n"
"#endif\n";

static const char fpa_weather_fragment_shader[] =
"layout(location=0) in vec4 in_color;\n"
"layout(location=0) out vec4 out_fragcolor;\n"
"#if FPA_HAIL\n"
"layout(location=1) in vec3 in_at;\n"
"// a hailstone: round, lit from above, its middle cloudy\n"
"void main()\n"
"{\n"
"	float r = dot(in_at.xy, in_at.xy);\n"
"	if (in_at.z > 0.5 && r > 1.)\n"
"		discard;\n"
"	float shade = in_at.z > 0.5 ? 0.78 + 0.3 * in_at.y - 0.14 * r : 1.;\n"
"	float blur = in_at.z < -0.5 ? (1. - in_at.x * in_at.x) * (1. - pow(in_at.y, 4.)) : 1.;\n"
"	out_fragcolor = vec4(in_color.rgb * shade, in_color.a * blur);\n"
"}\n"
"#else\n"
"\n"
"void main()\n"
"{\n"
"	out_fragcolor = in_color;\n"
"}\n"
"#endif\n";
