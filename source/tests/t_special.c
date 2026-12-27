// Position values in one component of vertex 1 of a triangle, NaN, infinities, denormals and values past the f24 range.
// attribute gives them as float32 vertex data, which the loader converts to f24. uniform writes them in the vertex
// shader from a uniform uploaded as raw f24, so f24 denormals and NaNs reach the rasterizer as they are. normal is the
// same triangle with its own values. Several of the others hang the GPU on hardware
// Then the vertex shader outputs written more than once (vs.output)
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "vsasm.h"

typedef struct {
	const char* name;
	u32 bits;
} special;

static const special LOAD[] = {
	{ "normal", 0 },              // the vertex keeps its value
	{ "nan", 0x7FC00000 },
	{ "nnan", 0xFFAA5500 },        // the u8 colour 00 55 AA FF read as a float (vinput.gap)
	{ "inf", 0x7F800000 },
	{ "ninf", 0xFF800000 },
	{ "denorm", 0x00000001 },
	{ "denorm_max", 0x007FFFFF },
	{ "tiny", 0x0DA24260 },        // 1e-30, below the smallest normal f24
	{ "huge", 0x5D5E0B6B },        // 1e18, finite in f24
	{ "over", 0x7149F2CA },        // 1e30, past the largest f24
};

// An f24 has the sign in bit 23, the exponent in bits 16-22 (bias 63) and the mantissa in bits 0-15
static const special SHADER[] = {
	{ "normal", 0 },
	{ "nan", 0x7F8000 },
	{ "inf", 0x7F0000 },
	{ "ninf", 0xFF0000 },
	{ "denorm", 0x000001 },
	{ "denorm_max", 0x00FFFF },
	{ "max", 0x7EFFFF },
	{ "zero", 0x000000 },
	{ "nzero", 0x800000 },
};

#define NLOAD (sizeof(LOAD) / sizeof(LOAD[0]))
#define NSHADER (sizeof(SHADER) / sizeof(SHADER[0]))
static const char COMP[4] = { 'x', 'y', 'z', 'w' };

// The lower left half of the target, with vertex 1 at the lower right corner and the colours red, green and blue. The
// scissor keeps a NaN x, which covers the whole window, inside the target
static kat_vtx* triangle(kat_ctx* c, u32* first)
{
	reg(GPUREG_SCISSORTEST_MODE, 3);
	reg(GPUREG_SCISSORTEST_POS, 0);
	reg(GPUREG_SCISSORTEST_DIM, (31u << 16) | 31);
	static const float pos[3][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 } };
	kat_vtx* v = kat_vtx_alloc(c, 3, first);
	for (int i = 0; i < 3; i++)
	{
		memset(&v[i], 0, sizeof(v[i]));
		v[i].pos[0] = pos[i][0];
		v[i].pos[1] = pos[i][1];
		v[i].pos[2] = -0.5f;
		v[i].pos[3] = 1.0f;
		v[i].col[i] = 1.0f;
		v[i].col[3] = 1.0f;
		v[i].tc0[0] = i == 1;
	}
	return v;
}

// p = component * NLOAD + value
static void t_load(kat_ctx* c, int p)
{
	const special* s = &LOAD[p % NLOAD];
	u32 first;
	kat_vtx* v = triangle(c, &first);
	if (p % NLOAD)
		memcpy(&v[1].pos[p / NLOAD], &s->bits, 4);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

static void uniform_f24(u32 index, u32 x, u32 y, u32 z, u32 w)
{
	const u32 packed[3] = { (z >> 16) | (w << 8), (y >> 8) | (z << 16), x | (y << 24) };
	reg(GPUREG_VSH_FLOATUNIFORM_CONFIG, index);
	GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA, packed, 3);
}

static void outmap_pos_col(void)
{
	reg(GPUREG_SH_OUTMAP_TOTAL, 2);
	reg(GPUREG_SH_OUTMAP_O0, 0x03020100);
	reg(GPUREG_SH_OUTMAP_O1, 0x0B0A0908);
	for (u32 i = 2; i < 7; i++)
		reg(GPUREG_SH_OUTMAP_O0 + i, 0x1F1F1F1F);
	reg(GPUREG_VSH_OUTMAP_MASK, 0x3);
	reg(GPUREG_VSH_OUTMAP_TOTAL1, 1);
	reg(GPUREG_VSH_OUTMAP_TOTAL2, 1);
	regm(GPUREG_PRIMITIVE_CONFIG, 0x1, 1);
}

// IFC taken by vertex 1 only (tc0.u = 1 against c80 = 0.5), or by every vertex (position w = 1). Returns the
// address to patch
static u32 ifc_begin(vsasm* a, bool all)
{
	const u32 d = vs_desc(a, NULL, NULL, all ? "wwww" : NULL, NULL);
	vs_cmp(a, CMP_LT, CMP_LT, C(80), all ? V(0) : V(2), IDX_NONE, d);
	return vs_flow_cond(a, OP_IFC, true, false, COND_X, 0, 0);
}

static void ifc_end(vsasm* a, u32 at)
{
	vs_patch(a, at, vs_here(a), 0);
}

static void common_uniforms(void)
{
	kat_uniform_f(80, 0.5f, 0.5f, 0.5f, 0.5f);
	kat_uniform_f(81, 1.0f, 1.0f, 1.0f, 1.0f);
	kat_uniform_f(82, 0.0f, 0.0f, -0.5f, 1.0f);
	kat_uniform_f(83, 1.0f, 1.0f, 1.0f, 1.0f);
}

// p = component * NSHADER + value. r0 = v0, then for vertex 1 (tc0.u = 1) the component from c90, then o0 = r0, so
// that every output component is written once (vs.output)
static void t_shader(kat_ctx* c, int p)
{
	const special* s = &SHADER[p % NSHADER];
	outmap_pos_col();
	common_uniforms();
	uniform_f24(90, s->bits, s->bits, s->bits, s->bits);

	static vsasm a;
	vs_init(&a);
	vs_mov(&a, R(0), NULL, V(0), NULL);
	if (p % NSHADER)
	{
		const char mask[2] = { COMP[p / NSHADER], 0 };
		const u32 at = ifc_begin(&a, false);
		vs_mov(&a, R(0), mask, C(90), NULL);
		ifc_end(&a, at);
	}
	vs_mov(&a, O(0), NULL, R(0), NULL);
	vs_mov(&a, O(1), NULL, V(1), NULL);
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);

	u32 first;
	triangle(c, &first);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

// Vertex shader output registers written more than once. c82 = (0, 0, -0.5, 1), c83 white. first.* write a register
// again after all its components were written, split.* before. hang.* write a whole register twice, after which the
// next draw hangs
// On hardware, a vertex shader write to an output register whose four components were all written is dropped, a write
// to one partly written is not. The geometry shader takes every write before an emit
enum {
	O_O0_X, O_O0_X_NOPS, O_O0_X_LAST, O_O1_X, O_O1_X_MAD, O_O1_IFC_ONE, O_O1_XY, O_O1_XYZ, O_SPLIT, O_SPLIT_OVERLAP,
	O_SPLIT_XY_TWICE, O_SPLIT_THEN_X, O_HANG_O1, O_HANG_O0, O_HANG_O1_NOPS, O_HANG_O1_ONE_VERTEX, O_HANG_TWO_DRAWS,
	O_HANG_UNMASKED, O_COUNT
};
static const char* O_NAMES[O_COUNT] = { "first.o0_x", "first.o0_x_nops", "first.o0_x_last", "first.o1_x",
	                                    "first.o1_x_mad", "first.o1_ifc_one", "first.o1_xy", "first.o1_xyz",
	                                    "split.o1", "split.o1_overlap", "split.o1_xy_twice", "split.o1_then_x",
	                                    "hang.o1", "hang.o0", "hang.o1_nops",
	                                    "hang.o1_one_vertex", "hang.two_draws", "hang.unmasked" };

// hang.two_draws with instructions between the two writes
// On hardware, the second draw hangs with up to 4 instructions between them
#define O_SPACED O_COUNT
static const struct { u8 count; bool mov; } SPACERS[] = {
	{ 4, false }, { 5, false }, { 4, true }, { 5, true },
};
#define NSPACERS (int)(sizeof(SPACERS) / sizeof(SPACERS[0]))

static void nops(vsasm* a, int n)
{
	for (int i = 0; i < n; i++)
		vs_simple(a, OP_NOP);
}

static void t_output(kat_ctx* c, int p)
{
	outmap_pos_col();
	common_uniforms();

	static vsasm a;
	vs_init(&a);
	if (p == O_SPLIT || p == O_SPLIT_OVERLAP)
	{
		vs_mov(&a, O(0), NULL, V(0), NULL);
		vs_mov(&a, O(1), "xy", V(1), NULL);
		vs_mov(&a, O(1), p == O_SPLIT ? "zw" : "yzw", C(83), NULL);
	}
	else if (p == O_SPLIT_XY_TWICE || p == O_SPLIT_THEN_X)
	{
		// xy twice before the register is complete, or x after xy and zw completed it
		vs_mov(&a, O(0), NULL, V(0), NULL);
		vs_mov(&a, O(1), "xy", V(1), NULL);
		if (p == O_SPLIT_XY_TWICE)
			vs_mov(&a, O(1), "xy", C(83), NULL);
		vs_mov(&a, O(1), "zw", V(1), NULL);
		if (p == O_SPLIT_THEN_X)
			vs_mov(&a, O(1), "x", C(83), NULL);
	}
	else if (p == O_O0_X || p == O_O0_X_NOPS || p == O_HANG_O0)
	{
		vs_mov(&a, O(0), NULL, V(0), NULL);
		if (p == O_O0_X_NOPS)
			nops(&a, 8);
		vs_mov(&a, O(0), p == O_HANG_O0 ? NULL : "x", C(82), NULL);
		vs_mov(&a, O(1), NULL, V(1), NULL);
	}
	else if (p == O_O0_X_LAST)
	{
		vs_mov(&a, O(0), NULL, V(0), NULL);
		vs_mov(&a, O(1), NULL, V(1), NULL);
		vs_mov(&a, O(0), "x", C(82), NULL);
	}
	else
	{
		vs_mov(&a, O(0), NULL, V(0), NULL);
		vs_mov(&a, O(1), NULL, V(1), NULL);
		switch (p)
		{
		case O_O1_X:
			vs_mov(&a, O(1), "x", C(83), NULL);
			break;
		case O_O1_X_MAD:
		{
			// o1.x = v1.x * 1 + 1
			vs_mov(&a, R(1), NULL, C(83), NULL);
			const u32 d = vs_desc(&a, "x", NULL, NULL, NULL);
			vs_mad(&a, false, O(1), V(1), C(83), R(1), IDX_NONE, d);
			break;
		}
		case O_O1_IFC_ONE:
		case O_HANG_O1_ONE_VERTEX:
		{
			const u32 at = ifc_begin(&a, false);
			vs_mov(&a, O(1), p == O_O1_IFC_ONE ? "x" : NULL, C(83), NULL);
			ifc_end(&a, at);
			break;
		}
		case O_O1_XY:
			vs_mov(&a, O(1), "xy", C(83), NULL);
			break;
		case O_O1_XYZ:
			vs_mov(&a, O(1), "xyz", C(83), NULL);
			break;
		case O_HANG_O1_NOPS:
			nops(&a, 8);
			vs_mov(&a, O(1), NULL, C(83), NULL);
			break;
		case O_HANG_UNMASKED:
			// o2 is outside the output mask
			vs_mov(&a, O(2), NULL, V(1), NULL);
			vs_mov(&a, O(2), NULL, C(83), NULL);
			break;
		default:
			for (int i = 0; p >= O_SPACED && i < SPACERS[p - O_SPACED].count; i++)
			{
				if (SPACERS[p - O_SPACED].mov)
					vs_mov(&a, R(1), NULL, V(0), NULL);
				else
					nops(&a, 1);
			}
			vs_mov(&a, O(1), NULL, C(83), NULL);
			break;
		}
	}
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);

	u32 first;
	triangle(c, &first);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
	if (p == O_HANG_TWO_DRAWS || p >= O_SPACED)
		kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

void kat_register_special_positions(void)
{
	char id[KAT_ID_LEN];
	// The values are vertex data, float32 from the loader and raw f24 from a uniform
	kat_add("raster.position_values.attribute.normal", t_load, 0);
	for (u32 k = 0; k < 4; k++)
		for (u32 i = 1; i < NLOAD; i++)
		{
			snprintf(id, sizeof(id), "raster.position_values.attribute.%c.%s", COMP[k], LOAD[i].name);
			kat_add(id, t_load, (int)(k * NLOAD + i));
		}
	kat_add("raster.position_values.uniform.normal", t_shader, 0);
	for (u32 k = 0; k < 4; k++)
		for (u32 i = 1; i < NSHADER; i++)
		{
			snprintf(id, sizeof(id), "raster.position_values.uniform.%c.%s", COMP[k], SHADER[i].name);
			kat_add(id, t_shader, (int)(k * NSHADER + i));
		}
}

void kat_register_vs_output(void)
{
	char id[KAT_ID_LEN];
	for (int i = 0; i < O_COUNT; i++)
	{
		snprintf(id, sizeof(id), "vs.output.%s", O_NAMES[i]);
		kat_add(id, t_output, i);
	}
	for (int i = 0; i < NSPACERS; i++)
	{
		snprintf(id, sizeof(id), "vs.output.hang.two_draws_%s%d", SPACERS[i].mov ? "mov" : "nop", SPACERS[i].count);
		kat_add(id, t_output, O_SPACED + i);
	}
}
