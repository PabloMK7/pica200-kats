// PICA shader assembler, see vsasm.h.
#include <string.h>
#include <3ds/svc.h>
#include "vsasm.h"

// The 5-bit source fields only reach inputs and temporaries, a uniform there would read a temporary
static u32 src5(u32 r)
{
	if (r > 0x1F)
		svcBreak(USERBREAK_PANIC);
	return r;
}

static void emit(vsasm* a, u32 word)
{
	if (a->n >= VSASM_MAX_CODE)
		svcBreak(USERBREAK_PANIC);
	a->code[a->n++] = word;
}

void vs_init(vsasm* a)
{
	a->n = 0;
	a->nd = 0;
}

static u32 selector(const char* sw, u32* negate)
{
	*negate = 0;
	if (!sw)
		sw = "xyzw";
	if (*sw == '-')
	{
		*negate = 1;
		sw++;
	}
	if (!*sw)
		sw = "xyzw";
	u32 out = 0;
	const size_t len = strlen(sw);
	for (int i = 0; i < 4; i++)
	{
		// A short swizzle repeats its last component, as in "x" for "xxxx"
		const char ch = sw[i < (int)len ? i : (int)len - 1];
		const u32 v = ch == 'x' ? 0 : ch == 'y' ? 1 : ch == 'z' ? 2 : 3;
		out |= v << (2 * (3 - i));
	}
	return out;
}

u32 vs_desc(vsasm* a, const char* mask, const char* sw1, const char* sw2, const char* sw3)
{
	u32 m = 0;
	for (const char* p = mask ? mask : "xyzw"; *p; p++)
		m |= 1u << (3 - (*p == 'x' ? 0 : *p == 'y' ? 1 : *p == 'z' ? 2 : 3));
	u32 n1, n2, n3;
	const u32 s1 = selector(sw1, &n1), s2 = selector(sw2, &n2), s3 = selector(sw3, &n3);
	const u32 d = m | (n1 << 4) | (s1 << 5) | (n2 << 13) | (s2 << 14) | (n3 << 22) | (s3 << 23);
	for (u32 i = 0; i < a->nd; i++)
		if (a->desc[i] == d)
			return i;
	if (a->nd >= VSASM_MAX_DESC)
		svcBreak(USERBREAK_PANIC);
	a->desc[a->nd] = d;
	return a->nd++;
}

void vs_alu(vsasm* a, u32 op, u32 dst, u32 src1, u32 src2, u32 idx, u32 desc)
{
	emit(a, (op << 26) | (dst << 21) | (idx << 19) | (src1 << 12) | (src5(src2) << 7) | desc);
}

void vs_alui(vsasm* a, u32 op, u32 dst, u32 src1, u32 src2, u32 idx, u32 desc)
{
	emit(a, (op << 26) | (dst << 21) | (idx << 19) | (src5(src1) << 14) | (src2 << 7) | desc);
}

void vs_mad(vsasm* a, bool inverted, u32 dst, u32 src1, u32 src2, u32 src3, u32 idx, u32 desc)
{
	if (desc >= 32)
		svcBreak(USERBREAK_PANIC);
	const u32 op = inverted ? OP_MADI : OP_MAD;
	u32 w = (op << 26) | (dst << 24) | (idx << 22) | (src5(src1) << 17) | desc;
	if (inverted)
		w |= (src5(src2) << 12) | (src3 << 5);
	else
		w |= (src2 << 10) | (src5(src3) << 5);
	emit(a, w);
}

void vs_cmp(vsasm* a, u32 cmpx, u32 cmpy, u32 src1, u32 src2, u32 idx, u32 desc)
{
	emit(a, (OP_CMP << 26) | (cmpx << 24) | (cmpy << 21) | (idx << 19) | (src1 << 12) | (src5(src2) << 7) | desc);
}

void vs_simple(vsasm* a, u32 op)
{
	emit(a, op << 26);
}

void vs_setemit(vsasm* a, u32 vertex, bool prim, bool winding)
{
	emit(a, (OP_SETEMIT << 26) | (vertex << 24) | ((u32)prim << 23) | ((u32)winding << 22));
}

u32 vs_flow_cond(vsasm* a, u32 op, bool refx, bool refy, u32 cond, u32 dst, u32 num)
{
	const u32 at = a->n;
	emit(a, (op << 26) | ((u32)refx << 25) | ((u32)refy << 24) | (cond << 22) | (dst << 10) | num);
	return at;
}

u32 vs_flow_uniform(vsasm* a, u32 op, u32 uniform, u32 dst, u32 num)
{
	const u32 at = a->n;
	emit(a, (op << 26) | (uniform << 22) | (dst << 10) | num);
	return at;
}

void vs_patch(vsasm* a, u32 at, u32 dst, u32 num)
{
	a->code[at] = (a->code[at] & ~((0xFFFu << 10) | 0xFF)) | (dst << 10) | num;
}

void vs_mov(vsasm* a, u32 dst, const char* mask, u32 src, const char* sw)
{
	vs_alu(a, OP_MOV, dst, src, 0, IDX_NONE, vs_desc(a, mask, sw, NULL, NULL));
}

void vs_op2(vsasm* a, u32 op, u32 dst, const char* mask, u32 src1, const char* sw1, u32 src2, const char* sw2)
{
	vs_alu(a, op, dst, src1, src2, IDX_NONE, vs_desc(a, mask, sw1, sw2, NULL));
}

void vs_nan_colour(vsasm* a, u32 dst, u32 src, u32 consts)
{
	// max gives its second source for a NaN
	vs_op2(a, OP_MUL, dst, NULL, src, NULL, consts, "yyyy");
	vs_op2(a, OP_MAX, dst, NULL, dst, NULL, consts, "xxxx");
	vs_op2(a, OP_MIN, dst, NULL, dst, NULL, consts, "zzzz");
	// Only a NaN is neither >= 0 nor < 0
	vs_op2(a, OP_SGE, dst + 1, NULL, src, NULL, consts, "xxxx");
	vs_op2(a, OP_SLT, dst + 2, NULL, src, NULL, consts, "xxxx");
	vs_op2(a, OP_ADD, dst + 1, NULL, dst + 1, NULL, dst + 2, NULL);
	vs_op2(a, OP_ADD, dst + 1, NULL, consts, "wwww", dst + 1, "-xyzw");
	vs_op2(a, OP_ADD, dst, NULL, dst, NULL, dst + 1, NULL);
}
