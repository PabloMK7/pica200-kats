// The canary, a fixed draw over three texture formats, four combiner stages with the combiner buffer, blending, depth
// and stencil. recover.c draws it after every test and compares it exactly with its first image of the run, to find a
// test that leaves the GPU in a bad state. As canary.mix it is also an ordinary test
#include "kat.h"

static u32 ramp(u32 s, u32 t, u32 level, void* user)
{
	(void)level, (void)user;
	return ((40 + 24 * s) << 24) | ((200 - 20 * t) << 16) | (96 << 8) | 0xFF;
}

static u32 checker(u32 s, u32 t, u32 level, void* user)
{
	(void)level, (void)user;
	return ((s ^ t) & 2) ? 0xD0D0D0B0u : 0x30303050u;
}

void kat_canary(kat_ctx* c, int param)
{
	(void)param;
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x00800000);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 512, 0 };

	// Texture 0 a shape, 1 a ramp (the multiply-add), 2 a checker of 2x2 texels (the lerp factor), so that the
	// shape reads through the mix
	static const u32 fmts[3] = { TEX_RGBA8, TEX_RGB565, TEX_LA8 };
	for (int i = 0; i < 3; i++)
	{
		kat_tex t;
		kat_tex_alloc(c, &t, fmts[i], 8, 8, 1);
		if (i == 0)
			kat_tex_shapes(&t, 0xCA0);
		else
			kat_tex_pattern(&t, i == 1 ? ramp : checker, NULL);
		kat_tex_bind(i, &t, 0, 0, 0);
	}
	kat_tex_units(7, false, false, 0);

	// tex0 * primary into the buffer, previous * tex1 + constant, lerp with the buffer by tex2, (previous +
	// primary) * constant
	kat_tev(0, TEV_SRC(SRC_TEX0, SRC_PRIMARY, 0, SRC_TEX0, SRC_PRIMARY, 0), 0, TEV_FUNC(1, 1), 0, 0);
	kat_tev(1, TEV_SRC(SRC_PREVIOUS, SRC_TEX1, SRC_CONSTANT, SRC_PREVIOUS, SRC_TEX1, SRC_CONSTANT), 0,
	        TEV_FUNC(8, 8), 0x30205010, 0);
	kat_tev(2, TEV_SRC(SRC_PREVIOUS, SRC_BUFFER, SRC_TEX2, SRC_PREVIOUS, SRC_BUFFER, SRC_TEX2), 0, TEV_FUNC(4, 4),
	        0, 0);
	kat_tev(3, TEV_SRC(SRC_PREVIOUS, SRC_PRIMARY, SRC_CONSTANT, SRC_PREVIOUS, SRC_PRIMARY, SRC_CONSTANT), 0,
	        TEV_FUNC(9, 9), 0xC0A0E0F0, 0);
	regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x2, (1 << 8) | (1 << 12));
	reg(GPUREG_TEXENV_BUFFER_COLOR, 0x40608020);

	// Source alpha blending, depth less with writes, stencil always incrementing
	reg(GPUREG_BLEND_FUNC, 0 | (0 << 8) | (6 << 16) | (7 << 20) | (1 << 24) | (0 << 28));
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (4 << 4) | (0xF << 8) | (1 << 12));
	reg(GPUREG_STENCIL_TEST, 1 | (1 << 4) | (0xFF << 8) | (0x10 << 16) | (0xFFu << 24));
	reg(GPUREG_STENCIL_OP, 0 | (0 << 4) | (3 << 8));

	static const float a[4][4] = {
		{ 1.0f, 0.2f, 0.1f, 0.9f }, { 0.1f, 1.0f, 0.4f, 0.5f }, { 0.3f, 0.1f, 1.0f, 0.7f }, { 0.8f, 0.8f, 0.6f, 0.3f },
	};
	static const float b[4][4] = {
		{ 0.2f, 0.9f, 0.9f, 0.6f }, { 0.9f, 0.3f, 0.2f, 0.8f }, { 0.5f, 0.5f, 0.1f, 0.4f }, { 0.1f, 0.6f, 0.9f, 1.0f },
	};
	// Depths 0.3, 0.25 and 0.4 against the fill 0.5, so the third quad draws only outside the first two
	kat_quad4(c, -1, -1, 0.5f, 0.5f, -0.3f, a);
	kat_quad4(c, -0.5f, -0.5f, 1, 1, -0.25f, b);
	kat_quad4(c, -0.75f, -0.25f, 0.75f, 0.25f, -0.4f, a);
}

void kat_register_canary(void)
{
	// Quad edges lie on pixel edges and no pixel centre on a texel edge (8 texels over 24 and 8 pixels)
	kat_add("canary.mix", kat_canary, 0);
}
