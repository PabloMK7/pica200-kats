// One command per connection, a line of text answered by a line that starts with OK or ERR.
//
//   STATUS              what the tool does now
//   LIST                the files of the folder, one per line after the answer
//   GET name            OK size, then the content
//   PUT name size crc   then the content. crc is the CRC-32 in hexadecimal
//   DELETE name
//   RUN                 reads pica200-kats.cfg again and starts a run
//   STOP                ends the run
//   RESTART             starts the tool again
//
// Only pica200-kats* and expect.tsv in the folder of the tool can be reached. A PUT of the running 3dsx replaces it and
// restarts into it. The sockets and files are handled by a thread of their own, so that a slow transfer does not hold
// the tool. There is no password, so anyone in the local network can use the server while it is on
#include <3ds.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config.h"
#include "io.h"
#include "net.h"
#include "run.h"
#include "ui.h"

#define PORT 5010
#define SOC_SIZE 0x100000
#define CHUNK 0x8000
#define SOCKET_BUFFER 0x8000 // with the default one an upload gets a packet per round trip
#define PEER_TIMEOUT_MS 5000
#define CLOSE_TIMEOUT_MS 1000
#define SLICE_MS 100 // how soon the thread notices that it has to stop
#define MAX_FILE 0x10000000u
#define LOG_LINES 3

static char base[256], self[256];
static Thread thread;
static volatile bool quit, running, restarting, want_reload, want_run, want_stop;
static LightLock files; // held by the thread while a command works with files
enum { SWAP_NONE, SWAP_ASKED, SWAP_DONE, SWAP_FAILED };
static volatile int swap;

// Only used by the thread
static u32* soc_buffer;
static int listener = -1;
static u8 chunk[CHUNK];
static u8 early[256]; // what arrived together with the command line
static size_t early_at, early_n;

// For the screen, under the lock
static LightLock view;
static char address[48], log_lines[LOG_LINES][64];
static u32 received, sent, statuses, version;
static struct {
	char name[40];
	bool in;
	u32 at, size;
	u64 start;
} transfer;

static void set_address(const char* text)
{
	LightLock_Lock(&view);
	if (strcmp(address, text) != 0)
	{
		snprintf(address, sizeof(address), "%s", text);
		version++;
	}
	LightLock_Unlock(&view);
}

static void log_op(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_op(const char* fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	LightLock_Lock(&view);
	memmove(log_lines, log_lines + 1, sizeof(log_lines) - sizeof(log_lines[0]));
	vsnprintf(log_lines[LOG_LINES - 1], sizeof(log_lines[0]), fmt, args);
	version++;
	LightLock_Unlock(&view);
	va_end(args);
}

static void transfer_begin(const char* name, bool in, u32 size)
{
	LightLock_Lock(&view);
	snprintf(transfer.name, sizeof(transfer.name), "%.39s", name);
	transfer.in = in;
	transfer.at = 0;
	transfer.size = size;
	transfer.start = svcGetSystemTick();
	version++;
	LightLock_Unlock(&view);
}

static void transfer_end(const char* error)
{
	const double s = (double)(svcGetSystemTick() - transfer.start) / SYSCLOCK_ARM11;
	const char* way = transfer.in ? "Received" : "Sent";
	if (error)
		log_op("%s %.24s, failed", way, transfer.name);
	else
		log_op("%s %.24s %lu KB, %.0f KB/s", way, transfer.name, (unsigned long)(transfer.size / 1024),
		       transfer.size / 1024.0 / (s > 0.001 ? s : 0.001));
	LightLock_Lock(&view);
	transfer.name[0] = 0;
	LightLock_Unlock(&view);
}

static u32 crc_add(u32 crc, const u8* p, size_t n)
{
	static u32 table[256];
	if (!table[1])
		for (u32 i = 0; i < 256; i++)
		{
			u32 c = i;
			for (int k = 0; k < 8; k++)
				c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	crc = ~crc;
	while (n--)
		crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

// A run that starts ends the transfers, which would disturb it
static bool wait_for(int s, short events, bool in_run)
{
	for (int ms = 0; ms < PEER_TIMEOUT_MS && !quit && (in_run || !running); ms += SLICE_MS)
	{
		struct pollfd p = { s, events, 0 };
		const int n = poll(&p, 1, SLICE_MS);
		if (n)
			return n > 0 && (p.revents & events);
	}
	return false;
}

static bool send_all(int s, const void* data, size_t size, bool in_run)
{
	const u8* p = data;
	while (size)
	{
		if (!wait_for(s, POLLOUT, in_run))
			return false;
		const ssize_t n = send(s, p, size > CHUNK ? CHUNK : size, 0);
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		{
			svcSleepThread(1000000);
			continue;
		}
		if (n <= 0)
			return false;
		p += n;
		size -= n;
		sent += n;
		transfer.at += n;
	}
	return true;
}

static ssize_t recv_some(int s, void* data, size_t size, bool in_run)
{
	if (early_at < early_n)
	{
		const size_t n = early_n - early_at < size ? early_n - early_at : size;
		memcpy(data, early + early_at, n);
		early_at += n;
		return n;
	}
	while (!quit && (in_run || !running))
	{
		const ssize_t n = recv(s, data, size, 0);
		if (n > 0)
			received += n;
		if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
			return n;
		if (!wait_for(s, POLLIN, in_run))
			return -1;
	}
	return -1;
}

static void reply(int s, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
static void reply(int s, const char* fmt, ...)
{
	char line[900];
	va_list args;
	va_start(args, fmt);
	vsnprintf(line, sizeof(line) - 1, fmt, args);
	va_end(args);
	strcat(line, "\n");
	send_all(s, line, strlen(line), true);
}

static bool name_ok(const char* name)
{
	if (strcmp(name, "expect.tsv") == 0)
		return true;
	return strncmp(name, "pica200-kats", 12) == 0 && strlen(name) < 64 &&
	       strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == strlen(name);
}

static void path_of(char* out, size_t size, const char* name)
{
	snprintf(out, size, "%s/%s", base, name);
}

// Luma's loader starts this file when the tool has ended, as the Homebrew Launcher does
static bool set_next_program(void)
{
	static u32 args[0x400 / 4];
	Handle port;
	if (on_azahar() || !self[0] || R_FAILED(svcConnectToPort(&port, "hb:ldr")))
		return false;
	const char* path = self + 5;
	u32* cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(2, 0, 2);
	cmd[1] = IPC_Desc_StaticBuffer(strlen(path) + 1, 0);
	cmd[2] = (u32)path;
	bool ok = R_SUCCEEDED(svcSendSyncRequest(port)) && R_SUCCEEDED(cmd[1]);
	memset(args, 0, sizeof(args));
	args[0] = 1;
	snprintf((char*)&args[1], sizeof(args) - 4, "%s", self);
	cmd = getThreadCommandBuffer();
	cmd[0] = IPC_MakeHeader(3, 0, 2);
	cmd[1] = IPC_Desc_StaticBuffer(sizeof(args), 1);
	cmd[2] = (u32)args;
	ok = ok && R_SUCCEEDED(svcSendSyncRequest(port)) && R_SUCCEEDED(cmd[1]);
	svcCloseHandle(port);
	return ok;
}

static void restart(int s)
{
	const bool next = set_next_program();
	log_op("Restart requested");
	reply(s, next ? "OK restarting" : "OK closing, start it again by hand");
	restarting = true;
}

static bool file_crc(const char* path, u32* crc, u32* magic)
{
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	*crc = *magic = 0;
	bool first = true;
	size_t n;
	while ((n = fread(chunk, 1, CHUNK, f)) > 0)
	{
		if (first && n >= 4)
			memcpy(magic, chunk, 4);
		first = false;
		*crc = crc_add(*crc, chunk, n);
	}
	const bool ok = !ferror(f);
	fclose(f);
	return ok;
}

// Puts pica200-kats.part in the place of a file
static bool replace(const char* path)
{
	char part[330], old[330];
	path_of(part, sizeof(part), "pica200-kats.part");
	path_of(old, sizeof(old), "pica200-kats.old");
	remove(old);
	const bool had = rename(path, old) == 0;
	if (rename(part, path) != 0)
	{
		if (had)
			rename(old, path);
		return false;
	}
	remove(old);
	return true;
}

static void put_file(int s, const char* name, u32 size, u32 want)
{
	char path[330], part[330];
	path_of(path, sizeof(path), name);
	path_of(part, sizeof(part), "pica200-kats.part");
	if (size > MAX_FILE)
		return reply(s, "ERR the file is too large");
	// Written by the thread of io.c in large blocks while this one receives. No run uses it now
	io_begin();
	FILE* f = io_create(part);
	if (!f)
	{
		io_end();
		return reply(s, "ERR cannot write to the SD card");
	}
	transfer_begin(name, true, size);
	const char* error = NULL;
	u64 card, queue = 0;
	u32 reads = 0;
	const u64 begun = svcGetSystemTick();
	for (u32 left = size; left && !error;)
	{
		const u32 want_n = left > CHUNK ? CHUNK : left;
		u32 have = 0;
		while (have < want_n && !error)
		{
			const ssize_t n = recv_some(s, chunk + have, want_n - have, false);
			reads++;
			if (n <= 0)
				error = running ? "a run started" : "the connection was lost";
			else
				have += n;
			transfer.at = size - left + have;
		}
		const u64 t = svcGetSystemTick();
		if (!error && fwrite(chunk, 1, have, f) != have)
			error = "the SD card is full or cannot be written";
		queue += svcGetSystemTick() - t;
		left -= have;
	}
	const u64 all = svcGetSystemTick() - begun;
	const u64 t = svcGetSystemTick();
	fclose(f);
	io_end();
	card = queue + svcGetSystemTick() - t;
	if (io_failed() && !error)
		error = "the SD card is full or cannot be written";
	transfer_end(error);
	u32 crc = 0, magic = 0;
	if (!error && (!file_crc(part, &crc, &magic) || crc != want))
		error = "the file on the SD card is not the one sent";
	const bool is_self = self[0] && strcasecmp(path, self) == 0;
	const char* ext = strrchr(name, '.');
	if (!error && ext && strcmp(ext, ".3dsx") == 0 && magic != 0x58534433)
		error = "not a 3dsx";
	if (error)
	{
		remove(part);
		return reply(s, "ERR %s", error);
	}
	if (is_self)
	{
		// The main thread may be using the romfs
		swap = SWAP_ASKED;
		while (swap == SWAP_ASKED && !quit && !running)
			svcSleepThread(10000000);
		const bool done = swap == SWAP_DONE;
		swap = SWAP_NONE;
		if (done)
			return restart(s);
	}
	else if (replace(path))
	{
		want_reload = true;
		return reply(s, "OK network=%.0fms waited_for_card=%.0fms reads=%lu", (all - queue) * 1e3 / SYSCLOCK_ARM11,
		             card * 1e3 / SYSCLOCK_ARM11, (unsigned long)reads);
	}
	remove(part);
	reply(s, "ERR cannot replace the file, it may be open");
}

static void get_file(int s, const char* name)
{
	char path[330];
	path_of(path, sizeof(path), name);
	FILE* f = fopen(path, "rb");
	if (!f)
		return reply(s, "ERR no such file");
	fseek(f, 0, SEEK_END);
	const long size = ftell(f);
	fseek(f, 0, SEEK_SET);
	reply(s, "OK %ld", size);
	transfer_begin(name, false, size);
	size_t n;
	bool ok = true;
	while (ok && (n = fread(chunk, 1, CHUNK, f)) > 0)
		ok = send_all(s, chunk, n, false);
	fclose(f);
	transfer_end(ok ? NULL : "stopped");
}

static void list_files(int s)
{
	DIR* d = opendir(base);
	if (!d)
		return reply(s, "ERR cannot read the folder");
	reply(s, "OK");
	for (struct dirent* e; (e = readdir(d));)
	{
		char path[600];
		struct stat st;
		snprintf(path, sizeof(path), "%s/%s", base, e->d_name);
		if (name_ok(e->d_name) && stat(path, &st) == 0)
			reply(s, "%s %lu", e->d_name, (unsigned long)st.st_size);
	}
	closedir(d);
}

#define IS(text) (cmd == strlen(text) && strncmp(line, text, cmd) == 0)
static void serve_files(int s, const char* line, size_t cmd, int fields, const char* name, u32 size, u32 crc)
{
	if (running)
		return reply(s, "ERR busy with a run");
	if (IS("LIST"))
	{
		log_op("Files listed");
		return list_files(s);
	}
	if (fields < 1 || !name_ok(name))
		return reply(s, "ERR unknown command or file name");
	if (IS("GET"))
		return get_file(s, name);
	if (IS("PUT") && fields == 3)
		return put_file(s, name, size, crc);
	if (IS("DELETE"))
	{
		char path[330];
		path_of(path, sizeof(path), name);
		if (remove(path) != 0)
			return reply(s, "ERR cannot delete it");
		want_reload = true;
		log_op("Deleted %.40s", name);
		return reply(s, "OK");
	}
	reply(s, "ERR unknown command or file name");
}

static void serve(int s)
{
	char line[200], name[80] = "";
	early_at = early_n = 0;
	size_t n = 0;
	for (;;)
	{
		const ssize_t got = recv_some(s, early + n, sizeof(line) - 1 - n, true);
		if (got <= 0)
			return;
		const u8* end = memchr(early + n, '\n', got);
		n += got;
		if (end)
		{
			const size_t len = end - early;
			memcpy(line, early, len);
			line[len] = 0;
			// The start of the content of a file
			early_at = len + 1;
			early_n = n;
			break;
		}
		if (n == sizeof(line) - 1)
			return;
	}
	const bool in_run = running;
	unsigned long size = 0, crc = 0;
	const int fields = sscanf(line, "%*s %79s %lu %lx", name, &size, &crc);
	const size_t cmd = strcspn(line, " ");
	if (IS("STATUS"))
	{
		statuses++;
		char progress[200];
		runview_progress(progress, sizeof(progress));
		char build[] = __DATE__ "_" __TIME__;
		for (char* c = build; *c; c++)
			if (*c == ' ')
				*c = '_';
		reply(s, "OK state=%s build=%s tests=%d %s last=%s", in_run ? "run" : "menu", build,
		      kat_test_count, progress, run_summary());
		return;
	}
	if (IS("STOP"))
	{
		want_stop = in_run;
		log_op("Stop requested");
		return reply(s, in_run ? "OK" : "ERR no run");
	}
	if (in_run)
		return reply(s, "ERR busy with a run");
	if (IS("RUN"))
	{
		want_reload = want_run = true;
		log_op("Run requested");
		return reply(s, "OK");
	}
	if (IS("RESTART"))
		return restart(s);
	LightLock_Lock(&files);
	serve_files(s, line, cmd, fields, name, size, crc);
	LightLock_Unlock(&files);
}

#undef IS

static bool has_address(void)
{
	const u32 ip = gethostid();
	return ip != 0 && ip != 0xFFFFFFFF && ip != htonl(INADDR_LOOPBACK);
}

static void stop_listening(void)
{
	if (listener >= 0)
		close(listener);
	listener = -1;
}

static void start_listening(void)
{
	if (!soc_buffer)
	{
		soc_buffer = memalign(0x1000, SOC_SIZE);
		if (!soc_buffer || R_FAILED(socInit(soc_buffer, SOC_SIZE)))
		{
			free(soc_buffer);
			soc_buffer = NULL;
			return set_address("Network not available");
		}
	}
	if (!has_address())
		return set_address("Waiting for Wi-Fi");
	listener = socket(AF_INET, SOCK_STREAM, 0);
	if (listener < 0)
		return set_address("Network not available");
	const int on = 1, buffer = SOCKET_BUFFER;
	setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	setsockopt(listener, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer));
	struct sockaddr_in a = { 0 };
	a.sin_family = AF_INET;
	a.sin_port = htons(PORT);
	a.sin_addr.s_addr = gethostid();
	if (bind(listener, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(listener, 2) != 0 ||
	    fcntl(listener, F_SETFL, fcntl(listener, F_GETFL, 0) | O_NONBLOCK) < 0)
	{
		stop_listening();
		return set_address("Network not available");
	}
	char text[48];
	snprintf(text, sizeof(text), "Network %s port %d", inet_ntoa(a.sin_addr), PORT);
	set_address(text);
}

// Closing right after a short answer can reset the connection before the PC has it, so the PC closes first
static void finish(int s)
{
	shutdown(s, SHUT_WR);
	u8 rest[64];
	for (int ms = 0; ms < CLOSE_TIMEOUT_MS && !quit; ms += SLICE_MS)
	{
		struct pollfd p = { s, POLLIN, 0 };
		const int n = poll(&p, 1, SLICE_MS);
		if (n < 0 || (n > 0 && recv(s, rest, sizeof(rest), 0) <= 0))
			break;
	}
	close(s);
}

static void server(void* arg)
{
	(void)arg;
	while (!quit)
	{
		if (listener < 0)
			start_listening();
		if (listener < 0)
		{
			for (int ms = 0; ms < 1000 && !quit; ms += SLICE_MS)
				svcSleepThread(SLICE_MS * 1000000ll);
			continue;
		}
		struct pollfd p = { listener, POLLIN, 0 };
		const int n = poll(&p, 1, 2 * SLICE_MS);
		if (n == 0)
			continue;
		const int s = n > 0 ? accept(listener, NULL, NULL) : -1;
		if (s < 0)
		{
			if (n < 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
				stop_listening();
			svcSleepThread(SLICE_MS * 1000000ll);
			continue;
		}
		const int buffer = SOCKET_BUFFER;
		setsockopt(s, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer));
		setsockopt(s, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer));
		fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
		serve(s);
		// socExit drops what was not sent yet
		if (restarting)
			svcSleepThread(300000000);
		finish(s);
	}
	stop_listening();
	if (soc_buffer)
		socExit();
	free(soc_buffer);
	soc_buffer = NULL;
	set_address("");
}

void net_init(const char* base_dir, const char* path)
{
	LightLock_Init(&files);
	LightLock_Init(&view);
	snprintf(base, sizeof(base), "%s", base_dir);
	if (path && strncmp(path, "sdmc:/", 6) == 0)
		snprintf(self, sizeof(self), "%s", path);
}

void net_exit(void)
{
	if (!thread)
		return;
	// The PC still gets the answer to the command that restarts the tool
	if (restarting)
	{
		LightLock_Lock(&files);
		LightLock_Unlock(&files);
	}
	quit = true;
	threadJoin(thread, U64_MAX);
	threadFree(thread);
	thread = NULL;
	quit = false;
}

void net_update(void)
{
	if (swap == SWAP_ASKED)
	{
		// The romfs keeps the running 3dsx open
		romfsExit();
		if (replace(self))
		{
			restarting = true;
			swap = SWAP_DONE;
		}
		else
		{
			romfsInit();
			swap = SWAP_FAILED;
		}
	}
	if (!cfg.network)
		net_exit();
	else if (!thread && !restarting)
	{
		s32 prio = 0x30;
		svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
		bool n3ds = false;
		APT_CheckNew3DS(&n3ds);
		// Away from the core of the tests when there is another one
		thread = n3ds ? threadCreate(server, NULL, 0x4000, prio, 2, false) : NULL;
		if (!thread)
			thread = threadCreate(server, NULL, 0x4000, prio < 0x3F ? prio + 1 : prio, -2, false);
	}
}

void net_set_running(bool on)
{
	running = on;
	if (!on)
		return;
	want_stop = false;
	// Until a transfer has stopped
	LightLock_Lock(&files);
	LightLock_Unlock(&files);
}

static bool take(volatile bool* flag)
{
	const bool was = *flag;
	*flag = false;
	return was;
}

bool net_leave_menus(void)
{
	return want_reload || want_run || restarting;
}

bool net_take_reload(void)
{
	return take(&want_reload);
}

bool net_take_run(void)
{
	return take(&want_run);
}

bool net_take_stop(void)
{
	return take(&want_stop);
}

bool net_restarting(void)
{
	return restarting;
}

u32 net_view_version(void)
{
	return version + transfer.at;
}

void net_draw(int y)
{
	if (!cfg.network)
		return;
	LightLock_Lock(&view);
	ui_text(UI_TOP, 8, y, COL_TITLE, "%s", address[0] ? address : "Network starting");
	for (int i = 0; i < LOG_LINES; i++)
	{
		// The transfer in progress takes the last line
		const char* text = log_lines[transfer.name[0] ? i + 1 : i];
		if (i < LOG_LINES - 1 || !transfer.name[0])
			ui_text(UI_TOP, 8, y + 9 * (i + 1), COL_DIM, "%.48s", text);
	}
	if (transfer.name[0])
	{
		const double s = (double)(svcGetSystemTick() - transfer.start) / SYSCLOCK_ARM11;
		ui_text(UI_TOP, 8, y + 9 * LOG_LINES, COL_TEXT, "%s %.18s %lu/%lu KB, %.0f KB/s", transfer.in ? "Receiving" : "Sending",
		        transfer.name, (unsigned long)(transfer.at / 1024), (unsigned long)(transfer.size / 1024),
		        transfer.at / 1024.0 / (s > 0.1 ? s : 0.1));
	}
	ui_text(UI_TOP, 8, y + 9 * (LOG_LINES + 1), COL_DIM, "In %lu KB, out %lu KB, %lu status requests",
	        (unsigned long)(received / 1024), (unsigned long)(sent / 1024), (unsigned long)statuses);
	LightLock_Unlock(&view);
}
