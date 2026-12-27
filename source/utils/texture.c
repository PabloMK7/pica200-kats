// Texture memory, with allocation, shape and pattern fills in the PICA's tiled layout, and binding
#include <string.h>
#include "kat.h"

u8* kat_tex_pool_alloc(kat_ctx* c, u32 bytes);

u32 kat_rand(u32* state)
{
	// xorshift32
	u32 x = *state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return *state = x;
}

u32 kat_tex_bits(u32 fmt)
{
	static const u8 bits[TEX_FORMATS] = { 32, 24, 16, 16, 16, 16, 16, 8, 8, 8, 4, 4, 4, 8 };
	return bits[fmt];
}

static u32 level_bytes(const kat_tex* t, u32 level)
{
	return (t->w >> level) * (t->h >> level) * kat_tex_bits(t->fmt) / 8;
}

u8* kat_tex_level(const kat_tex* t, u32 level)
{
	u8* p = t->data;
	for (u32 i = 0; i < level; i++)
		p += level_bytes(t, i);
	return p;
}

void kat_tex_alloc(kat_ctx* c, kat_tex* t, u32 fmt, u32 w, u32 h, u32 levels)
{
	t->fmt = fmt;
	t->w = w;
	t->h = h;
	t->levels = levels;
	t->bytes = 0;
	for (u32 i = 0; i < levels; i++)
		t->bytes += (w >> i) * (h >> i) * kat_tex_bits(fmt) / 8;
	t->data = kat_tex_pool_alloc(c, t->bytes);
	memset(t->data, 0, t->bytes);
}

static u32 morton(u32 x, u32 y)
{
	u32 m = 0;
	for (int i = 0; i < 3; i++)
		m |= ((x >> i) & 1) << (2 * i) | ((y >> i) & 1) << (2 * i + 1);
	return m;
}

// 8x8 shapes, row 0 at the top of memory (the top of the image), bit 7 on the left. Most are asymmetric so that
// a flip or a wrong wrap mode shows
static const u8 shapes[16][8] = {
	{ 0x00, 0x3C, 0x7E, 0x7E, 0x7E, 0x7E, 0x3C, 0x00 }, // disc
	{ 0x00, 0x3C, 0x66, 0x42, 0x42, 0x66, 0x3C, 0x00 }, // ring
	{ 0x00, 0x18, 0x18, 0x7E, 0x7E, 0x18, 0x18, 0x00 }, // plus
	{ 0x00, 0x66, 0x7E, 0x3C, 0x3C, 0x7E, 0x66, 0x00 }, // cross
	{ 0x00, 0x40, 0x60, 0x70, 0x78, 0x7C, 0x7E, 0x00 }, // right triangle
	{ 0x00, 0x08, 0x0C, 0x7E, 0x7E, 0x0C, 0x08, 0x00 }, // arrow
	{ 0x00, 0x7E, 0x60, 0x7C, 0x60, 0x60, 0x60, 0x00 }, // F
	{ 0x00, 0x18, 0x3C, 0x7E, 0x7E, 0x3C, 0x18, 0x00 }, // diamond
	{ 0x00, 0x66, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00 }, // heart
	{ 0x00, 0x18, 0x18, 0x3C, 0x3C, 0x7E, 0x7E, 0x00 }, // triangle
	{ 0x00, 0x70, 0x70, 0x70, 0x00, 0x0E, 0x0E, 0x00 }, // two squares
	{ 0xCC, 0xCC, 0x33, 0x33, 0xCC, 0xCC, 0x33, 0x33 }, // checker
	{ 0x00, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x7E, 0x00 }, // L
	{ 0x00, 0x7E, 0x7E, 0x18, 0x18, 0x18, 0x18, 0x00 }, // T
	{ 0x00, 0x3C, 0x7E, 0x60, 0x60, 0x7E, 0x3C, 0x00 }, // C
	{ 0x01, 0x03, 0x07, 0x0F, 0x1F, 0x3F, 0x7F, 0xFF }, // half
};

enum { CLS_BG, CLS_HALO, CLS_BORDER, CLS_INSIDE };

static bool shape_bit(u32 shape, int x, int y)
{
	return x >= 0 && x < 8 && y >= 0 && y < 8 && (shapes[shape][y] >> (7 - x)) & 1;
}

// Inside, border (inside next to the outside), halo (outside next to the inside) and background
static u32 shape_class(u32 shape, int x, int y)
{
	const int n = shape_bit(shape, x - 1, y) + shape_bit(shape, x + 1, y) + shape_bit(shape, x, y - 1) +
	              shape_bit(shape, x, y + 1);
	if (shape_bit(shape, x, y))
		return n == 4 ? CLS_INSIDE : CLS_BORDER;
	return n ? CLS_HALO : CLS_BG;
}

// The top bit (high) and the next one (next) of every channel of a raw texel. A background with the high bits of
// the shape inverted and the next bits equal differs from it by more than a quarter of every channel
static void channel_bits(u32 fmt, u32* high, u32* next)
{
	static const u32 h[TEX_FORMATS] = { 0x80808080, 0x808080, 0x8421, 0x8410, 0x8888, 0x8080, 0x8080,
		                                0x80,       0x80,     0x88,   0x8,    0x8,    0,      0x8 };
	static const u32 n[TEX_FORMATS] = { 0x40404040, 0x404040, 0x4210, 0x4208, 0x4444, 0x4040, 0x4040,
		                                0x40,       0x40,     0x44,   0x4,    0x4,    0,      0x4 };
	*high = h[fmt];
	*next = n[fmt];
}

// Raw values of the four classes. Random bits, with the high and next bits of the shape (inside and border) and
// of the background (halo and background)
static void class_values(u32* state, u32 bits, u32 high, u32 next, u32 out[4])
{
	const u32 all = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1, top = high | next;
	const u32 fg = kat_rand(state) & all;
	const u32 bg = (fg & next) | (~fg & high);
	out[CLS_INSIDE] = fg;
	out[CLS_BORDER] = (fg & top) | (kat_rand(state) & all & ~top);
	out[CLS_HALO] = bg | (kat_rand(state) & all & ~top);
	out[CLS_BG] = bg | (kat_rand(state) & all & ~top);
}

// ETC1 colour block of a 4x4 subtile, around the tile's 5-bit colour rgb5 (0xRRGGBB, a byte each). Random
// differential and flip bits, indices from the classes (inside +large, border +small, halo -small, background
// -large), texel bit 4x + y. One block in four has random tables and deltas (or low bits of the second colour),
// the others the four widest tables and the same colour in both halves so that the shape stays visible
static void etc1_block(u32* state, u32 rgb5, const u8 cls[4][4], u8* out)
{
	u32 lo = 0;
	for (u32 x = 0; x < 4; x++)
		for (u32 y = 0; y < 4; y++)
		{
			const u32 c = cls[y][x], bit = 4 * x + y;
			lo |= (u32)(c == CLS_INSIDE || c == CLS_BG) << bit;
			lo |= (u32)(c == CLS_HALO || c == CLS_BG) << (bit + 16);
		}
	const u32 r = kat_rand(state);
	const bool varied = !((r >> 17) & 3);
	const u32 table1 = varied ? (r >> 2) & 7 : 4 + ((r >> 2) & 3), table2 = table1 ^ ((r >> 5) & 1);
	u32 hi = (r & 3) | (table2 << 2) | (table1 << 5);
	for (u32 ch = 0; ch < 3; ch++)
	{
		const u32 c5 = (rgb5 >> (8 * ch)) & 0x1F, low = varied ? (r >> (8 + 3 * ch)) & 7 : 0;
		// A channel is 8 bits from bit 8 (blue) to bit 24 (red)
		hi |= (r & 2 ? (c5 << 3) | low : ((c5 >> 1) << 4) | ((c5 >> 1) ^ (low & 3))) << (8 + 8 * ch);
	}
	memcpy(out, &lo, 4);
	memcpy(out + 4, &hi, 4);
}

void kat_tex_shapes(kat_tex* t, u32 seed)
{
	u32 state = (seed + 1) * 0x9E3779B1u;
	if (!state)
		state = 1;
	const bool etc = t->fmt == TEX_ETC1 || t->fmt == TEX_ETC1A4;
	const u32 bits = kat_tex_bits(t->fmt);
	u32 high, next;
	channel_bits(etc ? TEX_A4 : t->fmt, &high, &next);
	for (u32 level = 0; level < t->levels; level++)
	{
		const u32 w = t->w >> level, h = t->h >> level;
		u8* base = kat_tex_level(t, level);
		if (etc && (w < 4 || h < 4))
		{
			for (u32 i = 0; i < w * h * bits / 8; i++)
				base[i] = kat_rand(&state) >> 24;
			continue;
		}
		// A level smaller than a tile shows the whole shape, scaled down
		const u32 tw = w < 8 ? w : 8, th = h < 8 ? h : 8;
		for (u32 ty = 0; ty < h; ty += 8)
			for (u32 tx = 0; tx < w; tx += 8)
			{
				const u32 shape = kat_rand(&state) & 15;
				u8 cls[8][8];
				for (u32 y = 0; y < th; y++)
					for (u32 x = 0; x < tw; x++)
						cls[y][x] = shape_class(shape, x * 8 / tw, y * 8 / th);
				u32 v[4];
				class_values(&state, etc ? 4 : bits, high, next, v);
				const u32 tile = (ty / 8) * (w / 8) + tx / 8;
				if (etc)
				{
					const u32 rgb5 = kat_rand(&state) & 0x1F1F1F;
					const u32 block = t->fmt == TEX_ETC1A4 ? 16 : 8;
					for (u32 sy = 0; sy < th; sy += 4)
					{
						for (u32 sx = 0; sx < tw; sx += 4)
						{
							u8* out = base + (tile * 4 + sx / 4 + 2 * (sy / 4)) * block;
							u8 c4[4][4];
							u32 alpha[2] = { 0, 0 };
							for (u32 y = 0; y < 4; y++)
								for (u32 x = 0; x < 4; x++)
								{
									c4[y][x] = cls[sy + y][sx + x];
									const u32 bit = 4 * (4 * x + y);
									alpha[bit / 32] |= v[c4[y][x]] << (bit % 32);
								}
							if (block == 16)
							{
								memcpy(out, alpha, 8);
								out += 8;
							}
							etc1_block(&state, rgb5, c4, out);
						}
					}
					continue;
				}
				for (u32 y = 0; y < th; y++)
					for (u32 x = 0; x < tw; x++)
					{
						const u32 i = tile * 64 + morton(x, y), raw = v[cls[y][x]];
						if (bits == 4)
						{
							u8* q = base + i / 2;
							*q = i & 1 ? (*q & 0x0F) | (raw << 4) : (*q & 0xF0) | raw;
							continue;
						}
						u8* p = base + i * bits / 8;
						for (u32 b = 0; b < bits / 8; b++)
							p[b] = raw >> (8 * b);
					}
			}
	}
}

static u32 lum(u32 rgba)
{
	return ((rgba >> 24) * 2 + ((rgba >> 16) & 0xFF) * 5 + ((rgba >> 8) & 0xFF)) / 8;
}

void kat_tex_pattern(kat_tex* t, kat_texel_fn fn, void* user)
{
	for (u32 level = 0; level < t->levels; level++)
	{
		const u32 w = t->w >> level, h = t->h >> level;
		u8* base = kat_tex_level(t, level);
		for (u32 tt = 0; tt < h; tt++)
			for (u32 s = 0; s < w; s++)
			{
				const u32 y = h - 1 - tt;
				const u32 i = ((y >> 3) * (w >> 3) + (s >> 3)) * 64 + morton(s & 7, y & 7);
				const u32 c = fn(s, tt, level, user);
				const u32 r = c >> 24, g = (c >> 16) & 0xFF, b = (c >> 8) & 0xFF, a = c & 0xFF;
				u8* p = base + i * kat_tex_bits(t->fmt) / 8;
				u32 v16 = 0;
				switch (t->fmt)
				{
				case TEX_RGBA8:
					p[0] = a, p[1] = b, p[2] = g, p[3] = r;
					break;
				case TEX_RGB8:
					p[0] = b, p[1] = g, p[2] = r;
					break;
				case TEX_RGB5A1:
					v16 = ((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >> 7);
					break;
				case TEX_RGB565:
					v16 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
					break;
				case TEX_RGBA4:
					v16 = ((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4);
					break;
				case TEX_LA8:
					p[0] = a, p[1] = lum(c);
					break;
				case TEX_HILO8:
					p[0] = g, p[1] = r;
					break;
				case TEX_L8:
					p[0] = lum(c);
					break;
				case TEX_A8:
					p[0] = a;
					break;
				case TEX_LA4:
					p[0] = ((lum(c) >> 4) << 4) | (a >> 4);
					break;
				case TEX_L4:
				case TEX_A4:
				{
					const u32 v = (t->fmt == TEX_L4 ? lum(c) : a) >> 4;
					u8* q = base + i / 2;
					*q = i & 1 ? (*q & 0x0F) | (v << 4) : (*q & 0xF0) | v;
					break;
				}
				default:
					break;
				}
				if (t->fmt >= TEX_RGB5A1 && t->fmt <= TEX_RGBA4)
					p[0] = v16, p[1] = v16 >> 8;
			}
	}
}

static const u32 unit_base[3] = { GPUREG_TEXUNIT0_BORDER_COLOR, GPUREG_TEXUNIT1_BORDER_COLOR,
                                  GPUREG_TEXUNIT2_BORDER_COLOR };
static const u32 unit_type[3] = { GPUREG_TEXUNIT0_TYPE, GPUREG_TEXUNIT1_TYPE, GPUREG_TEXUNIT2_TYPE };

void kat_tex_bind(u32 unit, const kat_tex* t, u32 param, u32 border, u32 lod)
{
	if (t->fmt == TEX_ETC1)
		param |= GPU_TEXTURE_ETC1_PARAM;
	const u32 r = unit_base[unit];
	reg(r + 0, border);
	reg(r + 1, t->h | (t->w << 16));
	reg(r + 2, param);
	reg(r + 3, lod | ((t->levels - 1) << 16));
	reg(r + 4, gpu_pa(t->data) >> 3);
	reg(unit_type[unit], t->fmt);
}

void kat_tex_bind_cube(const kat_tex faces[6], u32 param, u32 border, u32 lod)
{
	kat_tex_bind(0, &faces[0], param, border, lod);
	for (int i = 1; i < 6; i++)
		reg(GPUREG_TEXUNIT0_ADDR2 + i - 1, (gpu_pa(faces[i].data) >> 3) & 0x3FFFFF);
}

void kat_tex_units(u32 units, bool tex2_coord1, bool proctex, u32 proctex_coord)
{
	const u32 v = units | (proctex_coord << 8) | ((u32)proctex << 10) | BIT(12) | ((u32)tex2_coord1 << 13);
	regm(GPUREG_TEXUNIT_CONFIG, 0xB, v);
	regm(GPUREG_TEXUNIT_CONFIG, 0x4, BIT(16));
}
