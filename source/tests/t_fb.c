// Framebuffer formats. Every colour format with a texture copy, an interpolated gradient, alpha blending over a shape
// destination, blending with the destination alpha, a logic operation and a colour mask, then undefined formats,
// blending with what the cache holds, 32x32 block mode, access enables and the flip bit
#include <stdio.h>
#include "kat.h"

static const float SRC_COLS[4][4] = {
	{ 1.0f, 0.1f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.3f, 0.35f }, { 0.2f, 0.0f, 1.0f, 1.0f }, { 0.9f, 0.9f, 0.9f, 0.7f },
};
static const float WHITE[4] = { 1, 1, 1, 1 };

static void shape_quad(kat_ctx* c, u32 seed)
{
	kat_tex t;
	kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
	kat_tex_shapes(&t, seed);
	kat_tex_bind(0, &t, 0, 0, 0);
	kat_tex_units(1, false, false, 0);
	kat_tev_replace(SRC_TEX0);
	kat_quad(c, -1, -1, 1, 1, -0.5f, WHITE);
	kat_tex_units(0, false, false, 0);
	kat_tev_replace(SRC_PRIMARY);
}

enum { M_COPY, M_GRADIENT, M_BLEND, M_BLEND_DST_ALPHA, M_XOR, M_MASK_RB, M_COUNT };
static void t_format(kat_ctx* c, int p)
{
	const u32 fmt = p / M_COUNT, mode = p % M_COUNT;
	kat_target(c, fmt, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	if (mode != M_COPY && mode != M_GRADIENT)
		shape_quad(c, 0xE0);
	switch (mode)
	{
	case M_COPY:
		shape_quad(c, 0xE1);
		return;
	case M_BLEND:
		reg(GPUREG_BLEND_FUNC, (6 << 16) | (7 << 20) | (6 << 24) | (7u << 28));
		break;
	case M_BLEND_DST_ALPHA:
		// One minus the destination alpha for colour. Formats without alpha read 1 there
		reg(GPUREG_BLEND_FUNC, (9 << 16) | (8 << 20) | (1 << 24) | (1u << 28));
		break;
	case M_XOR:
		reg(GPUREG_COLOR_OPERATION, 0xE40000);
		reg(GPUREG_LOGIC_OP, 11);
		shape_quad(c, 0xE2);
		return;
	case M_MASK_RB:
		reg(GPUREG_DEPTH_COLOR_MASK, (1 << 4) | (0x5 << 8));
		break;
	}
	kat_quad4(c, -1, -1, 1, 1, -0.5f, SRC_COLS);
}

// The undefined colour formats 5-7 with 32-bit pixels, the shape texture of fb.<format>.copy. The target is dumped
// as RGBA8
static void t_color_mode(kat_ctx* c, int p)
{
	reg(GPUREG_COLORBUFFER_FORMAT, 2 | (p << 16));
	shape_quad(c, 0xE1);
}

// Pixel size field and format that disagree, on a buffer with room for 32 bits per pixel. The size field is 0 for 16
// bits, 1 for 24 and 2 for 32 (3 is undefined). p is the format * 4 + the size
static void t_pixel_size(kat_ctx* c, int p)
{
	reg(GPUREG_COLORBUFFER_FORMAT, (p & 3) | ((p >> 2) << 16));
	shape_quad(c, 0xE1);
}

// The undefined depth format 1 against a buffer of 0.5 in D24S8, function less with writes on, the left half in
// front of it and the right half behind. The depth buffer is dumped as D24S8
static void t_depth_mode(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x40800000);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 4 };
	reg(GPUREG_DEPTHBUFFER_FORMAT, p);
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_LESS << 4) | (0x1F << 8));
	kat_quad4(c, -1, -1, 0, 1, -0.3f, SRC_COLS);
	kat_quad4(c, 0, -1, 1, 1, -0.7f, SRC_COLS);
}

// 32x32 block mode, p 0 RGBA8 copy, 1 RGB565 gradient, 2 D24S8 depth gradient
static void t_block32(kat_ctx* c, int p)
{
	kat_target(c, p == 1 ? KAT_RGB565 : KAT_RGBA8, p == 2 ? KAT_D24S8 : KAT_NO_DEPTH, 64, 64, KAT_CLEAR, 0x800000);
	reg(GPUREG_FRAMEBUFFER_BLOCK32, 1);
	if (p == 0)
		shape_quad(c, 0xE3);
	else
	{
		if (p == 2)
		{
			c->read_depth = true;
			c->tol_depth = (kat_tol){ 0x200, 8 };
			reg(GPUREG_DEPTH_COLOR_MASK, 1 | (1 << 4) | (0xF << 8) | (1 << 12));
		}
		kat_quad4(c, -1, -1, 1, 1, -0.3f, SRC_COLS);
	}
}

// On hardware, blending with the destination alpha on RGB8, RGB565 and RGB5A1 reads the full alpha the previous draw
// wrote, which these formats do not store (fb.*.blend_dst_alpha)
// The draws of fb.rgb8.blend_dst_alpha with something between the destination and the blend, p 1 a framebuffer flush, 2
// an invalidate, 3 both, 4 a new command list
static void t_dst_alpha(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGB8, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	shape_quad(c, 0xE0);
	if (p == 1 || p == 3)
		reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
	if (p == 2 || p == 3)
		reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	if (p == 4)
		gpu_submit(c);
	reg(GPUREG_BLEND_FUNC, (9 << 16) | (8 << 20) | (1 << 24) | (1u << 28));
	kat_quad4(c, -1, -1, 1, 1, -0.5f, SRC_COLS);
}

// On hardware, blending on a 16-bit format reads the 8-bit colour the previous draw wrote while it is still in the
// framebuffer cache. A gradient up to 0.12 that three draws double each, bit 3 with a flush and invalidate before each
static void t_dst_color(kat_ctx* c, int p)
{
	static const float grad[4][4] = {
		{ 0, 0, 0, 1 }, { 0.12f, 0, 0.03f, 1 }, { 0.12f, 0.12f, 0.12f, 1 }, { 0, 0.12f, 0.06f, 1 } };
	static const float white[4] = { 1, 1, 1, 1 };
	kat_target(c, p & 7, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	kat_quad4(c, -1, -1, 1, 1, -0.5f, grad);
	for (int k = 0; k < 3; k++)
	{
		if (p & 8)
		{
			reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
			reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
		}
		// Source times destination colour plus the destination
		reg(GPUREG_BLEND_FUNC, (4 << 16) | (1 << 20) | (1u << 28));
		kat_quad(c, -1, -1, 1, 1, -0.5f, white);
	}
}

// Framebuffer access enables (COLORBUFFER_READ/WRITE, DEPTHBUFFER_READ/WRITE). The shape destination is flushed to
// memory and the cache invalidated before the access changes. p 0 colour read off with alpha blending, 1 colour read
// off with XOR, 2 colour write off, 3 depth read off with the test less (buffer 0.5, writes on), 4 depth write off with
// the same test, 5 stencil read off with the test equal to the buffer's value, 6 stencil write off with a replace
// operation. 3 to 6 dump depth and stencil on D24S8
static void t_access(kat_ctx* c, int p)
{
	const bool ds = p >= 3;
	kat_target(c, KAT_RGBA8, ds ? KAT_D24S8 : KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0x40800000);
	if (ds)
	{
		c->read_depth = true;
		c->tol_depth = (kat_tol){ 0x200, 4 };
	}
	shape_quad(c, 0xE4);
	reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
	reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	switch (p)
	{
	case 0:
		reg(GPUREG_COLORBUFFER_READ, 0);
		reg(GPUREG_BLEND_FUNC, (6 << 16) | (7 << 20) | (6 << 24) | (7u << 28));
		break;
	case 1:
		reg(GPUREG_COLORBUFFER_READ, 0);
		reg(GPUREG_COLOR_OPERATION, 0xE40000);
		reg(GPUREG_LOGIC_OP, 11);
		shape_quad(c, 0xE5);
		return;
	case 2:
		reg(GPUREG_COLORBUFFER_WRITE, 0);
		break;
	case 3:
	case 4:
		reg(p == 3 ? GPUREG_DEPTHBUFFER_READ : GPUREG_DEPTHBUFFER_WRITE, 1);
		reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_LESS << 4) | (0x1F << 8));
		break;
	case 5:
		reg(GPUREG_DEPTHBUFFER_READ, 2);
		reg(GPUREG_STENCIL_TEST, 1 | (GPU_EQUAL << 4) | (0xFF << 8) | (0x40 << 16) | (0xFFu << 24));
		break;
	case 6:
		reg(GPUREG_DEPTHBUFFER_WRITE, 2);
		reg(GPUREG_STENCIL_TEST, 1 | (GPU_ALWAYS << 4) | (0xFF << 8) | (0xA5 << 16) | (0xFFu << 24));
		reg(GPUREG_STENCIL_OP, 2 << 8);
		break;
	}
	kat_quad4(c, -1, -1, 1, 1, -0.3f, SRC_COLS);
}

// FRAMEBUFFER_DIM bit 24 clear, a vertical flip according to 3dbrew. libctru always sets it. p 0 there only, 1 in
// RENDERBUF_DIM too, 2 as 0 with back faces culled and a clockwise quad on the right, which shows whether a flip
// inverts the culling
static void t_dim_flip(kat_ctx* c, int p)
{
	const u32 dim = (31 << 12) | 32;
	reg(GPUREG_FRAMEBUFFER_DIM, dim);
	if (p == 1)
		reg(GPUREG_RENDERBUF_DIM, dim);
	if (p == 2)
	{
		reg(GPUREG_FACECULLING_CONFIG, 2);
		kat_quad4(c, -1, -1, 0, 0.5f, -0.5f, SRC_COLS);
		kat_quad4(c, 1, -1, 0, 0.5f, -0.5f, SRC_COLS);
		return;
	}
	kat_quad4(c, -1, -1, 1, 0.5f, -0.5f, SRC_COLS);
}

void kat_register_fb(void)
{
	static const char* fmts[5] = { "rgba8", "rgb8", "rgb5a1", "rgb565", "rgba4" };
	static const char* modes[M_COUNT] = { "copy", "gradient", "blend", "blend_dst_alpha", "xor", "mask_rb" };
	char id[KAT_ID_LEN];
	for (int i = 0; i < 5 * M_COUNT; i++)
	{
		const u32 mode = i % M_COUNT;
		snprintf(id, sizeof(id), "fb.%s.%s", fmts[i / M_COUNT], modes[mode]);
		kat_add(id, t_format, i);
	}
	for (int i = 5; i < 8; i++)
	{
		snprintf(id, sizeof(id), "fb.color_format.mode%d", i);
		kat_add(id, t_color_mode, i);
	}
	kat_add("fb.depth_format.mode1", t_depth_mode, 1);
	static const struct { const char* name; u8 fmt, size; } sizes[6] = {
		{ "rgba8", KAT_RGBA8, 0 },    { "rgba8", KAT_RGBA8, 1 },
		{ "rgba8", KAT_RGBA8, 3 },    { "rgb565", KAT_RGB565, 1 },
		{ "rgb565", KAT_RGB565, 2 }, { "rgb565", KAT_RGB565, 3 },
	};
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "fb.pixel_size.%s_size%d", sizes[i].name, sizes[i].size);
		kat_add(id, t_pixel_size, sizes[i].fmt * 4 + sizes[i].size);
	}
	static const char* dst[5] = { "none", "flush", "invalidate", "flush_invalidate", "submit" };
	for (int i = 1; i < 5; i++)
	{
		snprintf(id, sizeof(id), "fb.dst_alpha.%s", dst[i]);
		kat_add(id, t_dst_alpha, i);
	}
	static const char* dcol[4] = { "rgb5a1", "rgb565", "rgba4", "rgb565_flush_invalidate" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "fb.dst_color.%s", dcol[i]);
		kat_add(id, t_dst_color, i == 3 ? KAT_RGB565 | 8 : KAT_RGB5A1 + i);
	}
	static const char* blocks[3] = { "rgba8_copy", "rgb565_gradient", "d24s8_depth" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "fb.block32.%s", blocks[i]);
		kat_add(id, t_block32, i);
	}
	// Over a shape destination flushed to memory
	static const char* access[7] = { "color_read_off_blend", "color_read_off_xor", "color_write_off",
		                             "depth_read_off", "depth_write_off", "stencil_read_off", "stencil_write_off" };
	for (int i = 0; i < 7; i++)
	{
		snprintf(id, sizeof(id), "fb.access.%s", access[i]);
		kat_add(id, t_access, i);
	}
	kat_add("fb.dim_bit24.clear", t_dim_flip, 0);
	kat_add("fb.dim_bit24.clear_both", t_dim_flip, 1);
	kat_add("fb.dim_bit24.clear_cull", t_dim_flip, 2);
}
