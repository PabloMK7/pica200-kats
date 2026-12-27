// Fragment operations, with the alpha test, depth test and writes, stencil test, operations and masks, blending (every
// equation and factor), logic operations, colour write masks and shadow map rendering. The destination is a shape
// texture drawn first, the source a primary colour gradient with alpha
#include <stdio.h>
#include <string.h>
#include "kat.h"

enum { F_NEVER, F_ALWAYS, F_EQUAL, F_NOTEQUAL, F_LESS, F_LEQUAL, F_GREATER, F_GEQUAL };
static const char* FUNCS[8] = { "never", "always", "equal", "notequal", "less", "lequal", "greater", "gequal" };

static const float SRC_COLS[4][4] = {
	{ 1.0f, 0.1f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.3f, 0.35f }, { 0.2f, 0.0f, 1.0f, 1.0f }, { 0.9f, 0.9f, 0.9f, 0.7f },
};

// The shape destination, drawn with blending as a plain copy
static void destination(kat_ctx* c)
{
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, 0xD0);
	kat_tex_bind(0, &t, 0, 0, 0);
	kat_tex_units(1, false, false, 0);
	kat_tev_replace(SRC_TEX0);
	kat_quad(c, -1, -1, 1, 1, -0.5f, SRC_COLS[0]);
	kat_tex_units(0, false, false, 0);
	kat_tev_replace(SRC_PRIMARY);
}

// A quad whose depth runs over 0.1..0.9 between the corners, colour gradient
static void depth_quad(kat_ctx* c, const float z[4])
{
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		memset(&v[i], 0, sizeof(v[i]));
		v[i].pos[0] = xs[k];
		v[i].pos[1] = ys[k];
		v[i].pos[2] = z[k];
		v[i].pos[3] = 1.0f;
		memcpy(v[i].col, SRC_COLS[k], 16);
		v[i].quat[3] = 1.0f;
		v[i].view[2] = 1.0f;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}
static const float Z_GRADIENT[4] = { -0.1f, -0.9f, -0.6f, -0.3f };

static void depth_color_mask(bool test, u32 func, u32 color_mask, bool depth_write)
{
	reg(GPUREG_DEPTH_COLOR_MASK, test | (func << 4) | (color_mask << 8) | (depth_write << 12));
}

static void t_alpha(kat_ctx* c, int f)
{
	destination(c);
	reg(GPUREG_FRAGOP_ALPHA_TEST, 1 | (f << 4) | (0x80 << 8));
	kat_quad4(c, -1, -1, 1, 1, -0.5f, SRC_COLS);
}

// Depth function f against a buffer filled with 0.5, writes on, D24S8 (p < 8), then D16 and D24 with less, writes
// off, and equal against the same geometry drawn first
static void t_depth(kat_ctx* c, int p)
{
	const u32 fmt = p == 8 ? KAT_D16 : p == 9 ? KAT_D24 : KAT_D24S8;
	kat_target(c, KAT_RGBA8, fmt, 32, 32, KAT_CLEAR, fmt == KAT_D16 ? 0x8000 : 0x800000);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ fmt == KAT_D16 ? 2 : 0x200, 4 };
	if (p == 11)
	{
		depth_color_mask(true, F_ALWAYS, 0, true);
		depth_quad(c, Z_GRADIENT);
		depth_color_mask(true, F_EQUAL, 0xF, true);
		depth_quad(c, Z_GRADIENT);
		return;
	}
	const u32 f = p < 8 ? (u32)p : F_LESS;
	depth_color_mask(true, p == 10 ? F_ALWAYS : f, 0xF, p != 10);
	depth_quad(c, Z_GRADIENT);
}

// Stencil set to 0x10, 0x80, 0xF0, 0x55 in the four quadrants (REPLACE with colour writes off)
static void stencil_quadrants(kat_ctx* c)
{
	static const u8 refs[4] = { 0x10, 0x80, 0xF0, 0x55 };
	depth_color_mask(false, F_ALWAYS, 0, false);
	reg(GPUREG_STENCIL_OP, 2 << 8);
	for (int q = 0; q < 4; q++)
	{
		reg(GPUREG_STENCIL_TEST, 1 | (F_ALWAYS << 4) | (0xFF << 8) | ((u32)refs[q] << 16) | (0xFFu << 24));
		const float x0 = q & 1 ? 0 : -1, y0 = q & 2 ? 0 : -1;
		kat_quad(c, x0, y0, x0 + 1, y0 + 1, -0.5f, SRC_COLS[0]);
	}
	depth_color_mask(true, F_ALWAYS, 0xF, false);
}

// p 0-7 stencil function against ref 0x80, 8-15 each operation on pass (always), 16 compare mask 0x0F, 17 write mask
// 0x3C with INCR, 18 fail operation INVERT (less fails), 19 depth fail with INCR_WRAP
static void t_stencil(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x800000);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 4 };
	destination(c);
	stencil_quadrants(c);
	u32 func = F_ALWAYS, fail = 0, zfail = 0, zpass = 0, wmask = 0xFF, cmask = 0xFF, ref = 0x80;
	if (p < 8)
		func = p;
	else if (p < 16)
		zpass = p - 8;
	else if (p == 16)
		func = F_EQUAL, cmask = 0x0F, ref = 0x30; // 0x10 and 0xF0 agree on the low nibble 0
	else if (p == 17)
		zpass = 3, wmask = 0x3C;
	else if (p == 18)
		func = F_LESS, fail = 5;
	else
	{
		zfail = 6;
		depth_color_mask(true, F_GREATER, 0xF, false);
	}
	reg(GPUREG_STENCIL_TEST, 1 | (func << 4) | (wmask << 8) | (ref << 16) | (cmask << 24));
	reg(GPUREG_STENCIL_OP, fail | (zfail << 4) | (zpass << 8));
	depth_quad(c, Z_GRADIENT);
}

// p 0-4 equations with SRC_ALPHA and ONE_MINUS_SRC_ALPHA, 5-19 each factor as source (destination ZERO), 20-34 each
// factor as destination (source ZERO), 35 separate RGB and alpha, 36-38 the undefined equations 5-7, 39 and 40 the
// undefined factor 15 as source and destination
static void t_blend(kat_ctx* c, int p)
{
	destination(c);
	reg(GPUREG_BLEND_COLOR, 0x40C08020);
	u32 eq = 0, eqa = 0, src = 6, dst = 7, srca = 6, dsta = 7;
	if (p < 5)
		eq = eqa = p;
	else if (p < 20)
		src = srca = p - 5, dst = dsta = 0;
	else if (p < 35)
		src = srca = 0, dst = dsta = p - 20;
	else if (p == 39)
		src = srca = 15, dst = dsta = 0;
	else if (p == 40)
		src = srca = 0, dst = dsta = 15;
	else if (p > 35)
		eq = eqa = p - 31;
	else
		eq = 0, eqa = 4, src = 4, dst = 10, srca = 1, dsta = 1;
	reg(GPUREG_BLEND_FUNC, eq | (eqa << 8) | (src << 16) | (dst << 20) | (srca << 24) | (dsta << 28));
	kat_quad4(c, -1, -1, 1, 1, -0.5f, SRC_COLS);
}

// The undefined fragment operation mode 2, with the blending of fragop.blend.eq.add
static void t_mode2(kat_ctx* c, int p)
{
	destination(c);
	reg(GPUREG_COLOR_OPERATION, 0xE40100 | p);
	reg(GPUREG_BLEND_FUNC, (6 << 16) | (7 << 20) | (6 << 24) | (7u << 28));
	kat_quad4(c, -1, -1, 1, 1, -0.5f, SRC_COLS);
}

// The source is another shape texture and not a gradient, because logic operations turn a rounding difference of 1 into
// many bits
static void t_logic(kat_ctx* c, int op)
{
	destination(c);
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, 0xD1);
	kat_tex_bind(0, &t, 0, 0, 0);
	kat_tex_units(1, false, false, 0);
	kat_tev_replace(SRC_TEX0);
	reg(GPUREG_COLOR_OPERATION, 0xE40000);
	reg(GPUREG_LOGIC_OP, op);
	kat_quad(c, -1, -1, 1, 1, -0.5f, SRC_COLS[0]);
}

static const u8 MASKS[6] = { 0x1, 0x2, 0x4, 0x8, 0x5, 0x0 };
static void t_mask(kat_ctx* c, int p)
{
	destination(c);
	depth_color_mask(false, F_ALWAYS, MASKS[p], false);
	kat_quad4(c, -1, -1, 1, 1, -0.5f, SRC_COLS);
}

// Shadow map rendering into an RGBA8 buffer filled with the farthest depth and full density. p 0 opaque occluders
// (green 0), 1 translucent (green as density), 2 both overlapping, 3 translucent with other penumbra constants, 4 and 5
// the intensity levels
static void t_shadow(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 32, 32, 0xFFFFFFFF, 0);
	c->color_kind = KAT_BUF_SHADOW;
	reg(GPUREG_COLOR_OPERATION, 0xE40100 | 3);
	if (p >= 4)
	{
		// 256 flat cells of 1x4 pixels, cell v with green v, the attenuation linear term -0 (the baseline) or +0
		if (p == 5)
			reg(GPUREG_FRAGOP_SHADOW, f32tof16(1.0f));
		for (int v = 0; v < 256; v++)
		{
			const float g = (v + 0.25f) * 513 / 131072.0f, col[4] = { 0, g, 0, 1 };
			const float x0 = -1.0f + (v % 32) / 16.0f, y0 = -1.0f + (v / 32) / 4.0f;
			kat_quad(c, x0, y0, x0 + 1.0f / 16, y0 + 0.25f, -0.5f, col);
		}
		return;
	}
	if (p == 3)
		reg(GPUREG_FRAGOP_SHADOW, f32tof16(0.5f) | (f32tof16(2.0f) << 16));
	static const float z1[4] = { -0.3f, -0.7f, -0.5f, -0.2f }, z2[4] = { -0.6f, -0.1f, -0.4f, -0.8f };
	const float opaque[4] = { 1, 0, 1, 1 }, translucent[4] = { 0.2f, 0.6f, 0.1f, 1 };
	u32 first;
	for (int q = 0; q < 2; q++)
	{
		const bool trans = p == 1 || p == 3 || (p == 2 && q == 1);
		const float* z = q ? z2 : z1;
		kat_vtx* v = kat_vtx_alloc(c, 3, &first);
		const float pos[2][3][2] = { { { -0.9f, -0.9f }, { 0.8f, -0.6f }, { -0.4f, 0.9f } },
			                         { { 0.9f, 0.9f }, { -0.8f, 0.5f }, { 0.3f, -0.9f } } };
		for (int k = 0; k < 3; k++)
		{
			memset(&v[k], 0, sizeof(v[k]));
			v[k].pos[0] = pos[q][k][0];
			v[k].pos[1] = pos[q][k][1];
			v[k].pos[2] = z[k];
			v[k].pos[3] = 1.0f;
			memcpy(v[k].col, trans ? translucent : opaque, 16);
			v[k].col[1] *= 0.5f + 0.5f * k;
			v[k].quat[3] = 1.0f;
			v[k].view[2] = 1.0f;
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
	}
}

// The depth test off with writes on, which according to 3dbrew behaves as the function always. p 0 function never, 1
// less against a buffer of 0.5
// p 2 has the stencil test off with a replace operation on every outcome
static void t_test_off(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x40800000);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 4 };
	destination(c);
	if (p < 2)
		depth_color_mask(false, p == 0 ? F_NEVER : F_LESS, 0xF, true);
	else
	{
		reg(GPUREG_STENCIL_TEST, 0 | (F_ALWAYS << 4) | (0xFF << 8) | (0xA5 << 16) | (0xFFu << 24));
		reg(GPUREG_STENCIL_OP, 2 | (2 << 4) | (2 << 8));
	}
	depth_quad(c, Z_GRADIENT);
}

// Stencil operations at the ends of the range, over quadrants of 0x00, 0xFF, 0x01 and 0xFE. p 0 INCR, 1 DECR, 2
// INCR_WRAP, 3 DECR_WRAP on pass
static void t_stencil_edge(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x800000);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 4 };
	destination(c);
	static const u8 refs[4] = { 0x00, 0xFF, 0x01, 0xFE };
	depth_color_mask(false, F_ALWAYS, 0, false);
	reg(GPUREG_STENCIL_OP, 2 << 8);
	for (int q = 0; q < 4; q++)
	{
		reg(GPUREG_STENCIL_TEST, 1 | (F_ALWAYS << 4) | (0xFF << 8) | ((u32)refs[q] << 16) | (0xFFu << 24));
		const float x0 = q & 1 ? 0 : -1, y0 = q & 2 ? 0 : -1;
		kat_quad(c, x0, y0, x0 + 1, y0 + 1, -0.5f, SRC_COLS[0]);
	}
	depth_color_mask(true, F_ALWAYS, 0xF, false);
	static const u32 ops[4] = { 3, 4, 6, 7 };
	reg(GPUREG_STENCIL_TEST, 1 | (F_ALWAYS << 4) | (0xFF << 8) | (0xFFu << 24));
	reg(GPUREG_STENCIL_OP, ops[p] << 8);
	depth_quad(c, Z_GRADIENT);
}

void kat_register_fragop(void)
{
	char id[KAT_ID_LEN];
	// Over a shape destination unless listed otherwise
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fragop.alpha.%s", FUNCS[i]);
		kat_add(id, t_alpha, i);
	}

	// Against a buffer of 0.5, D24S8 unless listed otherwise
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fragop.depth.func.%s", FUNCS[i]);
		kat_add(id, t_depth, i);
	}
	static const char* depth[4] = { "d16_less", "d24_less", "write_off", "equal_same_geometry" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "fragop.depth.%s", depth[i]);
		kat_add(id, t_depth, 8 + i);
	}
	kat_add("fragop.depth.test_off.never_write", t_test_off, 0);
	kat_add("fragop.depth.test_off.less_write", t_test_off, 1);

	// Over quadrants of stencil 0x10, 0x80, 0xF0 and 0x55, ref 0x80, masks 0xFF and a pass on every outcome unless
	// listed otherwise
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fragop.stencil.func.%s", FUNCS[i]);
		kat_add(id, t_stencil, i);
	}
	// Keep is fragop.stencil.func.always
	static const char* ops[8] = { "keep", "zero", "replace", "incr", "decr", "invert", "incr_wrap", "decr_wrap" };
	for (int i = 1; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fragop.stencil.op.%s", ops[i]);
		kat_add(id, t_stencil, 8 + i);
	}
	static const char* stencil[4] = { "compare_mask", "write_mask", "fail_op", "zfail_op" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "fragop.stencil.%s", stencil[i]);
		kat_add(id, t_stencil, 16 + i);
	}
	kat_add("fragop.stencil.test_off.replace", t_test_off, 2);
	// Over quadrants of stencil 0x00, 0xFF, 0x01 and 0xFE
	static const char* limits[4] = { "incr", "decr", "incr_wrap", "decr_wrap" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "fragop.stencil.limits.%s", limits[i]);
		kat_add(id, t_stencil_edge, i);
	}

	// Equations with source alpha and one minus source alpha, factors against zero on the other side
	static const char* eqs[5] = { "add", "subtract", "reverse_subtract", "min", "max" };
	for (int i = 0; i < 5; i++)
	{
		snprintf(id, sizeof(id), "fragop.blend.eq.%s", eqs[i]);
		kat_add(id, t_blend, i);
	}
	for (int i = 5; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fragop.blend.eq.mode%d", i);
		kat_add(id, t_blend, 31 + i);
	}
	static const char* factors[15] = { "zero", "one", "src_color", "inv_src_color", "dst_color", "inv_dst_color",
	                                   "src_alpha", "inv_src_alpha", "dst_alpha", "inv_dst_alpha", "const_color",
	                                   "inv_const_color", "const_alpha", "inv_const_alpha", "src_alpha_saturate" };
	for (int i = 0; i < 15; i++)
	{
		snprintf(id, sizeof(id), "fragop.blend.src.%s", factors[i]);
		kat_add(id, t_blend, 5 + i);
	}
	kat_add("fragop.blend.src.mode15", t_blend, 39);
	// Zero is fragop.blend.src.zero
	for (int i = 1; i < 15; i++)
	{
		snprintf(id, sizeof(id), "fragop.blend.dst.%s", factors[i]);
		kat_add(id, t_blend, 20 + i);
	}
	kat_add("fragop.blend.dst.mode15", t_blend, 40);
	kat_add("fragop.blend.separate_alpha", t_blend, 35);

	// A shape source over a shape destination
	static const char* logic[16] = { "clear", "and", "and_reverse", "copy", "set", "copy_inverted", "noop",
	                                 "invert", "nand", "or", "nor", "xor", "equiv", "and_inverted", "or_reverse",
	                                 "or_inverted" };
	for (int i = 0; i < 16; i++)
	{
		snprintf(id, sizeof(id), "fragop.logic.%s", logic[i]);
		kat_add(id, t_logic, i);
	}

	static const char* masks[6] = { "r", "g", "b", "a", "rb", "none" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "fragop.color_mask.%s", masks[i]);
		kat_add(id, t_mask, i);
	}

	// Into an RGBA8 buffer of the farthest depth and full density
	static const char* shadows[4] = { "opaque", "translucent", "mixed", "penumbra" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "fragop.shadow.%s", shadows[i]);
		kat_add(id, t_shadow, i);
	}
	kat_add("fragop.shadow.levels", t_shadow, 4);
	kat_add("fragop.shadow.levels_pos0", t_shadow, 5);
	kat_add("fragop.mode2", t_mode2, 2);
}
