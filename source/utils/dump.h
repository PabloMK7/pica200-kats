// Layout of pica200-kats.bin and answers.bin (little endian). A file is a dump_header, then records until the end.
// A record is a dump_record, then nbufs times a dump_buf followed by its data padded to 4 bytes.
#pragma once

#include <3ds/types.h>

#define DUMP_MAGIC 0x4454414Bu // "KATD"
#define DUMP_VERSION 1
#define RECORD_MAGIC 0x4345524Bu // "KREC"

// DUMP_FLAG_CANARY tells that the canary was drawn after every test
// The top 24 bits of the flags are answers_run() of the reference, 0 for the known answers
#define DUMP_REFERENCE_SHIFT 8
enum { DUMP_FLAG_AZAHAR = 1, DUMP_FLAG_CANARY = 4 };

typedef struct {
	u32 magic, version, flags;
	u32 platform; // index in expect.c plus 1, 0 when it is not known
} dump_header;

#define RECORD_FLAG_UB 2 // undefined behaviour, never judged

typedef struct {
	u32 magic;
	u32 size; // whole record, this header included
	char id[64];
	u32 status, nbufs, worst, bad;
	u64 guest_build, guest_gpu;
	s64 host_build, host_gpu;
	u32 submits, seed, index, flags;
} dump_record;

typedef struct {
	u32 kind, format, width, height, bytes, tol_channel, tol_pixels, reserved;
} dump_buf;

_Static_assert(sizeof(dump_header) == 16, "dump_header");
_Static_assert(sizeof(dump_record) == 136, "dump_record");
_Static_assert(sizeof(dump_buf) == 32, "dump_buf");
