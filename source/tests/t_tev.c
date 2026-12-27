// Texture combiners, with operations, operands in every slot, scales, sources, the combiner buffer and its update
// delay, and six chained stages. The inputs are three shape textures (one texel per 2x2 pixels) and a primary colour
// gradient with alpha
#include <stdio.h>
#include <string.h>
#include "kat.h"

static void inputs(kat_ctx* c)
{
	for (int i = 0; i < 3; i++)
	{
		kat_tex t;
		kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t, 0xA0 + i);
		kat_tex_bind(i, &t, 0, 0, 0);
	}
	kat_tex_units(7, false, false, 0);
}

static const float PRIMARY[4][4] = {
	{ 1.0f, 0.1f, 0.0f, 0.2f }, { 0.0f, 1.0f, 0.3f, 1.0f }, { 0.2f, 0.0f, 1.0f, 0.6f }, { 0.9f, 0.9f, 0.9f, 0.0f },
};
static void draw(kat_ctx* c)
{
	kat_quad4(c, -1, -1, 1, 1, -0.5f, PRIMARY);
}

#define ALL3(a, b, c) TEV_SRC(a, b, c, a, b, c)

enum { OP_REPLACE, OP_MODULATE, OP_ADD, OP_ADD_SIGNED, OP_LERP, OP_SUBTRACT, OP_DOT3_RGB, OP_DOT3_RGBA, OP_MAD,
       OP_ADD_MUL, OP_COUNT };

// On hardware, the undefined operations 10-15 repeat the last colour the stage gave. A draw with REPLACE and a
// constant is the left half and the undefined operation the right half, so both have the same colour
static void t_func_undefined(kat_ctx* c, int op)
{
	static const float white[4] = { 1, 1, 1, 1 };
	inputs(c);
	kat_tev(0, ALL3(SRC_CONSTANT, SRC_CONSTANT, SRC_CONSTANT), 0, TEV_FUNC(OP_REPLACE, OP_REPLACE), 0xFF3080E0, 0);
	kat_quad(c, -1, -1, 0, 1, -0.5f, white);
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(op, op), 0, 0);
	kat_quad(c, 0, -1, 1, 1, -0.5f, white);
}

static void t_func(kat_ctx* c, int op)
{
	inputs(c);
	// The alpha combiner has no dot product of its own. DOT3_RGBA takes it from the colour combiner only when the
	// alpha operation is a dot product too (tev.dot3.dot3_rgba_replace)
	const u32 alpha = op == OP_DOT3_RGB ? OP_REPLACE : op;
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(op, alpha), 0, 0);
	draw(c);
}

// DOT3_RGBA with DOT3_RGB as the alpha operation, which gives the dot product as DOT3_RGBA does
static void t_dot3_alpha_rgb(kat_ctx* c, int p)
{
	(void)p;
	inputs(c);
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(OP_DOT3_RGBA, OP_DOT3_RGB), 0, 0);
	draw(c);
}

// DOT3_RGBA with another alpha operation (p 0 replace, 1 modulate), which is undefined. Sixteen flat 8x8 cells drawn
// one after the other, cell k with the dot product 8k + 3 of the primary colour (128 + 4k, 128, 128) and white. On
// hardware the alpha seems to be the dot product the same pixel of the previously processed 2x2 quad had, so the first
// quad takes it from an earlier draw
static void t_dot3_stale(kat_ctx* c, int p)
{
	static const u32 alpha[2] = { OP_REPLACE, OP_MODULATE };
	kat_tev(0, ALL3(SRC_PRIMARY, SRC_CONSTANT, SRC_PRIMARY), 0, TEV_FUNC(OP_DOT3_RGBA, alpha[p]), 0xFFFFFFFF, 0);
	for (int k = 0; k < 16; k++)
	{
		const float col[4] = { (128 + 4 * k) / 255.0f, 128 / 255.0f, 128 / 255.0f, 0.5f };
		const float x0 = -1.0f + (k % 4) * 0.5f, y0 = -1.0f + (k / 4) * 0.5f;
		kat_quad(c, x0, y0, x0 + 0.5f, y0 + 0.5f, -0.5f, col);
	}
}

// The colour combiner keeps the last dot product it computed across draws, and a dot product as the alpha
// operation under another colour operation reads it. A full target draw whose dot product is 51 everywhere
// (cell 6 of t_dot3_stale) sets it
static const float SEED_COL[4] = { 152 / 255.0f, 128 / 255.0f, 128 / 255.0f, 0.5f };
static void dot3_seed(kat_ctx* c)
{
	kat_tev(0, ALL3(SRC_PRIMARY, SRC_CONSTANT, SRC_PRIMARY), 0, TEV_FUNC(OP_DOT3_RGBA, OP_DOT3_RGBA), 0xFFFFFFFF, 0);
	kat_quad(c, -1, -1, 1, 1, -0.5f, SEED_COL);
}

static void t_dot3_stale_seeded(kat_ctx* c, int p)
{
	dot3_seed(c);
	t_dot3_stale(c, p);
}

// The operations of t_dot3_stale in one draw with the seed's dot product, so the pixels that read a late dot
// product get the same value whatever the delay
static void t_dot3_one_draw(kat_ctx* c, int p)
{
	static const u32 alpha[2] = { OP_REPLACE, OP_MODULATE };
	dot3_seed(c);
	kat_tev(0, ALL3(SRC_PRIMARY, SRC_CONSTANT, SRC_PRIMARY), 0, TEV_FUNC(OP_DOT3_RGBA, alpha[p]), 0xFFFFFFFF, 0);
	kat_quad(c, -1, -1, 1, 1, -0.5f, SEED_COL);
}

// A dot product as the alpha operation under another colour operation
static const u32 ALPHA_DOT3[6][2] = { { OP_REPLACE, OP_DOT3_RGB },   { OP_REPLACE, OP_DOT3_RGBA },
	                                  { OP_MODULATE, OP_DOT3_RGB },  { OP_MODULATE, OP_DOT3_RGBA },
	                                  { OP_DOT3_RGB, OP_DOT3_RGB },  { OP_DOT3_RGB, OP_DOT3_RGBA } };
static void t_alpha_dot3(kat_ctx* c, int p)
{
	inputs(c);
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(ALPHA_DOT3[p][0], ALPHA_DOT3[p][1]), 0, 0);
	draw(c);
}

static void t_alpha_dot3_seeded(kat_ctx* c, int p)
{
	dot3_seed(c);
	t_alpha_dot3(c, p);
}

// The ten defined colour operands and the six undefined ones, on a replace with texture 0
static const u32 RGB_OPERANDS[16] = { 0, 1, 2, 3, 4, 5, 8, 9, 12, 13, 6, 7, 10, 11, 14, 15 };
static void t_operand_rgb(kat_ctx* c, int i)
{
	inputs(c);
	const u32 m = RGB_OPERANDS[i];
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), TEV_OPS(m, 0, 0, 0, 0, 0), TEV_FUNC(OP_REPLACE, OP_REPLACE), 0, 0);
	draw(c);
}

static void t_operand_alpha(kat_ctx* c, int m)
{
	inputs(c);
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), TEV_OPS(0, 0, 0, m, 0, 0), TEV_FUNC(OP_REPLACE, OP_REPLACE), 0, 0);
	draw(c);
}

// On hardware, the bit above each alpha operand is ignored. The alpha is one minus the red of texture 0, times the
// constant's alpha (1), plus one minus it, so the image is the one of tev.operand.alpha_inv_red
static void t_operand_spare(kat_ctx* c, int p)
{
	(void)p;
	inputs(c);
	kat_tev(0, TEV_SRC(SRC_TEX0, 0, 0, SRC_TEX0, SRC_CONSTANT, SRC_CONSTANT), TEV_OPS(0, 0, 0, 3 | 8, 0 | 8, 1 | 8),
	        TEV_FUNC(OP_REPLACE, OP_MAD), 0xFFFFFFFF, 0);
	draw(c);
}

// Scale p (1, 2, 4 and the undefined 3) on RGB and alpha of a replace with texture 0
static void t_scale(kat_ctx* c, int p)
{
	inputs(c);
	kat_tev(0, ALL3(SRC_TEX0, 0, 0), 0, TEV_FUNC(OP_REPLACE, OP_REPLACE), 0, p | (p << 16));
	draw(c);
}

// Stage 1 replaces with a source, after stage 0 computed tex0 * tex1 + primary. The undefined sources are last
static const u32 SOURCES[16] = { SRC_PRIMARY, SRC_FRAG_PRIMARY, SRC_FRAG_SECONDARY, SRC_TEX0, SRC_TEX1, SRC_TEX2,
                                 SRC_TEX3, SRC_BUFFER, SRC_CONSTANT, SRC_PREVIOUS, 7, 8, 9, 10, 11, 12 };
static void t_source(kat_ctx* c, int i)
{
	inputs(c);
	reg(GPUREG_TEXENV_BUFFER_COLOR, 0x30C05090);
	kat_tev(0, ALL3(SRC_TEX0, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(OP_MAD, OP_MAD), 0, 0);
	const u32 s = SOURCES[i];
	if (s == SRC_TEX3)
		kat_proctex_setup(7);
	kat_tev(1, ALL3(s, 0, 0), 0, 0, 0x7020D040, 0);
	// The undefined sources are lit too, so that one that reads a fragment colour shows it
	if (s == SRC_FRAG_PRIMARY || s == SRC_FRAG_SECONDARY || i >= 10)
		kat_light_draw(c, PRIMARY);
	else
		draw(c);
}

// Stage 0 reading previous, p 0 in slot 1 of a replace, 1 in slot 2 of an add, with tex1 in slot 3
static void t_stage0_previous(kat_ctx* c, int p)
{
	inputs(c);
	const u32 src = p == 0 ? ALL3(SRC_PREVIOUS, SRC_TEX0, SRC_TEX1) : ALL3(SRC_TEX0, SRC_PREVIOUS, SRC_TEX1);
	kat_tev(0, src, 0, p == 0 ? 0 : TEV_FUNC(OP_ADD, OP_ADD), 0, 0);
	draw(c);
}

// On hardware, previous in stage 0 reads the stage's third source, colour and alpha (tev.stage0_previous.*_third_tex1)
// p 0-2 previous in slot 1 of a replace, with tex2, the primary colour or a constant in slot 3, 3 texture 3 as the only
// source with procedural texture off, 4 previous in slots 1 and 3 of an add with tex0 in slot 2, which gives zero
// according to 3dbrew
static void t_stage0_setup(kat_ctx* c, int p)
{
	static const u32 third[3] = { SRC_TEX2, SRC_PRIMARY, SRC_CONSTANT };
	inputs(c);
	if (p < 3)
		kat_tev(0, ALL3(SRC_PREVIOUS, SRC_TEX0, third[p]), 0, 0, 0x7020D040, 0);
	else if (p == 4)
		kat_tev(0, ALL3(SRC_PREVIOUS, SRC_TEX0, SRC_PREVIOUS), 0, TEV_FUNC(OP_ADD, OP_ADD), 0, 0);
	else
		kat_tev(0, ALL3(SRC_TEX3, 0, 0), 0, 0, 0, 0);
	draw(c);
}

// Slot 3 of the three-operand operations (multiply then add, interpolate, add then multiply) in a stage after stage 0.
// On hardware, when the three slots of a half (colour or alpha) all select sources below 8 (primary colour,
// fragment lighting, textures), slot 3 reads previous instead of its source, and only the one-minus bit of its
// operand applies. Each half follows this on its own. A constant, the buffer or previous in any slot avoids it.
// Stage 0 replaces with tex2 and the stages before the tested one pass it on, so previous is always tex2, which no
// tested stage selects itself. Slot 3 showing tex2 means that the quirk applied
#define TEXA TEV_SRC(SRC_TEX0, SRC_TEX1, SRC_PRIMARY, SRC_TEX0, SRC_TEX1, SRC_PRIMARY)
static const struct {
	u32 stage, src, ops, funcs;
} SLOT3[] = {
	{ 1, TEXA, 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, 0, TEV_FUNC(OP_LERP, OP_LERP) },
	{ 1, TEXA, 0, TEV_FUNC(OP_ADD_MUL, OP_ADD_MUL) },
	{ 3, TEXA, 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 5, TEXA, 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEV_SRC(SRC_TEX0, SRC_TEX1, SRC_PRIMARY, SRC_TEX0, 0, 0), 0, TEV_FUNC(OP_MAD, OP_REPLACE) },
	{ 1, TEV_SRC(SRC_TEX0, 0, 0, SRC_TEX0, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(OP_REPLACE, OP_MAD) },
	{ 1, TEV_SRC(SRC_TEX0, SRC_TEX1, SRC_PRIMARY, SRC_PREVIOUS, SRC_TEX1, SRC_BUFFER), 0,
	  TEV_FUNC(OP_MAD, OP_REPLACE) },
	{ 1, TEV_SRC(SRC_BUFFER, SRC_PREVIOUS, SRC_PREVIOUS, SRC_PRIMARY, SRC_TEX1, SRC_TEX1), 0,
	  TEV_FUNC(OP_LERP, OP_LERP) },
	{ 1, ALL3(SRC_TEX0, SRC_TEX1, SRC_TEX1), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_TEX0, SRC_TEX0, SRC_TEX0), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 1, 0, 0, 1), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 2, 0, 0, 2), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 3, 0, 0, 3), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 4, 0, 0, 4), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 5, 0, 0, 5), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 12, 0, 0, 6), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, TEXA, TEV_OPS(0, 0, 13, 0, 0, 7), TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_CONSTANT, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_PREVIOUS, SRC_TEX1, SRC_PRIMARY), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_TEX0, SRC_BUFFER, SRC_PRIMARY), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_TEX0, SRC_PREVIOUS, SRC_PRIMARY), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_TEX0, SRC_TEX1, SRC_CONSTANT), 0, TEV_FUNC(OP_MAD, OP_MAD) },
	{ 1, ALL3(SRC_TEX0, SRC_TEX1, SRC_BUFFER), 0, TEV_FUNC(OP_MAD, OP_MAD) },
};
static void t_slot3(kat_ctx* c, int p)
{
	inputs(c);
	reg(GPUREG_TEXENV_BUFFER_COLOR, 0x30C05090);
	kat_tev(0, ALL3(SRC_TEX2, 0, 0), 0, 0, 0, 0);
	for (u32 i = 1; i < SLOT3[p].stage; i++)
		kat_tev(i, ALL3(SRC_PREVIOUS, 0, 0), 0, 0, 0, 0);
	kat_tev(SLOT3[p].stage, SLOT3[p].src, SLOT3[p].ops, SLOT3[p].funcs, 0x60A03080, 0);
	draw(c);
}

// Combiner buffer. p 0 read by stage 0, 1 read by stage 1 (the initial colour), 2 and 3 read by stage 2 and 3
// after stage 0 updates RGB and stage 1 updates alpha, 4 six stages updating and reading it
static void t_buffer(kat_ctx* c, int p)
{
	inputs(c);
	reg(GPUREG_TEXENV_BUFFER_COLOR, 0x80C04020);
	switch (p)
	{
	case 0:
		// The constant is not 0, so that a stage reading it instead of the buffer shows
		kat_tev(0, ALL3(SRC_BUFFER, 0, 0), 0, 0, 0x60A03080, 0);
		break;
	case 1:
		kat_tev(0, ALL3(SRC_TEX0, 0, 0), 0, 0, 0, 0);
		kat_tev(1, ALL3(SRC_BUFFER, 0, 0), 0, 0, 0, 0);
		break;
	case 2:
	case 3:
		regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x2, (0x1 << 8) | (0x2 << 12));
		kat_tev(0, ALL3(SRC_TEX0, 0, 0), 0, 0, 0, 0);
		kat_tev(1, ALL3(SRC_TEX1, 0, 0), 0, 0, 0, 0);
		kat_tev(p, ALL3(SRC_BUFFER, 0, 0), 0, 0, 0, 0);
		break;
	case 4:
		regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x2, (0xF << 8) | (0x5 << 12));
		kat_tev(0, ALL3(SRC_TEX0, SRC_BUFFER, 0), 0, TEV_FUNC(OP_ADD, OP_ADD), 0, 0);
		kat_tev(1, ALL3(SRC_TEX1, SRC_BUFFER, SRC_PREVIOUS), 0, TEV_FUNC(OP_LERP, OP_LERP), 0, 0);
		kat_tev(2, ALL3(SRC_PREVIOUS, SRC_BUFFER, 0), 0, TEV_FUNC(OP_SUBTRACT, OP_ADD), 0, 0);
		kat_tev(3, ALL3(SRC_TEX2, SRC_BUFFER, SRC_PREVIOUS), 0, TEV_FUNC(OP_MAD, OP_MODULATE), 0, 0);
		kat_tev(4, ALL3(SRC_BUFFER, SRC_PREVIOUS, 0), 0, TEV_FUNC(OP_ADD_SIGNED, OP_ADD_SIGNED), 0, 0);
		kat_tev(5, ALL3(SRC_PREVIOUS, SRC_BUFFER, SRC_PRIMARY), 0, TEV_FUNC(OP_LERP, OP_LERP), 0, 0);
		break;
	}
	draw(c);
}

// Six stages, each with its own constant, operands and scale
static void t_six(kat_ctx* c, int p)
{
	(void)p;
	inputs(c);
	kat_tev(0, ALL3(SRC_TEX0, SRC_CONSTANT, SRC_PRIMARY), TEV_OPS(0, 0, 1, 0, 0, 1), TEV_FUNC(OP_MAD, OP_MAD),
	        0x40404040, 0);
	kat_tev(1, ALL3(SRC_PREVIOUS, SRC_TEX1, SRC_CONSTANT), TEV_OPS(0, 2, 0, 0, 2, 0), TEV_FUNC(OP_LERP, OP_LERP),
	        0x10C080F0, 0);
	kat_tev(2, ALL3(SRC_PREVIOUS, SRC_CONSTANT, 0), TEV_OPS(0, 0, 0, 0, 0, 0), TEV_FUNC(OP_MODULATE, OP_MODULATE),
	        0x80A0C0E0, 1 | (1 << 16));
	kat_tev(3, ALL3(SRC_PREVIOUS, SRC_TEX2, SRC_CONSTANT), TEV_OPS(0, 4, 0, 0, 3, 0), TEV_FUNC(OP_ADD_MUL, OP_ADD_MUL),
	        0xC0E0A080, 0);
	kat_tev(4, ALL3(SRC_PREVIOUS, SRC_TEX0, 0), TEV_OPS(0, 0, 0, 0, 0, 0), TEV_FUNC(OP_DOT3_RGB, OP_SUBTRACT),
	        0, 0);
	kat_tev(5, ALL3(SRC_PREVIOUS, SRC_CONSTANT, SRC_TEX1), TEV_OPS(1, 0, 0, 1, 0, 0), TEV_FUNC(OP_LERP, OP_LERP),
	        0x6080A0C0, 0);
	draw(c);
}

// Stage p (1 to 5) alone after stage 0 (tex0), with operands, constant and scale of its own. The colour is (1 -
// previous) times the constant's red and the alpha (1 - previous alpha) times its green, both doubled. The other stages
// pass the previous colour on, so every stage gives the same image
static void t_stage(kat_ctx* c, int p)
{
	inputs(c);
	kat_tev_replace(SRC_TEX0);
	kat_tev(p, ALL3(SRC_PREVIOUS, SRC_CONSTANT, 0), TEV_OPS(1, 4, 0, 1, 4, 0), TEV_FUNC(OP_MODULATE, OP_MODULATE),
	        0x30C07060, 1 | (1 << 16));
	draw(c);
}

void kat_register_tev(void)
{
	char id[KAT_ID_LEN];
	// Stage 0 combines tex0, tex1 and the primary colour unless listed otherwise
	static const char* ops[OP_COUNT] = { "replace", "modulate", "add", "add_signed", "lerp", "subtract",
	                                     "dot3_rgb", "dot3_rgba", "mad", "add_mul" };
	for (int i = 0; i < OP_COUNT; i++)
	{
		// This one is tev.dot3.dot3_rgba_dot3_rgba
		if (i == OP_DOT3_RGBA)
			continue;
		snprintf(id, sizeof(id), "tev.func.%s", ops[i]);
		kat_add(id, t_func, i);
	}
	for (int i = OP_COUNT; i < 16; i++)
	{
		snprintf(id, sizeof(id), "tev.func.mode%d", i);
		kat_add(id, t_func_undefined, i);
	}

	// The names are the colour operation and then the alpha one. The two that games use come first
	kat_add("tev.dot3.dot3_rgb_dot3_rgb", t_alpha_dot3, 4);
	kat_add("tev.dot3.dot3_rgba_dot3_rgba", t_func, OP_DOT3_RGBA);
	kat_add("tev.dot3.dot3_rgba_dot3_rgb", t_dot3_alpha_rgb, 0);
	kat_add("tev.dot3.dot3_rgb_dot3_rgba", t_alpha_dot3, 5);
	static const char* alpha_dot3[4] = { "replace_dot3_rgb",  "replace_dot3_rgba",  "modulate_dot3_rgb",
		                                 "modulate_dot3_rgba" };
	// Without a dot product of the colour operation these read the one an earlier draw left
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "tev.dot3.%s", alpha_dot3[i]);
		kat_add(id, t_alpha_dot3, i);
	}
	kat_add("tev.dot3.dot3_rgba_replace", t_dot3_stale, 0);
	kat_add("tev.dot3.dot3_rgba_modulate", t_dot3_stale, 1);
	// The same after a draw that leaves a known dot product
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "tev.dot3.seeded.%s", alpha_dot3[i]);
		kat_add(id, t_alpha_dot3_seeded, i);
	}
	// Which pixels near a cell edge take the dot product of the neighbouring cell varies from run to run
	kat_add("tev.dot3.seeded.dot3_rgba_replace", t_dot3_stale_seeded, 0);
	kat_add("tev.dot3.seeded.dot3_rgba_modulate", t_dot3_stale_seeded, 1);
	kat_add("tev.dot3.seeded.one_draw_replace", t_dot3_one_draw, 0);
	kat_add("tev.dot3.seeded.one_draw_modulate", t_dot3_one_draw, 1);

	// The operand of a replace with texture 0. The first one is the control, drawn as tev.func.replace, and the source
	// alpha as the alpha operand is the same
	static const char* rgb_ops[16] = { "control", "inv_color", "alpha", "inv_alpha", "red",  "inv_red",
	                                   "green", "inv_green", "blue",  "inv_blue",  "0x06", "0x07",
	                                   "0x0A",  "0x0B",      "0x0E",  "0x0F" };
	for (int i = 0; i < 16; i++)
	{
		snprintf(id, sizeof(id), i ? "tev.operand.rgb_%s" : "tev.operand.%s", rgb_ops[i]);
		kat_add(id, t_operand_rgb, i);
	}
	static const char* a_ops[8] = { "alpha", "inv_alpha", "red", "inv_red", "green", "inv_green", "blue", "inv_blue" };
	for (int i = 1; i < 8; i++)
	{
		snprintf(id, sizeof(id), "tev.operand.alpha_%s", a_ops[i]);
		kat_add(id, t_operand_alpha, i);
	}
	kat_add("tev.operand.spare_bits", t_operand_spare, 0);

	static const char* scales[4] = { "1x", "2x", "4x", "mode3" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "tev.scale.%s", scales[i]);
		kat_add(id, t_scale, i);
	}

	// Stage 1 replaces with the source
	static const char* srcs[10] = { "primary", "frag_primary", "frag_secondary", "tex0", "tex1", "tex2", "tex3",
	                                "buffer", "constant", "previous" };
	for (int i = 0; i < 10; i++)
	{
		snprintf(id, sizeof(id), "tev.source.%s", srcs[i]);
		kat_add(id, t_source, i);
	}
	for (int i = 10; i < 16; i++)
	{
		snprintf(id, sizeof(id), "tev.source.mode%d", (int)SOURCES[i]);
		kat_add(id, t_source, i);
	}
	kat_add("tev.source.tex3_disabled", t_stage0_setup, 3);

	// Previous in stage 0, by the slots that read it and the third source
	kat_add("tev.stage0_previous.slot1_third_tex1", t_stage0_previous, 0);
	kat_add("tev.stage0_previous.slot2_third_tex1", t_stage0_previous, 1);
	kat_add("tev.stage0_previous.slot1_third_tex2", t_stage0_setup, 0);
	kat_add("tev.stage0_previous.slot1_third_primary", t_stage0_setup, 1);
	kat_add("tev.stage0_previous.slot1_third_constant", t_stage0_setup, 2);
	kat_add("tev.stage0_previous.slots1_3", t_stage0_setup, 4);

	// Slot 3 after stage 0, reads_previous where the quirk applies to a half or both, reads_source where it does not
	static const char* slot3[] = {
		"reads_previous.mad",
		"reads_previous.lerp",
		"reads_previous.add_mul",
		"reads_previous.stage3",
		"reads_previous.stage5",
		"reads_previous.color_mad",
		"reads_previous.alpha_mad",
		"reads_previous.color_mad_alpha_previous",
		"reads_previous.alpha_lerp_color_previous",
		"reads_previous.tex1_twice",
		"reads_previous.tex0_thrice",
		"reads_previous.operand_inv",
		"reads_previous.operand_alpha_red",
		"reads_previous.operand_inv_alpha_inv_red",
		"reads_previous.operand_red_green",
		"reads_previous.operand_inv_red_inv_green",
		"reads_previous.operand_blue",
		"reads_previous.operand_inv_blue",
		"reads_source.slot1_constant",
		"reads_source.slot1_previous",
		"reads_source.slot2_buffer",
		"reads_source.slot2_previous",
		"reads_source.slot3_constant",
		"reads_source.slot3_buffer",
	};
	_Static_assert(sizeof(slot3) / sizeof(slot3[0]) == sizeof(SLOT3) / sizeof(SLOT3[0]), "slot3 names");
	for (int i = 0; i < (int)(sizeof(SLOT3) / sizeof(SLOT3[0])); i++)
	{
		snprintf(id, sizeof(id), "tev.slot3.%s", slot3[i]);
		kat_add(id, t_slot3, i);
	}

	static const char* bufs[5] = { "read_stage0", "initial", "update_read2", "update_read3", "six_stages" };
	for (int i = 0; i < 5; i++)
	{
		snprintf(id, sizeof(id), "tev.buffer.%s", bufs[i]);
		kat_add(id, t_buffer, i);
	}
	kat_add("tev.six_stages", t_six, 0);
	for (int i = 1; i < 6; i++)
	{
		snprintf(id, sizeof(id), "tev.stage.%d", i);
		kat_add(id, t_stage, i);
	}
}
