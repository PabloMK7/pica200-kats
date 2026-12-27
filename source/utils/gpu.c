// Raw PICA command lists, with the baseline state, target, programs, vertices, submission and readback
#include <stdio.h>
#include <string.h>
#include "kat.h"
#include "vsasm.h"
#include "gs_fixed_shbin.h"
#include "gs_point_shbin.h"
#include "gs_variable_shbin.h"
#include "vs_attr_shbin.h"
#include "vs_pass_shbin.h"

#define CMDBUF_WORDS (256 * 1024 / 4)
#define VTX_POOL 4096
#define RAW_POOL (64 * 1024)
#define TEX_POOL (2 * 1024 * 1024)
#define SIDE_POOL (64 * 1024)
#define GUARD_BYTES 256
#define GUARD_WORD 0x5AC396E1u
#define TARGET_BYTES (KAT_MAX_DIM * KAT_MAX_DIM * 4)
#define BUFFER_BASE_PADDR 0x18000000

static u32* cmdbuf;
static kat_vtx* vtx_pool;
static u8* raw_pool;
static u8* tex_pool; // TEX_POOL for VRAM bank A, then SIDE_POOL for bank B, then SIDE_POOL that stays in FCRAM
static bool use_vram; // for textures and targets
static u8* color_block; // guard, buffer, guard
static u8* depth_block;
static u8* color_buf;
static u8* depth_buf;
static bool is_azahar;
static LightEvent p3d_event;
static s64 p3d_timeout_ns = 1000000000;
static u32 reset_count;
// reset_on_timeout. Without it a timeout stops the run
static bool auto_reset;

static DVLB_s* dvlb[PROG_COUNT];
static shaderProgram_s progs[PROG_COUNT];

static const u8 color_size_code[] = { 2, 1, 0, 0, 0 };

u32 f24(float f)
{
	return f32tof24(f);
}

s64 host_ns(void)
{
	s64 out = 0;
	if (!is_azahar || R_FAILED(svcGetSystemInfo(&out, 0x20000, 1)))
		return -1;
	return out;
}

bool on_azahar(void)
{
	return is_azahar;
}

static void fill_guards(u8* block)
{
	u32* lo = (u32*)block;
	u32* hi = (u32*)(block + GUARD_BYTES + TARGET_BYTES);
	for (u32 i = 0; i < GUARD_BYTES / 4; i++)
		lo[i] = hi[i] = GUARD_WORD;
}

static bool check_guards(const u8* block)
{
	const u32* lo = (const u32*)block;
	const u32* hi = (const u32*)(block + GUARD_BYTES + TARGET_BYTES);
	for (u32 i = 0; i < GUARD_BYTES / 4; i++)
		if (lo[i] != GUARD_WORD || hi[i] != GUARD_WORD)
			return false;
	return true;
}

bool gpu_guards_ok(void)
{
	return check_guards(color_block) && check_guards(depth_block);
}

static void p3d_done(void* arg)
{
	(void)arg;
	LightEvent_Signal(&p3d_event);
}

void gpu_set_timeout_ms(u32 ms)
{
	p3d_timeout_ns = (s64)ms * 1000000;
}

bool gpu_auto_reset(void)
{
	return auto_reset;
}

void gpu_set_auto_reset(bool on)
{
	auto_reset = on;
}

u32 gpu_reset_count(void)
{
	return reset_count;
}

void gpu_reset_count_clear(void)
{
	reset_count = 0;
}

// GSP's ResetGpuCore resets the GPU through pdn:g, initialises its registers again and leaves both screens forced
// black. Every register the tests use is written again by the next baseline and target
static bool restore_draw_func;

Result gpu_reset(void)
{
	const Result res = GSPGPU_ResetGpuCore();
	// The reset leaves START_DRAW_FUNC0 at 0 (drawing mode), and GSP does not set it back. Configuration writes in
	// drawing mode hang the GPU, so every later list sets it to 1 first, as libn3ds does after its own reset
	restore_draw_func = true;
	reset_count++;
	// Screens switched off and on too quickly flicker, and the LCD stays darker for a while
	for (int i = 0; i < 8; i++)
		gspWaitForVBlank();
	GSPGPU_SetLcdForceBlack(0);
	// After the wait, so that a late interrupt of the abandoned command list does not end the next one
	LightEvent_Clear(&p3d_event);
	return res;
}

bool gpu_vram(void)
{
	return use_vram;
}

// Games keep textures and render targets in VRAM, and so do the tests unless vram=0. The CPU cannot write VRAM on
// hardware, so it works on the FCRAM pools and each submit copies them to their VRAM mirrors and back.
static u8* vram_tex;
static u8* vram_tex_b;
static u8* vram_color;
static u8* vram_depth;
static LightEvent ppf_event;

static void ppf_done(void* arg)
{
	(void)arg;
	LightEvent_Signal(&ppf_event);
}

// The GPU address of p, in the VRAM mirror when p is in a pool that has one
u32 gpu_pa(const void* p)
{
	const u8* b = p;
	if (use_vram)
	{
		if (b >= tex_pool && b < tex_pool + TEX_POOL)
			return osConvertVirtToPhys(vram_tex + (b - tex_pool));
		if (b >= tex_pool + TEX_POOL && b < tex_pool + TEX_POOL + SIDE_POOL)
			return osConvertVirtToPhys(vram_tex_b + (b - tex_pool - TEX_POOL));
		if (b >= color_block && b < color_block + TARGET_BYTES + 2 * GUARD_BYTES)
			return osConvertVirtToPhys(vram_color + (b - color_block));
		if (b >= depth_block && b < depth_block + TARGET_BYTES + 2 * GUARD_BYTES)
			return osConvertVirtToPhys(vram_depth + (b - depth_block));
	}
	return osConvertVirtToPhys(p);
}

// A plain copy by the transfer engine, in 4 KiB lines with no gap. Size is a multiple of 16.
static bool copy_raw(const void* from, void* to, u32 size)
{
	const u32 dim = GX_BUFFER_DIM(4096 / 16, 0);
	LightEvent_Clear(&ppf_event);
	GX_TextureCopy((u32*)from, dim, (u32*)to, dim, size, GX_TRANSFER_RAW_COPY(1));
	return !LightEvent_WaitTimeout(&ppf_event, p3d_timeout_ns);
}

// The bytes of a texture pool a test hands to the GPU, what it used and a margin after it. Every test starts with the
// pools zeroed where earlier tests wrote, so what the GPU reads next to a texture (the 4-bit corruption of
// tex.mix4.corrupt) does not depend on the tests before
#define TEX_MARGIN 4096
static u32 pool_dirty[3];

static u32 tex_span(u32 used, u32 size)
{
	const u32 span = used ? (used + TEX_MARGIN + 15) & ~15u : 0;
	return span < size ? span : size;
}

static void pools_clean(void)
{
	static const u32 at[3] = { 0, TEX_POOL, TEX_POOL + SIDE_POOL };
	for (int i = 0; i < 3; i++)
		if (pool_dirty[i])
		{
			memset(tex_pool + at[i], 0, pool_dirty[i]);
			GSPGPU_FlushDataCache(tex_pool + at[i], pool_dirty[i]);
			pool_dirty[i] = 0;
		}
}

static void pools_mark(const kat_ctx* c)
{
	const u32 span[3] = { tex_span(c->tex_used, TEX_POOL), tex_span(c->tex_b_used, SIDE_POOL),
		                  tex_span(c->tex_f_used, SIDE_POOL) };
	for (int i = 0; i < 3; i++)
		if (span[i] > pool_dirty[i])
			pool_dirty[i] = span[i];
}

static void mirror_in(const kat_ctx* c)
{
	if (c->tex_used)
		copy_raw(tex_pool, vram_tex, tex_span(c->tex_used, TEX_POOL));
	if (c->tex_b_used)
		copy_raw(tex_pool + TEX_POOL, vram_tex_b, tex_span(c->tex_b_used, SIDE_POOL));
	copy_raw(color_block, vram_color, TARGET_BYTES + 2 * GUARD_BYTES);
	copy_raw(depth_block, vram_depth, TARGET_BYTES + 2 * GUARD_BYTES);
}

static void mirror_out(const kat_ctx* c)
{
	if (c->tex_used)
		copy_raw(vram_tex, tex_pool, tex_span(c->tex_used, TEX_POOL));
	if (c->tex_b_used)
		copy_raw(vram_tex_b, tex_pool + TEX_POOL, tex_span(c->tex_b_used, SIDE_POOL));
	copy_raw(vram_color, color_block, TARGET_BYTES + 2 * GUARD_BYTES);
	copy_raw(vram_depth, depth_block, TARGET_BYTES + 2 * GUARD_BYTES);
}

// Between two runs
void gpu_set_vram(bool on)
{
	if (on && !vram_tex)
	{
		vram_tex = vramAllocAt(TEX_POOL, VRAM_ALLOC_A);
		vram_tex_b = vramAllocAt(SIDE_POOL, VRAM_ALLOC_B);
		vram_color = vramAlloc(TARGET_BYTES + 2 * GUARD_BYTES);
		vram_depth = vramAlloc(TARGET_BYTES + 2 * GUARD_BYTES);
	}
	use_vram = on && vram_tex && vram_tex_b && vram_color && vram_depth;
}

void gpu_init(void)
{
	s64 id = 0;
	is_azahar = R_SUCCEEDED(svcGetSystemInfo(&id, 0x20000, 0)) && id != 0;

	cmdbuf = linearAlloc(CMDBUF_WORDS * 4);
	vtx_pool = linearAlloc(VTX_POOL * sizeof(kat_vtx));
	raw_pool = linearAlloc(RAW_POOL);
	tex_pool = linearAlloc(TEX_POOL + 2 * SIDE_POOL);
	color_block = linearAlloc(TARGET_BYTES + 2 * GUARD_BYTES);
	depth_block = linearAlloc(TARGET_BYTES + 2 * GUARD_BYTES);
	LightEvent_Init(&ppf_event, RESET_ONESHOT);
	gspSetEventCallback(GSPGPU_EVENT_PPF, ppf_done, NULL, false);
	color_buf = color_block + GUARD_BYTES;
	depth_buf = depth_block + GUARD_BYTES;
	LightEvent_Init(&p3d_event, RESET_ONESHOT);
	gspSetEventCallback(GSPGPU_EVENT_P3D, p3d_done, NULL, false);

	const struct { const u8* data; u32 size; } bins[PROG_COUNT] = {
		[PROG_PASS] = { vs_pass_shbin, vs_pass_shbin_size },
		[PROG_ATTR] = { vs_attr_shbin, vs_attr_shbin_size },
		[PROG_GS_POINT] = { gs_point_shbin, gs_point_shbin_size },
		[PROG_GS_VARIABLE] = { gs_variable_shbin, gs_variable_shbin_size },
		[PROG_GS_FIXED] = { gs_fixed_shbin, gs_fixed_shbin_size },
	};
	for (int i = 0; i < PROG_COUNT; i++)
	{
		dvlb[i] = DVLB_ParseFile((u32*)bins[i].data, bins[i].size);
		shaderProgramInit(&progs[i]);
		shaderProgramSetVsh(&progs[i], &dvlb[i]->DVLE[0]);
		if (i >= PROG_GS_POINT)
			shaderProgramSetGsh(&progs[i], &dvlb[i]->DVLE[1], i == PROG_GS_POINT ? 6 : 0);
	}
}

static void timer_start(kat_ctx* c)
{
	c->build_start = svcGetSystemTick();
	c->host_build_start = host_ns();
}

static void baseline(void)
{
	if (restore_draw_func)
		regm(GPUREG_START_DRAW_FUNC0, 1, 1);
	reg(GPUREG_FACECULLING_CONFIG, 0);
	reg(REG_FLAT_SHADING, 0);
	reg(REG_RASTER_PIXEL_MASK, 0);
	reg(GPUREG_SCISSORTEST_MODE, 0);
	reg(GPUREG_SCISSORTEST_POS, 0);
	reg(GPUREG_SCISSORTEST_DIM, 0);
	reg(REG_CLIPPLANE_ENABLE, 0);
	for (u32 i = 0; i < 4; i++)
		reg(REG_CLIPPLANE_X + i, 0);
	reg(GPUREG_DEPTHMAP_ENABLE, 1);
	reg(REG_DEPTHMAP_TRANSFORM_ENABLE, 1);
	reg(GPUREG_DEPTHMAP_SCALE, f24(-1.0f));
	reg(GPUREG_DEPTHMAP_OFFSET, f24(0.0f));
	regm(GPUREG_EARLYDEPTH_FUNC, 1, 0);
	regm(GPUREG_EARLYDEPTH_TEST1, 1, 0);
	reg(GPUREG_EARLYDEPTH_TEST2, 0);
	regm(GPUREG_EARLYDEPTH_DATA, 0x7, 0);

	// Texture units off, cache cleared after configuring them
	regm(GPUREG_TEXUNIT_CONFIG, 0xB, BIT(12));
	regm(GPUREG_TEXUNIT_CONFIG, 0x4, BIT(16));
	reg(GPUREG_TEXUNIT0_SHADOW, 1);
	reg(GPUREG_TEXUNIT0_TYPE, 0);
	for (u32 r = GPUREG_TEXUNIT0_BORDER_COLOR; r <= GPUREG_TEXUNIT0_ADDR6; r++)
		reg(r, 0);
	for (u32 r = GPUREG_TEXUNIT1_BORDER_COLOR; r <= GPUREG_TEXUNIT1_ADDR; r++)
		reg(r, 0);
	for (u32 r = GPUREG_TEXUNIT2_BORDER_COLOR; r <= GPUREG_TEXUNIT2_ADDR; r++)
		reg(r, 0);
	for (u32 r = REG_PROCTEX0; r <= REG_PROCTEX5; r++)
		reg(r, 0);

	// Stage 0 passes the primary colour, the others the previous stage
	static const u32 tev[6] = { GPUREG_TEXENV0_SOURCE, GPUREG_TEXENV1_SOURCE, GPUREG_TEXENV2_SOURCE,
	                            GPUREG_TEXENV3_SOURCE, GPUREG_TEXENV4_SOURCE, GPUREG_TEXENV5_SOURCE };
	for (int i = 0; i < 6; i++)
	{
		const u32 src = i == 0 ? 0x00000000 : 0x000F000F;
		reg(tev[i] + 0, src);
		reg(tev[i] + 1, 0);
		reg(tev[i] + 2, 0);
		reg(tev[i] + 3, 0);
		reg(tev[i] + 4, 0);
	}
	regm(GPUREG_TEXENV_UPDATE_BUFFER, 0x7, 0);
	reg(GPUREG_TEXENV_BUFFER_COLOR, 0);
	reg(GPUREG_FOG_COLOR, 0);
	reg(GPUREG_GAS_ATTENUATION, 0);
	reg(GPUREG_GAS_ACCMAX, 0);
	reg(GPUREG_GAS_LIGHT_XY, 0);
	reg(GPUREG_GAS_LIGHT_Z, 0);
	reg(GPUREG_GAS_LIGHT_Z_COLOR, 0);

	// Blending enabled as a plain copy
	regm(GPUREG_COLOR_OPERATION, 0x7, 0xE40100);
	reg(GPUREG_BLEND_FUNC, 0x01010000);
	reg(GPUREG_LOGIC_OP, 3);
	reg(GPUREG_BLEND_COLOR, 0);
	reg(GPUREG_FRAGOP_ALPHA_TEST, 0);
	reg(GPUREG_STENCIL_TEST, 0);
	reg(GPUREG_STENCIL_OP, 0);
	reg(GPUREG_DEPTH_COLOR_MASK, (GPU_ALWAYS << 4) | (0xF << 8));
	regm(GPUREG_GAS_DELTAZ_DEPTH, 0x8, (u32)GPU_MAKEGASDEPTHFUNC(GPU_ALWAYS) << 24);
	reg(GPUREG_FRAGOP_SHADOW, f32tof16(1.0f) | (f32tof16(-0.0f) << 16));

	reg(GPUREG_LIGHTING_ENABLE0, 0);
	reg(GPUREG_LIGHTING_ENABLE1, 1);
}

static const u32 tev_regs[6] = { GPUREG_TEXENV0_SOURCE, GPUREG_TEXENV1_SOURCE, GPUREG_TEXENV2_SOURCE,
                                 GPUREG_TEXENV3_SOURCE, GPUREG_TEXENV4_SOURCE, GPUREG_TEXENV5_SOURCE };

void kat_tev(u32 stage, u32 sources, u32 operands, u32 funcs, u32 color, u32 scales)
{
	const u32 r = tev_regs[stage];
	reg(r + 0, sources);
	reg(r + 1, operands);
	reg(r + 2, funcs);
	reg(r + 3, color);
	reg(r + 4, scales);
}

void kat_tev_replace(u32 src)
{
	kat_tev(0, TEV_SRC(src, 0, 0, src, 0, 0), 0, 0, 0, 0);
}

void gpu_begin(kat_ctx* c)
{
	GPUCMD_SetBuffer(cmdbuf, CMDBUF_WORDS, 0);
	memset(&c->time, 0, sizeof(c->time));
	c->vtx_used = 0;
	c->raw_used = 0;
	c->tex_used = 0;
	c->tex_b_used = 0;
	c->tex_f_used = 0;
	c->tex_place = KAT_TEX_BANK_A;
	c->tex_skew = 0;
	c->read_depth = false;
	c->block32 = false;
	c->timed_out = false;
	pools_clean();
	timer_start(c);
	baseline();
}

static u32 color_bytes(u32 fmt)
{
	return fmt == KAT_RGBA8 ? 4 : fmt == KAT_RGB8 ? 3 : 2;
}

static u32 depth_bytes(u32 fmt)
{
	return fmt == KAT_D16 ? 2 : fmt == KAT_D24 ? 3 : 4;
}

static void fill(u8* buf, u32 bytes, u32 value, u32 bpp)
{
	for (u32 i = 0; i + bpp <= bytes; i += bpp)
		for (u32 b = 0; b < bpp; b++)
			buf[i + b] = value >> (8 * b);
}

void kat_target(kat_ctx* c, u32 color_fmt, u32 depth_fmt, u32 w, u32 h, u32 color_fill, u32 depth_fill)
{
	c->color_fmt = color_fmt;
	c->depth_fmt = depth_fmt;
	c->width = w;
	c->height = h;
	const bool depth = depth_fmt != KAT_NO_DEPTH;

	fill_guards(color_block);
	fill_guards(depth_block);
	if (color_fill == KAT_CLEAR)
	{
		static const u32 clear[5] = { KAT_CLEAR, 0x404040, 0x4210, 0x4208, 0x4444 };
		color_fill = clear[color_fmt];
	}
	fill(color_buf, w * h * color_bytes(color_fmt), color_fill, color_bytes(color_fmt));
	if (depth)
		fill(depth_buf, w * h * depth_bytes(depth_fmt), depth_fill, depth_bytes(depth_fmt));
	GSPGPU_FlushDataCache(color_block, TARGET_BYTES + 2 * GUARD_BYTES);
	GSPGPU_FlushDataCache(depth_block, TARGET_BYTES + 2 * GUARD_BYTES);

	reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	const u32 dim = 0x01000000 | ((h - 1) << 12) | w;
	reg(GPUREG_DEPTHBUFFER_LOC, depth ? gpu_pa(depth_buf) >> 3 : 0);
	reg(GPUREG_COLORBUFFER_LOC, gpu_pa(color_buf) >> 3);
	reg(GPUREG_FRAMEBUFFER_DIM, dim);
	reg(GPUREG_RENDERBUF_DIM, dim);
	reg(GPUREG_DEPTHBUFFER_FORMAT, depth ? depth_fmt : 0);
	reg(GPUREG_COLORBUFFER_FORMAT, color_size_code[color_fmt] | (color_fmt << 16));
	reg(GPUREG_FRAMEBUFFER_BLOCK32, 0);
	reg(GPUREG_COLORBUFFER_READ, 0xF);
	reg(GPUREG_COLORBUFFER_WRITE, 0xF);
	reg(GPUREG_DEPTHBUFFER_READ, depth ? 3 : 0);
	reg(GPUREG_DEPTHBUFFER_WRITE, depth ? 3 : 0);

	reg(GPUREG_VIEWPORT_WIDTH, f24(w / 2.0f));
	reg(GPUREG_VIEWPORT_INVW, f32tof31(2.0f / w) << 1);
	reg(GPUREG_VIEWPORT_HEIGHT, f24(h / 2.0f));
	reg(GPUREG_VIEWPORT_INVH, f32tof31(2.0f / h) << 1);
	reg(GPUREG_VIEWPORT_XY, 0);
}

// Output map of the pass-through program, o0 position, o1 colour, o2 tc0 (u, v, -, w), o3 tc1 and tc2, o4 quaternion,
// o5 view
static const u32 pass_outmap[7] = { 0x03020100, 0x0B0A0908, 0x101F0D0C, 0x17160F0E,
                                    0x07060504, 0x1F141312, 0x1F1F1F1F };

void kat_program(kat_ctx* c, int prog)
{
	(void)c;
	const bool gs = prog >= PROG_GS_POINT;
	shaderProgramConfigure(&progs[prog], true, gs);
	if (!gs)
	{
		reg(GPUREG_SH_OUTMAP_TOTAL, 6);
		for (int i = 0; i < 7; i++)
			reg(GPUREG_SH_OUTMAP_O0 + i, pass_outmap[i]);
		reg(GPUREG_VSH_OUTMAP_MASK, 0x3F);
		reg(GPUREG_VSH_OUTMAP_TOTAL1, 5);
		reg(GPUREG_VSH_OUTMAP_TOTAL2, 5);
		regm(GPUREG_PRIMITIVE_CONFIG, 0x1, 5);
		reg(GPUREG_SH_OUTATTR_MODE, 1);
		reg(GPUREG_SH_OUTATTR_CLOCK, 0x01010703);
	}
}

void kat_std_attribs(void)
{
	const u32 n = 6;
	u32 fmt_lo = 0;
	for (u32 i = 0; i < n; i++)
		fmt_lo |= GPU_ATTRIBFMT(i, 4, GPU_FLOAT);
	const u32 fmt_hi = ((0xFFFu << 16) & ~(((1u << n) - 1) << 16)) | ((n - 1) << 28);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_LOW, fmt_lo);
	reg(GPUREG_ATTRIBBUFFERS_FORMAT_HIGH, fmt_hi);
	regm(GPUREG_VSH_INPUTBUFFER_CONFIG, 0xB, 0xA0000000 | (n - 1));
	reg(GPUREG_VSH_NUM_ATTR, n - 1);
	reg(GPUREG_VSH_ATTRIBUTES_PERMUTATION_LOW, 0x543210);
	reg(GPUREG_VSH_ATTRIBUTES_PERMUTATION_HIGH, 0);

	reg(GPUREG_ATTRIBBUFFERS_LOC, BUFFER_BASE_PADDR >> 3);
	for (u32 b = 0; b < 12; b++)
	{
		const bool used = b == 0;
		reg(GPUREG_ATTRIBBUFFER0_OFFSET + 3 * b, used ? osConvertVirtToPhys(vtx_pool) - BUFFER_BASE_PADDR : 0);
		reg(GPUREG_ATTRIBBUFFER0_CONFIG1 + 3 * b, used ? 0x543210 : 0);
		reg(GPUREG_ATTRIBBUFFER0_CONFIG2 + 3 * b, used ? (sizeof(kat_vtx) << 16) | (n << 28) : 0);
	}
}

void kat_uniform_f(u32 index, float x, float y, float z, float w)
{
	union { float f[4]; u32 u[4]; } v = { { w, z, y, x } };
	reg(GPUREG_VSH_FLOATUNIFORM_CONFIG, 0x80000000 | index);
	GPUCMD_AddWrites(GPUREG_VSH_FLOATUNIFORM_DATA, v.u, 4);
}

void kat_uniform_bools(u16 bools)
{
	reg(GPUREG_VSH_BOOLUNIFORM, 0x7FFF0000 | bools);
}

void kat_uniform_int(u32 index, u8 count, u8 start, u8 step)
{
	reg(GPUREG_VSH_INTUNIFORM_I0 + index, count | (start << 8) | (step << 16));
}

static void send_words(u32 config, u32 data, u32 offset, const u32* words, u32 n)
{
	reg(config, offset);
	for (u32 i = 0; i < n; i += 128)
		GPUCMD_AddWrites(data, words + i, n - i < 128 ? n - i : 128);
}

void kat_gs_upload(const vsasm* a)
{
	send_words(GPUREG_GSH_CODETRANSFER_CONFIG, GPUREG_GSH_CODETRANSFER_DATA, 0, a->code, a->n);
	reg(GPUREG_GSH_CODETRANSFER_END, 1);
	send_words(GPUREG_GSH_OPDESCS_CONFIG, GPUREG_GSH_OPDESCS_DATA, 0, a->desc, a->nd);
	reg(GPUREG_GSH_ENTRYPOINT, 0x7FFF0000);
}

void kat_gs_uniform_f(u32 index, float x, float y, float z, float w)
{
	union { float f[4]; u32 u[4]; } v = { { w, z, y, x } };
	reg(GPUREG_GSH_FLOATUNIFORM_CONFIG, 0x80000000 | index);
	GPUCMD_AddWrites(GPUREG_GSH_FLOATUNIFORM_DATA, v.u, 4);
}

void kat_gs_uniform_bools(u16 bools)
{
	reg(GPUREG_GSH_BOOLUNIFORM, 0x7FFF0000 | bools);
}

void kat_gs_uniform_int(u32 index, u8 count, u8 start, u8 step)
{
	reg(GPUREG_GSH_INTUNIFORM_I0 + index, count | (start << 8) | (step << 16));
}

void kat_vs_upload(const vsasm* a)
{
	send_words(GPUREG_VSH_CODETRANSFER_CONFIG, GPUREG_VSH_CODETRANSFER_DATA, 0, a->code, a->n);
	reg(GPUREG_VSH_CODETRANSFER_END, 1);
	send_words(GPUREG_VSH_OPDESCS_CONFIG, GPUREG_VSH_OPDESCS_DATA, 0, a->desc, a->nd);
	reg(GPUREG_VSH_ENTRYPOINT, 0x7FFF0000);
}

void* kat_raw_alloc(kat_ctx* c, u32 bytes)
{
	const u32 at = (c->raw_used + 15) & ~15u;
	if (at + bytes > RAW_POOL)
		svcBreak(USERBREAK_PANIC);
	c->raw_used = at + bytes;
	memset(raw_pool + at, 0, bytes);
	return raw_pool + at;
}

void kat_tex_place(kat_ctx* c, u32 place, u32 skew)
{
	c->tex_place = place;
	c->tex_skew = skew;
}

u8* kat_tex_pool_alloc(kat_ctx* c, u32 bytes)
{
	// Texture addresses are in units of 8 bytes. Cube faces share the upper bits, so all six come from one pool
	u32* used = c->tex_place == KAT_TEX_BANK_B ? &c->tex_b_used
	            : c->tex_place == KAT_TEX_FCRAM ? &c->tex_f_used
	                                            : &c->tex_used;
	const u32 size = c->tex_place == KAT_TEX_BANK_A ? TEX_POOL : SIDE_POOL;
	const u32 base = c->tex_place == KAT_TEX_BANK_B ? TEX_POOL
	                 : c->tex_place == KAT_TEX_FCRAM ? TEX_POOL + SIDE_POOL
	                                                 : 0;
	const u32 at = ((*used + 127) & ~127u) + c->tex_skew;
	if (at + bytes > size)
		svcBreak(USERBREAK_PANIC);
	*used = at + bytes;
	return tex_pool + base + at;
}

u32 kat_raw_offset(const void* p)
{
	return osConvertVirtToPhys(p) - BUFFER_BASE_PADDR;
}

void kat_draw_elements(kat_ctx* c, u32 prim, u32 count, bool u16_indices, const void* indices)
{
	(void)c;
	regm(GPUREG_PRIMITIVE_CONFIG, 2, prim != GPU_TRIANGLES ? prim : GPU_GEOMETRY_PRIM);
	reg(GPUREG_RESTART_PRIMITIVE, 1);
	reg(GPUREG_INDEXBUFFER_CONFIG, kat_raw_offset(indices) | ((u32)u16_indices << 31));
	reg(GPUREG_NUMVERTICES, count);
	reg(GPUREG_VERTEX_OFFSET, 0);
	if (prim == GPU_TRIANGLES)
	{
		regm(GPUREG_GEOSTAGE_CONFIG, 2, 0x100);
		regm(GPUREG_GEOSTAGE_CONFIG2, 2, 0x100);
	}
	regm(GPUREG_START_DRAW_FUNC0, 1, 0);
	reg(GPUREG_DRAWELEMENTS, 1);
	regm(GPUREG_START_DRAW_FUNC0, 1, 1);
	if (prim == GPU_TRIANGLES)
	{
		regm(GPUREG_GEOSTAGE_CONFIG, 2, 0);
		regm(GPUREG_GEOSTAGE_CONFIG2, 2, 0);
	}
	reg(GPUREG_VTX_FUNC, 1);
	regm(GPUREG_PRIMITIVE_CONFIG, 0x8, 0);
	regm(GPUREG_PRIMITIVE_CONFIG, 0x8, 0);
}

kat_vtx* kat_vtx_alloc(kat_ctx* c, int count, u32* first)
{
	if (c->vtx_used + count > VTX_POOL)
		svcBreak(USERBREAK_PANIC);
	*first = c->vtx_used;
	c->vtx_used += count;
	return vtx_pool + *first;
}

void kat_draw_arrays(kat_ctx* c, u32 prim, u32 first, u32 count)
{
	reg(GPUREG_RESTART_PRIMITIVE, 1);
	kat_draw_arrays_continue(c, prim, first, count);
}

void kat_draw_arrays_continue(kat_ctx* c, u32 prim, u32 first, u32 count)
{
	(void)c;
	regm(GPUREG_PRIMITIVE_CONFIG, 2, prim);
	reg(GPUREG_INDEXBUFFER_CONFIG, 0x80000000);
	reg(GPUREG_NUMVERTICES, count);
	reg(GPUREG_VERTEX_OFFSET, first);
	regm(GPUREG_GEOSTAGE_CONFIG2, 1, 1);
	regm(GPUREG_START_DRAW_FUNC0, 1, 0);
	reg(GPUREG_DRAWARRAYS, 1);
	regm(GPUREG_START_DRAW_FUNC0, 1, 1);
	regm(GPUREG_GEOSTAGE_CONFIG2, 1, 0);
	reg(GPUREG_VTX_FUNC, 1);
}

static void set_vtx(kat_vtx* v, float x, float y, float z, const float col[4], float u, float t)
{
	memset(v, 0, sizeof(*v));
	v->pos[0] = x;
	v->pos[1] = y;
	v->pos[2] = z;
	v->pos[3] = 1.0f;
	memcpy(v->col, col, sizeof(v->col));
	v->tc0[0] = u;
	v->tc0[1] = t;
	v->tc0[3] = 1.0f;
	v->tc12[0] = u;
	v->tc12[1] = t;
	v->tc12[2] = u;
	v->tc12[3] = t;
	v->quat[3] = 1.0f;
	v->view[2] = 1.0f;
}

void kat_quad4(kat_ctx* c, float x0, float y0, float x1, float y1, float z, const float col[4][4])
{
	u32 first;
	kat_vtx* v = kat_vtx_alloc(c, 6, &first);
	// Corners 0 bottom left, 1 bottom right, 2 top right, 3 top left, as two counter-clockwise triangles
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	const float xs[4] = { x0, x1, x1, x0 }, ys[4] = { y0, y0, y1, y1 };
	const float us[4] = { 0, 1, 1, 0 }, ts[4] = { 0, 0, 1, 1 };
	for (int i = 0; i < 6; i++)
	{
		const int k = order[i];
		set_vtx(&v[i], xs[k], ys[k], z, col[k], us[k], ts[k]);
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

void kat_quad(kat_ctx* c, float x0, float y0, float x1, float y1, float z, const float col[4])
{
	const float cols[4][4] = {
		{ col[0], col[1], col[2], col[3] }, { col[0], col[1], col[2], col[3] },
		{ col[0], col[1], col[2], col[3] }, { col[0], col[1], col[2], col[3] },
	};
	kat_quad4(c, x0, y0, x1, y1, z, cols);
}

// A quad with explicit texture coordinates per corner (0 bottom left, 1 bottom right, 2 top right, 3 top left)
void kat_draw_tc(kat_ctx* c, float x0, float y0, float x1, float y1, const kat_quad_tc* q)
{
	static const int order[6] = { 0, 1, 2, 0, 2, 3 };
	const float xs[4] = { x0, x1, x1, x0 }, ys[4] = { y0, y0, y1, y1 };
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
		memcpy(v[i].tc0, q->tc0[k], 16);
		memcpy(v[i].tc12, q->tc12[k], 16);
		v[i].quat[3] = 1.0f;
		v[i].view[2] = 1.0f;
	}
	kat_draw_arrays(c, GPU_TRIANGLES, first, 6);
}

// Texture coordinates u0..u1, v0..v1 on every set, w = 1
void kat_quad_uv(kat_quad_tc* q, float u0, float v0, float u1, float v1)
{
	const float us[4] = { u0, u1, u1, u0 }, vs[4] = { v0, v0, v1, v1 };
	for (int k = 0; k < 4; k++)
	{
		const float tc0[4] = { us[k], vs[k], 0, 1 }, tc12[4] = { us[k], vs[k], us[k], vs[k] };
		memcpy(q->tc0[k], tc0, 16);
		memcpy(q->tc12[k], tc12, 16);
	}
}

// Puts back the registers the tests change that citro3d and libctru never write, with their power-on values, so
// that the next program does not inherit them (flat shading left on breaks the Homebrew Launcher's gradients)
void gpu_leave(void)
{
	kat_ctx c = { 0 };
	gpu_begin(&c);
	reg(REG_FLAT_SHADING, 0);
	reg(REG_RASTER_PIXEL_MASK, 0);
	reg(REG_CLIPPLANE_ENABLE, 0);
	for (u32 i = 0; i < 4; i++)
		reg(REG_CLIPPLANE_X + i, 0);
	reg(REG_DEPTHMAP_TRANSFORM_ENABLE, 0);
	gpu_submit(&c);
}

// With capture=1 the command lists and the memory they use go to a file instead of the GPU
static FILE* capture_file;
static const char* capture_id;

void gpu_capture(FILE* f, const char* id)
{
	capture_file = f;
	capture_id = id;
}

// A record is 'KCAP', the test id (64 bytes), the list's address and size and the number of regions, then the
// regions, each an address, a size and its bytes. The first region is the list
static void capture_submit(const kat_ctx* c, const u32* buf, u32 size, bool jumps)
{
	const struct { const void* data; u32 bytes; } region[] = {
		{ jumps ? cmdbuf : buf, jumps ? CMDBUF_WORDS * 4 : size * 4 },
		{ vtx_pool, c->vtx_used * sizeof(kat_vtx) },
		{ raw_pool, c->raw_used },
		{ tex_pool, tex_span(c->tex_used, TEX_POOL) },
		{ tex_pool + TEX_POOL, tex_span(c->tex_b_used, SIDE_POOL) },
		{ tex_pool + TEX_POOL + SIDE_POOL, tex_span(c->tex_f_used, SIDE_POOL) },
		{ color_block, TARGET_BYTES + 2 * GUARD_BYTES },
		{ depth_block, TARGET_BYTES + 2 * GUARD_BYTES },
	};
	const u32 count = sizeof(region) / sizeof(region[0]);
	char id[64] = { 0 };
	snprintf(id, sizeof(id), "%s", capture_id);
	const u32 head[3] = { osConvertVirtToPhys(buf), size * 4, count };
	fwrite("KCAP", 1, 4, capture_file);
	fwrite(id, 1, sizeof(id), capture_file);
	fwrite(head, 4, 3, capture_file);
	for (u32 i = 0; i < count; i++)
	{
		const u32 r[2] = { osConvertVirtToPhys(region[i].data), region[i].bytes };
		fwrite(r, 4, 2, capture_file);
		fwrite(region[i].data, 1, region[i].bytes, capture_file);
	}
}

void gpu_submit(kat_ctx* c)
{
	if (c->timed_out)
	{
		// The GPU was reset, the rest of the test is not drawn
		GPUCMD_SetBuffer(cmdbuf, CMDBUF_WORDS, 0);
		c->jump_size = NULL;
		c->submit_flags = 0;
		timer_start(c);
		return;
	}
	if (c->vtx_used)
		GSPGPU_FlushDataCache(vtx_pool, c->vtx_used * sizeof(kat_vtx));
	if (c->raw_used)
		GSPGPU_FlushDataCache(raw_pool, c->raw_used);
	pools_mark(c);
	if (c->tex_used)
		GSPGPU_FlushDataCache(tex_pool, tex_span(c->tex_used, TEX_POOL));
	if (c->tex_b_used)
		GSPGPU_FlushDataCache(tex_pool + TEX_POOL, tex_span(c->tex_b_used, SIDE_POOL));
	if (c->tex_f_used)
		GSPGPU_FlushDataCache(tex_pool + TEX_POOL + SIDE_POOL, tex_span(c->tex_f_used, SIDE_POOL));
	if (use_vram)
	{
		GSPGPU_FlushDataCache(color_block, TARGET_BYTES + 2 * GUARD_BYTES);
		GSPGPU_FlushDataCache(depth_block, TARGET_BYTES + 2 * GUARD_BYTES);
		mirror_in(c);
	}
	reg(GPUREG_FRAMEBUFFER_FLUSH, 1);
	reg(GPUREG_FRAMEBUFFER_INVALIDATE, 1);
	reg(GPUREG_EARLYDEPTH_CLEAR, 1);

	u32* buf;
	u32 size;
	GPUCMD_Split(&buf, &size);
	const bool jumps = c->jump_size != NULL;
	if (jumps)
	{
		// The list starts with its first part, and the jumps lead through the others
		*c->jump_size = size * 4 / 8;
		buf = c->list_start;
		size = c->list_words;
		c->jump_size = NULL;
		GSPGPU_FlushDataCache(cmdbuf, CMDBUF_WORDS * 4);
	}
	if (capture_file)
	{
		capture_submit(c, buf, size, jumps);
		c->submit_flags = 0;
		GPUCMD_SetBuffer(cmdbuf, CMDBUF_WORDS, 0);
		timer_start(c);
		return;
	}

	const u64 t0 = svcGetSystemTick();
	const s64 h0 = host_ns();
	c->time.build += t0 - c->build_start;
	if (h0 >= 0)
		c->time.host_build += h0 - c->host_build_start;

	LightEvent_Clear(&p3d_event);
	c->submit_result = GX_ProcessCommandList(buf, size * 4, GX_CMDLIST_FLUSH | c->submit_flags);
	c->submit_flags = 0;
	if (LightEvent_WaitTimeout(&p3d_event, p3d_timeout_ns))
	{
		c->timed_out = true;
		// Luma's mapping of the external registers, which can be read while the GPU is hung
		if (!on_azahar())
			for (u32 i = 0; i < sizeof(c->hang_ext) / 4; i++)
				c->hang_ext[i] = ((vu32*)0x90400000)[i];
		if (auto_reset)
			c->reset_result = gpu_reset();
	}

	const u64 t1 = svcGetSystemTick();
	const s64 h1 = host_ns();
	if (use_vram && !c->timed_out)
	{
		mirror_out(c);
		if (c->tex_used)
			GSPGPU_InvalidateDataCache(tex_pool, tex_span(c->tex_used, TEX_POOL));
		if (c->tex_b_used)
			GSPGPU_InvalidateDataCache(tex_pool + TEX_POOL, tex_span(c->tex_b_used, SIDE_POOL));
	}
	c->time.gpu += t1 - t0;
	if (h1 >= 0)
		c->time.host_gpu += h1 - h0;
	if (h0 < 0)
		c->time.host_build = c->time.host_gpu = -1;
	c->time.submits++;

	GPUCMD_SetBuffer(cmdbuf, CMDBUF_WORDS, 0);
	timer_start(c);
}

u32 kat_cmdbuf_jump(kat_ctx* c, u32 ch, u32 dest, bool trailing, u32 trailing_reg, u32 trailing_value)
{
	u32 *buf, size, offset;
	reg(GPUREG_CMDBUF_SIZE0 + ch, 0);
	GPUCMD_GetBuffer(&buf, &size, &offset);
	u32* size_word = buf + offset - 2;
	reg(GPUREG_CMDBUF_ADDR0 + ch, gpu_pa(cmdbuf + dest) >> 3);
	GPUCMD_GetBuffer(&buf, &size, &offset);
	// A write that changes nothing (mask 0) places the jump at the end of its block, or at its start
	if (offset % 4 != (trailing ? 0u : 2u))
		regm(GPUREG_TEXENV0_COLOR, 0, 0);
	reg(GPUREG_CMDBUF_JUMP0 + ch, 1);
	if (trailing)
		reg(trailing_reg, trailing_value);
	GPUCMD_GetBuffer(&buf, &size, &offset);
	if (c->jump_size)
		*c->jump_size = offset * 4 / 8;
	else
	{
		c->list_start = buf;
		c->list_words = offset;
	}
	c->jump_size = size_word;
	GPUCMD_SetBuffer(cmdbuf + dest, CMDBUF_WORDS - dest, 0);
	return (u32)(buf + offset - cmdbuf);
}

// A buffer in 32x32 blocks, whose 8x8 tiles are in Morton order, as rows of 8x8 tiles. The size is a multiple of 32
static void unblock32(kat_buf* b, u8* out)
{
	const u32 tile = 64 * kat_bpp(b->kind, b->format), tw = b->width / 8, th = b->height / 8;
	for (u32 y = 0; y < th; y++)
		for (u32 x = 0; x < tw; x++)
		{
			const u32 block = (y / 4) * (tw / 4) + x / 4;
			const u32 in = (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2;
			memcpy(out + (y * tw + x) * tile, b->data + (block * 16 + in) * tile, tile);
		}
	b->data = out;
}

void gpu_finish(kat_ctx* c, kat_buf* bufs, int* nbufs)
{
	gpu_submit(c);
	GSPGPU_InvalidateDataCache(color_block, TARGET_BYTES + 2 * GUARD_BYTES);
	GSPGPU_InvalidateDataCache(depth_block, TARGET_BYTES + 2 * GUARD_BYTES);

	int n = 0;
	bufs[n++] = (kat_buf){ c->color_kind, c->color_fmt, c->width, c->height,
	                       c->width * c->height * color_bytes(c->color_fmt), c->tol_color, color_buf };
	if (c->read_depth && c->depth_fmt != KAT_NO_DEPTH)
		bufs[n++] = (kat_buf){ KAT_BUF_DEPTH, c->depth_fmt, c->width, c->height,
		                       c->width * c->height * depth_bytes(c->depth_fmt), c->tol_depth, depth_buf };
	static u8 rows[2][KAT_MAX_DIM * KAT_MAX_DIM * 4];
	for (int i = 0; i < n && c->block32; i++)
		unblock32(&bufs[i], rows[i]);
	*nbufs = n;
}
