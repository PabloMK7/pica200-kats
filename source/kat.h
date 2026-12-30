// PICA200 KATs, known answer tests of the PICA200 GPU
#pragma once

#include <3ds.h>
#include <stdbool.h>
#include <stdio.h>

#define KAT_VERSION "v1.0.1"

// Registers libctru names wrongly (PROCTEX4 and 5) or not at all
#define REG_CLIPPLANE_ENABLE 0x047
#define REG_CLIPPLANE_X 0x048
#define REG_PROCTEX0 0x0A8
#define REG_PROCTEX5 0x0AD
// Named on 3dbrew (GPU/Internal_Registers), unknown to libctru
// Scale and offset of the depth map are used only while this is 1, otherwise depth is -z / w
#define REG_DEPTHMAP_TRANSFORM_ENABLE 0x04C // libctru's GPUREG_004C
#define REG_FLAT_SHADING 0x058
#define REG_RASTER_PIXEL_MASK 0x060
#define REG_TEXUNIT_LOD_ENABLE 0x064 // libctru's GPUREG_SH_OUTATTR_MODE
#define REG_FOG_LINEAR_SLOPE 0x0E2
#define REG_FOG_LINEAR_OFFSET 0x0E3

#define KAT_ID_LEN 64
#define KAT_MAX_BUFS 2
#define KAT_MAX_DIM 64

// Buffer kinds and formats as stored in the dumps
// KAT_BUF_PAIRS is an RGBA8 colour buffer compared as two 16-bit values per pixel, one in R and G and one in B and A
// KAT_BUF_BE16 is an RGBA8 colour buffer that holds two big-endian 16-bit values per pixel (the gas densities)
// KAT_BUF_SHADOW is an RGBA8 shadow map, compared as the top 16 bits of its big-endian 24-bit depth and its density
// times 32, so that a tolerance of 32 allows 1/2048 in depth and 1 in density
enum { KAT_BUF_COLOR = 0, KAT_BUF_DEPTH = 1, KAT_BUF_PAIRS = 2, KAT_BUF_BE16 = 3, KAT_BUF_SHADOW = 4 };
enum { KAT_RGBA8 = 0, KAT_RGB8 = 1, KAT_RGB5A1 = 2, KAT_RGB565 = 3, KAT_RGBA4 = 4 };
enum { KAT_D16 = 0, KAT_D24 = 2, KAT_D24S8 = 3, KAT_NO_DEPTH = 0xFF };

// Results
//   KAT_TIMEOUT  the GPU did not finish in time
//   KAT_SKIP     not run, the test is in pica200-kats.skip
//   KAT_CORRUPT  only in a canary record (canary@<id>), the canary drawn after test <id> differs from its first image
//   KAT_UB       undefined behaviour (ub in kat_test), drawn and dumped but never judged
//   KAT_CRASH    not run on the emulator, because the test crashes it (crash_emu)
enum { KAT_PASS = 0, KAT_FAIL = 1, KAT_NO_ANSWER = 2, KAT_GUARD = 3, KAT_SHAPE = 4, KAT_TIMEOUT = 5, KAT_SKIP = 6,
       KAT_CORRUPT = 7, KAT_UB = 8, KAT_CRASH = 9, KAT_STATUS_COUNT };

typedef struct {
	u32 channel; // allowed difference per channel, in units of that channel
	u16 pixels; // pixels allowed beyond it
} kat_tol;

typedef struct {
	u64 build; // system ticks spent building command lists
	u64 gpu;   // system ticks from submit until the P3D interrupt
	s64 host_build; // ns of the same spans on the host clock of Azahar, -1 without it
	s64 host_gpu;
	u32 submits;
} kat_time;

typedef struct {
	u32 kind, format, width, height, bytes;
	kat_tol tol;
	u8* data;
} kat_buf;

typedef struct kat_ctx {
	u32 color_fmt, depth_fmt, width, height;
	bool read_depth;
	bool block32; // the target ends in 32x32 blocks, the images are put back in rows of 8x8 tiles
	u32 color_kind; // KAT_BUF_COLOR, or KAT_BUF_PAIRS for RGBA8
	kat_tol tol_color, tol_depth;
	kat_time time;
	u64 build_start;
	s64 host_build_start;
	u32 vtx_used; // vertices used in the vertex pool
	u32 raw_used; // bytes used in the raw pool
	u32 tex_used; // bytes used in the texture pool (VRAM bank A unless vram=0)
	u32 tex_b_used, tex_f_used; // the same for the bank B pool and the pool that stays in FCRAM
	u32 tex_place, tex_skew; // pool and offset from a 128-byte boundary of the next textures (kat_tex_place)
	bool timed_out; // a submit timed out
	u32 hang_ext[0x24]; // hardware only, external GPU registers 0x00-0x8F read at the timeout before any reset
	Result reset_result;
	Result submit_result; // of the last GX_ProcessCommandList
	u32 submit_flags;     // GX command list flags of the next submit besides the flush, cleared by it
	u32* jump_size;       // the size word of the last jump of the list being built (kat_cmdbuf_jump)
	u32* list_start;      // the first part of the list, which the submit sends, when it has jumps
	u32 list_words;
} kat_ctx;

typedef void (*kat_fn)(kat_ctx* c, int param);

// What the cells of a KAT_BUF_PAIRS target hold, for the viewer. A case is the four components of a register, x and y
// in one 4x4 pixel cell and z and w in the next, each as value * scale + offset clamped to 16 bits
typedef struct {
	float scale, offset;
	int cases; // 0 when the target is an image
	const float (*inputs)[3][4]; // v1, v2 and v3 of each case
	u32 inputs_read;             // bits 1 to 3, the ones the test reads
	bool inputs_direct;          // from the input registers, not from copies in temporary ones
} kat_values;

// What a test is comes from the tables (tables.py), what it draws from its registration
typedef struct {
	const char* id;
	kat_fn fn;
	int param;
	kat_tol tol;
	bool ub;          // undefined behaviour. Its result depends on earlier draws or on timing, so it is never judged
	bool reset_after; // the GPU is reset after the test, which may leave it corrupted
	bool crash_emu;   // crashes the emulator, so it runs only on the console
	u8 cls;           // KAT_SPEC, KAT_QUIRK or KAT_ILLDEF
	kat_values values;
	const char* desc; // one phrase on what the test draws, for the viewer
} kat_test;

// Registration (tests.c)
// The tests register in the order of tests.tsv, which has everything else about them
void kat_add(const char* id, kat_fn fn, int param);
// The class tells what a test draws with
//   KAT_SPEC   a well defined setup, as games are expected to use the GPU
//   KAT_QUIRK  a setup that is invalid, incomplete or undefined, to which the GPU gives a result that depends on the
//              setup alone. A game only does it by mistake
//   KAT_ILLDEF as KAT_QUIRK, but the GPU hangs, corrupts something or uses what an earlier draw left
enum { KAT_UNCLASSED, KAT_SPEC, KAT_QUIRK, KAT_ILLDEF, KAT_CLASSES };
extern const char* const kat_class_names[KAT_CLASSES];
void kat_register_all(void);
extern kat_test kat_tests[];
extern int kat_test_count;

// GPU layer (gpu.c)
void gpu_set_vram(bool on);
bool gpu_vram(void);
u32 gpu_pa(const void* p);
void gpu_init(void);
void gpu_begin(kat_ctx* c);
void gpu_submit(kat_ctx* c);
void gpu_capture(FILE* f, const char* id); // f NULL to draw again
void gpu_leave(void); // the registers no later program writes, back to their power-on values
// Ends the part of the command list being built with a jump through channel ch to dest, a word offset into the command
// buffer (a multiple of 4) where the following commands go. The jump writes CMDBUF_SIZE, CMDBUF_ADDR and CMDBUF_JUMP,
// and the next jump or submit fills in the size. CMDBUF_JUMP ends a 16-byte block, or with trailing a write of
// trailing_value to trailing_reg follows it in the same block. Returns the word offset after the jump
u32 kat_cmdbuf_jump(kat_ctx* c, u32 ch, u32 dest, bool trailing, u32 trailing_reg, u32 trailing_value);
void gpu_finish(kat_ctx* c, kat_buf* bufs, int* nbufs);
bool gpu_guards_ok(void);
void gpu_set_timeout_ms(u32 ms);
Result gpu_reset(void);
void gpu_set_auto_reset(bool on);
bool gpu_auto_reset(void);
u32 gpu_reset_count(void);
void gpu_reset_count_clear(void);
// The canary (t_canary.c), a fixed draw over many units that is compared exactly with its first image of the run
void kat_canary(kat_ctx* c, int param);
s64 host_ns(void);
bool on_azahar(void);
u32 f24(float f);

// The colour targets start with, in every format the closest one. It is the background of the interface, also as alpha,
// so what was not drawn cannot be told from it
#define KAT_CLEAR 0x40404040u

// Target, set before drawing (writes the framebuffer registers and prefills)
void kat_target(kat_ctx* c, u32 color_fmt, u32 depth_fmt, u32 w, u32 h, u32 color_fill, u32 depth_fill);

// Standard vertex, read by the pass-through vertex shader
typedef struct {
	float pos[4];
	float col[4];
	float tc0[4]; // u, v, unused, w
	float tc12[4]; // tc1 u v, tc2 u v
	float quat[4];
	float view[4];
} kat_vtx;

// Programs with the standard output map (o0 position, o1 colour, o2 tc0 u v - w, o3 tc1 tc2, o4 quaternion, o5 view)
//   PROG_PASS  every input vN to output oN
//   PROG_ATTR  o0 = v0, o1 = v1 * c0 + c1, o2-o5 = c2
// Geometry shader programs. The vertex shader passes v0 and v1 to the geometry shader, which outputs position and
// colour and whose code is uploaded with kat_gs_upload
//   PROG_GS_POINT     point mode, stride 6 (three vertices of two attributes in v0-v5)
//   PROG_GS_VARIABLE  variable primitive mode, one main vertex, inputs in c0 (count), c1...
//   PROG_GS_FIXED     fixed primitive (particle) mode, four vertices of two attributes in c0-c7
enum { PROG_PASS = 0, PROG_ATTR, PROG_GS_POINT, PROG_GS_VARIABLE, PROG_GS_FIXED, PROG_COUNT };
void kat_program(kat_ctx* c, int prog);
void kat_std_attribs(void);
void kat_uniform_f(u32 index, float x, float y, float z, float w);
void kat_uniform_bools(u16 bools);
void kat_uniform_int(u32 index, u8 count, u8 start, u8 step);
struct vsasm;
// Uploads a program built with vsasm.h, entry at 0, with the standard output map
void kat_vs_upload(const struct vsasm* a);
void kat_gs_upload(const struct vsasm* a);
void kat_gs_uniform_f(u32 index, float x, float y, float z, float w);
void kat_gs_uniform_bools(u16 bools);
void kat_gs_uniform_int(u32 index, u8 count, u8 start, u8 step);
// Linear memory for vertex or index data of a test, flushed at submit
void* kat_raw_alloc(kat_ctx* c, u32 bytes);
u32 kat_raw_offset(const void* p); // offset from the attribute buffer base
void kat_draw_elements(kat_ctx* c, u32 prim, u32 count, bool u16_indices, const void* indices);
kat_vtx* kat_vtx_alloc(kat_ctx* c, int count, u32* first);
void kat_draw_arrays(kat_ctx* c, u32 prim, u32 first, u32 count);
// Without the primitive restart kat_draw_arrays starts with
void kat_draw_arrays_continue(kat_ctx* c, u32 prim, u32 first, u32 count);

// A quad from (x0, y0) to (x1, y1) in clip space at depth z (negative), one colour
void kat_quad(kat_ctx* c, float x0, float y0, float x1, float y1, float z, const float col[4]);
// A white quad with explicit texture coordinates per corner (0 bottom left, 1 bottom right, 2 top right, 3 top left).
// tc0 is (u, v, -, w) and tc12 is (u1, v1, u2, v2)
typedef struct {
	float tc0[4][4];
	float tc12[4][4];
} kat_quad_tc;
void kat_draw_tc(kat_ctx* c, float x0, float y0, float x1, float y1, const kat_quad_tc* q);
// Coordinates u0..u1, v0..v1 on every set, w = 1
void kat_quad_uv(kat_quad_tc* q, float u0, float v0, float u1, float v1);
// Same, the colour of each corner given (bottom left, bottom right, top right, top left)
void kat_quad4(kat_ctx* c, float x0, float y0, float x1, float y1, float z, const float col[4][4]);

static inline void reg(u32 r, u32 v)
{
	GPUCMD_AddWrite(r, v);
}

static inline void regm(u32 r, u32 mask, u32 v)
{
	GPUCMD_AddMaskedWrite(r, mask, v);
}

// A parameter that carries its test's random seed above the case (low byte), so that the seed is a constant written
// at registration and not derived from the case
#define KAT_P(v, seed) ((int)(((u32)(seed) << 8) | (u32)(v)))
#define KAT_V(p) ((u32)(p) & 0xFF)
#define KAT_SEED(p) ((u32)(p) >> 8)

// LUT data through the eight data ports in turn (data0 to data0 + 7), not repeated writes of the first
static inline void kat_lut_ports(u32 data0, const u32* d, u32 n)
{
	for (u32 i = 0; i < n; i += 8)
		GPUCMD_AddIncrementalWrites(data0, (u32*)d + i, n - i < 8 ? n - i : 8);
}

// A LUT of n entries (at most 256, lut.c) from a sum of two seeded base functions of the input (sine, triangle,
// sawtooth, a square with rippled tops), a main one of 4 to 8 cycles and a weaker one of 9 to 16 cycles or a power
// curve, stretched over the whole value range.
// Each entry's difference is the step to the next entry. With signed_index, entry 0 is input 0 and entry n / 2 is
// input -1, as the lighting LUTs index a signed input
// pack encodes value v (0 to 4095) and difference d (in value units) as one 24-bit entry
typedef u32 (*kat_lut_pack)(s32 v, s32 d);
void kat_lut_curve(u32* out, u32 n, bool signed_index, u32 seed, kat_lut_pack pack);

// Textures (texture.c). Formats as the PICA numbers them. Texel (s, t) has t = 0 at the bottom, and memory row 0 is the
// top row
enum {
	TEX_RGBA8 = 0, TEX_RGB8, TEX_RGB5A1, TEX_RGB565, TEX_RGBA4, TEX_LA8, TEX_HILO8, TEX_L8, TEX_A8, TEX_LA4, TEX_L4,
	TEX_A4, TEX_ETC1, TEX_ETC1A4, TEX_FORMATS
};
typedef struct {
	u8* data;
	u32 fmt, w, h, levels;
	u32 bytes; // all levels
} kat_tex;
typedef u32 (*kat_texel_fn)(u32 s, u32 t, u32 level, void* user); // returns 0xRRGGBBAA
u32 kat_tex_bits(u32 fmt);
void kat_tex_alloc(kat_ctx* c, kat_tex* t, u32 fmt, u32 w, u32 h, u32 levels);
// Where the next textures of the test go. Bank B is FCRAM too with vram=0. skew is a multiple of 8
enum { KAT_TEX_BANK_A = 0, KAT_TEX_BANK_B, KAT_TEX_FCRAM };
void kat_tex_place(kat_ctx* c, u32 place, u32 skew);
u8* kat_tex_level(const kat_tex* t, u32 level);
// A shape per 8x8 tile (a disc, a cross, an F, ...) in four classes of texels (inside, border, halo, background),
// each class with its own seeded random raw value, the shape's high bits inverted in the background. ETC1 blocks
// take random colours, tables and mode bits, with the classes in their indices
void kat_tex_shapes(kat_tex* t, u32 seed);
// Not for ETC1 and ETC1A4
void kat_tex_pattern(kat_tex* t, kat_texel_fn fn, void* user);
// param has the filter, wrap and type bits of TEXUNITn_PARAM, and lod is TEXUNITn_LOD
void kat_tex_bind(u32 unit, const kat_tex* t, u32 param, u32 border, u32 lod);
void kat_tex_bind_cube(const kat_tex faces[6], u32 param, u32 border, u32 lod);
// Writes TEXUNIT_CONFIG, with units in bits 0-2 and texture 2 from coordinate 1 or 2, and clears the texture cache
void kat_tex_units(u32 units, bool tex2_coord1, bool proctex, u32 proctex_coord);
u32 kat_rand(u32* state);

// Combiner stage registers. The sources are 0 primary colour, 1 fragment primary, 2 fragment secondary, 3-6 textures
// 0-3, 0xD combiner buffer, 0xE constant and 0xF previous stage
#define TEV_SRC(r0, r1, r2, a0, a1, a2) ((r0) | ((r1) << 4) | ((r2) << 8) | ((a0) << 16) | ((a1) << 20) | ((a2) << 24))
#define TEV_OPS(r0, r1, r2, a0, a1, a2) ((r0) | ((r1) << 4) | ((r2) << 8) | ((a0) << 12) | ((a1) << 16) | ((a2) << 20))
#define TEV_FUNC(rgb, a) ((rgb) | ((a) << 16))
enum { SRC_PRIMARY = 0, SRC_FRAG_PRIMARY, SRC_FRAG_SECONDARY, SRC_TEX0, SRC_TEX1, SRC_TEX2, SRC_TEX3,
       SRC_BUFFER = 0xD, SRC_CONSTANT = 0xE, SRC_PREVIOUS = 0xF };
void kat_tev(u32 stage, u32 sources, u32 operands, u32 funcs, u32 color, u32 scales);
// Stage 0 replaces RGB and alpha with source src, the other stages pass it on
void kat_tev_replace(u32 src);

// Pixel helpers (pixel.c)
u32 kat_bpp(u32 kind, u32 format);
u32 kat_tile_offset(u32 x, u32 y, u32 w);
int kat_channels(u32 kind, u32 format, const u8* data, u32 index, u32 out[4]);
void kat_compare(const kat_buf* got, const kat_buf* want, u32* worst, u32* bad);

// Answers (answers.c)
bool answers_load(const char* sd_path);
// The images and statuses of a run instead. False when it cannot be read or has no known answer tests
bool answers_load_run(const char* path, const char* index_path, const char* name);
void answers_rename(const char* name);
const char* answers_source(void);
u32 answers_run(void); // 24 bits that identify the run, 0 for the known answers
int answers_run_platform(void); // as expect_platform_index, or -1
int answers_count(void);
int answers_find(const char* id, kat_buf* bufs, int max);
const char* answers_statuses(const char* id); // what the run gave, NULL when it does not have the test
// PASS, FAIL, NO_ANSWER or SHAPE
u32 answers_judge(const char* id, const kat_buf* bufs, int nbufs, u32* worst, u32* bad);

// Expected statuses (expect.c)
void expect_init(const char* sd_path);
const char* expect_platform(void);
const char* expect_platform_name(int platform); // unknown for -1
const char* expect_status_name(u32 status);
int expect_platform_index(void); // 0 console, 1 software, 2 OpenGL, 3 Vulkan
void expect_begin(void); // before every run
const char* expect_source(void);
u32 expect_unexpected(void);
const char* expect_of(const kat_test* t, int platform); // the alternatives, as in expect.tsv
bool expect_ok(const char* want, u32 status, int canary);
bool expect_check(const kat_test* t, u32 status, int canary, FILE* txt); // false when it is not expected

// Areas
void kat_register_raster(void);
void kat_register_vinput(void);
void kat_register_vs(void);
void kat_register_gs(void);
void kat_register_special_positions(void);
void kat_register_vs_output(void);
void kat_register_vs_unwritten(void);
void kat_register_vs_stale(void);
void kat_register_gs_stale(void);
void kat_register_tex(void);
void kat_register_tev(void);
void kat_register_light(void);
void kat_register_proctex(void);
void kat_register_fog(void);
void kat_register_fragop(void);
void kat_register_fb(void);
void kat_register_cmdbuf(void);
void kat_register_canary(void);

// Recovery (recover.c)
enum { KAT_CANARY_OK, KAT_CANARY_RESET, KAT_CANARY_LOST };
void kat_recover_init(const char* base_dir);
int kat_skip_count(void);
void kat_skip_clear(void);
bool kat_skipped(const char* id);
void kat_canary_begin(void); // before every run, the canary is compared with its first image of the run
int kat_canary_check(FILE* bin, FILE* txt, const char* after);

// Feature setup shared with the stress mode
// A smooth lighting LUT, user picks the curve
void kat_light_smooth_lut(u32 type, u32 user, bool abs);
// A surface over the whole target lit by one light, for the tests that only need both fragment colours
void kat_light_draw(kat_ctx* c, const float cols[4][4]);
void kat_proctex_tables(void);
// Texture 3 on with its tables, the sum of u and v of coordinate 0, next to the units
void kat_proctex_setup(u32 units);
void kat_fog_smooth_lut(void);

// The run (main.c)
extern const char* const kat_status_names[KAT_STATUS_COUNT];
void kat_fatal(const char* msg);
void kat_write_record(FILE* out, const char* id, bool ub, u32 status, u32 worst, u32 bad, const kat_time* time,
                      const kat_buf* bufs, int nbufs);

// The stress mode (stress.c)
typedef struct {
	u32 seed, count, batch, frames;
	s32 only; // a single combination, -1 for all
	// These take parts out of a combination without changing what the rest of it draws
	u32 stages; // combiner stages to keep, 0 all
	// f no fog, b no blending or logic operation, d no depth, stencil or alpha test, l one vertex loader, p no padding
	// entries, s float positions, i indexed quads as lists, q only the first quad, x scale 1 in every combiner stage,
	// E blend equations add, C colour blend factors one and zero, A alpha blend factors one and zero, S colour source
	// factor one, Z colour destination factor zero
	char disable[16];
	bool part; // one of several runs (stress_list in main.c), ends with DONE instead of END
	s32 probe_source;  // the last kept stage becomes a replace of this source, -1 off
	s32 probe_operand; // the last kept stage becomes a replace of its operand 1-3, source and modifier, 0 off
} kat_stress_cfg;
// Returns why it stopped early, or NULL
const char* kat_stress(const kat_stress_cfg* cfg, FILE* bin, FILE* txt);
