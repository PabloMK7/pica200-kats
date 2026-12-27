// Textures. Every format, undefined sizes and types, wrap modes and border, filters and mipmaps, cube maps, projection,
// shadow 2D and cube, units 1 and 2 with their coordinates, disabled units, 4-bit textures next to wider ones, and
// rendering to a texture
#include <stdio.h>
#include <string.h>
#include "kat.h"

static const float WHITE[4] = { 1, 1, 1, 1 };

static void textured(kat_ctx* c, u32 units, u32 src)
{
	kat_tex_units(units, false, false, 0);
	kat_tev_replace(src);
}

// The formats, with the seeds of tex.format.unit0, tex.border, tex.format.unit1, tex.format.unit2, tex.unit.all and
// tex.mip_format (0 for a format without that test)
static const struct {
	const char* name;
	u8 fmt;
	u16 unit0, border, unit1, unit2, all, mip;
} FORMATS[TEX_FORMATS] = {
	{ "rgba8", TEX_RGBA8, 0x1234, 0x5150, 0x2355, 0x2365, 0x3456, 0 },
	{ "rgb8", TEX_RGB8, 0x1235, 0x5151, 0x2356, 0x2366, 0x3459, 0x3171 },
	{ "rgb5a1", TEX_RGB5A1, 0x1236, 0x5152, 0x2357, 0x2367, 0x345C, 0 },
	{ "rgb565", TEX_RGB565, 0x1237, 0x5153, 0x2358, 0x2368, 0x345F, 0x3173 },
	{ "rgba4", TEX_RGBA4, 0x1238, 0x5154, 0x2359, 0x2369, 0x3462, 0 },
	{ "la8", TEX_LA8, 0x1239, 0x5155, 0x235A, 0x236A, 0x3465, 0 },
	{ "hilo8", TEX_HILO8, 0x123A, 0x5156, 0x235B, 0x236B, 0x3468, 0 },
	{ "l8", TEX_L8, 0x123B, 0x5157, 0x235C, 0x236C, 0x346B, 0 },
	{ "a8", TEX_A8, 0x123C, 0x5158, 0x235D, 0x236D, 0x346E, 0 },
	{ "la4", TEX_LA4, 0x123D, 0x5159, 0x235E, 0x236E, 0x3471, 0x3179 },
	{ "l4", TEX_L4, 0x123E, 0x515A, 0x235F, 0x236F, 0x3474, 0x317A },
	{ "a4", TEX_A4, 0x123F, 0x515B, 0x2360, 0x2370, 0x3477, 0 },
	{ "etc1", TEX_ETC1, 0x1240, 0x515C, 0x2361, 0x2371, 0x347A, 0x317C },
	{ "etc1a4", TEX_ETC1A4, 0x1241, 0x515D, 0x2362, 0x2372, 0x347D, 0x317D },
};

static void t_format(kat_ctx* c, int p)
{
	const int unit = KAT_V(p) >> 4, fmt = KAT_V(p) & 15;
	kat_tex t;
	kat_tex_alloc(c, &t, fmt, 16, 16, 1);
	kat_tex_shapes(&t, KAT_SEED(p));
	kat_tex_bind(unit, &t, 0, 0, 0);
	textured(c, 1u << unit, SRC_TEX0 + unit);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// The undefined formats 14 and 15, on the texture of tex.format.unit<n>.rgba8 (the largest texels). p is unit * 16 +
// format
static void t_format_mode(kat_ctx* c, int p)
{
	static const u32 types[3] = { GPUREG_TEXUNIT0_TYPE, GPUREG_TEXUNIT1_TYPE, GPUREG_TEXUNIT2_TYPE };
	const int unit = p >> 4;
	const u32 seeds[3] = { FORMATS[0].unit0, FORMATS[0].unit1, FORMATS[0].unit2 };
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, seeds[unit]);
	kat_tex_bind(unit, &t, 0, 0, 0);
	reg(types[unit], p & 15);
	textured(c, 1u << unit, SRC_TEX0 + unit);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// Bits 4 and 5 of TEXUNIT0_PARAM, 2 for ETC1 textures and 0 for the others. p is the value, + 4 for an RGBA8 texture
static void t_etc1_flag(kat_ctx* c, int p)
{
	kat_tex t;
	kat_tex_alloc(c, &t, p & 4 ? TEX_RGBA8 : TEX_ETC1, 16, 16, 1);
	kat_tex_shapes(&t, 0x1240);
	kat_tex_bind(0, &t, 0, 0, 0);
	reg(GPUREG_TEXUNIT0_PARAM, (p & 3) << 4);
	textured(c, 1, SRC_TEX0);
	kat_quad(c, -1, -1, 1, 1, -0.5f, WHITE);
}

// Wrap modes p & 7 on s and p >> 3 on t, coordinates -1.5..2.5 (one texel per pixel)
static void t_wrap(kat_ctx* c, int p)
{
	const u32 ws = p & 7, wt = p >> 3;
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 8, 8, 1);
	// An F, which shows a mirror on either axis
	kat_tex_shapes(&t, 0x7CA);
	kat_tex_bind(0, &t, GPU_TEXTURE_WRAP_S(ws) | GPU_TEXTURE_WRAP_T(wt) | ((ws & 4) << 12) | ((wt & 4) << 8),
	             0xFF2080C0, 0);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, -1.5f, -1.5f, 2.5f, 2.5f);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// Clamp to border on every format, with a different value in each channel of the border colour. The coordinates go from
// 0 to 2, because Azahar's software renderer truncates negative ones
static void t_border(kat_ctx* c, int p)
{
	kat_tex t;
	kat_tex_alloc(c, &t, KAT_V(p), 8, 8, 1);
	kat_tex_shapes(&t, KAT_SEED(p));
	kat_tex_bind(0, &t, GPU_TEXTURE_WRAP_S(GPU_CLAMP_TO_BORDER) | GPU_TEXTURE_WRAP_T(GPU_CLAMP_TO_BORDER),
	             0x40A0C060, 0);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 2, 2);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

static u32 solid_level(u32 s, u32 t, u32 level, void* user)
{
	(void)s, (void)t, (void)user;
	static const u32 cols[7] = { 0xFF0000FF, 0x00FF00FF, 0x0000FFFF, 0xFFFF00FF, 0xFF00FFFF, 0x00FFFFFF, 0x808080FF };
	return cols[level];
}

static u32 checker(u32 s, u32 t, u32 level, void* user)
{
	(void)user;
	const u32 on = ((s ^ t) & 1) != 0;
	return on ? 0xFFFFFFFF : (level ? 0x00000080 : 0x204060FF);
}

enum { F_MAG_LINEAR, F_MIN_LINEAR, F_MAG_LINEAR_EDGE, F_MIP_LEVEL1, F_MIP_LEVEL2, F_MIP_LINEAR, F_MIP_BIAS,
       F_MIP_NEG_BIAS, F_MIP_MIN_LEVEL, F_MIP_MAX_LEVEL, F_MIP_TRILINEAR, F_COUNT };
static void t_filter(kat_ctx* c, int p)
{
	kat_tex t;
	u32 param = 0, lod = 0;
	float size = 1.0f; // quad half size in clip units, the viewport is 32 pixels
	switch (p)
	{
	case F_MAG_LINEAR:
	case F_MAG_LINEAR_EDGE:
		kat_tex_alloc(c, &t, TEX_RGBA8, 8, 8, 1);
		kat_tex_shapes(&t, 0x51);
		param = GPU_TEXTURE_MAG_FILTER(GPU_LINEAR) | (p == F_MAG_LINEAR_EDGE ? GPU_TEXTURE_WRAP_S(GPU_REPEAT) : 0);
		break;
	case F_MIN_LINEAR:
		kat_tex_alloc(c, &t, TEX_RGBA8, 64, 64, 1);
		kat_tex_shapes(&t, 0x52);
		param = GPU_TEXTURE_MIN_FILTER(GPU_LINEAR);
		break;
	default:
		// 64x64 with seven levels, where level n is colour n, or a checker for trilinear
		kat_tex_alloc(c, &t, TEX_RGBA8, 64, 64, 7);
		kat_tex_pattern(&t, p == F_MIP_TRILINEAR ? checker : solid_level, NULL);
		param = GPU_TEXTURE_MIN_FILTER(GPU_LINEAR) | GPU_TEXTURE_MAG_FILTER(GPU_LINEAR);
		// The level of detail is log2(2 / size), so 1 at size 1, 2 at 0.5 and 3 at 0.25
		static const float sizes[F_COUNT] = { [F_MIP_LEVEL1] = 1.0f, [F_MIP_LEVEL2] = 0.5f, [F_MIP_LINEAR] = 0.84f,
		                                      [F_MIP_BIAS] = 1.0f, [F_MIP_NEG_BIAS] = 0.5f, [F_MIP_MIN_LEVEL] = 1.0f,
		                                      [F_MIP_MAX_LEVEL] = 0.25f, [F_MIP_TRILINEAR] = 0.6f };
		size = sizes[p];
		if (p == F_MIP_LINEAR || p == F_MIP_TRILINEAR)
			param |= GPU_TEXTURE_MIP_FILTER(GPU_LINEAR);
		if (p == F_MIP_BIAS)
			lod = 0x100;
		if (p == F_MIP_NEG_BIAS)
			lod = (u32)(-0x100) & 0x1FFF;
		if (p == F_MIP_MIN_LEVEL)
			lod = 3 << 24;
		break;
	}
	kat_tex_bind(0, &t, param, 0, lod);
	if (p == F_MIP_MAX_LEVEL)
		reg(GPUREG_TEXUNIT0_LOD, 1 << 16);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, p == F_MAG_LINEAR_EDGE ? -0.5f : 0, 0, p == F_MAG_LINEAR_EDGE ? 1.5f : 1, 1);
	kat_draw_tc(c, -size, -size, size, size, &q);
}

static u32 face_density(u32 s, u32 t, u32 level, void* user)
{
	(void)s, (void)t, (void)level;
	// Density 40 * (face + 1), the depth at its maximum so that every texel passes
	return ((40 * (*(int*)user + 1)) << 24) | 0xFFFFFF;
}

// Cube map, with six cells looking at the six faces. p 0 colour, 1 shadow on shape texels, 2 shadow with a constant
// density per face, 3 as 1 with linear filtering
static void t_cube(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 48, 32, KAT_CLEAR, 0);
	kat_tex faces[6];
	for (int i = 0; i < 6; i++)
	{
		kat_tex_alloc(c, &faces[i], TEX_RGBA8, 16, 16, 1);
		if (p == 2)
			kat_tex_pattern(&faces[i], face_density, &i);
		else
			kat_tex_shapes(&faces[i], 0x900 + i);
	}
	const u32 type = p ? GPU_TEX_SHADOW_CUBE : GPU_TEX_CUBE_MAP;
	const u32 filter = p == 3 ? GPU_TEXTURE_MAG_FILTER(GPU_LINEAR) | GPU_TEXTURE_MIN_FILTER(GPU_LINEAR) : 0;
	kat_tex_bind_cube(faces, GPU_TEXTURE_MODE(type) | (p ? GPU_TEXTURE_SHADOW_PARAM : 0) | filter, 0, 0);
	textured(c, 1, SRC_TEX0);
	// For each face the major axis and the two others, which go from -0.9 to 0.9
	static const int axis[6][3] = { { 0, 1, 2 }, { 0, 1, 2 }, { 1, 0, 2 }, { 1, 0, 2 }, { 2, 0, 1 }, { 2, 0, 1 } };
	for (int f = 0; f < 6; f++)
	{
		kat_quad_tc q;
		kat_quad_uv(&q, 0, 0, 0, 0);
		static const float a[4] = { -0.9f, 0.9f, 0.9f, -0.9f }, b[4] = { -0.9f, -0.9f, 0.9f, 0.9f };
		for (int k = 0; k < 4; k++)
		{
			float d[3];
			d[axis[f][0]] = f & 1 ? -1.0f : 1.0f;
			d[axis[f][1]] = a[k];
			d[axis[f][2]] = b[k];
			// The shadow cube compares against the major axis. Scaling the whole direction keeps the face
			if (p == 1 || p == 3)
				for (int j = 0; j < 3; j++)
					d[j] *= k == 1 || k == 2 ? 1.0f : 0.3f;
			// Half way, so that the maximum texel depth is clearly beyond the reference
			if (p == 2)
				for (int j = 0; j < 3; j++)
					d[j] *= 0.5f;
			q.tc0[k][0] = d[0];
			q.tc0[k][1] = d[1];
			q.tc0[k][3] = d[2];
		}
		const float x0 = -1.0f + (f % 3) * (2.0f / 3), y0 = -1.0f + (f / 3);
		kat_draw_tc(c, x0, y0, x0 + 2.0f / 3, y0 + 1.0f, &q);
	}
}

// Projection, (u, v) divided by w, with w from 1 to 3 across the quad
static void t_projection(kat_ctx* c, int p)
{
	(void)p;
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, 0x31);
	kat_tex_bind(0, &t, GPU_TEXTURE_MODE(GPU_TEX_PROJECTION), 0, 0);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	static const float w[4] = { 1, 3, 3, 1 };
	for (int k = 0; k < 4; k++)
	{
		q.tc0[k][0] *= w[k];
		q.tc0[k][1] *= w[k];
		q.tc0[k][3] = w[k];
	}
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// The undefined unit 0 types 6 and 7, with the coordinates of t_projection (type 2D reads u and v as they are) and
// a cube map bound whose +X face is the texture of t_projection and whose other faces differ
static void t_type(kat_ctx* c, int p)
{
	kat_tex faces[6];
	for (int i = 0; i < 6; i++)
	{
		kat_tex_alloc(c, &faces[i], TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&faces[i], 0x31 + i);
	}
	kat_tex_bind_cube(faces, GPU_TEXTURE_MODE(p), 0, 0);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	static const float w[4] = { 1, 3, 3, 1 };
	for (int k = 0; k < 4; k++)
	{
		q.tc0[k][0] *= w[k];
		q.tc0[k][1] *= w[k];
		q.tc0[k][3] = w[k];
	}
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// Shadow 2D, with shape texels compared with |w| from 0 to 1 across the quad. p 0 orthographic, 1 with a bias, 2
// perspective (u and v divided by w), 3 orthographic with linear filtering
static void t_shadow(kat_ctx* c, int p)
{
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, 0x41);
	const u32 filter = p == 3 ? GPU_TEXTURE_MAG_FILTER(GPU_LINEAR) | GPU_TEXTURE_MIN_FILTER(GPU_LINEAR) : 0;
	kat_tex_bind(0, &t, GPU_TEXTURE_MODE(GPU_TEX_SHADOW_2D) | GPU_TEXTURE_SHADOW_PARAM | filter, 0, 0);
	const u32 bias = p == 1 ? 0x200000 : 0;
	reg(GPUREG_TEXUNIT0_SHADOW, (p == 2 ? 0 : 1) | (bias << 1));
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	static const float w[4] = { 0.05f, 1, 1, 0.05f };
	for (int k = 0; k < 4; k++)
	{
		q.tc0[k][3] = w[k];
		if (p == 2)
		{
			q.tc0[k][0] *= w[k];
			q.tc0[k][1] *= w[k];
		}
	}
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// tc1 mirrored in s, tc2 mirrored in t
static void mirror_tc12(kat_quad_tc* q)
{
	for (int k = 0; k < 4; k++)
	{
		q->tc12[k][0] = 1.0f - q->tc12[k][0];
		q->tc12[k][3] = 1.0f - q->tc12[k][3];
	}
}

// Units 1 and 2, each with its own coordinates. p 0 unit 1, 1 unit 2, 2 unit 2 from coordinate 1
static void t_units(kat_ctx* c, int p)
{
	kat_tex t[3];
	for (int i = 0; i < 3; i++)
	{
		kat_tex_alloc(c, &t[i], TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t[i], 0x60 + i);
		kat_tex_bind(i, &t[i], 0, 0, 0);
	}
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	mirror_tc12(&q);
	switch (p)
	{
	case 0:
		textured(c, 2, SRC_TEX1);
		break;
	case 1:
		textured(c, 4, SRC_TEX2);
		break;
	case 2:
		kat_tex_units(4, true, false, 0);
		kat_tev_replace(SRC_TEX2);
		break;
	}
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// On hardware, a texture unit of type disabled returns its texture's top right texel, the one at x = width - 1 in
// memory row 0
// The lower left square samples through the disabled unit and the lower right one samples that texel with the unit
// enabled, so the two are equal on hardware. The texture is drawn above them, last, so that the disabled unit comes
// first
typedef struct {
	const char* name;
	u32 fmt, w, h, seed;
} disabled_case;

static const disabled_case DISABLED[] = {
	{ "rgba8_8x8", TEX_RGBA8, 8, 8, 0x70 },      { "rgba8_32x32", TEX_RGBA8, 32, 32, 0x71 },
	{ "rgba8_64x16", TEX_RGBA8, 64, 16, 0x72 },  { "rgb565", TEX_RGB565, 16, 16, 0x73 },
	{ "rgb8", TEX_RGB8, 16, 16, 0x74 },          { "la4", TEX_LA4, 16, 16, 0x75 },
	{ "a8", TEX_A8, 16, 16, 0x76 },              { "l4", TEX_L4, 16, 16, 0x77 },
	{ "etc1", TEX_ETC1, 16, 16, 0x78 },          { "etc1a4", TEX_ETC1A4, 16, 16, 0x79 },
};

static void t_disabled(kat_ctx* c, int p)
{
	const disabled_case* d = &DISABLED[p];
	kat_tex t;
	kat_tex_alloc(c, &t, d->fmt, d->w, d->h, 1);
	kat_tex_shapes(&t, d->seed);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_tex_bind(0, &t, GPU_TEXTURE_MODE(GPU_TEX_DISABLED), 0, 0);
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -0.75f, -0.75f, -0.25f, -0.25f, &q);
	kat_tex_bind(0, &t, 0, 0, 0);
	const float u = (d->w - 0.5f) / d->w, v = (d->h - 0.5f) / d->h;
	kat_quad_uv(&q, u, v, u, v);
	kat_draw_tc(c, 0.25f, -0.75f, 0.75f, -0.25f, &q);
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -0.5f, 0, 0.5f, 1, &q);
}

// A unit (1 or 2) with sampling state of its own, a 16x32 texture of two levels read from level 1 (minimum level 1),
// mirrored repeat in s, border in t, nearest filters. Unit 0 is on with an 8x8 texture, repeat, linear filters, another
// border and no minimum level, and the combiner takes only the unit tested
static void t_unit_params(kat_ctx* c, int p)
{
	kat_tex t0, t;
	kat_tex_alloc(c, &t0, TEX_RGBA8, 8, 8, 1);
	kat_tex_shapes(&t0, 0x4560);
	kat_tex_bind(0, &t0, GPU_TEXTURE_MAG_FILTER(GPU_LINEAR) | GPU_TEXTURE_MIN_FILTER(GPU_LINEAR) |
	                         GPU_TEXTURE_WRAP_S(GPU_REPEAT) | GPU_TEXTURE_WRAP_T(GPU_REPEAT),
	             0xFF0000FF, 0);
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 32, 2);
	kat_tex_shapes(&t, KAT_SEED(p));
	p = KAT_V(p);
	kat_tex_bind(p, &t, GPU_TEXTURE_WRAP_S(GPU_MIRRORED_REPEAT) | GPU_TEXTURE_WRAP_T(GPU_CLAMP_TO_BORDER), 0x40A0C060,
	             1 << 24);
	textured(c, 1 | (1u << p), SRC_TEX0 + p);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 2, 2);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// A format on the three units, tex0 / 3 + tex1 / 3 + tex2 / 3 with their own coordinates. Unit i uses seed + i
static void t_unit_all(kat_ctx* c, int p)
{
	for (int i = 0; i < 3; i++)
	{
		kat_tex t;
		kat_tex_alloc(c, &t, KAT_V(p), 16, 16, 1);
		kat_tex_shapes(&t, KAT_SEED(p) + i);
		kat_tex_bind(i, &t, 0, 0, 0);
	}
	kat_tex_units(7, false, false, 0);
	kat_tev(0, TEV_SRC(SRC_TEX0, SRC_CONSTANT, 0, SRC_TEX0, SRC_CONSTANT, 0), 0, TEV_FUNC(1, 1), 0x55555555, 0);
	for (u32 i = 1; i < 3; i++)
		kat_tev(i, TEV_SRC(SRC_TEX0 + i, SRC_CONSTANT, SRC_PREVIOUS, SRC_TEX0 + i, SRC_CONSTANT, SRC_PREVIOUS), 0,
		        TEV_FUNC(8, 8), 0x55555555, 0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	mirror_tc12(&q);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// On hardware, a 4-bit texture sampled together with a wider one in the same VRAM bank is corrupted
// Each unit's value goes to its own channel (red, green, blue), from the luminance or the alpha that the format has, so
// a wrong texel names its unit
enum { M4_A = KAT_TEX_BANK_A, M4_B = KAT_TEX_BANK_B, M4_F = KAT_TEX_FCRAM, M4_OFF = 0xFF };
typedef struct {
	const char* id;
	u8 fmt[3]; // M4_OFF for a unit not enabled
	u8 place[3];
	u8 size; // width and height
	u8 skew; // offset of unit 0's texture from a 128-byte boundary
	u16 seed; // of the shape textures, unit i uses seed + i
	bool healthy; // samples right on the console
} mix4_case;

static const mix4_case mix4_cases[] = {
	{ "l4_a4.aa", { TEX_L4, TEX_A4, M4_OFF }, { M4_A, M4_A }, 16, 0, 0xB400, true },
	{ "l4_rgba8.ab", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_B }, 16, 0, 0xB403, true },
	{ "l4_rgba8.af", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_F }, 16, 0, 0xB406, true },
	{ "l4_rgba8.ff", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_F, M4_F }, 16, 0, 0xB409, true },
	{ "l4_rgba8.aa", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_A }, 16, 0, 0xB412 },
	{ "l4_rgba8.bb", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_B, M4_B }, 16, 0, 0xB415 },
	{ "rgba8_l4.aa", { TEX_RGBA8, TEX_L4, M4_OFF }, { M4_A, M4_A }, 16, 0, 0xB418 },
	{ "l4_l8.aa", { TEX_L4, TEX_L8, M4_OFF }, { M4_A, M4_A }, 16, 0, 0xB41B },
	{ "l4_la4.aa", { TEX_L4, TEX_LA4, M4_OFF }, { M4_A, M4_A }, 16, 0, 0xB41E },
	{ "la4_l4.aa", { TEX_LA4, TEX_L4, M4_OFF }, { M4_A, M4_A }, 16, 0, 0xB421 },
	{ "la4_l4_a4.aba", { TEX_LA4, TEX_L4, TEX_A4 }, { M4_A, M4_B, M4_A }, 16, 0, 0xB40C },
	{ "la4_l4_a4.aaa", { TEX_LA4, TEX_L4, TEX_A4 }, { M4_A, M4_A, M4_A }, 16, 0, 0xB424 },
	{ "l4_la4_a4.aaa", { TEX_L4, TEX_LA4, TEX_A4 }, { M4_A, M4_A, M4_A }, 16, 0, 0xB427 },
	{ "la4_a4_l4.aaa", { TEX_LA4, TEX_A4, TEX_L4 }, { M4_A, M4_A, M4_A }, 16, 0, 0xB433 },
	{ "l4_a4_la4.aaa", { TEX_L4, TEX_A4, TEX_LA4 }, { M4_A, M4_A, M4_A }, 16, 0, 0xB436 },
	{ "a4_la4_l4.aaa", { TEX_A4, TEX_LA4, TEX_L4 }, { M4_A, M4_A, M4_A }, 16, 0, 0xB439 },
	{ "a4_l4_la4.aaa", { TEX_A4, TEX_L4, TEX_LA4 }, { M4_A, M4_A, M4_A }, 16, 0, 0xB43C },
	{ "l4_rgba8_8x8.s0", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_A }, 8, 0, 0xB40F },
	{ "l4_rgba8_8x8.s16", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_A }, 8, 16, 0xB42A },
	{ "l4_rgba8_8x8.s32", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_A }, 8, 32, 0xB42D },
	{ "l4_rgba8_8x8.s48", { TEX_L4, TEX_RGBA8, M4_OFF }, { M4_A, M4_A }, 8, 48, 0xB430 },
};

static void t_mix4(kat_ctx* c, int p)
{
	const mix4_case* k = &mix4_cases[p];
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	static const u32 channel[3] = { 0xFF0000FF, 0xFF00FF00, 0xFFFF0000 };
	u32 units = 0;
	for (int i = 0; i < 3; i++)
	{
		if (k->fmt[i] == M4_OFF)
		{
			kat_tev(i, TEV_SRC(SRC_PREVIOUS, 0, 0, SRC_PREVIOUS, 0, 0), 0, 0, 0, 0);
			continue;
		}
		kat_tex t;
		kat_tex_place(c, k->place[i], i == 0 ? k->skew : 0);
		kat_tex_alloc(c, &t, k->fmt[i], k->size, k->size, 1);
		kat_tex_shapes(&t, k->seed + i);
		kat_tex_bind(i, &t, 0, 0, 0);
		units |= 1u << i;
		// Alpha of A4, red of the others, times this unit's channel, plus the previous stage
		const u32 op = k->fmt[i] == TEX_A4 ? 2 : 4;
		const u32 src = SRC_TEX0 + i;
		kat_tev(i, TEV_SRC(src, SRC_CONSTANT, i ? SRC_PREVIOUS : SRC_CONSTANT, SRC_CONSTANT, 0, 0),
		        TEV_OPS(op, 0, 0, 0, 0, 0), TEV_FUNC(i ? 8 : 1, 0), channel[i], 0);
	}
	kat_tex_place(c, KAT_TEX_BANK_A, 0);
	kat_tex_units(units, false, false, 0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// The level of detail calculation off (REG_TEXUNIT_LOD_ENABLE 0). According to 3dbrew it is then level 0 without the
// bias, the min level still applies and the filter is always the magnification one. p 0 as tex.filter.min_linear, 1 as
// mip_level2, 2 as mip_min_level, 3 as mip_bias
static void t_lod_off(kat_ctx* c, int p)
{
	static const int as[4] = { F_MIN_LINEAR, F_MIP_LEVEL2, F_MIP_MIN_LEVEL, F_MIP_BIAS };
	reg(REG_TEXUNIT_LOD_ENABLE, 0);
	t_filter(c, as[p]);
}

// Sizes the sampler does not support, on the data of a 128x128 RGBA8 texture, which is larger than each of them
typedef struct { const char* name; u16 w, h; } size_case;
static const size_case SIZES[] = {
	{ "w0", 0, 16 },         { "h0", 16, 0 },       { "w12", 12, 16 },       { "h12", 16, 12 },
	{ "w24_h24", 24, 24 },   { "w4_h4", 4, 4 },     { "w1536", 1536, 8 },    { "h1536", 8, 1536 },
};
static void t_size(kat_ctx* c, int p)
{
	const size_case* s = &SIZES[p];
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 128, 128, 1);
	kat_tex_shapes(&t, 0x3E0);
	kat_tex_bind(0, &t, 0, 0, 0);
	reg(GPUREG_TEXUNIT0_DIM, s->h | ((u32)s->w << 16));
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	// A texel per pixel on the sides over 1024, from the texture's end
	kat_quad_uv(&q, s->w > 1024 ? 1 - 32.0f / s->w : 0, s->h > 1024 ? 1 - 32.0f / s->h : 0, 1, 1);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// Quads of 32, 16, 8 and 4 pixels, levels 1 to 4 of a 64x64 texture whose levels have a colour each. p 0 limits the
// levels to 1-3, 1 has the minimum 3 above the maximum 1
static void t_level_limits(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 64, 64, 7);
	kat_tex_pattern(&t, solid_level, NULL);
	kat_tex_bind(0, &t, 0, 0, 0);
	reg(GPUREG_TEXUNIT0_LOD, p ? (1 << 16) | (3 << 24) : (3 << 16) | (1 << 24));
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -1, -1, 0, 1, &q);
	kat_draw_tc(c, 0, -1, 0.5f, 0, &q);
	kat_draw_tc(c, 0.5f, -1, 0.75f, -0.5f, &q);
	kat_draw_tc(c, 0.75f, -1, 0.875f, -0.75f, &q);
}

// Rectangular textures, one texel per pixel. The case is 0 for 32x8 repeated four times on t and 1 for 8x32 mirrored
// four times on s
static void t_dim(kat_ctx* c, int p)
{
	const u32 seed = KAT_SEED(p);
	p = KAT_V(p);
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, p ? 8 : 32, p ? 32 : 8, 1);
	kat_tex_shapes(&t, seed);
	const u32 wrap = p ? GPU_MIRRORED_REPEAT : GPU_REPEAT;
	kat_tex_bind(0, &t, GPU_TEXTURE_WRAP_S(wrap) | GPU_TEXTURE_WRAP_T(wrap), 0, 0);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, p ? 4 : 1, p ? 1 : 4);
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

// Mipmap levels of each texel size, from a 32x32 shape texture with three levels drawn at levels 1 (16x16 pixels) and 2
// (8x8 pixels) with nearest filters
static void t_mip_format(kat_ctx* c, int p)
{
	kat_tex t;
	kat_tex_alloc(c, &t, KAT_V(p), 32, 32, 3);
	kat_tex_shapes(&t, KAT_SEED(p));
	kat_tex_bind(0, &t, GPU_TEXTURE_MIP_FILTER(GPU_NEAREST), 0, 0);
	textured(c, 1, SRC_TEX0);
	kat_quad_tc q;
	kat_quad_uv(&q, 0, 0, 1, 1);
	kat_draw_tc(c, -1, -1, 0, 0, &q);
	kat_draw_tc(c, 0.25f, 0.25f, 0.75f, 0.75f, &q);
}

// A colour cube map with two levels per face, the second sampled through the min level
static void t_cube_mip(kat_ctx* c, int p)
{
	(void)p;
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 48, 32, KAT_CLEAR, 0);
	kat_tex faces[6];
	for (int i = 0; i < 6; i++)
	{
		kat_tex_alloc(c, &faces[i], TEX_RGBA8, 16, 16, 2);
		kat_tex_shapes(&faces[i], 0x9A0 + i);
	}
	kat_tex_bind_cube(faces, GPU_TEXTURE_MODE(GPU_TEX_CUBE_MAP) | GPU_TEXTURE_MIP_FILTER(GPU_NEAREST), 0, 1 << 24);
	textured(c, 1, SRC_TEX0);
	static const int axis[6][3] = { { 0, 1, 2 }, { 0, 1, 2 }, { 1, 0, 2 }, { 1, 0, 2 }, { 2, 0, 1 }, { 2, 0, 1 } };
	for (int f = 0; f < 6; f++)
	{
		kat_quad_tc q;
		kat_quad_uv(&q, 0, 0, 0, 0);
		static const float a[4] = { -0.9f, 0.9f, 0.9f, -0.9f }, b[4] = { -0.9f, -0.9f, 0.9f, 0.9f };
		for (int k = 0; k < 4; k++)
		{
			float d[3];
			d[axis[f][0]] = f & 1 ? -1.0f : 1.0f;
			d[axis[f][1]] = a[k];
			d[axis[f][2]] = b[k];
			q.tc0[k][0] = d[0];
			q.tc0[k][1] = d[1];
			q.tc0[k][3] = d[2];
		}
		const float x0 = -1.0f + (f % 3) * (2.0f / 3), y0 = -1.0f + (f / 3);
		kat_draw_tc(c, x0, y0, x0 + 2.0f / 3, y0 + 1.0f, &q);
	}
}

// Render to texture. A 32x32 colour (or depth) buffer in the texture pool is drawn, then sampled in the same list
static const u32 RT_SIZE[5] = { 2, 1, 0, 0, 0 }; // COLORBUFFER_FORMAT pixel size codes, RGBA8 to RGBA4
static const float RT_CORNERS[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 0.5f }, { 0, 0, 1, 1 }, { 1, 1, 1, 0 } };
static void rt_bind(kat_ctx* c, const kat_tex* color, u32 color_fmt, const kat_tex* depth)
{
	(void)c;
	const u32 dim = 0x01000000 | (31 << 12) | 32;
	reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	reg(GPUREG_COLORBUFFER_LOC, gpu_pa(color->data) >> 3);
	reg(GPUREG_DEPTHBUFFER_LOC, depth ? gpu_pa(depth->data) >> 3 : 0);
	reg(GPUREG_FRAMEBUFFER_DIM, dim);
	reg(GPUREG_RENDERBUF_DIM, dim);
	reg(GPUREG_COLORBUFFER_FORMAT, RT_SIZE[color_fmt] | (color_fmt << 16));
	reg(GPUREG_DEPTHBUFFER_FORMAT, depth ? KAT_D24S8 : 0);
	reg(GPUREG_DEPTHBUFFER_READ, depth ? 3 : 0);
	reg(GPUREG_DEPTHBUFFER_WRITE, depth ? 3 : 0);
}

// Four quadrants of colours that every 16-bit format keeps exactly, at depths away from byte boundaries
static void rt_quadrants(kat_ctx* c)
{
	static const float cols[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 0 }, { 0, 0, 1, 1 }, { 1, 1, 0, 0 } };
	static const float z[4] = { -0.15f, -0.3f, -0.6f, -0.85f };
	for (int q = 0; q < 4; q++)
	{
		const float x0 = q & 1 ? 0 : -1, y0 = q & 2 ? 0 : -1;
		kat_quad(c, x0, y0, x0 + 1, y0 + 1, z[q], cols[q]);
	}
}

// p 0-4 a gradient rendered in RGBA8, RGB8, RGB5A1, RGB565 or RGBA4 and sampled in the same format, 5 RGB565 quadrants
// sampled as LA8, 6 D24S8 quadrants sampled as RGBA8, 7 as 0 without a framebuffer flush before the sampling, 8 the
// texture sampled once before it is rendered, then again without clearing the texture cache
enum { RT_LA8 = 5, RT_DEPTH, RT_NO_FLUSH, RT_STALE, RT_COUNT };
static void t_rtt(kat_ctx* c, int p)
{
	static const u32 tex_of[5] = { TEX_RGBA8, TEX_RGB8, TEX_RGB5A1, TEX_RGB565, TEX_RGBA4 };
	const u32 fb_fmt = p < 5 ? (u32)p : p == RT_LA8 ? KAT_RGB565 : KAT_RGBA8;
	kat_tex color, depth;
	kat_tex_alloc(c, &color, tex_of[fb_fmt], 32, 32, 1);
	if (p == RT_DEPTH)
		kat_tex_alloc(c, &depth, TEX_RGBA8, 32, 32, 1);
	if (p == RT_STALE)
	{
		kat_tex_bind(0, &color, 0, 0, 0);
		textured(c, 1, SRC_TEX0);
		kat_quad(c, -1, -1, 1, 1, -0.5f, WHITE);
		kat_tex_units(0, false, false, 0);
		kat_tev_replace(SRC_PRIMARY);
	}
	rt_bind(c, &color, fb_fmt, p == RT_DEPTH ? &depth : NULL);
	if (p == RT_DEPTH)
		reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0x1F << 8));
	if (p == RT_LA8 || p == RT_DEPTH)
		rt_quadrants(c);
	else
		kat_quad4(c, -1, -1, 1, 1, -0.5f, RT_CORNERS);
	if (p != RT_NO_FLUSH)
		reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
	reg(GPUREG_DEPTH_COLOR_MASK, (GPU_ALWAYS << 4) | (0xF << 8));
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	kat_tex sample = p == RT_DEPTH ? depth : color;
	if (p == RT_LA8)
		sample.fmt = TEX_LA8;
	kat_tex_bind(0, &sample, 0, 0, 0);
	if (p == RT_STALE)
		regm(GPUREG_TEXUNIT_CONFIG, 0xB, 1 | BIT(12));
	else
		textured(c, 1, SRC_TEX0);
	kat_tev_replace(SRC_TEX0);
	kat_quad(c, -1, -1, 1, 1, -0.5f, WHITE);
}

void kat_register_tex(void)
{
	char id[KAT_ID_LEN];
	for (int u = 0; u < 3; u++)
	{
		for (int i = 0; i < TEX_FORMATS; i++)
		{
			snprintf(id, sizeof(id), "tex.format.unit%d.%s", u, FORMATS[i].name);
			const u32 seed = u == 0 ? FORMATS[i].unit0 : u == 1 ? FORMATS[i].unit1 : FORMATS[i].unit2;
			kat_add(id, t_format, KAT_P(u * 16 + FORMATS[i].fmt, seed));
		}
		for (int i = TEX_FORMATS; i < 16; i++)
		{
			snprintf(id, sizeof(id), "tex.format.unit%d.mode%d", u, i);
			kat_add(id, t_format_mode, u * 16 + i);
		}
	}
	static const u8 flags[5] = { 0, 1, 3, 4 | 2, 4 | 3 };
	for (int i = 0; i < 5; i++)
	{
		const int v = flags[i] & 3;
		const bool rgba8 = flags[i] & 4;
		snprintf(id, sizeof(id), "tex.etc1_flag.%s_%d", rgba8 ? "rgba8" : "etc1", v);
		kat_add(id, t_etc1_flag, flags[i]);
	}

	static const char* units[3] = { "coord.unit1", "coord.unit2", "coord.unit2_from_tc1" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "tex.unit.%s", units[i]);
		kat_add(id, t_units, i);
	}
	for (u32 i = 0; i < sizeof(DISABLED) / sizeof(DISABLED[0]); i++)
	{
		snprintf(id, sizeof(id), "tex.unit.disabled.%s", DISABLED[i].name);
		kat_add(id, t_disabled, i);
	}
	for (int i = 0; i < TEX_FORMATS; i++)
	{
		snprintf(id, sizeof(id), "tex.unit.all.%s", FORMATS[i].name);
		kat_add(id, t_unit_all, KAT_P(FORMATS[i].fmt, FORMATS[i].all));
	}
	kat_add("tex.unit.params.1", t_unit_params, KAT_P(1, 0x4561));
	kat_add("tex.unit.params.2", t_unit_params, KAT_P(2, 0x4562));
	// The setups that avoid the corruption are tex.mix4.safe
	for (int i = 0; i < (int)(sizeof(mix4_cases) / sizeof(mix4_cases[0])); i++)
	{
		snprintf(id, sizeof(id), "tex.mix4.%s.%s", mix4_cases[i].healthy ? "safe" : "corrupt", mix4_cases[i].id);
		kat_add(id, t_mix4, i);
	}

	static const char* wraps[8] = { "clamp_edge", "clamp_border", "repeat", "mirror", "mode4", "mode5", "mode6", "mode7" };
	for (int ws = 0; ws < 8; ws++)
		for (int wt = 0; wt < 8; wt++)
		{
			snprintf(id, sizeof(id), "tex.wrap.s_%s.t_%s", wraps[ws], wraps[wt]);
			kat_add(id, t_wrap, ws | (wt << 3));
		}
	kat_add("tex.wrap.wide_repeat", t_dim, KAT_P(0, 0xD13));
	kat_add("tex.wrap.tall_mirror", t_dim, KAT_P(1, 0xE61));
	for (int i = 0; i < TEX_FORMATS; i++)
	{
		snprintf(id, sizeof(id), "tex.border.%s", FORMATS[i].name);
		kat_add(id, t_border, KAT_P(FORMATS[i].fmt, FORMATS[i].border));
	}

	static const char* filters[F_COUNT] = { "mag_linear", "min_linear", "mag_linear_repeat", "mip_level1",
	                                        "mip_level2", "mip_linear", "mip_bias", "mip_negative_bias",
	                                        "mip_min_level", "mip_max_level", "mip_trilinear" };
	for (int i = 0; i < F_COUNT; i++)
	{
		snprintf(id, sizeof(id), "tex.filter.%s", filters[i]);
		kat_add(id, t_filter, i);
	}
	static const char* lod_off[4] = { "min_linear", "mip_level2", "min_level", "bias" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "tex.lod_off.%s", lod_off[i]);
		kat_add(id, t_lod_off, i);
	}
	for (int i = 0; i < TEX_FORMATS; i++)
	{
		if (!FORMATS[i].mip)
			continue;
		snprintf(id, sizeof(id), "tex.mip_format.%s", FORMATS[i].name);
		kat_add(id, t_mip_format, KAT_P(FORMATS[i].fmt, FORMATS[i].mip));
	}

	for (u32 i = 0; i < sizeof(SIZES) / sizeof(SIZES[0]); i++)
	{
		snprintf(id, sizeof(id), "tex.size.%s", SIZES[i].name);
		kat_add(id, t_size, i);
	}
	kat_add("tex.level_limits.ordered", t_level_limits, 0);
	kat_add("tex.level_limits.reversed", t_level_limits, 1);
	kat_add("tex.cube.faces", t_cube, 0);
	kat_add("tex.cube.shadow", t_cube, 1);
	kat_add("tex.cube.shadow_faces", t_cube, 2);
	kat_add("tex.cube.shadow_linear", t_cube, 3);
	kat_add("tex.cube.mip_min_level", t_cube_mip, 0);
	kat_add("tex.shadow2d.orthographic", t_shadow, 0);
	kat_add("tex.shadow2d.bias", t_shadow, 1);
	kat_add("tex.shadow2d.perspective", t_shadow, 2);
	kat_add("tex.shadow2d.linear", t_shadow, 3);
	kat_add("tex.projection", t_projection, 0);
	for (int i = 6; i < 8; i++)
	{
		snprintf(id, sizeof(id), "tex.type.mode%d", i);
		kat_add(id, t_type, i);
	}
	static const char* rtt[RT_COUNT] = { "rgba8", "rgb8", "rgb5a1", "rgb565", "rgba4", "rgb565_as_la8",
		                                 "d24s8_as_rgba8", "no_flush", "stale_cache" };
	for (int i = 0; i < RT_COUNT; i++)
	{
		snprintf(id, sizeof(id), "tex.rtt.%s", rtt[i]);
		kat_add(id, t_rtt, i);
	}
}
