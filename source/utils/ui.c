// Drawing by the CPU, see ui.h.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"

// The 8x8 font of libctru's console, one byte per row
extern const u8 default_font_bin[];

#define SCREEN_H 240
static const int widths[2] = { 400, 320 };
static u8* shadow[2];

const u32 ui_status_colors[KAT_STATUS_COUNT] = {
	[KAT_PASS] = 0x60E060,    [KAT_FAIL] = 0xFF6060,    [KAT_NO_ANSWER] = 0xF0E060, [KAT_GUARD] = 0xFFA040,
	[KAT_SHAPE] = 0xE0A080,   [KAT_TIMEOUT] = 0xC090FF, [KAT_SKIP] = 0xB0B0B0,      [KAT_CORRUPT] = 0xFF70C0,
	[KAT_UB] = 0x60D0F0,      [KAT_CRASH] = 0xE0C0A0,
};

const u32 ui_class_colors[KAT_CLASSES] = {
	[KAT_SPEC] = 0x80C0FF,
	[KAT_QUIRK] = 0xFFA060,
	[KAT_ILLDEF] = 0xC080FF,
};

const u8 ui_status_order[KAT_STATUS_COUNT] = {
	KAT_PASS,  KAT_FAIL,  KAT_TIMEOUT, KAT_UB,   KAT_CORRUPT,
	KAT_GUARD, KAT_SHAPE, KAT_CRASH,   KAT_SKIP, KAT_NO_ANSWER,
};

void ui_init(void)
{
	gfxSetDoubleBuffering(GFX_TOP, false);
	gfxSetDoubleBuffering(GFX_BOTTOM, false);
	for (int s = 0; s < 2; s++)
	{
		shadow[s] = malloc(widths[s] * SCREEN_H * 3);
		ui_clear(s);
		ui_present(s);
	}
}

// Framebuffers are stored by columns from the bottom up
static inline u8* at(int scr, int x, int y)
{
	return shadow[scr] + (x * SCREEN_H + SCREEN_H - 1 - y) * 3;
}

void ui_rect(int scr, int x, int y, int w, int h, u32 rgb)
{
	if (x < 0)
		w += x, x = 0;
	if (y < 0)
		h += y, y = 0;
	if (x + w > widths[scr])
		w = widths[scr] - x;
	if (y + h > SCREEN_H)
		h = SCREEN_H - y;
	if (w <= 0 || h <= 0)
		return;
	for (int i = 0; i < w; i++)
	{
		u8* p = at(scr, x + i, y + h - 1);
		for (int j = 0; j < h; j++, p += 3)
			p[0] = rgb, p[1] = rgb >> 8, p[2] = rgb >> 16;
	}
}

void ui_clear(int scr)
{
	memset(shadow[scr], COL_BACK & 0xFF, widths[scr] * SCREEN_H * 3);
}

static void glyphs(int scr, int x, int y, int step, u32 rgb, const char* s, int n)
{
	if (y < 0 || y + 8 > SCREEN_H)
		return;
	for (; n-- > 0 && *s && x + step <= widths[scr]; s++, x += step)
	{
		const u8* g = default_font_bin + (u8)*s * 8;
		for (int i = 0; i < 8 && x + i < widths[scr]; i++)
		{
			u8* p = at(scr, x + i, y + 7);
			for (int j = 7; j >= 0; j--, p += 3)
				if (g[j] & (0x80 >> i))
					p[0] = rgb, p[1] = rgb >> 8, p[2] = rgb >> 16;
		}
	}
}

void ui_text(int scr, int x, int y, u32 rgb, const char* fmt, ...)
{
	char s[128];
	va_list args;
	va_start(args, fmt);
	vsnprintf(s, sizeof(s), fmt, args);
	va_end(args);
	glyphs(scr, x, y, 8, rgb, s, sizeof(s));
}

static int ui_wrap_lines(int scr, int x, int y, int cols, int max, int height, u32 rgb, const char* s)
{
	int lines = 0;
	while (*s && lines < max)
	{
		int n = strlen(s);
		if (n > cols)
		{
			n = cols;
			while (n > 0 && s[n] != ' ')
				n--;
			if (n == 0)
				n = cols;
		}
		glyphs(scr, x, y + lines * height, 8, rgb, s, n);
		lines++;
		s += n;
		while (*s == ' ')
			s++;
	}
	return lines;
}

int ui_wrap(int scr, int x, int y, int cols, int max, u32 rgb, const char* text)
{
	return ui_wrap_lines(scr, x, y, cols, max, UI_LINE, rgb, text);
}

void ui_present(int scr)
{
	const gfxScreen_t s = scr == UI_TOP ? GFX_TOP : GFX_BOTTOM;
	u8* fb = gfxGetFramebuffer(s, GFX_LEFT, NULL, NULL);
	const u32 size = widths[scr] * SCREEN_H * 3;
	memcpy(fb, shadow[scr], size);
	GSPGPU_FlushDataCache(fb, size);
	// The same buffer again, which matters after the HOME Menu had the screens
	gfxScreenSwapBuffers(s, false);
}

// Where the images or the values of a test start. The lines over them are 8 pixels apart, as two rows of 32x32 images
// at three times their size need the rest
#define UI_TEST_TOP 47

// A row of the grid is one part of a buffer, its first or its second channels (the alpha of a colour buffer, the
// stencil of a depth buffer)
typedef struct {
	const char* name;
	int buf, part;
} grid_row;

static u32 gray(u32 v)
{
	return v * 0x010101u;
}

// The channels of a pixel that belong to a part. Returns how many
static int part_channels(const kat_buf* b, int part, u32 index, u32 out[4])
{
	u32 ch[4];
	const int n = kat_channels(b->kind, b->format, b->data, index, ch);
	if (b->kind == KAT_BUF_COLOR && part == 0)
	{
		memcpy(out, ch, 3 * sizeof(u32));
		return 3;
	}
	const int k = b->kind == KAT_BUF_COLOR ? 3 : part;
	if (k >= n)
		return 0;
	out[0] = ch[k];
	return 1;
}

// The largest stencil value of the test shown. The values are small, so it is drawn as white
static u32 stencil_max;

static u32 part_color(const kat_buf* b, int part, u32 index)
{
	static const u8 max[5][4] = { { 255, 255, 255, 255 }, { 255, 255, 255, 255 }, { 31, 31, 31, 1 }, { 31, 63, 31, 1 },
	                              { 15, 15, 15, 15 } };
	u32 ch[4];
	if (part_channels(b, part, index, ch) == 0)
		return COL_BACK;
	switch (b->kind)
	{
	case KAT_BUF_COLOR:
	{
		const u8* m = max[b->format];
		if (part)
			return gray(ch[0] * 255 / m[3]);
		return (ch[0] * 255 / m[0]) << 16 | (ch[1] * 255 / m[1]) << 8 | ch[2] * 255 / m[2];
	}
	case KAT_BUF_DEPTH:
		if (part)
			return gray(ch[0] * 255 / stencil_max);
		return gray(b->format == KAT_D16 ? ch[0] >> 8 : ch[0] >> 16);
	case KAT_BUF_SHADOW:
		return gray(part ? ch[0] / 32 : ch[0] >> 8);
	default:
		// 16-bit values, the high byte in red and the low one in green
		return ch[0] << 8;
	}
}

static bool same_shape(const kat_buf* a, const kat_buf* b)
{
	return a->kind == b->kind && a->format == b->format && a->width == b->width && a->height == b->height;
}

// Whether a stencil has something to see, more than one value or a difference
static bool stencil_shows(const kat_buf* got, const kat_buf* want)
{
	const kat_buf* b = got ? got : want;
	const bool both = got && want && same_shape(got, want);
	bool shows = false;
	stencil_max = 1;
	for (u32 i = 0; i < b->width * b->height; i++)
	{
		const u32 v = b->data[i * 4 + 3], w = both ? want->data[i * 4 + 3] : v;
		shows = shows || v != b->data[3] || v != w;
		if (v > stencil_max)
			stencil_max = v;
		if (w > stencil_max)
			stencil_max = w;
	}
	return shows;
}

static int grid_rows(const ui_view* v, grid_row* rows)
{
	static const char* names[5][2] = {
		[KAT_BUF_COLOR] = { "Color", "Alpha" },   [KAT_BUF_DEPTH] = { "Depth", "Stencil" },
		[KAT_BUF_PAIRS] = { "R G", "B A" },       [KAT_BUF_BE16] = { "Gas 1", "Gas 2" },
		[KAT_BUF_SHADOW] = { "Shadow", "Density" },
	};
	const int n = v->ngot ? v->ngot : v->nwant;
	int count = 0;
	for (int i = 0; i < n; i++)
	{
		const kat_buf* g = i < v->ngot ? &v->got[i] : NULL;
		const kat_buf* w = i < v->nwant ? &v->want[i] : NULL;
		const kat_buf* b = g ? g : w;
		for (int part = 0; part < 2; part++)
		{
			u32 ch[4];
			if (part_channels(b, part, 0, ch) == 0)
				continue;
			if (b->kind == KAT_BUF_DEPTH && part == 1 && !stencil_shows(g, w))
				continue;
			rows[count++] = (grid_row){ names[b->kind][part], i, part };
		}
	}
	return count;
}

static void draw_cross(int x, int y, int w, int h)
{
	ui_rect(UI_TOP, x, y, w, h, 0x303030);
	for (int i = 0; i < w; i++)
	{
		const int j = i * (h - 2) / (w - 1);
		ui_rect(UI_TOP, x + i, y + j, 1, 2, COL_BAD);
		ui_rect(UI_TOP, x + i, y + h - 2 - j, 1, 2, COL_BAD);
	}
}

static void put_pixel(int x, int y, int zoom, u32 rgb)
{
	for (int i = 0; i < zoom; i++)
	{
		u8* p = at(UI_TOP, x + i, y + zoom - 1);
		for (int j = 0; j < zoom; j++, p += 3)
			p[0] = rgb, p[1] = rgb >> 8, p[2] = rgb >> 16;
	}
}

static void draw_part(int x0, int y0, int zoom, const kat_buf* b, int part)
{
	for (u32 y = 0; y < b->height; y++)
		for (u32 x = 0; x < b->width; x++)
			put_pixel(x0 + x * zoom, y0 + y * zoom, zoom, part_color(b, part, kat_tile_offset(x, y, b->width)));
}

// Black where equal, dark blue within the tolerance, white beyond it
static void draw_diff(int x0, int y0, int zoom, const kat_buf* got, const kat_buf* want, int part)
{
	for (u32 y = 0; y < got->height; y++)
		for (u32 x = 0; x < got->width; x++)
		{
			const u32 i = kat_tile_offset(x, y, got->width);
			u32 a[4], b[4], worst = 0;
			const int n = part_channels(got, part, i, a);
			part_channels(want, part, i, b);
			for (int k = 0; k < n; k++)
			{
				const u32 d = a[k] > b[k] ? a[k] - b[k] : b[k] - a[k];
				if (d > worst)
					worst = d;
			}
			put_pixel(x0 + x * zoom, y0 + y * zoom, zoom,
			          worst == 0 ? COL_BLACK : worst <= got->tol.channel ? 0x2040A0 : 0xFFFFFF);
		}
}

// A value in up to 6 characters. The ends of the range also hold everything beyond them
static void value_text(char out[8], const kat_values* s, u32 u)
{
	if (u == 0 || u == 65535)
	{
		snprintf(out, 8, "%s%.0f", u ? ">=" : "<=", ((u ? 65536 : 0) - s->offset) / s->scale);
		return;
	}
	char text[24];
	int digits = s->scale < 512 ? 2 : s->scale < 16384 ? 3 : 4;
	do
		snprintf(text, sizeof(text), "%.*f", digits, (u - s->offset) / s->scale);
	while (strlen(text) > 6 && digits-- > 0);
	snprintf(out, 8, "%.7s", text);
}

// An input in up to 6 characters
static void input_text(char out[8], float f)
{
	if (isnan(f))
	{
		snprintf(out, 8, "nan");
		return;
	}
	char text[32];
	for (int digits = 6; digits >= 0; digits--)
	{
		snprintf(text, sizeof(text), digits ? "%.*g" : "%.*e", digits, f);
		// The sign and the zeros of an exponent take room
		char* e = strchr(text, 'e');
		if (e)
		{
			const int exponent = atoi(e + 1);
			snprintf(e + 1, sizeof(text) - (e + 1 - text), "%d", exponent);
		}
		if (strlen(text) <= 6)
			break;
	}
	// 1.00001 as 1+1e-5, which rounded would look like 1
	const float rest = f - roundf(f);
	if (rest != 0 && fabsf(rest) < 1e-4f && fabsf(f) > 0.5f)
		snprintf(text, sizeof(text), "%.0f%c%.0fe-5", roundf(f), rest > 0 ? '+' : '-', fabsf(rest) * 1e5f);
	snprintf(out, 8, "%.7s", text);
}

// The numbers of a KAT_BUF_PAIRS target, a line per case. A cell shows its pixel farthest from the answer
static void draw_values(const ui_view* v)
{
	const int top = UI_TEST_TOP, step = 7, column = 7 * step, xs[2] = { 4, 207 };
	const kat_buf* bufs[2] = { v->ngot ? v->got : NULL, v->nwant ? v->want : NULL };
	const char* titles[2] = { "Result", v->want_title ? v->want_title : answers_run() ? "Reference" : "Answer" };
	if (bufs[0] && bufs[1] && !same_shape(bufs[0], bufs[1]))
		bufs[1] = NULL;
	const bool both = bufs[0] && bufs[1];
	// The pixels no case draws hold nothing, but they are compared too
	static bool seen[KAT_MAX_DIM * KAT_MAX_DIM];
	memset(seen, 0, sizeof(seen));
	for (int s = 0; s < 2; s++)
	{
		if (s && v->input)
			ui_text(UI_TOP, xs[s], top - 8, COL_TITLE, "Operand %c%d",
			        v->values->inputs_direct ? 'i' : 't', v->input);
		else
			ui_text(UI_TOP, xs[s], top - 8, COL_TITLE, "%s", titles[s]);
		for (int k = 0; k < 4; k++)
			glyphs(UI_TOP, xs[s] + k * column + 5 * step, top, step, COL_DIM, &"xyzw"[k], 1);
		if (!bufs[s] && !(s ? v->input : v->only_want))
			ui_text(UI_TOP, xs[s], top + UI_LINE, COL_BAD, "none");
	}
	for (int i = 0; i < v->values->cases; i++)
		for (int k = 0; k < 4; k++)
		{
			const int cell = 2 * i + k / 2, y = top + UI_LINE * (i + 1);
			u32 shown = 0, worst = 0;
			for (int p = 0; p < 16; p++)
			{
				// Cells go from the bottom of the target up
				const u32 at = kat_tile_offset(cell % 8 * 4 + p % 4, (7 - cell / 8) * 4 + p / 4, 32);
				seen[at] = true;
				u32 a[4], b[4];
				if (p == 0)
					shown = at;
				if (!both)
					continue;
				part_channels(bufs[0], k & 1, at, a);
				part_channels(bufs[1], k & 1, at, b);
				const u32 d = a[0] > b[0] ? a[0] - b[0] : b[0] - a[0];
				if (d > worst)
					worst = d, shown = at;
			}
			for (int s = 0; s < 2; s++)
			{
				u32 ch[4];
				char text[8];
				if (s && v->input)
				{
					input_text(text, v->values->inputs[i][v->input - 1][k]);
					glyphs(UI_TOP, xs[s] + k * column + (6 - (int)strlen(text)) * step, y, step, COL_TEXT, text, 6);
					continue;
				}
				if (!bufs[s])
					continue;
				part_channels(bufs[s], k & 1, shown, ch);
				value_text(text, v->values, ch[0]);
				const bool wrong = both && worst > bufs[0]->tol.channel;
				glyphs(UI_TOP, xs[s] + k * column + (6 - (int)strlen(text)) * step, y, step,
				       wrong ? (s ? COL_GOOD : COL_BAD) : worst ? 0x80C0FF : COL_TEXT, text, 6);
			}
		}
	bool rest = false;
	for (u32 i = 0; both && i < bufs[0]->width * bufs[0]->height; i++)
		rest = rest || (!seen[i] && memcmp(bufs[0]->data + 4 * i, bufs[1]->data + 4 * i, 4) != 0);
	if (rest)
		ui_text(UI_TOP, 4, 204, COL_BAD, "Pixels outside the values differ too");
	ui_text(UI_TOP, 4, 213, COL_DIM, "Red is wrong, with its expected answer in green");
	ui_text(UI_TOP, 4, 222, COL_DIM, "Blue differs within tolerance");
	char low[8], high[8];
	value_text(low, v->values, 0);
	value_text(high, v->values, 65535);
	ui_text(UI_TOP, 4, 231, COL_DIM, "%s is %s, less or NaN  %s is %s or more", low, low + 2, high, high + 2);
}

static void draw_grid(const ui_view* v)
{
	const int top = UI_TEST_TOP, height = SCREEN_H - top, gap = 4, label = 60;
	grid_row rows[2 * KAT_MAX_BUFS];
	int n = grid_rows(v, rows);
	int w = 32, h = 32;
	const kat_buf* first = v->ngot ? v->got : v->nwant ? v->want : NULL;
	if (first)
		w = first->width, h = first->height;
	else
	{
		// Neither a result nor an answer
		rows[0] = (grid_row){ "Color", 0, 0 };
		rows[1] = (grid_row){ "Alpha", 0, 1 };
		n = 2;
	}

	// The largest whole zoom that leaves room for the row names, at the left or over each row
	int zoom = 3;
	bool above = false;
	for (; zoom > 1; zoom--)
	{
		const int gw = 3 * w * zoom + 2 * gap;
		above = gw + label > 400;
		if (gw <= 400 && n * (h * zoom + (above ? UI_LINE : 0)) + n - 1 <= height)
			break;
	}
	if (zoom == 1)
		above = false;
	const int cw = w * zoom, ch = h * zoom, step = ch + (above ? UI_LINE : 0);
	int gap_y = n > 1 ? (height - n * step) / (n - 1) : 0;
	if (gap_y > gap)
		gap_y = gap;
	const int left = above ? 0 : label;
	const int x0 = left + (400 - left - 3 * cw - 2 * gap) / 2;

	const char* titles[3] = { "Result", v->want_title ? v->want_title : !answers_run() ? "Answer" : cw >= 80 ? "Reference" : "Ref", cw >= 80 ? "Difference" : "Diff" };
	for (int c = 0; c < 3; c++)
	{
		const int room = cw + gap < 48 ? 0 : 8 * (int)strlen(titles[c]);
		if (room)
			ui_text(UI_TOP, x0 + c * (cw + gap) + (cw - room) / 2, top - 8, COL_DIM, "%s", titles[c]);
		else
			ui_text(UI_TOP, x0 + c * (cw + gap) + cw / 2 - 12, top - 8, COL_DIM, "%.3s", titles[c]);
	}

	for (int r = 0; r < n; r++)
	{
		int y = top + r * (step + gap_y);
		if (above)
		{
			ui_text(UI_TOP, x0, y, COL_DIM, "%s", rows[r].name);
			y += UI_LINE;
		}
		else
			ui_text(UI_TOP, x0 - 8 * (int)strlen(rows[r].name) - 4, y + ch / 2 - 4, COL_DIM, "%s", rows[r].name);
		const int b = rows[r].buf, part = rows[r].part;
		const kat_buf* got = b < v->ngot ? &v->got[b] : NULL;
		const kat_buf* want = b < v->nwant ? &v->want[b] : NULL;
		// An answer of another size cannot be drawn in this grid
		if (want && got && !same_shape(got, want))
			want = NULL;
		const int x1 = x0 + cw + gap, x2 = x1 + cw + gap;
		if (got)
			draw_part(x0, y, zoom, got, part);
		else if (v->only_want)
			ui_rect(UI_TOP, x0, y, cw, ch, 0x303030);
		else
			draw_cross(x0, y, cw, ch);
		if (want)
			draw_part(x1, y, zoom, want, part);
		else
			draw_cross(x1, y, cw, ch);
		if (got && want)
			draw_diff(x2, y, zoom, got, want, part);
		else
			ui_rect(UI_TOP, x2, y, cw, ch, 0x303030);
	}
}

int ui_numbers(char* out, size_t size, const ui_view* v, u32 worst, u32 bad)
{
	out[0] = 0;
	if (!v->ngot || v->ngot != v->nwant)
		return 0;
	for (int i = 0; i < v->ngot; i++)
		if (!same_shape(&v->got[i], &v->want[i]))
			return 0;
	char most[24];
	snprintf(most, sizeof(most), "%lu", (unsigned long)worst);
	if (worst && v->values && v->values->cases && v->got[0].kind == KAT_BUF_PAIRS)
	{
		// In the units of the values, with three significant digits
		const float value = worst / v->values->scale;
		const int digits = 2 - (int)floorf(log10f(value));
		snprintf(most, sizeof(most), "%.*f", digits > 0 ? digits : 0, value);
		if (strchr(most, '.'))
		{
			char* end = most + strlen(most);
			while (end[-1] == '0')
				*--end = 0;
			if (end[-1] == '.')
				end[-1] = 0;
		}
	}
	return snprintf(out, size, "Wrong pixels: %lu  Max difference: %s", (unsigned long)bad, most);
}

void ui_show_test(const ui_view* v)
{
	ui_clear(UI_TOP);
	int name_x = 0;
	if (v->cls)
	{
		ui_text(UI_TOP, 0, 0, ui_class_colors[v->cls], "%s", kat_class_names[v->cls]);
		name_x = 8 * (strlen(kat_class_names[v->cls]) + 1);
	}
	// The longest ids only fit with the letters closer
	const int len = strlen(v->id);
	glyphs(UI_TOP, name_x, 0, name_x + 8 * len <= 400 ? 8 : 7, COL_TITLE, v->id, len);
	// More room between the lines when the description leaves one
	const bool tight = ui_wrap_lines(UI_TOP, 0, 8, UI_COLS_TOP, 2, 8, COL_TEXT, v->desc) > 1;
	const int status_y = tight ? 24 : 18, foot_y = tight ? 32 : 28;
	int x = 0;
	if (v->status[0])
	{
		ui_text(UI_TOP, 0, status_y, v->status_color, "%s", v->status);
		x = 8 * (strlen(v->status) + 1);
	}
	if (v->expected[0])
		ui_text(UI_TOP, x, status_y, COL_DIM, x ? "(expected %s)" : "expected %s", v->expected);
	if (v->foot)
		ui_text(UI_TOP, 0, foot_y, COL_DIM, "%s", v->foot);
	const kat_buf* first = v->ngot ? v->got : v->nwant ? v->want : NULL;
	if (v->values && v->values->cases && first && first->kind == KAT_BUF_PAIRS)
		draw_values(v);
	else
		draw_grid(v);
	ui_present(UI_TOP);
}
