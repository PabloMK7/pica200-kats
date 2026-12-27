// Expected statuses, from expect.tsv next to the 3dsx when there is one, otherwise the one in romfs. Each line is
// "<test id> <platform> <statuses>" separated by tabs, the statuses being alternatives separated by "|", each a
// status name in lower case with "+corr" when the canary drawn after the test changes ("time", "ub|ub+corr").
// Lines starting with # are comments. A test without a line for the platform expects ub when it is undefined behaviour,
// crash when it crashes the emulator and runs on Azahar, noans on Azahar when it has no answer, pass otherwise.
// With a run as the reference its statuses are the expected ones instead, whatever the platform.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kat.h"

typedef struct {
	char* id;
	int platform;
	char* statuses;
} expect_line;

static expect_line* lines;
static int count;
static int platform;
static const char* source = "none";
static u32 unexpected;

static const char* const platforms[] = { "console", "software", "opengl", "vulkan" };
static const char* names[KAT_STATUS_COUNT] = { "pass", "fail", "noans", "guard", "shape", "time",
                                               "skip", "corr", "ub",    "crash" };

static bool load(const char* path)
{
	FILE* f = fopen(path, "r");
	if (!f)
		return false;
	char line[256];
	while (fgets(line, sizeof(line), f))
	{
		if (line[0] == '#')
			continue;
		char* id = strtok(line, "\t\r\n");
		char* plat = strtok(NULL, "\t\r\n");
		char* statuses = strtok(NULL, "\t\r\n");
		int p = 0;
		while (p < 4 && plat && strcmp(plat, platforms[p]) != 0)
			p++;
		if (!id || !plat || !statuses || p == 4)
			continue;
		if (count % 256 == 0)
			lines = realloc(lines, (count + 256) * sizeof(expect_line));
		lines[count++] = (expect_line){ strdup(id), p, strdup(statuses) };
	}
	fclose(f);
	return true;
}

void expect_init(const char* sd_path)
{
	// Azahar tells its renderer (0 software, 1 OpenGL, 2 Vulkan). Versions that do not know the question answer 0
	s64 renderer = 0;
	if (on_azahar() && R_SUCCEEDED(svcGetSystemInfo(&renderer, 0x20000, 3)) && renderer >= 0 && renderer <= 2)
		platform = 1 + (int)renderer;
	else
		platform = on_azahar() ? 1 : 0;
	if (sd_path && load(sd_path))
		source = "sd";
	else if (load("romfs:/expect.tsv"))
		source = "romfs";
}

const char* expect_platform(void)
{
	return platforms[platform];
}

const char* expect_platform_name(int index)
{
	return index < 0 ? "unknown" : platforms[index];
}

const char* expect_status_name(u32 status)
{
	return names[status];
}

int expect_platform_index(void)
{
	return platform;
}

const char* expect_source(void)
{
	return answers_run() ? answers_source() : source;
}

u32 expect_unexpected(void)
{
	return unexpected;
}

void expect_begin(void)
{
	unexpected = 0;
}

// Whether "<status>[+corr]" is one of the alternatives in list
static bool listed(const char* list, const char* got)
{
	const size_t n = strlen(got);
	for (const char* p = list; *p;)
	{
		const char* end = strchr(p, '|');
		const size_t len = end ? (size_t)(end - p) : strlen(p);
		if (len == n && strncmp(p, got, n) == 0)
			return true;
		p += len + (end ? 1 : 0);
	}
	return false;
}

const char* expect_of(const kat_test* t, int on)
{
	if (answers_run())
	{
		const char* statuses = answers_statuses(t->id);
		return t->crash_emu && on ? "crash" : statuses ? statuses : t->ub ? "ub" : "noans";
	}
	for (int i = 0; i < count; i++)
		if (lines[i].platform == on && strcmp(lines[i].id, t->id) == 0)
			return lines[i].statuses;
	kat_buf none[KAT_MAX_BUFS];
	if (t->ub)
		return "ub";
	if (t->crash_emu && on)
		return "crash";
	if (on && answers_find(t->id, none, KAT_MAX_BUFS) < 0)
		return "noans";
	return "pass";
}

// canary is 1 when the canary after the test changed, 0 when it did not and -1 when it was not drawn (then
// either form is fine)
bool expect_ok(const char* want, u32 status, int canary)
{
	char got[16], corr[16];
	snprintf(got, sizeof(got), "%s%s", names[status], canary == 1 ? "+corr" : "");
	snprintf(corr, sizeof(corr), "%s+corr", names[status]);
	return listed(want, got) || (canary < 0 && listed(want, corr));
}

bool expect_check(const kat_test* t, u32 status, int canary, FILE* txt)
{
	const char* want = expect_of(t, platform);
	if (expect_ok(want, status, canary))
		return true;
	unexpected++;
	fprintf(txt, "UNEXP %-48s got %s%s expected %s\n", t->id, names[status], canary == 1 ? "+corr" : "", want);
	return false;
}
