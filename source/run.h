// A run of the suite as the configuration says (main.c).
#pragma once

void run_suite(void);
const char* run_summary(void); // the END line of the last run of this session, empty before it
// The same as the screens show it. failed is set when it is an error of the SD card
const char* run_summary_text(bool* failed);
void results_close(void); // forgets the run the results have open
const char* base_directory(void);
