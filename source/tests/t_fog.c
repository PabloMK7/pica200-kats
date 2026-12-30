// Fog (LUT on depth, flip, w-buffer, scale and offset, linear mode) and gas, with the accumulation of densities into
// the colour buffer with each depth function, and shading from a texture of crafted densities (plain, depth, light
// factor)
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "kat.h"

#define REG_FOG_COLOR 0x0E1
#define REG_FOG_LUT_INDEX 0x0E6
#define REG_FOG_LUT_DATA 0x0E8

static float fog_curve(float x)
{
	return 0.95f - 0.9f * x * x * (3.0f - 2.0f * x);
}

// 11-bit value (bits 13-23), 13-bit signed difference to the next entry in the value's units
static u32 fog_lut_pack(s32 v, s32 d)
{
	d /= 2;
	d = d < -4096 ? -4096 : d > 4095 ? 4095 : d;
	return ((u32)(v < 0 ? 0 : v > 4095 ? 4095 : v) >> 1 << 13) | ((u32)d & 0x1FFF);
}

enum { FOG_SMOOTH, FOG_CURVE, FOG_NOISE };

// 128 entries, a smooth curve, a seeded curve or random raw entries
static void fog_lut(int kind, bool ports)
{
	static u32 d[128];
	u32 s = 0x5151;
	if (kind == FOG_CURVE)
		kat_lut_curve(d, 128, false, 0x5151, fog_lut_pack);
	for (int i = 0; i < 128 && kind == FOG_NOISE; i++)
		d[i] = kat_rand(&s) & 0xFFFFFF;
	for (int i = 0; i < 128 && kind == FOG_SMOOTH; i++)
	{
		const s32 v = (s32)(fog_curve(i / 128.0f) * 2047 + 0.5f), n = (s32)(fog_curve((i + 1) / 128.0f) * 2047 + 0.5f);
		d[i] = ((u32)v << 13) | ((u32)(n - v) & 0x1FFF);
	}
	reg(REG_FOG_LUT_INDEX, 0);
	if (ports)
		kat_lut_ports(REG_FOG_LUT_DATA, d, 128);
	else
		GPUCMD_AddWrites(REG_FOG_LUT_DATA, d, 128);
}

void kat_fog_smooth_lut(void)
{
	fog_lut(FOG_SMOOTH, false);
}

// A quad whose depth runs from near (left) to far (right), w from 1 to w1, with a colour gradient
static void depth_quad(kat_ctx* c, float w1)
{
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	static const float cols[4][4] = { { 1, 0.2f, 0, 1 }, { 0, 1, 0.4f, 0.5f }, { 0.3f, 0, 1, 1 }, { 1, 1, 1, 0 } };
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 }, zs[4] = { -0.02f, -0.98f, -0.9f, -0.1f };
	const float ws[4] = { 1, w1, w1, 1 };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		memset(&v[i], 0, sizeof(v[i]));
		v[i].pos[0] = xs[k] * ws[k];
		v[i].pos[1] = ys[k] * ws[k];
		v[i].pos[2] = zs[k] * ws[k];
		v[i].pos[3] = ws[k];
		memcpy(v[i].col, cols[k], 16);
		v[i].quat[3] = 1.0f;
		v[i].view[2] = 1.0f;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// Sets the fog mode and the flip bit with the framebuffer cache emptied first, so that the switch does not reach
// earlier draws. The fog tests turn the fog off this way too, before the next test starts
static void fog_switch(u32 mode)
{
	reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
	reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x5, mode);
}

// p 0 plain, 1 flipped, 2 curve LUT entries, 3 w-buffer with perspective, 4 depth scale and offset, 5 fog mode
// with an all-zero LUT (fog colour only), 6 as 2 with the LUT written through the eight data ports, 7 random raw
// entries (every bit pattern, differences unlike the step to the next entry)
static void t_fog(kat_ctx* c, int p)
{
	fog_switch(5 | (p == 1 ? BIT(16) : 0));
	reg(REG_FOG_COLOR, 0x2080C0);
	if (p == 5)
	{
		static const u32 zero[128];
		reg(REG_FOG_LUT_INDEX, 0);
		GPUCMD_AddWrites(REG_FOG_LUT_DATA, zero, 128);
	}
	else
		fog_lut(p == 2 || p == 6 ? FOG_CURVE : p == 7 ? FOG_NOISE : FOG_SMOOTH, p == 6);
	if (p == 3)
		reg(GPUREG_DEPTHMAP_ENABLE, 0);
	if (p == 4)
	{
		reg(GPUREG_DEPTHMAP_SCALE, f32tof24(-0.6f));
		reg(GPUREG_DEPTHMAP_OFFSET, f32tof24(0.3f));
	}
	depth_quad(c, p == 3 ? 3.0f : 1.0f);
	fog_switch(0);
}

// Linear fog, fog mode 1 on 3dbrew. f = clamp(slope * depth + offset, 0, 1) on the depth map's output, RGB = f * colour
// + (1 - f) * fog colour, with alpha unchanged and the LUT unused. p 0 slope -1 offset 1, 1 the same flipped, 2 slope 3
// offset -1 (clamped at both ends), 3 slope -0.5 offset 1.2 with the w-buffer (depth up to 2.9), 4 as 0 with curve LUT
// entries loaded, 5 as 0 with depth scale -0.6 and offset 0.3
static u32 fog_fixed(float v)
{
	return (u32)(s32)(v * 2048.0f) & 0xFFFF;
}

static void t_fog_linear(kat_ctx* c, int p)
{
	fog_switch(1 | (p == 1 ? BIT(16) : 0));
	reg(REG_FOG_COLOR, 0x2080C0);
	fog_lut(p == 4 ? FOG_CURVE : FOG_SMOOTH, false);
	const float slope = p == 2 ? 3.0f : p == 3 ? -0.5f : -1.0f, offset = p == 2 ? -1.0f : p == 3 ? 1.2f : 1.0f;
	reg(REG_FOG_LINEAR_SLOPE, fog_fixed(slope));
	reg(REG_FOG_LINEAR_OFFSET, fog_fixed(offset));
	if (p == 3)
		reg(GPUREG_DEPTHMAP_ENABLE, 0);
	if (p == 5)
	{
		reg(GPUREG_DEPTHMAP_SCALE, f32tof24(-0.6f));
		reg(GPUREG_DEPTHMAP_OFFSET, f32tof24(0.3f));
	}
	depth_quad(c, p == 3 ? 3.0f : 1.0f);
	fog_switch(0);
}

// Accumulation. The depth buffer holds 0.375, and three overlapping triangles reach in front of it and behind it with
// their red channel as the density. p 0-3 depth functions never, always, greater, less, 4 less with a D16 buffer, 5
// always with a large delta z
static void t_gas_acc(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, p == 4 ? KAT_D16 : KAT_D24S8, 32, 32, 0, p == 4 ? 0x6000 : 0x600000);
	c->color_kind = KAT_BUF_BE16;
	reg(GPUREG_COLOR_OPERATION, 0xE40100 | 1);
	const u32 fn = p < 4 ? p : p == 4 ? 3 : 1;
	reg(GPUREG_GAS_DELTAZ_DEPTH, (p == 5 ? 0x8000 : 0x100) | (fn << 24));
	static const float tri[3][3][3] = {
		{ { -0.9f, -0.9f, -0.1f }, { 0.8f, -0.7f, -0.7f }, { -0.5f, 0.9f, -0.4f } },
		{ { -0.8f, 0.6f, -0.9f }, { 0.9f, 0.9f, -0.2f }, { 0.2f, -0.9f, -0.5f } },
		{ { -0.2f, -0.6f, -0.3f }, { 0.9f, 0.1f, -0.3f }, { -0.9f, 0.2f, -0.6f } },
	};
	static const float red[3][3] = { { 0.9f, 0.3f, 0.6f }, { 0.2f, 1.0f, 0.5f }, { 0.7f, 0.7f, 0.1f } };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 9, &first);
	for (int t = 0; t < 3; t++)
		for (int k = 0; k < 3; k++)
		{
			kat_vtx* x = &v[t * 3 + k];
			memset(x, 0, sizeof(*x));
			memcpy(x->pos, tri[t][k], 12);
			x->pos[3] = 1.0f;
			x->col[0] = red[t][k];
			x->col[3] = 1.0f;
			x->quat[3] = 1.0f;
			x->view[2] = 1.0f;
		}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 9);
}

static u32 gas_word(u32 s, u32 t, u32 level, void* user)
{
	(void)level;
	// Plain density 0..2 along s, depth density 0..1.5 along t, as big-endian float16. With user set -2..1.75
	// and -1.5..1.31, 0 at s and t 8
	const bool negative = user != NULL;
	const float fs = negative ? ((float)s - 8) / 4 : 2.0f * s / 15.0f;
	const float ft = negative ? ((float)t - 8) * 3 / 16 : 1.5f * t / 15.0f;
	const u32 plain = f32tof16(fs), depth = f32tof16(ft);
	return ((depth & 0xFF) << 24) | ((depth >> 8) << 16) | ((plain & 0xFF) << 8) | (plain >> 8);
}

// The gas shading registers and the colour LUT. p 2 and 3 light factor, 3 with a z shading effect
static void gas_registers(int p, bool accmax)
{
	reg(GPUREG_GAS_ATTENUATION, f32tof16(0.8f));
	if (accmax)
		reg(GPUREG_GAS_ACCMAX, f32tof16(0.6f));
	reg(GPUREG_GAS_LIGHT_XY, 0x20 | (0xE0 << 8) | (0x60 << 16));
	reg(GPUREG_GAS_LIGHT_Z, 0x10 | (0xC0 << 8) | (0x30 << 16));
	reg(GPUREG_GAS_LIGHT_Z_COLOR, (p == 3 ? 0xA0 : 0) | (p >= 2 ? BIT(8) : 0));
	// Eight colours and the sign-magnitude halves of the steps between them
	static const u8 cols[9][3] = { { 0, 0, 40 }, { 30, 10, 90 }, { 90, 20, 140 }, { 160, 40, 120 },
		                           { 220, 90, 60 }, { 250, 160, 30 }, { 255, 220, 120 }, { 255, 255, 230 },
		                           { 255, 255, 255 } };
	u32 lut[16];
	for (int i = 0; i < 8; i++)
	{
		lut[8 + i] = cols[i][0] | (cols[i][1] << 8) | (cols[i][2] << 16);
		lut[i] = 0;
		for (int k = 0; k < 3; k++)
		{
			const int d = (cols[i + 1][k] - cols[i][k]) / 2;
			lut[i] |= (u32)((d < 0 ? 0x80 : 0) | (d < 0 ? -d : d)) << (8 * k);
		}
	}
	reg(GPUREG_GAS_LUT_INDEX, 0);
	GPUCMD_AddWrites(GPUREG_GAS_LUT_DATA, lut, 16);
}

// Shading. p 0 plain density, 1 depth density, 2 light factor (planar factor from the primary colour), 3 light
// factor with a z shading effect, 4 and 5 as 0 and 1 with negative densities (the alpha always takes the depth
// density). Without accmax GAS_ACCMAX keeps its value.
static void gas_shade(kat_ctx* c, int p, bool accmax)
{
	static int negative;
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_pattern(&t, gas_word, p >= 4 ? &negative : NULL);
	if (p >= 4)
		p -= 4;
	kat_tex_bind(0, &t, 0, 0, 0);
	kat_tex_units(1, false, false, 0);
	regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x1, 7 | (p == 1 ? BIT(3) : 0));
	kat_tev(5, TEV_SRC(SRC_TEX0, SRC_TEX0, SRC_TEX0, SRC_TEX0, SRC_TEX0, SRC_TEX0), 0, 0, 0, 0);
	gas_registers(p, accmax);
	fog_lut(FOG_SMOOTH, false);
	static const float cols4[4][4] = { { 0, 0, 0, 1 }, { 1, 0, 0, 1 }, { 0.5f, 0, 0, 1 }, { 0.2f, 0, 0, 1 } };
	kat_quad4(c, -1, -1, 1, 1, -0.5f, cols4);
}

// The undefined fog modes, with the registers of linear fog, LUT fog and gas shading all set. The fog is the one of
// fog.lut.plain and of fog.linear.plain, and stage 5 passes the primary colour on
static void t_fog_mode(kat_ctx* c, int mode)
{
	regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x5, mode);
	reg(REG_FOG_COLOR, 0x2080C0);
	fog_lut(FOG_SMOOTH, false);
	reg(REG_FOG_LINEAR_SLOPE, fog_fixed(-1.0f));
	reg(REG_FOG_LINEAR_OFFSET, fog_fixed(1.0f));
	gas_registers(0, true);
	depth_quad(c, 1.0f);
}

static void t_gas_shade(kat_ctx* c, int p)
{
	gas_shade(c, p, true);
}

// Accumulation of a quad over the left (dense) or the right half, its red channel the density
static void gas_quad(kat_ctx* c, bool dense)
{
	static const float cols[2][4][4] = {
		{ { 0.2f, 0, 0, 1 }, { 0.9f, 0, 0, 1 }, { 1.0f, 0, 0, 1 }, { 0.4f, 0, 0, 1 } },
		{ { 0.1f, 0, 0, 1 }, { 0.3f, 0, 0, 1 }, { 0.4f, 0, 0, 1 }, { 0.2f, 0, 0, 1 } },
	};
	const float x0 = dense ? -1.0f : 0.0f;
	kat_quad4(c, x0, -1, x0 + 1, 1, -0.5f, cols[dense ? 0 : 1]);
}

// The accumulation maximum fed back through GSP. GAS_ACCMAX_FEEDBACK (0x125) holds the largest density the accumulation
// wrote since the last write to it. When a list submitted with GX_CMDLIST_UPDATE_GAS_ACC completes, GSP writes its
// reciprocal to GAS_ACCMAX. The test sets GAS_ACCMAX to 1/0.6 first, and a second list shades as
// gas.shade.plain_density without writing it. p 0 the dense half with the flag, 1 the dense half, a write to 0x125, the
// light half, with the flag, 2 as 1 without the write (the maximum of both), 3 as 0 without the flag, 4 as 1 with 0x125
// written while the fragment operation is the normal one, 5 as 3 with writes of the fog colour first
// On hardware, the gas colour LUT writes that come too soon after the first write to the fog and gas registers that
// follows an accumulation are lost. 8 writes in between were enough, writes before that first one do not help
static void t_gas_feedback(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, 0, 0x600000);
	reg(GPUREG_GAS_ACCMAX, f32tof16(0.6f));
	reg(GPUREG_COLOR_OPERATION, 0xE40100 | 1);
	reg(GPUREG_GAS_ACCMAX_FEEDBACK, 0);
	reg(GPUREG_GAS_DELTAZ_DEPTH, 0x100 | (1 << 24));
	gas_quad(c, true);
	if (p == 4)
		reg(GPUREG_COLOR_OPERATION, 0xE40100);
	if (p == 1 || p == 4)
		reg(GPUREG_GAS_ACCMAX_FEEDBACK, 0);
	if (p == 4)
		reg(GPUREG_COLOR_OPERATION, 0xE40100 | 1);
	if (p == 1 || p == 2 || p == 4)
		gas_quad(c, false);
	if (p != 3 && p != 5)
		c->submit_flags = GX_CMDLIST_UPDATE_GAS_ACC;
	gpu_submit(c);
	reg(GPUREG_COLOR_OPERATION, 0xE40100);
	if (p == 5)
		for (int i = 0; i < 32; i++)
			reg(GPUREG_FOG_COLOR, 0);
	gas_shade(c, 0, false);
}

void kat_register_fog(void)
{
	char id[KAT_ID_LEN];
	// A quad whose depth runs from near to far
	static const char* fog[8] = { "plain",    "flip",        "curve", "w_buffer", "scale_offset",
		                          "zero_lut", "curve_ports", "noise" };
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fog.lut.%s", fog[i]);
		kat_add(id, t_fog, i);
	}
	static const char* linear[6] = { "plain", "flip", "clamp", "w_buffer", "lut_ignored", "scale_offset" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "fog.linear.%s", linear[i]);
		kat_add(id, t_fog_linear, i);
	}
	static const u8 fog_modes[4] = { 2, 3, 4, 6 };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "fog.mode%d", fog_modes[i]);
		kat_add(id, t_fog_mode, fog_modes[i]);
	}
	static const char* acc[6] = { "never", "always", "greater", "less", "less_d16", "always_large_delta" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "gas.accumulate.%s", acc[i]);
		kat_add(id, t_gas_acc, i);
	}
	// Densities from texture 0 through stage 5
	static const char* shade[6] = { "plain_density", "depth_density", "light_factor", "light_factor_z",
		                            "negative_plain", "negative_depth" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "gas.shade.%s", shade[i]);
		kat_add(id, t_gas_shade, i);
	}
	static const char* feedback[6] = { "update", "reset", "keep", "no_flag_lut_immediate", "reset_outside",
		                              "no_flag_lut_delayed" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "gas.feedback.%s", feedback[i]);
		kat_add(id, t_gas_feedback, i);
	}
}
