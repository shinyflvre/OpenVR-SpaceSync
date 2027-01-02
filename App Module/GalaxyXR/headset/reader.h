/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef SS_READER_H
#define SS_READER_H
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "ss_link.h"
#include "ss_spots.h"

enum { RD_LOG = 200, RD_RUN = 201 };
enum { RD_MISSING = 2, RD_HELD = 5, RD_STALL = 6, RD_CHECK = 7 };
typedef struct { uint16_t fps_x10[4], hold_max_us, dropped; } rd_run;
#define RD_SIDE 640
#define RD_FRESH 4

typedef struct { uint64_t stamp; uint32_t exposure; int have[2]; uint8_t image[2][RD_SIDE * RD_SIDE]; } rd_frame;
typedef struct {
	const char *name;
	int first, write;
	void *device;
	rd_frame *frames;
	atomic_int slot, shown;
	sem_t ready;
	_Atomic int64_t held, alive;
	atomic_int count[2];
} rd_pair;

static rd_pair rd_pairs[2] = { { .name = "ctrl-tracking", .first = 3 }, { .name = "tracking", .first = 1 } };
static int rd_out;
static atomic_int rd_quit, rd_hold, rd_dropped;

static int64_t ss_boot(void) { struct timespec t; clock_gettime(CLOCK_BOOTTIME, &t); return t.tv_sec * 1000000000ll + t.tv_nsec; }
static void rd_stop_signal(int s) { (void)s; rd_quit = 1; }
static void rd_crash(int s) { (void)s; _exit(9); }

static void rd_send(uint16_t type, const void *a, size_t na, const void *b, size_t nb)
{
	uint8_t m[sizeof(ssl_head) + sizeof(ssl_spots) + SSL_MAX_SPOTS * sizeof(ssl_spot) + 256];
	ssl_head h = { type, 0 };
	if (sizeof h + na + nb > sizeof m) return;
	memcpy(m, &h, sizeof h);
	memcpy(m + sizeof h, a, na);
	if (nb) memcpy(m + sizeof h + na, b, nb);
	if (send(rd_out, m, sizeof h + na + nb, MSG_DONTWAIT | MSG_NOSIGNAL) < 0 && type == SSL_SPOTS) rd_dropped++;
}

static void rd_say(const char *format, ...)
{
	char text[240];
	va_list a;
	va_start(a, format);
	int n = vsnprintf(text, sizeof text, format, a);
	va_end(a);
	rd_send(RD_LOG, text, n < (int)sizeof text ? n : (int)sizeof text - 1, NULL, 0);
}

static void rd_publish(rd_pair *p)
{
	int old = atomic_exchange(&p->slot, p->write | RD_FRESH);
	p->write = old & 3;
	if (old & RD_FRESH) rd_dropped++;
	else sem_post(&p->ready);
}

static void *rd_analyse(void *arg)
{
	rd_pair *p = arg;
	static const ss_cfg brief = { 60, 250, 400, 2, 32 }, full = { 250, 250, 400, 2, 64 };
	ss_work *work = malloc(sizeof *work);
	int mine = 2;
	if (!work) _exit(RD_MISSING);
	while (!rd_quit) {
		if (sem_wait(&p->ready)) continue;
		int old = atomic_exchange(&p->slot, mine);
		mine = old & 3;
		if (!(old & RD_FRESH)) continue;
		rd_frame *f = &p->frames[mine];
		for (int k = 0; k < 2; k++) {
			if (!f->have[k]) continue;
			ss_spot spot[SS_MAX_SPOTS];
			ssl_spot out[SSL_MAX_SPOTS];
			int n = ss_find(f->image[k], RD_SIDE, RD_SIDE, RD_SIDE, f->exposure < 1000000 ? &brief : &full, work, spot, SS_MAX_SPOTS);
			for (int i = 0; i < n; i++) out[i] = (ssl_spot){ spot[i].x, spot[i].y, spot[i].flux, spot[i].area, spot[i].sat, spot[i].peak, spot[i].back, spot[i].flags, 0 };
			ssl_spots h = { (uint8_t)(p->first + k), (uint8_t)n, (uint16_t)work->overflow, (uint32_t)++p->count[k], f->exposure, (int64_t)f->stamp };
			rd_send(SSL_SPOTS, &h, sizeof h, out, n * sizeof *out);
		}
	}
	free(work);
	return NULL;
}

static atomic_int rd_short;
static void (*rd_pattern)(void);

static int rd_guard(int64_t begin)
{
	int64_t second = begin, briefAt = begin, asked = 0;
	int brief = rd_short;
	int last[4] = { 0 };
	while (!rd_quit) {
		usleep(5000);
		int64_t now = ss_boot();
		for (int i = 0; i < 2; i++) {
			int64_t h = rd_pairs[i].held;
			if (h && now - h > 20000000ll) _exit(RD_HELD);
			if (now - rd_pairs[i].alive > 2000000000ll) { rd_say("no frames from %s", rd_pairs[i].name); return RD_STALL; }
		}
		if (rd_short != brief) { brief = rd_short; briefAt = now; }
		else if (now - briefAt > 300000000ll && now - asked > 1000000000ll) { asked = now; if (rd_pattern) rd_pattern(); }
		if (now - second >= 1000000000ll) {
			rd_run r = { .hold_max_us = (uint16_t)(rd_hold > 65535 ? 65535 : rd_hold), .dropped = (uint16_t)rd_dropped };
			for (int i = 0; i < 4; i++) {
				rd_pair *p = &rd_pairs[i < 2];
				int c = p->count[i & 1];
				r.fps_x10[i] = (uint16_t)((c - last[i]) * 10000000000ll / (now - second));
				last[i] = c;
			}
			rd_send(RD_RUN, &r, sizeof r, NULL, 0);
			second = now;
		}
	}
	return 0;
}

static void rd_signals(int out)
{
	rd_out = out;
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, rd_stop_signal);
	signal(SIGINT, rd_stop_signal);
	signal(SIGHUP, rd_stop_signal);
	int crash[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE };
	for (int i = 0; i < 5; i++) signal(crash[i], rd_crash);
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	if (getppid() == 1) _exit(0);
}

static void rd_prepare(int out)
{
	rd_signals(out);
	for (int i = 0; i < 2; i++) {
		rd_pairs[i].frames = mmap(NULL, 3 * sizeof(rd_frame), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (rd_pairs[i].frames == MAP_FAILED) _exit(RD_MISSING);
		memset(rd_pairs[i].frames, 0, 3 * sizeof(rd_frame));
		mlock(rd_pairs[i].frames, 3 * sizeof(rd_frame));
		rd_pairs[i].slot = 1;
		sem_init(&rd_pairs[i].ready, 0, 0);
	}
}

#ifdef __ANDROID__
#include <android/hardware_buffer.h>
#include <dlfcn.h>
#include <sys/uio.h>

typedef struct { const char *name, *value; } qvr_param;
typedef struct { int32_t version, pad; void **ops; } qvr_instance;
static int (*qvr_start)(void *), (*qvr_stop)(void *), (*qvr_set)(void *, const char *, const char *), (*qvr_current)(void *, int *);
static int (*qvr_get)(void *, int *, int, int, void *), (*qvr_buffers)(void *, void *, uint32_t *, void **), (*qvr_release)(void *, int);
static int (*qvr_number)(void *, const char *, int, unsigned char, const char *);

static int rd_peek(const void *address, void *to, size_t size)
{
	struct iovec a = { to, size }, b = { (void *)address, size };
	return process_vm_readv(getpid(), &a, 1, &b, 1, 0) == (ssize_t)size;
}

static void *rd_symbol(void *lib, const char *name)
{
	void *p = dlsym(lib, name);
	if (!p) { rd_say("missing %s", name); _exit(RD_MISSING); }
	return p;
}

static void *rd_camera(void *arg)
{
	rd_pair *p = arg;
	uint8_t record[4096];
	int number = -1, seen = 0;
	uint64_t before = 0;
	int64_t shift = 0;
	setpriority(PRIO_PROCESS, 0, -10);
	while (!rd_quit) {
		if (number < 0 && (qvr_current(p->device, &number) || number < 0)) { number = -1; usleep(20000); continue; }
		if (seen < 10) memset(record + 3072, 0xA5, 1024);
		if (qvr_get(p->device, &number, 0, 1, record)) { number = -1; usleep(2000); continue; }
		int64_t got = ss_boot();
		p->held = got;
		p->alive = got;
		rd_frame *f = &p->frames[p->write];
		uint32_t entries = 0;
		void *list = NULL;
		int shape = 1;
		uint64_t first = 0;
		memcpy(&f->stamp, record + 8, 8);
		memcpy(&f->exposure, record + 16, 4);
		f->have[0] = f->have[1] = 0;
		if (!qvr_buffers(p->device, record, &entries, &list) && list) for (int k = 0; k < 2; k++) {
			AHardwareBuffer *b = NULL;
			AHardwareBuffer_Desc d;
			uint64_t table = 0;
			void *data = NULL;
			if (!rd_peek((uint8_t *)list + 16 * k, &b, 8) || !b || !rd_peek(b, &table, 8) || !table) break;
			if (!k) first = table;
			else if (table != first) break;
			AHardwareBuffer_describe(b, &d);
			if (d.width != RD_SIDE || d.height != RD_SIDE || d.stride != RD_SIDE) { shape = 0; continue; }
			if (AHardwareBuffer_lock(b, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &data) || !data) continue;
			memcpy(f->image[k], data, RD_SIDE * RD_SIDE);
			f->have[k] = 1;
			AHardwareBuffer_unlock(b, NULL);
		}
		qvr_release(p->device, number);
		int hold = (int)((ss_boot() - got) / 1000);
		p->held = 0;
		if (hold > rd_hold) rd_hold = hold;
		number++;
		if (seen < 10) {
			struct timespec t;
			clock_gettime(CLOCK_MONOTONIC, &t);
			int64_t mono = t.tv_sec * 1000000000ll + t.tv_nsec, age = got - (int64_t)f->stamp;
			if (age < 0 || age > 1000000000ll) { shift = ss_boot() - mono; age -= shift; }
			for (int i = 3072; i < 4096; i++) shape &= record[i] == 0xA5;
			if (!shape || age < 0 || age > 1000000000ll || f->stamp <= before || f->exposure < 50000 || f->exposure > 20000000) {
				rd_say("%s frame check failed: shape %d age %lld ms exposure %u us", p->name, shape, (long long)(age / 1000000), f->exposure / 1000);
				_exit(RD_CHECK);
			}
			if (!seen) rd_say("%s runs, clock shift %lld ms", p->name, (long long)(shift / 1000000));
			before = f->stamp;
			seen++;
			continue;
		}
		if (f->exposure < 1000000) rd_short++;
		f->stamp += shift;
		p->shown = 1;
		rd_publish(p);
	}
	return NULL;
}

static int rd_ours;

static void rd_brief_on(void)
{
	unsigned char on = 1;
	int r = qvr_number(rd_pairs[0].device, "qvrcamdevice_enable_frame_pattern", 0, 1, (const char *)&on);
	rd_say("short frames switched on%s (%d)", rd_ours ? " again" : "", r);
	rd_ours = 1;
}

static void rd_main(int out)
{
	rd_prepare(out);
	void *lib = dlopen("/vendor/lib64/libqvrcamera_client.qti.so", RTLD_NOW);
	if (!lib) { rd_say("%s", dlerror()); _exit(RD_MISSING); }
	qvr_instance *(*instance)(void) = rd_symbol(lib, "getQvrCameraClientInstance");
	void *(*attach)(void *, const char *, qvr_param *, int) = rd_symbol(lib, "_ZN19QVRCameraClientImpl22AttachCameraWithParamsEPKcP17_qvr_plugin_parami");
	qvr_start = rd_symbol(lib, "_ZN21QVRCameraDeviceClient5StartEv");
	qvr_stop = rd_symbol(lib, "_ZN21QVRCameraDeviceClient4StopEv");
	qvr_set = rd_symbol(lib, "_ZN21QVRCameraDeviceClient8SetParamEPKcS1_");
	qvr_number = rd_symbol(lib, "_ZN21QVRCameraDeviceClient11SetParamNumEPKc24QVRCAMERA_PARAM_NUM_TYPEhS1_");
	qvr_current = rd_symbol(lib, "_ZN21QVRCameraDeviceClient21GetCurrentFrameNumberEPi");
	qvr_get = rd_symbol(lib, "_ZN21QVRCameraDeviceClient8GetFrameEPi20QVRCAMERA_BLOCK_MODE19QVRCAMERA_DROP_MODEP17qvrcamera_frame_t");
	qvr_buffers = rd_symbol(lib, "_ZN21QVRCameraDeviceClient21FrameToHardwareBufferEP17qvrcamera_frame_tPjPP21_qvrcamera_hwbuffer_t");
	qvr_release = rd_symbol(lib, "_ZN21QVRCameraDeviceClient12ReleaseFrameEi");
	qvr_instance *in = instance();
	void *client = in && in->ops ? ((void *(*)(void))in->ops[0])() : NULL;
	if (!client) { rd_say("no camera service"); _exit(RD_MISSING); }
	qvr_param quiet = { "qvrcamdevice_get_frame_img_disable", "true" };
	pthread_t t;
	int result = 0;
	for (int i = 0; i < 2 && !rd_quit; i++) {
		rd_pair *p = &rd_pairs[i];
		void *device = attach(client, p->name, &quiet, 1);
		int r = device ? qvr_start(device) : -1;
		if (r) { rd_say("%s could not start (%d)", p->name, r); result = RD_MISSING; break; }
		p->device = device;
		qvr_set(device, quiet.name, quiet.value);
		pthread_create(&t, NULL, rd_analyse, p);
		pthread_create(&t, NULL, rd_camera, p);
		if (!i) for (int64_t begin = ss_boot(); !rd_quit && !p->shown && ss_boot() - begin < 3000000000ll;) {
			int64_t h = p->held;
			if (h && ss_boot() - h > 20000000ll) _exit(RD_HELD);
			usleep(5000);
		}
	}
	int64_t begin = ss_boot();
	rd_pairs[0].alive = rd_pairs[1].alive = begin;
	while (!result && !rd_quit && !rd_short && ss_boot() - begin < 700000000ll) {
		for (int i = 0; i < 2; i++) { int64_t h = rd_pairs[i].held; if (h && ss_boot() - h > 20000000ll) _exit(RD_HELD); }
		usleep(5000);
	}
	if (!result && !rd_quit && !rd_short) rd_brief_on();
	rd_pattern = rd_brief_on;
	if (!result) result = rd_guard(ss_boot());
	rd_quit = 1;
	if (rd_ours) { unsigned char off = 0; qvr_number(rd_pairs[0].device, "qvrcamdevice_enable_frame_pattern", 0, 1, (const char *)&off); }
	signal(SIGALRM, rd_crash);
	alarm(3);
	for (int64_t end = ss_boot() + 100000000ll; (rd_pairs[0].held || rd_pairs[1].held) && ss_boot() < end;) usleep(1000);
	for (int i = 1; i >= 0; i--) if (rd_pairs[i].device) qvr_stop(rd_pairs[i].device);
	_exit(result);
}
#else
static atomic_int rd_fake_pattern = 1;
static void rd_fake_on(void) { rd_fake_pattern = 1; rd_say("short frames switched on again (fake)"); }

static void *rd_camera(void *arg)
{
	rd_pair *p = arg;
	int64_t next = ss_boot();
	for (int n = 0; !rd_quit; n++) {
		next += 16666667;
		while (ss_boot() < next) usleep(500);
		p->alive = p->held = ss_boot();
		rd_frame *f = &p->frames[p->write];
		f->stamp = (uint64_t)(next - 9000000);
		if (getenv("SS_FAKE_PATTERN") && n % 300 == 299) rd_fake_pattern = 0;
		f->exposure = n & 1 && rd_fake_pattern ? 144000 : 7600000;
		if (f->exposure < 1000000) rd_short++;
		for (int k = 0; k < 2; k++) {
			memset(f->image[k], 12, sizeof f->image[k]);
			int cx = 100 + (n * 2 + 97 * k) % 440, cy = 200 + 60 * p->first, r = n & 1 ? 1 : 1 + n % 7;
			for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) f->image[k][(cy + y) * RD_SIDE + cx + x] = 255;
			f->have[k] = 1;
		}
		p->held = 0;
		rd_publish(p);
		if (getenv("SS_FAKE_STALL") && n == 180) while (!rd_quit) usleep(10000);
	}
	return NULL;
}

static void rd_main(int out)
{
	rd_prepare(out);
	pthread_t t;
	for (int i = 0; i < 2; i++) {
		rd_pairs[i].alive = ss_boot();
		pthread_create(&t, NULL, rd_analyse, &rd_pairs[i]);
		pthread_create(&t, NULL, rd_camera, &rd_pairs[i]);
	}
	rd_pattern = rd_fake_on;
	_exit(rd_guard(ss_boot()));
}
#endif
#endif
