// Stress mode. A combination draws a shape destination, then 1-4 quads through a generated vertex shader, output
// map and attribute layout, with shape textures, procedural texture, lighting, combiners, fog and fragment
// operations. Combination k of a seed depends on the seed and k only. Each one is drawn twice, in its batch and
// again after the rest of the batch and a few frames. Both images go to the dump as stress.<k> and stress.<k>.r
// and the second is compared with the first. Comparing with another renderer is done offline (analyse.py diff).
//
// The features stay in ranges where the renderers agree, so that a failure is new. Quads are axis aligned on pixel
// edges, texture coordinates are positive and never sample a texel edge, filters are nearest, wrap modes 0-3 and no
// border on RGB8 and RGB565, no stage 0 previous, no min/max blending, no D24, smooth LUTs, each texture unit in its
// own memory, a gap before indexed draws (CONTRIBUTING.md, Stress mode)
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "io.h"
#include "kat.h"
#include "ui.h"
#include "vsasm.h"

#define SIZE 32
#define MAX_QUADS 4
#define MAX_VERTS (6 * MAX_QUADS)
#define MAX_BATCH 32

typedef struct {
	u32 s;
} rng_t;

static u32 rnd(rng_t* r)
{
	return kat_rand(&r->s);
}
static u32 below(rng_t* r, u32 n)
{
	return rnd(r) % n;
}
static bool chance(rng_t* r, u32 percent)
{
	return below(r, 100) < percent;
}
static float frand(rng_t* r, float lo, float hi)
{
	return lo + (hi - lo) * (rnd(r) & 0xFFFF) / 65535.0f;
}
static void shuffle(rng_t* r, u32* v, u32 n)
{
	for (u32 i = n; i > 1; i--)
	{
		const u32 j = below(r, i), t = v[i - 1];
		v[i - 1] = v[j];
		v[j] = t;
	}
}

static bool verbose; // with only=K the description lists every register value of the combiners
static const kat_stress_cfg* dbg;
static bool off(char feature)
{
	return strchr(dbg->disable, feature) != NULL;
}
static char* desc_at;
static size_t desc_left;
static void note(const char* fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	const int n = vsnprintf(desc_at, desc_left, fmt, ap);
	va_end(ap);
	if (n > 0 && (size_t)n < desc_left)
	{
		desc_at += n;
		desc_left -= n;
	}
}

// State of the combination being built, with what is enabled and the error bound of the colour so far in 8-bit units
typedef struct {
	u32 color_fmt, depth_fmt;
	u32 units;
	bool proctex, lighting;
	u32 prim_err, light_err;
	u32 err, pixels;
} combo_t;

// The destination, a shape texture over the whole target drawn with the standard program
static void destination(kat_ctx* c, rng_t* r)
{
	kat_program(c, PROG_PASS);
	kat_std_attribs();
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, rnd(r));
	kat_tex_bind(0, &t, 0, 0, 0);
	kat_tex_units(1, false, false, 0);
	kat_tev_replace(SRC_TEX0);
	static const float white[4] = { 1, 1, 1, 1 };
	kat_quad(c, -1, -1, 1, 1, -0.99f, white);
}

static void textures(kat_ctx* c, rng_t* r, combo_t* m)
{
	static const u32 sizes[3] = { 8, 16, 32 };
	m->units = below(r, 8);
	const bool tex2_coord1 = chance(r, 30);
	m->proctex = chance(r, 30);
	const u32 pt_coord = below(r, 3);
	for (u32 u = 0; u < 3; u++)
	{
		if (!(m->units & BIT(u)))
			continue;
		kat_tex t;
		const u32 fmt = below(r, TEX_FORMATS), w = sizes[below(r, 3)], h = sizes[below(r, 3)];
		u32 ws = below(r, 4), wt = below(r, 4);
		// OpenGL samples the border of formats without alpha with alpha 1 (tex.border.*)
		if (fmt == TEX_RGB8 || fmt == TEX_RGB565)
		{
			ws = ws == GPU_CLAMP_TO_BORDER ? GPU_CLAMP_TO_EDGE : ws;
			wt = wt == GPU_CLAMP_TO_BORDER ? GPU_CLAMP_TO_EDGE : wt;
		}
		// Each unit in its own memory. On hardware a 4-bit texture sharing a VRAM bank with another one corrupts
		// sampling until a GPU reset, and hangs it with RGBA8 (tex.mix4.corrupt.*)
		kat_tex_place(c, u, 0);
		kat_tex_alloc(c, &t, fmt, w, h, 1);
		kat_tex_shapes(&t, rnd(r));
		kat_tex_bind(u, &t, (ws << 12) | (wt << 8), rnd(r), 0);
		note(" tex%lu=%lu:%lux%lu:w%lu%lu", (unsigned long)u, (unsigned long)fmt, (unsigned long)w,
		     (unsigned long)h, (unsigned long)ws, (unsigned long)wt);
	}
	if (tex2_coord1)
		note(" tex2c1");
	kat_tex_units(m->units, tex2_coord1, m->proctex, pt_coord);
	if (!m->proctex)
		return;

	const u32 uc = below(r, 5), vc = below(r, 5), rgb = below(r, 10), alpha = below(r, 10);
	const bool separate = chance(r, 50), noise = chance(r, 40);
	const u32 us = below(r, 3), vs = below(r, 3);
	reg(REG_PROCTEX0, uc | (vc << 3) | (rgb << 6) | (alpha << 10) | (separate << 14) | (noise << 15) | (us << 16) |
	                      (vs << 18));
	reg(0x0A9, (0x100 + below(r, 0x700)) | (f32tof16(frand(r, 0, 1)) << 16));
	reg(0x0AA, (0x100 + below(r, 0x700)) | (f32tof16(frand(r, 0, 1)) << 16));
	reg(0x0AB, f32tof16(frand(r, 0.1f, 0.7f)) | (f32tof16(frand(r, 0.1f, 0.7f)) << 16));
	const u32 filter = below(r, 6), width = 16u << below(r, 4), offset = below(r, 257 - width);
	reg(0x0AC, filter | (width << 11));
	reg(REG_PROCTEX5, offset);
	kat_proctex_tables();
	note(" pt=c%lu:%lu%lu:%lu%lu%s%s:s%lu%lu:f%lu:%lu+%lu", (unsigned long)pt_coord, (unsigned long)uc,
	     (unsigned long)vc, (unsigned long)rgb, (unsigned long)alpha, separate ? ":sep" : "", noise ? ":noise" : "",
	     (unsigned long)us, (unsigned long)vs, (unsigned long)filter, (unsigned long)offset, (unsigned long)width);
}

enum { LUT_D0 = 0, LUT_D1 = 1, LUT_FR = 3, LUT_RB = 4, LUT_RG = 5, LUT_RR = 6, LUT_SP = 8, LUT_DA = 16 };

static u32 col10(rng_t* r, u32 max)
{
	return (below(r, max + 1) << 20) | (below(r, max + 1) << 10) | below(r, max + 1);
}

static void lighting(rng_t* r, combo_t* m)
{
	m->lighting = chance(r, 35);
	if (!m->lighting)
		return;
	static const u32 configs[8] = { 0, 1, 2, 3, 4, 5, 6, 8 };
	static const u32 scales[4] = { 0, 1, 6, 7 }; // 1x, 2x, 0.25x, 0.5x
	static const struct { u32 type, field, off_bit; } luts[6] = {
		// Disable bits as on hardware (16 + the LUT's number, RB 20 and RR 22), see t_light.c
		{ LUT_D0, 0, 16 }, { LUT_D1, 1, 17 }, { LUT_FR, 3, 19 }, { LUT_RB, 4, 20 }, { LUT_RG, 5, 21 },
		{ LUT_RR, 6, 22 },
	};
	const u32 n = 1 + below(r, 3), config = configs[below(r, 8)];
	u32 config0 = (4 << 8) | (config << 4) | BIT(31) | (below(r, 4) << 2) | (chance(r, 20) ? BIT(27) : 0);
	// Bit 18 set as citro3d does, see t_light.c
	u32 config1 = (0x7Fu << 16) | (0xFFu << 8) | (0xFFu << 24) | 0xFF;
	u32 abs_off = 0x2222222, select = 0, scale = 0, uploaded = 0;
	note(" light=%lu:c%lu:", (unsigned long)n, (unsigned long)config);
	for (int i = 0; i < 6; i++)
	{
		if (!chance(r, 50))
			continue;
		const u32 f = luts[i].field, in = below(r, 6), sc = scales[below(r, 4)];
		const bool abs = chance(r, 50);
		config1 &= ~BIT(luts[i].off_bit);
		if (abs)
			abs_off &= ~(2u << (4 * f));
		select |= in << (4 * f);
		scale |= sc << (4 * f);
		kat_light_smooth_lut(luts[i].type, below(r, 8), abs);
		uploaded |= BIT(i);
		note("%lu%s%lu,", (unsigned long)luts[i].type, abs ? "a" : "", (unsigned long)in);
	}
	// On hardware, configurations 0, 1, 2 and 6 read the RR table for green and blue with the RG and RB enables, also
	// with RR disabled. A reflection table that is not enabled would hold what an earlier draw left
	for (int i = 3; i < 6 && uploaded >> 3; i++)
		if (!(uploaded & BIT(i)))
			kat_light_smooth_lut(luts[i].type, 0, false);
	const u32 spot_in = below(r, 6);
	const bool spot_abs = chance(r, 50);
	if (spot_abs)
		abs_off &= ~(2u << 8);
	select |= spot_in << 8;
	scale |= scales[below(r, 4)] << 8;
	for (u32 l = 0; l < n; l++)
	{
		const u32 b = GPUREG_LIGHT0_SPECULAR0 + 0x10 * l;
		reg(b + 0, col10(r, 160));
		reg(b + 1, col10(r, 160));
		reg(b + 2, col10(r, 255));
		reg(b + 3, col10(r, 60));
		const bool directional = chance(r, 50);
		reg(b + 4, f32tof16(frand(r, -1, 1)) | (f32tof16(frand(r, -1, 1)) << 16));
		reg(b + 5, f32tof16(frand(r, 0.2f, 1.5f)));
		float sx = frand(r, -0.5f, 0.5f), sy = frand(r, -0.5f, 0.5f), sz = -frand(r, 0.5f, 1);
		const float len = sqrtf(sx * sx + sy * sy + sz * sz);
		sx /= len, sy /= len, sz /= len;
		reg(b + 6, ((u32)(s32)(sx * 2047) & 0x1FFF) | (((u32)(s32)(sy * 2047) & 0x1FFF) << 16));
		reg(b + 7, (u32)(s32)(sz * 2047) & 0x1FFF);
		const bool two_sided = chance(r, 30), geo0 = chance(r, 30), geo1 = chance(r, 30);
		reg(b + 9, directional | (two_sided << 1) | (geo0 << 2) | (geo1 << 3));
		reg(b + 10, f32tof20(frand(r, 0, 0.5f)));
		reg(b + 11, f32tof20(frand(r, 0.1f, 1)));
		note("%s", directional ? "d" : "p");
		if (chance(r, 40))
		{
			config1 &= ~BIT(8 + l);
			kat_light_smooth_lut(LUT_SP + l, below(r, 8), spot_abs);
			note("s");
		}
		if (chance(r, 40))
		{
			const u32 user = below(r, 8);
			// On hardware, configuration 8 computes no distance and uses the one an earlier draw left
			if (config != 8)
			{
				config1 &= ~BIT(24 + l);
				kat_light_smooth_lut(LUT_DA + l, user, true);
				note("a");
			}
		}
	}
	reg(GPUREG_LIGHTING_ENABLE0, 1);
	reg(GPUREG_LIGHTING_ENABLE1, 0);
	reg(GPUREG_LIGHTING_AMBIENT, col10(r, 40));
	reg(GPUREG_LIGHTING_NUM_LIGHTS, n - 1);
	reg(GPUREG_LIGHTING_CONFIG0, config0);
	reg(GPUREG_LIGHTING_CONFIG1, config1);
	reg(GPUREG_LIGHTING_LUTINPUT_ABS, abs_off);
	reg(GPUREG_LIGHTING_LUTINPUT_SELECT, select);
	reg(GPUREG_LIGHTING_LUTINPUT_SCALE, scale);
	reg(GPUREG_LIGHTING_LIGHT_PERMUTATION, 0x76543210);
	m->light_err = 2 + 2 * n;
}

// Combiners and fog. The error of a stage is the sum of the errors of the sources its operation reads, plus its
// own rounding, times its scale
static const u32 RGB_OPERANDS[10] = { 0, 1, 2, 3, 4, 5, 8, 9, 12, 13 };
static const u32 ALPHA_FUNCS[8] = { 0, 1, 2, 3, 4, 5, 8, 9 };
static const u32 FUNC_SOURCES[10] = { 1, 2, 2, 2, 3, 2, 2, 2, 3, 3 };

typedef struct {
	u32 src, operands, funcs, color, scales;
} stage_t;

static u32 chain(rng_t* r, const combo_t* m, u32 n, stage_t* st, u32* update)
{
	u32 prev = 0, buffer = 0, scaled = 0;
	*update = 0;
	for (u32 i = 0; i < n; i++)
	{
		u32 srcs[12], errs[12], k = 0;
		srcs[k] = SRC_PRIMARY, errs[k++] = m->prim_err;
		srcs[k] = SRC_CONSTANT, errs[k++] = 0;
		srcs[k] = SRC_BUFFER, errs[k++] = buffer;
		for (u32 u = 0; u < 3; u++)
			if (m->units & BIT(u))
				srcs[k] = SRC_TEX0 + u, errs[k++] = 0;
		if (m->proctex)
			srcs[k] = SRC_TEX3, errs[k++] = 8;
		if (m->lighting)
		{
			srcs[k] = SRC_FRAG_PRIMARY, errs[k++] = m->light_err;
			srcs[k] = SRC_FRAG_SECONDARY, errs[k++] = m->light_err;
		}
		if (i > 0)
			srcs[k] = SRC_PREVIOUS, errs[k++] = prev;

		const u32 fr = below(r, 10), fa = ALPHA_FUNCS[below(r, 8)];
		u32 s[6], e[6];
		for (int j = 0; j < 6; j++)
		{
			const u32 pick = below(r, k);
			s[j] = srcs[pick], e[j] = errs[pick];
		}
		// On hardware slot 3 of a later stage reads previous when slots 1 and 2 both select a source below 8
		// (tev.slot3.*), so previous goes to slot 1 there
		if (i > 0 && (fr == 4 || fr == 8 || fr == 9) && s[0] < 8 && s[1] < 8 && s[2] < 8)
			s[0] = SRC_PREVIOUS, e[0] = prev;
		if (i > 0 && (fa == 4 || fa == 8 || fa == 9) && s[3] < 8 && s[4] < 8 && s[5] < 8)
			s[3] = SRC_PREVIOUS, e[3] = prev;
		u32 rs = 0, as = 0;
		if (scaled < 1 && chance(r, 15))
		{
			rs = 1 + below(r, 2), as = below(r, 3);
			scaled++;
		}
		u32 er = fr == 0 ? 0 : fr == 6 || fr == 7 ? 3 : 2, ea = fa == 0 ? 0 : 2;
		for (u32 j = 0; j < FUNC_SOURCES[fr]; j++)
			er += e[j];
		for (u32 j = 0; j < FUNC_SOURCES[fa]; j++)
			ea += e[3 + j];
		er <<= rs, ea <<= as;
		prev = er > ea ? er : ea;
		st[i].src = TEV_SRC(s[0], s[1], s[2], s[3], s[4], s[5]);
		st[i].operands = TEV_OPS(RGB_OPERANDS[below(r, 10)], RGB_OPERANDS[below(r, 10)],
		                         RGB_OPERANDS[below(r, 10)], below(r, 8), below(r, 8), below(r, 8));
		st[i].funcs = TEV_FUNC(fr, fa);
		st[i].color = rnd(r);
		st[i].scales = rs | (as << 16);
		if (i < 4 && chance(r, 40))
		{
			*update |= BIT(8 + i) | (chance(r, 50) ? BIT(12 + i) : 0);
			if (prev > buffer)
				buffer = prev;
		}
	}
	return prev;
}

static void combiners(rng_t* r, combo_t* m)
{
	stage_t st[6];
	u32 n = 0, update = 0, err = 0;
	for (int tries = 0; tries < 20; tries++)
	{
		n = 1 + below(r, 6);
		err = chain(r, m, n, st, &update);
		if (err <= 40)
			break;
	}
	if (err > 40)
	{
		n = 1;
		update = 0;
		err = 0;
		st[0] = (stage_t){ TEV_SRC(SRC_CONSTANT, 0, 0, SRC_CONSTANT, 0, 0), 0, 0, rnd(r), 0 };
	}
	for (u32 i = 0; i < n; i++)
	{
		// On hardware DOT3_RGBA gives another alpha unless the alpha operation is DOT3_RGBA too (tev.dot3.*)
		if ((st[i].funcs & 0xF) == 7)
			st[i].funcs = (st[i].funcs & ~0xF0000u) | (7u << 16);
		if (off('x'))
			st[i].scales = 0;
	}
	for (u32 i = 0; i < n && (!dbg->stages || i < dbg->stages); i++)
	{
		if (dbg->probe_operand && dbg->stages && i == dbg->stages - 1)
		{
			const u32 k = 4 * (dbg->probe_operand - 1);
			const u32 rs = (st[i].src >> k) & 0xF, as = (st[i].src >> (16 + k)) & 0xF;
			const u32 ro = (st[i].operands >> k) & 0xF, ao = (st[i].operands >> (12 + k)) & 0x7;
			kat_tev(i, TEV_SRC(rs, 0, 0, as, 0, 0), ro | (ao << 12), 0, st[i].color, 0);
			continue;
		}
		if (dbg->probe_source >= 0 && dbg->stages && i == dbg->stages - 1)
		{
			const u32 p = (u32)dbg->probe_source;
			kat_tev(i, TEV_SRC(p, 0, 0, p, 0, 0), 0, 0, st[i].color, 0);
			continue;
		}
		kat_tev(i, st[i].src, st[i].operands, st[i].funcs, st[i].color, st[i].scales);
	}
	note(" tev=%lu", (unsigned long)n);
	if (verbose)
		for (u32 i = 0; i < n; i++)
			note("[%08lx %06lx %05lx %08lx %05lx]", (unsigned long)st[i].src, (unsigned long)st[i].operands,
			     (unsigned long)st[i].funcs, (unsigned long)st[i].color, (unsigned long)st[i].scales);
	m->err = err;

	const bool fog = chance(r, 25), flip = chance(r, 50);
	const u32 buffer_color = rnd(r);
	reg(GPUREG_TEXENV_UPDATE_BUFFER, (fog && !off('f') ? 5 : 0) | update | ((u32)flip << 16));
	reg(GPUREG_TEXENV_BUFFER_COLOR, buffer_color);
	if (verbose)
		note(" update=%lx buffer=%08lx", (unsigned long)update, (unsigned long)buffer_color);
	if (fog)
	{
		reg(GPUREG_FOG_COLOR, rnd(r) & 0xFFFFFF);
		kat_fog_smooth_lut();
		m->err += 2;
		note(" fog%s", flip ? "f" : "");
	}
}

static void fragment_ops(rng_t* r, combo_t* m)
{
	if (m->err == 0 && chance(r, 30))
	{
		const u32 op = below(r, 16);
		if (!off('b'))
		{
			reg(GPUREG_COLOR_OPERATION, 0xE40000);
			reg(GPUREG_LOGIC_OP, op);
		}
		note(" logic=%lu", (unsigned long)op);
	}
	else if (chance(r, 70))
	{
		// Destination alpha factors (8, 9 and saturate) read 1 on RGB8 in software and OpenGL, and the stored alpha on
		// Vulkan, so that format does not use them
		u32 f[4];
		for (int i = 0; i < 4; i++)
			do
				f[i] = below(r, 15);
			while (m->color_fmt == KAT_RGB8 && (f[i] == 8 || f[i] == 9 || f[i] == 14));
		u32 eq_rgb = below(r, 3), eq_a = below(r, 3);
		if (off('E'))
			eq_rgb = eq_a = 0;
		if (off('C') || off('S'))
			f[0] = 1;
		if (off('C') || off('Z'))
			f[1] = 0;
		if (off('A'))
			f[2] = 1, f[3] = 0;
		if (!off('b'))
			reg(GPUREG_BLEND_FUNC, eq_rgb | (eq_a << 8) | (f[0] << 16) | (f[1] << 20) | (f[2] << 24) | (f[3] << 28));
		const u32 blend_color = rnd(r);
		reg(GPUREG_BLEND_COLOR, blend_color);
		if (verbose)
			note(" blend_color=%08lx", (unsigned long)blend_color);
		m->err = 2 * m->err + 2;
		note(" blend=%lu%lu:%lu,%lu,%lu,%lu", (unsigned long)eq_rgb, (unsigned long)eq_a, (unsigned long)f[0],
		     (unsigned long)f[1], (unsigned long)f[2], (unsigned long)f[3]);
	}

	const u32 color_mask = chance(r, 10) ? below(r, 16) : 0xF;
	bool depth_test = false, depth_write = false;
	u32 depth_func = 0;
	if (m->depth_fmt != KAT_NO_DEPTH)
	{
		depth_test = chance(r, 50);
		depth_func = below(r, 8);
		depth_write = chance(r, 50);
	}
	if (off('d'))
		depth_test = depth_write = false;
	reg(GPUREG_DEPTH_COLOR_MASK, depth_test | (depth_func << 4) | (color_mask << 8) | ((u32)depth_write << 12));
	note(" mask=%lx", (unsigned long)color_mask);
	if (depth_test || depth_write)
		note(" depth=%s%lu%s", depth_test ? "t" : "", (unsigned long)depth_func, depth_write ? "w" : "");
	if (m->depth_fmt == KAT_D24S8 && chance(r, 30))
	{
		const u32 func = below(r, 8);
		reg(GPUREG_STENCIL_TEST, (off('d') ? 0 : 1) | (func << 4) | (below(r, 256) << 8) | (below(r, 256) << 16) |
		                             (below(r, 256) << 24));
		reg(GPUREG_STENCIL_OP, below(r, 8) | (below(r, 8) << 4) | (below(r, 8) << 8));
		note(" stencil=%lu", (unsigned long)func);
	}
	if (chance(r, 20))
	{
		const u32 func = below(r, 8);
		reg(GPUREG_FRAGOP_ALPHA_TEST, (off('d') ? 0 : 1) | (func << 4) | (below(r, 256) << 8));
		// Alpha near the reference flips with the rounding
		if (m->err)
			m->pixels += 64;
		note(" alpha=%lu", (unsigned long)func);
	}
}

// Vertex attributes and the generated vertex shader
enum { A_POS, A_COL, A_TC, A_QUAT, A_VIEW, A_DUMMY, A_COUNT };
enum { F_S8 = 0, F_U8 = 1, F_S16 = 2, F_F32 = 3 };
static const u32 FSIZE[4] = { 1, 1, 2, 4 };

typedef struct {
	bool used, fixed;
	u32 fmt, comps, index, reg, loader, offset;
	double w_one; // widened to 4 components, the raw w that reads as the default 1 (0 when not widened)
} attr_t;

typedef struct {
	attr_t a[A_COUNT];
	u32 nattr, nloaders, stride[2];
	u64 codes[2];
	u32 ncodes[2];
	u8* data[2];
	float fixed_col[4];
} layout_t;

static void put(u8* p, u32 fmt, double v)
{
	switch (fmt)
	{
	case F_S8: *(s8*)p = (s8)lround(v); break;
	case F_U8: *p = (u8)lround(v); break;
	case F_S16: *(s16*)p = (s16)lround(v); break;
	default:
	{
		const float f = (float)v;
		memcpy(p, &f, 4);
	}
	}
}

static void layout(kat_ctx* c, rng_t* r, const combo_t* m, layout_t* L)
{
	memset(L, 0, sizeof(*L));
	attr_t* a = L->a;
	static const u32 pos_fmt[3][2] = { { F_F32, 4 }, { F_F32, 3 }, { F_S16, 3 } };
	const u32 pf = below(r, 4);
	a[A_POS] = (attr_t){ true, false, pf == 3 ? F_S16 : pos_fmt[pf][0], pf == 3 ? 4 : pos_fmt[pf][1] };
	// disable=s draws with float positions
	if (off('s'))
		a[A_POS].fmt = F_F32;
	static const u32 col_fmt[3] = { F_U8, F_S16, F_F32 };
	a[A_COL] = (attr_t){ true, chance(r, 15), col_fmt[below(r, 3)], 3 + below(r, 2) };
	a[A_TC] = (attr_t){ true, false, chance(r, 50) ? F_F32 : F_S16, 2 };
	if (m->lighting)
	{
		a[A_QUAT] = (attr_t){ true, false, F_F32, 4 };
		a[A_VIEW] = (attr_t){ true, false, F_F32, 3 };
	}
	if (chance(r, 20))
		a[A_DUMMY] = (attr_t){ true, false, below(r, 4), 1 + below(r, 4) };
	// On hardware a loader goes wrong with an attribute at an offset that is not a multiple of 4, or with two
	// loaders and a stride past the components (vinput.loader.*). Attributes whose size is not a multiple of 4
	// get a fourth component that reads as the default 1, so the image does not change
	static const double one[4] = { 127, 255, 32640, 1 };
	for (u32 i = 0; i < A_COUNT; i++)
		if (a[i].used && !a[i].fixed && FSIZE[a[i].fmt] * a[i].comps % 4)
		{
			a[i].w_one = i == A_POS ? 1 : one[a[i].fmt];
			a[i].comps = 4;
		}

	u32 order[A_COUNT], n = 0;
	for (u32 i = 0; i < A_COUNT; i++)
		if (a[i].used)
			order[n++] = i;
	shuffle(r, order, n);
	u32 regs[16];
	for (u32 i = 0; i < 16; i++)
		regs[i] = i;
	shuffle(r, regs, 16);
	L->nattr = n;
	u32 loaded[A_COUNT], nl = 0;
	for (u32 i = 0; i < n; i++)
	{
		a[order[i]].index = i;
		a[order[i]].reg = regs[i];
		if (!a[order[i]].fixed)
			loaded[nl++] = order[i];
	}
	L->nloaders = nl >= 2 && chance(r, 40) ? 2 : 1;
	for (u32 i = 0; i < nl; i++)
		a[loaded[i]].loader = L->nloaders == 1 ? 0 : i < 2 ? i : below(r, 2);

	// Components in a random order per loader, optionally with one padding entry, and attributes aligned to their
	// component size as the loader does
	u32 mine[2][A_COUNT], nmine[2] = { 0, 0 }, pad_code[2];
	s32 pad_at[2];
	for (u32 b = 0; b < L->nloaders; b++)
	{
		for (u32 i = 0; i < nl; i++)
			if (a[loaded[i]].loader == b)
				mine[b][nmine[b]++] = loaded[i];
		shuffle(r, mine[b], nmine[b]);
		pad_at[b] = chance(r, 30) ? (s32)below(r, nmine[b] + 1) : -1;
		pad_code[b] = 0xC + below(r, 4);
	}
	// disable=l puts the second loader's components after the first's. It takes no random numbers, so the rest of the
	// combination stays the same
	if (off('l') && L->nloaders == 2)
	{
		for (u32 j = 0; j < nmine[1]; j++)
		{
			a[mine[1][j]].loader = 0;
			mine[0][nmine[0]++] = mine[1][j];
		}
		L->nloaders = 1;
	}
	for (u32 b = 0; b < L->nloaders; b++)
	{
		const u32 k = nmine[b];
		// A padding entry first in a loader makes indexed draws read wrong vertices (vinput.loader.*.pad0)
		const s32 pad = off('p') ? -1 : pad_at[b] == 0 ? 1 : pad_at[b];
		u32 off = 0;
		for (u32 j = 0; j <= k; j++)
		{
			if ((s32)j == pad && off % 4 == 0)
			{
				L->codes[b] |= (u64)pad_code[b] << (4 * L->ncodes[b]++);
				off += 4 * (pad_code[b] - 0xB);
			}
			if (j == k)
				break;
			attr_t* t = &a[mine[b][j]];
			const u32 sz = FSIZE[t->fmt];
			off = (off + sz - 1) / sz * sz;
			t->offset = off;
			off += sz * t->comps;
			L->codes[b] |= (u64)t->index << (4 * L->ncodes[b]++);
		}
		L->stride[b] = (off + 3) & ~3u;
		L->data[b] = kat_raw_alloc(c, MAX_VERTS * L->stride[b]);
		memset(L->data[b], 0xA5, MAX_VERTS * L->stride[b]);
	}

	u32 lo = 0, hi = 0, fixed_mask = 0;
	for (u32 i = 0; i < A_COUNT; i++)
	{
		if (!a[i].used)
			continue;
		const u32 code = ((a[i].comps - 1) << 2) | a[i].fmt, idx = a[i].index;
		if (idx < 8)
			lo |= code << (4 * idx);
		else
			hi |= code << (4 * (idx - 8));
		if (a[i].fixed)
			fixed_mask |= BIT(idx);
	}
	hi |= ((0xFFFu & ~((1u << n) - 1)) | fixed_mask) << 16;
	hi |= (n - 1) << 28;
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_LOW, lo);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_HIGH, hi);
	regm(GPUREG_VSH_INPUTBUFFER_CONFIG, 0xB, 0xA0000000 | (n - 1));
	reg(GPUREG_VSH_NUM_ATTR, n - 1);
	u64 perm = 0;
	for (u32 i = 0; i < A_COUNT; i++)
		if (a[i].used)
			perm |= (u64)a[i].reg << (4 * a[i].index);
	reg(GPUREG_VSH_ATTRIBUTES_PERMUTATION_LOW, (u32)perm);
	reg(GPUREG_VSH_ATTRIBUTES_PERMUTATION_HIGH, (u32)(perm >> 32));
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	for (u32 b = 0; b < 12; b++)
	{
		const bool on = b < L->nloaders;
		reg(GPUREG_ATTRIBBUFFER0_OFFSET + 3 * b, on ? kat_raw_offset(L->data[b]) : 0);
		reg(GPUREG_ATTRIBBUFFER0_CONFIG1 + 3 * b, on ? (u32)L->codes[b] : 0);
		reg(GPUREG_ATTRIBBUFFER0_CONFIG2 + 3 * b,
		    on ? (u32)(L->codes[b] >> 32) | (L->stride[b] << 16) | (L->ncodes[b] << 28) : 0);
	}
	if (a[A_COL].fixed)
	{
		for (int j = 0; j < 4; j++)
			L->fixed_col[j] = below(r, 256) / 255.0f;
		const u32 x = f24(L->fixed_col[0]), y = f24(L->fixed_col[1]), z = f24(L->fixed_col[2]),
		          w = f24(L->fixed_col[3]);
		const u32 packed[3] = { (z >> 16) | (w << 8), (y >> 8) | (z << 16), x | (y << 24) };
		reg(GPUREG_FIXEDATTRIB_INDEX, a[A_COL].index);
		GPUCMD_AddIncrementalWrites(GPUREG_FIXEDATTRIB_DATA0, packed, 3);
	}
	static const char* fnames = "bBsf";
	note(" attr=p%c%lu,c%c%lu%s,t%c,%lul", fnames[a[A_POS].fmt], (unsigned long)a[A_POS].comps,
	     fnames[a[A_COL].fmt], (unsigned long)a[A_COL].comps, a[A_COL].fixed ? "x" : "", fnames[a[A_TC].fmt],
	     (unsigned long)L->nloaders);
	if (a[A_DUMMY].used)
		note(",d");
	// Each loader's entries in order (attribute, format, components and offset, or padding bytes) and its stride
	for (u32 b = 0; b < L->nloaders; b++)
	{
		note(" L%lu=", (unsigned long)b);
		for (u32 j = 0; j < L->ncodes[b]; j++)
		{
			const u32 code = (L->codes[b] >> (4 * j)) & 0xF;
			if (code >= 0xC)
				note("x%lu.", (unsigned long)(4 * (code - 0xB)));
			else
				for (u32 i = 0; i < A_COUNT; i++)
					if (a[i].used && !a[i].fixed && a[i].index == code)
						note("%c%c%lu@%lu.", "pctqvd"[i], fnames[a[i].fmt], (unsigned long)a[i].comps,
						     (unsigned long)a[i].offset);
		}
		note("/%lu", (unsigned long)L->stride[b]);
	}
}

static void write_vertex(layout_t* L, u32 v, u32 attr, const double* vals)
{
	const attr_t* t = &L->a[attr];
	if (!t->used || t->fixed)
		return;
	u8* p = L->data[t->loader] + v * L->stride[t->loader] + t->offset;
	for (u32 j = 0; j < t->comps; j++)
		put(p + j * FSIZE[t->fmt], t->fmt, j == 3 && t->w_one ? t->w_one : vals[j]);
}

static const char XYZW[4] = { 'x', 'y', 'z', 'w' };

static void swizzle(char out[5], const u32 p[4], const char* base)
{
	for (int j = 0; j < 4; j++)
		out[j] = base[p[j]];
	out[4] = 0;
}

static u32 colour_ops(vsasm* a, rng_t* r, bool nested)
{
	u32 err = 0;
	const u32 k = below(r, 4);
	char sw[5] = { 0 };
	switch (below(r, nested ? 10 : 12))
	{
	case 0:
		vs_op2(a, OP_MUL, R(0), NULL, C(4 + k), NULL, R(0), NULL);
		break;
	case 1:
		vs_op2(a, OP_MIN, R(0), NULL, C(4 + k), NULL, R(0), NULL);
		break;
	case 2:
		vs_op2(a, OP_MAX, R(0), NULL, C(8 + k), NULL, R(0), NULL);
		break;
	case 3:
		for (int j = 0; j < 4; j++)
			sw[j] = XYZW[below(r, 4)];
		vs_mov(a, R(0), NULL, R(0), sw);
		break;
	case 4:
		vs_op2(a, OP_ADD, R(0), NULL, C(0), NULL, R(0), "-xyzw");
		break;
	case 5:
		vs_mov(a, R(2), NULL, C(8 + k), NULL);
		vs_mad(a, false, R(0), R(0), C(1), R(2), IDX_NONE, 0);
		break;
	case 6:
	{
		static const char* masks[6] = { "x", "y", "w", "xyz", "xw", "xyzw" };
		vs_op2(a, OP_DP3, R(0), masks[below(r, 6)], C(2), NULL, R(0), NULL);
		break;
	}
	case 7:
		// 0.5 / max(r0, 0.5) stays in 0.5..1
		sw[0] = XYZW[below(r, 4)];
		vs_op2(a, OP_MAX, R(1), NULL, C(1), NULL, R(0), NULL);
		vs_alu(a, below(r, 2) ? OP_RCP : OP_RSQ, R(1), R(1), 0, IDX_NONE, vs_desc(a, NULL, sw, NULL, NULL));
		vs_op2(a, OP_MUL, R(1), NULL, C(1), NULL, R(1), NULL);
		vs_op2(a, OP_MIN, R(0), NULL, R(1), NULL, R(0), NULL);
		err = 1;
		break;
	case 8:
		// lg2(max(r0, 0.5)) + 1 stays in 0..1
		sw[0] = XYZW[below(r, 4)];
		vs_op2(a, OP_MAX, R(1), NULL, C(1), NULL, R(0), NULL);
		vs_alu(a, OP_LG2, R(1), R(1), 0, IDX_NONE, vs_desc(a, NULL, sw, NULL, NULL));
		vs_op2(a, OP_ADD, R(1), NULL, C(0), NULL, R(1), NULL);
		vs_op2(a, OP_MUL, R(0), NULL, R(1), NULL, R(0), NULL);
		err = 1;
		break;
	case 9:
		// ex2(r0 - 1) stays in 0.5..1
		sw[0] = XYZW[below(r, 4)];
		vs_op2(a, OP_ADD, R(1), NULL, C(0), "-xyzw", R(0), NULL);
		vs_alu(a, OP_EX2, R(1), R(1), 0, IDX_NONE, vs_desc(a, NULL, sw, NULL, NULL));
		vs_op2(a, OP_MUL, R(0), NULL, R(1), NULL, R(0), NULL);
		err = 1;
		break;
	case 10:
	{
		const u32 at = vs_flow_uniform(a, OP_IFU, below(r, 16), 0, 0);
		err += colour_ops(a, r, true);
		const u32 at2 = vs_here(a);
		err += colour_ops(a, r, true);
		vs_patch(a, at, at2, vs_here(a) - at2);
		break;
	}
	default:
	{
		// r0 = max(0.9 r0, c[20 + aL]) for aL = 0, 1, ...
		const u32 at = vs_flow_uniform(a, OP_LOOP, 0, 0, 0);
		vs_op2(a, OP_MUL, R(0), NULL, C(12), NULL, R(0), NULL);
		vs_alu(a, OP_MAX, R(0), C(20), R(0), IDX_AL, vs_desc(a, NULL, NULL, NULL, NULL));
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	}
	}
	return err + 1;
}

// Output groups, with the semantics of each component in the order of the source swizzle
enum { G_POS, G_COL, G_TC0, G_TC12, G_QUAT, G_VIEW, G_JUNK, G_COUNT };
static const u8 SEMANTICS[G_COUNT][4] = {
	{ 0, 1, 2, 3 }, { 8, 9, 10, 11 }, { 0xC, 0xD, 0x1F, 0x10 }, { 0xE, 0xF, 0x16, 0x17 }, { 4, 5, 6, 7 },
	{ 0x12, 0x13, 0x14, 0x1F }, { 0x1F, 0x1F, 0x1F, 0x1F },
};

// The program set up by destination() stays for everything but the code and the output map
static void vertex_shader(rng_t* r, combo_t* m, const layout_t* L)
{
	static vsasm a;
	vs_init(&a);
	vs_desc(&a, NULL, NULL, NULL, NULL); // descriptor 0, the one MAD uses

	bool groups[G_COUNT] = { true, true, true, true, m->lighting, m->lighting, chance(r, 20) };
	u32 order[G_COUNT], ng = 0;
	for (u32 g = 0; g < G_COUNT; g++)
		if (groups[g])
			order[ng++] = g;
	shuffle(r, order, ng);
	u32 regs[10];
	for (u32 i = 0; i < 10; i++)
		regs[i] = i;
	shuffle(r, regs, 10);
	// Sorted, as the output map lists the enabled registers in order
	for (u32 i = 0; i < ng; i++)
		for (u32 j = i + 1; j < ng; j++)
			if (regs[j] < regs[i])
			{
				const u32 t = regs[i];
				regs[i] = regs[j];
				regs[j] = t;
			}
	u32 outreg[G_COUNT], perm[G_COUNT][4], outmap[7], mask = 0;
	for (u32 i = 0; i < ng; i++)
	{
		const u32 g = order[i];
		outreg[g] = regs[i];
		mask |= BIT(regs[i]);
		u32* p = perm[g];
		for (int j = 0; j < 4; j++)
			p[j] = j;
		if (chance(r, 40))
			shuffle(r, p, 4);
		outmap[i] = 0;
		for (int j = 0; j < 4; j++)
			outmap[i] |= (u32)SEMANTICS[g][p[j]] << (8 * j);
	}

	const attr_t* at = L->a;
	char sw[5];
	// Colour, through random operations
	vs_op2(&a, OP_MUL, R(0), NULL, C(3), NULL, V(at[A_COL].reg), NULL);
	const u32 nops = below(r, 7);
	u32 err = 0;
	for (u32 i = 0; i < nops; i++)
		err += colour_ops(&a, r, false);
	swizzle(sw, perm[G_COL], "xyzw");
	vs_mov(&a, O(outreg[G_COL]), NULL, R(0), sw);

	// Position, scaled for s16
	u32 pos = V(at[A_POS].reg);
	if (at[A_POS].fmt == F_S16)
	{
		vs_op2(&a, OP_MUL, R(4), NULL, C(13), NULL, pos, NULL);
		pos = R(4);
	}
	const bool dp4 = chance(r, 40);
	if (dp4)
		for (int j = 0; j < 4; j++)
		{
			const char mk[2] = { XYZW[j], 0 };
			vs_op2(&a, OP_DP4, O(outreg[G_POS]), mk, C(16 + perm[G_POS][j]), NULL, pos, NULL);
		}
	else
	{
		swizzle(sw, perm[G_POS], "xyzw");
		vs_mov(&a, O(outreg[G_POS]), NULL, pos, sw);
	}

	u32 tc = V(at[A_TC].reg);
	if (at[A_TC].fmt == F_S16)
	{
		vs_op2(&a, OP_MUL, R(5), NULL, C(14), NULL, tc, NULL);
		tc = R(5);
	}
	swizzle(sw, perm[G_TC0], "xyzw");
	vs_mov(&a, O(outreg[G_TC0]), NULL, tc, sw);
	const bool tc2_swapped = chance(r, 50);
	swizzle(sw, perm[G_TC12], tc2_swapped ? "xyyx" : "xyxy");
	vs_mov(&a, O(outreg[G_TC12]), NULL, tc, sw);
	if (m->lighting)
	{
		swizzle(sw, perm[G_QUAT], "xyzw");
		vs_mov(&a, O(outreg[G_QUAT]), NULL, V(at[A_QUAT].reg), sw);
		swizzle(sw, perm[G_VIEW], "xyzw");
		vs_mov(&a, O(outreg[G_VIEW]), NULL, V(at[A_VIEW].reg), sw);
	}
	if (groups[G_JUNK])
		vs_mov(&a, O(outreg[G_JUNK]), NULL, C(0), NULL);
	vs_simple(&a, OP_END);

	kat_vs_upload(&a);
	reg(GPUREG_SH_OUTMAP_TOTAL, ng);
	for (u32 i = 0; i < 7; i++)
		reg(GPUREG_SH_OUTMAP_O0 + i, i < ng ? outmap[i] : 0x1F1F1F1F);
	reg(GPUREG_VSH_OUTMAP_MASK, mask);
	reg(GPUREG_VSH_OUTMAP_TOTAL1, ng - 1);
	reg(GPUREG_VSH_OUTMAP_TOTAL2, ng - 1);
	regm(GPUREG_PRIMITIVE_CONFIG, 0x1, ng - 1);
	reg(GPUREG_SH_OUTATTR_MODE, 1);
	reg(GPUREG_SH_OUTATTR_CLOCK, 0x10703 | (m->lighting ? 0x1000000 : 0));

	// Uniforms
	static const float col_scale[4] = { 1 / 127.0f, 1 / 255.0f, 1 / 32640.0f, 1 };
	const float cs = at[A_COL].fixed ? 1 : col_scale[at[A_COL].fmt];
	kat_uniform_f(0, 1, 1, 1, 1);
	kat_uniform_f(1, 0.5f, 0.5f, 0.5f, 0.5f);
	kat_uniform_f(2, 1 / 3.0f, 1 / 3.0f, 1 / 3.0f, 1 / 3.0f);
	kat_uniform_f(3, cs, cs, cs, at[A_COL].comps == 4 ? cs : 1);
	for (int i = 0; i < 4; i++)
	{
		kat_uniform_f(4 + i, frand(r, 0.5f, 1), frand(r, 0.5f, 1), frand(r, 0.5f, 1), frand(r, 0.5f, 1));
		kat_uniform_f(8 + i, frand(r, 0, 0.5f), frand(r, 0, 0.5f), frand(r, 0, 0.5f), frand(r, 0, 0.5f));
		kat_uniform_f(20 + i, frand(r, 0, 0.6f), frand(r, 0, 0.6f), frand(r, 0, 0.6f), frand(r, 0, 0.6f));
	}
	kat_uniform_f(12, 0.9f, 0.9f, 0.9f, 0.9f);
	kat_uniform_f(13, 1 / 16.0f, 1 / 16.0f, 1 / 20.0f, 1);
	kat_uniform_f(14, 1 / 256.0f, 1 / 256.0f, 1, 1);
	for (int i = 0; i < 4; i++)
		kat_uniform_f(16 + i, i == 0, i == 1, i == 2, i == 3);
	kat_uniform_bools(rnd(r) & 0xFFFF);
	kat_uniform_int(0, below(r, 3), 0, 1);

	m->prim_err = 1 + err / 2;
	note(" vs=%lu:%lu%s:o%lx", (unsigned long)nops, (unsigned long)a.n, dp4 ? ":dp4" : "", (unsigned long)mask);
}

// 1-4 quads on pixel edges, each at its own depth, with its own topology and winding
static void quads(kat_ctx* c, rng_t* r, layout_t* L)
{
	static const float zs[6] = { -0.15f, -0.3f, -0.45f, -0.6f, -0.75f, -0.9f };
	static const float scales[4] = { 0.5f, 1, 2, 3 };
	static const u8 orders[5][2][6] = {
		{ { 0, 1, 2, 0, 2, 3 }, { 0, 2, 1, 0, 3, 2 } }, // list
		{ { 0, 1, 3, 2 }, { 1, 0, 2, 3 } }, // strip
		{ { 0, 1, 2, 3 }, { 0, 3, 2, 1 } }, // fan
		{ { 0, 1, 2, 0, 2, 3 }, { 0, 2, 1, 0, 3, 2 } }, // u8 indices
		{ { 0, 1, 2, 0, 2, 3 }, { 0, 2, 1, 0, 3, 2 } }, // u16 indices
	};
	u32 zorder[6] = { 0, 1, 2, 3, 4, 5 };
	shuffle(r, zorder, 6);
	const u32 cull = chance(r, 30) ? 1 + below(r, 2) : 0;
	reg(GPUREG_FACECULLING_CONFIG, cull);
	const u32 n = 1 + below(r, MAX_QUADS);
	note(" cull=%lu q=", (unsigned long)cull);
	u32 next = 0;
	for (u32 q = 0; q < n; q++)
	{
		// The first quad covers most of the target
		u32 x0, x1, y0, y1;
		if (q == 0)
		{
			x0 = below(r, 8), x1 = 24 + below(r, 9);
			y0 = below(r, 8), y1 = 24 + below(r, 9);
		}
		else
		{
			x0 = below(r, 17), x1 = x0 + 8 + below(r, SIZE - x0 - 7);
			y0 = below(r, 17), y1 = y0 + 8 + below(r, SIZE - y0 - 7);
		}
		const float z = zs[zorder[q]];
		// Texture coordinates in 1/32. A pixel centre samples at offset + (i + 0.5) * scale, never on a multiple of
		// 1/8, where the texel edges of 8, 16 and 32 texel textures lie
		const float su = scales[below(r, 4)], sv = scales[below(r, 4)];
		const float ou = below(r, 8) + 0.125f, ov = below(r, 8) + 0.125f;
		float quat[4] = { frand(r, -0.3f, 0.3f), frand(r, -0.3f, 0.3f), frand(r, -0.3f, 0.3f), 0.9f };
		const float ql = sqrtf(quat[0] * quat[0] + quat[1] * quat[1] + quat[2] * quat[2] + quat[3] * quat[3]);
		for (int j = 0; j < 4; j++)
			quat[j] /= ql;
		double corner[4][5][4];
		const u32 cx[4] = { x0, x1, x1, x0 }, cy[4] = { y0, y0, y1, y1 };
		for (int k = 0; k < 4; k++)
		{
			const bool s16 = L->a[A_POS].fmt == F_S16;
			corner[k][A_POS][0] = s16 ? (double)cx[k] - 16 : cx[k] / 16.0 - 1;
			corner[k][A_POS][1] = s16 ? (double)cy[k] - 16 : cy[k] / 16.0 - 1;
			corner[k][A_POS][2] = s16 ? z * 20 : z;
			corner[k][A_POS][3] = 1;
			static const double cmul[4] = { 127 / 255.0, 1, 128, 1 / 255.0 };
			for (int j = 0; j < 4; j++)
			{
				u32 v = below(r, 256);
				if (L->a[A_COL].fmt == F_S8)
					v = v * 127 / 255;
				corner[k][A_COL][j] = L->a[A_COL].fmt == F_S8 ? v : v * cmul[L->a[A_COL].fmt];
			}
			const double u = (ou + (cx[k] - x0) * su) / 32, t = (ov + (cy[k] - y0) * sv) / 32;
			const bool tc16 = L->a[A_TC].fmt == F_S16;
			corner[k][A_TC][0] = tc16 ? u * 256 : u;
			corner[k][A_TC][1] = tc16 ? t * 256 : t;
			for (int j = 0; j < 4; j++)
				corner[k][A_QUAT][j] = quat[j];
			corner[k][A_VIEW][0] = frand(r, -0.8f, 0.8f);
			corner[k][A_VIEW][1] = frand(r, -0.8f, 0.8f);
			corner[k][A_VIEW][2] = frand(r, 0.6f, 1.2f);
		}
		u32 topo = below(r, 5);
		const u32 cw = below(r, 2);
		// disable=i draws indexed quads as lists of the same triangles
		if (off('i') && topo >= 3)
			topo = 0;
		const u8* ord = orders[topo][cw];
		const u32 count = topo == 0 ? 6 : 4;
		const u32 first = next;
		for (u32 v = 0; v < count; v++)
		{
			const int k = topo >= 3 ? (int)v : ord[v];
			for (u32 at = A_POS; at <= A_VIEW; at++)
				write_vertex(L, next, at, corner[k][at]);
			const double junk[4] = { 1, 2, 3, 4 };
			write_vertex(L, next, A_DUMMY, junk);
			next++;
		}
		static const u32 prims[3] = { GPU_TRIANGLES, GPU_TRIANGLE_STRIP, GPU_TRIANGLE_FAN };
		// disable=q draws only the first quad
		const bool draw = q == 0 || !off('q');
		if (draw && topo < 3)
			kat_draw_arrays(c, prims[topo], first, count);
		else if (draw)
		{
			// On hardware, an indexed draw too few writes after an array one draws wrong or hangs (vinput.mix.*).
			// 3 are enough there, but with other state 3 and 4 can hang and 5 did not, so 16 leave a margin
			for (int i = 0; i < 16; i++)
				reg(REG_FLAT_SHADING, 0);
			const bool u16i = topo == 4;
			u8* idx = kat_raw_alloc(c, 12);
			for (int i = 0; i < 6; i++)
				if (u16i)
					((u16*)idx)[i] = first + ord[i];
				else
					idx[i] = first + ord[i];
			kat_draw_elements(c, GPU_TRIANGLES, 6, u16i, idx);
		}
		note("%lu%s", (unsigned long)topo, cw ? "w" : "");
	}
}

static u32 combo_seed(u32 seed, u32 k)
{
	u32 h = seed * 0x9E3779B1u ^ (k + 1) * 0x85EBCA77u;
	h ^= h >> 15;
	h *= 0x2C1B3C6Du;
	h ^= h >> 12;
	return h ? h : 1;
}

static void combo(kat_ctx* c, u32 seed, u32 k, char* desc, size_t desc_size)
{
	desc_at = desc;
	desc_left = desc_size;
	desc[0] = 0;
	rng_t r = { combo_seed(seed, k) };
	combo_t m = { 0 };
	static const u32 depth_fmts[3] = { KAT_NO_DEPTH, KAT_D16, KAT_D24S8 };
	m.color_fmt = chance(&r, 50) ? KAT_RGBA8 : 1 + below(&r, 4);
	m.depth_fmt = depth_fmts[below(&r, 3)];
	// Mostly the far plane, so that the depth tests that pass nearer fragments draw
	const u32 depth_fill = chance(&r, 70) ? (rnd(&r) & 0xFF000000) | 0xFFFFFF : rnd(&r);
	kat_target(c, m.color_fmt, m.depth_fmt, SIZE, SIZE, rnd(&r), depth_fill);
	note("fmt=%lu,%lu", (unsigned long)m.color_fmt, (unsigned long)m.depth_fmt);
	destination(c, &r);

	// The vertices depend on the error of the primary colour, known once the vertex shader is generated, so they are
	// drawn from a second stream
	rng_t vr = { combo_seed(seed ^ 0x5EED, k) };
	textures(c, &r, &m);
	lighting(&r, &m);
	layout_t L;
	combo_t vm = m;
	layout(c, &vr, &vm, &L);
	vertex_shader(&vr, &vm, &L);
	m.prim_err = vm.prim_err;
	combiners(&r, &m);
	fragment_ops(&r, &m);
	quads(c, &vr, &L);

	static const u32 bits[5] = { 8, 8, 5, 5, 4 };
	const u32 lost = 8 - bits[m.color_fmt];
	c->color_kind = KAT_BUF_COLOR;
	c->tol_color.channel = lost ? ((m.err + (1u << lost) - 1) >> lost) + 1 : m.err;
	c->tol_color.pixels = 4 + m.pixels;
	note(" tol=%lu/%u", (unsigned long)c->tol_color.channel, c->tol_color.pixels);
}

static double ticks_us(u64 ticks)
{
	return ticks * 1e6 / SYSCLOCK_ARM11;
}

const char* kat_stress(const kat_stress_cfg* cfg, FILE* bin, FILE* txt)
{
	static u8 saved[MAX_BATCH][SIZE * SIZE * 4];
	static kat_buf first[MAX_BATCH];
	static kat_time first_time[MAX_BATCH];
	static char desc[640];
	const u32 batch = cfg->batch < 1 ? 1 : cfg->batch > MAX_BATCH ? MAX_BATCH : cfg->batch;
	verbose = cfg->only >= 0;
	dbg = cfg;
	const u32 start = cfg->only >= 0 ? (u32)cfg->only : 0, end = cfg->only >= 0 ? start + 1 : cfg->count;
	u32 pass = 0, fail = 0, guard = 0, timeout = 0, skip = 0, corrupt = 0;
	const char* stop = NULL;
	char id[KAT_ID_LEN];
	static bool drawn[MAX_BATCH];
	if (kat_canary_check(bin, txt, "start") == KAT_CANARY_LOST)
		stop = "the known image cannot be drawn";
	for (u32 k0 = start; k0 < end && !stop; k0 += batch)
	{
		const u32 n = end - k0 < batch ? end - k0 : batch;
		for (u32 i = 0; i < n; i++)
		{
			snprintf(id, sizeof(id), "stress.%lu", (unsigned long)(k0 + i));
			drawn[i] = false;
			if (kat_skipped(id))
			{
				kat_write_record(bin, id, false, KAT_SKIP, 0, 0, &(kat_time){ 0 }, NULL, 0);
				fprintf(txt, "SKIP  %s\n", id);
				skip++;
				continue;
			}
			kat_ctx c = { 0 };
			gpu_begin(&c);
			combo(&c, cfg->seed, k0 + i, desc, sizeof(desc));
			kat_buf bufs[KAT_MAX_BUFS];
			int nbufs = 0;
			gpu_finish(&c, bufs, &nbufs);
			if (c.timed_out)
			{
				kat_write_record(bin, id, false, KAT_TIMEOUT, 0, 0, &c.time, bufs, 0);
				fprintf(txt, "TIME  %s reset 0x%08lX %s\n", id, (unsigned long)c.reset_result, desc);
				runview_result(&(run_result){ .id = id, .desc = "Random combination of features", .status = KAT_TIMEOUT,
				                              .want_status = "pass", .want_title = "Repeat" });
				timeout++;
				if (!gpu_auto_reset() || kat_canary_check(bin, txt, id) == KAT_CANARY_LOST)
				{
					stop = "the GPU hung";
					break;
				}
				continue;
			}
			drawn[i] = true;
			const bool ok = gpu_guards_ok();
			memcpy(saved[i], bufs[0].data, bufs[0].bytes);
			first[i] = bufs[0];
			first[i].data = saved[i];
			first_time[i] = c.time;
			kat_write_record(bin, id, false, ok ? KAT_PASS : KAT_GUARD, 0, 0, &c.time, bufs, 1);
		}
		if (stop)
			break;
		for (u32 f = 0; f < cfg->frames; f++)
			gspWaitForVBlank();
		for (u32 i = 0; i < n && !stop; i++)
		{
			if (!drawn[i])
				continue;
			snprintf(id, sizeof(id), "stress.%lu.r", (unsigned long)(k0 + i));
			kat_ctx c = { 0 };
			gpu_begin(&c);
			combo(&c, cfg->seed, k0 + i, desc, sizeof(desc));
			kat_buf bufs[KAT_MAX_BUFS];
			int nbufs = 0;
			gpu_finish(&c, bufs, &nbufs);
			u32 worst = 0, bad = 0, status;
			if (c.timed_out)
				status = KAT_TIMEOUT, timeout++;
			else if (!gpu_guards_ok())
				status = KAT_GUARD, guard++;
			else
			{
				kat_compare(&bufs[0], &first[i], &worst, &bad);
				status = bad > bufs[0].tol.pixels ? KAT_FAIL : KAT_PASS;
				status == KAT_PASS ? pass++ : fail++;
			}
			static const char* names[] = { "PASS", "FAIL", "", "GUARD", "", "TIME" };
			kat_write_record(bin, id, false, status, worst, bad, &c.time, bufs, c.timed_out ? 0 : 1);
			const kat_time* t0 = &first_time[i];
			fprintf(txt,
			        "%-5s stress.%-6lu worst=%lu bad=%lu gpu=%.1fus/%.1fus host_gpu=%.1fus/%.1fus host_build=%.1fus "
			        "%s\n",
			        names[status], (unsigned long)(k0 + i), (unsigned long)worst, (unsigned long)bad,
			        ticks_us(t0->gpu), ticks_us(c.time.gpu), t0->host_gpu / 1e3, c.time.host_gpu / 1e3,
			        t0->host_build / 1e3, desc);
			snprintf(id, sizeof(id), "stress.%lu", (unsigned long)(k0 + i));
			runview_result(&(run_result){ .id = id, .desc = "Random combination of features", .status = status,
			                              .worst = worst, .bad = bad, .expected = status == KAT_PASS,
			                              .want_status = "pass", .got = &first[i], .want = bufs, .ngot = 1,
			                              .nwant = c.timed_out ? 0 : 1, .want_title = "Repeat" });
			if (c.timed_out && (!gpu_auto_reset() || kat_canary_check(bin, txt, id) == KAT_CANARY_LOST))
				stop = "the GPU hung";
		}
		// Which combination of the batch broke the GPU is not known, only=K finds it
		if (!stop)
		{
			snprintf(id, sizeof(id), "stress.%lu-%lu", (unsigned long)k0, (unsigned long)(k0 + n - 1));
			const int canary = kat_canary_check(bin, txt, id);
			if (canary != KAT_CANARY_OK)
			{
				corrupt++;
				runview_note("The GPU was corrupted after %s", id);
			}
			if (canary == KAT_CANARY_LOST)
				stop = "the GPU was left corrupted";
		}
		if (!stop)
			stop = runview_poll(true);
		if (!stop && io_failed())
			stop = "the SD card cannot be written";
		if ((k0 - start) / batch % 8 == 7)
		{
			io_sync(bin);
			io_sync(txt);
		}
	}
	fprintf(txt,
	        "%s stress seed=%lu combinations=%lu pass=%lu fail=%lu guard=%lu timeout=%lu skip=%lu corrupt=%lu "
	        "resets=%lu%s%s\n",
	        cfg->part ? "DONE" : "END", (unsigned long)cfg->seed, (unsigned long)(end - start), (unsigned long)pass, (unsigned long)fail,
	        (unsigned long)guard, (unsigned long)timeout, (unsigned long)skip, (unsigned long)corrupt,
	        (unsigned long)gpu_reset_count(), stop ? " stopped: " : "", stop ? stop : "");
	return stop;
}
