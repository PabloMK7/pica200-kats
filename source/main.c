// PICA200 KATs, known answer tests of every PICA200 feature. See README.md and CONTRIBUTING.md
//
// The tool opens a menu (menu.c) to start a run, change pica200-kats.cfg (config.c, where every option is described)
// and browse the results (results.c). With automate=1 in pica200-kats.cfg the run starts by itself. pica200-kats.skip
// next to the 3dsx has tests to skip, see recover.c
// The output goes next to the 3dsx, pica200-kats.bin (dump.h), pica200-kats.idx (index.h) and pica200-kats.txt, whose
// last line starts with END. The next run overwrites it unless it is saved as pica200-kats.<n>.bin, .idx and .txt
// (runs.c)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "config.h"
#include "dump.h"
#include "index.h"
#include "io.h"
#include "kat.h"
#include "net.h"
#include "run.h"
#include "runs.h"
#include "ui.h"

static char base_dir[256];
static char summary[600];

static void find_base_dir(int argc, char** argv)
{
	if (argc > 0 && argv[0] && strncmp(argv[0], "sdmc:/", 6) == 0)
	{
		snprintf(base_dir, sizeof(base_dir), "%s", argv[0]);
		char* slash = strrchr(base_dir, '/');
		if (slash)
			*slash = 0;
		return;
	}
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/pica200-kats", 0777);
	snprintf(base_dir, sizeof(base_dir), "sdmc:/3ds/pica200-kats");
}

const char* base_directory(void)
{
	return base_dir;
}

const char* run_summary(void)
{
	return summary;
}

static char summary_shown[600];
static bool summary_failed;

const char* run_summary_text(bool* failed)
{
	*failed = summary_failed;
	return summary_shown;
}

static void summary_error(void)
{
	snprintf(summary_shown, sizeof(summary_shown), "%s", summary);
	summary_failed = true;
}

void kat_write_record(FILE* out, const char* id, bool ub, u32 status, u32 worst, u32 bad, const kat_time* time,
                      const kat_buf* bufs, int nbufs)
{
	dump_record r = { 0 };
	r.magic = RECORD_MAGIC;
	r.size = sizeof(r);
	for (int i = 0; i < nbufs; i++)
		r.size += sizeof(dump_buf) + ((bufs[i].bytes + 3) & ~3u);
	snprintf(r.id, sizeof(r.id), "%s", id);
	r.status = status;
	r.nbufs = nbufs;
	r.worst = worst;
	r.bad = bad;
	r.guest_build = time->build;
	r.guest_gpu = time->gpu;
	r.host_build = time->host_build;
	r.host_gpu = time->host_gpu;
	r.submits = time->submits;
	r.flags = ub ? RECORD_FLAG_UB : 0;
	index_add(r.id, status, io_tell(out));
	fwrite(&r, sizeof(r), 1, out);
	for (int i = 0; i < nbufs; i++)
	{
		const kat_buf* b = &bufs[i];
		const dump_buf d = { b->kind, b->format, b->width, b->height, b->bytes, b->tol.channel, b->tol.pixels, 0 };
		fwrite(&d, sizeof(d), 1, out);
		fwrite(b->data, 1, b->bytes, out);
		static const u8 pad[3];
		fwrite(pad, 1, ((b->bytes + 3) & ~3u) - b->bytes, out);
	}
}

static double ticks_us(u64 ticks)
{
	return ticks * 1e6 / SYSCLOCK_ARM11;
}

static u32 judge(const kat_test* t, const kat_buf* bufs, int nbufs, u32* worst, u32* bad)
{
	return gpu_guards_ok() ? answers_judge(t->id, bufs, nbufs, worst, bad) : KAT_GUARD;
}

static bool in_list(const char* list, const char* id)
{
	for (const char* p = list; *p;)
	{
		const char* end = strchr(p, ',');
		const size_t n = end ? (size_t)(end - p) : strlen(p);
		if (n && strncmp(id, p, n) == 0)
			return true;
		p += n + (end ? 1 : 0);
	}
	return false;
}

static u32 class_fails[KAT_CLASSES];
static FILE* capture_file;

const char* const kat_status_names[KAT_STATUS_COUNT] = { "PASS", "FAIL", "NOANS", "GUARD", "SHAPE", "TIME",
                                                       "SKIP", "CORR", "UB",    "CRASH" };

// What stands for each test in the SUMMARY line, its first unexpected draw or its first one, as in report.py
typedef struct {
	bool ran, corr, unexpected;
	u8 status;
} test_tally;
static test_tally* tally;

static void tally_draw(const kat_test* t, u32 status, bool corr, bool expected)
{
	test_tally* a = tally ? &tally[t - kat_tests] : NULL;
	if (a && (!a->ran || (!expected && !a->unexpected)))
		*a = (test_tally){ true, corr, !expected, status };
}

static void tally_write(FILE* txt)
{
	u32 counts[KAT_STATUS_COUNT] = { 0 }, total = 0, unexpected = 0;
	for (int i = 0; tally && i < kat_test_count; i++)
		if (tally[i].ran)
		{
			total++;
			counts[tally[i].status]++;
			counts[KAT_CORRUPT] += tally[i].corr;
			unexpected += tally[i].unexpected;
		}
	if (total)
		fprintf(txt,
		        "SUMMARY total=%lu pass=%lu fail=%lu timeout=%lu ub=%lu corrupt=%lu guard=%lu shape=%lu crash=%lu "
		        "skip=%lu noanswer=%lu unexpected=%lu\n",
		        (unsigned long)total, (unsigned long)counts[KAT_PASS], (unsigned long)counts[KAT_FAIL],
		        (unsigned long)counts[KAT_TIMEOUT], (unsigned long)counts[KAT_UB], (unsigned long)counts[KAT_CORRUPT],
		        (unsigned long)counts[KAT_GUARD], (unsigned long)counts[KAT_SHAPE], (unsigned long)counts[KAT_CRASH],
		        (unsigned long)counts[KAT_SKIP], (unsigned long)counts[KAT_NO_ANSWER], (unsigned long)unexpected);
	free(tally);
	tally = NULL;
}

// A test that was not drawn
static void not_run(const kat_test* t, u32 status, FILE* bin, FILE* txt, u32* counts)
{
	counts[status]++;
	kat_write_record(bin, t->id, t->ub, status, 0, 0, &(kat_time){ 0 }, NULL, 0);
	fprintf(txt, "%-5s %s\n", kat_status_names[status], t->id);
	const bool ok = expect_check(t, status, 0, txt);
	tally_draw(t, status, false, ok);
	kat_buf want[KAT_MAX_BUFS];
	const int n = answers_find(t->id, want, KAT_MAX_BUFS);
	runview_result(&(run_result){ .id = t->id, .desc = t->desc, .cls = t->cls, .values = &t->values, .status = status, .expected = ok,
	                              .want_status = expect_of(t, expect_platform_index()), .want = want,
	                              .nwant = n < 0 ? 0 : n });
}

// Runs one test and the canary after it. Returns why the run must stop, or NULL. safe tells whether the test leaves
// the GPU in a known good state
static const char* run_one(const kat_test* t, FILE* bin, FILE* txt, u32* counts, bool* safe)
{
	if (t->crash_emu && on_azahar() && !cfg.capture)
	{
		not_run(t, KAT_CRASH, bin, txt, counts);
		*safe = true;
		return NULL;
	}
	const char* expected = expect_of(t, expect_platform_index());
	// Marks the test in Azahar's log (Debug_Emulated), for traces of the emulator
	if (on_azahar())
		svcOutputDebugString(t->id, strlen(t->id));

	if (capture_file)
		gpu_capture(capture_file, t->id);
	kat_ctx c = { 0 };
	c.tol_color = t->tol;
	gpu_begin(&c);
	kat_target(&c, KAT_RGBA8, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	kat_program(&c, PROG_PASS);
	kat_std_attribs();
	t->fn(&c, t->param);
	kat_buf bufs[KAT_MAX_BUFS];
	int nbufs = 0;
	gpu_finish(&c, bufs, &nbufs);
	if (cfg.capture)
	{
		fprintf(txt, "CAP   %s\n", t->id);
		*safe = true;
		return NULL;
	}

	u32 worst = 0, bad = 0;
	u32 status = c.timed_out ? KAT_TIMEOUT : judge(t, bufs, nbufs, &worst, &bad);
	if (t->ub && (status == KAT_PASS || status == KAT_FAIL || status == KAT_NO_ANSWER))
		status = KAT_UB;
	counts[status]++;
	if (status == KAT_FAIL)
		class_fails[t->cls]++;
	kat_write_record(bin, t->id, t->ub, status, worst, bad, &c.time, bufs, c.timed_out ? 0 : nbufs);
	if (c.timed_out)
	{
		fprintf(txt, "%-5s %-48s reset 0x%08lX\n", kat_status_names[status], t->id, (unsigned long)c.reset_result);
		if (!on_azahar())
			for (u32 w = 0; w < sizeof(c.hang_ext) / 4; w++)
				fprintf(txt, "%s%08lX", w % 8 ? " " : w ? "\n  " : "  ext at the timeout\n  ",
				        (unsigned long)c.hang_ext[w]);
		if (!on_azahar())
			fprintf(txt, "\n");
	}
	else
		fprintf(txt,
		        "%-5s %-48s worst=%lu bad=%lu build=%.1fus gpu=%.1fus host_build=%.1fus host_gpu=%.1fus\n",
		        kat_status_names[status], t->id, (unsigned long)worst, (unsigned long)bad, ticks_us(c.time.build),
		        ticks_us(c.time.gpu), c.time.host_build / 1e3, c.time.host_gpu / 1e3);
	// The canary is drawn over the buffers
	static u8 images[KAT_MAX_BUFS][KAT_MAX_DIM * KAT_MAX_DIM * 4];
	kat_buf want[KAT_MAX_BUFS];
	const int nwant = answers_find(t->id, want, KAT_MAX_BUFS);
	if (c.timed_out)
		nbufs = 0;
	for (int i = 0; i < nbufs; i++)
	{
		memcpy(images[i], bufs[i].data, bufs[i].bytes);
		bufs[i].data = images[i];
	}
	run_result view = { .id = t->id, .desc = t->desc, .cls = t->cls, .values = &t->values, .status = status, .worst = worst, .bad = bad,
		                .want_status = expected, .got = bufs, .want = want,
		                .ngot = nbufs, .nwant = nwant < 0 ? 0 : nwant };

	const bool reset = t->reset_after || (cfg.reset[0] && in_list(cfg.reset, t->id));
	if (reset)
		fprintf(txt, "RESET %-48s 0x%08lX\n", t->id, (unsigned long)gpu_reset());
	if (c.timed_out && !gpu_auto_reset())
	{
		view.expected = expect_check(t, status, -1, txt);
		tally_draw(t, status, false, view.expected);
		runview_result(&view);
		return "the GPU hung";
	}
	int canary = KAT_CANARY_OK;
	const bool drawn = cfg.canary || c.timed_out || reset;
	if (drawn)
	{
		canary = kat_canary_check(bin, txt, t->id);
		if (canary != KAT_CANARY_OK)
			counts[KAT_CORRUPT]++;
	}
	// A canary drawn after the reset cannot show what the test left behind
	view.corr = drawn && canary != KAT_CANARY_OK;
	view.expected = expect_check(t, status, drawn && !reset ? canary != KAT_CANARY_OK : -1, txt);
	tally_draw(t, status, view.corr, view.expected);
	runview_result(&view);
	// Undefined tests depend on what is drawn before them, and what they leave is not known either
	*safe = !t->ub && canary == KAT_CANARY_OK && (!c.timed_out || drawn);
	if (canary == KAT_CANARY_LOST)
		return "the GPU was left corrupted";
	// Every line reaches the SD card, so the log of a run that freezes the console is kept
	io_sync(txt);
	return NULL;
}

static void list_kats(FILE* txt)
{
	for (int i = 0; i < kat_test_count; i++)
	{
		const kat_test* t = &kat_tests[i];
		fprintf(txt, "LIST %s fn=%08lX param=%d tol=%lu,%u%s%s%s class=%s desc=%s\n", t->id,
		        (unsigned long)(uintptr_t)t->fn, t->param,
		        (unsigned long)t->tol.channel, (unsigned)t->tol.pixels,
		        t->ub ? " ub" : "", t->reset_after ? " reset_after" : "", t->crash_emu ? " crash_emu" : "",
		        kat_class_names[t->cls], t->desc);
	}
	fprintf(txt, "END %d tests\n", kat_test_count);
}

static u32 next_random(u32* x)
{
	*x ^= *x << 13;
	*x ^= *x >> 17;
	*x ^= *x << 5;
	return *x;
}

// The order of repetition rep, which depends on the seed and rep only. The normal order has the spec tests first, then
// the quirk ones and the illdef ones, and every second repetition of the alternate one goes through it backwards. A
// shuffle has every test once. A random order draws every entry from all the selected tests, so some repeat and others
// are left out, and has -1 at the end when there is a filter
static void order_of(int* order, u32 rep)
{
	int at = 0;
	const bool by_class = cfg.order == ORDER_NORMAL || cfg.order == ORDER_ALTERNATE;
	for (u32 cls = KAT_SPEC; cls < KAT_CLASSES && by_class; cls++)
		for (int i = 0; i < kat_test_count; i++)
			if (kat_tests[i].cls == cls)
				order[cfg.order == ORDER_ALTERNATE && rep % 2 ? kat_test_count - 1 - at++ : at++] = i;
	for (int i = 0; i < kat_test_count && !by_class; i++)
		order[i] = i;
	if (cfg.order != ORDER_SHUFFLE && cfg.order != ORDER_RANDOM)
		return;
	u32 x = cfg.seed * 0x9E3779B9u + rep * 0x85EBCA6Bu + 1;
	if (x == 0)
		x = 1;
	if (cfg.order == ORDER_RANDOM)
	{
		int* pool = malloc(kat_test_count * sizeof(int));
		int n = 0;
		for (int i = 0; i < kat_test_count; i++)
			if (kat_selected(i))
				pool[n++] = i;
		for (int i = 0; i < kat_test_count; i++)
			order[i] = i < n ? pool[next_random(&x) % (u32)n] : -1;
		free(pool);
		return;
	}
	for (int i = kat_test_count - 1; i > 0; i--)
	{
		const int j = next_random(&x) % (u32)(i + 1);
		const int t = order[i];
		order[i] = order[j];
		order[j] = t;
	}
}

// With several combinations in only= or with variants=, draws each combination alone, once per variant
static const char* stress_list(kat_stress_cfg stress, FILE* bin, FILE* txt)
{
	const char* stop = NULL;
	stress.part = true;
	for (int set = 0; set < 4 && !stop; set++)
	{
		const char* k = cfg.only[set];
		while (*k && !stop)
		{
			// K or K@N, where N stages are kept by the variants without a number of their own
			char* at;
			stress.only = strtol(k, &at, 0);
			const u32 entry_stages = *at == '@' ? strtoul(at + 1, NULL, 10) : 0;
			const char* v = cfg.variants[set];
			do
			{
				// A leading number keeps that many combiner stages. Then r and a hex digit or o and a digit replace the
				// last one kept (probe_source and probe_operand), and the disable= letters follow
				const size_t n = strcspn(v, ",");
				char* rest;
				stress.stages = strtoul(v, &rest, 10);
				if (rest == v)
					stress.stages = entry_stages;
				stress.probe_source = -1;
				stress.probe_operand = 0;
				if (*rest == 'r' && rest[1])
				{
					const char h[2] = { rest[1], 0 };
					stress.probe_source = strtol(h, NULL, 16);
					rest += 2;
				}
				else if (*rest == 'o' && rest[1] >= '1' && rest[1] <= '3')
				{
					stress.probe_operand = rest[1] - '0';
					rest += 2;
				}
				snprintf(stress.disable, sizeof(stress.disable), "%.*s", (int)(n - (rest - v)), rest);
				fprintf(txt, "VARIANT stress.%ld stages=%lu probe=%ld oprobe=%ld disable=%s\n", (long)stress.only,
				        (unsigned long)stress.stages, (long)stress.probe_source, (long)stress.probe_operand, stress.disable);
				stop = kat_stress(&stress, bin, txt);
				v += n;
			} while (*v++ && !stop);
			k += strcspn(k, ",");
			if (*k)
				k++;
		}
	}
	fprintf(txt, "END stress list%s%s\n", stop ? " stopped: " : "", stop ? stop : "");
	return stop;
}

static const char* stress_mode(FILE* bin, FILE* txt)
{
	kat_stress_cfg stress = { cfg.seed, cfg.count, cfg.batch, cfg.frames, -1, cfg.stages, "", false, -1, 0 };
	snprintf(stress.disable, sizeof(stress.disable), "%s", cfg.disable);
	const bool list = strchr(cfg.only[0], ',') || cfg.variants[0][0] || cfg.only[1][0];
	runview_begin("Stress mode", list ? 0 : cfg.only[0][0] ? 1 : cfg.count, 0);
	if (list)
		return stress_list(stress, bin, txt);
	if (cfg.only[0][0])
		stress.only = strtol(cfg.only[0], NULL, 0);
	return kat_stress(&stress, bin, txt);
}

static const char* run_kats(FILE* bin, FILE* txt)
{
	u32 counts[KAT_STATUS_COUNT] = { 0 };
	int run = 0;
	const char* stop = NULL;
	bool safe = true;
	memset(class_fails, 0, sizeof(class_fails));
	tally = calloc(kat_test_count, sizeof(*tally));
	// The cache size the vinput.vertex_cache.num_* tests change, through Luma's mapping of the PICA registers
	if (!on_azahar())
		fprintf(txt, "POST_VERTEX_CACHE_NUM 0x%08lX\n",
		        (unsigned long)((vu32*)0x90401000)[GPUREG_POST_VERTEX_CACHE_NUM]);
	if (answers_run())
		fprintf(txt, "INFO reference=%s platform=%s tests=%d\n", answers_source(),
		        expect_platform_name(answers_run_platform()), answers_count());
	int* order = malloc(kat_test_count * sizeof(int));
	int* seq = NULL;
	int seq_n = 0;
	for (const char* p = cfg.sequence; *p;)
	{
		const char* end = strchr(p, ',');
		const size_t n = end ? (size_t)(end - p) : strlen(p);
		int found = -1;
		for (int j = 0; j < kat_test_count && found < 0; j++)
			if (strlen(kat_tests[j].id) == n && strncmp(kat_tests[j].id, p, n) == 0)
				found = j;
		if (found < 0)
			fprintf(txt, "SEQUENCE unknown %.*s\n", (int)n, p);
		else
		{
			seq = realloc(seq, (seq_n + 1) * sizeof(int));
			seq[seq_n++] = found;
		}
		p += n + (end ? 1 : 0);
	}
	if (seq_n)
		fprintf(txt, "SEQUENCE %d tests\n", seq_n);
	const int per_round = seq_n ? seq_n : kat_test_count;
	if (cfg.order == ORDER_SHUFFLE || cfg.order == ORDER_RANDOM)
		fprintf(txt, "ORDER %s seed=%lu\n", cfg.order == ORDER_RANDOM ? "random" : "shuffle", (unsigned long)cfg.seed);
	u32 total = seq_n;
	for (int i = 0; i < kat_test_count && !seq_n; i++)
		total += kat_selected(i);
	runview_begin(seq_n ? "Sequence" : "Known answer tests", cfg.minutes ? 0 : total * cfg.repeat, cfg.minutes);
	if (kat_canary_check(bin, txt, "start") == KAT_CANARY_LOST)
		stop = "the known image cannot be drawn";
	else if (reference_failed())
		stop = "the reference cannot be read";
	else if (!total)
		stop = "no test is selected";
	const u64 start = svcGetSystemTick();
	const int rounds = cfg.minutes ? 100000 : cfg.repeat;
	for (int i = 0; i < per_round * rounds && !stop; i++)
	{
		const int k = i % per_round;
		if (k == 0 && cfg.minutes)
		{
			const u32 elapsed_s = (u32)((svcGetSystemTick() - start) / SYSCLOCK_ARM11);
			if (i > 0 && elapsed_s >= cfg.minutes * 60)
				break;
			fprintf(txt, "ROUND %d at %lu s\n", i / per_round + 1, (unsigned long)elapsed_s);
			runview_round(i / per_round + 1);
			io_sync(txt);
		}
		if (k == 0 && !seq_n)
			order_of(order, i / per_round);
		if (!seq_n && order[k] < 0)
			continue;
		const int at = seq_n ? seq[k] : order[k];
		const kat_test* t = &kat_tests[at];
		if (!seq_n && !kat_selected(at))
			continue;
		run++;
		if (kat_skipped(t->id))
		{
			not_run(t, KAT_SKIP, bin, txt, counts);
			stop = runview_poll(safe);
			continue;
		}
		if (cfg.between[0])
			for (int r = 0; r < (int)cfg.between_n && !stop; r++)
				for (int j = 0; j < kat_test_count && !stop; j++)
					if (in_list(cfg.between, kat_tests[j].id) && !kat_selected(j))
					{
						run++;
						stop = run_one(&kat_tests[j], bin, txt, counts, &safe);
					}
		if (!stop)
			stop = run_one(t, bin, txt, counts, &safe);
		if (!stop)
			stop = runview_poll(safe);
		if (run % 50 == 0)
			io_sync(bin);
		if (!stop && io_failed())
			stop = "the SD card cannot be written";
	}
	free(order);
	free(seq);
	// A stopped run did not check every test
	const char* result = expect_unexpected() || stop ? "failed" : "ok";
	fprintf(txt, "INFO ui=%.1fms per test\n", runview_cost_ms());
	io_report(txt);
	tally_write(txt);
	fprintf(txt,
	        "END tests=%d pass=%lu fail=%lu noanswer=%lu guard=%lu shape=%lu timeout=%lu skip=%lu corrupt=%lu "
	        "ub=%lu crash=%lu fail_spec=%lu fail_quirk=%lu fail_illdef=%lu resets=%lu answers=%s mem=%s "
	        "platform=%s expect=%s unexpected=%lu result=%s%s%s\n",
	        run, (unsigned long)counts[0], (unsigned long)counts[1], (unsigned long)counts[2],
	        (unsigned long)counts[3], (unsigned long)counts[4], (unsigned long)counts[5], (unsigned long)counts[6],
	        (unsigned long)counts[7], (unsigned long)counts[KAT_UB], (unsigned long)counts[KAT_CRASH],
	        (unsigned long)class_fails[KAT_SPEC], (unsigned long)class_fails[KAT_QUIRK], (unsigned long)class_fails[KAT_ILLDEF],
	        (unsigned long)gpu_reset_count(), answers_source(), gpu_vram() ? "vram" : "fcram", expect_platform(),
	        expect_source(), (unsigned long)expect_unexpected(), result, stop ? " stopped: " : "", stop ? stop : "");
	return stop;
}

// A broken test registry, reported in pica200-kats.txt as well as on the screen
void kat_fatal(const char* msg)
{
	ui_clear(UI_TOP);
	ui_wrap(UI_TOP, 0, 0, UI_COLS_TOP, 26, COL_BAD, msg);
	ui_present(UI_TOP);
	char path[300];
	snprintf(path, sizeof(path), "%s/pica200-kats.txt", base_dir);
	FILE* txt = fopen(path, "w");
	if (txt)
	{
		fprintf(txt, "END %s\n", msg);
		fclose(txt);
	}
	svcBreak(USERBREAK_PANIC);
}

// Copies the END line, the last one of the text output, for the network
static void read_summary(const char* path)
{
	summary[0] = 0;
	FILE* f = fopen(path, "r");
	if (!f)
		return;
	static char line[1024];
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, size > 1000 ? size - 1000 : 0, SEEK_SET);
	while (fgets(line, sizeof(line), f))
		if (strncmp(line, "END ", 4) == 0)
			snprintf(summary, sizeof(summary), "%.*s", (int)strcspn(line + 4, "\r\n"), line + 4);
	fclose(f);
}

// Ticks of a fixed CPU loop. The tick counter does not follow the CPU speed, so they tell the one in use
static u32 cpu_loop_ticks(void)
{
	u32 best = UINT32_MAX;
	for (int i = 0; i < 5; i++)
	{
		u32 n = 100000;
		const u64 start = svcGetSystemTick();
		__asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n) : : "cc");
		const u32 ticks = (u32)(svcGetSystemTick() - start);
		if (ticks < best)
			best = ticks;
	}
	return best;
}

void run_suite(void)
{
	char path[300], index_path[300];
	results_close();
	runs_make_room();
	reference_apply();
	gpu_set_auto_reset(cfg.reset_on_timeout);
	gpu_set_vram(cfg.vram);
	gpu_set_timeout_ms(cfg.timeout_ms);
	gpu_reset_count_clear();
	expect_begin();

	index_clear();
	io_begin();
	snprintf(path, sizeof(path), "%s/pica200-kats.bin", base_dir);
	FILE* bin = io_create(path);
	snprintf(path, sizeof(path), "%s/pica200-kats.txt", base_dir);
	FILE* txt = io_create(path);
	if (!bin || !txt)
	{
		if (bin)
			fclose(bin);
		if (txt)
			fclose(txt);
		io_end();
		snprintf(summary, sizeof(summary), "Cannot open the output files in %s", base_dir);
		summary_error();
		return;
	}
	const u32 flags = answers_run() << DUMP_REFERENCE_SHIFT | (on_azahar() ? DUMP_FLAG_AZAHAR : 0) | (cfg.canary ? DUMP_FLAG_CANARY : 0);
	const dump_header h = { DUMP_MAGIC, DUMP_VERSION, flags, expect_platform_index() + 1 };
	fwrite(&h, sizeof(h), 1, bin);
	fprintf(txt, "INFO version=%s\n", KAT_VERSION);
	bool n3ds = false;
	APT_CheckNew3DS(&n3ds);
	// CFG11_GPU_N3DS_CNT, through Luma's mapping. libn3ds sets bit 1 in New 3DS mode against texture glitches
	if (n3ds && !on_azahar())
		fprintf(txt, "INFO CFG11_GPU_N3DS_CNT=%02X\n", *(vu8*)0x90140400);
	// libctru sets it again after the HOME Menu
	if (n3ds)
		osSetSpeedupEnable(cfg.n3ds_speedup);
	fprintf(txt, "INFO n3ds=%d n3ds_speedup=%lu cpu_loop=%lu ticks\n", n3ds, (unsigned long)(n3ds && cfg.n3ds_speedup),
	        (unsigned long)cpu_loop_ticks());

	if (cfg.mode == MODE_LIST)
		list_kats(txt);
	else
	{
		// A run goes on with the lid closed. The HOME button is handled between tests (runview_poll)
		aptSetSleepAllowed(false);
		kat_canary_begin();
		snprintf(path, sizeof(path), "%s/pica200-kats.cap", base_dir);
		if (cfg.mode == MODE_KAT && cfg.capture)
			capture_file = fopen(path, "wb");
		if (cfg.mode == MODE_KAT)
			run_kats(bin, txt);
		else
			stress_mode(bin, txt);
		if (capture_file)
		{
			gpu_capture(NULL, NULL);
			fclose(capture_file);
			capture_file = NULL;
		}
		// Nothing a test left behind reaches the next run or the next program
		gpu_reset();
		gpu_leave();
		aptSetSleepAllowed(!cfg.network);
	}
	if (n3ds)
		osSetSpeedupEnable(false);
	const u32 size = io_tell(bin);
	fclose(bin);
	fclose(txt);
	io_end();
	snprintf(path, sizeof(path), "%s/pica200-kats.txt", base_dir);
	read_summary(path);
	summary_failed = false;
	summary_read(path, summary_shown, sizeof(summary_shown));
	snprintf(index_path, sizeof(index_path), "%s/pica200-kats.idx", base_dir);
	if (!io_failed())
		index_save(index_path, size);
	index_clear();
	if (io_failed())
	{
		snprintf(summary, sizeof(summary), "The SD card could not be written, the output is not complete");
		summary_error();
	}
}

int main(int argc, char** argv)
{
	gfxInitDefault();
	ui_init();
	romfsInit();

	find_base_dir(argc, argv);
	config_load(base_dir);
	net_init(base_dir, argc > 0 ? argv[0] : NULL);
	kat_recover_init(base_dir);
	gpu_init();
	kat_register_all();
	config_apply_filter();

	char path[300];
	reference_apply();
	snprintf(path, sizeof(path), "%s/expect.tsv", base_dir);
	expect_init(path);

	menu_run();
	results_close();

	net_exit();
	romfsExit();
	gfxExit();
	return 0;
}
