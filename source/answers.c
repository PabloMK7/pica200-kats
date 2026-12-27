// What the results are compared with. The known answers, answers.bin next to the 3dsx when there is one, otherwise the
// one in romfs, or the results of an earlier run (reference in pica200-kats.cfg, runs.c), which also tell the expected
// statuses then.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dump.h"
#include "index.h"
#include "kat.h"

typedef struct {
	const dump_record* record; // NULL when no draw of the test left images
	char* statuses;            // what the run gave, as in expect.tsv. NULL for the known answers
	char id[KAT_ID_LEN];
} answer;

static answer* answers;
static u32 count;
static u8* file; // holds the records of the known answers. Those of a run are allocated one by one
static char source[32] = "none";
static u32 run_hash; // 0 for the known answers
static int run_platform;

static void unload(void)
{
	for (u32 i = 0; i < count; i++)
	{
		if (!file)
			free((void*)answers[i].record);
		free(answers[i].statuses);
	}
	free(answers);
	free(file);
	answers = NULL;
	file = NULL;
	count = 0;
	run_hash = 0;
	snprintf(source, sizeof(source), "none");
}

static bool load(const char* path)
{
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	u8* data = size > (long)sizeof(dump_header) ? malloc(size) : NULL;
	const bool ok = data && fread(data, 1, size, f) == (size_t)size;
	fclose(f);
	const dump_header* h = (const dump_header*)data;
	if (!ok || h->magic != DUMP_MAGIC || h->version != DUMP_VERSION)
	{
		free(data);
		return false;
	}

	u32 room = 0;
	for (u32 at = sizeof(dump_header); at + sizeof(dump_record) <= (u32)size;)
	{
		const dump_record* r = (const dump_record*)(data + at);
		if (r->magic != RECORD_MAGIC || r->size < sizeof(dump_record) || r->size > (u32)size - at)
			break;
		if (count == room)
		{
			room += 2048;
			answers = realloc(answers, room * sizeof(answer));
		}
		answer* a = &answers[count++];
		*a = (answer){ .record = r };
		snprintf(a->id, sizeof(a->id), "%.*s", (int)sizeof(r->id) - 1, r->id);
		at += r->size;
	}
	file = data;
	return true;
}

bool answers_load(const char* sd_path)
{
	unload();
	if (load(sd_path))
		snprintf(source, sizeof(source), "sd");
	else if (load("romfs:/answers.bin"))
		snprintf(source, sizeof(source), "romfs");
	return file != NULL;
}

// A run as the reference

typedef struct {
	u32 at;            // first draw with images, or 0
	u16 clean, corr;   // statuses of its draws, a bit each, without and with a change of the canary after them
	bool seen;
} run_test;

// The statuses that repeat what the run gave
static char* statuses_text(u32 clean, u32 corr)
{
	// A test with images passes when it draws them again. One that was not drawn says nothing about the next run
	const u32 judged = 1u << KAT_PASS | 1u << KAT_FAIL | 1u << KAT_NO_ANSWER | 1u << KAT_SHAPE;
	const u32 not_drawn = 1u << KAT_SKIP | 1u << KAT_CRASH;
	u32 sets[2] = { clean, corr };
	char text[256] = "";
	size_t n = 0;
	for (int c = 0; c < 2; c++)
	{
		if (sets[c] & judged)
			sets[c] = (sets[c] & ~judged) | 1u << KAT_PASS;
		if (sets[c] & not_drawn)
			sets[c] |= 1u << KAT_NO_ANSWER;
		for (int s = 0; s < KAT_STATUS_COUNT; s++)
			if (sets[c] >> s & 1)
				n += snprintf(text + n, sizeof(text) - n, "%s%s%s", n ? "|" : "", expect_status_name(s),
				              c ? "+corr" : "");
	}
	return strdup(text);
}

static dump_record* read_record(FILE* f, u32 at, const char* id)
{
	const u32 largest = sizeof(dump_record) + KAT_MAX_BUFS * (sizeof(dump_buf) + KAT_MAX_DIM * KAT_MAX_DIM * 4);
	dump_record r;
	if ((u32)ftell(f) != at)
		fseek(f, at, SEEK_SET);
	if (fread(&r, sizeof(r), 1, f) != 1 || r.magic != RECORD_MAGIC || r.size < sizeof(r) || r.size > largest ||
	    strncmp(r.id, id, sizeof(r.id)) != 0)
		return NULL;
	dump_record* out = malloc(r.size);
	if (!out)
		return NULL;
	*out = r;
	if (fread(out + 1, 1, r.size - sizeof(r), f) != r.size - sizeof(r))
	{
		free(out);
		return NULL;
	}
	return out;
}

static void hash_bytes(const void* data, size_t n)
{
	for (const u8* p = data; n--; p++)
		run_hash = (run_hash ^ *p) * 16777619u;
}

// Fills the answers from the index of the run
static bool load_records(FILE* f, bool canary_known)
{
	const int names = index_name_count();
	run_test* tests = calloc(names + 1, sizeof(run_test));
	answers = calloc(names + 1, sizeof(answer));
	bool ok = tests && answers;
	int last = -1, last_status = 0;
	for (int i = 0; ok && i < index_count(); i++)
	{
		const index_record* x = index_get(i);
		const char* id = index_name(x->name);
		const char* after = strchr(id, '@');
		if (after)
		{
			// The canary comes right after its test
			if (last >= 0 && strcmp(index_name(last), after + 1) == 0)
				tests[last].corr |= 1u << last_status;
			continue;
		}
		last = -1;
		if (strncmp(id, "stress.", 7) == 0 || x->status >= KAT_STATUS_COUNT)
			continue;
		run_test* t = &tests[x->name];
		t->seen = true;
		last = x->name;
		last_status = x->status;
		const bool drawn = x->status != KAT_TIMEOUT && x->status != KAT_SKIP && x->status != KAT_CRASH;
		if (drawn && !t->at)
			t->at = x->at;
		// A changed canary follows the draw in the dump
		const char* next = i + 1 < index_count() ? strchr(index_name(index_get(i + 1)->name), '@') : NULL;
		if (!next || strcmp(next + 1, id) != 0)
			t->clean |= 1u << x->status;
	}
	run_hash = 2166136261u;
	for (int i = 0; ok && i < names; i++)
	{
		if (!tests[i].seen)
			continue;
		answer* a = &answers[count++];
		snprintf(a->id, sizeof(a->id), "%s", index_name(i));
		a->statuses = statuses_text(tests[i].clean, tests[i].corr | (canary_known ? 0 : tests[i].clean));
		hash_bytes(a->id, strlen(a->id));
		hash_bytes(a->statuses, strlen(a->statuses));
		if (!tests[i].at)
			continue;
		a->record = read_record(f, tests[i].at, a->id);
		ok = a->record != NULL;
		// Its times make every run different
		if (ok)
			hash_bytes(a->record, sizeof(dump_record));
	}
	free(tests);
	run_hash = (run_hash ^ run_hash >> 24) & 0xFFFFFF;
	if (!run_hash)
		run_hash = 1;
	return ok && count;
}

bool answers_load_run(const char* path, const char* index_path, const char* name)
{
	unload();
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	setvbuf(f, NULL, _IOFBF, 0x8000);
	dump_header h;
	bool ok = fread(&h, sizeof(h), 1, f) == 1 && h.magic == DUMP_MAGIC && h.version == DUMP_VERSION &&
	          index_open(f, index_path);
	ok = ok && load_records(f, h.flags & DUMP_FLAG_CANARY);
	index_clear();
	fclose(f);
	if (!ok)
	{
		unload();
		return false;
	}
	// A run in Azahar whose header has no platform could be of any renderer
	run_platform = h.platform ? (int)h.platform - 1 : h.flags & DUMP_FLAG_AZAHAR ? -1 : 0;
	answers_rename(name);
	return true;
}

void answers_rename(const char* name)
{
	snprintf(source, sizeof(source), "%s", name);
}

const char* answers_source(void)
{
	return source;
}

u32 answers_run(void)
{
	return run_hash;
}

int answers_run_platform(void)
{
	return run_platform;
}

int answers_count(void)
{
	return count;
}

static const answer* find(const char* id)
{
	// Searches come in about the order of the answers
	static u32 hint;
	for (u32 i = 0; i < count; i++)
	{
		const u32 k = (hint + i) % count;
		if (strcmp(answers[k].id, id) == 0)
		{
			hint = k;
			return &answers[k];
		}
	}
	return NULL;
}

const char* answers_statuses(const char* id)
{
	const answer* a = find(id);
	return a ? a->statuses : NULL;
}

int answers_find(const char* id, kat_buf* bufs, int max)
{
	const answer* a = find(id);
	if (!a || !a->record)
		return -1;
	const dump_record* r = a->record;
	const u8* p = (const u8*)(r + 1);
	const u8* end = (const u8*)r + r->size;
	int n = 0;
	for (; n < (int)r->nbufs && n < max && (size_t)(end - p) >= sizeof(dump_buf); n++)
	{
		const dump_buf* b = (const dump_buf*)p;
		if (b->kind > KAT_BUF_SHADOW || b->width > KAT_MAX_DIM || b->height > KAT_MAX_DIM ||
		    b->bytes > (size_t)(end - p) - sizeof(dump_buf) ||
		    b->width * b->height * kat_bpp(b->kind, b->format) > b->bytes)
			break;
		bufs[n] = (kat_buf){ b->kind, b->format, b->width, b->height, b->bytes,
		                     { b->tol_channel, b->tol_pixels }, (u8*)(b + 1) };
		p += sizeof(dump_buf) + ((b->bytes + 3) & ~3u);
	}
	return n;
}

u32 answers_judge(const char* id, const kat_buf* bufs, int nbufs, u32* worst, u32* bad)
{
	*worst = *bad = 0;
	kat_buf want[KAT_MAX_BUFS];
	const int n = answers_find(id, want, KAT_MAX_BUFS);
	if (n < 0)
		return KAT_NO_ANSWER;
	if (n != nbufs)
		return KAT_SHAPE;
	u32 status = KAT_PASS;
	for (int i = 0; i < n; i++)
	{
		const kat_buf* g = &bufs[i];
		const kat_buf* w = &want[i];
		if (g->kind != w->kind || g->format != w->format || g->width != w->width || g->height != w->height)
			return KAT_SHAPE;
		u32 buf_worst = 0, buf_bad = 0;
		kat_compare(g, w, &buf_worst, &buf_bad);
		if (buf_worst > *worst)
			*worst = buf_worst;
		*bad += buf_bad;
		if (buf_bad > g->tol.pixels)
			status = KAT_FAIL;
	}
	return status;
}
