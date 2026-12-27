#include <stdlib.h>
#include <string.h>
#include "dump.h"
#include "index.h"
#include "ui.h"

#define INDEX_MAGIC 0x5844494Bu // "KIDX"
#define INDEX_VERSION 1

typedef struct {
	u32 magic, version, dump_size, names, records;
} index_header;

typedef char index_id[KAT_ID_LEN];

static index_record* records;
static index_id* names;
static u32* table; // hash table of name numbers plus 1
static u32 count, room, name_count, name_room;
static bool broken; // out of memory

void index_clear(void)
{
	free(records);
	free(names);
	free(table);
	records = NULL;
	names = NULL;
	table = NULL;
	count = room = name_count = name_room = 0;
	broken = false;
}

static u32 slot_of(const char* id)
{
	u32 h = 2166136261u;
	for (const char* s = id; *s; s++)
		h = (h ^ (u8)*s) * 16777619u;
	const u32 size = name_room * 2;
	u32 k = h % size;
	while (table[k] && strcmp(names[table[k] - 1], id) != 0)
		k = (k + 1) % size;
	return k;
}

static bool grow_names(void)
{
	const u32 more = name_room ? name_room * 2 : 2048;
	index_id* n = realloc(names, more * sizeof(index_id));
	if (!n)
		return false;
	names = n;
	u32* t = calloc(more * 2, sizeof(u32));
	if (!t)
		return false;
	free(table);
	table = t;
	name_room = more;
	for (u32 i = 0; i < name_count; i++)
		table[slot_of(names[i])] = i + 1;
	return true;
}

void index_add(const char* id, u32 status, u32 at)
{
	if (broken)
		return;
	if (count == room)
	{
		const u32 more = room ? room * 2 : 4096;
		index_record* r = realloc(records, more * sizeof(index_record));
		if (!r)
		{
			broken = true;
			return;
		}
		records = r;
		room = more;
	}
	if (name_count == name_room && !grow_names())
	{
		broken = true;
		return;
	}
	const u32 k = slot_of(id);
	if (!table[k])
	{
		snprintf(names[name_count++], sizeof(index_id), "%s", id);
		table[k] = name_count;
	}
	records[count++] = (index_record){ at, table[k] - 1, status };
}

int index_count(void)
{
	return broken ? 0 : count;
}

const index_record* index_get(int i)
{
	return &records[i];
}

const char* index_name(u32 name)
{
	return names[name];
}

int index_name_count(void)
{
	return name_count;
}

bool index_save(const char* path, u32 dump_size)
{
	if (broken || !count)
		return false;
	FILE* f = fopen(path, "wb");
	if (!f)
		return false;
	const index_header h = { INDEX_MAGIC, INDEX_VERSION, dump_size, name_count, count };
	bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(names, sizeof(index_id), name_count, f) == name_count &&
	          fwrite(records, sizeof(index_record), count, f) == count;
	ok = fclose(f) == 0 && ok;
	if (!ok)
		remove(path);
	return ok;
}

bool index_load(const char* path, u32 dump_size)
{
	index_clear();
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	index_header h;
	fseek(f, 0, SEEK_END);
	const u32 size = ftell(f);
	fseek(f, 0, SEEK_SET);
	bool ok = fread(&h, sizeof(h), 1, f) == 1 && h.magic == INDEX_MAGIC && h.version == INDEX_VERSION &&
	          h.dump_size == dump_size && h.names && h.records && h.names <= size / sizeof(index_id) &&
	          h.records <= size / sizeof(index_record) &&
	          size == sizeof(h) + h.names * sizeof(index_id) + h.records * sizeof(index_record);
	if (ok)
	{
		names = malloc(h.names * sizeof(index_id));
		records = malloc(h.records * sizeof(index_record));
		ok = names && records && fread(names, sizeof(index_id), h.names, f) == h.names &&
		     fread(records, sizeof(index_record), h.records, f) == h.records;
	}
	fclose(f);
	for (u32 i = 0; ok && i < h.names; i++)
		names[i][sizeof(index_id) - 1] = 0;
	for (u32 i = 0; ok && i < h.records; i++)
		ok = records[i].name < h.names && records[i].at < dump_size;
	if (!ok)
	{
		index_clear();
		return false;
	}
	name_count = h.names;
	count = h.records;
	return true;
}

#define WINDOW 0x40000u

// Goes through the records of a dump without an index. Reading all of it in order is faster on an SD card than a seek
// to every record. Returns false when it was cancelled
static bool scan(FILE* file, u32 size)
{
	index_clear();
	u8* window = malloc(WINDOW);
	if (!window)
		return false;
	u32 start = 0, end = 0;
	bool going = true;
	dump_record r;
	for (u32 at = sizeof(dump_header); going && at + sizeof(r) <= size; at += r.size)
	{
		if (at < start || at + sizeof(r) > end)
		{
			ui_clear(UI_BOTTOM);
			ui_text(UI_BOTTOM, 4, 100, COL_TEXT, "Reading the results, %lu%%", (unsigned long)((u64)at * 100 / size));
			ui_text(UI_BOTTOM, 4, 112, COL_DIM, "Only the first time   B: Cancel");
			ui_present(UI_BOTTOM);
			hidScanInput();
			going = aptMainLoop() && !(hidKeysHeld() & KEY_B);
			start = at & ~0xFFFu;
			end = start;
			fseek(file, start, SEEK_SET);
			end += fread(window, 1, WINDOW, file);
			if (at + sizeof(r) > end)
				break;
		}
		memcpy(&r, window + (at - start), sizeof(r));
		if (r.magic != RECORD_MAGIC || r.size < sizeof(r) || r.size > size - at)
			break;
		r.id[sizeof(r.id) - 1] = 0;
		index_add(r.id, r.status, at);
	}
	free(window);
	return going;
}

// Whether the index is of this dump, by its last record
static bool index_fits(FILE* file)
{
	if (!index_count())
		return false;
	const index_record* x = index_get(index_count() - 1);
	dump_record r;
	fseek(file, x->at, SEEK_SET);
	return fread(&r, sizeof(r), 1, file) == 1 && r.magic == RECORD_MAGIC &&
	       strncmp(r.id, index_name(x->name), sizeof(r.id)) == 0;
}

bool index_open(FILE* dump, const char* path)
{
	fseek(dump, 0, SEEK_END);
	const u32 size = ftell(dump);
	if (index_load(path, size) && index_fits(dump))
		return true;
	if (!scan(dump, size))
		return false;
	index_save(path, size);
	return true;
}
