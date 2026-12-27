// Shader registers a program does not write or did not load, which are unwritten outputs, unwritten temporaries and
// input registers past the loaded attributes, in the vertex and the geometry shader. Every vertex carries a colour that
// encodes its index, so the image tells which earlier vertex or emit a stale value comes from
// A test that reads state only an earlier draw sets is undefined (ub). It draws a priming draw outside the viewport
// first, so that its image can be decoded. The others set that state at the start of their own draw
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "vsasm.h"

#define NV 48 // vertices of a vertex shader test, one triangle per 8x8 cell
#define NT 8  // input triangles of a geometry shader test

// The colour of vertex i, r = (i + 1) / 64, g 0.25 for the main draw and 0.75 for the priming draw, b = (i % 4) / 3
static void id_col(float col[4], int i, bool prime)
{
	col[0] = (i + 1) / 64.0f;
	col[1] = prime ? 0.75f : 0.25f;
	col[2] = (i % 4) / 3.0f;
	col[3] = 1.0f;
}

// Triangle t of a 4x4 grid of 8x8 cells, its lower left half, vertex k
static void cell_pos(float pos[4], int t, int k, bool prime)
{
	const float x0 = -1 + (t % 4) * 0.5f, y0 = -1 + (t / 4) * 0.5f;
	pos[0] = (prime ? 3.0f : 0.0f) + x0 + (k == 1 ? 0.5f : 0.0f);
	pos[1] = y0 + (k == 2 ? 0.5f : 0.0f);
	pos[2] = -0.5f;
	pos[3] = 1.0f;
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

// The standard loader with only the first n attributes, padding codes up to the stride of kat_vtx
static void attr_count(u32 n)
{
	u32 fmt_lo = 0;
	for (u32 i = 0; i < n; i++)
		fmt_lo |= GPU_ATTRIBFMT(i, 4, GPU_FLOAT);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_LOW, fmt_lo);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_HIGH, ((0xFFFu << 16) & ~(((1u << n) - 1) << 16)) | ((n - 1) << 28));
	regm(GPUREG_VSH_INPUTBUFFER_CONFIG, 0xB, 0xA0000000 | (n - 1));
	reg(GPUREG_VSH_NUM_ATTR, n - 1);
	const u32 used = (1u << (4 * n)) - 1;
	reg(GPUREG_ATTRIBBUFFER0_CONFIG1, (0x543210 & used) | (0xFFFFFF & ~used));
	reg(GPUREG_ATTRIBBUFFER0_CONFIG2, (sizeof(kat_vtx) << 16) | (6u << 28));
}

// Vertex shader outputs a vertex leaves unwritten hang the GPU (vs.output.unwritten), so only temporaries and inputs
// are read stale here. temp.never and the input tests read only what the priming draw left (undefined), temp.once and
// temp.chain set r5 in their first four vertices (tc0.x 1, an IFC on c80.x < v2.x), one per shader unit
enum { VS_TEMP_NEVER, VS_TEMP_ONCE, VS_TEMP_CHAIN, VS_INPUT, VS_INPUT_SUBMIT, VS_COUNT };

static void vs_program(int p, bool prime)
{
	static vsasm a;
	vs_init(&a);
	vs_mov(&a, O(0), NULL, V(0), NULL);
	if (p >= VS_INPUT)
		vs_mov(&a, O(1), NULL, V(4), NULL);
	else if (prime)
	{
		vs_mov(&a, R(5), NULL, V(1), NULL);
		vs_mov(&a, O(1), NULL, V(1), NULL);
	}
	else
	{
		if (p != VS_TEMP_NEVER)
		{
			const u32 d = vs_desc(&a, NULL, NULL, NULL, NULL);
			vs_cmp(&a, CMP_LT, CMP_LT, C(80), V(2), IDX_NONE, d);
			const u32 at = vs_flow_cond(&a, OP_IFC, true, false, COND_X, 0, 0);
			vs_mov(&a, R(5), NULL, V(1), NULL);
			vs_patch(&a, at, vs_here(&a), 0);
		}
		// The temporary of an earlier vertex on this unit, then for temp.chain this vertex's colour into it
		vs_mov(&a, O(1), NULL, R(5), NULL);
		if (p == VS_TEMP_CHAIN)
			vs_mov(&a, R(5), NULL, V(1), NULL);
	}
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);
}

static void vs_draw(kat_ctx* c, bool prime)
{
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, NV, &first);
	for (int i = 0; i < NV; i++)
	{
		memset(&v[i], 0, sizeof(v[i]));
		cell_pos(v[i].pos, i / 3, i % 3, prime);
		id_col(v[i].col, i, prime);
		id_col(v[i].quat, i, true);
		v[i].quat[1] = prime ? 0.5f : 1.0f;
		v[i].tc0[0] = i < 4;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, NV);
}

// Vertex shader. o1 = r5 never written (temp.never), set once (temp.once) or read then written (temp.chain), or o1 = v4
// with three attributes loaded after a priming draw that loads six (input.same_list), the same with a submit between
// the two draws (input.submit)
static void t_vs_stale(kat_ctx* c, int p)
{
	outmap_pos_col();
	kat_uniform_f(80, 0.5f, 0.5f, 0.5f, 0.5f);
	if (p == VS_TEMP_NEVER || p >= VS_INPUT)
	{
		vs_program(p, true);
		vs_draw(c, true);
	}
	if (p == VS_INPUT_SUBMIT)
		gpu_submit(c);
	if (p >= VS_INPUT)
		attr_count(3);
	vs_program(p, false);
	vs_draw(c, false);
}

// Which unwritten vertex shader output hangs the GPU. The controls come first and the cases that hang last. Every
// vertex writes o0
// On hardware, every component of a register in the output mask must be written
enum { H_PLAIN, H_IFC_ALL, H_IFC_ELSE, H_UNMASKED, H_W_UNMAPPED, H_NEVER_O1, H_W_UNWRITTEN, H_Y_UNWRITTEN, H_COUNT };
static const char* H_NAMES[H_COUNT] = { "plain", "ifc_all", "ifc_else", "unmasked", "w_unmapped", "never_o1",
	                                    "w_unwritten", "y_unwritten" };

static void t_vs_hang(kat_ctx* c, int p)
{
	kat_uniform_f(80, 0.5f, 0.5f, 0.5f, 0.5f);
	kat_uniform_f(81, 1.0f, 0.0f, 1.0f, 1.0f);
	if (p == H_UNMASKED)
	{
		reg(GPUREG_SH_OUTMAP_TOTAL, 1);
		reg(GPUREG_SH_OUTMAP_O0, 0x03020100);
		for (u32 i = 1; i < 7; i++)
			reg(GPUREG_SH_OUTMAP_O0 + i, 0x1F1F1F1F);
		reg(GPUREG_VSH_OUTMAP_MASK, 0x1);
		reg(GPUREG_VSH_OUTMAP_TOTAL1, 0);
		reg(GPUREG_VSH_OUTMAP_TOTAL2, 0);
		regm(GPUREG_PRIMITIVE_CONFIG, 0x1, 0);
	}
	else
	{
		outmap_pos_col();
		if (p == H_W_UNMAPPED)
			reg(GPUREG_SH_OUTMAP_O1, 0x1F0A0908);
	}
	static vsasm a;
	vs_init(&a);
	const u32 d = vs_desc(&a, NULL, NULL, NULL, NULL);
	vs_mov(&a, O(0), NULL, V(0), NULL);
	switch (p)
	{
	case H_PLAIN:
		vs_mov(&a, O(1), NULL, V(1), NULL);
		break;
	case H_IFC_ALL:
	case H_IFC_ELSE:
	{
		// IFC on tc0.x, set on every vertex for ifc_all and on even vertices for ifc_else, whose else branch writes
		// c81, so every vertex writes o1 inside a conditional
		vs_cmp(&a, CMP_LT, CMP_LT, C(80), V(2), IDX_NONE, d);
		const u32 at = vs_flow_cond(&a, OP_IFC, true, false, COND_X, 0, 0);
		vs_mov(&a, O(1), NULL, V(1), NULL);
		const u32 e = vs_here(&a);
		if (p == H_IFC_ELSE)
			vs_mov(&a, O(1), NULL, C(81), NULL);
		vs_patch(&a, at, e, p == H_IFC_ELSE ? 1 : 0);
		break;
	}
	case H_W_UNMAPPED:
	case H_W_UNWRITTEN:
		vs_mov(&a, O(1), "xyz", V(1), NULL);
		break;
	case H_Y_UNWRITTEN:
		vs_mov(&a, O(1), "xzw", V(1), NULL);
		break;
	default:
		break;
	}
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);

	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, NV, &first);
	for (int i = 0; i < NV; i++)
	{
		memset(&v[i], 0, sizeof(v[i]));
		cell_pos(v[i].pos, i / 3, i % 3, false);
		id_col(v[i].col, i, false);
		v[i].tc0[0] = p == H_IFC_ELSE ? (i & 1) == 0 : 1;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, NV);
}

enum { GS_SKIP1, GS_ONLY0, GS_NONE, GS_PARTIAL, GS_POS_SKIP1, GS_TEMP, GS_SIX, GS_CONTROL, GS_COUNT };
static const char* GS_NAMES[GS_COUNT] = { "skip1", "only0",     "none",   "partial",
                                          "pos_skip1", "temp", "six_emits", "control" };

#define NO_WRITE 0xFFu

// Emits slot s (prim on slot 2) with o0 from pos and o1 from col, each skipped when NO_WRITE, o1 masked by mask
static void gs_emit(vsasm* a, u32 s, u32 pos, u32 col, const char* mask)
{
	vs_setemit(a, s, s == 2, false);
	if (pos != NO_WRITE)
		vs_mov(a, O(0), NULL, pos, NULL);
	if (col != NO_WRITE)
		vs_mov(a, O(1), mask, col, NULL);
	vs_simple(a, OP_EMIT);
}

// The tests whose first invocation would read an emit or r5 of an earlier draw. That invocation sets them first (its
// input colour has alpha 1 and the others 0.5, an IFC on c80.x < v1.w), with two emits of slots 0 and 1 without a
// primitive, or by writing r5
static bool gs_first_sets(int p)
{
	return p == GS_SKIP1 || p == GS_ONLY0 || p == GS_PARTIAL || p == GS_POS_SKIP1 || p == GS_TEMP;
}

static void gs_program(int p, bool prime)
{
	static vsasm a;
	vs_init(&a);
	const u32 P[3] = { V(0), V(2), V(4) }, Col[3] = { V(1), V(3), V(5) };
	if (!prime && gs_first_sets(p))
	{
		const u32 d = vs_desc(&a, NULL, NULL, "wwww", NULL);
		vs_cmp(&a, CMP_LT, CMP_LT, C(80), V(1), IDX_NONE, d);
		const u32 at = vs_flow_cond(&a, OP_IFC, true, false, COND_X, 0, 0);
		if (p == GS_TEMP)
			vs_mov(&a, R(5), NULL, Col[0], NULL);
		else
			for (u32 s = 0; s < 2; s++)
			{
				vs_setemit(&a, s, false, false);
				vs_mov(&a, O(0), NULL, P[s], NULL);
				vs_mov(&a, O(1), NULL, Col[s], NULL);
				vs_simple(&a, OP_EMIT);
			}
		vs_patch(&a, at, vs_here(&a), 0);
	}
	if ((prime && p != GS_TEMP) || p == GS_NONE)
	{
		for (u32 s = 0; s < 3; s++)
			gs_emit(&a, s, P[s], prime ? Col[s] : NO_WRITE, NULL);
	}
	else if (p == GS_TEMP)
	{
		// o1 is r5 of the invocation before, then this invocation's first colour into it
		gs_emit(&a, 0, P[0], R(5), NULL);
		vs_mov(&a, R(5), NULL, Col[0], NULL);
		gs_emit(&a, 1, P[1], Col[1], NULL);
		gs_emit(&a, 2, P[2], Col[2], NULL);
	}
	else if (p == GS_SIX)
	{
		// The input triangle, colours written, then the same triangle moved right by c65, colours not written
		for (u32 s = 0; s < 3; s++)
			gs_emit(&a, s, P[s], Col[s], NULL);
		for (u32 s = 0; s < 3; s++)
		{
			vs_op2(&a, OP_ADD, R(s), NULL, C(65), NULL, P[s], NULL);
			gs_emit(&a, s, R(s), NO_WRITE, NULL);
		}
	}
	else
	{
		for (u32 s = 0; s < 3; s++)
		{
			const bool col = p == GS_SKIP1 ? s != 1 : p == GS_ONLY0 ? s == 0 : true;
			const bool pos = p != GS_POS_SKIP1 || s != 1;
			gs_emit(&a, s, pos ? P[s] : NO_WRITE, col ? Col[s] : NO_WRITE, p == GS_PARTIAL && s == 1 ? "x" : NULL);
		}
	}
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);
}

static void gs_draw(kat_ctx* c, bool prime, bool flag)
{
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 3 * NT, &first);
	for (int i = 0; i < 3 * NT; i++)
	{
		memset(&v[i], 0, sizeof(v[i]));
		// Two columns of cells, the second free for the six emit test's moved copies
		const int t = i / 3;
		cell_pos(v[i].pos, (t / 2) * 4 + (t % 2), i % 3, prime);
		id_col(v[i].col, i, prime);
		if (flag && i > 0)
			v[i].col[3] = 0.5f;
	}
	kat_draw_arrays(c, GPU_GEOMETRY_PRIM, first, 3 * NT);
}

// Geometry shader, one input triangle per invocation. p 0 o1 not written before emit 1, 1 written before emit 0 only, 2
// never written (after the priming draw, undefined), 3 o1.x only before emit 1, 4 o0 not written before emit 1, 5 o1 of
// emit 0 = r5 read before this invocation writes it, 6 six emits, colours written for the first three, 7 everything
// written
static void t_gs_stale(kat_ctx* c, int p)
{
	kat_program(c, PROG_GS_POINT);
	kat_gs_uniform_f(65, 1.0f, 0.0f, 0.0f, 0.0f);
	kat_gs_uniform_f(80, 0.75f, 0.75f, 0.75f, 0.75f);
	if (p == GS_NONE)
	{
		gs_program(p, true);
		gs_draw(c, true, false);
	}
	gs_program(p, false);
	gs_draw(c, false, gs_first_sets(p));
}

// Geometry shader outputs written twice before an emit, o1 from the input colour and then o1.x (p 0) or o1 (p 1) from
// the white c66. The vertex shader keeps the first write of an output component (vs.output)
static void t_gs_output(kat_ctx* c, int p)
{
	kat_program(c, PROG_GS_POINT);
	kat_gs_uniform_f(66, 1.0f, 1.0f, 1.0f, 1.0f);
	static vsasm a;
	vs_init(&a);
	const u32 P[3] = { V(0), V(2), V(4) }, Col[3] = { V(1), V(3), V(5) };
	for (u32 s = 0; s < 3; s++)
	{
		vs_setemit(&a, s, s == 2, false);
		vs_mov(&a, O(0), NULL, P[s], NULL);
		vs_mov(&a, O(1), NULL, Col[s], NULL);
		vs_mov(&a, O(1), p == 0 ? "x" : NULL, C(66), NULL);
		vs_simple(&a, OP_EMIT);
	}
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);
	gs_draw(c, false, false);
}

void kat_register_vs_unwritten(void)
{
	char id[KAT_ID_LEN];
	for (int i = 0; i < H_COUNT; i++)
	{
		snprintf(id, sizeof(id), "vs.output.unwritten.%s", H_NAMES[i]);
		kat_add(id, t_vs_hang, i);
	}
}

void kat_register_vs_stale(void)
{
	char id[KAT_ID_LEN];
	static const char* names[VS_COUNT] = { "temp.never", "temp.once", "temp.chain", "input.same_list", "input.submit" };
	for (int i = 0; i < VS_COUNT; i++)
	{
		snprintf(id, sizeof(id), "vs.stale.%s", names[i]);
		kat_add(id, t_vs_stale, i);
	}
}

void kat_register_gs_stale(void)
{
	char id[KAT_ID_LEN];
	for (int i = 0; i < GS_COUNT; i++)
	{
		snprintf(id, sizeof(id), "gs.stale.%s", GS_NAMES[i]);
		kat_add(id, t_gs_stale, i);
	}
	kat_add("gs.output.o1_x_twice", t_gs_output, 0);
	kat_add("gs.output.o1_twice", t_gs_output, 1);
}
