// Where every record of a dump is, its status and its id, kept next to it as pica200-kats.idx so that the results open
// without reading the whole dump (index.c).
#pragma once

#include "kat.h"

typedef struct {
	u32 at;
	u32 name : 24, status : 8;
} index_record;

void index_clear(void);
void index_add(const char* id, u32 status, u32 at);
int index_count(void);
const index_record* index_get(int i);
const char* index_name(u32 name);
int index_name_count(void);
bool index_save(const char* path, u32 dump_size);
bool index_load(const char* path, u32 dump_size); // false when it is missing or of another dump
// The index of an open dump, read from path, or made from the whole dump and saved there. False when it was cancelled
bool index_open(FILE* dump, const char* path);
