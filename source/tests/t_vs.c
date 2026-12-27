// Vertex shader, with every arithmetic opcode, operand modifiers, uniform and relative sources, flow control and
// special values. Programs are assembled at run time (vsasm.h)
// A test computes r0 from the inputs v1, v2, v3 and the uniforms, then the encoder writes r0 as two cells. The first
// has x and y and the second z and w, each as a 16-bit fixed-point value r * scale + offset clamped to 0-65535 (NaN and
// -inf give 0, inf 65535), split in two colour bytes. The target is compared as 16-bit pairs (KAT_BUF_PAIRS). Cells are
// 4x4 pixels, 64 in the target, so up to 32 cases
// Registers r12-r15 and uniforms c88-c91 belong to the encoder
// On hardware, an instruction that reads two different input registers gets the first one for both (vs.input.*). The
// tests copy v1-v3 to r4-r6 first and read those
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "vsasm.h"

// The inputs a body reads, from the registers the test copies them to or directly. inputs_read collects them for the
// viewer
static u32 inputs_read;
static bool inputs_direct;
static int input_register(int n, int reg, bool direct)
{
	inputs_read |= 1u << n;
	inputs_direct |= direct;
	return reg;
}
#define IN(n) input_register(n, R(3 + (n)), false)
#define IN_V(n) input_register(n, V(n), true)

typedef void (*vs_body)(vsasm* a, int param);
typedef void (*vs_setup)(int param);

typedef struct {
	vs_body body;
	vs_setup setup;
	const kat_values* values; // the inputs and the encoding, from values.tsv
} vs_test;

static void encoder(vsasm* a, int half)
{
	const char* sw = half ? "zwzw" : "xyxy";
	vs_mov(a, R(12), NULL, R(0), sw);
	vs_op2(a, OP_MUL, R(12), NULL, C(88), NULL, R(12), NULL);
	vs_op2(a, OP_ADD, R(12), NULL, C(89), NULL, R(12), NULL);
	// max(u, 0) gives 0 for NaN, as the PICA picks src2 unless src1 > src2
	vs_mov(a, R(13), NULL, C(90), "x");
	vs_op2(a, OP_MAX, R(12), NULL, R(12), NULL, R(13), NULL);
	vs_mov(a, R(13), NULL, C(90), "y");
	vs_op2(a, OP_MIN, R(12), NULL, R(12), NULL, R(13), NULL);
	vs_op2(a, OP_MUL, R(14), NULL, C(90), "z", R(12), NULL);
	vs_alu(a, OP_FLR, R(14), R(14), 0, IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
	// lo = u - hi * 256
	vs_mad(a, false, R(15), R(14), C(90), R(12), IDX_NONE, vs_desc(a, NULL, NULL, "w", NULL));
	vs_alu(a, OP_FLR, R(15), R(15), 0, IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
	// Each byte b as (b + 0.25) * 513 / 131072, which round(x * 255) and floor(x * 256) (hardware) both turn into b
	vs_op2(a, OP_ADD, R(14), NULL, C(91), "x", R(14), NULL);
	vs_op2(a, OP_MUL, R(14), NULL, C(91), "y", R(14), NULL);
	vs_op2(a, OP_ADD, R(15), NULL, C(91), "x", R(15), NULL);
	vs_op2(a, OP_MUL, R(15), NULL, C(91), "y", R(15), NULL);
	vs_mov(a, O(1), "xz", R(14), "xxyy");
	vs_mov(a, O(1), "yw", R(15), "xxyy");
	vs_mov(a, O(0), NULL, V(0), NULL);
	vs_mov(a, O(2), NULL, C(91), "z");
	vs_mov(a, O(3), NULL, C(91), "z");
	vs_mov(a, O(4), NULL, C(91), "z");
	vs_mov(a, O(5), NULL, C(91), "z");
}

static void run_vs(kat_ctx* c, const vs_test* t, int param)
{
	c->color_kind = KAT_BUF_PAIRS;
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 32, 32, 0, 0);
	kat_uniform_f(88, t->values->scale, t->values->scale, t->values->scale, t->values->scale);
	kat_uniform_f(89, t->values->offset, t->values->offset, t->values->offset, t->values->offset);
	kat_uniform_f(90, 0.0f, 65535.0f, 1 / 256.0f, -256.0f);
	kat_uniform_f(91, 0.25f, 513 / 131072.0f, 0.0f, 1.0f);
	kat_uniform_bools(0);
	if (t->setup)
		t->setup(param);

	static vsasm a;
	for (int half = 0; half < 2; half++)
	{
		vs_init(&a);
		// The encoder's MAD needs a descriptor below 32
		vs_desc(&a, NULL, NULL, "w", NULL);
		for (int i = 1; i <= 3; i++)
			vs_mov(&a, IN(i), NULL, V(i), NULL);
		t->body(&a, param);
		encoder(&a, half);
		vs_simple(&a, OP_END);
		kat_vs_upload(&a);

		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 6 * t->values->cases, &first);
		for (int i = 0; i < t->values->cases; i++)
		{
			const int cell = 2 * i + half;
			const float x0 = -1 + (cell % 8) * 0.25f, y0 = -1 + (cell / 8) * 0.25f;
			static const int order[6] = { 0, 1, 2, 0, 2, 3 };
			for (int k = 0; k < 6; k++)
			{
				kat_vtx* p = &v[6 * i + k];
				memset(p, 0, sizeof(*p));
				const int corner = order[k];
				p->pos[0] = (corner == 1 || corner == 2) ? x0 + 0.25f : x0;
				p->pos[1] = corner >= 2 ? y0 + 0.25f : y0;
				p->pos[2] = -0.5f;
				p->pos[3] = 1.0f;
				memcpy(p->col, t->values->inputs[i][0], 16);
				memcpy(p->tc0, t->values->inputs[i][1], 16);
				memcpy(p->tc12, t->values->inputs[i][2], 16);
			}
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6 * t->values->cases);
	}
}

#define N(x) ((int)(sizeof(x) / sizeof((x)[0])))

// Bodies

static void b_encode(vsasm* a, int p)
{
	(void)p;
	vs_mov(a, R(0), NULL, IN_V(1), NULL);
}

// Two-source arithmetic in its plain and inverted forms, r0 = op(v1, v2)
static void b_binary(vsasm* a, int op)
{
	const bool inv = op == OP_DPHI || op == OP_DSTI || op == OP_SGEI || op == OP_SLTI;
	if (inv)
		vs_alui(a, op, R(0), IN(1), IN(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
	else
		vs_op2(a, op, R(0), NULL, IN(1), NULL, IN(2), NULL);
}

static void b_unary(vsasm* a, int op)
{
	vs_alu(a, op, R(0), IN(1), 0, IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
}

// Single-component operations write the result to every enabled component, so r0 = op(v1.x), op(v1.y)... takes four of
// them
static void b_scalar(vsasm* a, int op)
{
	static const char* comp[4] = { "x", "y", "z", "w" };
	for (int i = 0; i < 4; i++)
		vs_alu(a, op, R(0), IN(1), 0, IDX_NONE, vs_desc(a, comp[i], comp[i], NULL, NULL));
}

static void b_mad(vsasm* a, int inverted)
{
	vs_mad(a, inverted, R(0), IN(1), IN(2), IN(3), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
}

// Operand modifiers
enum { M_SW1, M_SW2, M_NEG1, M_NEG2, M_MAD_NEG3, M_MAD_SW3, M_MASK_XZ, M_MASK_W, M_MASK_YZW, M_SW_REPEAT };
static void b_modifier(vsasm* a, int m)
{
	switch (m)
	{
	case M_SW1:
		vs_op2(a, OP_ADD, R(0), NULL, IN(1), "wzyx", IN(2), NULL);
		break;
	case M_SW2:
		vs_op2(a, OP_MUL, R(0), NULL, IN(1), NULL, IN(2), "yxwz");
		break;
	case M_NEG1:
		vs_op2(a, OP_ADD, R(0), NULL, IN(1), "-xyzw", IN(2), NULL);
		break;
	case M_NEG2:
		vs_op2(a, OP_MUL, R(0), NULL, IN(1), NULL, IN(2), "-zwxy");
		break;
	case M_MAD_NEG3:
		vs_mad(a, false, R(0), IN(1), IN(2), IN(3), IDX_NONE, vs_desc(a, NULL, NULL, NULL, "-xyzw"));
		break;
	case M_MAD_SW3:
		vs_mad(a, false, R(0), IN(1), IN(2), IN(3), IDX_NONE, vs_desc(a, NULL, "-yyxx", "wzyx", "zxwy"));
		break;
	case M_MASK_XZ:
	case M_MASK_W:
	case M_MASK_YZW:
		vs_mov(a, R(0), NULL, IN(3), NULL);
		vs_op2(a, OP_ADD, R(0), m == M_MASK_XZ ? "xz" : m == M_MASK_W ? "w" : "yzw", IN(1), NULL, IN(2), NULL);
		break;
	case M_SW_REPEAT:
		vs_op2(a, OP_ADD, R(0), NULL, IN(1), "xxxx", IN(2), "wwww");
		break;
	}
}

// Two different input registers in one instruction, read directly
enum { I_ADD12, I_ADD21, I_MAD123, I_MAD131, I_ADD11, I_ADD12_NOPS };
static void nops(vsasm* a, int n)
{
	for (int i = 0; i < n; i++)
		vs_simple(a, OP_NOP);
}

static void b_input(vsasm* a, int m)
{
	if (m == I_ADD12_NOPS)
	{
		nops(a, 8);
		m = I_ADD12;
	}
	switch (m)
	{
	case I_ADD12:
		vs_op2(a, OP_ADD, R(0), NULL, IN_V(1), NULL, IN_V(2), NULL);
		break;
	case I_ADD21:
		vs_op2(a, OP_ADD, R(0), NULL, IN_V(2), NULL, IN_V(1), NULL);
		break;
	case I_MAD123:
		vs_mad(a, false, R(0), IN_V(1), IN_V(2), IN_V(3), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		break;
	case I_MAD131:
		vs_mad(a, false, R(0), IN_V(1), IN_V(3), IN_V(1), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		break;
	case I_ADD11:
		vs_op2(a, OP_ADD, R(0), NULL, IN_V(1), NULL, IN_V(1), "wzyx");
		break;
	}
}

// A result read by the next instruction, or with eight NOPs between them (p & 0x10). The low bits of p are the pair,
// MUL then ADD, DP4 then MUL, RCP then MUL, EX2 then ADD, a partial write then a full read
enum { H_MUL_ADD, H_DP4_MUL, H_RCP_MUL, H_EX2_ADD, H_MASK_READ, H_COUNT };
static void b_hazard(vsasm* a, int p)
{
	const int n = p & 0x10 ? 8 : 0;
	switch (p & 0xF)
	{
	case H_MUL_ADD:
		vs_op2(a, OP_MUL, R(1), NULL, IN(1), NULL, IN(2), NULL);
		nops(a, n);
		vs_op2(a, OP_ADD, R(0), NULL, R(1), NULL, IN(1), NULL);
		break;
	case H_DP4_MUL:
		vs_op2(a, OP_DP4, R(1), NULL, IN(1), NULL, IN(2), NULL);
		nops(a, n);
		vs_op2(a, OP_MUL, R(0), NULL, R(1), NULL, IN(3), NULL);
		break;
	case H_RCP_MUL:
		vs_alu(a, OP_RCP, R(1), IN(2), 0, IDX_NONE, vs_desc(a, NULL, "y", NULL, NULL));
		nops(a, n);
		vs_op2(a, OP_MUL, R(0), NULL, R(1), NULL, IN(1), NULL);
		break;
	case H_EX2_ADD:
		vs_alu(a, OP_EX2, R(1), IN(3), 0, IDX_NONE, vs_desc(a, NULL, "z", NULL, NULL));
		nops(a, n);
		vs_op2(a, OP_ADD, R(0), NULL, R(1), NULL, IN(1), NULL);
		break;
	case H_MASK_READ:
		vs_mov(a, R(1), NULL, IN(1), NULL);
		vs_mov(a, R(1), "xz", IN(2), NULL);
		nops(a, n);
		vs_op2(a, OP_ADD, R(0), NULL, R(1), NULL, R(1), "wzyx");
		break;
	}
}

// Uniform sources, with c[k] = (k, -k / 2, k / 4, 1 - k) in c0-c31
static void setup_ramp(int p)
{
	(void)p;
	for (int k = 0; k < 32; k++)
		kat_uniform_f(k, k, -k / 2.0f, k / 4.0f, 1.0f - k);
}

enum { U_SRC1, U_SRC2_INV, U_MAD_SRC2, U_MADI_SRC3, U_C95 };
static void b_uniform(vsasm* a, int m)
{
	switch (m)
	{
	case U_SRC1:
		vs_op2(a, OP_ADD, R(0), NULL, C(5), NULL, IN(1), NULL);
		break;
	case U_SRC2_INV:
		vs_alui(a, OP_SGEI, R(0), IN(1), C(3), IDX_NONE, vs_desc(a, NULL, NULL, "zyxw", NULL));
		break;
	case U_MAD_SRC2:
		vs_mad(a, false, R(0), IN(1), C(7), IN(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		break;
	case U_MADI_SRC3:
		vs_mad(a, true, R(0), IN(1), IN(2), C(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		break;
	case U_C95:
		vs_op2(a, OP_ADD, R(0), NULL, C(95), NULL, IN(1), NULL);
		break;
	}
}

static void setup_c95(int p)
{
	(void)p;
	setup_ramp(0);
	kat_uniform_f(95, 0.5f, -0.5f, 1.5f, -1.5f);
}

// Relative addressing, with a0 from v1.xy (MOVA) and r0.xy = c[10 + a0.x] + c[2 + a0.y] * 0.0625. mode 1 adds a
// relative src2 of an inverted form and 2 a second MOVA of x only
static void b_relative(vsasm* a, int mode)
{
	if (mode == 2)
	{
		// MOVA of x only keeps a0.y of the previous MOVA, a0 = (3, -1) from c48
		vs_alu(a, OP_MOVA, 0, C(48), 0, IDX_NONE, vs_desc(a, "xy", NULL, NULL, NULL));
		vs_alu(a, OP_MOVA, 0, IN(1), 0, IDX_NONE, vs_desc(a, "x", NULL, NULL, NULL));
	}
	else
		vs_alu(a, OP_MOVA, 0, IN(1), 0, IDX_NONE, vs_desc(a, "xy", NULL, NULL, NULL));
	vs_alu(a, OP_MOV, R(0), C(10), 0, IDX_A0X, vs_desc(a, NULL, NULL, NULL, NULL));
	vs_alu(a, OP_MOV, R(1), C(2), 0, IDX_A0Y, vs_desc(a, NULL, NULL, NULL, NULL));
	vs_mad(a, false, R(0), R(1), C(91), R(0), IDX_NONE, vs_desc(a, "zw", NULL, "x", NULL));
	if (mode == 1)
	{
		// Relative src2 in the inverted form
		vs_alui(a, OP_DPHI, R(3), IN(1), C(4), IDX_A0X, vs_desc(a, NULL, NULL, NULL, NULL));
		vs_mov(a, R(0), "w", R(3), NULL);
	}
}

static void setup_relative(int p)
{
	(void)p;
	// c88-c91 keep the encoder's values, out-of-range reads past them are part of the test
	for (int k = 0; k < 88; k++)
		kat_uniform_f(k, k * 0.0625f, -k * 0.03125f, 1.0f - k * 0.015625f, k & 1 ? 0.5f : -0.5f);
	kat_uniform_f(48, 3.0f, -1.5f, 0.0f, 0.0f);
	kat_uniform_f(92, 1.5f, 2.5f, 3.5f, 4.5f);
	kat_uniform_f(93, -1.5f, -2.5f, -3.5f, -4.5f);
	kat_uniform_f(94, 0.75f, 0.5f, 0.25f, 0.125f);
	kat_uniform_f(95, -0.75f, -0.5f, -0.25f, -0.125f);
}

// CMP with op on x and y, then IFC with each condition into r0
static void b_cmp(vsasm* a, int op)
{
	vs_mov(a, R(0), NULL, C(91), "z");
	vs_cmp(a, op, op, IN(1), IN(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
	static const struct { bool rx, ry; u32 cond; const char* mask; } ifs[4] = {
		{ true, false, COND_X, "x" }, { false, true, COND_Y, "y" }, { true, true, COND_OR, "z" }, { true, true, COND_AND, "w" } };
	for (int i = 0; i < 4; i++)
	{
		const u32 at = vs_flow_cond(a, OP_IFC, ifs[i].rx, ifs[i].ry, ifs[i].cond, 0, 0);
		vs_mov(a, R(0), ifs[i].mask, C(91), "w");
		vs_patch(a, at, vs_here(a), 0);
	}
}

// CMP with different ops on x and y, and refs of false
static void b_cmp_mixed(vsasm* a, int p)
{
	vs_mov(a, R(0), NULL, C(91), "z");
	vs_cmp(a, p ? CMP_GE : CMP_LT, p ? CMP_NE : CMP_EQ, IN(1), IN(2), IDX_NONE, vs_desc(a, NULL, "yx", "wz", NULL));
	static const struct { bool rx, ry; u32 cond; const char* mask; } ifs[4] = {
		{ false, false, COND_X, "x" }, { false, false, COND_Y, "y" }, { false, true, COND_OR, "z" }, { true, false, COND_AND, "w" } };
	for (int i = 0; i < 4; i++)
	{
		const u32 at = vs_flow_cond(a, OP_IFC, ifs[i].rx, ifs[i].ry, ifs[i].cond, 0, 0);
		vs_mov(a, R(0), ifs[i].mask, C(91), "w");
		vs_patch(a, at, vs_here(a), 0);
	}
}

// Flow control. The bool uniforms b0 and b2 are true and b1 is false. The integer ones are i0 = (2, 1, 3), i1 = (0, 5,
// 1), i2 = (3, 0, 2) and i3 = (255, 0, 1)
static void setup_flow(int p)
{
	setup_ramp(p);
	kat_uniform_bools(0x5);
	kat_uniform_int(0, 2, 1, 3);
	kat_uniform_int(1, 0, 5, 1);
	kat_uniform_int(2, 3, 0, 2);
	kat_uniform_int(3, 255, 0, 1);
	kat_uniform_f(88, 256, 256, 256, 256);
	kat_uniform_f(89, 4096, 4096, 4096, 4096);
}

static void add_const(vsasm* a, const char* mask, int k)
{
	vs_op2(a, OP_ADD, R(0), mask, C(k), "x", R(0), NULL);
}

enum {
	F_IFU_TRUE, F_IFU_FALSE, F_IFU_ELSE, F_IFU_NESTED, F_IFC_ELSE, F_CALL, F_CALLU, F_CALLC, F_CALL_NESTED,
	F_JMPU, F_JMPU_NOT, F_JMPC, F_LOOP, F_LOOP_AL, F_LOOP_ZERO, F_LOOP_NESTED, F_BREAKC, F_BREAK_IF, F_LOOP_LONG,
};
static void b_flow(vsasm* a, int f)
{
	vs_mov(a, R(0), NULL, C(91), "z");
	u32 at, at2, sub_at = 0, sub2_at = 0;
	switch (f)
	{
	case F_IFU_TRUE:
	case F_IFU_FALSE:
		at = vs_flow_uniform(a, OP_IFU, f == F_IFU_TRUE ? 0 : 1, 0, 0);
		add_const(a, "x", 3);
		vs_patch(a, at, vs_here(a), 0);
		add_const(a, "y", 1);
		break;
	case F_IFU_ELSE:
		at = vs_flow_uniform(a, OP_IFU, 1, 0, 0);
		add_const(a, "x", 3);
		at2 = vs_here(a);
		add_const(a, "y", 5);
		add_const(a, "z", 2);
		vs_patch(a, at, at2, vs_here(a) - at2);
		add_const(a, "w", 1);
		break;
	case F_IFU_NESTED:
		at = vs_flow_uniform(a, OP_IFU, 0, 0, 0);
		add_const(a, "x", 2);
		at2 = vs_flow_uniform(a, OP_IFU, 1, 0, 0);
		add_const(a, "y", 7);
		{
			const u32 e = vs_here(a);
			add_const(a, "z", 4);
			vs_patch(a, at2, e, vs_here(a) - e);
		}
		add_const(a, "w", 3);
		vs_patch(a, at, vs_here(a), 0);
		break;
	case F_IFC_ELSE:
		vs_cmp(a, CMP_LT, CMP_GE, IN(1), IN(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		at = vs_flow_cond(a, OP_IFC, true, true, COND_AND, 0, 0);
		add_const(a, "xy", 6);
		at2 = vs_here(a);
		add_const(a, "zw", 9);
		vs_patch(a, at, at2, vs_here(a) - at2);
		break;
	case F_CALL:
	case F_CALLU:
	case F_CALLC:
	case F_CALL_NESTED:
		if (f == F_CALLC)
			vs_cmp(a, CMP_GT, CMP_GT, IN(1), IN(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		add_const(a, "x", 1);
		if (f == F_CALLU)
		{
			sub_at = vs_flow_uniform(a, OP_CALLU, 0, 0, 0);
			sub2_at = vs_flow_uniform(a, OP_CALLU, 1, 0, 0);
		}
		else if (f == F_CALLC)
		{
			sub_at = vs_flow_cond(a, OP_CALLC, true, false, COND_X, 0, 0);
			sub2_at = vs_flow_cond(a, OP_CALLC, true, false, COND_Y, 0, 0);
		}
		else
			sub_at = vs_flow_uniform(a, OP_CALL, 0, 0, 0);
		add_const(a, "w", 2);
		break;
	case F_JMPU:
	case F_JMPU_NOT:
		at = vs_flow_uniform(a, OP_JMPU, f == F_JMPU ? 0 : 2, 0, f == F_JMPU_NOT);
		add_const(a, "x", 3);
		add_const(a, "y", 4);
		vs_patch(a, at, vs_here(a), f == F_JMPU_NOT);
		add_const(a, "z", 5);
		break;
	case F_JMPC:
		vs_cmp(a, CMP_LE, CMP_LE, IN(1), IN(2), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		at = vs_flow_cond(a, OP_JMPC, true, true, COND_OR, 0, 0);
		add_const(a, "xy", 3);
		vs_patch(a, at, vs_here(a), 0);
		add_const(a, "zw", 2);
		break;
	case F_LOOP:
	case F_LOOP_ZERO:
		at = vs_flow_uniform(a, OP_LOOP, f == F_LOOP ? 0 : 1, 0, 0);
		add_const(a, "x", 1);
		vs_op2(a, OP_ADD, R(0), "y", IN(1), "x", R(0), NULL);
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	case F_LOOP_LONG:
		// 256 iterations of x += 0.25 (c1.z)
		at = vs_flow_uniform(a, OP_LOOP, 3, 0, 0);
		vs_op2(a, OP_ADD, R(0), "x", C(1), "z", R(0), NULL);
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	case F_LOOP_AL:
		// r0.xy += c[aL] with aL = 1, 4, 7
		at = vs_flow_uniform(a, OP_LOOP, 0, 0, 0);
		vs_alu(a, OP_ADD, R(0), C(0), R(0), IDX_AL, vs_desc(a, "xyz", "xzw", NULL, NULL));
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	case F_LOOP_NESTED:
		at = vs_flow_uniform(a, OP_LOOP, 0, 0, 0);
		add_const(a, "x", 1);
		at2 = vs_flow_uniform(a, OP_LOOP, 2, 0, 0);
		vs_alu(a, OP_ADD, R(0), C(0), R(0), IDX_AL, vs_desc(a, "y", "x", NULL, NULL));
		vs_patch(a, at2, vs_here(a) - 1, 0);
		// aL of the outer loop again after the inner one
		vs_alu(a, OP_ADD, R(0), C(0), R(0), IDX_AL, vs_desc(a, "z", "x", NULL, NULL));
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	case F_BREAKC:
		// Breaks once r0.x >= v1.x
		at = vs_flow_uniform(a, OP_LOOP, 3, 0, 0);
		add_const(a, "x", 1);
		vs_cmp(a, CMP_GE, CMP_GE, R(0), IN(1), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		vs_flow_cond(a, OP_BREAKC, true, true, COND_X, 0, 0);
		add_const(a, "y", 1);
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	case F_BREAK_IF:
		// BREAK inside an IFC inside a loop
		at = vs_flow_uniform(a, OP_LOOP, 3, 0, 0);
		add_const(a, "x", 1);
		vs_cmp(a, CMP_GE, CMP_GE, R(0), IN(1), IDX_NONE, vs_desc(a, NULL, NULL, NULL, NULL));
		at2 = vs_flow_cond(a, OP_IFC, true, true, COND_X, 0, 0);
		vs_simple(a, OP_BREAK);
		vs_patch(a, at2, vs_here(a), 0);
		add_const(a, "y", 1);
		vs_patch(a, at, vs_here(a) - 1, 0);
		break;
	}
	if (sub_at)
	{
		// Subroutines after a jump over them
		const u32 jmp = vs_flow_uniform(a, OP_JMPU, 0, 0, 0);
		u32 s = vs_here(a);
		add_const(a, "y", 2);
		if (f == F_CALL_NESTED)
		{
			const u32 inner = vs_flow_uniform(a, OP_CALL, 0, 0, 0);
			add_const(a, "y", 4);
			const u32 s2 = vs_here(a);
			add_const(a, "z", 3);
			vs_patch(a, inner, s2, 1);
			vs_patch(a, sub_at, s, s2 - s);
		}
		else
			vs_patch(a, sub_at, s, 1);
		if (sub2_at)
		{
			s = vs_here(a);
			add_const(a, "z", 6);
			vs_patch(a, sub2_at, s, 1);
		}
		vs_patch(a, jmp, vs_here(a), 0);
	}
}

// Registration

static vs_test tests_buf[160];
static int tests_used;

static void t_vs(kat_ctx* c, int index)
{
	const vs_test* t = &tests_buf[index >> 8];
	run_vs(c, t, index & 0xFF);
}

static void add(const char* id, vs_body body, int param, vs_setup setup)
{
	kat_add(id, t_vs, (tests_used << 8) | param);
	const kat_values* v = &kat_tests[kat_test_count - 1].values;
	tests_buf[tests_used++] = (vs_test){ body, setup, v };
	static vsasm a;
	vs_init(&a);
	inputs_read = 0;
	inputs_direct = false;
	body(&a, param);
	if (v->cases && v->inputs_read == inputs_read && v->inputs_direct == inputs_direct)
		return;
	char msg[KAT_ID_LEN + 64];
	snprintf(msg, sizeof(msg), "%s has no row in values.tsv or reads other operands", id);
	kat_fatal(msg);
}

// Output maps, uniform transfers, the entry point and the output attribute clocks, drawn as the gradient quad of
// base.gradient (position v0, colour v1, texture coordinates v2) through a program assembled here
static const float OM_CORNERS[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 0.5f }, { 0, 0, 1, 1 }, { 1, 1, 1, 0 } };

// Output registers in mask, maps for the enabled ones in order
static void outmap(u32 mask, const u32* maps, u32 n)
{
	reg(GPUREG_SH_OUTMAP_TOTAL, n);
	for (u32 i = 0; i < 7; i++)
		reg(GPUREG_SH_OUTMAP_O0 + i, i < n ? maps[i] : 0x1F1F1F1F);
	reg(GPUREG_VSH_OUTMAP_MASK, mask);
	reg(GPUREG_VSH_OUTMAP_TOTAL1, n - 1);
	reg(GPUREG_VSH_OUTMAP_TOTAL2, n - 1);
	regm(GPUREG_PRIMITIVE_CONFIG, 0x1, n - 1);
}

// Uniforms in float24 transfer mode, consecutive from first
static void uniforms_f24(u32 first, const float (*v)[4], u32 count)
{
	reg(GPUREG_VSH_FLOATUNIFORM_CONFIG, first);
	for (u32 i = 0; i < count; i++)
	{
		const u32 x = f24(v[i][0]), y = f24(v[i][1]), z = f24(v[i][2]), w = f24(v[i][3]);
		const u32 words[3] = { (z >> 16) | (w << 8), (y >> 8) | (z << 16), x | (y << 24) };
		GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA, words, 3);
	}
}

// p 0 a disabled o1 between position (o0) and colour (o2), 1 colour split over o1 (r, g) and o2 (b, a), 2 colour alpha
// not mapped, 3 no colour semantic mapped, 4 colour red mapped twice, o1.x (the vertex) and o2.x (0.25), 5 colour from
// o15, 6 position components in reverse order, 7 colour c10 + c11 sent in one float24 transfer, 8 entry point 3, behind
// a program that writes red, 9 the colour clock off, 10 the texture coordinate 0 clock off with texture 0 replacing the
// colour
static void t_outmap(kat_ctx* c, int p)
{
	static vsasm a;
	vs_init(&a);
	const u32 junk = C(20);
	kat_uniform_f(20, 0.2f, 0.9f, 0.1f, 0.6f);
	kat_uniform_f(21, 0.25f, 0.25f, 0.25f, 0.25f);
	kat_uniform_f(22, 1.0f, 0.0f, 0.0f, 1.0f);
	if (p == 8)
	{
		vs_mov(&a, O(0), NULL, V(0), NULL);
		vs_mov(&a, O(1), NULL, C(22), NULL);
		vs_simple(&a, OP_END);
	}
	if (p == 6)
		vs_mov(&a, O(0), NULL, V(0), "wzyx");
	else
		vs_mov(&a, O(0), NULL, V(0), NULL);
	switch (p)
	{
	case 0:
		vs_mov(&a, O(1), NULL, junk, NULL);
		vs_mov(&a, O(2), NULL, V(1), NULL);
		break;
	case 1:
		vs_mov(&a, O(1), NULL, V(1), NULL);
		vs_mov(&a, O(2), NULL, V(1), "zwzw");
		break;
	case 4:
		vs_mov(&a, O(1), NULL, V(1), NULL);
		vs_mov(&a, O(2), NULL, C(21), NULL);
		break;
	case 5:
		vs_mov(&a, O(15), NULL, V(1), NULL);
		break;
	case 7:
		vs_mov(&a, R(0), NULL, C(11), NULL);
		vs_op2(&a, OP_ADD, O(1), NULL, C(10), NULL, R(0), NULL);
		break;
	default:
		vs_mov(&a, O(1), NULL, V(1), NULL);
		vs_mov(&a, O(2), NULL, V(2), NULL);
		break;
	}
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);
	if (p == 8)
		reg(GPUREG_VSH_ENTRYPOINT, 0x7FFF0000 | 3);

	const u32 pos = 0x03020100, col = 0x0B0A0908, tc0 = 0x1F1F0D0C;
	switch (p)
	{
	case 0:
	{
		const u32 m[2] = { pos, col };
		outmap(0x5, m, 2);
		break;
	}
	case 1:
	{
		const u32 m[3] = { pos, 0x1F1F0908, 0x1F1F0B0A };
		outmap(0x7, m, 3);
		break;
	}
	case 2:
	{
		const u32 m[3] = { pos, 0x1F0A0908, tc0 };
		outmap(0x7, m, 3);
		break;
	}
	case 3:
	{
		const u32 m[3] = { pos, tc0, 0x1F1F1F1F };
		outmap(0x7, m, 3);
		break;
	}
	case 4:
	{
		const u32 m[3] = { pos, col, 0x1F1F1F08 };
		outmap(0x7, m, 3);
		break;
	}
	case 5:
	{
		const u32 m[2] = { pos, col };
		outmap(0x8001, m, 2);
		break;
	}
	case 6:
	{
		const u32 m[3] = { 0x00010203, col, tc0 };
		outmap(0x7, m, 3);
		break;
	}
	case 7:
	{
		const float v[2][4] = { { 0.5f, 0.125f, 0.25f, 0.75f }, { 0.25f, 0.5f, 0.0f, 0.125f } };
		uniforms_f24(10, v, 2);
		const u32 m[2] = { pos, col };
		outmap(0x3, m, 2);
		break;
	}
	default:
	{
		const u32 m[3] = { pos, col, tc0 };
		outmap(0x7, m, 3);
		break;
	}
	}
	if (p == 9)
		reg(GPUREG_SH_OUTATTR_CLOCK, 0x01010701);
	if (p == 10)
	{
		reg(GPUREG_SH_OUTATTR_CLOCK, 0x01010703 & ~0x100u);
		kat_tex t;
		kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t, 0xC10C);
		kat_tex_bind(0, &t, 0, 0, 0);
		kat_tex_units(1, false, false, 0);
		kat_tev_replace(SRC_TEX0);
	}
	kat_quad4(c, -1, -1, 1, 1, -0.5f, OM_CORNERS);
}

// The four components of a constant output mapped to the undefined semantic p, after the position and the colour
static void t_semantic(kat_ctx* c, int p)
{
	static vsasm a;
	vs_init(&a);
	kat_uniform_f(20, 0.2f, 0.9f, 0.1f, 0.6f);
	vs_mov(&a, O(0), NULL, V(0), NULL);
	vs_mov(&a, O(1), NULL, V(1), NULL);
	vs_mov(&a, O(2), NULL, C(20), NULL);
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);
	const u32 m[3] = { 0x03020100, 0x0B0A0908, 0x01010101u * p };
	outmap(0x7, m, 3);
	kat_quad4(c, -1, -1, 1, 1, -0.5f, OM_CORNERS);
}

// The uniform file as 12x8 cells of 4x4 pixels, c0 to c95 row by row from the bottom, red rising along the rows and
// green along the columns, after a write of white past c95. The write is at index p, or for p 95 it is two vectors from
// c95 on
static void t_uniform_index(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 48, 32, 0, 0);
	static vsasm a;
	vs_init(&a);
	vs_alu(&a, OP_MOVA, 0, V(1), 0, IDX_NONE, vs_desc(&a, "xy", NULL, NULL, NULL));
	vs_mov(&a, O(0), NULL, V(0), NULL);
	vs_alu(&a, OP_MOV, R(0), C(0), 0, IDX_A0X, vs_desc(&a, NULL, NULL, NULL, NULL));
	vs_mov(&a, O(1), NULL, R(0), NULL);
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);
	const u32 m[2] = { 0x03020100, 0x0B0A0908 };
	outmap(0x3, m, 2);
	for (int i = 0; i < 96; i++)
		kat_uniform_f(i, (i % 12) / 11.0f, (i / 12) / 7.0f, 0.3f, 1.0f);
	if (p == 95)
	{
		const union { float f[8]; u32 u[8]; } v = { { 1, 0.3f, 1, 1, 1, 1, 1, 1 } };
		reg(GPUREG_VSH_FLOATUNIFORM_CONFIG, 0x80000000 | p);
		GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA, v.u, 8);
	}
	else
		kat_uniform_f(p, 1, 1, 1, 1);
	static const u8 order[6] = { 0, 1, 2, 0, 2, 3 };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 96 * 6, &first);
	memset(v, 0, 96 * 6 * sizeof(*v));
	for (int i = 0; i < 96 * 6; i++)
	{
		const int cell = i / 6, k = order[i % 6];
		v[i].pos[0] = (cell % 12 + (k == 1 || k == 2)) / 6.0f - 1;
		v[i].pos[1] = (cell / 12 + (k >= 2)) / 4.0f - 1;
		v[i].pos[2] = -0.5f;
		v[i].pos[3] = 1.0f;
		v[i].col[0] = cell;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 96 * 6);
}

void kat_register_vs(void)
{
	char id[KAT_ID_LEN];

	// Every test but outmap and clock runs through the encoder (MOV, MUL, ADD, MAX, MIN, FLR, MAD), so only the
	// instructions under test are listed
	add("vs.encode.general", b_encode, 0, NULL);
	add("vs.encode.special", b_encode, 0, NULL);

	static const struct { const char* name; int op; } bin[] = {
		{ "add", OP_ADD },
		{ "mul", OP_MUL },
		{ "dp3", OP_DP3 },
		{ "dp4", OP_DP4 },
		{ "dph", OP_DPH },
		{ "dphi", OP_DPHI },
		{ "dst", OP_DST },
		{ "dsti", OP_DSTI },
		{ "sge", OP_SGE },
		{ "sgei", OP_SGEI },
		{ "slt", OP_SLT },
		{ "slti", OP_SLTI },
		{ "max", OP_MAX },
		{ "min", OP_MIN },
	};
	for (int i = 0; i < N(bin); i++)
	{
		snprintf(id, sizeof(id), "vs.op.%s.general", bin[i].name);
		add(id, b_binary, bin[i].op, NULL);
		snprintf(id, sizeof(id), "vs.op.%s.special", bin[i].name);
		add(id, b_binary, bin[i].op, NULL);
	}
	add("vs.op.mad.general", b_mad, 0, NULL);
	add("vs.op.mad.special", b_mad, 0, NULL);
	add("vs.op.madi.general", b_mad, 1, NULL);
	add("vs.op.flr.general", b_unary, OP_FLR, NULL);
	add("vs.op.flr.special", b_unary, OP_FLR, NULL);
	add("vs.op.litp.general", b_unary, OP_LITP, NULL);
	add("vs.op.litp.special", b_unary, OP_LITP, NULL);

	static const struct { const char* name; int op; } un[] = {
		{ "rcp.positive", OP_RCP },
		{ "rcp.general", OP_RCP },
		{ "rcp.special", OP_RCP },
		{ "rsq.positive", OP_RSQ },
		{ "rsq.special", OP_RSQ },
		{ "ex2.range", OP_EX2 },
		{ "ex2.special", OP_EX2 },
		{ "lg2.positive", OP_LG2 },
		{ "lg2.special", OP_LG2 },
	};
	for (int i = 0; i < N(un); i++)
	{
		snprintf(id, sizeof(id), "vs.op.%s", un[i].name);
		add(id, b_scalar, un[i].op, NULL);
	}

	static const char* mods[] = { "swizzle_src1", "swizzle_src2", "negate_src1", "negate_src2", "mad_negate_src3",
	                              "mad_swizzles", "mask_xz", "mask_w", "mask_yzw", "swizzle_repeat" };
	for (int m = 0; m < N(mods); m++)
	{
		snprintf(id, sizeof(id), "vs.modifier.%s", mods[m]);
		add(id, b_modifier, m, NULL);
	}

	// The input registers v1-v3 read directly
	static const char* inputs[] = { "add_i1_i2", "add_i2_i1", "mad_i1_i2_i3", "mad_i1_i3_i1", "add_i1_i1",
		                            "add_i1_i2_nops" };
	for (int m = 0; m < N(inputs); m++)
	{
		snprintf(id, sizeof(id), "vs.input.%s", inputs[m]);
		add(id, b_input, m, NULL);
	}
	static const char* hazards[H_COUNT] = { "mul_add", "dp4_mul", "rcp_mul", "ex2_add", "mask_read" };
	for (int h = 0; h < 2 * H_COUNT; h++)
	{
		snprintf(id, sizeof(id), "vs.hazard.%s%s", hazards[h % H_COUNT], h >= H_COUNT ? "_nops" : "");
		add(id, b_hazard, (h % H_COUNT) | (h >= H_COUNT ? 0x10 : 0), NULL);
	}

	add("vs.uniform.src1", b_uniform, U_SRC1, setup_ramp);
	add("vs.uniform.src2_inverted", b_uniform, U_SRC2_INV, setup_ramp);
	add("vs.uniform.mad_src2", b_uniform, U_MAD_SRC2, setup_ramp);
	add("vs.uniform.madi_src3", b_uniform, U_MADI_SRC3, setup_ramp);
	add("vs.uniform.c95", b_uniform, U_C95, setup_c95);
	kat_add("vs.uniform.f24_transfer", t_outmap, 7);
	static const u8 indices[4] = { 96, 127, 128, 255 };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "vs.uniform.index%d", indices[i]);
		kat_add(id, t_uniform_index, indices[i]);
	}
	kat_add("vs.uniform.past_c95", t_uniform_index, 95);
	add("vs.relative.a0", b_relative, 0, setup_relative);
	add("vs.relative.inverted", b_relative, 1, setup_relative);
	add("vs.relative.mova_x_only", b_relative, 2, setup_relative);

	static const char* cmps[] = { "eq", "ne", "lt", "le", "gt", "ge", "unk6", "unk7" };
	for (int op = 0; op < 8; op++)
	{
		snprintf(id, sizeof(id), "vs.cmp.%s", cmps[op]);
		add(id, b_cmp, op, NULL);
	}
	add("vs.cmp.mixed_lt_eq", b_cmp_mixed, 0, NULL);
	add("vs.cmp.mixed_ge_ne", b_cmp_mixed, 1, NULL);

	static const char* flows[] = { "ifu_true", "ifu_false", "ifu_else", "ifu_nested", "ifc_else", "call", "callu",
	                               "callc", "call_nested", "jmpu", "jmpu_not", "jmpc", "loop", "loop_al",
	                               "loop_zero", "loop_nested", "breakc", "break_in_if", "loop_256" };
	for (int f = 0; f < N(flows); f++)
	{
		snprintf(id, sizeof(id), "vs.flow.%s", flows[f]);
		add(id, b_flow, f, setup_flow);
	}
	kat_add("vs.flow.entry_offset", t_outmap, 8);

	static const char* om[7] = { "gap", "split_color", "unmapped_alpha", "unmapped_color", "duplicate", "o15",
		                         "position_reversed" };
	for (int i = 0; i < 7; i++)
	{
		snprintf(id, sizeof(id), "vs.outmap.%s", om[i]);
		kat_add(id, t_outmap, i);
	}
	static const u8 semantics[9] = { 0x11, 0x15, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E };
	for (int i = 0; i < 9; i++)
	{
		snprintf(id, sizeof(id), "vs.outmap.semantic_0x%02x", semantics[i]);
		kat_add(id, t_semantic, semantics[i]);
	}
	kat_add("vs.clock.color_off", t_outmap, 9);
	kat_add("vs.clock.texcoord0_off", t_outmap, 10);
}
