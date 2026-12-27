#include <3ds.h>
#include <stdlib.h>
#include <string.h>
#include "io.h"

// Written in whole aligned blocks, but for what a sync finds in the last one
#define BLOCK 0x10000u
#define MAX_PENDING 0x400000u
#define MAX_FILES 2

typedef struct {
	FILE* stream;
	Handle handle;
	u32 accepted; // bytes written to the stream, not used by the thread
	// Only used by the thread
	u8* block;
	u32 base, used, done; // offset of the block, bytes in it, and how many of them are on the card
} io_file;

enum { OP_DATA, OP_SYNC, OP_CLOSE };
typedef struct io_op {
	struct io_op* next;
	io_file* file;
	u32 kind, size;
	u8 data[];
} io_op;

static io_file files[MAX_FILES];
static Thread thread;
static int core;
static LightLock lock;
static CondVar work, idle;
static io_op *head, *tail;
static u32 pending, max_pending;
static bool busy, quit;
static volatile bool failed;
static u64 longest, waited;

static void put(io_file* f, u32 offset, const void* data, u32 size, bool flush)
{
	const u64 t0 = svcGetSystemTick();
	u32 n = 0;
	if (size && (R_FAILED(FSFILE_Write(f->handle, &n, offset, data, size, flush ? FS_WRITE_FLUSH | FS_WRITE_UPDATE_TIME : 0)) || n != size))
		failed = true;
	const u64 t = svcGetSystemTick() - t0;
	if (t > longest)
		longest = t;
}

static void put_block(io_file* f, bool flush)
{
	put(f, f->base + f->done, f->block + f->done, f->used - f->done, flush);
	f->done = f->used;
	if (f->used == BLOCK)
	{
		f->base += BLOCK;
		f->used = f->done = 0;
	}
}

static void run_op(io_op* op)
{
	io_file* f = op->file;
	if (op->kind == OP_DATA)
	{
		for (u32 at = 0; at < op->size;)
		{
			const u32 room = BLOCK - f->used, n = op->size - at < room ? op->size - at : room;
			memcpy(f->block + f->used, op->data + at, n);
			f->used += n;
			at += n;
			if (f->used == BLOCK)
				put_block(f, false);
		}
		return;
	}
	if (f->used > f->done)
		put_block(f, true);
	else
		FSFILE_Flush(f->handle);
	if (op->kind == OP_CLOSE)
	{
		FSFILE_Close(f->handle);
		free(f->block);
		f->block = NULL;
	}
}

static void writer(void* arg)
{
	(void)arg;
	LightLock_Lock(&lock);
	for (;;)
	{
		if (!head)
		{
			busy = false;
			CondVar_Broadcast(&idle);
			if (quit)
				break;
			CondVar_Wait(&work, &lock);
			continue;
		}
		busy = true;
		io_op* op = head;
		head = op->next;
		if (!head)
			tail = NULL;
		LightLock_Unlock(&lock);
		run_op(op);
		LightLock_Lock(&lock);
		pending -= op->size;
		free(op);
		CondVar_Broadcast(&idle);
	}
	LightLock_Unlock(&lock);
}

static void add_op(io_file* f, u32 kind, const void* data, u32 size)
{
	io_op* op = malloc(sizeof(io_op) + size);
	if (!op)
	{
		failed = true;
		return;
	}
	*op = (io_op){ NULL, f, kind, size };
	if (size)
		memcpy(op->data, data, size);
	LightLock_Lock(&lock);
	if (pending + size > MAX_PENDING)
	{
		const u64 t0 = svcGetSystemTick();
		while (pending && pending + size > MAX_PENDING)
			CondVar_Wait(&idle, &lock);
		waited += svcGetSystemTick() - t0;
	}
	if (tail)
		tail->next = op;
	else
		head = op;
	tail = op;
	pending += size;
	if (pending > max_pending)
		max_pending = pending;
	busy = true;
	CondVar_Signal(&work);
	LightLock_Unlock(&lock);
}

static int stream_write(void* cookie, const char* data, size_t size)
{
	io_file* f = cookie;
	f->accepted += size;
	add_op(f, OP_DATA, data, size);
	return size;
}

static int stream_close(void* cookie)
{
	io_file* f = cookie;
	add_op(f, OP_CLOSE, NULL, 0);
	f->stream = NULL;
	return 0;
}

void io_begin(void)
{
	LightLock_Init(&lock);
	CondVar_Init(&work);
	CondVar_Init(&idle);
	memset(files, 0, sizeof(files));
	head = tail = NULL;
	pending = max_pending = 0;
	longest = waited = 0;
	busy = quit = failed = false;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	bool n3ds = false;
	APT_CheckNew3DS(&n3ds);
	// Another core keeps writing when a test blocks this one. Without it the thread runs while the tests wait
	core = 2;
	thread = n3ds ? threadCreate(writer, NULL, 0x4000, prio, core, false) : NULL;
	if (!thread)
	{
		core = 0;
		thread = threadCreate(writer, NULL, 0x4000, prio < 0x3F ? prio + 1 : prio, -2, false);
	}
	if (!thread)
		failed = true;
}

void io_end(void)
{
	if (!thread)
		return;
	LightLock_Lock(&lock);
	quit = true;
	CondVar_Signal(&work);
	LightLock_Unlock(&lock);
	threadJoin(thread, U64_MAX);
	threadFree(thread);
	thread = NULL;
}

FILE* io_create(const char* path)
{
	io_file* f = NULL;
	for (int i = 0; i < MAX_FILES && !f; i++)
		if (!files[i].stream && !files[i].block)
			f = &files[i];
	if (!f || !thread)
		return NULL;
	if (strncmp(path, "sdmc:", 5) == 0)
		path += 5;
	u16 name[300];
	const ssize_t n = utf8_to_utf16(name, (const u8*)path, 299);
	if (n < 0 || n > 299)
		return NULL;
	name[n] = 0;
	const FS_Path file = { PATH_UTF16, (n + 1) * sizeof(u16), name };
	if (R_FAILED(FSUSER_OpenFileDirectly(&f->handle, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), file,
	                                     FS_OPEN_WRITE | FS_OPEN_CREATE, 0)))
		return NULL;
	f->block = malloc(BLOCK);
	f->stream = f->block ? funopen(f, NULL, stream_write, NULL, stream_close) : NULL;
	if (!f->stream || R_FAILED(FSFILE_SetSize(f->handle, 0)))
	{
		FSFILE_Close(f->handle);
		free(f->block);
		f->block = NULL;
		return NULL;
	}
	f->base = f->used = f->done = f->accepted = 0;
	setvbuf(f->stream, NULL, _IOFBF, 0x4000);
	return f->stream;
}

static io_file* file_of(FILE* stream)
{
	for (int i = 0; i < MAX_FILES; i++)
		if (files[i].stream == stream)
			return &files[i];
	return NULL;
}

u32 io_tell(FILE* stream)
{
	fflush(stream);
	return file_of(stream)->accepted;
}

void io_sync(FILE* stream)
{
	fflush(stream);
	add_op(file_of(stream), OP_SYNC, NULL, 0);
}

void io_drain(void)
{
	const u64 t0 = svcGetSystemTick();
	LightLock_Lock(&lock);
	while (busy)
		CondVar_Wait(&idle, &lock);
	LightLock_Unlock(&lock);
	waited += svcGetSystemTick() - t0;
}

bool io_failed(void)
{
	return failed;
}

void io_report(FILE* txt)
{
	LightLock_Lock(&lock);
	const u32 most = max_pending;
	const u64 slow = longest, wait = waited;
	LightLock_Unlock(&lock);
	fprintf(txt, "INFO io core=%d longest_write=%.0fms waited=%.0fms most_pending=%luKB\n", core,
	        slow * 1e3 / SYSCLOCK_ARM11, wait * 1e3 / SYSCLOCK_ARM11, (unsigned long)(most / 1024));
}
