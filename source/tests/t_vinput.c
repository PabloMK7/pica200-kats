// Vertex input, with attribute formats and sizes, alignment, padding, loaders, permutation, fixed attributes, vertex
// offset, index buffers, the vertex cache and immediate mode. Most tests use PROG_ATTR, with the position from v0 and
// the colour v1 * c0 + c1
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "vsasm.h"

enum { F_S8 = 0, F_U8 = 1, F_S16 = 2, F_F32 = 3 };
static const u32 fsize[4] = { 1, 1, 2, 4 };
static const int ORDER[6] = { 0, 1, 2, 0, 2, 3 };
static const float CX[4] = { -1, 1, 1, -1 }, CY[4] = { -1, -1, 1, 1 };

typedef struct {
	u8* p;
} writer;

static void put(writer* w, u32 fmt, double v)
{
	switch (fmt)
	{
	case F_S8:
		*(s8*)w->p = (s8)v;
		break;
	case F_U8:
		*w->p = (u8)v;
		break;
	case F_S16:
		*(s16*)w->p = (s16)v;
		break;
	default:
	{
		const float f = (float)v;
		memcpy(w->p, &f, 4);
	}
	}
	w->p += fsize[fmt];
}

// Attribute i has format fmt[i] with comps[i] components. fixed_mask has the fixed attributes
static void attribs(u32 n, const u8* fmt, const u8* comps, u32 fixed_mask, u64 perm)
{
	u32 lo = 0, hi = 0;
	for (u32 i = 0; i < n; i++)
	{
		const u32 code = ((comps[i] - 1) << 2) | fmt[i];
		if (i < 8)
			lo |= code << (4 * i);
		else
			hi |= code << (4 * (i - 8));
	}
	hi |= ((0xFFFu & ~((1u << n) - 1)) | fixed_mask) << 16;
	hi |= (n - 1) << 28;
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_LOW, lo);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_HIGH, hi);
	regm(GPUREG_VSH_INPUTBUFFER_CONFIG, 0xB, 0xA0000000 | (n - 1));
	reg(GPUREG_VSH_NUM_ATTR, n - 1);
	reg(GPUREG_VSH_ATTRIBUTES_PERMUTATION_LOW, (u32)perm);
	reg(GPUREG_VSH_ATTRIBUTES_PERMUTATION_HIGH, (u32)(perm >> 32));
}

// Loader b reads ncodes components (attribute indices, 0xC-0xF padding of 4-16 bytes) from data with stride
static void loader(u32 b, const void* data, u64 codes, u32 ncodes, u32 stride)
{
	reg(GPUREG_ATTRIBBUFFER0_OFFSET + 3 * b, kat_raw_offset(data));
	reg(GPUREG_ATTRIBBUFFER0_CONFIG1 + 3 * b, (u32)codes);
	reg(GPUREG_ATTRIBBUFFER0_CONFIG2 + 3 * b, (u32)(codes >> 32) | (stride << 16) | (ncodes << 28));
}

static void no_loaders(void)
{
	for (u32 b = 0; b < 12; b++)
	{
		reg(GPUREG_ATTRIBBUFFER0_OFFSET + 3 * b, 0);
		reg(GPUREG_ATTRIBBUFFER0_CONFIG1 + 3 * b, 0);
		reg(GPUREG_ATTRIBBUFFER0_CONFIG2 + 3 * b, 0);
	}
}

static void send_f24x4(float x, float y, float z, float w)
{
	const u32 a = f24(x), b = f24(y), c = f24(z), d = f24(w);
	// x, y, z, w as 24-bit values from the low bytes up, then the three words in reverse
	const u32 packed[3] = { (c >> 16) | (d << 8), (b >> 8) | (c << 16), a | (b << 24) };
	GPUCMD_AddIncrementalWrites(GPUREG_FIXEDATTRIB_DATA0, packed, 3);
}

static void fixed_attr(u32 index, float x, float y, float z, float w)
{
	reg(GPUREG_FIXEDATTRIB_INDEX, index);
	send_f24x4(x, y, z, w);
}

// Corner values per format, component j of corner k is vals[(j + k) % 4]
static const double VALS[4][4] = {
	{ -128, -64, 0, 127 }, { 0, 85, 170, 255 }, { -32768, -16384, 16384, 32767 }, { 0.0, 0.33, 0.66, 1.0 } };

static void scale_for(u32 fmt)
{
	static const float scale[4] = { 1 / 255.0f, 1 / 255.0f, 1 / 65535.0f, 1.0f };
	static const float bias[4] = { 128 / 255.0f, 0, 0.5f, 0 };
	kat_uniform_f(0, scale[fmt], scale[fmt], scale[fmt], scale[fmt]);
	kat_uniform_f(1, bias[fmt], bias[fmt], bias[fmt], bias[fmt]);
	kat_uniform_f(2, 0, 0, 0, 1);
}

static void put_pos(writer* w, int k)
{
	put(w, F_F32, CX[k]);
	put(w, F_F32, CY[k]);
	put(w, F_F32, -0.5);
	put(w, F_F32, 1.0);
}

static void put_col(writer* w, u32 fmt, u32 comps, int k)
{
	for (u32 j = 0; j < comps; j++)
		put(w, fmt, VALS[fmt][(j + k) % 4]);
}

// Position f32x4 then the colour, colour aligned to its component size, stride a multiple of 4
static void t_format(kat_ctx* c, int p)
{
	const u32 fmt = p & 3, comps = (p >> 2) + 1;
	kat_program(c, PROG_ATTR);
	scale_for(fmt);
	const u32 stride = (16 + comps * fsize[fmt] + 3) & ~3u;
	u8* data = kat_raw_alloc(c, 6 * stride);
	for (int i = 0; i < 6; i++)
	{
		writer w = { data + i * stride };
		put_pos(&w, ORDER[i]);
		put_col(&w, fmt, comps, ORDER[i]);
	}
	const u8 fmts[2] = { F_F32, fmt }, cs[2] = { 4, comps };
	attribs(2, fmts, cs, 0, 0x10);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	loader(0, data, 0x10, 2, stride);
	kat_draw_arrays(c, GPU_TRIANGLES, 0, 6);
}

// The undefined fixed attribute that vinput.layout.fixed_index* write too, in red
static u32 fixed_mode;

enum { L_ALIGN, L_PADDING, L_TWO_BUFFERS, L_PERMUTATION, L_FIXED, L_OFFSET };
static void t_layout(kat_ctx* c, int p)
{
	kat_program(c, PROG_ATTR);
	scale_for(F_U8);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	const u8 fmts[2] = { F_F32, F_U8 }, cs3[2] = { 4, 3 }, cs4[2] = { 4, 4 };
	u32 first = 0;
	switch (p)
	{
	case L_ALIGN:
	{
		// u8x3 colour at 0, then the f32x4 position aligned by the loader to 4
		u8* data = kat_raw_alloc(c, 6 * 20);
		for (int i = 0; i < 6; i++)
		{
			writer w = { data + i * 20 };
			put_col(&w, F_U8, 3, ORDER[i]);
			w.p += 1;
			put_pos(&w, ORDER[i]);
		}
		attribs(2, fmts, cs3, 0, 0x10);
		loader(0, data, 0x01, 2, 20);
		break;
	}
	case L_PADDING:
	{
		// position, 8 bytes of padding, u8x4 colour, 4 bytes of padding
		u8* data = kat_raw_alloc(c, 6 * 32);
		for (int i = 0; i < 6; i++)
		{
			writer w = { data + i * 32 };
			put_pos(&w, ORDER[i]);
			memset(w.p, 0xFF, 8);
			w.p += 8;
			put_col(&w, F_U8, 4, ORDER[i]);
		}
		attribs(2, fmts, cs4, 0, 0x10);
		loader(0, data, 0xC1D0, 4, 32);
		break;
	}
	case L_TWO_BUFFERS:
	{
		u8* pos = kat_raw_alloc(c, 6 * 16);
		u8* col = kat_raw_alloc(c, 6 * 4);
		for (int i = 0; i < 6; i++)
		{
			writer w = { pos + i * 16 };
			put_pos(&w, ORDER[i]);
			w.p = col + i * 4;
			put_col(&w, F_U8, 4, ORDER[i]);
		}
		attribs(2, fmts, cs4, 0, 0x10);
		loader(0, pos, 0x0, 1, 16);
		loader(1, col, 0x1, 1, 4);
		break;
	}
	case L_PERMUTATION:
	{
		// Attribute 0 is the colour (to v1), attribute 1 the position (to v0)
		const u8 pf[2] = { F_U8, F_F32 }, pc[2] = { 4, 4 };
		u8* data = kat_raw_alloc(c, 6 * 20);
		for (int i = 0; i < 6; i++)
		{
			writer w = { data + i * 20 };
			put_col(&w, F_U8, 4, ORDER[i]);
			put_pos(&w, ORDER[i]);
		}
		attribs(2, pf, pc, 0, 0x01);
		loader(0, data, 0x10, 2, 20);
		break;
	}
	case L_FIXED:
	{
		u8* data = kat_raw_alloc(c, 6 * 16);
		for (int i = 0; i < 6; i++)
		{
			writer w = { data + i * 16 };
			put_pos(&w, ORDER[i]);
		}
		attribs(2, fmts, cs4, 1u << 1, 0x10);
		loader(0, data, 0x0, 1, 16);
		fixed_attr(1, 51, 102, 153, 204);
		if (fixed_mode)
			fixed_attr(fixed_mode, 255, 0, 0, 255);
		break;
	}
	case L_OFFSET:
	{
		// Twelve vertices, and the draw starts at the seventh. The first six would cover the target in white
		u8* data = kat_raw_alloc(c, 12 * 20);
		for (int i = 0; i < 12; i++)
		{
			writer w = { data + i * 20 };
			if (i < 6)
			{
				put(&w, F_F32, CX[ORDER[i]] * 2);
				put(&w, F_F32, CY[ORDER[i]] * 2);
				put(&w, F_F32, -0.5);
				put(&w, F_F32, 1.0);
				memset(w.p, 0xFF, 4);
			}
			else
			{
				put_pos(&w, ORDER[i - 6]);
				put_col(&w, F_U8, 4, ORDER[i - 6]);
			}
		}
		attribs(2, fmts, cs4, 0, 0x10);
		loader(0, data, 0x10, 2, 20);
		first = 6;
		break;
	}
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// A loader stride longer than its components. p = case * GV_COUNT + variant. gap is the stride past the components,
// codes the same gap filled with padding codes, and sum the same bytes read with the stride of the components alone,
// which shows what a loader that ignores the stride would read
// On hardware, a stride past the components without padding codes fetches wrong vertices, neither those of the stride
// nor those of sum, also when another loader has a proper stride (vinput.gap.*.gap, undefined)
enum { GAP_U8, GAP_F32, GAP_OFFSET, GAP_TWO_LOADERS, GAP_COUNT };
enum { GV_GAP, GV_CODES, GV_SUM, GV_COUNT };
static const char* GAP_NAMES[GAP_COUNT] = { "u8", "f32", "offset", "two_loaders" };
static const char* GV_NAMES[GV_COUNT] = { "gap", "codes", "sum" };

static void t_gap(kat_ctx* c, int p)
{
	const int kase = p / GV_COUNT, v = p % GV_COUNT;
	kat_program(c, PROG_ATTR);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	const u32 cfmt = kase == GAP_F32 ? F_F32 : F_U8;
	scale_for(cfmt);
	const u8 fmts[2] = { F_F32, cfmt }, cs4[2] = { 4, 4 };
	attribs(2, fmts, cs4, 0, 0x10);
	const u32 nv = kase == GAP_OFFSET ? 12 : 6, first = kase == GAP_OFFSET ? 6 : 0;
	if (kase == GAP_TWO_LOADERS)
	{
		// Position from its own loader, the colour every 8 bytes with white between
		u8* pos = kat_raw_alloc(c, nv * 16);
		u8* col = kat_raw_alloc(c, nv * 8);
		memset(col, 0xFF, nv * 8);
		for (u32 i = 0; i < nv; i++)
		{
			writer w = { pos + i * 16 };
			put_pos(&w, ORDER[i]);
			w.p = col + i * 8;
			put_col(&w, F_U8, 4, ORDER[i]);
		}
		loader(0, pos, 0x0, 1, 16);
		if (v == GV_GAP)
			loader(1, col, 0x1, 1, 8);
		else if (v == GV_CODES)
			loader(1, col, 0xC1, 2, 8);
		else
			loader(1, col, 0x1, 1, 4);
	}
	else
	{
		// Position and colour, then filler up to the stride, whose words read as a position make visible triangles.
		// The offset case starts at the seventh vertex, the first six would cover the target in white
		const u32 used = kase == GAP_F32 ? 32 : 20, stride = kase == GAP_F32 ? 96 : 32;
		u8* data = kat_raw_alloc(c, nv * stride);
		for (u32 i = 0; i < nv * stride / 4; i++)
		{
			const float fill = (i % 4 == 3) ? 1.0f : (i % 4 == 2) ? -0.5f : 0.3f * (float)((i * 5) % 7) - 0.9f;
			memcpy(data + 4 * i, &fill, 4);
		}
		for (u32 i = 0; i < nv; i++)
		{
			writer w = { data + i * stride };
			if (i < first)
			{
				put(&w, F_F32, CX[ORDER[i]] * 2);
				put(&w, F_F32, CY[ORDER[i]] * 2);
				put(&w, F_F32, -0.5);
				put(&w, F_F32, 1.0);
				for (u32 j = 0; j < 4; j++)
					put(&w, cfmt, cfmt == F_F32 ? 1.0 : 255);
				continue;
			}
			put_pos(&w, ORDER[i - first]);
			put_col(&w, cfmt, 4, ORDER[i - first]);
		}
		if (v == GV_GAP)
			loader(0, data, 0x10, 2, stride);
		else if (v == GV_CODES)
			loader(0, data, kase == GAP_F32 ? 0xFFFF10 : 0xDC10, kase == GAP_F32 ? 6 : 4, stride);
		else
			loader(0, data, 0x10, 2, used);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// All twelve attributes, the position (attribute 0, f32x4) and eleven of every format and component count. Each is
// shown in its own 8x8 cell, where the permutation sends that attribute to v1. p 0 every attribute in its own loader, 1
// all of them in one loader of twelve components
static void t_twelve(kat_ctx* c, int p)
{
	kat_program(c, PROG_ATTR);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	u8 fmts[12], comps[12];
	u32 bytes[12], offset[12], stride = 0;
	fmts[0] = F_F32, comps[0] = 4;
	for (int k = 1; k < 12; k++)
	{
		fmts[k] = (k - 1) % 4;
		comps[k] = 1 + ((k - 1) / 4 + (k - 1)) % 4;
	}
	for (int k = 0; k < 12; k++)
	{
		bytes[k] = comps[k] * fsize[fmts[k]];
		offset[k] = (stride + fsize[fmts[k]] - 1) & ~(fsize[fmts[k]] - 1);
		stride = offset[k] + bytes[k];
	}
	stride = (stride + 3) & ~3u;
	// On hardware, the stride has to be the size of the entries, as t_loader says
	const u32 nv = 66;
	u8* one = p ? kat_raw_alloc(c, nv * stride) : NULL;
	u8* own[12];
	for (int k = 0; k < 12; k++)
		own[k] = p ? NULL : kat_raw_alloc(c, nv * bytes[k]);
	for (u32 i = 0; i < nv; i++)
	{
		const int cell = i / 6, corner = ORDER[i % 6];
		const float x0 = -1 + (cell % 4) * 0.5f, y0 = -1 + (cell / 4) * 0.5f;
		for (int k = 0; k < 12; k++)
		{
			writer w = { p ? one + i * stride + offset[k] : own[k] + i * bytes[k] };
			if (k == 0)
			{
				put(&w, F_F32, x0 + (CX[corner] + 1) * 0.25);
				put(&w, F_F32, y0 + (CY[corner] + 1) * 0.25);
				put(&w, F_F32, -0.5);
				put(&w, F_F32, 1.0);
				continue;
			}
			for (u32 j = 0; j < comps[k]; j++)
				put(&w, fmts[k], VALS[fmts[k]][(j + corner + k) % 4]);
		}
	}
	if (p)
		loader(0, one, 0xBA9876543210ull, 12, stride);
	else
		for (int k = 0; k < 12; k++)
			loader(k, own[k], k, 1, bytes[k]);
	for (int k = 1; k < 12; k++)
	{
		u64 perm = 0;
		u32 next = 2;
		for (int i = 1; i < 12; i++)
			perm |= (u64)(i == k ? 1 : next++) << (4 * i);
		attribs(12, fmts, comps, 0, perm);
		scale_for(fmts[k]);
		kat_draw_arrays(c, GPU_TRIANGLES, 6 * (k - 1), 6);
	}
}

// A colour loader with stride 0, so every vertex reads the same u8x4 colour
static void t_stride0(kat_ctx* c, int p)
{
	(void)p;
	kat_program(c, PROG_ATTR);
	scale_for(F_U8);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	u8* pos = kat_raw_alloc(c, 6 * 16);
	u8* col = kat_raw_alloc(c, 6 * 4);
	for (int i = 0; i < 6; i++)
	{
		writer w = { pos + i * 16 };
		put_pos(&w, ORDER[i]);
		w.p = col + i * 4;
		put_col(&w, F_U8, 4, i);
	}
	const u8 fmts[2] = { F_F32, F_U8 }, cs[2] = { 4, 4 };
	attribs(2, fmts, cs, 0, 0x10);
	loader(0, pos, 0x0, 1, 16);
	loader(1, col, 0x1, 1, 0);
	kat_draw_arrays(c, GPU_TRIANGLES, 0, 6);
}

// Indexed draws of a 3x3 grid of vertices, colours per vertex
enum { I_U8_LIST, I_U16_LIST, I_U16_STRIP, I_U8_FAN, I_U16_HIGH };
static void t_index(kat_ctx* c, int p)
{
	kat_program(c, PROG_ATTR);
	scale_for(F_U8);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	// With I_U16_HIGH the grid starts at vertex 300, beyond the reach of u8 indices
	const u32 base = p == I_U16_HIGH ? 300 : 0;
	u8* data = kat_raw_alloc(c, (base + 9) * 20);
	for (int i = 0; i < 9; i++)
	{
		writer w = { data + (base + i) * 20 };
		put(&w, F_F32, (i % 3) - 1.0);
		put(&w, F_F32, (i / 3) - 1.0);
		put(&w, F_F32, -0.5);
		put(&w, F_F32, 1.0);
		put(&w, F_U8, (i * 29) & 255);
		put(&w, F_U8, (i * 83) & 255);
		put(&w, F_U8, 255 - i * 28);
		put(&w, F_U8, 255);
	}
	const u8 fmts[2] = { F_F32, F_U8 }, cs[2] = { 4, 4 };
	attribs(2, fmts, cs, 0, 0x10);
	loader(0, data, 0x10, 2, 20);

	static const u8 list[] = { 0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4, 3, 4, 7, 3, 7, 6, 4, 5, 8 };
	static const u8 strip[] = { 0, 3, 1, 4, 2, 5 };
	static const u8 fan[] = { 4, 0, 1, 2, 5, 8, 7 };
	const u8* idx = p == I_U16_STRIP ? strip : p == I_U8_FAN ? fan : list;
	const u32 n = p == I_U16_STRIP ? sizeof(strip) : p == I_U8_FAN ? sizeof(fan) : sizeof(list);
	const bool wide = p == I_U16_LIST || p == I_U16_STRIP || p == I_U16_HIGH;
	// One byte in front of the indices, so that the index buffer offset is odd for u8
	u8* buf = kat_raw_alloc(c, 2 * n + 2);
	void* at = wide ? (void*)(buf + 2) : (void*)(buf + 1);
	for (u32 i = 0; i < n; i++)
	{
		if (wide)
			((u16*)at)[i] = idx[i] + base;
		else
			((u8*)at)[i] = idx[i];
	}
	const u32 prim = p == I_U16_STRIP ? GPU_TRIANGLE_STRIP : p == I_U8_FAN ? GPU_TRIANGLE_FAN : GPU_TRIANGLES;
	kat_draw_elements(c, prim, n, wide, at);
}

// A grid of 9 vertices (position and colour) in one loader or two, drawn as a list without indices or through indices.
// The position is f32x4, or s16 scaled by c4 in the vertex shader. A 4-byte padding entry goes before entry pad_at of
// loader 0. Each attribute is aligned to its component size and each stride rounded up to 4
typedef struct {
	const char* name;
	u8 pos_fmt, pos_comps, col_fmt, col_comps;
	bool two;
	s8 pad_at;
	bool tight; // the stride is the size of the entries, not rounded up to 4
} lcase;
static const lcase LCASES[] = {
	{ "f4_b4", F_F32, 4, F_U8, 4, false, -1 },
	{ "f4_b4.pad0", F_F32, 4, F_U8, 4, false, 0 },
	{ "f4_b4.pad1", F_F32, 4, F_U8, 4, false, 1 },
	{ "f4_b4.pad2", F_F32, 4, F_U8, 4, false, 2 },
	{ "f4_b3", F_F32, 4, F_U8, 3, false, -1 },
	{ "f4_b3.pad1", F_F32, 4, F_U8, 3, false, 1 },
	{ "f4_h3", F_F32, 4, F_S16, 3, false, -1 },
	{ "s4_b4", F_S16, 4, F_U8, 4, false, -1 },
	{ "s3_b4", F_S16, 3, F_U8, 4, false, -1 },
	{ "s3_b4.tight", F_S16, 3, F_U8, 4, false, -1, true },
	{ "s3_b4.pad0", F_S16, 3, F_U8, 4, false, 0 },
	{ "two.f4_b4", F_F32, 4, F_U8, 4, true, -1 },
	{ "two.f4_b4.pad1", F_F32, 4, F_U8, 4, true, 1 },
	{ "two.f4_b3", F_F32, 4, F_U8, 3, true, -1 },
	{ "two.s4_b4", F_S16, 4, F_U8, 4, true, -1 },
	{ "two.s3_b4", F_S16, 3, F_U8, 4, true, -1 },
	{ "two.s3_b3", F_S16, 3, F_U8, 3, true, -1 },
};
#define NLCASES (sizeof(LCASES) / sizeof(LCASES[0]))
enum { LD_ARRAYS, LD_U8_LIST, LD_U16_LIST, LD_U16_STRIP, LD_COUNT };
static const char* const LD_NAMES[LD_COUNT] = { "arrays", "u8_list", "u16_list", "u16_strip" };

// On hardware, a loader reads each vertex right after the one before. Its stride has to be the size of its
// entries, each at a multiple of its component size (4 for padding) and the total rounded up to the largest of
// those, as sizeof gives for a C struct. Any other stride reads wrong vertices or hangs, and so does an indexed draw
// from a loader whose first entry is padding
static void t_loader(kat_ctx* c, int p)
{
	const lcase* L = &LCASES[p / LD_COUNT];
	const int draw = p % LD_COUNT;
	kat_program(c, PROG_ATTR);
	scale_for(L->col_fmt);
	const bool s16 = L->pos_fmt == F_S16;
	kat_uniform_f(4, s16 ? 1 / 16.0f : 1, s16 ? 1 / 16.0f : 1, s16 ? 1 / 20.0f : 1, 1);
	// PROG_ATTR with the position scaled, every output written once
	static vsasm a;
	vs_init(&a);
	vs_op2(&a, OP_MUL, R(0), NULL, C(4), NULL, V(0), NULL);
	vs_mov(&a, O(0), NULL, R(0), NULL);
	vs_op2(&a, OP_MUL, R(1), NULL, C(0), NULL, V(1), NULL);
	vs_op2(&a, OP_ADD, O(1), NULL, C(1), NULL, R(1), NULL);
	for (int o = 2; o < 6; o++)
		vs_mov(&a, O(o), NULL, C(2), NULL);
	vs_simple(&a, OP_END);
	kat_vs_upload(&a);

	// Entries of each loader, 0 position, 1 colour and 2 padding, and the offsets of the two attributes
	u8 ent[2][3], nent[2] = { 0, 0 };
	ent[0][nent[0]++] = 0;
	if (L->two)
		ent[1][nent[1]++] = 1;
	else
		ent[0][nent[0]++] = 1;
	if (L->pad_at >= 0)
	{
		memmove(&ent[0][L->pad_at + 1], &ent[0][L->pad_at], nent[0] - L->pad_at);
		ent[0][L->pad_at] = 2;
		nent[0]++;
	}
	const u8 fmt[2] = { L->pos_fmt, L->col_fmt }, comps[2] = { L->pos_comps, L->col_comps };
	u32 offset[2], stride[2], loader_of[2];
	u64 codes[2] = { 0, 0 };
	const u32 nb = L->two ? 2 : 1;
	for (u32 b = 0; b < nb; b++)
	{
		u32 off = 0;
		for (u32 j = 0; j < nent[b]; j++)
		{
			const u32 e = ent[b][j];
			if (e == 2)
			{
				codes[b] |= (u64)0xC << (4 * j);
				off += 4;
				continue;
			}
			off = (off + fsize[fmt[e]] - 1) / fsize[fmt[e]] * fsize[fmt[e]];
			offset[e] = off;
			loader_of[e] = b;
			off += fsize[fmt[e]] * comps[e];
			codes[b] |= (u64)e << (4 * j);
		}
		stride[b] = L->tight ? off : (off + 3) & ~3u;
	}

	static const u8 list[] = { 0, 1, 4, 0, 4, 3, 1, 2, 5, 1, 5, 4, 3, 4, 7, 3, 7, 6, 4, 5, 8 };
	static const u8 strip[] = { 0, 3, 1, 4, 2, 5 };
	const u32 nv = draw == LD_ARRAYS ? sizeof(list) : 9;
	u8* data[2];
	for (u32 b = 0; b < nb; b++)
	{
		data[b] = kat_raw_alloc(c, nv * stride[b]);
		memset(data[b], 0xA5, nv * stride[b]);
	}
	for (u32 v = 0; v < nv; v++)
	{
		const int i = draw == LD_ARRAYS ? list[v] : (int)v;
		const double x = (i % 3) - 1.0, y = (i / 3) - 1.0;
		writer w = { data[loader_of[0]] + v * stride[loader_of[0]] + offset[0] };
		const double pos[4] = { s16 ? 16 * x : x, s16 ? 16 * y : y, s16 ? -10 : -0.5, 1 };
		for (u32 j = 0; j < comps[0]; j++)
			put(&w, fmt[0], pos[j]);
		w.p = data[loader_of[1]] + v * stride[loader_of[1]] + offset[1];
		put_col(&w, fmt[1], comps[1], i % 4);
	}
	attribs(2, fmt, comps, 0, 0x10);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	for (u32 b = 0; b < nb; b++)
		loader(b, data[b], codes[b], nent[b], stride[b]);
	if (draw == LD_ARRAYS)
	{
		kat_draw_arrays(c, GPU_TRIANGLES, 0, nv);
		return;
	}
	const bool wide = draw != LD_U8_LIST;
	const u8* idx = draw == LD_U16_STRIP ? strip : list;
	const u32 n = draw == LD_U16_STRIP ? sizeof(strip) : sizeof(list);
	u8* buf = kat_raw_alloc(c, 2 * n);
	for (u32 i = 0; i < n; i++)
	{
		if (wide)
			((u16*)buf)[i] = idx[i];
		else
			buf[i] = idx[i];
	}
	kat_draw_elements(c, draw == LD_U16_STRIP ? GPU_TRIANGLE_STRIP : GPU_TRIANGLES, n, wide, buf);
}

// Draw kinds of vinput.mix, two quads in one list, the second drawn right after the first
enum { MK_LIST, MK_STRIP, MK_FAN, MK_ILIST8, MK_ILIST16, MK_ISTRIP16, MK_IFAN16 };
static const char* const MK_NAMES[] = { "list", "strip", "fan", "ilist8", "ilist16", "istrip16", "ifan16" };

static void mix_quad(kat_ctx* c, int kind, float x0, float x1, const float col[4])
{
	static const u8 orders[3][6] = { { 0, 1, 2, 0, 2, 3 }, { 0, 1, 3, 2 }, { 0, 1, 2, 3 } };
	const float xs[4] = { x0, x1, x1, x0 }, ys[4] = { -0.75f, -0.75f, 0.75f, 0.75f };
	const bool indexed = kind >= MK_ILIST8;
	const u32 n = kind == MK_LIST || kind == MK_ILIST8 || kind == MK_ILIST16 ? 6 : 4;
	const u8* ord = orders[kind == MK_STRIP || kind == MK_ISTRIP16 ? 1 : kind == MK_FAN || kind == MK_IFAN16 ? 2 : 0];
	u32 first;
	const u32 nv = indexed ? 4 : n;
	kat_vtx* v = kat_vtx_alloc(c, nv, &first);
	for (u32 i = 0; i < nv; i++)
	{
		const int k = indexed ? (int)i : ord[i];
		memset(&v[i], 0, sizeof(v[i]));
		v[i].pos[0] = xs[k];
		v[i].pos[1] = ys[k];
		v[i].pos[2] = -0.5f;
		v[i].pos[3] = 1;
		memcpy(v[i].col, col, sizeof(v[i].col));
		v[i].quat[3] = 1;
		v[i].view[2] = 1;
	}
	if (!indexed)
	{
		static const u32 prims[3] = { GPU_TRIANGLES, GPU_TRIANGLE_STRIP, GPU_TRIANGLE_FAN };
		kat_draw_arrays(c, prims[kind], first, n);
		return;
	}
	const bool wide = kind != MK_ILIST8;
	u8* idx = kat_raw_alloc(c, 2 * n);
	for (u32 i = 0; i < n; i++)
	{
		if (wide)
			((u16*)idx)[i] = first + ord[i];
		else
			idx[i] = first + ord[i];
	}
	kat_draw_elements(c, kind == MK_ISTRIP16 ? GPU_TRIANGLE_STRIP : kind == MK_IFAN16 ? GPU_TRIANGLE_FAN : GPU_TRIANGLES,
	                  n, wide, idx);
}

// p has the first kind, the second kind << 4 and the number of register writes between the draws << 8
static void t_mix(kat_ctx* c, int p)
{
	kat_program(c, PROG_PASS);
	kat_std_attribs();
	kat_tex_units(0, false, false, 0);
	kat_tev_replace(SRC_PRIMARY);
	static const float red[4] = { 0.9f, 0.2f, 0.1f, 1 }, blue[4] = { 0.1f, 0.3f, 0.9f, 1 };
	mix_quad(c, p & 0xF, -0.75f, -0.0625f, red);
	// Writes that change nothing, to space out the second draw
	for (int i = 0; i < p >> 8; i++)
		reg(REG_FLAT_SHADING, 0);
	mix_quad(c, (p >> 4) & 0xF, 0.0625f, 0.75f, blue);
}

static void t_immediate(kat_ctx* c, int strip)
{
	kat_program(c, PROG_ATTR);
	scale_for(F_F32);
	const u8 fmts[2] = { F_F32, F_F32 }, cs[2] = { 4, 4 };
	attribs(2, fmts, cs, 0, 0x10);
	static const int strip_order[4] = { 0, 1, 3, 2 };
	const int n = strip ? 4 : 6;
	regm(GPUREG_PRIMITIVE_CONFIG, 2, strip ? GPU_TRIANGLE_STRIP : GPU_TRIANGLES);
	reg(GPUREG_RESTART_PRIMITIVE, 1);
	reg(GPUREG_INDEXBUFFER_CONFIG, 0x80000000);
	regm(GPUREG_GEOSTAGE_CONFIG2, 1, 1);
	regm(GPUREG_START_DRAW_FUNC0, 1, 0);
	reg(GPUREG_FIXEDATTRIB_INDEX, 0xF);
	for (int i = 0; i < n; i++)
	{
		const int k = strip ? strip_order[i] : ORDER[i];
		send_f24x4(CX[k], CY[k], -0.5f, 1.0f);
		send_f24x4(VALS[F_F32][k % 4], VALS[F_F32][(k + 1) % 4], VALS[F_F32][(k + 2) % 4], 1.0f);
	}
	regm(GPUREG_START_DRAW_FUNC0, 1, 1);
	regm(GPUREG_GEOSTAGE_CONFIG2, 1, 0);
	reg(GPUREG_VTX_FUNC, 1);
}

// The post-transform vertex cache seen through flat shading, with an indexed list over a 5x5 grid of vertices of a
// colour each. A flat triangle takes the colour of the vertex shaded last, and a cache hit is not shaded. p 0 the cells
// row by row (most vertices hit), 1 the cells in a scattered order with rotated vertex orders (hits on earlier
// vertices, which tell the replacement order)
static void t_vertex_cache(kat_ctx* c, int p)
{
	reg(REG_FLAT_SHADING, 1);
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 25, &first);
	for (int i = 0; i < 25; i++)
	{
		const float col[4] = { (i % 5) / 4.0f, (i / 5) / 4.0f, ((i * 3) % 5) / 4.0f, 1.0f };
		memset(&v[i], 0, sizeof(v[i]));
		const float pos[4] = { -1 + 0.5f * (i % 5), -1 + 0.5f * (i / 5), -0.5f, 1.0f };
		memcpy(v[i].pos, pos, sizeof(pos));
		memcpy(v[i].col, col, sizeof(col));
		v[i].tc0[3] = 1.0f;
		v[i].quat[3] = 1.0f;
	}
	u16* idx = kat_raw_alloc(c, 32 * 3 * 2);
	for (int k = 0; k < 16; k++)
	{
		const int cell = p ? (k * 7) % 16 : k;
		const int a = (cell / 4) * 5 + cell % 4;
		const int tri[2][3] = { { a, a + 1, a + 6 }, { a + 6, a + 5, a } };
		const int rot = p ? k % 3 : 0;
		for (int t = 0; t < 2; t++)
			for (int j = 0; j < 3; j++)
				idx[k * 6 + t * 3 + j] = first + tri[t][(j + rot) % 3];
	}
	kat_draw_elements(c, GPU_TRIANGLES, 96, true, idx);
}

// Eight triangles, each green when its last vertex A is still in the vertex cache and red when it is shaded again. A
// cell is { before, between }. between is the number of other vertices used since A's last use. With before > 0, A was
// used once more, and that many others came between the two uses, so a cache that replaces the oldest entry has lost it
// sooner than one that replaces the least recently used
static void cache_probe(kat_ctx* c, const u8 (*cells)[2])
{
	reg(REG_FLAT_SHADING, 1);
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 8 * 20, &first);
	memset(v, 0, 8 * 20 * sizeof(*v));
	u16* idx = kat_raw_alloc(c, 8 * 24 * 2);
	int n = 0;
	for (int k = 0; k < 8; k++)
	{
		const int before = cells[k][0], between = cells[k][1];
		const float x0 = -1 + 0.5f * (k % 4), y0 = k < 4 ? 0 : -1;
		// The fillers share a point, so the triangles made of them draw nothing
		kat_vtx* cell = &v[k * 20];
		for (int i = 0; i < 20; i++)
		{
			const float pos[4] = { x0, y0, -0.5f, 1 }, blue[4] = { 0.2f, 0.3f, 1, 1 };
			memcpy(cell[i].pos, pos, sizeof(pos));
			memcpy(cell[i].col, blue, sizeof(blue));
			cell[i].quat[3] = 1;
		}
		static const float red[4] = { 1, 0.2f, 0.1f, 1 }, green[4] = { 0.1f, 0.8f, 0.2f, 1 };
		cell[0].pos[1] = y0 + 0.9375f;
		memcpy(cell[0].col, red, sizeof(red));
		cell[1].pos[0] = x0 + 0.4375f;
		memcpy(cell[1].col, green, sizeof(green));
		const int used = 1 + (before ? before + 1 : 0) + between + 1, base = first + k * 20;
		int next = 2;
		for (int i = 0; i < (3 - used % 3) % 3; i++)
			idx[n++] = base + next++;
		idx[n++] = base;
		if (before)
		{
			for (int i = 0; i < before; i++)
				idx[n++] = base + next++;
			idx[n++] = base;
		}
		for (int i = 0; i < between - 1; i++)
			idx[n++] = base + next++;
		idx[n++] = base + 1;
		idx[n++] = base;
	}
	kat_draw_elements(c, GPU_TRIANGLES, n, true, idx);
}

// p 0 2 to 9 vertices since A, so a cache of n entries gives n - 2 green triangles in reading order. 1 the
// replacement order. From 2 on as 0 with POST_VERTEX_CACHE_NUM written, 7 its low byte alone
static void t_cache_size(kat_ctx* c, int p)
{
	static const u8 size[8][2] = { { 0, 2 }, { 0, 3 }, { 0, 4 }, { 0, 5 }, { 0, 6 }, { 0, 7 }, { 0, 8 }, { 0, 9 } };
	static const u8 order[8][2] = { { 1, 2 }, { 1, 3 }, { 1, 4 }, { 1, 5 }, { 2, 2 }, { 2, 3 }, { 2, 4 }, { 2, 5 } };
	static const u32 nums[5] = { 0, 1, 2, 4, 8 };
	if (p == 7)
		regm(GPUREG_POST_VERTEX_CACHE_NUM, 1, 8);
	else if (p >= 2)
		reg(GPUREG_POST_VERTEX_CACHE_NUM, nums[p - 2]);
	cache_probe(c, p == 1 ? order : size);
}

// Attribute counts past the twelve that have a format. The position and the colour come from a loader, the
// attributes 2-11 are fixed and zero, the rest are undefined and unused by the shader
static void t_attr_count(kat_ctx* c, int n)
{
	kat_program(c, PROG_ATTR);
	scale_for(F_U8);
	no_loaders();
	reg(GPUREG_ATTRIBBUFFERS_LOC, 0x18000000 >> 3);
	const u8 fmts[2] = { F_F32, F_U8 }, cs[2] = { 4, 4 };
	u8* data = kat_raw_alloc(c, 6 * 20);
	for (int i = 0; i < 6; i++)
	{
		writer w = { data + i * 20 };
		put_pos(&w, ORDER[i]);
		put_col(&w, F_U8, 4, ORDER[i]);
	}
	attribs(2, fmts, cs, 0, 0xFEDCBA9876543210ull);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_HIGH, (0xFFCu << 16) | ((u32)(n - 1) << 28));
	regm(GPUREG_VSH_INPUTBUFFER_CONFIG, 0xB, 0xA0000000 | (n - 1));
	reg(GPUREG_VSH_NUM_ATTR, n - 1);
	loader(0, data, 0x10, 2, 20);
	for (u32 i = 2; i < 12; i++)
		fixed_attr(i, 0, 0, 0, 0);
	kat_draw_arrays(c, GPU_TRIANGLES, 0, 6);
}

static void t_fixed_mode(kat_ctx* c, int p)
{
	fixed_mode = p;
	t_layout(c, L_FIXED);
	fixed_mode = 0;
}

void kat_register_vinput(void)
{
	char id[KAT_ID_LEN];
	// Attribute 0 is the f32x4 position and attribute 1 the colour unless a line says otherwise
	static const char* fname[4] = { "s8", "u8", "s16", "f32" };
	for (u32 f = 0; f < 4; f++)
		for (u32 n = 1; n <= 4; n++)
		{
			snprintf(id, sizeof(id), "vinput.format.%s.%lu", fname[f], (unsigned long)n);
			kat_add(id, t_format, f | ((n - 1) << 2));
		}
	kat_add("vinput.layout.align", t_layout, L_ALIGN);
	kat_add("vinput.layout.padding", t_layout, L_PADDING);
	kat_add("vinput.layout.two_buffers", t_layout, L_TWO_BUFFERS);
	kat_add("vinput.layout.permutation", t_layout, L_PERMUTATION);
	kat_add("vinput.layout.fixed", t_layout, L_FIXED);
	for (int i = 12; i < 15; i++)
	{
		snprintf(id, sizeof(id), "vinput.layout.fixed_index%d", i);
		kat_add(id, t_fixed_mode, i);
	}
	kat_add("vinput.layout.vertex_offset", t_layout, L_OFFSET);
	for (int i = 13; i <= 16; i++)
	{
		snprintf(id, sizeof(id), "vinput.layout.count%d", i);
		kat_add(id, t_attr_count, i);
	}
	kat_add("vinput.layout.stride0", t_stride0, 0);
	kat_add("vinput.layout.twelve_loaders", t_twelve, 0);
	kat_add("vinput.layout.twelve_in_one", t_twelve, 1);
	for (int k = 0; k < GAP_COUNT; k++)
		for (int v = 0; v < GV_COUNT; v++)
		{
			// The u8 and offset cases read colour bytes as a NaN position except with codes, which hangs the GPU
			if ((k == GAP_U8 || k == GAP_OFFSET) && v != GV_CODES)
				continue;
			snprintf(id, sizeof(id), "vinput.gap.%s.%s", GAP_NAMES[k], GV_NAMES[v]);
			kat_add(id, t_gap, k * GV_COUNT + v);
		}
	kat_add("vinput.index.u8_list", t_index, I_U8_LIST);
	kat_add("vinput.index.u16_list", t_index, I_U16_LIST);
	kat_add("vinput.index.u16_strip", t_index, I_U16_STRIP);
	kat_add("vinput.index.u8_fan", t_index, I_U8_FAN);
	kat_add("vinput.index.u16_high", t_index, I_U16_HIGH);
	for (u32 k = 0; k < NLCASES; k++)
		for (int d = 0; d < LD_COUNT; d++)
		{
			if (LCASES[k].tight && d != LD_ARRAYS && d != LD_U16_LIST)
				continue;
			snprintf(id, sizeof(id), "vinput.loader.%s.%s", LCASES[k].name, LD_NAMES[d]);
			kat_add(id, t_loader, k * LD_COUNT + d);
		}
	static const u8 mix_pairs[][2] = {
		{ MK_LIST, MK_LIST }, { MK_LIST, MK_ILIST8 }, { MK_LIST, MK_ILIST16 }, { MK_LIST, MK_ISTRIP16 },
		{ MK_LIST, MK_IFAN16 }, { MK_STRIP, MK_ILIST16 }, { MK_STRIP, MK_ISTRIP16 }, { MK_STRIP, MK_IFAN16 },
		{ MK_FAN, MK_ILIST16 }, { MK_FAN, MK_ISTRIP16 }, { MK_FAN, MK_IFAN16 }, { MK_ILIST16, MK_ILIST16 },
		{ MK_ISTRIP16, MK_ILIST16 }, { MK_ILIST16, MK_LIST },
	};
	// On hardware, an indexed draw less than 3 writes after an array one goes wrong. It draws a wrong image, hangs,
	// or draws right and a later indexed draw hangs, by its kind, the gap and the number of draws before it.
	// 3 are enough for these quads but not with any state, the stress mode found a hang with 4
	static const u16 mix_gaps_list[] = { 1, 2, 3, 4, 16, 64, 256, 0 }, mix_gaps_other[] = { 1, 2, 3, 4, 16, 64, 0 },
	                 mix_gaps_strip[] = { 1, 2, 3, 4, 0 };
	for (u32 i = 0; i < sizeof(mix_pairs) / sizeof(mix_pairs[0]); i++)
	{
		const int a = mix_pairs[i][0], b = mix_pairs[i][1];
		const bool hazard = a <= MK_FAN && b >= MK_ILIST8;
		snprintf(id, sizeof(id), "vinput.mix.%s_%s.gap0", MK_NAMES[a], MK_NAMES[b]);
		kat_add(id, t_mix, a | b << 4);
		if (!hazard || b == MK_ILIST8)
			continue;
		const u16* gap = b != MK_ILIST16 ? mix_gaps_strip : a == MK_LIST ? mix_gaps_list : mix_gaps_other;
		for (; *gap; gap++)
		{
			snprintf(id, sizeof(id), "vinput.mix.%s_%s.gap%u", MK_NAMES[a], MK_NAMES[b], *gap);
			kat_add(id, t_mix, a | b << 4 | *gap << 8);
		}
	}
	static const char* cache[10] = { "rows", "scattered", "size", "replacement", "num_0", "num_1", "num_2", "num_4",
		                             "num_8", "num_8_low" };
	for (int i = 0; i < 10; i++)
	{
		snprintf(id, sizeof(id), "vinput.vertex_cache.%s", cache[i]);
		kat_add(id, i < 2 ? t_vertex_cache : t_cache_size, i < 2 ? i : i - 2);
	}
	kat_add("vinput.immediate.list", t_immediate, 0);
	kat_add("vinput.immediate.strip", t_immediate, 1);
}
