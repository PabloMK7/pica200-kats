// Rasterizer, with culling, scissor, viewport, clipping, depth mapping, interpolation, topologies, edges, flat shading,
// the pixel mask and the early depth test, after the tests of the readback alone (base.*)
#include <stdio.h>
#include <string.h>
#include "kat.h"

static const float WHITE[4] = { 1, 1, 1, 1 };
static const float COL_A[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
static const float CORNERS[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 0.5f }, { 0, 0, 1, 1 }, { 1, 1, 1, 0 } };

// A vertex at clip position (x, y, z) * w, w
static void vtx(kat_vtx* v, float x, float y, float z, float w, const float col[4])
{
	memset(v, 0, sizeof(*v));
	v->pos[0] = x * w;
	v->pos[1] = y * w;
	v->pos[2] = z * w;
	v->pos[3] = w;
	memcpy(v->col, col, sizeof(v->col));
	v->tc0[3] = 1.0f;
	v->quat[3] = 1.0f;
}

static void t_prefill(kat_ctx* c, int p)
{
	(void)c, (void)p;
}

static void t_flat(kat_ctx* c, int p)
{
	(void)p;
	kat_quad(c, -1, -1, 1, 1, -0.5f, COL_A);
}

static void t_gradient(kat_ctx* c, int p)
{
	(void)p;
	kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
}

// Left half counter-clockwise in green, right half clockwise (mirrored) in red
static void t_cull(kat_ctx* c, int mode)
{
	reg(GPUREG_FACECULLING_CONFIG, mode);
	static const float RED[4] = { 1, 0, 0, 1 }, GREEN[4] = { 0, 1, 0, 1 };
	kat_quad(c, -1, -1, 0, 1, -0.5f, GREEN);
	kat_quad(c, 1, -1, 0, 1, -0.5f, RED);
}

static void t_scissor(kat_ctx* c, int mode)
{
	reg(GPUREG_SCISSORTEST_MODE, mode);
	reg(GPUREG_SCISSORTEST_POS, (4 << 16) | 8);
	reg(GPUREG_SCISSORTEST_DIM, ((20 - 1) << 16) | (24 - 1));
	kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
}

static void t_scissor_empty(kat_ctx* c, int p)
{
	(void)p;
	reg(GPUREG_SCISSORTEST_MODE, 3);
	reg(GPUREG_SCISSORTEST_POS, (20 << 16) | 24);
	reg(GPUREG_SCISSORTEST_DIM, (4 << 16) | 8);
	kat_quad(c, -1, -1, 1, 1, -0.5f, WHITE);
}

// The box of t_scissor with its end before its start on x alone (p 0), on y alone (1), on both with the mode that
// keeps the outside (2)
static void t_scissor_reversed(kat_ctx* c, int p)
{
	const bool x = p != 1, y = p != 0;
	reg(GPUREG_SCISSORTEST_MODE, p == 2 ? 1 : 3);
	reg(GPUREG_SCISSORTEST_POS, ((y ? 19 : 4) << 16) | (x ? 23 : 8));
	reg(GPUREG_SCISSORTEST_DIM, ((y ? 4 : 19) << 16) | (x ? 8 : 23));
	kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
}

// Viewport of w x h at (x, y), packed in the parameter as bytes
static void t_viewport(kat_ctx* c, int p)
{
	const u32 x = p & 0xFF, y = (p >> 8) & 0xFF, w = (p >> 16) & 0xFF, h = (p >> 24) & 0xFF;
	reg(GPUREG_VIEWPORT_WIDTH, f24(w / 2.0f));
	reg(GPUREG_VIEWPORT_INVW, f32tof31(2.0f / w) << 1);
	reg(GPUREG_VIEWPORT_HEIGHT, f24(h / 2.0f));
	reg(GPUREG_VIEWPORT_INVH, f32tof31(2.0f / h) << 1);
	reg(GPUREG_VIEWPORT_XY, (y << 16) | x);
	kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
}

static void t_clip_plane(kat_ctx* c, int p)
{
	static const float planes[][4] = { { 1, 0.5f, 0, 0.25f }, { -1, 1, 0, 0 }, { 0, 0, 1, 0.75f } };
	const float* k = planes[p];
	reg(REG_CLIPPLANE_ENABLE, 1);
	for (int i = 0; i < 4; i++)
		reg(REG_CLIPPLANE_X + i, f24(k[i]));
	// Depth from -0.1 at the bottom to -0.9 at the top, for the plane on z
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 }, zs[4] = { -0.1f, -0.1f, -0.9f, -0.9f };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
		vtx(&v[i], xs[order[i]], ys[order[i]], zs[order[i]], 1.0f, CORNERS[order[i]]);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// z from +0.5 at the bottom (outside 0) to -1.5 at the top (outside -w)
static void t_zclip(kat_ctx* c, int p)
{
	(void)p;
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 }, zs[4] = { 0.5f, 0.5f, -1.5f, -1.5f };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
		vtx(&v[i], xs[order[i]], ys[order[i]], zs[order[i]], 1.0f, CORNERS[order[i]]);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// Depth buffer contents with a depth gradient (left to right) and a w gradient (bottom to top)
enum { DM_Z, DM_W, DM_SCALE_OFFSET, DM_W_SCALE_OFFSET };
static void t_depthmap(kat_ctx* c, int p)
{
	const int mode = p & 0xFF;
	const u32 fmt = p >> 8;
	kat_target(c, KAT_RGBA8, fmt, 32, 32, KAT_CLEAR, 0x00FFFFFF);
	c->read_depth = true;
	c->tol_depth = fmt == KAT_D16 ? (kat_tol){ 2, 0 } : (kat_tol){ 0x200, 0 };
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0x1F << 8));
	if (mode == DM_W || mode == DM_W_SCALE_OFFSET)
		reg(GPUREG_DEPTHMAP_ENABLE, 0);
	if (mode == DM_SCALE_OFFSET || mode == DM_W_SCALE_OFFSET)
	{
		reg(GPUREG_DEPTHMAP_SCALE, f24(-0.5f));
		reg(GPUREG_DEPTHMAP_OFFSET, f24(0.25f));
	}
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 };
	const float zs[4] = { -0.05f, -0.95f, -0.95f, -0.05f }, ws[4] = { 1, 1, 3, 3 };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		vtx(&v[i], xs[k], ys[k], zs[k], ws[k], CORNERS[k]);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// The parts of the depth map on their own (D24S8, z mode), an offset of 0.25 with a scale of -1, a scale of -0.5 with
// an offset of 0, and both with the depth map transform off
// On hardware, scale and offset are ignored while DEPTHMAP_TRANSFORM_ENABLE (0x04C) is 0, depth is then -z / w
enum { DT_OFFSET_ONLY, DT_SCALE_ONLY, DT_OFF };
static void t_depth_transform(kat_ctx* c, int p)
{
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x00FFFFFF);
	reg(GPUREG_DEPTHMAP_SCALE, f24(p == DT_OFFSET_ONLY ? -1.0f : -0.5f));
	reg(GPUREG_DEPTHMAP_OFFSET, f24(p == DT_SCALE_ONLY ? 0.0f : 0.25f));
	if (p == DT_OFF)
		reg(REG_DEPTHMAP_TRANSFORM_ENABLE, 0);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 0 };
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0x1F << 8));
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 };
	const float zs[4] = { -0.05f, -0.95f, -0.95f, -0.05f };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		vtx(&v[i], xs[k], ys[k], zs[k], 1.0f, CORNERS[k]);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// Perspective-correct colour interpolation
static void t_perspective(kat_ctx* c, int p)
{
	(void)p;
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 }, ws[4] = { 1, 4, 1, 4 };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		vtx(&v[i], xs[k], ys[k], -0.5f, ws[k], CORNERS[k]);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

enum { TOPO_LIST, TOPO_STRIP, TOPO_FAN };
static const float STRIP_PTS[8][2] = { { -1, -1 }, { 0, -1 }, { -1, 0 }, { 0, 0.5f },
	                                   { 0, -0.5f }, { 1, -1 }, { 0, 1 }, { 1, 0.75f } };
static const float FAN_PTS[7][2] = { { 0, 0 }, { 0.9f, -0.2f }, { 0.6f, 0.8f }, { -0.3f, 0.9f },
	                                 { -0.9f, 0.1f }, { -0.5f, -0.8f }, { 0.4f, -0.9f } };
static const float LIST_PTS[6][2] = { { -1, -1 }, { 0.5f, -0.8f }, { -0.6f, 0.7f },
	                                  { 0.9f, -0.3f }, { 0.8f, 0.9f }, { -0.2f, 0.6f } };

static void topo_vertices(kat_ctx* c, const float (*pts)[2], int n, u32* first)
{
	kat_vtx* v = kat_vtx_alloc(c, n, first);
	for (int i = 0; i < n; i++)
		vtx(&v[i], pts[i][0], pts[i][1], -0.5f, 1.0f, CORNERS[i & 3]);
}

static void t_topology(kat_ctx* c, int p)
{
	static const u32 prims[3] = { GPU_TRIANGLES, GPU_TRIANGLE_STRIP, GPU_TRIANGLE_FAN };
	static const float (*const pts[3])[2] = { LIST_PTS, STRIP_PTS, FAN_PTS };
	static const int n[3] = { 6, 8, 7 };
	u32 first;
	topo_vertices(c, pts[p], n[p], &first);
	kat_draw_arrays(c, prims[p], first, n[p]);
}

// The vertices of raster.topology in two draws, split after the fourth, with a primitive restart before the second
// one (p & 4) or without it. Without it, a strip or a fan may go on as if it were one draw, and the vertex the first
// draw of the list leaves over may start a triangle that the two of the second draw complete
static void t_topology_split(kat_ctx* c, int p)
{
	static const u32 prims[3] = { GPU_TRIANGLES, GPU_TRIANGLE_STRIP, GPU_TRIANGLE_FAN };
	static const float (*const pts[3])[2] = { LIST_PTS, STRIP_PTS, FAN_PTS };
	static const int n[3] = { 6, 8, 7 };
	const int k = p & 3;
	u32 first;
	topo_vertices(c, pts[k], n[k], &first);
	kat_draw_arrays(c, prims[k], first, 4);
	if (p & 4)
		kat_draw_arrays(c, prims[k], first + 4, n[k] - 4);
	else
		kat_draw_arrays_continue(c, prims[k], first + 4, n[k] - 4);
}

#define VP(x, y, w, h) ((x) | ((y) << 8) | ((w) << 16) | ((h) << 24))

// Pixel centres exactly on triangle edges. The 32x32 viewport puts pixel centre i at clip -1 + (i + 0.5) / 16.
// p 0-1 two triangles sharing the main diagonal (through every centre), 2-3 the other diagonal, 4-5 two quads
// sharing a vertical edge through centre column 16, 6-7 a horizontal one through row 16 (odd p draws the second
// part first), 8 one quad whose four edges run through centres 8 and 23. Colours 0 and 1 only, converted exactly
static void t_edge_tie(kat_ctx* c, int p)
{
	static const float RED[4] = { 1, 0, 0, 1 }, BLUE[4] = { 0, 0, 1, 1 };
	const float e = -1 + 16.5f / 16;
	float t[2][3][2];
	if (p < 4)
	{
		// Corners of the square, the shared edge from a to b
		const float d = p < 2 ? 1 : -1;
		const float a[2] = { -1, -d }, b[2] = { 1, d }, o0[2] = { 1, -d }, o1[2] = { -1, d };
		const float* tri[2][3] = { { a, o0, b }, { a, b, o1 } };
		for (int k = 0; k < 2; k++)
			for (int v = 0; v < 3; v++)
				memcpy(t[k][v], tri[k][v], sizeof(t[k][v]));
	}
	if (p >= 4 && p < 8)
	{
		const bool vert = p < 6;
		const bool swap = p & 1;
		const float* cols[2] = { swap ? BLUE : RED, swap ? RED : BLUE };
		const float lo[2] = { -1, e }, hi[2] = { e, 1 };
		for (int k = 0; k < 2; k++)
		{
			const int part = swap ? 1 - k : k;
			if (vert)
				kat_quad(c, lo[part], -1, hi[part], 1, -0.5f, cols[k]);
			else
				kat_quad(c, -1, lo[part], 1, hi[part], -0.5f, cols[k]);
		}
		return;
	}
	if (p == 8)
	{
		const float a = -1 + 8.5f / 16, b = -1 + 23.5f / 16;
		kat_quad(c, a, a, b, b, -0.5f, RED);
		return;
	}
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	for (int k = 0; k < 2; k++)
	{
		const int tri = p & 1 ? 1 - k : k;
		for (int i = 0; i < 3; i++)
			vtx(&v[3 * k + i], t[tri][i][0], t[tri][i][1], -0.5f, 1, tri ? BLUE : RED);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// More shared edges through pixel centres, in window coordinates (0..32, y up), with the edge from P to Q, the red
// triangle on the side of R and the blue one on the side of S. Slopes 2, 1/2, -2 and the main diagonal moved by 1 or 2
// pixels, which changes where it crosses the 4x4 blocks
static const struct {
	const char* name;
	float p[2], q[2], r[2], s[2];
} EDGE_LINES[] = {
	{ "slope2", { 0.25f, 0 }, { 16.25f, 32 }, { 32, 0 }, { 0, 32 } },
	{ "slope_half", { 0, 0.25f }, { 32, 16.25f }, { 32, 0 }, { 0, 32 } },
	{ "slope_m2", { 31.75f, 0 }, { 15.75f, 32 }, { 32, 32 }, { 0, 0 } },
	{ "diag_x1", { 1, 0 }, { 32, 31 }, { 32, 0 }, { 0, 32 } },
	{ "diag_x2", { 2, 0 }, { 32, 30 }, { 32, 0 }, { 0, 32 } },
	{ "diag_y1", { 0, 1 }, { 31, 32 }, { 32, 0 }, { 0, 32 } },
};
#define EDGE_LINE_COUNT (sizeof(EDGE_LINES) / sizeof(EDGE_LINES[0]))

static void t_edge_line(kat_ctx* c, int p)
{
	static const float RED[4] = { 1, 0, 0, 1 }, BLUE[4] = { 0, 0, 1, 1 };
	const float* pts[2][3] = { { EDGE_LINES[p].p, EDGE_LINES[p].r, EDGE_LINES[p].q },
		                       { EDGE_LINES[p].p, EDGE_LINES[p].q, EDGE_LINES[p].s } };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < 3; i++)
			vtx(&v[3 * k + i], -1 + pts[k][i][0] / 16, -1 + pts[k][i][1] / 16, -0.5f, 1, k ? BLUE : RED);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// Flat shading, where each triangle has the colour of its last vertex, alpha included. p 0 the gradient quad, 1 the
// strip and 2 the fan of raster.topology, 3 an indexed list, 4 a textured quad (coordinates should stay interpolated),
// 5 bit 8 alone
static void t_flat_shading(kat_ctx* c, int p)
{
	reg(REG_FLAT_SHADING, p == 5 ? 0x100 : 1);
	if (p == 0 || p == 5)
		kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
	else if (p == 1)
		t_topology(c, TOPO_STRIP);
	else if (p == 2)
		t_topology(c, TOPO_FAN);
	else if (p == 3)
	{
		// A 3x3 grid, colours per vertex, triangles in varied vertex orders
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 9, &first);
		for (int i = 0; i < 9; i++)
		{
			const float col[4] = { (i % 3) / 2.0f, (i / 3) / 2.0f, i & 1 ? 1.0f : 0.25f, (i % 4) / 3.0f };
			vtx(&v[i], (i % 3) - 1.0f, (i / 3) - 1.0f, -0.5f, 1.0f, col);
		}
		static const u8 list[] = { 0, 1, 4, 4, 3, 0, 2, 5, 1, 5, 4, 1, 3, 4, 7, 7, 6, 3, 8, 7, 4, 4, 5, 8 };
		u16* idx = kat_raw_alloc(c, sizeof(list) * 2);
		for (u32 i = 0; i < sizeof(list); i++)
			idx[i] = first + list[i];
		kat_draw_elements(c, GPU_TRIANGLES, sizeof(list), true, idx);
	}
	else
	{
		kat_tex t;
		kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t, 0xF1A7);
		kat_tex_bind(0, &t, 0, 0, 0);
		kat_tex_units(1, false, false, 0);
		kat_tev(0, TEV_SRC(SRC_TEX0, SRC_PRIMARY, 0, SRC_TEX0, SRC_PRIMARY, 0), 0, TEV_FUNC(1, 1), 0, 0);
		kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
	}
}

// Raster pixel mask. According to 3dbrew mode 1 draws even x, 2 even x and odd y, and 3 every pixel. p 0-2 modes 1-3
// with the level of detail calculation off, 3 bit 0 alone, 4 mode 2 with it on, which 3dbrew reports as broken (most
// fragments dropped and written by later draws)
static void t_pixel_mask(kat_ctx* c, int p)
{
	reg(REG_TEXUNIT_LOD_ENABLE, p == 4 ? 1 : 0);
	reg(REG_RASTER_PIXEL_MASK, p == 3 ? 1 : p == 4 ? 2 << 8 : (u32)(p + 1) << 8);
	kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
	if (p == 4)
		kat_quad(c, -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, WHITE);
}

// Viewport of w x h at corner (x, y)
static void set_viewport(u32 x, u32 y, u32 w, u32 h)
{
	reg(GPUREG_VIEWPORT_WIDTH, f24(w / 2.0f));
	reg(GPUREG_VIEWPORT_INVW, f32tof31(2.0f / w) << 1);
	reg(GPUREG_VIEWPORT_HEIGHT, f24(h / 2.0f));
	reg(GPUREG_VIEWPORT_INVH, f32tof31(2.0f / h) << 1);
	reg(GPUREG_VIEWPORT_XY, ((y & 0x3FF) << 16) | (x & 0x3FF));
}

// On hardware, drawing is not clipped to the framebuffer. Pixels past it land wherever the tiled address puts them, so
// every test that draws past the 32x32 target keeps a scissor inside it
static void scissor_target(u32 x0, u32 y0, u32 x1, u32 y1)
{
	reg(GPUREG_SCISSORTEST_MODE, 3);
	reg(GPUREG_SCISSORTEST_POS, (y0 << 16) | x0);
	reg(GPUREG_SCISSORTEST_DIM, (y1 << 16) | x1);
}

// Viewport partly outside the target. p 0 at corner (-8, -12), which the register holds as (1016, 1012) and which wraps
// at 1024 onto the target, 1 at (8, 4), 2 a 64x64 viewport, 3 the same with a scissor of 4..27
static void t_viewport_out(kat_ctx* c, int p)
{
	static const s32 vp[4][4] = { { -8, -12, 32, 32 }, { 8, 4, 32, 32 }, { 0, 0, 64, 64 }, { 0, 0, 64, 64 } };
	const s32* v = vp[p];
	set_viewport((u32)v[0], (u32)v[1], v[2], v[3]);
	if (p == 3)
		scissor_target(4, 4, 27, 27);
	else
		scissor_target(0, 0, 31, 31);
	kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
}

// On hardware, the window position of a pixel is (viewport corner + local position) mod 1024. Per triangle, the local
// position saturates at 4096 - 1/16 in 12.4 fixed point and each vertex is taken mod 1024. A triangle whose winding
// that changes is not drawn, nor one whose highest y mod 1024 is below its lowest y
typedef struct {
	u16 x, y, w, h; // viewport corner and size
	u8 cull;
	float t[6];     // triangle in viewport-local pixels, all zero for a full quad
} vp_wrap;

static const vp_wrap VP_WRAP[] = {
	{ 1016, 0, 32, 32, 0, { 0 } },                            // corner_x
	{ 0, 1012, 32, 32, 0, { 0 } },                            // corner_y
	{ 1000, 1000, 64, 64, 0, { 0 } },                         // corner_both
	{ 0, 0, 2048, 32, 0, { 1028, 2, 1052, 2, 1052, 30 } },    // all_x
	{ 0, 0, 32, 2048, 0, { 2, 1028, 30, 1028, 30, 1052 } },   // all_y
	{ 0, 0, 2048, 32, 0, { 1016, 2, 1040, 30, 1028, 30 } },   // keep_x
	{ 0, 0, 2048, 32, 0, { 1016, 2, 1028, 30, 1040, 30 } },   // keep_x_rev
	{ 0, 0, 2048, 32, 1, { 1016, 2, 1040, 30, 1028, 30 } },   // keep_x_cull_front
	{ 0, 0, 2048, 32, 2, { 1016, 2, 1040, 30, 1028, 30 } },   // keep_x_cull_back
	{ 0, 0, 2048, 32, 0, { 1016, 2, 1040, 2, 1040, 30 } },    // flip_x
	{ 0, 0, 2048, 32, 1, { 1016, 2, 1040, 2, 1040, 30 } },    // flip_x_cull_front
	{ 0, 0, 2048, 32, 2, { 1016, 2, 1040, 2, 1040, 30 } },    // flip_x_cull_back
	{ 16, 0, 2048, 32, 0, { 1000, 2, 1024, 2, 1024, 30 } },   // end_1024
	{ 0, 0, 32, 2048, 0, { 2, 1016, 30, 1040, 30, 1028 } },   // cross_y
	{ 0, 0, 32, 2048, 0, { 2, 10, 30, 1100, 30, 1060 } },     // cross_y_tall
	{ 0, 12, 32, 2048, 0, { 2, 1016, 30, 1040, 30, 1028 } },  // cross_y_corner12
	{ 0, 0, 32, 2048, 0, { 2, 1020, 30, 1044, 30, 1032 } },   // cross_y_up4
	{ 0, 0, 32, 2048, 0, { 2, 1008, 30, 1040, 30, 1028 } },   // cross_y_low_a
	{ 0, 0, 32, 2048, 0, { 2, 1016, 30, 1048, 30, 1028 } },   // cross_y_high_b
	{ 0, 0, 32, 2048, 0, { 2, 1016, 30, 1040, 30, 1036 } },   // cross_y_high_c
	{ 0, 0, 32, 2048, 0, { 10, 1016, 20, 1040, 20, 1028 } },  // cross_y_narrow
	{ 0, 0, 32, 2048, 0, { 2, 1016, 30, 1028, 30, 1040 } },   // cross_y_swapped
	{ 0, 0, 32, 2048, 0, { 2, 1040, 30, 1016, 30, 1028 } },   // cross_y_a_top
	{ 0, 0, 32, 2048, 0, { 2, 1000, 30, 1060, 30, 1030 } },   // cross_y_tall60
	{ 0, 32, 32, 2048, 0, { 2, 1000, 30, 1060, 30, 1030 } },  // cross_y_tall60_c32
	{ 0, 32, 32, 2048, 0, { 2, 1000, 30, 1023, 30, 1010 } },  // below_1024_c32
	{ 16, 0, 8192, 32, 0, { 4080, 2, 4300, 2, 4300, 30 } },   // sat_cross
	{ 16, 0, 8192, 32, 0, { 4200, 2, 4400, 2, 4400, 30 } },   // sat_past
};
static const char* VP_WRAP_NAMES[] = { "corner_x", "corner_y", "corner_both", "all_x", "all_y", "keep_x",
	                                   "keep_x_rev", "keep_x_cull_front", "keep_x_cull_back", "flip_x",
	                                   "flip_x_cull_front", "flip_x_cull_back", "end_1024", "cross_y",
	                                   "cross_y_tall", "cross_y_corner12", "cross_y_up4", "cross_y_low_a",
	                                   "cross_y_high_b", "cross_y_high_c", "cross_y_narrow", "cross_y_swapped",
	                                   "cross_y_a_top", "cross_y_tall60", "cross_y_tall60_c32", "below_1024_c32",
	                                   "sat_cross", "sat_past" };

_Static_assert(sizeof(VP_WRAP_NAMES) / sizeof(VP_WRAP_NAMES[0]) == sizeof(VP_WRAP) / sizeof(VP_WRAP[0]), "names");

static void t_vp_wrap(kat_ctx* c, int p)
{
	const vp_wrap* v = &VP_WRAP[p];
	set_viewport(v->x, v->y, v->w, v->h);
	scissor_target(0, 0, 31, 31);
	reg(GPUREG_FACECULLING_CONFIG, v->cull);
	if (v->t[0] == 0)
	{
		kat_quad4(c, -1, -1, 1, 1, -0.5f, CORNERS);
		return;
	}
	u32 first;
	kat_vtx* t = kat_vtx_alloc(c, 3, &first);
	for (int i = 0; i < 3; i++)
		vtx(&t[i], v->t[2 * i] * 2.0f / v->w - 1.0f, v->t[2 * i + 1] * 2.0f / v->h - 1.0f, -0.5f, 1.0f,
		    CORNERS[i]);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

// The attributes of wrapped triangles besides the colour (raster.viewport.wrap.all_x and all_y lose the colour
// gradient along the wrapped axis). p 0 and 1 a texture coordinate on the all_x and all_y triangles (a shape
// 16x16 texture, nearest), 2 and 3 the depth, 4 the colour with a varying w (perspective correction)
static void t_vp_wrap_interp(kat_ctx* c, int p)
{
	static const s16 tris[2][6] = { { 1028, 2, 1052, 2, 1052, 30 }, { 2, 1028, 30, 1028, 30, 1052 } };
	static const float uv[3][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 } };
	static const float z[3] = { -0.2f, -0.5f, -0.8f }, w[3] = { 1.0f, 3.0f, 1.5f };
	const int k = p & 1;
	const bool y_wrap = k != 0;
	const u32 vw = y_wrap ? 32 : 2048, vh = y_wrap ? 2048 : 32;
	if (p == 2 || p == 3)
	{
		kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x800000);
		c->read_depth = true;
		c->tol_depth = (kat_tol){ 0x200, 8 };
		reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0xF << 8) | (1 << 12));
	}
	set_viewport(0, 0, vw, vh);
	scissor_target(0, 0, 31, 31);
	if (p < 2)
	{
		kat_tex t;
		kat_tex_alloc(c, &t, TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t, 0x3A7E);
		kat_tex_bind(0, &t, 0, 0, 0);
		kat_tex_units(1, false, false, 0);
		kat_tev(0, TEV_SRC(SRC_TEX0, 0, 0, SRC_TEX0, 0, 0), 0, 0, 0, 0);
	}
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 3, &first);
	for (int i = 0; i < 3; i++)
	{
		const float wi = p == 4 ? w[i] : 1.0f;
		vtx(&v[i], tris[k][2 * i] * 2.0f / vw - 1.0f, tris[k][2 * i + 1] * 2.0f / vh - 1.0f,
		    p == 2 || p == 3 ? z[i] : -0.5f, wi, CORNERS[i]);
		v[i].tc0[0] = uv[i][0];
		v[i].tc0[1] = uv[i][1];
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

// The band a triangle crossing y 1024 draws (raster.viewport.wrap.cross_y_*), one coordinate varied at a time from
// cross_y (A 2,1016, B 30,1040, C 30,1028, viewport 32x2048 at corner 0), then corners whose window rows cross 1024
// for a triangle that does not (wrap.below_1024_c32 hangs the GPU), drawn last
typedef struct {
	const char* name;
	u16 corner_y;
	s16 t[6];
} vp_band;

static const vp_band VP_BAND[] = {
	{ "c1016", 0, { 2, 1016, 30, 1040, 30, 1016 } },
	{ "c1020", 0, { 2, 1016, 30, 1040, 30, 1020 } },
	{ "c1024", 0, { 2, 1016, 30, 1040, 30, 1024 } },
	{ "c1026", 0, { 2, 1016, 30, 1040, 30, 1026 } },
	{ "c1030", 0, { 2, 1016, 30, 1040, 30, 1030 } },
	{ "c1032", 0, { 2, 1016, 30, 1040, 30, 1032 } },
	{ "c1034", 0, { 2, 1016, 30, 1040, 30, 1034 } },
	{ "a1004", 0, { 2, 1004, 30, 1040, 30, 1028 } },
	{ "a1010", 0, { 2, 1010, 30, 1040, 30, 1028 } },
	{ "a1012", 0, { 2, 1012, 30, 1040, 30, 1028 } },
	{ "a1014", 0, { 2, 1014, 30, 1040, 30, 1028 } },
	{ "a1018", 0, { 2, 1018, 30, 1040, 30, 1028 } },
	{ "a1020", 0, { 2, 1020, 30, 1040, 30, 1028 } },
	{ "a1022", 0, { 2, 1022, 30, 1040, 30, 1028 } },
	{ "a1024", 0, { 2, 1024, 30, 1040, 30, 1028 } },
	{ "a1026", 0, { 2, 1026, 30, 1040, 30, 1028 } },
	{ "b1036", 0, { 2, 1016, 30, 1036, 30, 1028 } },
	{ "b1044", 0, { 2, 1016, 30, 1044, 30, 1028 } },
	{ "b1056", 0, { 2, 1016, 30, 1056, 30, 1028 } },
	{ "b1064", 0, { 2, 1016, 30, 1064, 30, 1028 } },
	{ "ax10", 0, { 10, 1016, 30, 1040, 30, 1028 } },
	{ "ax20", 0, { 20, 1016, 30, 1040, 30, 1028 } },
	{ "ax29", 0, { 29, 1016, 30, 1040, 30, 1028 } },
	{ "bx20", 0, { 2, 1016, 20, 1040, 30, 1028 } },
	{ "cx20", 0, { 2, 1016, 30, 1040, 20, 1028 } },
	{ "a_right", 0, { 30, 1016, 2, 1040, 2, 1028 } },
	{ "tall_a", 0, { 2, 1000, 30, 1040, 30, 1028 } },
	{ "tall_b", 0, { 2, 1016, 30, 1080, 30, 1028 } },
	{ "hang_c32_far", 32, { 2, 900, 30, 960, 30, 930 } },
	{ "hang_c24", 24, { 2, 1000, 30, 1023, 30, 1010 } },
	{ "hang_c8", 8, { 2, 1000, 30, 1023, 30, 1010 } },
	{ "hang_c32_cross", 32, { 2, 980, 30, 1003, 30, 990 } },
};

static void t_vp_band(kat_ctx* c, int p)
{
	const vp_band* v = &VP_BAND[p];
	set_viewport(0, v->corner_y, 32, 2048);
	scissor_target(0, 0, 31, 31);
	u32 first;
	kat_vtx* t = kat_vtx_alloc(c, 3, &first);
	for (int i = 0; i < 3; i++)
		vtx(&t[i], v->t[2 * i] * 2.0f / 32 - 1.0f, v->t[2 * i + 1] * 2.0f / 2048 - 1.0f, -0.5f, 1.0f, CORNERS[i]);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

// Early depth test. The hardware tests every triangle whole, so the tests draw flat ones. The regular depth test always
// passes, with writes on
// On hardware, EARLYDEPTH_CLEAR does nothing unless EARLYDEPTH_TEST1 is set when it is written
// (raster.earlydepth.clear). EARLYDEPTH_TEST2 does not matter for it
// ED_DISABLED in the parameter of a test keeps the early depth test off in all of it. The disabled* tests show what
// every arrangement of quads draws when nothing is rejected
#define ED_DISABLED 0x100
static bool ed_disabled;

static void ed_clear(u32 data)
{
	regm(GPUREG_EARLYDEPTH_TEST1, 1, !ed_disabled);
	reg(GPUREG_EARLYDEPTH_DATA, data);
	reg(GPUREG_EARLYDEPTH_CLEAR, 1);
}

typedef struct {
	float x0, y0, x1, y1, z0, z1;
} ed_quad;

// A quad with a depth per corner (bottom left, bottom right, top right, top left). Its first triangle is the lower
// right one
static void ed_corners_vtx(kat_vtx* v, const ed_quad* q, const float zs[4], const float col[4])
{
	const float xs[4] = { q->x0, q->x1, q->x1, q->x0 }, ys[4] = { q->y0, q->y0, q->y1, q->y1 };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
		vtx(&v[i], xs[order[i]], ys[order[i]], -zs[order[i]], 1.0f, col);
}

// Depth from z0 on the left to z1 on the right
static void ed_quad_vtx(kat_vtx* v, const ed_quad* q, const float col[4])
{
	ed_corners_vtx(v, q, (const float[4]){ q->z0, q->z1, q->z1, q->z0 }, col);
}

static void ed_enable(bool t1, bool t2)
{
	regm(GPUREG_EARLYDEPTH_TEST1, 1, t1 && !ed_disabled);
	reg(GPUREG_EARLYDEPTH_TEST2, t2 && !ed_disabled);
}

// Returns the parameter of the test without ED_DISABLED
static int ed_target(kat_ctx* c, int p)
{
	ed_disabled = p & ED_DISABLED;
	kat_target(c, KAT_RGBA8, KAT_D24S8, 32, 32, KAT_CLEAR, 0x00FFFFFF);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 0 };
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0x1F << 8));
	return p & ~ED_DISABLED;
}

// The colours of the first, the second and the last quads of the tests with several draws
static const float ED_RED[4] = { 1, 0, 0, 1 }, ED_GREEN[4] = { 0, 1, 0, 1 }, ED_BLUE[4] = { 0, 0, 1, 1 };

// The comparison. Seven quads per row, with the buffer cleared before each one, at depths far before the reference
// (dark blue), two steps and one step before it (blue, cyan), at it (white), one step and two steps after it (yellow,
// orange) and far after it (red). A step is 2^-12
// On hardware, the comparison has 12 bits. The buffer value is truncated and the depth of the triangle rounded to the
// nearest step. GEQUAL and GREATER both pass from the step of the buffer on, LEQUAL and LESS both pass up to one step
// after it
// The rows (from the top) are the start of a step with exact depths, the end of the step, and depths that round up and
// down to the ones of the first row, so that all the rows look alike
// p 0-3 functions >=, >, <=, <, 5 and 6 as 3 with only TEST1 or only TEST2
static void t_earlydepth(kat_ctx* c, int p)
{
	static const struct {
		u32 data;
		s32 offset;
	} rows[4] = { { 0x800000, 0 }, { 0x800FFF, 0 }, { 0x800000, -0x800 }, { 0x800000, 0x700 } };
	static const s32 steps[7] = { -0x500, -2, -1, 0, 1, 2, 0x500 };
	static const float cols[7][4] = { { 0, 0, 1, 1 }, { 0, 0.5f, 1, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 },
		                              { 1, 1, 0, 1 }, { 1, 0.5f, 0, 1 }, { 1, 0, 0, 1 } };
	p = ed_target(c, p);
	regm(GPUREG_EARLYDEPTH_FUNC, 1, p < 4 ? p : 3);
	for (int row = 0; row < 4; row++)
		for (int k = 0; k < 7; k++)
		{
			ed_clear(rows[row].data);
			ed_enable(p != 6, p != 5);
			const float z = (0x800000 + steps[k] * 0x1000 + rows[row].offset) / 16777216.0f;
			const float x = (2 + 4 * k) / 16.0f - 1, y = (25 - 8 * row) / 16.0f - 1;
			kat_quad(c, x, y, x + 3.0f / 16, y + 6.0f / 16, -z, cols[k]);
		}
}

// Whether draws change the early depth buffer. A red quad over the 3x3 tiles at the top left, a green one over the 3x3
// at the bottom right, then a small blue one in the middle of every tile. Where red and green overlap the colour tells
// whether the red quad rejected the green one, and a missing blue one that its tile holds a value that rejects it. The
// buffer starts at the value that lets everything pass, 1 with less and 0 with greater or equal
typedef struct {
	const char* name;
	u8 func, flags;
	ed_quad q[2];
	float probe;
} ed_case;
enum { ED_OFF_FIRST = 1, ED_NOWRITE_FIRST = 2, ED_ONE_DRAW = 4, ED_CLEAR_BETWEEN = 8, ED_TEST1_KEPT = 16 };
#define ED_Q1(z0, z1) { -1, -0.5f, 0.5f, 1, z0, z1 }
#define ED_Q2(z0, z1) { -0.5f, -1, 1, 0.5f, z0, z1 }
static const ed_case ED_CASES[] = {
	{ "near_then_far", 3, 0, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "corner_then_full", 3, 0, { { -1, -1, -0.5f, -0.5f, 0.2f, 0.2f }, { -1, -1, 1, 1, 0.7f, 0.7f } }, 0.45f },
	{ "far_then_near", 3, 0, { ED_Q1(0.7f, 0.7f), ED_Q2(0.2f, 0.2f) }, 0.45f },
	{ "clear_between", 3, ED_CLEAR_BETWEEN, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "ge_far_then_near", 0, 0, { ED_Q1(0.7f, 0.7f), ED_Q2(0.2f, 0.2f) }, 0.45f },
	{ "ge_near_then_far", 0, 0, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "off_first", 3, ED_OFF_FIRST, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "off_first_test1_kept", 3, ED_OFF_FIRST | ED_TEST1_KEPT, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "off_first_reclear", 3, ED_OFF_FIRST | ED_CLEAR_BETWEEN, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "nowrite_first", 3, ED_NOWRITE_FIRST, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "gradient_first", 3, 0, { ED_Q1(0.1f, 0.5f), ED_Q2(0.3f, 0.3f) }, 0.2f },
	{ "one_draw", 3, ED_ONE_DRAW, { ED_Q1(0.2f, 0.2f), ED_Q2(0.7f, 0.7f) }, 0.45f },
	{ "nearer_second", 3, 0, { ED_Q1(0.2f, 0.2f), ED_Q2(0.1f, 0.1f) }, 0.15f },
};
#define ED_CASE_COUNT (sizeof(ED_CASES) / sizeof(ED_CASES[0]))

static void t_earlydepth_draws(kat_ctx* c, int p)
{
	p = ed_target(c, p);
	const ed_case* e = &ED_CASES[p];
	const u32 write = 1 | (GPU_ALWAYS << 4) | (0x1F << 8), clear = e->func ? 0xFFFFFF : 0;
	regm(GPUREG_EARLYDEPTH_FUNC, 1, e->func);
	ed_clear(clear);
	if (e->flags & ED_NOWRITE_FIRST)
		reg(GPUREG_DEPTH_COLOR_MASK, write & ~0x1000u);
	// On hardware, a clear is lost when EARLYDEPTH_TEST1 is turned off soon after it. off_first does that, and then its
	// probes see what the test before left when the CPU is fast enough (n3ds_speedup=1)
	ed_enable(!(e->flags & ED_OFF_FIRST) || (e->flags & ED_TEST1_KEPT), !(e->flags & ED_OFF_FIRST));
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 12, &first);
	ed_quad_vtx(v, &e->q[0], ED_RED);
	ed_quad_vtx(v + 6, &e->q[1], ED_GREEN);
	if (e->flags & ED_ONE_DRAW)
		kat_draw_arrays(c, GPU_TRIANGLES, first, 12);
	else
	{
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
		reg(GPUREG_DEPTH_COLOR_MASK, write);
		ed_enable(true, true);
		if (e->flags & ED_CLEAR_BETWEEN)
			ed_clear(clear);
		kat_draw_arrays(c, GPU_TRIANGLES, first + 6, 6);
	}
	v = kat_vtx_alloc(c, 6 * 16, &first);
	for (int t = 0; t < 16; t++)
	{
		const float x = -1 + 0.5f * (t % 4) + 0.125f, y = -1 + 0.5f * (t / 4) + 0.125f;
		ed_quad_vtx(&v[6 * t], &(ed_quad){ x, y, x + 0.25f, y + 0.25f, e->probe, e->probe }, ED_BLUE);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6 * 16);
}

// What a write to EARLYDEPTH_CLEAR needs to act, in four phases inside one test. Phase k draws column k, four flat
// quads in their own 8x8 tiles at depths 0.9, 0.6, 0.3 and 0.1 (top to bottom, drawn far to near) with less, so the
// number of quads drawn tells the value in the buffer, from none up to 0.1 to all four above 0.9. The data values 0.2,
// 0.45, 0.75 and 1 give 1, 2, 3 and 4 quads. Each test starts from a clear to 1
enum { PH_NONE, PH_OFF, PH_ON, PH_ON_SUBMIT, PH_DATA, PH_T1, PH_T2 };
typedef struct {
	u8 op[4];
	u32 data[4];
} ed_seq;
#define D20 0x333333u
#define D45 0x733333u
#define D75 0xC00000u
static const struct {
	const char* name;
	ed_seq seq;
} ED_SEQ[] = {
	{ "test_off", { { PH_NONE, PH_OFF, PH_OFF, PH_OFF }, { 0, D45, D75, D20 } } },
	{ "test_on", { { PH_NONE, PH_ON, PH_ON, PH_ON }, { 0, D45, D75, D20 } } },
	{ "next_list", { { PH_NONE, PH_ON_SUBMIT, PH_ON_SUBMIT, PH_ON_SUBMIT }, { 0, D45, D75, D20 } } },
	{ "data_only", { { PH_NONE, PH_DATA, PH_DATA, PH_ON }, { 0, D45, D75, D20 } } },
	{ "test1_only", { { PH_NONE, PH_T1, PH_T1, PH_T1 }, { 0, D45, D75, D20 } } },
	{ "test2_only", { { PH_NONE, PH_T2, PH_T2, PH_T2 }, { 0, D45, D75, D20 } } },
	{ "kept", { { PH_NONE, PH_ON, PH_NONE, PH_ON }, { 0, D45, 0, 0xFFFFFF } } },
};
#define ED_SEQ_COUNT (sizeof(ED_SEQ) / sizeof(ED_SEQ[0]))

static void t_earlydepth_clear(kat_ctx* c, int p)
{
	static const float COLS[4][4] = { { 1, 1, 1, 1 }, { 1, 0.5f, 0, 1 }, { 0, 1, 0.5f, 1 }, { 0.5f, 0, 1, 1 } };
	static const float DEPTHS[4] = { 0.1f, 0.3f, 0.6f, 0.9f };
	p = ed_target(c, p);
	const ed_seq* e = &ED_SEQ[p].seq;
	regm(GPUREG_EARLYDEPTH_FUNC, 1, 3);
	ed_clear(0xFFFFFF);
	for (int k = 0; k < 4; k++)
	{
		const u32 d = e->data[k];
		switch (e->op[k])
		{
		case PH_OFF:
			ed_enable(false, false);
			reg(GPUREG_EARLYDEPTH_DATA, d);
			reg(GPUREG_EARLYDEPTH_CLEAR, 1);
			break;
		case PH_ON:
		case PH_ON_SUBMIT:
			ed_enable(true, true);
			reg(GPUREG_EARLYDEPTH_DATA, d);
			reg(GPUREG_EARLYDEPTH_CLEAR, 1);
			if (e->op[k] == PH_ON_SUBMIT)
				gpu_submit(c);
			break;
		case PH_T1:
		case PH_T2:
			ed_enable(e->op[k] == PH_T1, e->op[k] == PH_T2);
			reg(GPUREG_EARLYDEPTH_DATA, d);
			reg(GPUREG_EARLYDEPTH_CLEAR, 1);
			break;
		case PH_DATA:
			reg(GPUREG_EARLYDEPTH_DATA, d);
			break;
		default:
			break;
		}
		ed_enable(true, true);
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 24, &first);
		for (int r = 3; r >= 0; r--)
		{
			const ed_quad q = { -1 + 0.5f * k,         -1 + 0.5f * r, -0.5f + 0.5f * k,
			                    -0.5f + 0.5f * r, DEPTHS[r],     DEPTHS[r] };
			ed_quad_vtx(&v[6 * (3 - r)], &q, COLS[k]);
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, 24);
	}
}

// What the early depth test decides on at once, a pixel, a tile or a triangle, against a buffer of 0.5
// sizes has four rows of quads 2, 4, 8 and 16 pixels long (from the top), blue and yellow in turns, over the same depth
// gradient, which crosses 0.5 at pixel 17 inside a tile and inside a quad of every row. Per pixel every row ends there,
// per tile at 16 or 24, and per triangle each row ends where its own quad does. The vertical ones have the gradient
// from the bottom to the top and the rows from the left
// triangles has quads whose lower right green triangle is wholly on the side that fails and whose upper left red one
// crosses 0.5, one of 16 pixels, four of 8, sixteen of 4 and one of 12 off the tiles
// two_flat has a flat quad that passes up to x 12 and one that does not from there on, in one or two draws
enum { G_SIZES_GE, G_SIZES_LT, G_VSIZES_GE, G_VSIZES_LT, G_TRIANGLES_GE, G_TRIANGLES_LT, G_TWO_FLAT_LT,
	   G_TWO_FLAT_LT_DRAWS, G_COUNT };
static const char* G_NAMES[G_COUNT] = { "sizes_ge", "sizes_lt", "vertical_sizes_ge", "vertical_sizes_lt",
	                                    "triangles_ge", "triangles_lt", "two_flat_lt", "two_flat_lt_draws" };

static void grain_sizes(kat_ctx* c, bool lt, bool vertical)
{
	static const float cols[2][4] = { { 1, 1, 0, 1 }, { 0.25f, 0.5f, 1, 1 } };
	static const int offsets[4] = { 0, 3, 5, 9 };
	for (int row = 0; row < 4; row++)
	{
		const int size = 2 << row;
		ed_quad quads[17];
		int n = 0;
		for (int at = offsets[row] ? offsets[row] - size : 0; at < 32; at += size)
		{
			const int a0 = at < 0 ? 0 : at, a1 = at + size > 32 ? 32 : at + size;
			const float z0 = 0.5f + 0.02f * (a0 - 17), z1 = 0.5f + 0.02f * (a1 - 17);
			const float r = -1 + 0.5f * (vertical ? row : 3 - row);
			quads[n++] = vertical ? (ed_quad){ r, a0 / 16.0f - 1, r + 0.5f, a1 / 16.0f - 1, z0, z1 }
			                      : (ed_quad){ a0 / 16.0f - 1, r, a1 / 16.0f - 1, r + 0.5f, z0, z1 };
		}
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 6 * n, &first);
		for (int i = 0; i < n; i++)
		{
			// The far ones first with less, the near ones first with greater or equal, so that none rejects a later one
			const int k = lt ? n - 1 - i : i;
			const ed_quad* q = &quads[k];
			const float side[4] = { q->z0, q->z1, q->z1, q->z0 }, up[4] = { q->z0, q->z0, q->z1, q->z1 };
			ed_corners_vtx(&v[6 * i], q, vertical ? up : side, cols[k & 1]);
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6 * n);
	}
}

static void grain_triangles(kat_ctx* c, bool lt)
{
	// First pixel, size and count per side of each block of quads
	static const struct {
		u8 x, y, size, n;
	} blocks[4] = { { 0, 16, 16, 1 }, { 16, 16, 8, 2 }, { 0, 0, 4, 4 }, { 18, 2, 12, 1 } };
	static const float ge_z[4] = { 0.4f, 0.3f, 0.4f, 0.6f }, lt_z[4] = { 0.6f, 0.7f, 0.6f, 0.4f };
	for (int b = 0; b < 4; b++)
	{
		const int n = blocks[b].n;
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 6 * n * n, &first);
		for (int i = 0; i < n * n; i++)
		{
			const float x = (blocks[b].x + blocks[b].size * (i % n)) / 16.0f - 1;
			const float y = (blocks[b].y + blocks[b].size * (i / n)) / 16.0f - 1, s = blocks[b].size / 16.0f;
			const ed_quad q = { x, y, x + s, y + s, 0, 0 };
			kat_vtx other[6];
			ed_corners_vtx(&v[6 * i], &q, lt ? lt_z : ge_z, ED_GREEN);
			ed_corners_vtx(other, &q, lt ? lt_z : ge_z, ED_RED);
			memcpy(&v[6 * i + 3], &other[3], 3 * sizeof(kat_vtx));
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6 * n * n);
	}
}

static void t_earlydepth_grain(kat_ctx* c, int p)
{
	p = ed_target(c, p);
	const bool lt = p != G_SIZES_GE && p != G_VSIZES_GE && p != G_TRIANGLES_GE;
	regm(GPUREG_EARLYDEPTH_FUNC, 1, lt ? 3 : 0);
	ed_clear(0x800000);
	ed_enable(true, true);
	if (p <= G_VSIZES_LT)
	{
		grain_sizes(c, lt, p >= G_VSIZES_GE);
		return;
	}
	if (p <= G_TRIANGLES_LT)
	{
		grain_triangles(c, lt);
		return;
	}
	const float x = -1 + 12.0f / 16;
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 12, &first);
	ed_quad_vtx(v, &(ed_quad){ -1, -1, x, 1, 0.4f, 0.4f }, ED_RED);
	ed_quad_vtx(v + 6, &(ed_quad){ x, -1, 1, 1, 0.6f, 0.6f }, ED_GREEN);
	if (p == G_TWO_FLAT_LT)
		kat_draw_arrays(c, GPU_TRIANGLES, first, 12);
	else
	{
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
		kat_draw_arrays(c, GPU_TRIANGLES, first + 6, 6);
	}
}

// The buffer update of three draws with less against 1, A near on the left half (0.2), B on the right half (0.5) and C
// over the target (0.35), where C's lower right triangle is rejected in rows 0 to 7 and 16 to 23 from the top. Each
// case is a list of draws of A, B and C, a draw holding one or two of them, C possibly as one of its triangles
enum { U_A = 1, U_B = 2, U_C = 4, U_C_LR = 8, U_C_UL = 16, U_A_FAR = 32 };
typedef struct {
	u8 draws[3];
	s8 dx, dy; // shift in pixels, the scissor keeps the target
} upd_case;
static const upd_case UPD_CASES[] = {
	{ { U_A, U_B, U_C }, 0, 0 },           // base
	{ { U_A, U_C, 0 }, 0, 0 },             // a_c
	{ { U_B, U_C, 0 }, 0, 0 },             // b_c
	{ { U_B, U_A, U_C }, 0, 0 },           // b_a_c
	{ { U_A | U_B, U_C, 0 }, 0, 0 },       // ab_one_draw_c
	{ { U_A, U_B, U_C_LR }, 0, 0 },        // c_lower_right
	{ { U_A, U_B, U_C_UL }, 0, 0 },        // c_upper_left
	{ { U_A_FAR, U_B, U_C }, 0, 0 },       // a_far
	{ { U_A, U_B, U_C }, 0, 4 },           // up4
	{ { U_A, U_B, U_C }, 8, 0 },           // right8
	{ { U_C, U_A, U_C }, 0, 0 },           // c_a_c
};
static const char* UPD_NAMES[] = { "base", "a_c", "b_c", "b_a_c", "ab_one_draw_c", "c_lower_right", "c_upper_left",
	                               "a_far", "up4", "right8", "c_a_c" };
_Static_assert(sizeof(UPD_NAMES) / sizeof(UPD_NAMES[0]) == sizeof(UPD_CASES) / sizeof(UPD_CASES[0]), "names");

static void t_earlydepth_update(kat_ctx* c, int p)
{
	p = ed_target(c, p);
	const upd_case* e = &UPD_CASES[p];
	scissor_target(0, 0, 31, 31);
	regm(GPUREG_EARLYDEPTH_FUNC, 1, 3);
	ed_clear(0xFFFFFF);
	ed_enable(true, true);
	const float dx = e->dx / 16.0f, dy = e->dy / 16.0f;
	for (int d = 0; d < 3 && e->draws[d]; d++)
	{
		const u8 m = e->draws[d];
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 12, &first);
		u32 n = 0;
		if (m & (U_A | U_A_FAR))
		{
			const float z = m & U_A_FAR ? 0.4f : 0.2f;
			ed_quad_vtx(&v[n], &(ed_quad){ -1 + dx, -1 + dy, 0 + dx, 1 + dy, z, z }, ED_RED);
			n += 6;
		}
		if (m & U_B)
		{
			ed_quad_vtx(&v[n], &(ed_quad){ 0 + dx, -1 + dy, 1 + dx, 1 + dy, 0.5f, 0.5f }, ED_GREEN);
			n += 6;
		}
		if (m & (U_C | U_C_LR | U_C_UL))
		{
			kat_vtx t[6];
			ed_quad_vtx(t, &(ed_quad){ -1 + dx, -1 + dy, 1 + dx, 1 + dy, 0.35f, 0.35f }, ED_BLUE);
			// The first three vertices are the lower-right triangle, the last three the upper-left one
			const u32 from = m & U_C_UL ? 3 : 0, count = m & U_C ? 6 : 3;
			memcpy(&v[n], &t[from], count * sizeof(kat_vtx));
			n += count;
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, n);
	}
}

// One near tile among far draws, which rejects nothing on hardware. With less against 1, a near quad (0.2) on one 8x8
// tile, then a far quad (0.5) over the whole target, then a small quad (0.35) in each tile. The depth test always
// passes, so the far quad covers the near one
enum { MAP_NEAR_FAR, MAP_NO_FAR, MAP_FAR_TEST_OFF, MAP_FAR_RIGHT, MAP_COUNT };
static void tile_quad(ed_quad* q, int t, float z)
{
	const float x0 = -1 + 0.5f * (t % 4), y1 = 1 - 0.5f * (t / 4);
	*q = (ed_quad){ x0, y1 - 0.5f, x0 + 0.5f, y1, z, z };
}

// A small quad in the middle of a tile, so that the draws before it stay visible around it
static void tile_probe(ed_quad* q, int t, float z)
{
	tile_quad(q, t, z);
	q->x0 += 0.125f;
	q->y0 += 0.125f;
	q->x1 -= 0.125f;
	q->y1 -= 0.125f;
}

static void t_earlydepth_map(kat_ctx* c, int p)
{
	p = ed_target(c, p);
	regm(GPUREG_EARLYDEPTH_FUNC, 1, 3);
	ed_clear(0xFFFFFF);
	ed_enable(true, true);
	const int w = p == MAP_FAR_RIGHT ? 5 : 0;
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	ed_quad q;
	tile_quad(&q, w, 0.2f);
	ed_quad_vtx(v, &q, ED_RED);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
	if (p != MAP_NO_FAR)
	{
		if (p == MAP_FAR_TEST_OFF)
			ed_enable(false, false);
		v = kat_vtx_alloc(c, 6, &first);
		ed_quad_vtx(v, &(ed_quad){ p == MAP_FAR_RIGHT ? 0 : -1, -1, 1, 1, 0.5f, 0.5f }, ED_GREEN);
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
		ed_enable(true, true);
	}
	v = kat_vtx_alloc(c, 6 * 16, &first);
	for (int t = 0; t < 16; t++)
	{
		tile_probe(&q, t, 0.35f);
		ed_quad_vtx(&v[6 * t], &q, ED_BLUE);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6 * 16);
}

// Early depth update with larger draws. With less against 1, a near quad N (0.2), a far quad F (0.5), then a probe at
// 0.35, one quad over the target or a small one in each 8x8 tile. Rectangles are in tiles (column, row from the top,
// end excluded). With a probe over the target, half_right would repeat update.base
typedef struct {
	u8 n[4], f[4];
	bool full_probe;
} big_case;
static const big_case BIG_CASES[] = {
	{ { 0, 0, 1, 4 }, { 1, 0, 4, 4 }, true },  // col0_full
	{ { 0, 0, 1, 4 }, { 1, 0, 4, 4 }, false }, // col0_tiles
	{ { 0, 0, 2, 4 }, { 2, 0, 4, 4 }, false }, // half_right_tiles
	{ { 0, 0, 2, 2 }, { 2, 0, 4, 4 }, true },  // block_full
	{ { 0, 0, 2, 2 }, { 2, 0, 4, 4 }, false }, // block_tiles
	{ { 0, 0, 4, 1 }, { 0, 1, 4, 4 }, true },  // row0_full
	{ { 0, 0, 4, 1 }, { 0, 1, 4, 4 }, false }, // row0_tiles
	{ { 0, 0, 2, 4 }, { 0, 0, 4, 4 }, true },  // half_all_full
	{ { 0, 0, 2, 4 }, { 0, 0, 4, 4 }, false }, // half_all_tiles
};
static const char* BIG_NAMES[] = { "col0_full", "col0_tiles", "half_right_tiles", "block_full",
	                               "block_tiles", "row0_full", "row0_tiles", "half_all_full", "half_all_tiles" };
_Static_assert(sizeof(BIG_NAMES) / sizeof(BIG_NAMES[0]) == sizeof(BIG_CASES) / sizeof(BIG_CASES[0]), "names");

static void tile_rect(ed_quad* q, const u8 r[4], float z)
{
	*q = (ed_quad){ -1 + 0.5f * r[0], 1 - 0.5f * r[3], -1 + 0.5f * r[2], 1 - 0.5f * r[1], z, z };
}

static void t_earlydepth_big(kat_ctx* c, int p)
{
	static const u8 ALL[4] = { 0, 0, 4, 4 };
	p = ed_target(c, p);
	const big_case* e = &BIG_CASES[p];
	regm(GPUREG_EARLYDEPTH_FUNC, 1, 3);
	ed_clear(0xFFFFFF);
	ed_enable(true, true);
	ed_quad q;
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	tile_rect(&q, e->n, 0.2f);
	ed_quad_vtx(v, &q, ED_RED);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
	v = kat_vtx_alloc(c, 6, &first);
	tile_rect(&q, e->f, 0.5f);
	ed_quad_vtx(v, &q, ED_GREEN);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
	const int nq = e->full_probe ? 1 : 16;
	v = kat_vtx_alloc(c, 6 * nq, &first);
	for (int t = 0; t < nq; t++)
	{
		if (e->full_probe)
			tile_rect(&q, ALL, 0.35f);
		else
			tile_probe(&q, t, 0.35f);
		ed_quad_vtx(&v[6 * t], &q, ED_BLUE);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6 * nq);
}

// Early depth with the framebuffer in 32x32 blocks, where a draw updates the entries of its own tiles. With less
// against 1, a near quad (0.2, red) on the left half (p 0) or the top left quarter (p 1), a far one (0.5, green) on the
// right half, then a quad over the target (0.35, blue), which is rejected on the near quad
static void t_earlydepth_block32(kat_ctx* c, int p)
{
	ed_disabled = false;
	kat_target(c, KAT_RGBA8, KAT_D24S8, 64, 64, KAT_CLEAR, 0x00FFFFFF);
	c->read_depth = true;
	c->tol_depth = (kat_tol){ 0x200, 0 };
	c->block32 = true;
	reg(GPUREG_FRAMEBUFFER_BLOCK32, 1);
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0x1F << 8));
	regm(GPUREG_EARLYDEPTH_FUNC, 1, 3);
	ed_clear(0xFFFFFF);
	ed_enable(true, true);
	const ed_quad quads[3] = { { -1, p ? 0 : -1, 0, 1, 0.2f, 0.2f }, { 0, -1, 1, 1, 0.5f, 0.5f }, { -1, -1, 1, 1, 0.35f, 0.35f } };
	const float* const cols[3] = { ED_RED, ED_GREEN, ED_BLUE };
	for (int i = 0; i < 3; i++)
	{
		if (i == 2)
		{
			// The last tiles drawn reach the early depth buffer when the framebuffer cache is emptied
			reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
			reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
		}
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 6, &first);
		ed_quad_vtx(v, &quads[i], cols[i]);
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
	}
}

// Incomplete primitives, p 0 a list of five vertices (the second triangle lacks a vertex), 1 a strip and a fan of two
// vertices next to a full triangle
static void t_partial(kat_ctx* c, int p)
{
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 7, &first);
	const float pts[7][2] = { { -1, -1 }, { 0, -1 }, { -1, 0.5f }, { 0.2f, 0.9f }, { 0.9f, 0.1f }, { 1, 1 },
		                      { -0.5f, 1 } };
	for (int i = 0; i < 7; i++)
		vtx(&v[i], pts[i][0], pts[i][1], -0.5f, 1.0f, CORNERS[i & 3]);
	if (p == 0)
	{
		kat_draw_arrays(c, GPU_TRIANGLES, first, 5);
		return;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
	kat_draw_arrays(c, GPU_TRIANGLE_STRIP, first + 3, 2);
	kat_draw_arrays(c, GPU_TRIANGLE_FAN, first + 5, 2);
}

// A triangle with one vertex behind the eye (w = -1). Clipped, it is a wedge that opens upwards from its base. Without
// clipping, the division by the negative w puts the third vertex at y -3 and the triangle hangs from the base
static void t_clip_w(kat_ctx* c, int p)
{
	(void)p;
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 3, &first);
	static const float pos[3][4] = { { -0.5f, -0.5f, -0.5f, 1 }, { 0.5f, -0.5f, -0.5f, 1 }, { 0, 3, 0.5f, -1 } };
	for (int i = 0; i < 3; i++)
	{
		vtx(&v[i], 0, 0, 0, 1, CORNERS[i]);
		memcpy(v[i].pos, pos[i], sizeof(v[i].pos));
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 3);
}

// Depth beyond 0..1 after the depth map (scale -1, offset 0.5 or -0.5) with writes on, which shows whether the depth
// written clamps or wraps. p is format << 8, plus 1 for the depths below 0
static void t_depth_range(kat_ctx* c, int p)
{
	const u32 fmt = p >> 8;
	kat_target(c, KAT_RGBA8, fmt, 32, 32, KAT_CLEAR, fmt == KAT_D16 ? 0x8000 : 0x800000);
	c->read_depth = true;
	c->tol_depth = fmt == KAT_D16 ? (kat_tol){ 2, 0 } : (kat_tol){ 0x200, 0 };
	reg(GPUREG_DEPTH_COLOR_MASK, 1 | (GPU_ALWAYS << 4) | (0x1F << 8));
	reg(GPUREG_DEPTHMAP_SCALE, f24(-1.0f));
	reg(GPUREG_DEPTHMAP_OFFSET, f24(p & 1 ? -0.5f : 0.5f));
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	const float xs[4] = { -1, 1, 1, -1 }, ys[4] = { -1, -1, 1, 1 }, zs[4] = { -0.05f, -0.95f, -0.95f, -0.05f };
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	for (int i = 0; i < 6; i++)
		vtx(&v[i], xs[order[i]], ys[order[i]], zs[order[i]], 1.0f, CORNERS[order[i]]);
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

void kat_register_raster(void)
{
	char id[KAT_ID_LEN];

	kat_add("base.prefill", t_prefill, 0);
	kat_add("base.flat", t_flat, 0);
	kat_add("base.gradient", t_gradient, 0);

	static const char* cull[] = { "none", "front_ccw", "back_ccw", "mode3" };
	for (int m = 0; m < 4; m++)
	{
		snprintf(id, sizeof(id), "raster.cull.%s", cull[m]);
		kat_add(id, t_cull, m);
	}

	static const char* scissor[] = { "off", "outside", "mode2", "inside" };
	for (int m = 0; m < 4; m++)
	{
		snprintf(id, sizeof(id), "raster.scissor.%s", scissor[m]);
		kat_add(id, t_scissor, m);
	}
	kat_add("raster.scissor.empty", t_scissor_empty, 0);
	static const char* reversed[3] = { "x", "y", "outside" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "raster.scissor.reversed_%s", reversed[i]);
		kat_add(id, t_scissor_reversed, i);
	}

	kat_add("raster.viewport.offset", t_viewport, VP(4, 8, 16, 16));
	kat_add("raster.viewport.wide", t_viewport, VP(0, 8, 32, 16));
	kat_add("raster.viewport.tall", t_viewport, VP(12, 0, 8, 32));
	static const char* vpout[4] = { "negative", "past_target", "larger", "larger_scissor" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "raster.viewport.%s", vpout[i]);
		kat_add(id, t_viewport_out, i);
	}
	for (u32 i = 0; i < sizeof(VP_WRAP) / sizeof(VP_WRAP[0]); i++)
	{
		snprintf(id, sizeof(id), "raster.viewport.wrap.%s", VP_WRAP_NAMES[i]);
		kat_add(id, t_vp_wrap, i);
	}
	static const char* interp_names[5] = { "tex_x", "tex_y", "depth_x", "depth_y", "persp_x" };
	for (int i = 0; i < 5; i++)
	{
		snprintf(id, sizeof(id), "raster.viewport.wrap.interp.%s", interp_names[i]);
		kat_add(id, t_vp_wrap_interp, i);
	}
	for (u32 i = 0; i < sizeof(VP_BAND) / sizeof(VP_BAND[0]); i++)
	{
		snprintf(id, sizeof(id), "raster.viewport.wrap.band.%s", VP_BAND[i].name);
		kat_add(id, t_vp_band, i);
	}

	kat_add("raster.clip.plane.xy", t_clip_plane, 0);
	kat_add("raster.clip.plane.diag", t_clip_plane, 1);
	kat_add("raster.clip.plane.z", t_clip_plane, 2);
	kat_add("raster.clip.z_range", t_zclip, 0);
	kat_add("raster.clip.w_cross", t_clip_w, 0);

	static const struct { const char* name; u32 fmt; } dfmt[] = {
		{ "d16", KAT_D16 }, { "d24", KAT_D24 }, { "d24s8", KAT_D24S8 } };
	static const char* dmode[] = { "z", "w", "z_scale_offset", "w_scale_offset" };
	for (int f = 0; f < 3; f++)
	{
		for (int m = 0; m < 4; m++)
		{
			snprintf(id, sizeof(id), "raster.depthmap.%s.%s", dfmt[f].name, dmode[m]);
			kat_add(id, t_depthmap, m | (dfmt[f].fmt << 8));
		}
	}
	for (int f = 0; f < 3; f++)
		for (int under = 0; under < 2; under++)
		{
			snprintf(id, sizeof(id), "raster.depthmap.range.%s.%s", dfmt[f].name, under ? "under_zero" : "over_one");
			kat_add(id, t_depth_range, (int)(dfmt[f].fmt << 8) | under);
		}
	kat_add("raster.depthmap.transform.offset_only", t_depth_transform, DT_OFFSET_ONLY);
	kat_add("raster.depthmap.transform.scale_only", t_depth_transform, DT_SCALE_ONLY);
	kat_add("raster.depthmap.transform.off", t_depth_transform, DT_OFF);

	kat_add("raster.perspective", t_perspective, 0);
	static const char* flat[6] = { "list", "strip", "fan", "elements", "texcoord", "bit8" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "raster.flat.%s", flat[i]);
		kat_add(id, t_flat_shading, i);
	}
	kat_add("raster.topology.list", t_topology, TOPO_LIST);
	kat_add("raster.topology.strip", t_topology, TOPO_STRIP);
	kat_add("raster.topology.fan", t_topology, TOPO_FAN);
	static const char* split[3] = { "list", "strip", "fan" };
	for (int k = 0; k < 6; k++)
	{
		const bool restart = k < 3;
		snprintf(id, sizeof(id), "raster.topology.%s.%s", restart ? "restart" : "no_restart", split[k % 3]);
		kat_add(id, t_topology_split, k % 3 | restart << 2);
	}
	kat_add("raster.topology.partial.list", t_partial, 0);
	kat_add("raster.topology.partial.strip_fan", t_partial, 1);
	static const char* ties[9] = { "diag", "diag_swapped", "antidiag", "antidiag_swapped", "vertical",
		                           "vertical_swapped", "horizontal", "horizontal_swapped", "rect" };
	for (int i = 0; i < 9; i++)
	{
		snprintf(id, sizeof(id), "raster.edge_tie.%s", ties[i]);
		kat_add(id, t_edge_tie, i);
	}
	for (u32 i = 0; i < EDGE_LINE_COUNT; i++)
	{
		snprintf(id, sizeof(id), "raster.edge_tie.%s", EDGE_LINES[i].name);
		kat_add(id, t_edge_line, i);
	}
	static const char* mask[5] = { "mode1", "mode2", "mode3", "bit0", "mode2_lod_on" };
	for (int i = 0; i < 5; i++)
	{
		snprintf(id, sizeof(id), "raster.pixel_mask.%s", mask[i]);
		kat_add(id, t_pixel_mask, i);
	}

	static const struct {
		const char* name;
		int p;
	} early[7] = {
		{ "func.disabled", ED_DISABLED },
		{ "func.ge", 0 },
		{ "func.gt", 1 },
		{ "func.le", 2 },
		{ "func.lt", 3 },
		{ "enable.test1_only", 5 },
		{ "enable.test2_only", 6 },
	};
	for (int k = 0; k < 7; k++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.%s", early[k].name);
		kat_add(id, t_earlydepth, early[k].p);
	}
	{
		static const struct {
			const char* name;
			int p;
		} off[] = {
			{ "disabled", 0 },
			{ "disabled_corner", 1 },
		};
		for (u32 i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		{
			snprintf(id, sizeof(id), "raster.earlydepth.draws.%s", off[i].name);
			kat_add(id, t_earlydepth_draws, off[i].p | ED_DISABLED);
		}
	}
	for (u32 i = 0; i < ED_CASE_COUNT; i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.draws.%s", ED_CASES[i].name);
		kat_add(id, t_earlydepth_draws, i);
	}
	{
		static const struct {
			const char* name;
			int p;
		} off[] = {
			{ "disabled", 0 },
		};
		for (u32 i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		{
			snprintf(id, sizeof(id), "raster.earlydepth.clear.%s", off[i].name);
			kat_add(id, t_earlydepth_clear, off[i].p | ED_DISABLED);
		}
	}
	for (u32 i = 0; i < ED_SEQ_COUNT; i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.clear.%s", ED_SEQ[i].name);
		kat_add(id, t_earlydepth_clear, i);
	}
	{
		static const struct {
			const char* name;
			int p;
		} off[] = {
			{ "disabled_sizes", G_SIZES_LT },
			{ "disabled_vertical_sizes", G_VSIZES_LT },
			{ "disabled_triangles", G_TRIANGLES_LT },
			{ "disabled_two_flat", G_TWO_FLAT_LT },
		};
		for (u32 i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		{
			snprintf(id, sizeof(id), "raster.earlydepth.grain.%s", off[i].name);
			kat_add(id, t_earlydepth_grain, off[i].p | ED_DISABLED);
		}
	}
	for (int i = 0; i < G_COUNT; i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.grain.%s", G_NAMES[i]);
		kat_add(id, t_earlydepth_grain, i);
	}
	{
		static const struct {
			const char* name;
			int p;
		} off[] = {
			{ "disabled", 0 },
			{ "disabled_lower_right", 5 },
			{ "disabled_upper_left", 6 },
			{ "disabled_up4", 8 },
			{ "disabled_right8", 9 },
		};
		for (u32 i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		{
			snprintf(id, sizeof(id), "raster.earlydepth.update.%s", off[i].name);
			kat_add(id, t_earlydepth_update, off[i].p | ED_DISABLED);
		}
	}
	for (u32 i = 0; i < sizeof(UPD_CASES) / sizeof(UPD_CASES[0]); i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.update.%s", UPD_NAMES[i]);
		kat_add(id, t_earlydepth_update, i);
	}
	{
		static const struct {
			const char* name;
			int p;
		} off[] = {
			{ "disabled", 0 },
			{ "disabled_no_far", MAP_NO_FAR },
			{ "disabled_far_right", MAP_FAR_RIGHT },
		};
		for (u32 i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		{
			snprintf(id, sizeof(id), "raster.earlydepth.map.%s", off[i].name);
			kat_add(id, t_earlydepth_map, off[i].p | ED_DISABLED);
		}
	}
	static const char* map[MAP_COUNT] = { "near_tile_then_far", "no_far", "far_test_off", "far_right_w1_1" };
	for (int i = 0; i < MAP_COUNT; i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.map.%s", map[i]);
		kat_add(id, t_earlydepth_map, i);
	}
	static const char* ed_blocks[2] = { "near_left", "near_quarter" };
	for (int i = 0; i < 2; i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.block32.%s", ed_blocks[i]);
		kat_add(id, t_earlydepth_block32, i);
	}
	{
		static const struct {
			const char* name;
			int p;
		} off[] = {
			{ "disabled_full", 0 },
			{ "disabled_col0", 1 },
			{ "disabled_half_right", 2 },
			{ "disabled_block", 4 },
			{ "disabled_row0", 6 },
			{ "disabled_half_all", 8 },
		};
		for (u32 i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		{
			snprintf(id, sizeof(id), "raster.earlydepth.big.%s", off[i].name);
			kat_add(id, t_earlydepth_big, off[i].p | ED_DISABLED);
		}
	}
	for (u32 i = 0; i < sizeof(BIG_CASES) / sizeof(BIG_CASES[0]); i++)
	{
		snprintf(id, sizeof(id), "raster.earlydepth.big.%s", BIG_NAMES[i]);
		kat_add(id, t_earlydepth_big, i);
	}
}
