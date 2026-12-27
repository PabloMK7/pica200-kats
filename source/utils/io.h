// The output files of a run, written to the SD card by a thread of their own (io.c), so that a slow card does not hold
// the tests back.
#pragma once

#include <3ds/types.h>
#include <stdbool.h>
#include <stdio.h>

void io_begin(void);
void io_end(void); // writes everything left, after the files are closed
// A new file as a stream. Only fprintf, fwrite and fclose work on it, and it reaches the card after io_sync or io_drain
FILE* io_create(const char* path);
u32 io_tell(FILE* f);
void io_sync(FILE* f); // asks for what was written so far to be on the card soon
void io_drain(void); // waits until everything is on the card
bool io_failed(void);
void io_report(FILE* txt); // how long the card took, in an INFO line
