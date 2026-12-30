// Geometry shader in point mode (emit, setemit slots, winding, bool and integer uniforms, several primitives per
// input), variable primitive mode (vertex count and partial attributes in uniforms) and fixed primitive mode. The
// geometry shader writes o0 position and o1 colour
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "vsasm.h"

static const float COLS[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 0, 1 } };

static void vtx(kat_vtx* v, float x, float y, const float col[4])
{
	memset(v, 0, sizeof(*v));
	v->pos[0] = x;
	v->pos[1] = y;
	v->pos[2] = -0.5f;
	v->pos[3] = 1.0f;
	memcpy(v->col, col, 16);
}

// Emits slot `slot` with position src_pos and colour src_col
static void emit(vsasm* a, u32 slot, bool prim, bool winding, u32 src_pos, u32 src_col)
{
	vs_setemit(a, slot, prim, winding);
	vs_mov(a, O(0), NULL, src_pos, NULL);
	vs_mov(a, O(1), NULL, src_col, NULL);
	vs_simple(a, OP_EMIT);
}

// Undefined values of gs.mode.*, written over the setup of gs.point.pass
static u32 stage_mode, primitive_mode;

enum { P_PASS, P_SUBDIVIDE, P_WINDING, P_BOOL, P_TWO, P_SLOTS, P_NO_PRIM, P_TWO_INPUTS, P_COUNT };
static void t_point(kat_ctx* c, int p)
{
	kat_program(c, PROG_GS_POINT);
	static vsasm a;
	vs_init(&a);
	kat_gs_uniform_f(64, 0.25f, 0.5f, 0.75f, 1.0f);
	kat_gs_uniform_f(65, 0.5f, 0.5f, 0.0f, 0.0f);
	kat_gs_uniform_f(66, 0.5f, 0.5f, 0.5f, 0.5f);
	kat_gs_uniform_bools(p == P_BOOL ? 0x1 : 0x2);
	switch (p)
	{
	case P_PASS:
		emit(&a, 0, false, false, V(0), V(1));
		emit(&a, 1, false, false, V(2), V(3));
		emit(&a, 2, true, false, V(4), V(5));
		break;
	case P_WINDING:
		// Back faces are culled. The inverted winding of the second triangle draws it, and the first is culled
		reg(GPUREG_FACECULLING_CONFIG, 1);
		emit(&a, 0, false, false, V(0), V(1));
		emit(&a, 1, false, false, V(2), V(3));
		emit(&a, 2, true, false, V(4), V(5));
		vs_op2(&a, OP_ADD, R(0), "xy", C(65), "-xyzw", V(0), NULL);
		vs_mov(&a, R(0), "zw", V(0), NULL);
		vs_op2(&a, OP_ADD, R(1), "xy", C(65), "-xyzw", V(2), NULL);
		vs_mov(&a, R(1), "zw", V(2), NULL);
		vs_op2(&a, OP_ADD, R(2), "xy", C(65), "-xyzw", V(4), NULL);
		vs_mov(&a, R(2), "zw", V(4), NULL);
		emit(&a, 0, false, false, R(0), V(1));
		emit(&a, 1, false, false, R(1), V(3));
		emit(&a, 2, true, true, R(2), V(5));
		break;
	case P_SUBDIVIDE:
	case P_TWO_INPUTS:
	{
		// Midpoints r4 (0-1), r5 (1-2), r6 (2-0), the centre triangle takes c64. An instruction reading two
		// different input registers gets the first one for both on hardware, so P_SUBDIVIDE adds copies
		u32 p0 = V(0), p1 = V(2), p2 = V(4);
		if (p == P_SUBDIVIDE)
		{
			vs_mov(&a, R(8), NULL, V(0), NULL);
			vs_mov(&a, R(9), NULL, V(2), NULL);
			vs_mov(&a, R(10), NULL, V(4), NULL);
			p0 = R(8), p1 = R(9), p2 = R(10);
		}
		vs_op2(&a, OP_ADD, R(4), NULL, p0, NULL, p1, NULL);
		vs_op2(&a, OP_MUL, R(4), NULL, C(66), NULL, R(4), NULL);
		vs_op2(&a, OP_ADD, R(5), NULL, p1, NULL, p2, NULL);
		vs_op2(&a, OP_MUL, R(5), NULL, C(66), NULL, R(5), NULL);
		vs_op2(&a, OP_ADD, R(6), NULL, p2, NULL, p0, NULL);
		vs_op2(&a, OP_MUL, R(6), NULL, C(66), NULL, R(6), NULL);
		vs_mov(&a, R(7), NULL, C(64), NULL);
		emit(&a, 0, false, false, V(0), V(1));
		emit(&a, 1, false, false, R(4), V(1));
		emit(&a, 2, true, false, R(6), V(1));
		emit(&a, 0, false, false, R(4), V(3));
		emit(&a, 1, false, false, V(2), V(3));
		emit(&a, 2, true, false, R(5), V(3));
		emit(&a, 0, false, false, R(6), V(5));
		emit(&a, 1, false, false, R(5), V(5));
		emit(&a, 2, true, false, V(4), V(5));
		emit(&a, 0, false, false, R(4), R(7));
		emit(&a, 1, false, false, R(5), R(7));
		emit(&a, 2, true, false, R(6), R(7));
		break;
	}
	case P_BOOL:
	{
		// b0 is set, so the first vertex takes its colour from c64. b1 is clear, so the second takes the else branch
		const u32 at = vs_flow_uniform(&a, OP_IFU, 0, 0, 0);
		vs_mov(&a, R(0), NULL, C(64), NULL);
		const u32 e = vs_here(&a);
		vs_mov(&a, R(0), NULL, V(1), NULL);
		vs_patch(&a, at, e, 1);
		const u32 at2 = vs_flow_uniform(&a, OP_IFU, 1, 0, 0);
		vs_mov(&a, R(1), NULL, V(1), NULL);
		const u32 e2 = vs_here(&a);
		vs_mov(&a, R(1), NULL, C(66), NULL);
		vs_patch(&a, at2, e2, 1);
		emit(&a, 0, false, false, V(0), R(0));
		emit(&a, 1, false, false, V(2), R(1));
		emit(&a, 2, true, false, V(4), V(5));
		break;
	}
	case P_TWO:
		// The input triangle and a copy moved by c65
		emit(&a, 0, false, false, V(0), V(1));
		emit(&a, 1, false, false, V(2), V(3));
		emit(&a, 2, true, false, V(4), V(5));
		vs_op2(&a, OP_ADD, R(0), "xy", C(65), NULL, V(0), NULL);
		vs_mov(&a, R(0), "zw", V(0), NULL);
		vs_op2(&a, OP_ADD, R(1), "xy", C(65), NULL, V(2), NULL);
		vs_mov(&a, R(1), "zw", V(2), NULL);
		vs_op2(&a, OP_ADD, R(2), "xy", C(65), NULL, V(4), NULL);
		vs_mov(&a, R(2), "zw", V(4), NULL);
		emit(&a, 0, false, false, R(0), C(64));
		emit(&a, 1, false, false, R(1), C(64));
		emit(&a, 2, true, false, R(2), C(64));
		break;
	case P_SLOTS:
		// Slots reused, after the first triangle only slot 1 changes, then slot 0
		emit(&a, 0, false, false, V(0), V(1));
		emit(&a, 1, false, false, V(2), V(3));
		emit(&a, 2, true, false, V(4), V(5));
		vs_op2(&a, OP_ADD, R(1), "xy", C(65), "-xyzw", V(2), NULL);
		vs_mov(&a, R(1), "zw", V(2), NULL);
		emit(&a, 1, true, false, R(1), C(64));
		vs_op2(&a, OP_ADD, R(0), "xy", C(65), NULL, V(0), NULL);
		vs_mov(&a, R(0), "zw", V(0), NULL);
		emit(&a, 0, true, false, R(0), C(66));
		break;
	case P_NO_PRIM:
		// Without the primitive flag nothing is drawn, the copy moved by c65 has it
		emit(&a, 0, false, false, V(0), V(1));
		emit(&a, 1, false, false, V(2), V(3));
		emit(&a, 2, false, false, V(4), V(5));
		for (int k = 0; k < 3; k++)
		{
			vs_op2(&a, OP_ADD, R(k), "xy", C(65), NULL, V(2 * k), NULL);
			vs_mov(&a, R(k), "zw", V(2 * k), NULL);
			emit(&a, k, k == 2, false, R(k), C(64));
		}
		break;
	}
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);
	if (stage_mode)
		regm(GPUREG_GEOSTAGE_CONFIG, 1, stage_mode);
	if (primitive_mode)
		regm(GPUREG_GSH_MISC0, 1, primitive_mode);

	// Two input triangles
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	vtx(&v[0], -0.9f, -0.9f, COLS[0]);
	vtx(&v[1], 0.1f, -0.9f, COLS[1]);
	vtx(&v[2], -0.9f, 0.1f, COLS[2]);
	vtx(&v[3], 0.0f, -0.3f, COLS[3]);
	vtx(&v[4], 0.6f, 0.0f, COLS[1]);
	vtx(&v[5], -0.2f, 0.4f, COLS[2]);
	kat_draw_arrays(c, GPU_GEOMETRY_PRIM, first, 6);
}

// A loop on integer uniform p. Each iteration emits the input triangle moved to cell aL of 4x2 (from the bottom left)
// in the colour of the cell. Every uniform gives other cells, so a mix-up of the uniforms or of their fields shows
static void t_loop(kat_ctx* c, int p)
{
	kat_program(c, PROG_GS_POINT);
	kat_gs_uniform_int(0, 1, 0, 1); // cells 0 and 1
	kat_gs_uniform_int(1, 2, 1, 2); // 1, 3 and 5
	kat_gs_uniform_int(2, 3, 0, 2); // 0, 2, 4 and 6
	kat_gs_uniform_int(3, 4, 3, 1); // 3 to 7
	static const float LIGHT[4][4] = { { 0, 1, 1, 1 }, { 1, 0, 1, 1 }, { 1, 1, 1, 1 }, { 1, 0.5f, 0, 1 } };
	for (int k = 0; k < 8; k++)
	{
		const float* col = k < 4 ? COLS[k] : LIGHT[k - 4];
		kat_gs_uniform_f(16 + k, 0.5f * (k % 4), k / 4, 0, 0);
		kat_gs_uniform_f(24 + k, col[0], col[1], col[2], col[3]);
	}
	static vsasm a;
	vs_init(&a);
	const u32 at = vs_flow_uniform(&a, OP_LOOP, p, 0, 0);
	const u32 plain = vs_desc(&a, NULL, NULL, NULL, NULL);
	for (int k = 0; k < 3; k++)
		vs_alu(&a, OP_ADD, R(k), C(16), V(2 * k), IDX_AL, plain);
	vs_alu(&a, OP_MOV, R(3), C(24), 0, IDX_AL, plain);
	for (int k = 0; k < 3; k++)
		emit(&a, k, k == 2, false, R(k), R(3));
	vs_patch(&a, at, vs_here(&a) - 1, 0);
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);

	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 3, &first);
	vtx(&v[0], -0.95f, -0.9f, COLS[0]);
	vtx(&v[1], -0.55f, -0.9f, COLS[0]);
	vtx(&v[2], -0.95f, -0.1f, COLS[0]);
	kat_draw_arrays(c, GPU_GEOMETRY_PRIM, first, 3);
}

// vs.relative.past_c95 with the uniforms of the geometry shader. 8x8 cells with c64 to c127, coloured by vs_nan_colour
static void t_past_end(kat_ctx* c, int p)
{
	(void)p;
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 64, 0, 0);
	kat_program(c, PROG_GS_POINT);
	kat_gs_uniform_f(0, 0, 0.5f, 0.75f, 1);
	for (int i = 64; i < 128; i++)
		kat_gs_uniform_f(i, 1.5f * (i % 8) / 7, 1.5f * (i / 8 % 8) / 7, 0.8f, 1.5f);
	static vsasm a;
	vs_init(&a);
	vs_alu(&a, OP_MOVA, 0, V(1), 0, IDX_NONE, vs_desc(&a, "xy", NULL, NULL, NULL));
	vs_mov(&a, R(4), NULL, C(0), NULL);
	vs_alu(&a, OP_MOV, R(5), C(0), 0, IDX_A0X, vs_desc(&a, NULL, NULL, NULL, NULL));
	vs_nan_colour(&a, R(0), R(5), R(4));
	for (int k = 0; k < 3; k++)
		emit(&a, k, k == 2, false, V(2 * k), R(0));
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);

	static const u8 order[6] = { 0, 1, 2, 0, 2, 3 };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6 * 64, &first);
	for (int i = 0; i < 6 * 64; i++)
	{
		const int cell = i / 6, k = order[i % 6];
		const float index[4] = { 64 + cell, 0, 0, 0 };
		vtx(&v[i], (cell % 8 + (k == 1 || k == 2)) / 4.0f - 1, (cell / 8 + (k >= 2)) / 4.0f - 1, index);
	}
	kat_draw_arrays(c, GPU_GEOMETRY_PRIM, first, 6 * 64);
}

static void t_mode(kat_ctx* c, int p)
{
	stage_mode = p == 0 ? 1 : p == 2 ? 3 : 0;
	primitive_mode = p == 1 ? 3 : 0;
	t_point(c, P_PASS);
	stage_mode = primitive_mode = 0;
}

// Variable mode. For each primitive c0 is the vertex count, c1 and c2 the position and colour of the main vertex, and
// c3 on the positions of the others. A fan around the main vertex for up to four triangles
static void t_variable(kat_ctx* c, int p)
{
	(void)p;
	kat_program(c, PROG_GS_VARIABLE);
	kat_gs_uniform_f(64, 3, 4, 5, 6);
	kat_gs_uniform_f(65, 0.0f, 0.0f, 0.0f, 0.0f);
	static vsasm a;
	vs_init(&a);
	vs_mov(&a, R(10), NULL, C(64), NULL);
	static const char* comp[4] = { "x", "y", "z", "w" };
	for (int k = 0; k < 4; k++)
	{
		// Triangle k needs k + 3 vertices
		vs_cmp(&a, CMP_GE, CMP_GE, C(0), R(10), IDX_NONE, vs_desc(&a, NULL, NULL, comp[k], NULL));
		const u32 at = vs_flow_cond(&a, OP_IFC, true, true, COND_X, 0, 0);
		emit(&a, 0, false, false, C(1), C(2));
		vs_mov(&a, R(0), NULL, C(2), NULL);
		vs_mov(&a, R(0), "x", C(3 + k), "x");
		emit(&a, 1, false, false, C(3 + k), R(0));
		vs_mov(&a, R(0), NULL, C(2), NULL);
		vs_mov(&a, R(0), "y", C(4 + k), "y");
		emit(&a, 2, true, false, C(4 + k), R(0));
		vs_patch(&a, at, vs_here(&a), 0);
	}
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);

	// Hexagon-ish fan of six vertices and a quad of four
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 10, &first);
	vtx(&v[0], -0.4f, -0.4f, COLS[0]);
	vtx(&v[1], 0.2f, -0.9f, COLS[1]);
	vtx(&v[2], 0.3f, -0.2f, COLS[2]);
	vtx(&v[3], 0.1f, 0.3f, COLS[3]);
	vtx(&v[4], -0.5f, 0.4f, COLS[1]);
	vtx(&v[5], -0.9f, 0.0f, COLS[2]);
	vtx(&v[6], 0.5f, 0.5f, COLS[3]);
	vtx(&v[7], 0.9f, 0.4f, COLS[0]);
	vtx(&v[8], 0.9f, 0.9f, COLS[1]);
	vtx(&v[9], 0.4f, 0.95f, COLS[2]);
	static const u16 stream[] = { 6, 0, 1, 2, 3, 4, 5, 4, 6, 7, 8, 9 };
	u16* idx = kat_raw_alloc(c, sizeof(stream));
	// Entries 0 and 7 are vertex counts. Indexed draws have no vertex offset, so the others count from the pool's
	// start
	for (u32 i = 0; i < sizeof(stream) / 2; i++)
		idx[i] = i == 0 || i == 7 ? stream[i] : stream[i] + first;
	kat_draw_elements(c, GPU_GEOMETRY_PRIM, sizeof(stream) / 2, true, idx);
}

// Fixed mode, with four vertices (position and colour) in c0-c7 drawn as a quad
static void t_fixed(kat_ctx* c, int p)
{
	kat_program(c, PROG_GS_FIXED);
	static vsasm a;
	vs_init(&a);
	emit(&a, 0, false, false, C(0), C(1));
	emit(&a, 1, false, false, C(2), C(3));
	emit(&a, 2, true, false, C(4), C(5));
	emit(&a, 1, true, p == 1, C(6), C(7));
	vs_simple(&a, OP_END);
	kat_gs_upload(&a);
	if (p == 1)
		reg(GPUREG_FACECULLING_CONFIG, 2);

	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 8, &first);
	vtx(&v[0], -0.9f, -0.9f, COLS[0]);
	vtx(&v[1], -0.1f, -0.9f, COLS[1]);
	vtx(&v[2], -0.9f, -0.1f, COLS[2]);
	vtx(&v[3], -0.2f, -0.2f, COLS[3]);
	vtx(&v[4], 0.1f, 0.1f, COLS[3]);
	vtx(&v[5], 0.9f, 0.2f, COLS[2]);
	vtx(&v[6], 0.2f, 0.9f, COLS[1]);
	vtx(&v[7], 0.8f, 0.8f, COLS[0]);
	kat_draw_arrays(c, GPU_GEOMETRY_PRIM, first, 8);
}

void kat_register_gs(void)
{
	char id[KAT_ID_LEN];
	static const char* point[] = { "pass", "subdivide", "winding", "bool_uniform", "two_primitives", "slot_reuse",
	                               "no_prim_flag", "two_inputs" };
	for (int i = 0; i < P_COUNT; i++)
	{
		snprintf(id, sizeof(id), "gs.point.%s", point[i]);
		kat_add(id, t_point, i);
	}
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "gs.loop.i%d", i);
		kat_add(id, t_loop, i);
	}
	kat_add("gs.uniform.past_c95", t_past_end, 0);
	kat_add("gs.mode.stage1", t_mode, 0);
	kat_add("gs.mode.primitive3", t_mode, 1);
	kat_add("gs.mode.stage3", t_mode, 2);
	kat_add("gs.variable.fan", t_variable, 0);
	kat_add("gs.fixed.quad", t_fixed, 0);
	kat_add("gs.fixed.winding_cull", t_fixed, 1);
}
