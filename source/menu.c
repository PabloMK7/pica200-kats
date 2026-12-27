// The main menu, the configuration and the navigation shared with the results.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "net.h"
#include "run.h"
#include "runs.h"
#include "ui.h"

#define LIST_Y 14
#define LIST_ROWS 20
#define HELP_Y 200
#define HINT_Y 231

bool ui_wait(u32* out, bool (*done)(void))
{
	*out = 0;
	while (aptMainLoop())
	{
		gspWaitForVBlank();
		net_update();
		if (net_leave_menus())
			return false;
		// The HOME Menu may have had the screens
		gfxScreenSwapBuffers(GFX_TOP, false);
		gfxScreenSwapBuffers(GFX_BOTTOM, false);
		hidScanInput();
		const u32 keys = hidKeysDown() | (hidKeysDownRepeat() & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_L | KEY_R));
		*out = keys;
		if (keys || (done && done()))
			return true;
	}
	return false;
}

u32 ui_wait_keys(void)
{
	u32 keys;
	ui_wait(&keys, NULL);
	return keys;
}

void ui_list_keys(ui_list* l, int n, int rows, u32 keys)
{
	if (keys & KEY_DOWN)
		l->cursor = l->cursor + 1 < n ? l->cursor + 1 : hidKeysDown() & KEY_DOWN ? 0 : l->cursor;
	if (keys & KEY_UP)
		l->cursor = l->cursor > 0 ? l->cursor - 1 : hidKeysDown() & KEY_UP ? n - 1 : 0;
	if (keys & KEY_R)
		l->cursor += rows;
	if (keys & KEY_L)
		l->cursor -= rows;
	if (l->cursor >= n)
		l->cursor = n - 1;
	if (l->cursor < 0)
		l->cursor = 0;
	if (l->cursor < l->scroll)
		l->scroll = l->cursor;
	if (l->cursor >= l->scroll + rows)
		l->scroll = l->cursor - rows + 1;
	if (l->scroll > n - rows)
		l->scroll = n > rows ? n - rows : 0;
}

void tree_build(tree_view* t, const tree_source* s)
{
	const size_t n = strlen(t->prefix);
	t->count = 0;
	free(t->items);
	t->items = malloc((s->n + 1) * sizeof(tree_item));
	for (int i = 0; i < s->n; i++)
	{
		const char* id = s->id(i);
		if (strncmp(id, t->prefix, n) != 0 || !s->visible(i))
			continue;
		const size_t len = strcspn(id + n, ".");
		const bool group = id[n + len] == '.';
		tree_item* item = NULL;
		// A test and a group may have the same name. The last item is the likely one
		for (int k = t->count - 1; group && k >= 0 && !item; k--)
			if (t->items[k].group && t->items[k].name_len == len && strncmp(s->id(t->items[k].first) + n, id + n, len) == 0)
				item = &t->items[k];
		if (!item)
		{
			item = &t->items[t->count++];
			*item = (tree_item){ i, len, group, 0, 0, 0 };
		}
		item->total++;
		item->marked += s->marked(i);
		item->extra += s->extra && s->extra(i);
	}
	if (t->list.cursor >= t->count)
		t->list.cursor = t->count ? t->count - 1 : 0;
	ui_list_keys(&t->list, t->count, LIST_ROWS, 0);
}

void tree_enter(tree_view* t, const tree_source* s)
{
	const tree_item* item = &t->items[t->list.cursor];
	const size_t n = strlen(t->prefix);
	snprintf(t->prefix + n, sizeof(t->prefix) - n, "%.*s.", item->name_len, s->id(item->first) + n);
	t->list = (ui_list){ 0, 0 };
	tree_build(t, s);
}

bool tree_leave(tree_view* t, const tree_source* s)
{
	size_t n = strlen(t->prefix);
	if (!n)
		return false;
	char left[KAT_ID_LEN];
	n--;
	t->prefix[n] = 0;
	while (n > 0 && t->prefix[n - 1] != '.')
		n--;
	snprintf(left, sizeof(left), "%s", t->prefix + n);
	t->prefix[n] = 0;
	tree_build(t, s);
	// The cursor goes back to the group that was open
	for (int k = 0; k < t->count; k++)
		if (t->items[k].group && t->items[k].name_len == strlen(left) &&
		    strncmp(s->id(t->items[k].first) + n, left, strlen(left)) == 0)
			t->list = (ui_list){ k, 0 };
	ui_list_keys(&t->list, t->count, LIST_ROWS, 0);
	return true;
}

// Which tests run

static const char* test_id(int i)
{
	return kat_tests[i].id;
}

static bool test_any(int i)
{
	(void)i;
	return true;
}

static bool test_on(int i)
{
	return kat_test_on[i];
}

static const tree_source tests_source = { 0, test_id, test_any, test_on, NULL };

static void show_answer(const kat_test* t)
{
	char expected[64], foot[40];
	kat_buf want[KAT_MAX_BUFS];
	const int n = answers_find(t->id, want, KAT_MAX_BUFS);
	runview_status_text(expected, sizeof(expected), expect_of(t, expect_platform_index()));
	snprintf(foot, sizeof(foot), "%s", kat_skipped(t->id) ? "in pica200-kats.skip" : "");
	const ui_view v = { .id = t->id, .desc = t->desc, .cls = t->cls, .status = "", .expected = expected, .want = want,
		                .nwant = n < 0 ? 0 : n, .foot = foot, .only_want = true, .values = &t->values };
	ui_show_test(&v);
}

static void set_tests(const char* prefix, size_t n, bool exact, bool on)
{
	for (int i = 0; i < kat_test_count; i++)
		if (strncmp(kat_tests[i].id, prefix, n) == 0 && (!exact || !kat_tests[i].id[n]))
			kat_test_on[i] = on;
}

// The state of a line, full, partial or empty
static void draw_mark(int y, int on, int total)
{
	ui_rect(UI_BOTTOM, 4, y, 8, 8, COL_TEXT);
	ui_rect(UI_BOTTOM, 5, y + 1, 6, 6, COL_BLACK);
	if (on == total)
		ui_rect(UI_BOTTOM, 6, y + 2, 4, 4, COL_GOOD);
	else if (on)
		ui_rect(UI_BOTTOM, 6, y + 4, 4, 2, COL_TITLE);
}

static void tests_menu(void)
{
	static tree_view t;
	tree_source s = tests_source;
	s.n = kat_test_count;
	tree_build(&t, &s);
	for (;;)
	{
		const size_t n = strlen(t.prefix);
		int on = 0;
		for (int i = 0; i < kat_test_count; i++)
			on += kat_test_on[i];
		ui_clear(UI_BOTTOM);
		ui_text(UI_BOTTOM, 0, 1, COL_TITLE, "%s", n ? t.prefix : "Tests");
		for (int r = 0; r < LIST_ROWS && t.list.scroll + r < t.count; r++)
		{
			const int k = t.list.scroll + r, y = LIST_Y + r * UI_LINE;
			const tree_item* item = &t.items[k];
			if (k == t.list.cursor)
				ui_rect(UI_BOTTOM, 0, y - 1, 320, UI_LINE, COL_CURSOR);
			draw_mark(y, item->marked, item->total);
			ui_text(UI_BOTTOM, 20, y, item->marked ? COL_TEXT : COL_DIM, "%.*s%s", item->name_len,
			        s.id(item->first) + n, item->group ? "." : "");
			if (item->group)
				ui_text(UI_BOTTOM, 320 - 9 * 8, y, COL_DIM, "%4d/%d", item->marked, item->total);
		}
		ui_text(UI_BOTTOM, 0, 206, COL_TEXT, "%d of %d tests enabled", on, kat_test_count);
		ui_text(UI_BOTTOM, 0, HINT_Y - 10, COL_DIM, "X: Toggle   Y: Toggle all");
		ui_text(UI_BOTTOM, 0, HINT_Y, COL_DIM, "A: Open   L/R: Page   B: Back");
		ui_present(UI_BOTTOM);

		const tree_item* item = &t.items[t.list.cursor];
		if (!item->group)
			show_answer(&kat_tests[item->first]);
		else
		{
			ui_clear(UI_TOP);
			ui_text(UI_TOP, 0, 0, COL_TITLE, "%s%.*s", t.prefix, item->name_len, s.id(item->first) + n);
			ui_text(UI_TOP, 0, 12, COL_TEXT, "%d test%s, %d enabled", item->total, item->total == 1 ? "" : "s", item->marked);
			ui_present(UI_TOP);
		}

		const u32 keys = ui_wait_keys();
		if (!keys)
			return;
		ui_list_keys(&t.list, t.count, LIST_ROWS, keys);
		item = &t.items[t.list.cursor];
		if ((keys & KEY_A) && item->group)
			tree_enter(&t, &s);
		else if (keys & (KEY_X | KEY_A))
		{
			const char* id = s.id(item->first);
			set_tests(id, item->group ? n + item->name_len + 1 : strlen(id), !item->group, item->marked < item->total);
			tree_build(&t, &s);
		}
		else if (keys & KEY_Y)
		{
			bool all = true;
			for (int k = 0; k < t.count; k++)
				all = all && t.items[k].marked == t.items[k].total;
			set_tests(t.prefix, n, false, !all);
			tree_build(&t, &s);
		}
		else if ((keys & KEY_B) && !tree_leave(&t, &s))
			return;
	}
}

// The options

static int digit = 0; // power of ten under the number cursor

static void change_number(const kat_option* o, u32 keys)
{
	s64 step = 1;
	for (int i = 0; i < digit; i++)
		step *= 10;
	u32* v = o->value;
	s64 x = *v;
	if (keys & KEY_UP)
		x += step;
	if (keys & KEY_DOWN)
		x -= step;
	const s64 min = strcmp(o->key, "repeat") == 0 || strcmp(o->key, "timeout_ms") == 0 ? 1 : 0;
	*v = x < min ? min : x > (s64)o->max ? o->max : x;
	int digits = 1;
	for (u32 m = o->max; m >= 10; m /= 10)
		digits++;
	if ((keys & KEY_LEFT) && digit < digits - 1)
		digit++;
	if ((keys & KEY_RIGHT) && digit > 0)
		digit--;
}

static void draw_info(void);

// The next of the built-in answers and the runs
static void change_reference(const int* runs, int n, int step)
{
	int at = 0;
	for (int i = 0; i < n; i++)
		if (cfg.reference == reference_of_run(runs[i]))
			at = i + 1;
	at = (at + step + n + 1) % (n + 1);
	cfg.reference = at ? reference_of_run(runs[at - 1]) : REFERENCE_BUILT_IN;
}

static void reference_text(char* out, size_t size)
{
	if (cfg.reference == REFERENCE_BUILT_IN)
		snprintf(out, size, "built-in");
	else
		run_name(out, size, run_of_reference(cfg.reference));
}

static void config_menu(void)
{
	int* runs;
	const int run_count = runs_find(&runs);
	static ui_list list;
	bool editing = false;
	// The tests come first, then the options, then the skip list
	const int n = kat_option_count + 2;
	for (;;)
	{
		draw_info();
		ui_clear(UI_BOTTOM);
		ui_text(UI_BOTTOM, 0, 1, COL_TITLE, "Configuration");
		for (int r = 0; r < LIST_ROWS && list.scroll + r < n; r++)
		{
			const int k = list.scroll + r, y = LIST_Y + r * UI_LINE;
			const bool here = k == list.cursor;
			if (here)
				ui_rect(UI_BOTTOM, 0, y - 1, 320, UI_LINE, COL_CURSOR);
			if (k == 0)
			{
				ui_text(UI_BOTTOM, 4, y, COL_TEXT, "Tests to run...");
				continue;
			}
			if (k == n - 1)
			{
				ui_text(UI_BOTTOM, 4, y, COL_TEXT, "Clear pica200-kats.skip (%d tests)", kat_skip_count());
				continue;
			}
			const kat_option* o = &kat_options[k - 1];
			ui_text(UI_BOTTOM, 4, y, COL_TEXT, "%s", o->key);
			const int x = 164;
			if (o->type == OPT_TEXT)
			{
				const char* text = o->value;
				ui_text(UI_BOTTOM, x, y, *text ? COL_TITLE : COL_DIM, "%.18s", *text ? text : "empty");
				continue;
			}
			const u32 v = *(const u32*)o->value;
			const u32 color = v == o->def ? COL_DIM : COL_TITLE;
			if (o->type == OPT_ENUM)
			{
				const bool is_switch = o->max == 2;
				ui_text(UI_BOTTOM, x, y, color, "%s", is_switch ? (v ? "on" : "off") : o->names[v]);
			}
			else if (o->type == OPT_RUN)
			{
				char name[32];
				reference_text(name, sizeof(name));
				ui_text(UI_BOTTOM, x, y, color, "%s", name);
			}
			else if (here && editing)
			{
				char s[16];
				snprintf(s, sizeof(s), "%0*lu", digit + 1, (unsigned long)v);
				ui_rect(UI_BOTTOM, x + 8 * ((int)strlen(s) - 1 - digit), y - 1, 8, UI_LINE, 0x4080D0);
				ui_text(UI_BOTTOM, x, y, COL_TEXT, "%s", s);
			}
			else
				ui_text(UI_BOTTOM, x, y, color, "%lu", (unsigned long)v);
		}
		const kat_option* o = list.cursor > 0 && list.cursor < n - 1 ? &kat_options[list.cursor - 1] : NULL;
		const char* desc = o ? o->desc : list.cursor ? "Empty the skip list, so its tests are no longer skipped"
		                                             : "Enable or disable groups and single tests";
		const int used = ui_wrap(UI_BOTTOM, 0, HELP_Y - 4, UI_COLS_BOTTOM, 2, COL_TEXT, desc);
		if (o && o->type == OPT_ENUM)
			ui_wrap(UI_BOTTOM, 0, HELP_Y - 4 + used * UI_LINE, UI_COLS_BOTTOM, 2, COL_TITLE,
			        o->descs[*(const u32*)o->value]);
		if (o && o->type == OPT_RUN)
			ui_wrap(UI_BOTTOM, 0, HELP_Y - 4 + used * UI_LINE, UI_COLS_BOTTOM, 2, COL_TITLE,
			        cfg.reference == REFERENCE_BUILT_IN ? "The console's answers and the expected statuses"
			                                            : "What that run gave, to find what changed since");
		ui_text(UI_BOTTOM, 0, HINT_Y, COL_DIM, "%s",
		        editing                       ? "Up/Down: Value  Left/Right: Digit  A: OK"
		        : !o                          ? "A: Select   B: Save and go back"
		        : o->type == OPT_ENUM || o->type == OPT_RUN ? "Left/Right: Change   B: Save and go back"
		        : o->type == OPT_NUMBER       ? "A: Edit   B: Save and go back"
		                                      : "X: Clear   B: Save and go back");
		ui_present(UI_BOTTOM);

		const u32 keys = ui_wait_keys();
		if (!keys)
			break;
		if (editing)
		{
			change_number(o, keys);
			editing = !(keys & (KEY_A | KEY_B));
			continue;
		}
		if (keys & KEY_B)
		{
			config_save();
			reference_apply();
			break;
		}
		if (o && o->type == OPT_ENUM && (keys & (KEY_LEFT | KEY_RIGHT | KEY_A)))
		{
			u32* v = o->value;
			*v = (*v + (keys & KEY_LEFT ? o->max - 1 : 1)) % o->max;
		}
		else if (o && o->type == OPT_RUN && (keys & (KEY_LEFT | KEY_RIGHT | KEY_A)))
			change_reference(runs, run_count, keys & KEY_LEFT ? -1 : 1);
		else if (o && o->type == OPT_NUMBER && (keys & KEY_A))
		{
			editing = true;
			digit = 0;
		}
		else if (o && o->type == OPT_TEXT && (keys & KEY_X))
			*(char*)o->value = 0;
		else if (!o && (keys & KEY_A))
		{
			if (list.cursor == 0)
			{
				reference_apply();
				tests_menu();
			}
			else
				kat_skip_clear();
		}
		ui_list_keys(&list, n, LIST_ROWS, keys);
	}
	free(runs);
}

// A white label and its value in gray
static void info_line(int y, const char* label, const char* value)
{
	ui_text(UI_TOP, 8, y, COL_TEXT, "%s:", label);
	ui_text(UI_TOP, 8 + 8 * ((int)strlen(label) + 2), y, COL_DIM, "%s", value);
}

static const char* source_text(const char* source)
{
	return strcmp(source, "romfs") == 0 ? "built-in" : strcmp(source, "sd") == 0 ? "SD card" : source;
}

static void draw_info(void)
{
	int on = 0;
	for (int i = 0; i < kat_test_count; i++)
		on += kat_selected(i) && !kat_skipped(kat_tests[i].id);
	char tests[40];
	int n = snprintf(tests, sizeof(tests), "%d", kat_test_count);
	if (on != kat_test_count)
		snprintf(tests + n, sizeof(tests) - n, " (%d selected)", on);
	ui_clear(UI_TOP);
	ui_text(UI_TOP, 8, 8, COL_TITLE, "PICA200 KATs, known answer tests");
	ui_text(UI_TOP, 392 - 8 * (int)strlen(KAT_VERSION), 8, COL_DIM, KAT_VERSION);
	info_line(26, "Total tests", tests);
	info_line(36, "Platform", expect_platform());
	if (reference_failed())
		ui_text(UI_TOP, 8, 46, COL_BAD, "The reference cannot be read, choose another one");
	else if (answers_run())
	{
		info_line(46, "Reference", answers_source());
		info_line(56, "Reference platform", expect_platform_name(answers_run_platform()));
	}
	else
	{
		info_line(46, "Answers", source_text(answers_source()));
		info_line(56, "Expected statuses", source_text(expect_source()));
	}
	if (cfg.sequence[0])
		ui_text(UI_TOP, 8, 70, COL_TITLE, "The sequence replaces the selected tests");
	net_draw(194);
	bool failed;
	const char* summary = run_summary_text(&failed);
	if (summary[0])
	{
		ui_text(UI_TOP, 8, 116, COL_DIM, "Last run");
		summary_draw(8, 128, 48, cfg.network ? 7 : 10, failed ? COL_BAD : COL_TEXT, summary);
	}
	ui_present(UI_TOP);
}

void menu_run(void)
{
	int cursor = 0;
	bool countdown = cfg.automate;
	const u64 opened = svcGetSystemTick();
	hidSetRepeatParameters(20, 4);
	bool results = results_available();
	int shown = -1;
	bool redraw = true;
	int saved = 0; // number the last run got
	u32 net_shown = 0;
	u64 net_drawn = 0;
	while (aptMainLoop() && !net_restarting())
	{
		net_update();
		if (net_take_reload())
		{
			config_load(base_directory());
			config_apply_filter();
			kat_recover_init(base_directory());
			reference_apply();
			results = results_available();
			cursor = 0;
			countdown = false;
			redraw = true;
		}
		const bool remote_run = net_take_run();
		if (net_shown != net_view_version() && svcGetSystemTick() - net_drawn > SYSCLOCK_ARM11 / 5)
		{
			net_shown = net_view_version();
			net_drawn = svcGetSystemTick();
			redraw = true;
		}
		// With the lid closed too
		aptSetSleepAllowed(!cfg.network);
		const char* names[4] = { "Start", "Configure", results ? "Results" : "Exit", "Exit" };
		const int n = results ? 4 : 3;
		const int left = 3 - (int)((svcGetSystemTick() - opened) / SYSCLOCK_ARM11);
		if (redraw || (countdown && left != shown))
		{
			if (redraw)
				draw_info();
			redraw = false;
			shown = left;
			ui_clear(UI_BOTTOM);
			for (int i = 0; i < n; i++)
			{
				const int y = 40 + i * 36;
				ui_rect(UI_BOTTOM, 80, y, 160, 28, i == cursor ? 0x4080D0 : 0x606060);
				ui_text(UI_BOTTOM, 160 - 4 * (int)strlen(names[i]), y + 10, COL_TEXT, "%s", names[i]);
			}
			if (saved)
				ui_text(UI_BOTTOM, 104, 216, COL_GOOD, "Saved as run %d", saved);
			else if (runs_last_unsaved())
				ui_text(UI_BOTTOM, 84, 216, COL_TITLE, "Y: Save the results");
			if (countdown)
				ui_text(UI_BOTTOM, 28, 200, COL_TITLE, "Starts in %d   Any button: Cancel", left > 0 ? left : 0);
			ui_present(UI_BOTTOM);
		}
		gspWaitForVBlank();
		gfxScreenSwapBuffers(GFX_TOP, false);
		gfxScreenSwapBuffers(GFX_BOTTOM, false);
		hidScanInput();
		const u32 keys = hidKeysDown();
		bool start = remote_run;
		if (countdown && keys && !start)
		{
			countdown = false;
			redraw = true;
			continue;
		}
		if (countdown && left <= 0)
			start = true;
		if (keys & KEY_DOWN)
			cursor = (cursor + 1) % n;
		if (keys & KEY_UP)
			cursor = (cursor + n - 1) % n;
		redraw = redraw || (keys & (KEY_UP | KEY_DOWN));
		if ((keys & KEY_Y) && runs_last_unsaved())
		{
			saved = runs_save_last();
			redraw = true;
		}
		if (!start && !(keys & KEY_A))
			continue;
		redraw = true;
		saved = 0;
		if (start || cursor == 0)
		{
			countdown = false;
			net_set_running(true);
			run_suite();
			net_set_running(false);
			results = results_available();
			cursor = results ? 2 : 0;
		}
		else if (cursor == 1)
			config_menu();
		else if (cursor == 2 && results)
		{
			results_run();
			results = results_available();
			cursor = results ? 2 : 0;
		}
		else
			return;
	}
}
