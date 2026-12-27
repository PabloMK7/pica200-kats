// Going on after a test hangs or corrupts the GPU on hardware.
//
// A submit that does not finish within the timeout resets the GPU, see gpu.c. After every test the canary is drawn and
// compared exactly with its first image of the run. When it differs, the GPU is reset and the canary drawn again. If it
// is still wrong, or with reset_on_timeout=0 at the first problem, the run stops
// The tests in pica200-kats.skip, a list with an id per line that the user writes, are not drawn
// Every run ends with a GPU reset (run_suite in main.c), so the next one starts clean
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "io.h"
#include "kat.h"
#include "ui.h"

#define MAX_SKIP 256

static char base[256];
static char skip_ids[MAX_SKIP][KAT_ID_LEN];
static int skip_count;

static u8 canary_ref[KAT_MAX_BUFS][KAT_MAX_DIM * KAT_MAX_DIM * 4];
static kat_buf canary_bufs[KAT_MAX_BUFS];
static int canary_nbufs = -1;

static void path_of(char* out, size_t size, const char* name)
{
	snprintf(out, size, "%s/%s", base, name);
}

static void skip_add(const char* id)
{
	if (skip_count < MAX_SKIP && !kat_skipped(id))
		snprintf(skip_ids[skip_count++], KAT_ID_LEN, "%.63s", id);
}

bool kat_skipped(const char* id)
{
	for (int i = 0; i < skip_count; i++)
		if (strcmp(skip_ids[i], id) == 0)
			return true;
	return false;
}

void kat_recover_init(const char* base_dir)
{
	snprintf(base, sizeof(base), "%s", base_dir);
	char path[300], line[160];
	skip_count = 0;
	path_of(path, sizeof(path), "pica200-kats.skip");
	FILE* f = fopen(path, "r");
	if (f)
	{
		while (fgets(line, sizeof(line), f))
		{
			line[strcspn(line, " \r\n")] = 0;
			if (line[0] && line[0] != '#')
				skip_add(line);
		}
		fclose(f);
	}
}

void kat_canary_begin(void)
{
	canary_nbufs = -1;
}

int kat_skip_count(void)
{
	return skip_count;
}

void kat_skip_clear(void)
{
	char path[300];
	path_of(path, sizeof(path), "pica200-kats.skip");
	remove(path);
	skip_count = 0;
}

static void canary_draw(kat_ctx* c, kat_buf* bufs, int* nbufs)
{
	memset(c, 0, sizeof(*c));
	gpu_begin(c);
	kat_target(c, KAT_RGBA8, KAT_NO_DEPTH, 32, 32, KAT_CLEAR, 0);
	kat_program(c, PROG_PASS);
	kat_std_attribs();
	kat_canary(c, 0);
	gpu_finish(c, bufs, nbufs);
}

static bool canary_same(const kat_ctx* c, const kat_buf* bufs, int nbufs)
{
	if (c->timed_out || !gpu_guards_ok() || nbufs != canary_nbufs)
		return false;
	for (int i = 0; i < nbufs; i++)
		if (bufs[i].bytes != canary_bufs[i].bytes || memcmp(bufs[i].data, canary_ref[i], bufs[i].bytes) != 0)
			return false;
	return true;
}

int kat_canary_check(FILE* bin, FILE* txt, const char* after)
{
	kat_ctx c;
	kat_buf bufs[KAT_MAX_BUFS];
	int nbufs = 0;
	canary_draw(&c, bufs, &nbufs);
	if (canary_nbufs < 0)
	{
		if (c.timed_out || !gpu_guards_ok())
		{
			fprintf(txt, "CANARY first draw failed%s\n", c.timed_out ? " (timeout)" : " (guards)");
			return KAT_CANARY_LOST;
		}
		for (int i = 0; i < nbufs; i++)
		{
			memcpy(canary_ref[i], bufs[i].data, bufs[i].bytes);
			canary_bufs[i] = bufs[i];
			canary_bufs[i].data = canary_ref[i];
		}
		canary_nbufs = nbufs;
		return KAT_CANARY_OK;
	}
	if (canary_same(&c, bufs, nbufs))
		return KAT_CANARY_OK;

	char id[KAT_ID_LEN];
	snprintf(id, sizeof(id), "canary@%s", after);
	u32 worst = 0, bad = 0;
	for (int i = 0; i < nbufs && i < canary_nbufs && !c.timed_out; i++)
		if (bufs[i].bytes == canary_bufs[i].bytes)
			kat_compare(&bufs[i], &canary_bufs[i], &worst, &bad);
	kat_write_record(bin, id, false, KAT_CORRUPT, worst, bad, &c.time, bufs, c.timed_out ? 0 : nbufs);
	if (!gpu_auto_reset())
	{
		fprintf(txt, "CORRUPT %-46s canary worst=%lu bad=%lu%s\n", after, (unsigned long)worst, (unsigned long)bad,
		        c.timed_out ? " (timeout)" : "");
		io_sync(txt);
		return KAT_CANARY_LOST;
	}

	const Result reset = gpu_reset();
	canary_draw(&c, bufs, &nbufs);
	const bool recovered = canary_same(&c, bufs, nbufs);
	fprintf(txt, "CORRUPT %-46s canary worst=%lu bad=%lu, reset 0x%08lX, %s\n", after, (unsigned long)worst,
	        (unsigned long)bad, (unsigned long)reset, recovered ? "recovered" : "still wrong");
	io_sync(txt);
	return recovered ? KAT_CANARY_RESET : KAT_CANARY_LOST;
}
