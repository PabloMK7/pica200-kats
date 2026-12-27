#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "config.h"
#include "run.h"
#include "runs.h"
#include "ui.h"

#define NOT_LOADED 0xFFFFFFFEu
static u32 loaded = NOT_LOADED;
static bool failed;

static int newest_first(const void* a, const void* b)
{
	return *(const int*)b - *(const int*)a;
}

int runs_find(int** out)
{
	*out = NULL;
	DIR* dir = opendir(base_directory());
	if (!dir)
		return 0;
	int* runs = malloc(sizeof(int));
	int n = 0;
	bool last = false;
	struct dirent* e;
	while ((e = readdir(dir)))
	{
		int k = 0, end = 0;
		if (strcmp(e->d_name, "pica200-kats.bin") == 0)
			last = true;
		if (sscanf(e->d_name, "pica200-kats.%d.bin%n", &k, &end) != 1 || !end || e->d_name[end] || k <= 0)
			continue;
		runs = realloc(runs, (n + 2) * sizeof(int));
		runs[n++] = k;
	}
	closedir(dir);
	qsort(runs, n, sizeof(int), newest_first);
	if (last)
	{
		memmove(runs + 1, runs, n * sizeof(int));
		runs[0] = 0;
		n++;
	}
	*out = runs;
	return n;
}

void run_path(char* out, size_t size, int run, const char* ext)
{
	if (run)
		snprintf(out, size, "%s/pica200-kats.%d.%s", base_directory(), run, ext);
	else
		snprintf(out, size, "%s/pica200-kats.%s", base_directory(), ext);
}

void run_name(char* out, size_t size, int run)
{
	if (run)
		snprintf(out, size, "Saved run %d", run);
	else
		snprintf(out, size, "Last run");
}

static const char* const extensions[] = { "txt", "bin", "idx" };

void run_delete(int run)
{
	char path[300];
	for (int i = 0; i < 3; i++)
	{
		run_path(path, sizeof(path), run, extensions[i]);
		remove(path);
	}
}

int runs_save_last(void)
{
	int highest = 0;
	bool any = false;
	DIR* dir = opendir(base_directory());
	if (!dir)
		return 0;
	struct dirent* e;
	while ((e = readdir(dir)))
	{
		int k = 0, end = 0;
		if (strcmp(e->d_name, "pica200-kats.bin") == 0 || strcmp(e->d_name, "pica200-kats.txt") == 0)
			any = true;
		if (sscanf(e->d_name, "pica200-kats.%d.%n", &k, &end) == 1 && end && k > highest)
			highest = k;
	}
	closedir(dir);
	if (!any)
		return 0;
	// The browser has the file open
	results_close();
	char from[300], to[300];
	for (int i = 0; i < 3; i++)
	{
		run_path(from, sizeof(from), 0, extensions[i]);
		run_path(to, sizeof(to), highest + 1, extensions[i]);
		rename(from, to);
	}
	if (cfg.reference != REFERENCE_LAST)
		return highest + 1;
	// The reference stays the same run
	cfg.reference = highest + 1;
	if (loaded == REFERENCE_LAST)
	{
		char name[16];
		snprintf(name, sizeof(name), "run%d", highest + 1);
		answers_rename(name);
		loaded = cfg.reference;
	}
	config_save();
	return highest + 1;
}

bool runs_last_unsaved(void)
{
	char path[300];
	struct stat st;
	run_path(path, sizeof(path), 0, "bin");
	return !cfg.save_runs && cfg.reference != REFERENCE_LAST && stat(path, &st) == 0;
}

void runs_make_room(void)
{
	if (cfg.save_runs || cfg.reference == REFERENCE_LAST)
		runs_save_last();
	else
		run_delete(0);
}

u32 reference_of_run(int run)
{
	return run ? (u32)run : REFERENCE_LAST;
}

int run_of_reference(u32 reference)
{
	return reference == REFERENCE_LAST ? 0 : (int)reference;
}

bool reference_apply(void)
{
	if (cfg.reference == loaded && !failed)
		return true;
	// The run that is open was compared with the reference before
	results_close();
	failed = false;
	loaded = cfg.reference;
	if (cfg.reference != REFERENCE_BUILT_IN)
	{
		ui_clear(UI_BOTTOM);
		ui_text(UI_BOTTOM, 4, 100, COL_TEXT, "Reading the reference");
		ui_present(UI_BOTTOM);
		const int run = run_of_reference(cfg.reference);
		char path[300], index_path[300], name[16];
		run_path(path, sizeof(path), run, "bin");
		run_path(index_path, sizeof(index_path), run, "idx");
		if (run)
			snprintf(name, sizeof(name), "run%d", run);
		else
			snprintf(name, sizeof(name), "last");
		if (answers_load_run(path, index_path, name))
			return true;
		failed = true;
		loaded = NOT_LOADED;
	}
	char path[300];
	snprintf(path, sizeof(path), "%s/answers.bin", base_directory());
	answers_load(path);
	return !failed;
}

bool reference_failed(void)
{
	return failed;
}
