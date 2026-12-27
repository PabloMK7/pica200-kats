// Procedural texture (texture 3), with the ten combiners, five clamps, shifts, noise, filters, colour LUT offset and
// width, separate alpha, the coordinate sources and the writes to its tables. The colour LUT is a smooth palette, the
// map LUTs smooth curves whose deltas are the step to the next entry
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "kat.h"

#define REG_PROCTEX_NOISE_U 0x0A9
#define REG_PROCTEX_NOISE_V 0x0AA
#define REG_PROCTEX_NOISE_FREQ 0x0AB
#define REG_PROCTEX_LUT 0x0AC
#define REG_PROCTEX_LUT_INDEX 0x0AF
#define REG_PROCTEX_LUT_DATA 0x0B0
enum { T_NOISE = 0, T_COLOR_MAP = 2, T_ALPHA_MAP = 3, T_COLOR = 4, T_COLOR_DIFF = 5 };

// How proctex.table_write.* writes the tables, with the burst length or the eight data ports in turn, a second palette
// (inverted colours) and no table writes in pt_draw
static u32 burst = 128;
static bool ports, palette_b, keep_tables;

static void table(u32 t, const u32* data, u32 n)
{
	reg(REG_PROCTEX_LUT_INDEX, t << 8);
	if (ports)
		kat_lut_ports(REG_PROCTEX_LUT_DATA, data, n);
	else
		for (u32 i = 0; i < n; i += burst)
			GPUCMD_AddWrites(REG_PROCTEX_LUT_DATA, &data[i], n - i < burst ? n - i : burst);
}

// 128 entries of f over 0..1, each a 12-bit value and a 12-bit two's complement difference to the next entry
static void value_table(u32 t, float (*f)(float))
{
	static u32 d[128];
	for (int i = 0; i < 128; i++)
	{
		const float v = f(i / 128.0f), n = f((i + 1) / 128.0f);
		const s32 iv = (s32)(v * 4095.0f + 0.5f), in = (s32)(n * 4095.0f + 0.5f);
		d[i] = (u32)iv | (((u32)(in - iv) & 0xFFF) << 12);
	}
	table(t, d, 128);
}

static float map_curve(float x)
{
	return 0.5f - 0.45f * cosf(3.3f * x);
}
static float alpha_curve(float x)
{
	return x * x;
}
static float noise_curve(float x)
{
	// The smoothstep usual for noise tables
	return x * x * (3.0f - 2.0f * x);
}

static void color_tables(void)
{
	static u32 col[256], diff[256];
	u8 c[257][4];
	for (int i = 0; i <= 256; i++)
	{
		const float x = i / 256.0f;
		// Fast enough that a few entries already differ well
		c[i][0] = (u8)(127.5f + 127.0f * sinf(0.4f * i));
		c[i][1] = (u8)(127.5f + 127.0f * sinf(0.27f * i + 1.0f));
		c[i][2] = (u8)(255.0f * x);
		c[i][3] = (u8)(255.0f - 200.0f * x);
		if (palette_b)
			for (int k = 0; k < 3; k++)
				c[i][k] = 255 - c[i][k];
	}
	for (int i = 0; i < 256; i++)
	{
		col[i] = c[i][0] | (c[i][1] << 8) | (c[i][2] << 16) | ((u32)c[i][3] << 24);
		diff[i] = 0;
		for (int k = 0; k < 4; k++)
			diff[i] |= ((u32)((c[i + 1][k] - c[i][k]) / 2) & 0xFF) << (8 * k);
	}
	table(T_COLOR, col, 256);
	table(T_COLOR_DIFF, diff, 256);
}

void kat_proctex_tables(void)
{
	value_table(T_NOISE, noise_curve);
	value_table(T_COLOR_MAP, map_curve);
	value_table(T_ALPHA_MAP, alpha_curve);
	color_tables();
}

typedef struct {
	u32 u_clamp, v_clamp, rgb, alpha;
	bool separate, noise;
	u32 u_shift, v_shift;
	u32 filter, width, offset;
	u32 coord;
	float u0, v0, u1, v1;
} pt_t;

static pt_t pt_default(void)
{
	pt_t p = { .u_clamp = 1, .v_clamp = 1, .rgb = 4, .alpha = 4, .filter = 1, .width = 128, .u0 = 0, .v0 = 0,
		       .u1 = 1, .v1 = 1 };
	return p;
}

static void pt_draw(kat_ctx* c, const pt_t* p)
{
	reg(REG_PROCTEX0, p->u_clamp | (p->v_clamp << 3) | (p->rgb << 6) | (p->alpha << 10) | (p->separate << 14) |
	                      (p->noise << 15) | (p->u_shift << 16) | (p->v_shift << 18));
	// Amplitude 0.25 (fixed 1.3.12), phases 0.3 and 0.1, frequencies 0.4 and 0.7
	reg(REG_PROCTEX_NOISE_U, 0x400 | (f32tof16(0.3f) << 16));
	reg(REG_PROCTEX_NOISE_V, 0x300 | (f32tof16(0.1f) << 16));
	reg(REG_PROCTEX_NOISE_FREQ, f32tof16(0.4f) | (f32tof16(0.7f) << 16));
	reg(REG_PROCTEX_LUT, p->filter | (p->width << 11));
	reg(REG_PROCTEX5, p->offset);
	// The table writes are lost while texture 3 is disabled (t_table_write), so it is enabled first
	kat_tex_units(0, false, true, p->coord);
	if (!keep_tables)
		kat_proctex_tables();
	kat_tev_replace(SRC_TEX3);
	kat_quad_tc q;
	kat_quad_uv(&q, p->u0, p->v0, p->u1, p->v1);
	for (int k = 0; k < 4; k++)
	{
		// Coordinates 1 and 2 run the other way, to tell the sources apart
		q.tc12[k][0] = p->u1 + p->u0 - q.tc12[k][0];
		q.tc12[k][3] = p->v1 + p->v0 - q.tc12[k][3];
	}
	kat_draw_tc(c, -1, -1, 1, 1, &q);
}

static void t_combiner(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.rgb = i;
	// The undefined values also as the alpha combiner
	if (i > 9)
		p.separate = true, p.alpha = i;
	pt_draw(c, &p);
}

// Clamp mode i on u and v, coordinates -1.5..2.5
static void t_clamp(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.u_clamp = p.v_clamp = i;
	p.rgb = 0;
	p.u0 = p.v0 = -1.5f;
	p.u1 = p.v1 = 2.5f;
	if (i >= 4)
		p.rgb = 4; // pulse on both axes shows in the sum, and so do the undefined modes
	pt_draw(c, &p);
}

// p 0 odd on u, 1 even on v, 2 odd on u with mirrored repeat, 3 even on both with symmetrical repeat, 4 the undefined
// shift 3 on both with symmetrical repeat
static void t_shift(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.u0 = p.v0 = 0;
	p.u1 = p.v1 = 4;
	p.u_clamp = p.v_clamp = i == 2 ? 3 : 2;
	p.u_shift = i == 0 || i == 2 ? 1 : i == 3 ? 2 : i == 4 ? 3 : 0;
	p.v_shift = i == 1 || i == 3 ? 2 : i == 4 ? 3 : 0;
	pt_draw(c, &p);
}

static void t_noise(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.noise = true;
	p.u_clamp = p.v_clamp = 2;
	p.u1 = p.v1 = i == 1 ? 3.0f : 1.0f;
	p.rgb = i == 2 ? 6 : 4;
	pt_draw(c, &p);
}

void kat_proctex_setup(u32 units)
{
	reg(REG_PROCTEX0, 1 | (1 << 3) | (4 << 6) | (4 << 10));
	reg(REG_PROCTEX_LUT, 1 | (128 << 11));
	reg(REG_PROCTEX5, 0);
	kat_tex_units(units, false, true, 0);
	kat_proctex_tables();
}

// Filter mode i, 6 and 7 undefined. The mipmap modes take level 0 without mipmap data
static void t_filter(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.filter = i;
	p.width = 16;
	pt_draw(c, &p);
}

// The filters that mix two mipmap levels, 4 and 5, with an alpha combiner of its own
static void t_filter_alpha(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.filter = i;
	p.width = 16;
	p.separate = true;
	p.alpha = 0;
	pt_draw(c, &p);
}

// Colour LUT offset and width, p 0 offset 64 width 64, 1 offset 200 width 32, 2 offset 128 width 128. Width 0 is left
// out, because Azahar's software renderer reads outside the table with it
static void t_lut(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.offset = i == 0 ? 64 : i == 1 ? 200 : 128;
	p.width = i == 0 ? 64 : i == 1 ? 32 : 128;
	pt_draw(c, &p);
}

// Separate alpha with combiner i for alpha (and Add for colour)
static void t_alpha(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.separate = true;
	p.alpha = i;
	pt_draw(c, &p);
}

static void t_coord(kat_ctx* c, int i)
{
	pt_t p = pt_default();
	p.coord = i;
	// Coordinate 2 is mirrored in v only, which U does not show
	p.rgb = i >= 2 ? 4 : 0;
	pt_draw(c, &p);
}

// On hardware, table writes are lost while texture 3 is disabled, whatever the burst length
// Palette A is written with texture 3 on, then palette B with it off (p 0 bursts of 128, 1 bursts of 8) or on (2 bursts
// of 128, 3 the eight data ports in turn), then texture 3 draws
static void t_setup(kat_ctx* c, int i)
{
	kat_tex_units(0, false, true, 0);
	kat_proctex_tables();
	if (i < 2)
		kat_tex_units(0, false, false, 0);
	burst = i == 1 ? 8 : 128;
	ports = i == 3;
	palette_b = true;
	color_tables();
	burst = 128;
	ports = false;
	palette_b = false;
	keep_tables = true;
	pt_t p = pt_default();
	p.rgb = 0;
	pt_draw(c, &p);
	keep_tables = false;
}

// A write of ones to the undefined table p, after the tables of a draw with noise and separate alpha, which uses
// them all
static void t_table_mode(kat_ctx* c, int p)
{
	static u32 ones[256];
	memset(ones, 0xFF, sizeof(ones));
	kat_tex_units(0, false, true, 0);
	kat_proctex_tables();
	table(p, ones, 256);
	keep_tables = true;
	pt_t pt = pt_default();
	pt.noise = true;
	pt.separate = true;
	pt.u_clamp = pt.v_clamp = 2;
	pt_draw(c, &pt);
	keep_tables = false;
}

void kat_register_proctex(void)
{
	char id[KAT_ID_LEN];
	// Texture 3 replaces the colour. Clamp to edge, the add combiner, linear filter and a 128 entry colour LUT unless
	// listed otherwise. libctru's GPUREG_TEXUNIT3_PROCTEX4 and 5 are 0x0AC and 0x0AD
	static const char* comb[10] = { "u", "u2", "v", "v2", "add", "add2", "sqrt_add2", "min", "max", "rmax" };
	for (int i = 0; i < 10; i++)
	{
		snprintf(id, sizeof(id), "proctex.combiner.%s", comb[i]);
		kat_add(id, t_combiner, i);
	}
	for (int i = 10; i < 16; i++)
	{
		snprintf(id, sizeof(id), "proctex.combiner.mode%d", i);
		kat_add(id, t_combiner, i);
	}
	for (int i = 0; i < 10; i += 3)
	{
		snprintf(id, sizeof(id), "proctex.separate_alpha.%s", comb[i]);
		kat_add(id, t_alpha, i);
	}
	static const char* clamps[5] = { "to_zero", "to_edge", "symmetrical_repeat", "mirrored_repeat", "pulse" };
	for (int i = 0; i < 5; i++)
	{
		snprintf(id, sizeof(id), "proctex.clamp.%s", clamps[i]);
		kat_add(id, t_clamp, i);
	}
	for (int i = 5; i < 8; i++)
	{
		snprintf(id, sizeof(id), "proctex.clamp.mode%d", i);
		kat_add(id, t_clamp, i);
	}
	static const char* shifts[4] = { "odd_u", "even_v", "odd_u_mirrored", "even_both" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "proctex.shift.%s", shifts[i]);
		kat_add(id, t_shift, i);
	}
	kat_add("proctex.shift.mode3", t_shift, 4);
	static const char* noise[3] = { "plain", "high_frequency", "sqrt_add2" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "proctex.noise.%s", noise[i]);
		kat_add(id, t_noise, i);
	}
	static const char* filters[6] = { "nearest", "linear", "nearest_mip_nearest", "linear_mip_nearest",
	                                  "nearest_mip_linear", "linear_mip_linear" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "proctex.filter.%s", filters[i]);
		kat_add(id, t_filter, i);
	}
	for (int i = 6; i < 8; i++)
	{
		snprintf(id, sizeof(id), "proctex.filter.mode%d", i);
		kat_add(id, t_filter, i);
	}
	for (int i = 4; i < 6; i++)
	{
		snprintf(id, sizeof(id), "proctex.filter.alpha_%s", filters[i]);
		kat_add(id, t_filter_alpha, i);
	}
	static const char* luts[3] = { "offset64_width64", "offset200_width32", "offset128_width128" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "proctex.lut.%s", luts[i]);
		kat_add(id, t_lut, i);
	}
	// Coordinate 0 is proctex.combiner.u
	for (int i = 1; i < 3; i++)
	{
		snprintf(id, sizeof(id), "proctex.coord.%d", i);
		kat_add(id, t_coord, i);
	}
	kat_add("proctex.coord.mode3", t_coord, 3);
	static const char* setup[4] = { "off_burst128", "off_burst8", "on_burst128", "on_ports" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "proctex.table_write.%s", setup[i]);
		kat_add(id, t_setup, i);
	}
	for (int i = 1; i < 16; i++)
	{
		if (i >= 2 && i <= 5)
			continue;
		snprintf(id, sizeof(id), "proctex.table_write.table%d", i);
		kat_add(id, t_table_mode, i);
	}
}
