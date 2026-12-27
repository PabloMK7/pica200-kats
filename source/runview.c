// What the screens show while tests run, the test on the top one, the progress and a log on the bottom one.
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "io.h"
#include "net.h"
#include "ui.h"

#define LOG_LINES 12
#define LOG_Y 128

static struct {
	char text[UI_COLS_BOTTOM + 1];
	u32 color;
	int colored; // characters in color, the rest are plain
} log_lines[LOG_LINES];
static int log_count;

static char title[32];
static u32 total, minutes, done, round_n;
static u32 counts[KAT_STATUS_COUNT], unexpected[KAT_STATUS_COUNT];
static u64 start_tick, hold_tick, cost_ticks;
static u32 cost_n, runs;
static char last_id[KAT_ID_LEN];

static void log_push(const char* text, int n, u32 color, int colored)
{
	if (log_count == LOG_LINES)
	{
		memmove(log_lines, log_lines + 1, (LOG_LINES - 1) * sizeof(log_lines[0]));
		log_count--;
	}
	snprintf(log_lines[log_count].text, sizeof(log_lines[0].text), "%.*s", n, text);
	log_lines[log_count].color = color;
	log_lines[log_count].colored = colored;
	log_count++;
}

// Broken at a space, or anywhere when a word is longer than the line. Later lines are indented
static void log_wrapped(const char* s, u32 color, int colored)
{
	char line[UI_COLS_BOTTOM + 1];
	bool first = true;
	const bool all = colored >= (int)strlen(s);
	while (*s)
	{
		const int cols = first ? UI_COLS_BOTTOM : UI_COLS_BOTTOM - 2;
		int n = strlen(s);
		if (n > cols)
		{
			n = cols;
			while (n > 0 && s[n] != ' ')
				n--;
			// A line with the status alone wastes too much
			if (n < cols / 2)
				n = cols;
		}
		snprintf(line, sizeof(line), "%s%.*s", first ? "" : "  ", n, s);
		log_push(line, UI_COLS_BOTTOM, color, first || all ? colored : 0);
		s += n;
		while (*s == ' ')
			s++;
		first = false;
	}
}

static u32 elapsed_s(void)
{
	return (svcGetSystemTick() - start_tick) / SYSCLOCK_ARM11;
}

static void draw(void)
{
	ui_clear(UI_BOTTOM);
	ui_text(UI_BOTTOM, 0, 1, COL_TITLE, "%s", title);
	const u32 s = elapsed_s();
	ui_text(UI_BOTTOM, 320 - 8 * 8, 1, COL_DIM, "%02lu:%02lu:%02lu", (unsigned long)(s / 3600),
	        (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));

	// Runs limited by time advance with it
	const u32 at = minutes ? s : done, all = minutes ? minutes * 60 : total;
	ui_rect(UI_BOTTOM, 4, 13, 312, 12, COL_BLACK);
	if (all)
		ui_rect(UI_BOTTOM, 5, 14, (u64)310 * (at < all ? at : all) / all, 10, 0x4080D0);
	if (minutes)
		ui_text(UI_BOTTOM, 4, 28, COL_TEXT, "%lu tests, round %lu, %lu minutes", (unsigned long)done,
		        (unsigned long)round_n, (unsigned long)minutes);
	else if (total)
		ui_text(UI_BOTTOM, 4, 28, COL_TEXT, "%lu of %lu tests, %lu%%", (unsigned long)done, (unsigned long)total,
		        (unsigned long)((u64)done * 100 / total));
	else
		ui_text(UI_BOTTOM, 4, 28, COL_TEXT, "%lu tests", (unsigned long)done);

	u32 all_unexpected = 0;
	for (int k = 0; k < KAT_STATUS_COUNT; k++)
	{
		const int i = ui_status_order[k];
		const int x = k < KAT_STATUS_COUNT / 2 ? 4 : 164, y = 52 + (k % (KAT_STATUS_COUNT / 2)) * 10;
		ui_text(UI_BOTTOM, x, y, ui_status_colors[i], "%-5s %5lu", kat_status_names[i], (unsigned long)counts[i]);
		ui_text(UI_BOTTOM, x + 12 * 8, y, unexpected[i] ? COL_BAD : COL_DIM, "%5lu", (unsigned long)unexpected[i]);
		all_unexpected += unexpected[i];
	}
	ui_text(UI_BOTTOM, 4, 41, COL_DIM, "              unex.");
	ui_text(UI_BOTTOM, 164, 41, COL_DIM, "              unex.");
	ui_text(UI_BOTTOM, 4, 106, all_unexpected ? COL_BAD : COL_GOOD, "%lu unexpected", (unsigned long)all_unexpected);
	ui_text(UI_BOTTOM, 164, 106, COL_DIM, "Hold B: Stop");

	ui_rect(UI_BOTTOM, 0, 119, 320, 1, COL_DIM);
	for (int i = 0; i < log_count; i++)
	{
		const int y = LOG_Y - 4 + i * UI_LINE;
		ui_text(UI_BOTTOM, 0, y, COL_TEXT, "%s", log_lines[i].text);
		ui_text(UI_BOTTOM, 0, y, log_lines[i].color, "%.*s", log_lines[i].colored, log_lines[i].text);
	}
	ui_present(UI_BOTTOM);
}

void runview_begin(const char* name, u32 n, u32 limit)
{
	snprintf(title, sizeof(title), "%s", name);
	total = n;
	minutes = limit;
	done = round_n = cost_n = 0;
	runs++;
	last_id[0] = 0;
	log_count = 0;
	cost_ticks = hold_tick = 0;
	memset(counts, 0, sizeof(counts));
	memset(unexpected, 0, sizeof(unexpected));
	start_tick = svcGetSystemTick();
	ui_clear(UI_TOP);
	ui_present(UI_TOP);
	draw();
}

void runview_round(u32 round)
{
	round_n = round;
}

void runview_note(const char* fmt, ...)
{
	char s[256];
	va_list args;
	va_start(args, fmt);
	vsnprintf(s, sizeof(s), fmt, args);
	va_end(args);
	log_wrapped(s, COL_TITLE, sizeof(s));
	draw();
}

// "pass+corr|time" as "PASS+CORR or TIME"
void runview_status_text(char* out, size_t size, const char* statuses)
{
	size_t n = 0;
	out[0] = 0;
	for (; *statuses && n + 5 < size; statuses++)
	{
		if (*statuses == '|')
			n += snprintf(out + n, size - n, " or ");
		else
		{
			out[n++] = toupper((unsigned char)*statuses);
			out[n] = 0;
		}
	}
}

// The value of a key in a line of the text output, or NULL
static const char* find_value(const char* line, const char* key, int* len)
{
	const size_t n = strlen(key);
	for (const char* p = line; (p = strstr(p, key)); p += n)
		if ((p == line || p[-1] == ' ') && p[n] == '=')
		{
			*len = strcspn(p + n + 1, " ");
			return p + n + 1;
		}
	return NULL;
}

static u32 find_count(const char* line, const char* key)
{
	int len;
	const char* v = find_value(line, key, &len);
	return v ? strtoul(v, NULL, 10) : 0;
}

static void add_text(char* out, size_t size, const char* fmt, ...)
{
	const size_t n = strlen(out);
	va_list args;
	va_start(args, fmt);
	vsnprintf(out + n, size - n, fmt, args);
	va_end(args);
}

static void add_values(char* out, size_t size, const char* line, const char* const* keys)
{
	for (; *keys; keys++)
	{
		int len;
		const char* v = find_value(line, *keys, &len);
		if (v)
			add_text(out, size, "%s%s=%.*s", out[strlen(out) - 1] == '\n' ? "" : " ", *keys, len, v);
	}
}

bool summary_read(const char* path, char* out, size_t size)
{
	// The console is told near the start, the rest at the end
	static char head[1025], tail[2049];
	out[0] = 0;
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	head[fread(head, 1, sizeof(head) - 1, f)] = 0;
	fseek(f, 0, SEEK_END);
	const long all = ftell(f), room = sizeof(tail) - 1;
	fseek(f, all > room ? all - room : 0, SEEK_SET);
	tail[fread(tail, 1, room, f)] = 0;
	fclose(f);
	const char *info = "", *counted = NULL, *end = NULL;
	for (char* p = strtok(head, "\r\n"); p; p = strtok(NULL, "\r\n"))
		if (strncmp(p, "INFO n3ds=", 10) == 0)
			info = p;
	for (char* p = strtok(tail, "\r\n"); p; p = strtok(NULL, "\r\n"))
	{
		if (strncmp(p, "SUMMARY ", 8) == 0)
			counted = p;
		if (strncmp(p, "END ", 4) == 0)
			end = p + 4;
	}
	if (!end)
		return false;
	const bool stress = strncmp(end, "stress seed=", 12) == 0;
	if (!stress && strncmp(end, "tests=", 6) != 0)
	{
		snprintf(out, size, "%s", end);
		return true;
	}
	// Stress runs have no SUMMARY line, nor do runs that stopped before their first test
	if (!counted)
		counted = end;
	static const char* const keys[KAT_STATUS_COUNT] = { "pass", "fail", "noanswer", "guard", "shape", "timeout",
		                                                "skip", "corrupt", "ub",    "crash" };
	const u32 bad = stress ? find_count(end, "fail") + find_count(end, "guard") + find_count(end, "timeout") +
	                             find_count(end, "corrupt")
	                       : find_count(counted, "unexpected");
	const u32 all_tests = find_count(counted, stress ? "combinations" : counted == end ? "tests" : "total");
	add_text(out, size, "UNEXPECTED=%lu\nTOTAL=%lu", (unsigned long)bad, (unsigned long)all_tests);
	for (int k = 0; k < KAT_STATUS_COUNT; k++)
	{
		const int i = ui_status_order[k];
		const u32 count = find_count(counted, keys[i]);
		if (count)
			add_text(out, size, " %s=%lu", kat_status_names[i], (unsigned long)count);
	}
	add_text(out, size, "\n");
	add_values(out, size, end, (const char* const[]){ "platform", NULL });
	add_values(out, size, info, (const char* const[]){ "n3ds", "n3ds_speedup", NULL });
	add_values(out, size, end, (const char* const[]){ "mem", "answers", "expect", "seed", NULL });
	const char* stopped = strstr(end, "stopped: ");
	if (stopped)
		add_text(out, size, " %s", stopped);
	return true;
}

static u32 summary_color(const char* word, int len, u32 rgb)
{
	const char* equals = memchr(word, '=', len);
	const int n = equals ? equals - word : 0;
	if (n == 10 && strncmp(word, "UNEXPECTED", n) == 0)
		return equals[1] == '0' ? COL_GOOD : COL_BAD;
	for (int i = 0; i < KAT_STATUS_COUNT; i++)
		if (n && n == (int)strlen(kat_status_names[i]) && strncmp(word, kat_status_names[i], n) == 0)
			return ui_status_colors[i];
	return rgb;
}

void summary_draw(int x, int y, int cols, int max, u32 rgb, const char* s)
{
	int col = 0, line = 0;
	while (*s && line < max)
	{
		int len = strcspn(s, " \n");
		if (len > cols)
			len = cols;
		if (col && col + len > cols)
		{
			col = 0;
			line++;
			continue;
		}
		ui_text(UI_TOP, x + 8 * col, y + line * UI_LINE, summary_color(s, len, rgb), "%.*s", len, s);
		col += len;
		s += len;
		if (*s == '\n')
		{
			col = 0;
			line++;
			s++;
		}
		else if (*s == ' ')
		{
			col++;
			s++;
		}
	}
}

void runview_result(const run_result* r)
{
	const u64 t0 = svcGetSystemTick();
	done++;
	snprintf(last_id, sizeof(last_id), "%s", r->id);
	counts[r->status]++;
	if (r->corr)
		counts[KAT_CORRUPT]++;
	char status[24], want[64];
	snprintf(status, sizeof(status), "%s%s", kat_status_names[r->status], r->corr ? "+CORR" : "");
	runview_status_text(want, sizeof(want), r->want_status);
	if (!r->expected)
	{
		// Counted as a corruption when the status itself was expected
		const bool only_canary = r->corr && expect_ok(r->want_status, r->status, 0);
		unexpected[only_canary ? KAT_CORRUPT : r->status]++;
		char line[200];
		snprintf(line, sizeof(line), "%s %s, expected %s", status, r->id, want);
		log_wrapped(line, ui_status_colors[r->status], strlen(status));
	}
	if (cfg.live)
	{
		char foot[64] = "";
		const ui_view v = { r->id, r->desc, r->cls, status, ui_status_colors[r->status], want, r->want_title, r->got,
		                    r->want, r->ngot, r->nwant, foot, false, r->values };
		// These two are not compared with the answer
		if (r->status != KAT_GUARD && r->status != KAT_TIMEOUT)
			ui_numbers(foot, sizeof(foot), &v, r->worst, r->bad);
		ui_show_test(&v);
	}
	draw();
	cost_ticks += svcGetSystemTick() - t0;
	cost_n++;
}

void runview_progress(char* out, size_t size)
{
	u32 bad = 0;
	for (int i = 0; i < KAT_STATUS_COUNT; i++)
		bad += unexpected[i];
	snprintf(out, size, "runs=%lu done=%lu total=%lu minutes=%lu timeouts=%lu unexpected=%lu at=%s", (unsigned long)runs,
	         (unsigned long)done, (unsigned long)total, (unsigned long)minutes, (unsigned long)counts[KAT_TIMEOUT],
	         (unsigned long)bad, last_id[0] ? last_id : "-");
}

double runview_cost_ms(void)
{
	return cost_n ? cost_ticks * 1e3 / SYSCLOCK_ARM11 / cost_n : 0;
}

const char* runview_poll(bool safe)
{
	if (aptShouldClose())
		return "the application was closed";
	// APT remembers the HOME button until it is handled here, so a press during a test waits for a safe one
	if (safe && aptShouldJumpToHome())
	{
		runview_note("The HOME Menu was opened, which may interfere with the tests that follow");
		// Registers the HOME Menu does not write and would draw with
		gpu_leave();
		// The HOME Menu stops the thread that writes
		io_drain();
		if (!aptMainLoop())
			return "the application was closed";
		ui_present(UI_TOP);
		ui_present(UI_BOTTOM);
	}
	if (net_take_stop())
		return "from the network";
	hidScanInput();
	if (!(hidKeysHeld() & KEY_B))
		hold_tick = 0;
	else if (!hold_tick)
		hold_tick = svcGetSystemTick();
	else if (svcGetSystemTick() - hold_tick > SYSCLOCK_ARM11 / 2)
		return "by the user";
	return NULL;
}
