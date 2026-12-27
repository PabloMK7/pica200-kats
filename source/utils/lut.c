// LUT contents that show a pattern instead of noise.
#include <math.h>
#include "kat.h"

enum { F_SINE, F_TRIANGLE, F_SAW, F_SQUARE, F_POWER, F_COUNT };

typedef struct {
	u32 type;
	float cycles, phase, amp;
} component;

static float frac(float x)
{
	return x - floorf(x);
}

static float base(const component* c, float x)
{
	const float t = frac(c->cycles * x + c->phase), w = 2 * (float)M_PI * t;
	switch (c->type)
	{
	case F_SINE:
		return sinf(w);
	case F_TRIANGLE:
		return 1 - 4 * fabsf(t - 0.5f);
	case F_SAW:
		return 2 * t - 1;
	case F_SQUARE:
		// The first three odd harmonics, so that the tops ripple instead of holding one value
		return sinf(w) + sinf(3 * w) / 3 + sinf(5 * w) / 5;
	default:
		return powf(x, c->cycles);
	}
}

static float rnd01(u32* s)
{
	return (kat_rand(s) >> 8) / 16777216.0f;
}

void kat_lut_curve(u32* out, u32 n, bool signed_index, u32 seed, kat_lut_pack pack)
{
	u32 s = (seed + 1) * 0x9E3779B1u;
	if (!s)
		s = 1;
	component c[2];
	for (int i = 0; i < 2; i++)
	{
		// The power curve is mostly flat, only the weaker function may be one
		c[i].type = kat_rand(&s) % (i ? F_COUNT : F_POWER);
		// The power curve's exponent, or 4 to 8 cycles of the main function and 9 to 16 of the detail
		c[i].cycles = c[i].type == F_POWER ? 2 + kat_rand(&s) % 31 : (i ? 9 : 4) + kat_rand(&s) % (i ? 8 : 5);
		c[i].phase = rnd01(&s);
		c[i].amp = (i ? 0.35f : 1.0f) * (0.6f + 0.4f * rnd01(&s));
	}
	// Point k of n + 1 is the input of entry k in input order (-1 to 1 for a signed index)
	static float f[257];
	float lo = 1e9f, hi = -1e9f;
	for (u32 k = 0; k <= n; k++)
	{
		const float x = (float)k / n;
		f[k] = c[0].amp * base(&c[0], x) + c[1].amp * base(&c[1], x);
		lo = f[k] < lo ? f[k] : lo;
		hi = f[k] > hi ? f[k] : hi;
	}
	const float scale = hi > lo ? 4095 / (hi - lo) : 0;
	for (u32 k = 0; k < n; k++)
	{
		const s32 v = (s32)((f[k] - lo) * scale + 0.5f), next = (s32)((f[k + 1] - lo) * scale + 0.5f);
		const u32 entry = signed_index ? (k + n / 2) % n : k;
		out[entry] = pack(v, next - v);
	}
}
