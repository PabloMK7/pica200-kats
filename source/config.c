// pica200-kats.cfg, read at start and written by the configuration menu.
//
// Lines are key=value. The keys and what they do are in the table below. A key that is not there is kept, a comment
// is lost when the menu saves the file.
// reference= is built-in, last or the number of a saved run. last becomes that number when the next run starts.
// filter= selects the tests, a comma separated list of rules applied in order
// (several filter= lines are joined).
//   raster.             every test whose id starts with it
//   -raster.viewport.   the same, turned off
//   vs.op.add$          exactly this test
// Every test is on before the first rule when that one turns tests off, or there is none, and off otherwise.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "runs.h"

kat_config cfg;
u8* kat_test_on;

static char path[300];
static char* filter;
static char* unknown; // lines with other keys

#define NAMES(...) (const char* const[]){ __VA_ARGS__ }
#define SWITCH NAMES("0", "1")

const kat_option kat_options[] = {
	{ "mode", "The test mode", OPT_ENUM, &cfg.mode, MODE_KAT, 3, NAMES("kat", "stress", "list"),
	  NAMES("The known answer tests, compared with the console", "Random combinations of features, each drawn twice",
	        "Write the list of tests to pica200-kats.txt without drawing them") },
	{ "automate", "Start on its own after opening the tool", OPT_ENUM, &cfg.automate, 0, 2, SWITCH,
	  NAMES("Wait for the Start button", "Start after 3 seconds unless a button is pressed") },
	{ "class", "Which class of tests runs", OPT_ENUM, &cfg.cls, 0, 4, NAMES("all", "spec", "quirk", "illdef"),
	  NAMES("Every test", "A well defined setup, as applications are expected to use the GPU",
	        "An invalid, incomplete or undefined setup whose result depends on it alone",
	        "An ill-defined setup. It hangs, corrupts or uses what an earlier draw left") },
	{ "order", "The order of the tests", OPT_ENUM, &cfg.order, ORDER_NORMAL, 4,
	  NAMES("normal", "alternate", "shuffle", "random"),
	  NAMES("The spec tests, then the quirk and illdef ones", "Backwards in every second repetition",
	        "Every test once per repetition in a shuffled order", "Each next test drawn at random from the whole list") },
	{ "reference", "What the results are compared with", OPT_RUN, &cfg.reference, REFERENCE_BUILT_IN, REFERENCE_LAST },
	{ "save_runs", "Which runs stay on the SD card", OPT_ENUM, &cfg.save_runs, 0, 2, SWITCH,
	  NAMES("The last one until the next run, unless Y saves it", "Every run") },
	{ "seed", "Seed of the shuffled and random orders and of the stress mode", OPT_NUMBER, &cfg.seed, 1, 0xFFFFFFFF },
	{ "repeat", "How many times the selected tests run", OPT_NUMBER, &cfg.repeat, 1, 100000 },
	{ "minutes", "Run round after round for this many minutes instead (0 is off)", OPT_NUMBER, &cfg.minutes, 0, 10000 },
	{ "vram", "Where textures and render targets are", OPT_ENUM, &cfg.vram, 1, 2, SWITCH,
	  NAMES("In FCRAM", "In VRAM, as games do") },
	{ "n3ds_speedup", "CPU speed of a New 3DS during a run", OPT_ENUM, &cfg.n3ds_speedup, 0, 2, SWITCH,
	  NAMES("268 MHz, as on an Old 3DS", "804 MHz with the L2 cache, to find results that depend on timing") },
	{ "canary", "Look for GPU corruption after every test", OPT_ENUM, &cfg.canary, 1, 2, SWITCH,
	  NAMES("Only after a timeout or a reset", "Draw a known image after every test") },
	{ "timeout_ms", "Milliseconds before a draw counts as hung", OPT_NUMBER, &cfg.timeout_ms, 1000, 60000 },
	{ "reset_on_timeout", "What to do when the GPU hangs or is corrupted", OPT_ENUM, &cfg.reset_on_timeout, 1, 2, SWITCH,
	  NAMES("Stop the run", "Reset the GPU and go on") },
	{ "live", "Show each test on the top screen as it runs", OPT_ENUM, &cfg.live, 1, 2, SWITCH,
	  NAMES("Only the progress, slightly faster", "Draw the result, the answer and the difference") },
	{ "capture", "Record the command lists instead of drawing them", OPT_ENUM, &cfg.capture, 0, 2, SWITCH,
	  NAMES("Draw the tests", "Write what every test submits to pica200-kats.cap") },
	{ "network", "Let a PC in the local network control the tool", OPT_ENUM, &cfg.network, 0, 2, SWITCH,
	  NAMES("No network", "Anyone in the local network can start runs and replace files of the tool") },
	{ "count", "Stress mode, number of combinations", OPT_NUMBER, &cfg.count, 500, 1000000 },
	{ "batch", "Stress mode, combinations drawn before their repeats", OPT_NUMBER, &cfg.batch, 8, 32 },
	{ "frames", "Stress mode, frames between a batch and its repeats", OPT_NUMBER, &cfg.frames, 4, 600 },
	{ "between_n", "How many times the tests in \"between\" run", OPT_NUMBER, &cfg.between_n, 3, 1000 },
	{ "between", "Tests to run before each selected one", OPT_TEXT, cfg.between, 0, sizeof(cfg.between) },
	{ "reset", "Tests followed by a GPU reset", OPT_TEXT, cfg.reset, 0, sizeof(cfg.reset) },
	{ "sequence", "Exact tests to run instead of the selection", OPT_TEXT, cfg.sequence, 0, sizeof(cfg.sequence) },
	{ "stages", "Stress mode, keep only this many combiner stages (0 is all)", OPT_NUMBER, &cfg.stages, 0, 6 },
	{ "disable", "Stress mode, features left out", OPT_TEXT, cfg.disable, 0, sizeof(cfg.disable) },
	{ "only", "Stress mode, only these combinations", OPT_TEXT, cfg.only[0], 0, sizeof(cfg.only[0]) },
	{ "variants", "Stress mode, variants of each combination", OPT_TEXT, cfg.variants[0], 0, sizeof(cfg.variants[0]) },
	{ "only2", "Stress mode, second set of combinations", OPT_TEXT, cfg.only[1], 0, sizeof(cfg.only[0]) },
	{ "variants2", "Stress mode, variants of the second set", OPT_TEXT, cfg.variants[1], 0, sizeof(cfg.variants[0]) },
	{ "only3", "Stress mode, third set of combinations", OPT_TEXT, cfg.only[2], 0, sizeof(cfg.only[0]) },
	{ "variants3", "Stress mode, variants of the third set", OPT_TEXT, cfg.variants[2], 0, sizeof(cfg.variants[0]) },
	{ "only4", "Stress mode, fourth set of combinations", OPT_TEXT, cfg.only[3], 0, sizeof(cfg.only[0]) },
	{ "variants4", "Stress mode, variants of the fourth set", OPT_TEXT, cfg.variants[3], 0, sizeof(cfg.variants[0]) },
};
const int kat_option_count = sizeof(kat_options) / sizeof(kat_options[0]);

static void append(char** to, const char* sep, const char* text)
{
	const size_t n = *to ? strlen(*to) : 0;
	*to = realloc(*to, n + strlen(sep) + strlen(text) + 1);
	sprintf(*to + n, "%s%s", n ? sep : "", text);
}

static void set_option(const char* key, const char* value)
{
	for (int i = 0; i < kat_option_count; i++)
	{
		const kat_option* o = &kat_options[i];
		if (strcmp(o->key, key) != 0)
			continue;
		if (o->type == OPT_TEXT)
		{
			// Several lines of the same list are joined
			char* text = o->value;
			const size_t n = strlen(text);
			snprintf(text + n, o->max - n, "%s%s", n ? "," : "", value);
			return;
		}
		if (o->type == OPT_RUN && strcmp(value, "last") == 0)
		{
			cfg.reference = REFERENCE_LAST;
			return;
		}
		u32 v = strtoul(value, NULL, 0);
		if (o->type == OPT_ENUM)
		{
			for (u32 k = 0; k < o->max; k++)
				if (strcmp(o->names[k], value) == 0)
					v = k;
			if (v >= o->max)
				v = o->def;
		}
		*(u32*)o->value = v > o->max ? o->max : v;
		return;
	}
	if (strcmp(key, "filter") == 0)
	{
		append(&filter, ",", value);
		return;
	}
	append(&unknown, "\n", key);
	append(&unknown, "=", value);
}

void config_load(const char* base_dir)
{
	for (int i = 0; i < kat_option_count; i++)
		if (kat_options[i].type != OPT_TEXT)
			*(u32*)kat_options[i].value = kat_options[i].def;
		else
			*(char*)kat_options[i].value = 0;
	free(filter);
	free(unknown);
	filter = unknown = NULL;
	snprintf(path, sizeof(path), "%s/pica200-kats.cfg", base_dir);
	FILE* f = fopen(path, "r");
	if (!f)
		return;
	static char line[sizeof(cfg.sequence) + 64];
	while (fgets(line, sizeof(line), f))
	{
		line[strcspn(line, "\r\n")] = 0;
		char* eq = strchr(line, '=');
		if (!eq || line[0] == '#')
			continue;
		*eq = 0;
		set_option(line, eq + 1);
	}
	fclose(f);
	if (cfg.repeat < 1)
		cfg.repeat = 1;
}

void config_apply_filter(void)
{
	if (!kat_test_on)
		kat_test_on = malloc(kat_test_count);
	const char* rules = filter ? filter : "";
	memset(kat_test_on, rules[0] == 0 || rules[0] == '-', kat_test_count);
	for (const char* p = rules; *p;)
	{
		size_t n = strcspn(p, ",");
		const char* next = p + n + (p[n] ? 1 : 0);
		const bool on = *p != '-';
		if (!on)
			p++, n--;
		const bool exact = n && p[n - 1] == '$';
		if (exact)
			n--;
		// An empty rule between two commas selects nothing, a lone - turns everything off
		if (n || !on)
			for (int i = 0; i < kat_test_count; i++)
				if (strncmp(kat_tests[i].id, p, n) == 0 && (!exact || !kat_tests[i].id[n]))
					kat_test_on[i] = on;
		p = next;
	}
}

bool kat_selected(int i)
{
	return kat_test_on[i] && (!cfg.cls || kat_tests[i].cls == cfg.cls);
}

static void count_on(const char* prefix, size_t n, int* on, int* total)
{
	*on = *total = 0;
	for (int i = 0; i < kat_test_count; i++)
		if (strncmp(kat_tests[i].id, prefix, n) == 0)
		{
			++*total;
			*on += kat_test_on[i];
		}
}

static void add_rule(bool on, const char* id, size_t n, const char* end)
{
	char rule[KAT_ID_LEN + 4];
	snprintf(rule, sizeof(rule), "%s%.*s%s", on ? "" : "-", (int)n, id, end);
	append(&filter, ",", rule);
}

// The rules that take the tests under a prefix from all in state to their own ones, groups first, so that the list
// stays short
static void rules_under(const char* prefix, size_t n, bool state)
{
	for (int i = 0; i < kat_test_count; i++)
	{
		const char* id = kat_tests[i].id;
		if (strncmp(id, prefix, n) != 0)
			continue;
		const char* dot = strchr(id + n, '.');
		if (!dot)
		{
			if (kat_test_on[i] != state)
				add_rule(!state, id, strlen(id), "$");
			continue;
		}
		// Groups are contiguous, so a group is handled at its first test
		const size_t m = dot - id + 1;
		if (i > 0 && strncmp(kat_tests[i - 1].id, id, m) == 0)
			continue;
		int on, total;
		count_on(id, m, &on, &total);
		const bool most = on == total || (on && on * 2 >= total);
		if (most != state)
			add_rule(most, id, m, "");
		if (on && on < total)
			rules_under(id, m, most);
	}
}

static void rebuild_filter(void)
{
	free(filter);
	filter = NULL;
	int on, total;
	count_on("", 0, &on, &total);
	if (on == 0)
		add_rule(false, "", 0, "");
	else if (on < total)
	{
		// The state before the first rule is the opposite of what that rule does, which holds for every first
		// rule made here
		rules_under("", 0, on * 2 >= total);
	}
}

void config_save(void)
{
	rebuild_filter();
	FILE* f = fopen(path, "w");
	if (!f)
		return;
	for (int i = 0; i < kat_option_count; i++)
	{
		const kat_option* o = &kat_options[i];
		if (o->type == OPT_TEXT)
		{
			if (*(const char*)o->value)
				fprintf(f, "%s=%s\n", o->key, (const char*)o->value);
			continue;
		}
		const u32 v = *(const u32*)o->value;
		if (v == o->def)
			continue;
		if (o->type == OPT_ENUM)
			fprintf(f, "%s=%s\n", o->key, o->names[v]);
		else if (o->type == OPT_RUN && v == REFERENCE_LAST)
			fprintf(f, "%s=last\n", o->key);
		else
			fprintf(f, "%s=%lu\n", o->key, (unsigned long)v);
	}
	if (filter)
		fprintf(f, "filter=%s\n", filter);
	if (unknown)
		fprintf(f, "%s\n", unknown);
	fclose(f);
}
