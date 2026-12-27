// Browses the runs on the SD card, pica200-kats.bin (the last one) and pica200-kats.<n>.bin (the saved ones). Only
// where the records are stays in memory, the images are read when a test is shown
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "dump.h"
#include "index.h"
#include "run.h"
#include "runs.h"
#include "ui.h"

typedef struct {
	u32 at;     // offset of the record
	u32 repeat; // offset of the repeat of a stress combination, or 0
	int next;   // next draw of the same test, or -1
	int entry;
	u8 status;
	bool corr, unexpected, judged;
} draw_info;

typedef struct {
	char id[KAT_ID_LEN];
	int test; // index in kat_tests, or -1
	int first, last, count;
} result_entry;

static FILE* file;
static draw_info* draws;
static int draw_count;
static result_entry* entries;
static int entry_count;
static bool canary_known;
static int platform;
static int loaded = -1; // number of the run that is open, which stays so until another one is
// Where the browser was left
static tree_view view;
static int shown_entry, shown_draw, shown_number; // the number is the place of the draw among those of its entry

static u32 filter_statuses = ~0u;
static u32 filter_classes = ~0u; // a bit per class
static bool filter_expected = true, filter_unexpected = true;

// The tests with values show an input instead of the answer while X is held
static bool inputs_held;
static int input_chosen = 1;
static bool images_waited;

static bool images_start(void);
static void images_stop(void);
static bool compare_again(void);

static void unload(void)
{
	images_stop();
	if (file)
		fclose(file);
	file = NULL;
	free(draws);
	free(entries);
	draws = NULL;
	entries = NULL;
	draw_count = entry_count = 0;
	loaded = -1;
	free(view.items);
	view = (tree_view){ 0 };
	shown_entry = shown_draw = -1;
}

void results_close(void)
{
	unload();
}

// The entry of an id. entry_of has the entry of each name of the index, or -1
static int entry_add(int* entry_of, u32 name, const char* id)
{
	if (entry_of[name] < 0)
	{
		result_entry* e = &entries[entry_count];
		*e = (result_entry){ .test = -1, .first = -1, .last = -1 };
		snprintf(e->id, sizeof(e->id), "%s", id);
		entry_of[name] = entry_count++;
	}
	return entry_of[name];
}

static int entry_find(const char* id)
{
	// Searches come in about the order of the entries
	static int hint;
	for (int i = 0; i < entry_count; i++)
	{
		const int e = (hint + i) % entry_count;
		if (strcmp(entries[e].id, id) == 0)
		{
			hint = e + 1;
			return e;
		}
	}
	return -1;
}

static int by_registration(const void* a, const void* b)
{
	const result_entry* x = a;
	const result_entry* y = b;
	// Tests this build does not have go last, in the order they ran
	const int i = x->test < 0 ? kat_test_count + x->first : x->test;
	const int j = y->test < 0 ? kat_test_count + y->first : y->test;
	return i - j;
}

static void judge_draws(void)
{
	for (int e = 0; e < entry_count; e++)
	{
		const int t = entries[e].test;
		const char* want = t >= 0 ? expect_of(&kat_tests[t], platform) : NULL;
		for (int d = entries[e].first; d >= 0; d = draws[d].next)
		{
			draw_info* r = &draws[d];
			if (strncmp(entries[e].id, "stress.", 7) == 0)
			{
				r->judged = true;
				r->unexpected = r->corr || r->status != KAT_PASS;
				continue;
			}
			// Without a canary after every test, or with a reset before it, corruption is not known
			const int canary = r->corr ? 1 : canary_known && t >= 0 && !kat_tests[t].reset_after ? 0 : -1;
			r->judged = t >= 0;
			r->unexpected = t >= 0 && !expect_ok(want, r->status, canary);
		}
	}
}

// Makes the draws and the entries out of the index
static bool build(void)
{
	const int n = index_count(), names = index_name_count();
	int* entry_of = malloc((names + 1) * sizeof(int));
	draws = malloc((n + 1) * sizeof(draw_info));
	entries = malloc((names + 1) * sizeof(result_entry));
	if (!entry_of || !draws || !entries)
	{
		free(entry_of);
		return false;
	}
	memset(entry_of, 0xFF, names * sizeof(int));
	int last = -1; // entry of the last draw
	for (int i = 0; i < n; i++)
	{
		const index_record* x = index_get(i);
		const char* id = index_name(x->name);
		const u8 status = x->status < KAT_STATUS_COUNT ? x->status : KAT_FAIL;
		const char* after = strchr(id, '@');
		if (after)
		{
			// The canary belongs to the last draw of the test before it
			const int e = last >= 0 && strcmp(entries[last].id, after + 1) == 0 ? last : entry_find(after + 1);
			if (e >= 0)
				draws[entries[e].last].corr = true;
			continue;
		}
		const size_t len = strlen(id);
		if (strncmp(id, "stress.", 7) == 0 && len > 2 && strcmp(id + len - 2, ".r") == 0)
		{
			char base[KAT_ID_LEN];
			snprintf(base, sizeof(base), "%.*s", (int)len - 2, id);
			const int e = entry_find(base);
			if (e >= 0)
			{
				draws[entries[e].last].repeat = x->at;
				draws[entries[e].last].status = status;
			}
			continue;
		}
		const int e = entry_add(entry_of, x->name, id);
		draws[draw_count] = (draw_info){ .at = x->at, .next = -1, .status = status };
		if (entries[e].count++)
			draws[entries[e].last].next = draw_count;
		else
			entries[e].first = draw_count;
		entries[e].last = draw_count++;
		last = e;
	}
	for (int i = 0; i < kat_test_count; i++)
	{
		const int e = entry_find(kat_tests[i].id);
		if (e >= 0)
			entries[e].test = i;
	}
	free(entry_of);
	qsort(entries, entry_count, sizeof(result_entry), by_registration);
	for (int e = 0; e < entry_count; e++)
		for (int d = entries[e].first; d >= 0; d = draws[d].next)
			draws[d].entry = e;
	return entry_count > 0;
}

static bool load(const char* path, const char* index_path)
{
	unload();
	file = fopen(path, "rb");
	if (!file)
		return false;
	dump_header h;
	bool ok = fread(&h, sizeof(h), 1, file) == 1 && h.magic == DUMP_MAGIC && h.version == DUMP_VERSION;
	if (ok)
	{
		canary_known = h.flags & DUMP_FLAG_CANARY;
		platform = h.platform ? (int)h.platform - 1 : h.flags & DUMP_FLAG_AZAHAR ? expect_platform_index() : 0;
		ok = index_open(file, index_path) && build();
		// The statuses in a dump are against the reference of its run
		if (ok && h.flags >> DUMP_REFERENCE_SHIFT != answers_run())
			ok = compare_again();
		if (ok)
			judge_draws();
		ok = ok && images_start();
	}
	index_clear();
	if (!ok)
		unload();
	return ok;
}

static bool draw_passes(const draw_info* d)
{
	const bool status = (filter_statuses >> d->status & 1) || (d->corr && (filter_statuses >> KAT_CORRUPT & 1));
	return status && (d->unexpected ? filter_unexpected : filter_expected);
}

// The draw that stands for a test, its first unexpected one that passes the filter, or the first that does
static int entry_draw(int e)
{
	int best = -1;
	for (int d = entries[e].first; d >= 0; d = draws[d].next)
		if (draw_passes(&draws[d]))
		{
			if (draws[d].unexpected)
				return d;
			if (best < 0)
				best = d;
		}
	return best;
}

static const char* entry_id(int e)
{
	return entries[e].id;
}

// Stress combinations and tests this build does not have are KAT_UNCLASSED
static u32 entry_class(int e)
{
	return entries[e].test < 0 ? KAT_UNCLASSED : kat_tests[entries[e].test].cls;
}

static bool entry_visible(int e)
{
	const u32 cls = entry_class(e);
	return (cls == KAT_UNCLASSED || (filter_classes >> cls & 1)) && entry_draw(e) >= 0;
}

static bool entry_unexpected(int e)
{
	return draws[entry_draw(e)].unexpected;
}

static bool entry_unjudged(int e)
{
	return !draws[entry_draw(e)].judged;
}

// Reads the buffers of a record into data
static int read_bufs(u32 at, dump_record* r, kat_buf* bufs, u8 data[KAT_MAX_BUFS][KAT_MAX_DIM * KAT_MAX_DIM * 4])
{
	// A seek drops what was read ahead
	if ((u32)ftell(file) != at)
		fseek(file, at, SEEK_SET);
	if (fread(r, sizeof(*r), 1, file) != 1)
		return 0;
	int n = 0;
	for (; n < (int)r->nbufs && n < KAT_MAX_BUFS; n++)
	{
		dump_buf b;
		const u32 max = KAT_MAX_DIM * KAT_MAX_DIM * 4;
		if (fread(&b, sizeof(b), 1, file) != 1 || b.kind > KAT_BUF_SHADOW || b.format > KAT_RGBA4 ||
		    b.width > KAT_MAX_DIM || b.height > KAT_MAX_DIM || b.bytes > max ||
		    b.width * b.height * kat_bpp(b.kind, b.format) > b.bytes || !b.width || !b.height)
			break;
		if (fread(data[n], 1, (b.bytes + 3) & ~3u, file) != ((b.bytes + 3) & ~3u))
			break;
		bufs[n] = (kat_buf){ b.kind, b.format, b.width, b.height, b.bytes, { b.tol_channel, b.tol_pixels }, data[n] };
	}
	return n;
}

// The images of a draw, read by a thread of their own so that the lists never wait for the SD card. While it runs the
// file is only used by it
typedef struct {
	int draw; // or -1
	dump_record record, repeat;
	kat_buf got[KAT_MAX_BUFS], want[KAT_MAX_BUFS]; // want is the repeat of a stress combination
	int ngot, nwant;
	u8 got_data[KAT_MAX_BUFS][KAT_MAX_DIM * KAT_MAX_DIM * 4], want_data[KAT_MAX_BUFS][KAT_MAX_DIM * KAT_MAX_DIM * 4];
} image_set;

static image_set image_sets[2]; // the one shown and the one being read
static image_set* images = &image_sets[0];
static Thread image_thread;
static LightLock image_lock;
static CondVar image_work;
static int image_wanted = -1; // under the lock, as is images
static bool image_quit;

// Judges the open run against the current reference. Returns false when it was cancelled
static bool compare_again(void)
{
	image_set* s = &image_sets[0];
	u64 shown = 0;
	for (int d = 0; d < draw_count; d++)
	{
		const char* id = entries[draws[d].entry].id;
		const u8 status = draws[d].status;
		if (strncmp(id, "stress.", 7) == 0 ||
		    (status != KAT_PASS && status != KAT_FAIL && status != KAT_NO_ANSWER && status != KAT_SHAPE))
			continue;
		if (svcGetSystemTick() - shown > SYSCLOCK_ARM11 / 4)
		{
			shown = svcGetSystemTick();
			ui_clear(UI_BOTTOM);
			ui_text(UI_BOTTOM, 4, 100, COL_TEXT, "Comparing with the reference, %lu%%",
			        (unsigned long)((u64)d * 100 / draw_count));
			ui_text(UI_BOTTOM, 4, 112, COL_DIM, "B: Cancel");
			ui_present(UI_BOTTOM);
			hidScanInput();
			if (!aptMainLoop() || (hidKeysHeld() & KEY_B))
				return false;
		}
		u32 worst, bad;
		const int n = read_bufs(draws[d].at, &s->record, s->got, s->got_data);
		if (n)
			draws[d].status = answers_judge(id, s->got, n, &worst, &bad);
	}
	return true;
}

static void image_reader(void* arg)
{
	(void)arg;
	LightLock_Lock(&image_lock);
	while (!image_quit)
	{
		const int d = image_wanted;
		if (d < 0 || images->draw == d)
		{
			CondVar_Wait(&image_work, &image_lock);
			continue;
		}
		image_set* s = images == &image_sets[0] ? &image_sets[1] : &image_sets[0];
		LightLock_Unlock(&image_lock);
		memset(&s->record, 0, sizeof(s->record));
		s->ngot = read_bufs(draws[d].at, &s->record, s->got, s->got_data);
		s->nwant = draws[d].repeat ? read_bufs(draws[d].repeat, &s->repeat, s->want, s->want_data) : 0;
		s->draw = d;
		LightLock_Lock(&image_lock);
		// Another draw may have been selected in the meantime
		if (image_wanted == d)
			images = s;
	}
	LightLock_Unlock(&image_lock);
}

static bool images_start(void)
{
	LightLock_Init(&image_lock);
	CondVar_Init(&image_work);
	image_sets[0].draw = image_sets[1].draw = image_wanted = -1;
	image_quit = false;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	image_thread = threadCreate(image_reader, NULL, 0x8000, prio < 0x3F ? prio + 1 : prio, -2, false);
	return image_thread;
}

static void images_stop(void)
{
	if (!image_thread)
		return;
	LightLock_Lock(&image_lock);
	image_quit = true;
	CondVar_Signal(&image_work);
	LightLock_Unlock(&image_lock);
	threadJoin(image_thread, U64_MAX);
	threadFree(image_thread);
	image_thread = NULL;
}

static bool images_ready(void)
{
	LightLock_Lock(&image_lock);
	const bool ready = image_wanted >= 0 && images->draw == image_wanted;
	LightLock_Unlock(&image_lock);
	return ready;
}

static void images_want(int d)
{
	LightLock_Lock(&image_lock);
	image_wanted = d;
	CondVar_Signal(&image_work);
	LightLock_Unlock(&image_lock);
}

static const kat_values* entry_values(int e)
{
	const kat_values* v = entries[e].test >= 0 ? &kat_tests[entries[e].test].values : NULL;
	return v && v->cases ? v : NULL;
}

// The input to show while X is held, the chosen one or the first the test reads. 0 for the answer
static int entry_input(int e)
{
	const kat_values* v = entry_values(e);
	if (!v || !inputs_held || !v->inputs_read)
		return 0;
	return v->inputs_read >> input_chosen & 1 ? input_chosen : __builtin_ctz(v->inputs_read);
}

static void change_input(int e, int step)
{
	const u32 read = entry_values(e)->inputs_read;
	input_chosen = entry_input(e);
	do
		input_chosen = (input_chosen + step + 4) % 4;
	while (!(read >> input_chosen & 1));
}

// Something to draw again without a new key, the images that were being read or X released
static bool view_changed(void)
{
	return (images_waited && images_ready()) || (inputs_held && !(hidKeysHeld() & KEY_X));
}

// Returns whether its images were there. Without them everything else is shown
static bool show_draw(int e, int d)
{
	const draw_info* info = &draws[d];
	const kat_test* t = entries[e].test >= 0 ? &kat_tests[entries[e].test] : NULL;
	const bool stress = strncmp(entries[e].id, "stress.", 7) == 0;
	images_want(d);
	// Most reads end within a few frames, sooner than an empty grid could be seen
	bool ready = images_ready();
	for (int i = 0; i < 3 && !ready; i++)
	{
		gspWaitForVBlank();
		ready = images_ready();
	}
	const image_set* s = images;
	kat_buf answer[KAT_MAX_BUFS];
	const kat_buf* want = answer;
	int nwant = 0;
	u32 worst = s->record.worst, bad = s->record.bad;
	if (!stress)
	{
		nwant = answers_find(entries[e].id, answer, KAT_MAX_BUFS);
		if (ready && nwant > 0)
			answers_judge(entries[e].id, s->got, s->ngot, &worst, &bad);
	}
	else if (ready && info->repeat)
	{
		want = s->want;
		nwant = s->nwant;
		worst = s->repeat.worst;
		bad = s->repeat.bad;
	}
	char status[24], expected[64] = "", foot[80] = "";
	snprintf(status, sizeof(status), "%s%s", kat_status_names[info->status], info->corr ? "+CORR" : "");
	if (t || stress)
		runview_status_text(expected, sizeof(expected), stress ? "pass" : expect_of(t, platform));
	const ui_view v = { .id = entries[e].id, .cls = entry_class(e),
		                .desc = t ? t->desc : stress ? "Random combination of features" : "Not in tests.tsv",
		                .status = status, .status_color = ui_status_colors[info->status], .expected = expected,
		                .want_title = stress ? "Repeat" : NULL, .got = s->got, .want = want,
		                .ngot = ready ? s->ngot : 0, .nwant = nwant < 0 ? 0 : nwant, .foot = foot,
		                .only_want = !ready, .values = entry_values(e),
		                .input = entry_input(e) };
	const int n = ready ? ui_numbers(foot, sizeof(foot), &v, worst, bad) : snprintf(foot, sizeof(foot), "Reading");
	if (entries[e].count > 1)
		snprintf(foot + n, sizeof(foot) - n, "%s%d/%d", n ? "  " : "", shown_number, entries[e].count);
	ui_show_test(&v);
	return ready;
}

#define ALL_STATUSES ((1u << KAT_STATUS_COUNT) - 1)
#define ALL_CLASSES (1u << KAT_SPEC | 1u << KAT_QUIRK | 1u << KAT_ILLDEF)

static bool filtered(void)
{
	return !filter_expected || !filter_unexpected || (filter_classes & ALL_CLASSES) != ALL_CLASSES ||
	       (filter_statuses & ALL_STATUSES) != ALL_STATUSES;
}

static void filter_menu(void)
{
	static ui_list list;
	// Everything, expected or not, the classes and the statuses
	enum { CLASS_ROW = 3, STATUS_ROW = CLASS_ROW + KAT_CLASSES - KAT_SPEC };
	const int n = STATUS_ROW + KAT_STATUS_COUNT;
	for (;;)
	{
		ui_clear(UI_BOTTOM);
		ui_text(UI_BOTTOM, 0, 1, COL_TITLE, "Show");
		for (int k = 0; k < n; k++)
		{
			const int y = 14 + k * 11 + ((k > 0) + (k >= CLASS_ROW) + (k >= STATUS_ROW)) * 6;
			if (k == list.cursor)
				ui_rect(UI_BOTTOM, 0, y - 1, 320, 10, COL_CURSOR);
			if (k == 0)
				ui_text(UI_BOTTOM, 4, y, COL_TEXT, "Show all");
			else if (k < CLASS_ROW)
				ui_text(UI_BOTTOM, 4, y, k == 1 ? COL_GOOD : COL_BAD, "%-17s %s", k == 1 ? "expected" : "unexpected",
				        (k == 1 ? filter_expected : filter_unexpected) ? "shown" : "hidden");
			else if (k < STATUS_ROW)
			{
				const u32 cls = KAT_SPEC + k - CLASS_ROW;
				ui_text(UI_BOTTOM, 4, y, ui_class_colors[cls], "%-17s %s", kat_class_names[cls],
				        filter_classes >> cls & 1 ? "shown" : "hidden");
				ui_rect(UI_BOTTOM, 4 + 8 * (int)strlen(kat_class_names[cls]) + 4, y, 7, 7, ui_class_colors[cls]);
			}
			else
			{
				const int status = ui_status_order[k - STATUS_ROW];
				ui_text(UI_BOTTOM, 4, y, ui_status_colors[status], "%-17s %s", kat_status_names[status],
				        filter_statuses >> status & 1 ? "shown" : "hidden");
			}
		}
		ui_text(UI_BOTTOM, 0, 221, COL_DIM, "A: Show or hide   X: Only this one");
		ui_text(UI_BOTTOM, 0, 231, COL_DIM, "B: Back");
		ui_present(UI_BOTTOM);
		const u32 keys = ui_wait_keys();
		if (!keys || (keys & (KEY_B | KEY_Y)))
			return;
		const int k = list.cursor;
		ui_list_keys(&list, n, n, keys);
		const bool only = keys & KEY_X;
		if (!only && !(keys & (KEY_A | KEY_LEFT | KEY_RIGHT)))
			continue;
		if (k == 0)
		{
			filter_statuses = filter_classes = ~0u;
			filter_expected = filter_unexpected = true;
		}
		else if (k < CLASS_ROW && only)
		{
			filter_expected = k == 1;
			filter_unexpected = k == 2;
		}
		else if (k == 1)
			filter_expected = !filter_expected;
		else if (k == 2)
			filter_unexpected = !filter_unexpected;
		else if (k < STATUS_ROW)
		{
			const u32 bit = 1u << (KAT_SPEC + k - CLASS_ROW);
			filter_classes = only ? bit : filter_classes ^ bit;
		}
		else if (only)
			filter_statuses = 1u << ui_status_order[k - STATUS_ROW];
		else
			filter_statuses ^= 1u << ui_status_order[k - STATUS_ROW];
	}
}

#define ROWS 20

static void browse(const char* name)
{
	const tree_source s = { entry_count, entry_id, entry_visible, entry_unexpected, entry_unjudged };
	tree_build(&view, &s);
	for (;;)
	{
		const size_t n = strlen(view.prefix);
		ui_clear(UI_BOTTOM);
		ui_text(UI_BOTTOM, 0, 1, COL_TITLE, "%s", n ? view.prefix : name);
		if (!view.count)
			ui_text(UI_BOTTOM, 4, 100, COL_DIM, "No result passes the filter");
		for (int r = 0; r < 20 && view.list.scroll + r < view.count; r++)
		{
			const int k = view.list.scroll + r, y = 14 + r * UI_LINE;
			const tree_item* item = &view.items[k];
			if (k == view.list.cursor)
				ui_rect(UI_BOTTOM, 0, y - 1, 320, UI_LINE, COL_CURSOR);
			// Red when anything under it is unexpected, gray when nothing says what to expect
			ui_rect(UI_BOTTOM, 4, y, 7, 7, item->marked ? COL_BAD : item->extra == item->total ? COL_DIM : COL_GOOD);
			const char* label = s.id(item->first) + n;
			if (item->group)
			{
				ui_text(UI_BOTTOM, 16, y, COL_TEXT, "%.*s.", item->name_len, label);
				ui_text(UI_BOTTOM, 320 - 13 * 8, y, COL_DIM, "%5d", item->total);
				if (item->marked)
					ui_text(UI_BOTTOM, 320 - 7 * 8, y, COL_BAD, "%5d", item->marked);
				continue;
			}
			const draw_info* d = &draws[entry_draw(item->first)];
			const int count = entries[item->first].count;
			const u32 cls = entry_class(item->first);
			ui_text(UI_BOTTOM, 16, y, ui_status_colors[d->status], "%.*s", item->name_len, label);
			if (cls != KAT_UNCLASSED)
				ui_rect(UI_BOTTOM, 16 + 8 * item->name_len + 4, y, 7, 7, ui_class_colors[cls]);
			if (count > 1)
				ui_text(UI_BOTTOM, 320 - (d->corr ? 16 : 13) * 8, y, COL_DIM, "x%d", count);
			ui_text(UI_BOTTOM, 320 - (d->corr ? 10 : 6) * 8, y, ui_status_colors[d->status], "%s%s",
			        kat_status_names[d->status], d->corr ? "+CORR" : "");
		}
		ui_text(UI_BOTTOM, 0, 221, COL_DIM, "A: Open   Y: Filter");
		if (filtered())
			ui_text(UI_BOTTOM, 20 * 8, 221, COL_TITLE, "(active)");
		const tree_item* item = view.count ? &view.items[view.list.cursor] : NULL;
		const bool values = item && !item->group && entry_values(item->first);
		inputs_held = values && (hidKeysHeld() & KEY_X);
		ui_text(UI_BOTTOM, 0, 206, COL_DIM, "Left/Right: Other %s of a test", inputs_held ? "operands" : "draws");
		ui_text(UI_BOTTOM, 0, 231, COL_DIM, "L/R: Page   B: Back%s", values ? "   Hold X: Operands" : "");
		ui_present(UI_BOTTOM);

		images_waited = false;
		if (item && !item->group)
		{
			if (shown_entry != item->first)
			{
				shown_entry = item->first;
				shown_draw = entry_draw(shown_entry);
				shown_number = 1;
				for (int d = entries[shown_entry].first; d != shown_draw; d = draws[d].next)
					shown_number++;
			}
			images_waited = !show_draw(shown_entry, shown_draw);
		}
		else
		{
			shown_entry = -1;
			ui_clear(UI_TOP);
			if (item)
			{
				ui_text(UI_TOP, 0, 0, COL_TITLE, "%s%.*s", view.prefix, item->name_len, s.id(item->first) + n);
				ui_text(UI_TOP, 0, 12, COL_TEXT, "%d result%s", item->total, item->total == 1 ? "" : "s");
				if (item->marked)
					ui_text(UI_TOP, 8 * snprintf(NULL, 0, "%d result%s", item->total, item->total == 1 ? "" : "s"), 12, COL_BAD,
					        ", %d unexpected", item->marked);
			}
			ui_present(UI_TOP);
		}

		u32 keys;
		if (!ui_wait(&keys, view_changed))
			break;
		if (inputs_held && (keys & (KEY_LEFT | KEY_RIGHT)))
		{
			change_input(shown_entry, keys & KEY_RIGHT ? 1 : -1);
			continue;
		}
		if (shown_entry >= 0 && (keys & KEY_RIGHT) && draws[shown_draw].next >= 0)
		{
			shown_draw = draws[shown_draw].next;
			shown_number++;
		}
		if (shown_entry >= 0 && (keys & KEY_LEFT) && shown_draw != entries[shown_entry].first)
		{
			int d = entries[shown_entry].first;
			while (draws[d].next != shown_draw)
				d = draws[d].next;
			shown_draw = d;
			shown_number--;
		}
		ui_list_keys(&view.list, view.count, 20, keys);
		if ((keys & KEY_A) && item && item->group)
			tree_enter(&view, &s);
		else if (keys & KEY_Y)
		{
			filter_menu();
			shown_entry = -1;
			tree_build(&view, &s);
		}
		else if ((keys & KEY_B) && !tree_leave(&view, &s))
			break;
	}
}

bool results_available(void)
{
	int* runs = NULL;
	const int n = runs_find(&runs);
	free(runs);
	return n > 0;
}

static void read_summary(int run, char* out, size_t size)
{
	char path[300];
	run_path(path, sizeof(path), run, "txt");
	if (!summary_read(path, out, size))
		snprintf(out, size, "No summary, the run did not end");
}

// Asks before deleting a run. Returns whether it was
static bool ask_delete(int run)
{
	char name[32];
	run_name(name, sizeof(name), run);
	const bool reference = cfg.reference != REFERENCE_BUILT_IN && run_of_reference(cfg.reference) == run;
	ui_clear(UI_BOTTOM);
	ui_text(UI_BOTTOM, 4, 90, COL_BAD, "Delete %s from the SD card?", name);
	if (reference)
		ui_wrap(UI_BOTTOM, 4, 104, 38, 3, COL_TITLE,
		        "It is the reference. The built-in answers will take its place");
	ui_text(UI_BOTTOM, 0, 231, COL_DIM, "A: Delete   B: Keep");
	ui_present(UI_BOTTOM);
	u32 keys;
	do
		keys = ui_wait_keys();
	while (keys && !(keys & (KEY_A | KEY_B)));
	if (!(keys & KEY_A))
		return false;
	if (loaded == run)
		results_close();
	run_delete(run);
	if (reference)
	{
		cfg.reference = REFERENCE_BUILT_IN;
		config_save();
		reference_apply();
	}
	return true;
}

// Makes a run the reference, or the built-in answers when it already is. Returns false when it cannot be
static bool toggle_reference(int run)
{
	const u32 before = cfg.reference;
	cfg.reference = before == reference_of_run(run) ? REFERENCE_BUILT_IN : reference_of_run(run);
	const bool ok = reference_apply();
	if (ok)
		config_save();
	else
	{
		cfg.reference = before;
		reference_apply();
	}
	return ok;
}

void results_run(void)
{
	int* runs = NULL;
	int n = runs_find(&runs);
	ui_list list = { 0, 0 };
	int read = -1;
	static char summary[600];
	char note[41] = "";
	u32 note_color = COL_BAD;
	while (n)
	{
		const int run = runs[list.cursor];
		if (read != run)
			read_summary(run, summary, sizeof(summary));
		read = run;
		ui_clear(UI_TOP);
		summary_draw(4, 8, 49, 20, COL_TEXT, summary);
		ui_present(UI_TOP);
		ui_clear(UI_BOTTOM);
		ui_text(UI_BOTTOM, 0, 1, COL_TITLE, "Results");
		for (int r = 0; r < ROWS && list.scroll + r < n; r++)
		{
			const int k = list.scroll + r, y = 14 + r * UI_LINE;
			char name[32];
			if (k == list.cursor)
				ui_rect(UI_BOTTOM, 0, y - 1, 320, UI_LINE, COL_CURSOR);
			run_name(name, sizeof(name), runs[k]);
			ui_text(UI_BOTTOM, 4, y, COL_TEXT, "%s%s", name, !runs[k] && runs_last_unsaved() ? ", not saved" : "");
			if (cfg.reference == reference_of_run(runs[k]))
				ui_text(UI_BOTTOM, 320 - 17 * 8, y, COL_TITLE, "reference");
			if (runs[k] == loaded)
				ui_text(UI_BOTTOM, 320 - 7 * 8, y, COL_DIM, "loaded");
		}
		ui_text(UI_BOTTOM, 0, 201, note_color, "%s", note);
		note[0] = 0;
		note_color = COL_BAD;
		ui_text(UI_BOTTOM, 0, 211, COL_DIM, "X: Delete%s", run ? "" : "   Y: Save");
		ui_text(UI_BOTTOM, 0, 221, COL_DIM, "SELECT: %s",
		        cfg.reference == reference_of_run(run) ? "Use the built-in answers" : "Make it the reference");
		ui_text(UI_BOTTOM, 0, 231, COL_DIM, "A: Open   L/R: Page   B: Back");
		ui_present(UI_BOTTOM);
		const u32 keys = ui_wait_keys();
		if (!keys || (keys & KEY_B))
			break;
		if (keys & KEY_SELECT)
		{
			if (!toggle_reference(run))
				snprintf(note, sizeof(note), "This run has no known answer tests");
		}
		else if ((keys & KEY_Y) && !run)
		{
			const int number = runs_save_last();
			snprintf(note, sizeof(note), "Saved as run %d", number);
			note_color = COL_GOOD;
			free(runs);
			n = runs_find(&runs);
			read = -1;
		}
		else if (keys & KEY_X)
		{
			if (ask_delete(run))
			{
				free(runs);
				n = runs_find(&runs);
				read = -1;
				ui_list_keys(&list, n, ROWS, 0);
			}
		}
		else if (keys & KEY_A)
		{
			char path[300], index_path[300], name[32];
			run_path(path, sizeof(path), run, "bin");
			run_path(index_path, sizeof(index_path), run, "idx");
			run_name(name, sizeof(name), run);
			if (loaded != run)
			{
				ui_rect(UI_BOTTOM, 0, 221, 320, UI_LINE, COL_BACK);
				ui_text(UI_BOTTOM, 0, 221, COL_TITLE, "Opening");
				ui_present(UI_BOTTOM);
			}
			if (loaded == run || load(path, index_path))
			{
				loaded = run;
				browse(name);
			}
		}
		else
			ui_list_keys(&list, n, ROWS, keys);
	}
	free(runs);
}
