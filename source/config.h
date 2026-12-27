// The options of pica200-kats.cfg (config.c).
#pragma once

#include "kat.h"

enum { MODE_KAT, MODE_STRESS, MODE_LIST };
enum { ORDER_NORMAL, ORDER_ALTERNATE, ORDER_SHUFFLE, ORDER_RANDOM };

typedef struct {
	u32 mode, cls, order;
	u32 seed, repeat, minutes, timeout_ms;
	u32 n3ds_speedup;
	u32 vram, canary, reset_on_timeout, live, automate, capture, network;
	u32 count, batch, frames, stages;
	u32 between_n;
	u32 reference, save_runs;
	char between[256], reset[256], disable[16];
	char only[4][512], variants[4][512];
	char sequence[65536];
} kat_config;
extern kat_config cfg;

// OPT_RUN is the reference (runs.h)
enum { OPT_ENUM, OPT_NUMBER, OPT_TEXT, OPT_RUN };
typedef struct {
	const char* key;
	const char* desc;
	int type;
	void* value; // u32 or char*
	u32 def, max; // default value, largest one (number of values of an OPT_ENUM, size of an OPT_TEXT)
	const char* const* names;
	const char* const* descs; // of each value
} kat_option;
extern const kat_option kat_options[];
extern const int kat_option_count;

void config_load(const char* base_dir);
void config_save(void);
// The tests filter= turns on, after the registration
void config_apply_filter(void);
extern u8* kat_test_on;
bool kat_selected(int i); // on, and of the class the config runs
