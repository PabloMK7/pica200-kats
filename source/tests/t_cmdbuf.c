// Command list jumps (CMDBUF_SIZE, CMDBUF_ADDR, CMDBUF_JUMP of channels 0 and 1). Each part of the list draws one
// column, so a part the GPU does not reach leaves its column empty, and without its last part the list never finishes
// (a timeout)
#include <stdio.h>
#include "kat.h"

static const float COLS[4][4] = {
	{ 1.0f, 0.1f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.3f, 1.0f }, { 0.2f, 0.0f, 1.0f, 1.0f }, { 0.9f, 0.9f, 0.2f, 1.0f },
};

static void column(kat_ctx* c, int k, int n)
{
	const float w = 2.0f / n;
	kat_quad(c, -1 + k * w, -1, -1 + (k + 1) * w, 1, -0.5f, COLS[k]);
}

// p 0 one jump through channel 0, 1 through channel 1
static void t_jump(kat_ctx* c, int p)
{
	column(c, 0, 2);
	kat_cmdbuf_jump(c, p, 0x8000, false, 0, 0);
	column(c, 1, 2);
}

// A jump to a part elsewhere and a jump back to just after the first one, through the other channel
static void t_return(kat_ctx* c, int p)
{
	(void)p;
	column(c, 0, 3);
	const u32 back = kat_cmdbuf_jump(c, 0, 0x8000, false, 0, 0);
	column(c, 1, 3);
	kat_cmdbuf_jump(c, 1, back, false, 0, 0);
	column(c, 2, 3);
}

// Four parts, the jumps alternating between the channels
static void t_chain(kat_ctx* c, int p)
{
	(void)p;
	static const u32 dest[3] = { 0x8000, 0xA000, 0xC000 };
	column(c, 0, 4);
	for (int k = 0; k < 3; k++)
	{
		kat_cmdbuf_jump(c, k & 1, dest[k], false, 0, 0);
		column(c, k + 1, 4);
	}
}

// A write after the jump in the same 16-byte block. The constant colour of stage 0 is red before the jump, the write
// after it makes it green, and the part after the jump draws with it
static void t_trailing(kat_ctx* c, int p)
{
	(void)p;
	kat_tev(0, TEV_SRC(SRC_CONSTANT, 0, 0, SRC_CONSTANT, 0, 0), 0, 0, 0xFF0000FF, 0);
	kat_cmdbuf_jump(c, 0, 0x8000, true, GPUREG_TEXENV0_COLOR, 0xFF00FF00);
	kat_quad(c, -1, -1, 1, 1, -0.5f, COLS[3]);
}

void kat_register_cmdbuf(void)
{
	kat_add("cmdbuf.jump.channel0", t_jump, 0);
	kat_add("cmdbuf.jump.channel1", t_jump, 1);
	kat_add("cmdbuf.jump.return", t_return, 0);
	kat_add("cmdbuf.jump.chain", t_chain, 0);
	// Azahar takes the jump at once
	kat_add("cmdbuf.jump.trailing", t_trailing, 0);
}
