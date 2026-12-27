// The interface. Everything is drawn by the CPU into shadow buffers and copied to the framebuffers in FCRAM, so it
// never adds work to the GPU under test.
#pragma once

#include "kat.h"

enum { UI_TOP, UI_BOTTOM };
#define UI_COLS_TOP 50
#define UI_COLS_BOTTOM 40
#define UI_LINE 9

#define COL_BACK 0x404040u
#define COL_TEXT 0xFFFFFFu
#define COL_DIM 0xA8A8A8u
#define COL_TITLE 0xFFE080u
#define COL_CURSOR 0x606070u
#define COL_GOOD 0x40D040u
#define COL_BAD 0xF04040u
#define COL_BLACK 0x000000u

extern const u32 ui_status_colors[KAT_STATUS_COUNT];
extern const u32 ui_class_colors[KAT_CLASSES];
extern const u8 ui_status_order[KAT_STATUS_COUNT]; // the statuses as the lists show them

void ui_init(void);
void ui_clear(int scr);
void ui_rect(int scr, int x, int y, int w, int h, u32 rgb);
void ui_text(int scr, int x, int y, u32 rgb, const char* fmt, ...) __attribute__((format(printf, 5, 6)));
// Text broken into lines of cols characters, at spaces when it can. Returns the number of lines, at most max
int ui_wrap(int scr, int x, int y, int cols, int max, u32 rgb, const char* text);
void ui_present(int scr);

// One test on the top screen
typedef struct {
	const char* id;
	const char* desc;
	u32 cls; // KAT_UNCLASSED shows nothing
	const char* status; // empty when the test did not run
	u32 status_color;
	const char* expected;
	const char* want_title; // of the middle column
	const kat_buf* got;
	const kat_buf* want;
	int ngot, nwant;
	const char* foot; // more about the draw, on a line of its own, NULL for nothing
	bool only_want;   // no result yet, the other two columns stay empty
	const kat_values* values; // shown as numbers when it has cases, or NULL
	int input; // 1 to 3 shows that input of the cases in place of the answer
} ui_view;
void ui_show_test(const ui_view* v);
// How much the result differs from the answer. Empty, and 0, when there are not two images of the same shape to compare
int ui_numbers(char* out, size_t size, const ui_view* v, u32 worst, u32 bad);

// The screens of a run (runview.c). A total of 0 is an unknown one
void runview_begin(const char* title, u32 total, u32 minutes);
void runview_round(u32 round);
void runview_note(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
typedef struct {
	const char* id;
	const char* desc;
	u32 cls;
	u32 status, worst, bad;
	bool corr, expected;
	const char* want_status; // the expected alternatives, as in expect.tsv
	const kat_buf* got;
	const kat_buf* want;
	int ngot, nwant;
	const char* want_title;
	const kat_values* values;
} run_result;
void runview_result(const run_result* r);
// Between two tests. Handles the buttons and APT, safe tells whether the GPU is in a known good state, when the HOME
// Menu may open. Returns why the run has to stop, or NULL
const char* runview_poll(bool safe);
void runview_progress(char* out, size_t size); // of this run or the last one, for the network
double runview_cost_ms(void); // the mean time a result takes to draw
void runview_status_text(char* out, size_t size, const char* statuses);
// The summary of a run from its text output, with the words and the order of report.py. Returns false when it did not
// end
bool summary_read(const char* path, char* out, size_t size);
void summary_draw(int x, int y, int cols, int max, u32 rgb, const char* s); // rgb for the words without a colour

// The main menu, which returns when the user exits
void menu_run(void);
bool results_available(void);
void results_run(void);

// A list of items with a cursor (menu.c)
typedef struct {
	int cursor, scroll;
} ui_list;
void ui_list_keys(ui_list* l, int n, int rows, u32 keys);
u32 ui_wait_keys(void); // the next keys pressed or repeated, 0 when the application has to close
// The same, but it also ends with no keys once done() is true. Returns false when the application has to close
bool ui_wait(u32* keys, bool (*done)(void));

// Folder navigation over ids whose groups end at each dot (menu.c)
typedef struct {
	int first; // an index with this item's id or group
	u16 name_len;
	bool group;
	int total, marked, extra;
} tree_item;
typedef struct {
	int n;
	const char* (*id)(int i);
	bool (*visible)(int i);
	bool (*marked)(int i);
	bool (*extra)(int i);
} tree_source;
typedef struct {
	char prefix[KAT_ID_LEN];
	ui_list list;
	tree_item* items;
	int count;
} tree_view;
void tree_build(tree_view* t, const tree_source* s);
void tree_enter(tree_view* t, const tree_source* s);
bool tree_leave(tree_view* t, const tree_source* s); // false at the root
