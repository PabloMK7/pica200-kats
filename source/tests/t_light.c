// Fragment lighting. Most tests draw the same surface twice on a 64x32 target, where the left half shows the primary
// (diffuse) colour with its alpha and the right half the secondary (specular) colour with its alpha. Normals come from
// four different quaternions at the corners, view vectors from positions spread over the surface
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "kat.h"

#define LIGHT_BASE(n) (GPUREG_LIGHT0_SPECULAR0 + 0x10 * (n))
enum { LUT_D0 = 0, LUT_D1 = 1, LUT_FR = 3, LUT_RB = 4, LUT_RG = 5, LUT_RR = 6, LUT_SP = 8, LUT_DA = 16 };
enum { IN_NH, IN_VH, IN_NV, IN_LN, IN_SP, IN_CP, IN_COUNT };
// Position in the 4-bit fields of LUTINPUT_ABS, SELECT and SCALE
static u32 lut_field(u32 lut)
{
	switch (lut)
	{
	case LUT_D0: return 0;
	case LUT_D1: return 1;
	case LUT_FR: return 3;
	case LUT_RB: return 4;
	case LUT_RG: return 5;
	case LUT_RR: return 6;
	default: return 2; // spot
	}
}
// Its disable bit in CONFIG1 (spot has one per light, bits 8-15)
static u32 lut_disable_bit(u32 lut)
{
	switch (lut)
	{
	case LUT_D0: return BIT(16);
	case LUT_D1: return BIT(17);
	case LUT_FR: return BIT(19);
	// On hardware, bit 20 enables RB and bit 22 RR (light.lut.enable.reflection.*)
	case LUT_RB: return BIT(20);
	case LUT_RG: return BIT(21);
	case LUT_RR: return BIT(22);
	default: return 0;
	}
}
// On hardware, the spot bits of CONFIG1 (8-15) disable a light's spot only while bit 18 is set too. With bit 18 clear
// the spot LUT applies to every light (light.lut.enable.spot.*). citro3d always sets it, and so do the tests
#define SPOT_LUT_BIT BIT(18)
#define ALL_LUTS_OFF (BIT(16) | BIT(17) | SPOT_LUT_BIT | BIT(19) | BIT(20) | BIT(21) | BIT(22))
#define SPOTS_OFF (0xFFu << 8)
#define DIST_OFF (0xFFu << 24)
#define SHADOWS_OFF 0xFFu

static u32 col10(u32 r, u32 g, u32 b)
{
	return (r << 20) | (g << 10) | b;
}

static u16 fix2_11(float x)
{
	return (u16)((s32)(x * 2047.0f) & 0x1FFF);
}

typedef float (*lut_fn)(float x, u32 user);

static float smooth(float x, u32 user)
{
	return 0.5f + 0.45f * sinf(2.5f * x + 0.3f + 0.7f * user);
}

// For the output scales 4x and 8x. On hardware a scaled value saturates at 2, which only 8x reaches, on part of the
// surface
static float smooth_dark(float x, u32 user)
{
	return 0.3f * smooth(x, user);
}

static lut_fn lut_shape = smooth;

// Entry i of a LUT, for signed (two's complement index over -1..1) or absolute (0..1) inputs
static float lut_x(int i, bool abs)
{
	return abs ? i / 256.0f : (i < 128 ? i : i - 256) / 128.0f;
}

static void lut_upload(u32 type, lut_fn fn, u32 user, bool abs)
{
	static u32 data[256];
	const float step = abs ? 1.0f / 256 : 1.0f / 128;
	for (int i = 0; i < 256; i++)
	{
		const float x = lut_x(i, abs);
		float v = fn(x, user), d = fn(x + step, user) - v;
		u32 val = v <= 0 ? 0 : v * 4096 < 4096 ? (u32)(v * 4096) : 0xFFF;
		u32 dv = 0;
		if (d < 0)
			dv = 0x800, d = -d;
		dv |= d * 2048 < 2048 ? (u32)(d * 2048) : 0x7FF;
		data[i] = val | (dv << 12);
	}
	reg(GPUREG_LIGHTING_LUT_INDEX, type << 8);
	for (int i = 0; i < 256; i += 128)
		GPUCMD_AddWrites(GPUREG_LIGHTING_LUT_DATA0, &data[i], 128);
}

// Makes lut_curve write through the eight data ports, for light.lut.contents.curve.d0_ports
static bool lut_ports;

// 12-bit value, difference in sign and magnitude at half the value's scale
static u32 light_lut_pack(s32 v, s32 d)
{
	const u32 mag = (u32)(d < 0 ? -d : d) / 2;
	return (u32)(v < 0 ? 0 : v > 0xFFF ? 0xFFF : v) | (((d < 0 ? 0x800 : 0) | (mag > 0x7FF ? 0x7FF : mag)) << 12);
}

// Makes lut_curve write random raw entries, for every bit pattern and differences unlike the step to the next entry
// (light.lut.contents.noise)
static bool lut_noise;

static void lut_curve(u32 type, u32 seed)
{
	static u32 data[256];
	if (lut_noise)
	{
		u32 s = (seed + 1) * 0x9E3779B1u;
		for (int i = 0; i < 256; i++)
			data[i] = kat_rand(&s) & 0xFFFFFF;
	}
	else
		kat_lut_curve(data, 256, true, seed, light_lut_pack);
	reg(GPUREG_LIGHTING_LUT_INDEX, type << 8);
	if (lut_ports)
		kat_lut_ports(GPUREG_LIGHTING_LUT_DATA0, data, 256);
	else
		for (int i = 0; i < 256; i += 128)
			GPUCMD_AddWrites(GPUREG_LIGHTING_LUT_DATA0, &data[i], 128);
}

typedef struct {
	float pos[3];
	bool directional, two_sided, geo0, geo1;
	u32 spec0, spec1, diffuse, ambient;
	float spot[3];
	float dist_bias, dist_scale;
} light_t;

static void light_set(u32 n, const light_t* l)
{
	const u32 b = LIGHT_BASE(n);
	reg(b + 0, l->spec0);
	reg(b + 1, l->spec1);
	reg(b + 2, l->diffuse);
	reg(b + 3, l->ambient);
	reg(b + 4, f32tof16(l->pos[0]) | (f32tof16(l->pos[1]) << 16));
	reg(b + 5, f32tof16(l->pos[2]));
	reg(b + 6, fix2_11(l->spot[0]) | ((u32)fix2_11(l->spot[1]) << 16));
	reg(b + 7, fix2_11(l->spot[2]));
	reg(b + 9, l->directional | (l->two_sided << 1) | (l->geo0 << 2) | (l->geo1 << 3));
	reg(b + 10, f32tof20(l->dist_bias));
	reg(b + 11, f32tof20(l->dist_scale));
}

void kat_light_smooth_lut(u32 type, u32 user, bool abs)
{
	lut_upload(type, smooth, user, abs);
}

static light_t default_light(void)
{
	light_t l = {
		.pos = { 0.4f, 0.6f, 0.3f },
		// Disabled LUTs read 1, so both specular terms are on by default, and their sum stays below 255
		.spec0 = col10(110, 70, 40),
		.spec1 = col10(40, 90, 120),
		.diffuse = col10(180, 200, 160),
		.ambient = col10(20, 10, 30),
		.spot = { -0.3f, -0.5f, -0.81f },
		.dist_bias = 0.0f,
		.dist_scale = 0.5f,
	};
	return l;
}

typedef struct {
	u32 config0, config1;
	u32 abs, select, scale;
	u32 num, perm;
	u32 ambient;
} env_t;

static env_t default_env(void)
{
	env_t e = {
		// Bits 8-11 and 31 as citro3d sets them. Configuration 7 (value 8) has every LUT
		.config0 = (4 << 8) | (8 << 4) | BIT(31),
		.config1 = ALL_LUTS_OFF | SPOTS_OFF | DIST_OFF | SHADOWS_OFF,
		.abs = 0x2222222, // absolute value off everywhere
		.select = 0,
		.scale = 0,
		.num = 1,
		.perm = 0x76543210,
		.ambient = col10(10, 20, 5),
	};
	return e;
}

// On hardware, distance attenuation computes no distance in lighting configuration 7 (value 8, every LUT).
// Its input is the distance computed by the last draw in another configuration, 0 after a GPU reset
// (light.distance.kept.*). Values 0-6 compute it (light.distance.config.*), so every other test of the distance uses 0
static void config_value(env_t* e, u32 value)
{
	e->config0 = (e->config0 & ~(0xFu << 4)) | (value << 4);
}

// Undocumented register that Luigi's Mansion 2 sets to 1 (light.lut.input_value.d0.cp_1d4_1)
static u32 reg_1d4;

static void env_set(const env_t* e)
{
	reg(GPUREG_01D4, reg_1d4);
	reg(GPUREG_LIGHTING_ENABLE0, 1);
	reg(GPUREG_LIGHTING_ENABLE1, 0);
	reg(GPUREG_LIGHTING_AMBIENT, e->ambient);
	reg(GPUREG_LIGHTING_NUM_LIGHTS, e->num - 1);
	reg(GPUREG_LIGHTING_CONFIG0, e->config0);
	reg(GPUREG_LIGHTING_CONFIG1, e->config1);
	reg(GPUREG_LIGHTING_LUTINPUT_ABS, e->abs);
	reg(GPUREG_LIGHTING_LUTINPUT_SELECT, e->select);
	reg(GPUREG_LIGHTING_LUTINPUT_SCALE, e->scale);
	reg(GPUREG_LIGHTING_LIGHT_PERMUTATION, e->perm);
}

static void normq(float q[4], float x, float y, float z, float w)
{
	const float l = sqrtf(x * x + y * y + z * z + w * w);
	q[0] = x / l, q[1] = y / l, q[2] = z / l, q[3] = w / l;
}

// Clip space z and w of the lit surface (x, y and z are multiplied by w, so the image does not change)
static float lit_z = -0.5f, lit_w = 1.0f;

// With flip the normals face away (rotated by 180 degrees about x). cols are the vertex colours of the corners, white
// when NULL
static void lit_quad(kat_ctx* c, float x0, float x1, bool flip, const float (*cols)[4])
{
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	const float xs[4] = { x0, x1, x1, x0 }, ys[4] = { -1, -1, 1, 1 };
	float q[4][4];
	normq(q[0], 0.25f, -0.25f, 0.0f, 0.93f);
	normq(q[1], 0.3f, 0.3f, 0.05f, 0.9f);
	normq(q[2], -0.25f, 0.3f, -0.1f, 0.92f);
	normq(q[3], -0.3f, -0.2f, 0.1f, 0.93f);
	if (flip)
		for (int k = 0; k < 4; k++)
		{
			// q * (1, 0, 0, 0), the rotation by 180 degrees about x after q
			const float a[4] = { q[k][0], q[k][1], q[k][2], q[k][3] };
			q[k][0] = a[3], q[k][1] = a[2], q[k][2] = -a[1], q[k][3] = -a[0];
		}
	const float views[4][3] = { { 0.7f, 0.6f, 1.0f }, { -0.7f, 0.6f, 1.2f }, { -0.6f, -0.7f, 0.8f },
		                        { 0.6f, -0.6f, 1.0f } };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		memset(&v[i], 0, sizeof(v[i]));
		v[i].pos[0] = xs[k] * lit_w;
		v[i].pos[1] = ys[k] * lit_w;
		v[i].pos[2] = lit_z * lit_w;
		v[i].pos[3] = lit_w;
		for (int n = 0; n < 4; n++)
			v[i].col[n] = cols ? cols[k][n] : 1.0f;
		v[i].tc0[0] = v[i].tc12[0] = v[i].tc12[2] = k == 1 || k == 2;
		v[i].tc0[1] = v[i].tc12[1] = v[i].tc12[3] = k >= 2;
		v[i].tc0[3] = 1.0f;
		memcpy(v[i].quat, q[k], 16);
		memcpy(v[i].view, views[k], 12);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

static void draw_half(kat_ctx* c, float x0, bool flip)
{
	lit_quad(c, x0, x0 + 1, flip, NULL);
}

static void draw_lit(kat_ctx* c, bool flip)
{
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	kat_tev_replace(SRC_FRAG_PRIMARY);
	draw_half(c, -1, flip);
	kat_tev_replace(SRC_FRAG_SECONDARY);
	draw_half(c, 0, flip);
}

static void one_light(const env_t* e, const light_t* l)
{
	env_set(e);
	light_set(0, l);
}

void kat_light_draw(kat_ctx* c, const float cols[4][4])
{
	env_t e = default_env();
	const light_t l = default_light();
	e.config1 &= ~lut_disable_bit(LUT_D0);
	one_light(&e, &l);
	lut_upload(LUT_D0, smooth, 0, false);
	lit_quad(c, -1, 1, false, cols);
}

// Diffuse only. p 0 directional, 1 positional, 2 one-sided seen from behind, 3 two-sided seen from behind, 4 colours
// beyond 255, 5 lighting disabled
static void t_diffuse(kat_ctx* c, int p)
{
	env_t e = default_env();
	light_t l = default_light();
	l.directional = p == 0;
	l.two_sided = p == 3;
	if (p == 4)
	{
		l.diffuse = col10(600, 300, 1000);
		l.ambient = col10(100, 0, 400);
	}
	one_light(&e, &l);
	if (p == 5)
		reg(GPUREG_LIGHTING_ENABLE1, 1);
	draw_lit(c, p == 2 || p == 3);
}

static const u32 LUTS[7] = { LUT_D0, LUT_D1, LUT_FR, LUT_RB, LUT_RG, LUT_RR, LUT_SP };
// One LUT on one input. seed is that of a curve LUT, or -1 for the smooth one
static void lut_test(kat_ctx* c, u32 lut, u32 input, bool abs, u32 scale, bool two_sided, int seed)
{
	env_t e = default_env();
	light_t l = default_light();
	l.two_sided = two_sided;
	const u32 f = lut_field(lut);
	e.config1 &= ~lut_disable_bit(lut);
	if (lut == LUT_SP)
		e.config1 &= ~BIT(8);
	if (lut == LUT_FR)
		e.config0 |= BIT(2) | BIT(3);
	e.select = input << (4 * f);
	e.scale = scale << (4 * f);
	if (abs)
		e.abs &= ~(2u << (4 * f));
	one_light(&e, &l);
	const u32 type = lut == LUT_SP ? LUT_SP + 0 : lut;
	if (seed >= 0)
		lut_curve(type, seed);
	else
		lut_upload(type, lut_shape, lut, abs);
	draw_lit(c, false);
}

static void t_lut(kat_ctx* c, int p)
{
	lut_test(c, LUTS[p / IN_COUNT], p % IN_COUNT, false, 0, false, -1);
}

static void t_lut_abs(kat_ctx* c, int p)
{
	lut_test(c, LUTS[p % 7], IN_NH + (p % 7 == 6 ? IN_SP : 0), true, 0, p >= 7, -1);
}

// The undefined inputs 6 and 7 on D0
static void t_lut_input(kat_ctx* c, int p)
{
	lut_test(c, LUT_D0, p, false, 0, false, -1);
}

static const u32 SCALES[8] = { 0, 1, 2, 3, 6, 7, 4, 5 };
static void t_lut_scale(kat_ctx* c, int p)
{
	lut_shape = p == 2 || p == 3 ? smooth_dark : smooth;
	lut_test(c, LUT_D0, IN_NH, false, SCALES[p], false, -1);
	lut_shape = smooth;
}

static void t_lut_curve(kat_ctx* c, int p)
{
	const u32 i = KAT_V(p);
	lut_test(c, LUTS[i], i == 6 ? IN_SP : IN_LN, false, 0, false, (int)KAT_SEED(p));
}

static void t_lut_ports(kat_ctx* c, int p)
{
	lut_ports = true;
	t_lut_curve(c, p);
	lut_ports = false;
}

static void t_lut_noise(kat_ctx* c, int p)
{
	lut_noise = true;
	t_lut_curve(c, p);
	lut_noise = false;
}

static void lut_identity(u32 type, bool abs);

// Eight positional lights as light.lights.8, each with a spot direction of its own and its spot LUT, and distance
// attenuation with its own LUT, scale and bias
static void t_count_spot_dist(kat_ctx* c, int p)
{
	(void)p;
	env_t e = default_env();
	e.num = 8;
	e.config1 = (ALL_LUTS_OFF & ~BIT(16)) | SHADOWS_OFF;
	config_value(&e, 0);
	e.select = (IN_NH << 0) | (IN_SP << 8);
	static const u8 slots[8] = { 5, 2, 7, 0, 3, 6, 1, 4 };
	e.perm = 0;
	for (int i = 0; i < 8; i++)
		e.perm |= (u32)slots[i] << (4 * i);
	env_set(&e);
	for (int i = 0; i < 8; i++)
	{
		light_t l = default_light();
		const float a = 0.8f * i;
		l.pos[0] = 0.8f * cosf(a);
		l.pos[1] = 0.8f * sinf(a);
		l.pos[2] = 0.2f + 0.1f * i;
		l.spot[0] = -0.6f * cosf(a + 0.5f);
		l.spot[1] = -0.6f * sinf(a + 0.5f);
		l.spot[2] = -0.8f;
		l.diffuse = col10(10 + 6 * i, 50 - 5 * i, 15 + 4 * (i ^ 3));
		l.spec0 = col10(4 * i, 12, 31 - 4 * i);
		l.spec1 = 0;
		l.ambient = 0;
		l.dist_scale = 0.3f + 0.05f * i;
		l.dist_bias = 0.04f * i;
		light_set(i, &l);
		lut_upload(LUT_SP + i, smooth, i, false);
		lut_identity(LUT_DA + i, true);
	}
	lut_upload(LUT_D0, smooth, 0, false);
	draw_lit(c, false);
}

// Values of the lighting configuration, the defined ones and then the undefined ones
static const u32 CONFIGS[16] = { 0, 1, 2, 3, 4, 5, 6, 8, 7, 9, 10, 11, 12, 13, 14, 15 };

// Every LUT on
static void t_config(kat_ctx* c, int p)
{
	env_t e = default_env();
	config_value(&e, CONFIGS[p]);
	e.config0 |= BIT(2) | BIT(3);
	e.config1 = DIST_OFF | SHADOWS_OFF | SPOT_LUT_BIT | (0xFEu << 8);
	e.select = (IN_NH << 0) | (IN_VH << 4) | (IN_SP << 8) | (IN_NV << 12) | (IN_LN << 16) | (IN_NH << 20) |
	           (IN_VH << 24);
	light_t l = default_light();
	one_light(&e, &l);
	for (int i = 0; i < 7; i++)
		lut_upload(LUTS[i], smooth, LUTS[i], false);
	draw_lit(c, false);
}

// Distance attenuation on light 0. p 0 plain, 1 with a bias, 2 directional (the distance still counts)
static void t_dist(kat_ctx* c, int p)
{
	env_t e = default_env();
	e.config1 &= ~BIT(24);
	config_value(&e, 0);
	light_t l = default_light();
	l.dist_scale = 0.6f;
	l.dist_bias = p == 1 ? 0.3f : 0.0f;
	l.directional = p == 2;
	one_light(&e, &l);
	lut_upload(LUT_DA + 0, smooth, 3, true);
	draw_lit(c, false);
}

// Geometric factors (p 0 on specular 0, 1 on specular 1, 2 both) and clamped highlights (3), with D0 and D1 on
static void t_specular(kat_ctx* c, int p)
{
	env_t e = default_env();
	e.config1 &= ~(BIT(16) | BIT(17));
	e.select = (IN_NH << 0) | (IN_VH << 4);
	light_t l = default_light();
	l.geo0 = p == 0 || p == 2;
	l.geo1 = p == 1 || p == 2;
	if (p == 3)
	{
		e.config0 |= BIT(27);
		// Behind part of the surface, so that the diffuse dot product is clamped to 0 there
		l.pos[2] = -1.1f;
	}
	one_light(&e, &l);
	lut_upload(LUT_D0, smooth, 0, false);
	lut_upload(LUT_D1, smooth, 1, false);
	draw_lit(c, false);
}

// Bump mapping from a shape texture. p 0 normal map from texture 0, 1 normal map without renormalisation, 2
// tangent map (with the CP input on D0), 3 normal map from texture 1, 4 normal map from texture 2, 5 the undefined
// texture selector 3, 6 the undefined bump mode 3
static void t_bump(kat_ctx* c, int p)
{
	kat_tex t[3];
	const int units = p == 4 || p == 5 ? 3 : 2;
	for (int i = 0; i < units; i++)
	{
		kat_tex_alloc(c, &t[i], TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t[i], 0xB0 + i);
		kat_tex_bind(i, &t[i], 0, 0, 0);
	}
	kat_tex_units((1 << units) - 1, false, false, 0);
	// The selector 3 varied between runs with the procedural texture left unset
	if (p == 5)
		kat_proctex_setup((1 << units) - 1);
	env_t e = default_env();
	e.config1 &= ~BIT(16);
	e.select = p == 2 ? IN_CP : IN_NH;
	const u32 mode = p == 2 ? 2 : p == 6 ? 3 : 1;
	e.config0 |= (mode << 28) | ((p >= 3 && p <= 5 ? p - 2u : 0u) << 22) | (p == 1 ? BIT(30) : 0);
	light_t l = default_light();
	one_light(&e, &l);
	lut_upload(LUT_D0, smooth, 0, false);
	draw_lit(c, false);
}

// Shadow from texture 0 (shapes). p 0 primary, 1 secondary, 2 inverted, 3 alpha (with fresnel alpha), 4 the light
// excluded from shadows, 5 selector texture 1, 6 selector texture 2, 7 the undefined selector 3
static void t_shadow(kat_ctx* c, int p)
{
	kat_tex t[3];
	const int units = p == 6 || p == 7 ? 3 : 2;
	for (int i = 0; i < units; i++)
	{
		kat_tex_alloc(c, &t[i], TEX_RGBA8, 16, 16, 1);
		kat_tex_shapes(&t[i], 0xC0 + i);
		kat_tex_bind(i, &t[i], 0, 0, 0);
	}
	kat_tex_units((1 << units) - 1, false, false, 0);
	env_t e = default_env();
	// p 8 is 3 with the light excluded
	const bool alpha = p == 3 || p == 8;
	e.config1 &= ~(BIT(16) | (p == 4 || p == 8 ? 0 : BIT(0)));
	e.config0 |= BIT(0) | (p >= 5 && p <= 7 ? (p - 4u) << 24 : 0);
	e.config0 |= p == 1 ? BIT(17) : alpha ? BIT(19) | BIT(2) | BIT(3) : BIT(16);
	if (p == 2)
		e.config0 |= BIT(18);
	if (alpha)
		e.config1 &= ~BIT(19);
	light_t l = default_light();
	one_light(&e, &l);
	lut_upload(LUT_D0, smooth, 0, false);
	if (alpha)
		lut_upload(LUT_FR, smooth, 2, false);
	draw_lit(c, false);
}

// Fresnel to alpha, p 0 primary, 1 secondary, 2 both, 3 applied by the last of three lights only
static void t_alpha(kat_ctx* c, int p)
{
	env_t e = default_env();
	e.config1 &= ~BIT(19);
	e.config0 |= p == 0 ? BIT(2) : p == 1 ? BIT(3) : BIT(2) | BIT(3);
	e.select = IN_NV << 12;
	if (p == 3)
	{
		e.num = 3;
		e.perm = 0x76543102;
	}
	env_set(&e);
	for (int i = 0; i < 3; i++)
	{
		light_t l = default_light();
		l.pos[0] -= 0.5f * i;
		l.pos[1] -= 0.3f * i;
		light_set(i, &l);
	}
	lut_upload(LUT_FR, smooth, 1, false);
	draw_lit(c, false);
}

// p + 1 lights with their own positions and colours, D0 and the spot on, through a shuffled permutation. p 8 has three
// lights, the first two with the same number
static void t_count(kat_ctx* c, int p)
{
	const int n = p == 8 ? 3 : p + 1;
	env_t e = default_env();
	e.num = n;
	e.config1 = (ALL_LUTS_OFF & ~BIT(16)) | DIST_OFF | SHADOWS_OFF | (0xAAu << 8);
	e.select = (IN_NH << 0) | (IN_SP << 8);
	static const u8 slots[8] = { 5, 2, 7, 0, 3, 6, 1, 4 };
	e.perm = 0;
	for (int i = 0; i < 8; i++)
		e.perm |= (u32)slots[i] << (4 * i);
	if (p == 8)
		e.perm = 0x41630255;
	env_set(&e);
	for (int i = 0; i < 8; i++)
	{
		light_t l = default_light();
		const float a = 0.8f * i;
		l.pos[0] = 0.8f * cosf(a);
		l.pos[1] = 0.8f * sinf(a);
		l.pos[2] = 0.2f + 0.1f * i;
		l.directional = i & 1;
		// Divided by the count so that the sum does not saturate
		l.diffuse = col10((40 + 25 * i) * 2 / n, (200 - 20 * i) * 2 / n, (60 + 15 * (i ^ 3)) * 2 / n);
		l.spec0 = col10(30 * i / n, 100 / n, (250 - 30 * i) / n);
		l.ambient = col10(4 * i, 2, 8);
		light_set(i, &l);
		lut_upload(LUT_SP + i, smooth, i, false);
	}
	lut_upload(LUT_D0, smooth, 0, false);
	draw_lit(c, false);
}

static void lut_const(u32 type, float v)
{
	static u32 data[256];
	const u32 val = v >= 1.0f ? 0xFFF : (u32)(v * 4096);
	for (int i = 0; i < 256; i++)
		data[i] = val;
	reg(GPUREG_LIGHTING_LUT_INDEX, type << 8);
	for (int i = 0; i < 256; i += 128)
		GPUCMD_AddWrites(GPUREG_LIGHTING_LUT_DATA0, &data[i], 128);
}

static const u32 PROBE_LUTS[8] = { LUT_D0, LUT_D1, LUT_FR, LUT_RB, LUT_RG, LUT_RR, LUT_SP, LUT_DA };

// A lit quad facing the viewer, the same normal and view everywhere
static void flat_quad(kat_ctx* c, float x0, float y0, float x1, float y1)
{
	const float xs[6] = { x0, x1, x1, x0, x1, x0 }, ys[6] = { y0, y0, y1, y0, y1, y1 };
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	for (int i = 0; i < 6; i++)
	{
		memset(&v[i], 0, sizeof(v[i]));
		v[i].pos[0] = xs[i];
		v[i].pos[1] = ys[i];
		v[i].pos[2] = -0.5f;
		v[i].pos[3] = 1;
		v[i].quat[3] = 1;
		v[i].view[2] = 1;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// Which LUTs a lighting configuration applies, on a flat surface with a directional light. A column per LUT of
// PROBE_LUTS, a row each for the primary colour, the secondary colour and their alphas as grey, from the top. The upper
// half of a cell has the column's LUT at 0.25 and the lower half has them all at 1, so a cell of one colour is a LUT
// that is not applied
static void t_config_luts(kat_ctx* c, int p)
{
	env_t e = default_env();
	config_value(&e, CONFIGS[p]);
	e.config0 |= BIT(2) | BIT(3);
	e.config1 = ((DIST_OFF | SPOTS_OFF) & ~(BIT(24) | BIT(8))) | SHADOWS_OFF;
	light_t l = default_light();
	l.pos[0] = 0.3f, l.pos[1] = 0.4f, l.pos[2] = 0.85f;
	l.directional = true;
	one_light(&e, &l);
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	for (int k = 0; k < 8; k++)
		lut_const(PROBE_LUTS[k], 1.0f);
	for (int pass = 0; pass <= 8; pass++)
	{
		// Pass 0 draws every lower half
		if (pass > 0)
		{
			gpu_submit(c);
			if (pass > 1)
				lut_const(PROBE_LUTS[pass - 2], 1.0f);
			lut_const(PROBE_LUTS[pass - 1], 0.25f);
		}
		const float x0 = pass ? -1 + (pass - 1) / 4.0f : -1, x1 = pass ? x0 + 0.25f : 1;
		for (int row = 0; row < 4; row++)
		{
			const u32 src = row % 2 ? SRC_FRAG_SECONDARY : SRC_FRAG_PRIMARY;
			kat_tev(0, TEV_SRC(src, 0, 0, src, 0, 0), row >= 2 ? 2 : 0, 0, 0, 0);
			const float y1 = 1 - row / 2.0f - (pass ? 0 : 0.25f), y0 = y1 - 0.25f;
			flat_quad(c, x0, y0, x1, y1);
		}
	}
}

// One draw of a flat quad whose brightness is the distance that the attenuation used, with the light at distance dist
static void distance_quad(kat_ctx* c, u32 config, float dist, float x0, float y0, float x1, float y1)
{
	env_t e = default_env();
	config_value(&e, config);
	e.config1 &= ~BIT(24);
	e.ambient = 0;
	light_t l = default_light();
	l.spec0 = l.spec1 = l.ambient = 0;
	l.diffuse = col10(255, 255, 255);
	// The view vector of flat_quad is (0, 0, 1) and the distance is the length of the light position plus it
	l.pos[0] = l.pos[1] = 0, l.pos[2] = dist - 1;
	l.dist_scale = 1;
	l.dist_bias = 0;
	one_light(&e, &l);
	flat_quad(c, x0, y0, x1, y1);
	gpu_submit(c);
}

static void distance_setup(kat_ctx* c)
{
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	kat_tev_replace(SRC_FRAG_PRIMARY);
	lut_identity(LUT_DA + 0, true);
}

// The configuration at a distance of 0.5, after a draw in configuration 0 at 0.2 (left half) or 0.8 (right half). Both
// halves are alike when it uses its own distance
static void t_distance_config(kat_ctx* c, int p)
{
	distance_setup(c);
	for (int half = 0; half < 2; half++)
	{
		distance_quad(c, 0, half ? 0.8f : 0.2f, half - 1, -1, half, 1);
		distance_quad(c, CONFIGS[p], 0.5f, half - 1, -1, half, 1);
	}
}

// The upper cells are t_distance_config. The lower ones have a draw in configuration 8 at 0.35 after the same two,
// which computes no distance and so shows the one kept
static void t_distance_kept(kat_ctx* c, int p)
{
	distance_setup(c);
	for (int cell = 0; cell < 4; cell++)
	{
		const float x0 = cell % 2 ? 0 : -1, y0 = cell < 2 ? 0 : -1;
		distance_quad(c, 0, cell % 2 ? 0.8f : 0.2f, x0, y0, x0 + 1, y0 + 1);
		distance_quad(c, CONFIGS[p], 0.5f, x0, y0, x0 + 1, y0 + 1);
		if (cell >= 2)
			distance_quad(c, 8, 0.35f, x0, y0, x0 + 1, y0 + 1);
	}
}

// Every LUT holds 1 but the column's one of PROBE_LUTS, which holds 0.5. Rows as in t_config_luts. The upper half of a
// cell has every LUT disabled and the lower half has the column's one enabled, so the upper halves of a row are alike
static void t_disabled_each(kat_ctx* c, int p)
{
	(void)p;
	light_t l = default_light();
	l.pos[0] = 0.3f, l.pos[1] = 0.4f, l.pos[2] = 0.85f;
	l.directional = true;
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	for (int k = 0; k < 8; k++)
	{
		env_t on = default_env();
		on.config0 |= BIT(2) | BIT(3);
		const env_t off = on;
		const u32 lut = PROBE_LUTS[k];
		// The three reflection LUTs together, which bit enables which is light.lut.enable.reflection.*
		on.config1 &= ~(lut == LUT_DA ? BIT(24) : lut == LUT_SP ? BIT(8)
		                : lut >= LUT_RB && lut <= LUT_RR ? BIT(20) | BIT(21) | BIT(22) : lut_disable_bit(lut));
		one_light(&on, &l);
		for (int i = 0; i < 8; i++)
			lut_const(PROBE_LUTS[i], i == k ? 0.5f : 1.0f);
		for (int row = 0; row < 8; row++)
		{
			env_set(row % 2 ? &on : &off);
			const u32 src = row / 2 % 2 ? SRC_FRAG_SECONDARY : SRC_FRAG_PRIMARY;
			kat_tev(0, TEV_SRC(src, 0, 0, src, 0, 0), row >= 4 ? 2 : 0, 0, 0, 0);
			const float x0 = -1 + k / 4.0f, y1 = 1 - row / 4.0f;
			flat_quad(c, x0, y1 - 0.25f, x0 + 0.25f, y1);
		}
		gpu_submit(c);
	}
}

// LUTs disabled and the spot enable bits, with light.basic.directional and constant LUTs. p 0 every LUT disabled and
// none uploaded, 1 the same with 1 uploaded while disabled, 2-5 the spot LUT at 0.5 with CONFIG1 bit 18 and light 0's
// spot bit 8 set as (0, 0), (0, 1), (1, 0), (1, 1), 6 and 7 as 4 and 5 with CONFIG0 bit 31 clear
static void t_lut_enable(kat_ctx* c, int p)
{
	env_t e = default_env();
	light_t l = default_light();
	l.directional = true;
	env_t on = e;
	on.config1 = 0;
	env_set(p >= 2 ? &on : &e);
	light_set(0, &l);
	if (p >= 1)
		for (int i = 0; i < 8; i++)
			lut_const(PROBE_LUTS[i], p >= 2 && PROBE_LUTS[i] == LUT_SP ? 0.5f : 1.0f);
	if (p >= 6)
	{
		e.config0 &= ~BIT(31);
		e.config1 = (e.config1 & ~BIT(8)) | (p == 7 ? BIT(8) : 0);
	}
	else if (p >= 2)
	{
		const u32 k = p - 2;
		e.config1 = (e.config1 & ~(BIT(18) | BIT(8))) | (k & 2 ? BIT(18) : 0) | (k & 1 ? BIT(8) : 0);
	}
	env_set(&e);
	draw_lit(c, false);
}

// On hardware, the spot factor comes from the shared LUT table 2 while CONFIG0 bit 31 is clear. The light's own
// spot LUT is at 0.5, table 2 at p / 100 or, with p 0, a smooth curve
static void t_spot_value(kat_ctx* c, int p)
{
	env_t e = default_env();
	light_t l = default_light();
	l.directional = true;
	e.config0 &= ~BIT(31);
	e.config1 &= ~BIT(8);
	env_set(&e);
	light_set(0, &l);
	lut_const(LUT_SP, 0.5f);
	if (p)
		lut_const(2, p / 100.0f);
	else
		lut_upload(2, smooth, 3, false);
	draw_lit(c, false);
}

// A write of 0.25 to the undefined LUT table p, after the ones of a lit draw with every LUT on. Tables 24-31
// follow the distance attenuation tables, so light p & 7 is the one lit and its spot and distance LUTs are used
static void t_table_mode(kat_ctx* c, int p)
{
	const u32 n = p >= 24 ? p & 7 : 0;
	env_t e = default_env();
	config_value(&e, 8);
	e.config0 |= BIT(2) | BIT(3);
	e.config1 = ((0xFFu & ~BIT(n)) << 24) | SHADOWS_OFF | ((0xFFu & ~BIT(n)) << 8);
	e.select = (IN_NH << 0) | (IN_VH << 4) | (IN_SP << 8) | (IN_NV << 12) | (IN_LN << 16) | (IN_NH << 20) |
	           (IN_VH << 24);
	light_t l = default_light();
	l.dist_scale = 0.6f;
	env_set(&e);
	light_set(n, &l);
	reg(GPUREG_LIGHTING_LIGHT_PERMUTATION, n);
	for (int i = 0; i < 6; i++)
		lut_const(LUTS[i], 1.0f);
	lut_const(LUT_SP + n, 1.0f);
	lut_const(LUT_DA + n, 1.0f);
	lut_const(p, 0.25f);
	draw_lit(c, false);
}

// Which CONFIG1 bit enables which reflection LUT, and what a disabled one reads. RR is 0.25, RG 0.5, RB 0.75 and every
// other LUT 1. p 0-2 bit 20, 21 or 22 cleared alone, 3 all three cleared, 4 none
static void t_refl(kat_ctx* c, int p)
{
	env_t e = default_env();
	light_t l = default_light();
	l.directional = true;
	env_set(&e);
	light_set(0, &l);
	for (int i = 0; i < 8; i++)
	{
		const u32 t = PROBE_LUTS[i];
		lut_const(t, t == LUT_RR ? 0.25f : t == LUT_RG ? 0.5f : t == LUT_RB ? 0.75f : 1.0f);
	}
	if (p < 3)
		e.config1 &= ~BIT(20 + p);
	else if (p == 3)
		e.config1 &= ~(BIT(20) | BIT(21) | BIT(22));
	env_set(&e);
	draw_lit(c, false);
}

// LUTs that show their input. In the identity the value is the position in the table (signed tables map -1..1 to 0..1).
// In the saw it is the interpolation fraction
static void lut_identity(u32 type, bool abs)
{
	static u32 data[256];
	for (int i = 0; i < 256; i++)
		data[i] = ((abs ? i : i ^ 0x80) * 16) | (8u << 12);
	reg(GPUREG_LIGHTING_LUT_INDEX, type << 8);
	for (int i = 0; i < 256; i += 128)
		GPUCMD_AddWrites(GPUREG_LIGHTING_LUT_DATA0, &data[i], 128);
}

static void lut_saw(u32 type)
{
	static u32 data[256];
	for (int i = 0; i < 256; i++)
		data[i] = 0x7FFu << 12;
	reg(GPUREG_LIGHTING_LUT_INDEX, type << 8);
	for (int i = 0; i < 256; i += 128)
		GPUCMD_AddWrites(GPUREG_LIGHTING_LUT_DATA0, &data[i], 128);
}

typedef struct {
	const char* name;
	u32 lut, input;
	bool abs, saw, directional;
	float dist_scale, dist_bias;
	u32 scale;
	// Texture 0 of one colour as a bump map, whose vector is (c - 128) / 128. 0 no bump map, tangent maps 1 (0.5,
	// -0.25, 0.25), 2 (0.5, 0, 0) and 3 (0.99, 0, 0), the default tangent, normal map 4 (0, 0, 0.99), the default
	// normal
	int bump_map;
} input_case;

static const input_case INPUTS[] = {
	{ "distance.input.scale06", LUT_DA, 0, true, false, false, 0.6f, 0.0f, 0, 0 },
	{ "distance.input.scale03", LUT_DA, 0, true, false, false, 0.3f, 0.0f, 0, 0 },
	{ "distance.input.bias05", LUT_DA, 0, true, false, false, 0.0f, 0.5f, 0, 0 },
	{ "distance.directional.input", LUT_DA, 0, true, false, true, 0.6f, 0.0f, 0, 0 },
	{ "distance.input.saw", LUT_DA, 0, true, true, false, 0.6f, 0.0f, 0, 0 },
	{ "lut.input_value.d0.nh", LUT_D0, IN_NH, false, false, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.nh_saw", LUT_D0, IN_NH, false, true, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.ln", LUT_D0, IN_LN, false, false, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.ln_saw", LUT_D0, IN_LN, false, true, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.nh_abs", LUT_D0, IN_NH, true, false, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.nh_abs_saw", LUT_D0, IN_NH, true, true, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.cp", LUT_D0, IN_CP, false, false, false, 0, 0, 0, 0 },
	{ "bump.lut_input.cp_tangent1", LUT_D0, IN_CP, false, false, false, 0, 0, 0, 1 },
	{ "bump.lut_input.cp_tangent2", LUT_D0, IN_CP, false, false, false, 0, 0, 0, 2 },
	{ "lut.input_value.fr.cp", LUT_FR, IN_CP, false, false, false, 0, 0, 0, 0 },
	{ "lut.input_value.sp.sp", LUT_SP, IN_SP, false, false, false, 0, 0, 0, 0 },
	{ "lut.input_value.d0.nh_scale4", LUT_D0, IN_NH, false, false, false, 0, 0, 2, 0 },
	{ "bump.lut_input.cp_tangentx", LUT_D0, IN_CP, false, false, false, 0, 0, 0, 3 },
	{ "bump.lut_input.nh_tangentx", LUT_D0, IN_NH, false, false, false, 0, 0, 0, 3 },
	{ "bump.lut_input.ln_tangentx", LUT_D0, IN_LN, false, false, false, 0, 0, 0, 3 },
	{ "bump.lut_input.nh_tangent1", LUT_D0, IN_NH, false, false, false, 0, 0, 0, 1 },
	{ "bump.lut_input.ln_tangent1", LUT_D0, IN_LN, false, false, false, 0, 0, 0, 1 },
	{ "bump.lut_input.nv_tangent1", LUT_D0, IN_NV, false, false, false, 0, 0, 0, 1 },
	{ "bump.lut_input.vh_tangent1", LUT_D0, IN_VH, false, false, false, 0, 0, 0, 1 },
	{ "bump.lut_input.nh_normalz", LUT_D0, IN_NH, false, false, false, 0, 0, 0, 4 },
	{ "bump.lut_input.cp_normalz", LUT_D0, IN_CP, false, false, false, 0, 0, 0, 4 },
};
#define INPUT_COUNT (sizeof(INPUTS) / sizeof(INPUTS[0]))

// The LUT's output goes to the colour. The secondary colour is a white specular 0 times the LUT (and the spot and
// distance attenuation), the primary one a white light ambient times the distance attenuation, and FR is the alpha of
// both halves
static void t_input(kat_ctx* c, int p)
{
	const input_case* k = &INPUTS[p];
	env_t e = default_env();
	config_value(&e, k->lut == LUT_DA ? 0 : 8);
	e.ambient = 0;
	light_t l = default_light();
	l.diffuse = l.spec1 = 0;
	l.spec0 = col10(255, 255, 255);
	if (k->scale)
		l.spec0 = col10(64, 64, 64);
	l.ambient = k->lut == LUT_DA ? col10(255, 255, 255) : 0;
	l.directional = k->directional;
	l.dist_scale = k->dist_scale;
	l.dist_bias = k->dist_bias;
	if (k->lut == LUT_DA)
		e.config1 &= ~BIT(24);
	else if (k->lut == LUT_SP)
		e.config1 &= ~BIT(8);
	else
		e.config1 &= ~lut_disable_bit(k->lut);
	if (k->lut == LUT_FR)
		e.config0 |= BIT(2) | BIT(3);
	if (k->lut != LUT_DA)
	{
		const u32 f = lut_field(k->lut);
		e.select = k->input << (4 * f);
		e.scale = k->scale << (4 * f);
		if (k->abs)
			e.abs &= ~(2u << (4 * f));
	}
	if (k->bump_map)
	{
		static const u32 rgba[5] = { 0, 0xC060A0FFu, 0xC08080FFu, 0xFF8080FFu, 0x8080FFFFu };
		kat_tex t;
		kat_tex_alloc(c, &t, TEX_RGBA8, 8, 8, 1);
		for (u32 i = 0; i < t.bytes; i += 4)
			for (int b = 0; b < 4; b++)
				t.data[i + b] = rgba[k->bump_map] >> (8 * b);
		kat_tex_bind(0, &t, 0, 0, 0);
		kat_tex_units(1, false, false, 0);
		e.config0 |= (k->bump_map == 4 ? 1u : 2u) << 28;
	}
	one_light(&e, &l);
	const u32 type = k->lut == LUT_SP ? LUT_SP + 0 : k->lut == LUT_DA ? LUT_DA + 0 : k->lut;
	if (k->saw)
		lut_saw(type);
	else
		lut_identity(type, k->abs);
	draw_lit(c, false);
}

// Which vertex gives the distance of distance attenuation. Each of the six vertices of a half (two triangles) has its
// own view, chosen so that light position + view = (0, 0, 0.3 + 0.3 * i) for the i-th vertex submitted. With scale 0.5
// its input is 0.15 + 0.15 * i, and an identity LUT shows it on both halves. p 0 triangles (0 1 2) (0 2 3) of the quad
// corners, 1 the same triangles from their next corner (1 2 0) (2 3 0), 2 as 0 with a directional light
static void t_da_vertex(kat_ctx* c, int p)
{
	static const int orders[2][6] = { { 0, 1, 2, 0, 2, 3 }, { 1, 2, 0, 2, 3, 0 } };
	const int* order = orders[p == 1];
	env_t e = default_env();
	e.ambient = 0;
	e.config1 &= ~BIT(24);
	config_value(&e, 0);
	light_t l = default_light();
	l.diffuse = l.spec1 = 0;
	l.spec0 = l.ambient = col10(255, 255, 255);
	l.directional = p == 2;
	l.dist_scale = 0.5f;
	l.dist_bias = 0.0f;
	one_light(&e, &l);
	lut_identity(LUT_DA + 0, true);
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	float q[4];
	normq(q, 0.25f, -0.25f, 0.0f, 0.93f);
	for (int half = 0; half < 2; half++)
	{
		kat_tev_replace(half ? SRC_FRAG_SECONDARY : SRC_FRAG_PRIMARY);
		const float x0 = half - 1.0f;
		const float xs[4] = { x0, x0 + 1, x0 + 1, x0 }, ys[4] = { -1, -1, 1, 1 };
		u32 first;
		kat_vtx* v = kat_vtx_alloc(c, 6, &first);
		for (int i = 0; i < 6; i++)
		{
			const int k = order[i];
			memset(&v[i], 0, sizeof(v[i]));
			v[i].pos[0] = xs[k];
			v[i].pos[1] = ys[k];
			v[i].pos[2] = -0.5f;
			v[i].pos[3] = 1.0f;
			v[i].col[0] = v[i].col[1] = v[i].col[2] = v[i].col[3] = 1.0f;
			v[i].tc0[3] = 1.0f;
			memcpy(v[i].quat, q, 16);
			v[i].view[0] = -l.pos[0];
			v[i].view[1] = -l.pos[1];
			v[i].view[2] = 0.3f + 0.3f * i - l.pos[2];
		}
		kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
	}
}

// Distance attenuation with other light positions, spot directions and surface z and w. The scale is 0.25, so that
// distances up to 4 stay inside the LUT
static const struct {
	const char* name;
	float pos[3], spot[3];
	float z, w; // of the surface, 0 for the default
} DA_LIGHTS[] = {
	{ "position.0_0_0", { 0, 0, 0 }, { -0.3f, -0.5f, -0.81f } },
	{ "position.1_0_0", { 1, 0, 0 }, { -0.3f, -0.5f, -0.81f } },
	{ "position.0_0_1", { 0, 0, 1 }, { -0.3f, -0.5f, -0.81f } },
	{ "position.0_0_m1", { 0, 0, -1 }, { -0.3f, -0.5f, -0.81f } },
	{ "position.double", { 0.8f, 1.2f, 0.6f }, { -0.3f, -0.5f, -0.81f } },
	{ "position.3_0_0", { 3, 0, 0 }, { -0.3f, -0.5f, -0.81f } },
	{ "unaffected.spot_0_0_m1", { 0.4f, 0.6f, 0.3f }, { 0, 0, -1 } },
	{ "unaffected.spot_1_0_0", { 0.4f, 0.6f, 0.3f }, { 1, 0, 0 } },
	{ "unaffected.z02", { 0.4f, 0.6f, 0.3f }, { -0.3f, -0.5f, -0.81f }, -0.2f, 1 },
	{ "unaffected.z09", { 0.4f, 0.6f, 0.3f }, { -0.3f, -0.5f, -0.81f }, -0.9f, 1 },
	{ "unaffected.w2", { 0.4f, 0.6f, 0.3f }, { -0.3f, -0.5f, -0.81f }, -0.5f, 2 },
	{ "unaffected.w05", { 0.4f, 0.6f, 0.3f }, { -0.3f, -0.5f, -0.81f }, -0.5f, 0.5f },
};
#define DA_LIGHT_COUNT (sizeof(DA_LIGHTS) / sizeof(DA_LIGHTS[0]))

static void t_da_light(kat_ctx* c, int p)
{
	env_t e = default_env();
	e.ambient = 0;
	e.config1 &= ~BIT(24);
	config_value(&e, 0);
	light_t l = default_light();
	l.diffuse = l.spec1 = 0;
	l.spec0 = l.ambient = col10(255, 255, 255);
	memcpy(l.pos, DA_LIGHTS[p].pos, sizeof(l.pos));
	memcpy(l.spot, DA_LIGHTS[p].spot, sizeof(l.spot));
	l.dist_scale = 0.25f;
	l.dist_bias = 0.0f;
	one_light(&e, &l);
	lut_identity(LUT_DA + 0, true);
	if (DA_LIGHTS[p].w != 0)
		lit_z = DA_LIGHTS[p].z, lit_w = DA_LIGHTS[p].w;
	draw_lit(c, false);
	lit_z = -0.5f, lit_w = 1.0f;
}

// Distance attenuation on a light other than light 0 (light.distance.light.*), as light.distance.input.scale06 with the
// light's own DA LUT as the identity and DA LUT 0 at 0.25, so a reading of 64 means LUT 0 was used. p 0-2 light 1, 3 or
// 7 alone in slot 0, 3 light 1 at scale 0.3, 4 light 1 with bit 24 cleared instead of its own bit 25, 5 light 1 in slot
// 1 after a light 0 without colours, 6 light 1 directional
static const struct {
	const char* name;
	u32 light, slot;
	float scale;
	bool slot_bit, directional;
} DA_OTHER[] = {
	{ "1", 1, 0, 0.6f },
	{ "3", 3, 0, 0.6f },
	{ "7", 7, 0, 0.6f },
	{ "1_scale03", 1, 0, 0.3f },
	{ "1_bit24", 1, 0, 0.6f, true },
	{ "1_slot1", 1, 1, 0.6f },
	{ "1_directional", 1, 0, 0.6f, false, true },
};
#define DA_OTHER_COUNT (sizeof(DA_OTHER) / sizeof(DA_OTHER[0]))

static void t_da_other(kat_ctx* c, int p)
{
	const u32 n = DA_OTHER[p].light;
	env_t e = default_env();
	e.ambient = 0;
	e.config1 &= ~BIT(DA_OTHER[p].slot_bit ? 24 : 24 + n);
	config_value(&e, 0);
	e.num = DA_OTHER[p].slot + 1;
	if (!DA_OTHER[p].slot)
		e.perm = (e.perm & ~0xFu) | n;
	env_set(&e);
	light_t off = default_light();
	off.diffuse = off.ambient = off.spec0 = off.spec1 = 0;
	for (u32 i = 0; i < 8; i++)
		light_set(i, &off);
	light_t l = default_light();
	l.diffuse = l.spec1 = 0;
	l.spec0 = l.ambient = col10(255, 255, 255);
	l.directional = DA_OTHER[p].directional;
	l.dist_scale = DA_OTHER[p].scale;
	l.dist_bias = 0.0f;
	light_set(n, &l);
	lut_const(LUT_DA + 0, 0.25f);
	lut_identity(LUT_DA + n, true);
	draw_lit(c, false);
}

// Whether the global ambient is added without light 0. One or two lights with no colour of their own, so the primary
// half has the global ambient alone. p 0 light 0, 1 light 1, 2 lights 1 and 0, 3 lights 1 and 2
static void t_ambient(kat_ctx* c, int p)
{
	static const u32 perms[4] = { 0x76543210, 0x76543201, 0x76543201, 0x76543021 };
	env_t e = default_env();
	e.ambient = col10(40, 80, 120);
	e.num = p >= 2 ? 2 : 1;
	e.perm = perms[p];
	env_set(&e);
	light_t l = default_light();
	l.diffuse = l.ambient = l.spec0 = l.spec1 = 0;
	for (int i = 0; i < 3; i++)
		light_set(i, &l);
	draw_lit(c, false);
}

// On hardware, the distance of a directional light is twice the length of its position vector
// As light.distance.input.scale06 at scale 0.25 with a directional light at p 0 (0.25, 0, 0), 1 (0.5, 0, 0), 2 (1, 0,
// 0), 3 (0, 0.3, 0.4)
static void t_da_dir(kat_ctx* c, int p)
{
	static const float pos[4][3] = { { 0.25f, 0, 0 }, { 0.5f, 0, 0 }, { 1, 0, 0 }, { 0, 0.3f, 0.4f } };
	env_t e = default_env();
	e.ambient = 0;
	e.config1 &= ~BIT(24);
	config_value(&e, 0);
	light_t l = default_light();
	l.diffuse = l.spec1 = 0;
	l.spec0 = l.ambient = col10(255, 255, 255);
	memcpy(l.pos, pos[p], sizeof(l.pos));
	l.directional = true;
	l.dist_scale = 0.25f;
	l.dist_bias = 0.0f;
	one_light(&e, &l);
	lut_identity(LUT_DA + 0, true);
	draw_lit(c, false);
}

// Reflection LUTs of a configuration, RR 0.4, RG 0.6 and RB 0.8 on a white specular 1. Column i has the enables of RR,
// RG and RB in bits 0, 1 and 2 of i
static void t_config_reflection(kat_ctx* c, int p)
{
	light_t l = default_light();
	l.pos[0] = 0.3f, l.pos[1] = 0.4f, l.pos[2] = 0.85f;
	l.directional = true;
	l.spec0 = 0;
	l.spec1 = col10(250, 250, 250);
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	kat_tev_replace(SRC_FRAG_SECONDARY);
	lut_const(LUT_RR, 0.4f);
	lut_const(LUT_RG, 0.6f);
	lut_const(LUT_RB, 0.8f);
	for (int i = 0; i < 8; i++)
	{
		env_t e = default_env();
		config_value(&e, CONFIGS[p]);
		e.config1 &= ~((i & 1 ? BIT(22) : 0) | (i & 2 ? BIT(21) : 0) | (i & 4 ? BIT(20) : 0));
		one_light(&e, &l);
		flat_quad(c, -1 + i / 4.0f, -1, -0.75f + i / 4.0f, 1);
	}
}

// The input value CP in a configuration, on D0 (left half) and on the spot LUT (right half), white where it has no such
// LUT
static void t_config_cp(kat_ctx* c, int p)
{
	light_t l = default_light();
	l.diffuse = l.spec1 = l.ambient = 0;
	l.spec0 = col10(255, 255, 255);
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 64, 32, KAT_CLEAR, 0);
	kat_tev_replace(SRC_FRAG_SECONDARY);
	lut_identity(LUT_D0, false);
	lut_identity(LUT_SP + 0, false);
	for (int half = 0; half < 2; half++)
	{
		env_t e = default_env();
		config_value(&e, CONFIGS[p]);
		e.ambient = 0;
		e.config1 &= ~(half ? BIT(8) : BIT(16));
		e.select = (IN_CP << 0) | (IN_CP << 8);
		one_light(&e, &l);
		draw_half(c, half - 1, false);
	}
}

static void t_cp_1d4(kat_ctx* c, int p)
{
	(void)p;
	reg_1d4 = 1;
	for (u32 i = 0; i < INPUT_COUNT; i++)
		if (strcmp(INPUTS[i].name, "lut.input_value.d0.cp") == 0)
			t_input(c, i);
	reg_1d4 = 0;
	reg(GPUREG_01D4, 0);
}

// The distance a draw leaves for configuration 8, whose own is 0.35. After a draw in configuration 0 at 0.2, p 0 the
// same at 0.5 with the attenuation disabled, 1 at 0.5 with lighting disabled, 2 with light 0 at 0.5 and then light 1 at
// 0.8
static void t_kept_draw(kat_ctx* c, int p)
{
	distance_setup(c);
	distance_quad(c, 0, 0.2f, -1, -1, 1, 1);
	env_t e = default_env();
	config_value(&e, 0);
	if (p > 0)
		e.config1 &= ~(BIT(24) | BIT(25));
	light_t l = default_light();
	l.pos[0] = l.pos[1] = 0, l.pos[2] = 0.5f - 1;
	l.dist_scale = 1;
	if (p == 2)
	{
		e.num = 2;
		one_light(&e, &l);
		l.pos[2] = 0.8f - 1;
		light_set(1, &l);
	}
	else
		one_light(&e, &l);
	if (p == 1)
		reg(GPUREG_LIGHTING_ENABLE1, 1);
	flat_quad(c, -1, -1, 1, 1);
	gpu_submit(c);
	distance_quad(c, 8, 0.35f, -1, -1, 1, 1);
}

// The tests of INPUTS whose id starts with prefix (after "light.")
static void add_inputs(const char* prefix)
{
	char id[KAT_ID_LEN];
	for (u32 i = 0; i < INPUT_COUNT; i++)
		if (strncmp(INPUTS[i].name, prefix, strlen(prefix)) == 0)
		{
			snprintf(id, sizeof(id), "light.%s", INPUTS[i].name);
			kat_add(id, t_input, i);
		}
}

void kat_register_light(void)
{
	char id[KAT_ID_LEN];
	// Light 0 alone with every LUT disabled unless listed otherwise
	static const char* diffuse[6] = { "directional", "positional", "one_sided_back", "two_sided_back",
	                                  "colors_beyond_255", "disabled" };
	for (int i = 0; i < 6; i++)
	{
		snprintf(id, sizeof(id), "light.basic.%s", diffuse[i]);
		kat_add(id, t_diffuse, i);
	}
	// The global ambient with lights of no colour of their own
	static const char* ambient[4] = { "light0", "light1", "lights_1_0", "lights_1_2" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "light.ambient.%s", ambient[i]);
		kat_add(id, t_ambient, i);
	}
	// Light i of n with its own position and colours, D0 NH and the spot SP on for odd lights, a shuffled permutation
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "light.lights.%d", i + 1);
		kat_add(id, t_count, i);
	}
	kat_add("light.lights.8_spot_distance", t_count_spot_dist, 0);
	kat_add("light.lights.repeated", t_count, 8);
	// D0 on NH and D1 on VH
	static const char* spec[4] = { "geo_factor0", "geo_factor1", "geo_factor_both", "clamp_highlights" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "light.specular.%s", spec[i]);
		kat_add(id, t_specular, i);
	}
	static const char* alpha[4] = { "primary", "secondary", "both", "last_light" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "light.fresnel_alpha.%s", alpha[i]);
		kat_add(id, t_alpha, i);
	}
	for (int i = 0; i < 16; i++)
	{
		snprintf(id, sizeof(id), "light.config.luts.%s%u", i < 8 ? "" : "mode", (unsigned)CONFIGS[i]);
		kat_add(id, t_config_luts, i);
	}
	// Every LUT on, with the inputs D0 NH, D1 VH, SP SP, FR NV, RB LN, RG NH and RR VH
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "light.config.surface.%u", (unsigned)CONFIGS[i]);
		kat_add(id, t_config, i);
	}
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "light.config.reflection.%u", (unsigned)CONFIGS[i]);
		kat_add(id, t_config_reflection, i);
	}
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "light.config.cp_input.%u", (unsigned)CONFIGS[i]);
		kat_add(id, t_config_cp, i);
	}
	// One LUT on one input
	static const char* luts[7] = { "d0", "d1", "fr", "rb", "rg", "rr", "sp" };
	static const char* inputs[IN_COUNT] = { "nh", "vh", "nv", "ln", "sp", "cp" };
	for (int i = 0; i < 7 * IN_COUNT; i++)
	{
		snprintf(id, sizeof(id), "light.lut.input.%s.%s", luts[i / IN_COUNT], inputs[i % IN_COUNT]);
		kat_add(id, t_lut, i);
		for (int k = IN_COUNT; i == IN_COUNT - 1 && k < 8; k++)
		{
			snprintf(id, sizeof(id), "light.lut.input.d0.mode%d", k);
			kat_add(id, t_lut_input, k);
		}
	}
	// An identity or saw LUT shows its input
	add_inputs("lut.input_value.d0.");
	kat_add("light.lut.input_value.d0.cp_1d4_1", t_cp_1d4, 0);
	add_inputs("lut.input_value.fr.");
	add_inputs("lut.input_value.sp.");
	for (int i = 0; i < 14; i++)
	{
		snprintf(id, sizeof(id), "light.lut.abs.%s%s", luts[i % 7], i >= 7 ? "_two_sided" : "");
		kat_add(id, t_lut_abs, i);
	}
	// Scale 1x is light.lut.input.d0.nh
	static const char* scales[6] = { "1x", "2x", "4x", "8x", "quarter", "half" };
	for (int i = 1; i < 6; i++)
	{
		snprintf(id, sizeof(id), "light.lut.scale.%s", scales[i]);
		kat_add(id, t_lut_scale, i);
	}
	for (int i = 6; i < 8; i++)
	{
		snprintf(id, sizeof(id), "light.lut.scale.mode%u", (unsigned)SCALES[i]);
		kat_add(id, t_lut_scale, i);
	}
	static const u8 curve_seeds[7] = { 0, 1, 3, 4, 5, 6, 8 };
	for (int i = 0; i < 7; i++)
	{
		snprintf(id, sizeof(id), "light.lut.contents.curve.%s", luts[i]);
		kat_add(id, t_lut_curve, KAT_P(i, curve_seeds[i]));
		// The same image as d0
		if (i == 0)
			kat_add("light.lut.contents.curve.d0_ports", t_lut_ports, KAT_P(0, curve_seeds[0]));
	}
	kat_add("light.lut.contents.noise", t_lut_noise, KAT_P(0, 0));
	// RR 0.25, RG 0.5 and RB 0.75 while disabled, every other LUT 1
	static const char* refl[5] = { "bit20", "bit21", "bit22", "all", "none" };
	for (int i = 0; i < 5; i++)
	{
		snprintf(id, sizeof(id), "light.lut.enable.reflection.%s", refl[i]);
		kat_add(id, t_refl, i);
	}
	// The spot LUT at 0.5, named by CONFIG1 bit 18 and light 0's spot bit 8
	static const char* spot[4] = { "b18_0_b8_0", "b18_0_b8_1", "b18_1_b8_0", "b18_1_b8_1" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "light.lut.enable.spot.%s", spot[i]);
		kat_add(id, t_lut_enable, 2 + i);
	}
	kat_add("light.lut.enable.spot_bit31.on", t_spot_value, 0);
	kat_add("light.lut.enable.spot_bit31.off", t_lut_enable, 7);
	static const u8 values[3] = { 25, 75, 100 };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "light.lut.enable.spot_bit31.value_%d", values[i]);
		kat_add(id, t_spot_value, values[i]);
	}

	// What a LUT disabled in CONFIG1 reads, with constant LUTs
	static const char* disabled[2] = { "nothing_uploaded", "uploaded_while_disabled" };
	for (int i = 0; i < 2; i++)
	{
		snprintf(id, sizeof(id), "light.lut.disabled.%s", disabled[i]);
		kat_add(id, t_lut_enable, i);
	}
	kat_add("light.lut.disabled.each", t_disabled_each, 0);
	static const u8 tables[10] = { 2, 7, 24, 25, 26, 27, 28, 29, 30, 31 };
	for (int i = 0; i < 10; i++)
	{
		snprintf(id, sizeof(id), "light.lut.table.mode%d", tables[i]);
		kat_add(id, t_table_mode, tables[i]);
	}
	// Distance attenuation, on light 0 from its own LUT (table 16) in configuration 0 unless listed otherwise
	static const char* dist[3] = { "curve.plain", "curve.bias", "directional.curve" };
	for (int i = 0; i < 2; i++)
	{
		snprintf(id, sizeof(id), "light.distance.%s", dist[i]);
		kat_add(id, t_dist, i);
	}
	add_inputs("distance.input.");
	for (u32 i = 0; i < DA_LIGHT_COUNT; i++)
	{
		snprintf(id, sizeof(id), "light.distance.%s", DA_LIGHTS[i].name);
		kat_add(id, t_da_light, i);
	}
	kat_add("light.distance.directional.curve", t_dist, 2);
	add_inputs("distance.directional.");
	static const char* da_dir[4] = { "x025", "x05", "x1", "yz05" };
	for (int i = 0; i < 4; i++)
	{
		snprintf(id, sizeof(id), "light.distance.directional.%s", da_dir[i]);
		kat_add(id, t_da_dir, i);
	}
	static const char* da_vertex[3] = { "order0", "order1", "directional" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "light.distance.vertex.%s", da_vertex[i]);
		kat_add(id, t_da_vertex, i);
	}
	for (u32 i = 0; i < DA_OTHER_COUNT; i++)
	{
		snprintf(id, sizeof(id), "light.distance.light.%s", DA_OTHER[i].name);
		kat_add(id, t_da_other, i);
	}
	// Which configurations compute a distance
	for (int i = 0; i < 7; i++)
	{
		snprintf(id, sizeof(id), "light.distance.config.%u", (unsigned)CONFIGS[i]);
		kat_add(id, t_distance_config, i);
	}
	for (int i = 0; i < 16; i++)
	{
		snprintf(id, sizeof(id), "light.distance.kept.%s%u", i < 8 ? "" : "mode", (unsigned)CONFIGS[i]);
		kat_add(id, t_distance_kept, i);
	}
	static const char* kept[3] = { "attenuation_off", "lighting_off", "last_light" };
	for (int i = 0; i < 3; i++)
	{
		snprintf(id, sizeof(id), "light.distance.kept.%s", kept[i]);
		kat_add(id, t_kept_draw, i);
	}

	// From a shape texture, D0 on
	static const char* bump[7] = { "normal",      "normal_no_renorm", "tangent", "normal_tex1",
	                               "normal_tex2", "unit3",            "mode3" };
	for (int i = 0; i < 7; i++)
	{
		snprintf(id, sizeof(id), "light.bump.%s", bump[i]);
		kat_add(id, t_bump, i);
	}
	// The input value of D0 with a map of one colour
	add_inputs("bump.lut_input.");
	static const char* shadow[8] = { "primary",        "secondary", "invert", "alpha",
	                                 "light_excluded", "tex1",      "tex2",   "unit3" };
	for (int i = 0; i < 8; i++)
	{
		snprintf(id, sizeof(id), "light.shadow.%s", shadow[i]);
		kat_add(id, t_shadow, i);
	}
	kat_add("light.shadow.alpha_light_excluded", t_shadow, 8);
}
