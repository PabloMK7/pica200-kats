// A small PICA shader assembler for programs built at run time (layouts as in nihstro's shader_bytecode.h).
#pragma once

#include <3ds/types.h>
#include <stdbool.h>

#define VSASM_MAX_CODE 512
#define VSASM_MAX_DESC 128

typedef struct vsasm {
	u32 code[VSASM_MAX_CODE];
	u32 n;
	u32 desc[VSASM_MAX_DESC];
	u32 nd;
} vsasm;

// Registers. Sources are v0-v15, r0-r15 and c0-c95, destinations o0-o15 and r0-r15
#define V(i) (i)
#define R(i) (0x10 + (i))
#define C(i) (0x20 + (i))
#define O(i) (i)

// Address register index of the 7-bit source
enum { IDX_NONE = 0, IDX_A0X = 1, IDX_A0Y = 2, IDX_AL = 3 };

enum {
	OP_ADD = 0x00, OP_DP3 = 0x01, OP_DP4 = 0x02, OP_DPH = 0x03, OP_DST = 0x04, OP_EX2 = 0x05, OP_LG2 = 0x06,
	OP_LITP = 0x07, OP_MUL = 0x08, OP_SGE = 0x09, OP_SLT = 0x0A, OP_FLR = 0x0B, OP_MAX = 0x0C, OP_MIN = 0x0D,
	OP_RCP = 0x0E, OP_RSQ = 0x0F, OP_MOVA = 0x12, OP_MOV = 0x13, OP_DPHI = 0x18, OP_DSTI = 0x19, OP_SGEI = 0x1A,
	OP_SLTI = 0x1B, OP_BREAK = 0x20, OP_NOP = 0x21, OP_END = 0x22, OP_BREAKC = 0x23, OP_CALL = 0x24,
	OP_CALLC = 0x25, OP_CALLU = 0x26, OP_IFU = 0x27, OP_IFC = 0x28, OP_LOOP = 0x29, OP_EMIT = 0x2A,
	OP_SETEMIT = 0x2B, OP_JMPC = 0x2C, OP_JMPU = 0x2D, OP_CMP = 0x2E, OP_MADI = 0x30, OP_MAD = 0x38,
};

enum { CMP_EQ = 0, CMP_NE, CMP_LT, CMP_LE, CMP_GT, CMP_GE, CMP_UNK6, CMP_UNK7 };
enum { COND_OR = 0, COND_AND, COND_X, COND_Y };

void vs_init(vsasm* a);

// Operand descriptor. The mask is like "xyzw" or "xz", the swizzles like "xyzw" or "-yzwx", where a leading - negates
u32 vs_desc(vsasm* a, const char* mask, const char* sw1, const char* sw2, const char* sw3);

// Two-source arithmetic (src2 may be 0 for one-source ops). src1 is the 7-bit source that idx applies to
void vs_alu(vsasm* a, u32 op, u32 dst, u32 src1, u32 src2, u32 idx, u32 desc);
// Inverted forms (DPHI, DSTI, SGEI, SLTI), where src2 is the 7-bit source
void vs_alui(vsasm* a, u32 op, u32 dst, u32 src1, u32 src2, u32 idx, u32 desc);
// The 7-bit source is src2 in MAD and src3 in MADI (inverted). desc must be below 32
void vs_mad(vsasm* a, bool inverted, u32 dst, u32 src1, u32 src2, u32 src3, u32 idx, u32 desc);
void vs_cmp(vsasm* a, u32 cmpx, u32 cmpy, u32 src1, u32 src2, u32 idx, u32 desc);
void vs_simple(vsasm* a, u32 op);
void vs_setemit(vsasm* a, u32 vertex, bool prim, bool winding);

// Flow control. Returns the address of the instruction, for vs_patch
u32 vs_flow_cond(vsasm* a, u32 op, bool refx, bool refy, u32 cond, u32 dst, u32 num);
u32 vs_flow_uniform(vsasm* a, u32 op, u32 uniform, u32 dst, u32 num);
void vs_patch(vsasm* a, u32 at, u32 dst, u32 num);

// Shorthands with the identity swizzles
void vs_mov(vsasm* a, u32 dst, const char* mask, u32 src, const char* sw);
void vs_op2(vsasm* a, u32 op, u32 dst, const char* mask, u32 src1, const char* sw1, u32 src2, const char* sw2);
// The colour of any value, dst = 1 where src is a NaN and src / 2 clamped to 0-0.75 elsewhere. dst and the two temporaries
// after it are written, and consts is a temporary with (0, 0.5, 0.75, 1)
void vs_nan_colour(vsasm* a, u32 dst, u32 src, u32 consts);

static inline u32 vs_here(const vsasm* a)
{
	return a->n;
}
