// The runs on the SD card and which of them is the reference (runs.c).
#pragma once

#include "kat.h"

// Values of reference in pica200-kats.cfg. The others are the number of a saved run
#define REFERENCE_BUILT_IN 0u
#define REFERENCE_LAST 0xFFFFFFFFu

// The runs, the newest first. 0 is the last one, pica200-kats.bin
int runs_find(int** out);
void run_path(char* out, size_t size, int run, const char* ext);
void run_name(char* out, size_t size, int run);
void run_delete(int run);
// Saves pica200-kats.bin as a numbered run, with a number above all the others. Returns the number, or 0 when there is
// none
int runs_save_last(void);
bool runs_last_unsaved(void); // the next run overwrites the last one
// Before a run. Saves the last one when it has to stay, otherwise deletes it
void runs_make_room(void);

u32 reference_of_run(int run);
int run_of_reference(u32 reference); // not for the built-in one
// Loads what cfg.reference says unless it is loaded. When it cannot be, the known answers are loaded instead and no
// tests run
bool reference_apply(void);
bool reference_failed(void);
