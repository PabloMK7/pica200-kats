// Pixel decoding of colour and depth buffers, and the tolerance comparison.
#include "kat.h"

u32 kat_bpp(u32 kind, u32 format)
{
	if (kind != KAT_BUF_DEPTH)
		return format == KAT_RGBA8 ? 4 : format == KAT_RGB8 ? 3 : 2;
	return format == KAT_D16 ? 2 : format == KAT_D24 ? 3 : 4;
}

// Offset in pixels of (x, y) in a buffer of 8x8 tiles, y counted in memory rows
u32 kat_tile_offset(u32 x, u32 y, u32 w)
{
	u32 m = 0;
	for (int i = 0; i < 3; i++)
		m |= ((x >> i) & 1) << (2 * i) | ((y >> i) & 1) << (2 * i + 1);
	return ((y >> 3) * (w >> 3) + (x >> 3)) * 64 + m;
}

int kat_channels(u32 kind, u32 format, const u8* data, u32 index, u32 out[4])
{
	const u8* p = data + index * kat_bpp(kind, format);
	const u32 v16 = p[0] | (p[1] << 8);
	if (kind == KAT_BUF_PAIRS)
	{
		out[0] = (p[3] << 8) | p[2];
		out[1] = (p[1] << 8) | p[0];
		return 2;
	}
	if (kind == KAT_BUF_SHADOW)
	{
		out[0] = (p[0] << 8) | p[1];
		out[1] = p[3] * 32;
		return 2;
	}
	if (kind == KAT_BUF_BE16)
	{
		out[0] = (p[0] << 8) | p[1];
		out[1] = (p[2] << 8) | p[3];
		return 2;
	}
	if (kind == KAT_BUF_DEPTH)
	{
		switch (format)
		{
		case KAT_D16:
			out[0] = v16;
			return 1;
		case KAT_D24:
			out[0] = v16 | (p[2] << 16);
			return 1;
		default:
			out[0] = v16 | (p[2] << 16);
			out[1] = p[3];
			return 2;
		}
	}
	switch (format)
	{
	case KAT_RGBA8:
		out[0] = p[3], out[1] = p[2], out[2] = p[1], out[3] = p[0];
		return 4;
	case KAT_RGB8:
		out[0] = p[2], out[1] = p[1], out[2] = p[0];
		return 3;
	case KAT_RGB5A1:
		out[0] = v16 >> 11, out[1] = (v16 >> 6) & 31, out[2] = (v16 >> 1) & 31, out[3] = v16 & 1;
		return 4;
	case KAT_RGB565:
		out[0] = v16 >> 11, out[1] = (v16 >> 5) & 63, out[2] = v16 & 31;
		return 3;
	default:
		out[0] = v16 >> 12, out[1] = (v16 >> 8) & 15, out[2] = (v16 >> 4) & 15, out[3] = v16 & 15;
		return 4;
	}
}

void kat_compare(const kat_buf* got, const kat_buf* want, u32* worst, u32* bad)
{
	const u32 pixels = got->width * got->height;
	for (u32 i = 0; i < pixels; i++)
	{
		u32 a[4], b[4], diff = 0;
		const int n = kat_channels(got->kind, got->format, got->data, i, a);
		kat_channels(want->kind, want->format, want->data, i, b);
		for (int k = 0; k < n; k++)
		{
			const u32 d = a[k] > b[k] ? a[k] - b[k] : b[k] - a[k];
			if (d > diff)
				diff = d;
		}
		if (diff > *worst)
			*worst = diff;
		if (diff > got->tol.channel)
			(*bad)++;
	}
}
