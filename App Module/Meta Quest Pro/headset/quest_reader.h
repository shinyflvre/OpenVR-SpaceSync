/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef SS_QUEST_READER_H
#define SS_QUEST_READER_H
/*
 * Quest Pro. All four tracking cameras run in a fixed cycle of three pictures, long, short, long, with the longest pause
 * before the first one. Only the short one is useful here: the laser of a base station is a small dot in it. The kernel
 * tells the exact time a picture started through its camera trace events, the pictures themselves come from quest_buffers.h.
 *
 * Meta's short picture takes 5 ms, too long to tell when a laser passed. So the controller that times the cameras gets the
 * same command Meta's service sends, with a shorter exposure and more gain. The service repeats its own values once per
 * cycle, so ours are repeated more often. Without them everything is back after one cycle.
 *
 * The cameras come in two pairs, the side ones and the front ones. The front ones see the lasers about ten times weaker, so
 * they get ten times the gain. With that much gain the side ones would see a base station 2.0 glow all the time, also when
 * its laser points somewhere else. Only the 1.0 ones need it. If the front cameras do not work, the side ones still do.
 */
#include "quest_buffers.h"
#include "reader.h"

#define RQ_CAMERAS 4
#define RQ_GROUPS 2
#define RQ_RING 32
#define RQ_STARTS 256
#define RQ_STREAMS 8
#define RQ_TRACE "/sys/kernel/tracing/instances/spacesync"
#define RQ_CONTROLLER "/dev/syncboss0"
#define RQ_EXPOSURE_US 500
#define RQ_EXPOSURE (RQ_EXPOSURE_US * 1000)
#define RQ_ORDER_EVERY 25000000
/* a picture is taken around the same middle, so one that is 4.5 ms shorter ends 2.25 ms earlier */
#define RQ_SHORTER 1500000
/* until the pairs are told apart the front ones get this, they end 0.5 ms later then */
#define RQ_APART_US 1500
#define RQ_APART 500000
/* cycles that have to look the same to know how the cameras run */
#define RQ_CYCLES 6
/* A picture is there 10.5 to 14 ms after its start, and the next start is at least 13.7 ms later. Outside of this it is not
 * the picture that belongs to the start */
#define RQ_SOONEST 7000000
#define RQ_LATEST 30000000
#define RQ_GAIN_FAINT 240

/* starts of one camera stream in the time of the hardware counter */
typedef struct { uint64_t id; int64_t at[RQ_STARTS], heard, usual; uint32_t count; } rq_stream;
typedef struct {
	const uint8_t *map[RQ_RING];
	uint32_t seen[RQ_RING], fresh;
	int next, waiting, lost, trust, shorts;
	int64_t since;
	uint32_t pictures, told, offset, sent;
	double dark, bright;
	int64_t gap, soonest, latest;
	int late, odd;
} rq_ring;
/* mask is the first camera of the pair in the commands, dim the least brightness of a spot */
typedef struct { uint32_t mask; uint16_t gain; int dim, w, h, total, ring, off; rq_stream *clock; int64_t ready; } rq_group;

static rq_stream rq_streams[RQ_STREAMS];
static rq_ring rq_rings[RQ_CAMERAS];
static rq_group rq_groups[RQ_GROUPS] = { { .mask = 4, .gain = 16, .dim = 60, .w = 640, .h = 480 }, { .mask = 1, .gain = 240, .dim = 45, .w = 1280, .h = 1024 } };
static int rq_groupCount = 1;
static int64_t rq_alive;
static int rq_longest;
/* shared with the program that started the reader, set when the PC has base stations 1.0 */
static atomic_int *rq_faint;

static int rq_put(const char *name, const char *value)
{
	char path[200];
	snprintf(path, sizeof path, RQ_TRACE "/%s", name);
	int f = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (f < 0) return 0;
	int ok = write(f, value, strlen(value)) == (ssize_t)strlen(value);
	close(f);
	return ok;
}

static void rq_trace_off(void)
{
	if (access(RQ_TRACE, F_OK)) return;
	rq_put("tracing_on", "0");
	rq_put("events/enable", "0");
	rmdir(RQ_TRACE);
}

/* our own trace instance, so nothing else that traces is disturbed */
static int rq_trace_on(void)
{
	rq_trace_off();
	if (mkdir(RQ_TRACE, 0700) && errno != EEXIST) return -1;
	rq_put("trace", "\n");
	rq_put("buffer_size_kb", "128");
	if (!rq_put("events/camera/cam_isp_activated_irq/filter", "event==1") || !rq_put("events/camera/cam_isp_activated_irq/enable", "1") || !rq_put("tracing_on", "1")) return -1;
	return open(RQ_TRACE "/trace_pipe", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

/* boot time minus hardware counter */
static int64_t rq_counter_shift(void)
{
#ifdef __aarch64__
	uint64_t now, rate;
	int64_t best = INT64_MAX, shift = 0;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(rate));
	for (int i = 0; i < 5; i++) {
		int64_t a = ss_boot();
		__asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(now));
		int64_t b = ss_boot();
		if (b - a < best) { best = b - a; shift = a + (b - a) / 2 - (int64_t)((__uint128_t)now * 1000000000u / rate); }
	}
	return shift;
#else
	return 0;
#endif
}

static void rq_line(const char *line, int64_t now)
{
	const char *c = strstr(line, "ctx="), *t = strstr(line, "ts="), *e = strstr(line, "event=");
	if (!c || !t || !e || atoi(e + 6) != 1) return;
	uint64_t id = strtoull(c + 4, NULL, 16);
	int64_t at = strtoll(t + 3, NULL, 10);
	rq_stream *s = NULL, *old = &rq_streams[0];
	for (int i = 0; i < RQ_STREAMS; i++) {
		if (rq_streams[i].count && rq_streams[i].id == id) s = &rq_streams[i];
		if (rq_streams[i].heard < old->heard) old = &rq_streams[i];
	}
	if (at <= 0) return;
	if (!s) { s = old; memset(s, 0, sizeof *s); s->id = id; }
	if (s->count && at <= s->at[(s->count - 1) % RQ_STARTS]) return;
	s->at[s->count++ % RQ_STARTS] = at;
	s->heard = now;
}

static void rq_listen(int trace)
{
	static char text[16384];
	static size_t have;
	ssize_t n;
	while ((n = read(trace, text + have, sizeof text - 1 - have)) > 0) {
		have += n;
		text[have] = 0;
		char *line = text, *end;
		int64_t now = ss_boot();
		while ((end = strchr(line, '\n'))) { *end = 0; rq_line(line, now); line = end + 1; }
		have = text + have - line;
		memmove(text, line, have);
		if (have == sizeof text - 1) have = 0;
	}
}

static int64_t rq_start(const rq_stream *s, uint32_t i) { return s->at[i % RQ_STARTS]; }

/* the short picture is the second one after the long pause */
static int rq_is_short(const rq_stream *s, uint32_t i)
{
	if (i < 2 || i >= s->count || s->count - i > RQ_STARTS - 3) return 0;
	int64_t gap = rq_start(s, i) - rq_start(s, i - 1), pause = rq_start(s, i - 1) - rq_start(s, i - 2);
	return gap * 4 < pause * 3 && pause < 50000000 && gap > 8000000;
}

/* the command of the camera service that sets exposure and gain, for the short picture of both cameras of a pair */
static int rq_order(int f, const rq_group *g, int exposure_us)
{
	uint8_t text[4 + 2 * 105] = { 3, 0, 1 + 2 * 105, 0xa1 };
	for (int i = 0; i < 2; i++) {
		uint8_t *r = text + 4 + 105 * i;
		const uint32_t camera = g->mask << i, picture = 17;
		const uint16_t exposure = (uint16_t)exposure_us, gain = rq_faint && *rq_faint ? RQ_GAIN_FAINT : g->gain, mode = 1;
		memcpy(r, &camera, 4);
		memcpy(r + 4, &picture, 4);
		memcpy(r + 8, &exposure, 2);
		memcpy(r + 10, &gain, 2);
		memcpy(r + 20, &mode, 2);
	}
	return write(f, text, sizeof text) == sizeof text;
}

/* time from the long picture to the short one after it in the last cycles, 0 if this is no tracking camera or it changed */
static int64_t rq_gap(const rq_stream *s)
{
	int64_t sum = 0, least = INT64_MAX, most = 0;
	int shorts = 0;
	if (s->count < 3 * RQ_CYCLES + 3 || ss_boot() - s->heard > 200000000) return 0;
	for (uint32_t i = s->count - 3 * RQ_CYCLES; i < s->count; i++) {
		if (!rq_is_short(s, i)) continue;
		int64_t gap = rq_start(s, i) - rq_start(s, i - 1);
		sum += gap;
		if (gap < least) least = gap;
		if (gap > most) most = gap;
		shorts++;
	}
	return shorts != RQ_CYCLES || most - least > 100000 ? 0 : sum / shorts;
}

/* remembers how the cameras run without our exposure */
static int rq_usual(void)
{
	int known = 0;
	for (int k = 0; k < RQ_STREAMS; k++) known += (rq_streams[k].usual = rq_gap(&rq_streams[k])) != 0;
	return known >= 2 * rq_groupCount;
}

/* The streams that got the shorter exposure are ours. The side cameras got the shortest, so they end the earliest, and the
 * front ones end a bit later. The two cameras of a pair run in step, so either is the clock for both */
static rq_stream *rq_choose(int group)
{
	int64_t earlier[RQ_STREAMS], most = 0;
	rq_stream *best = NULL;
	int fit = 0;
	for (int k = 0; k < RQ_STREAMS; k++) {
		int64_t gap = rq_streams[k].usual ? rq_gap(&rq_streams[k]) : 0;
		earlier[k] = gap ? rq_streams[k].usual - gap : 0;
		if (earlier[k] > most) most = earlier[k];
	}
	if (most < RQ_SHORTER) return NULL;
	for (int k = 0; k < RQ_STREAMS; k++) {
		int64_t behind = most - earlier[k] - (group ? RQ_APART : 0);
		if (!earlier[k] || llabs(behind) > RQ_APART / 4) continue;
		best = &rq_streams[k];
		fit++;
	}
	return fit == 2 ? best : NULL;
}

static uint32_t rq_print(const uint8_t *p, int n)
{
	uint32_t h = 2166136261u;
	for (int i = n / 122; i < n; i += n / 61) { h ^= p[i]; h *= 16777619u; }
	return h;
}

static double rq_mean(const uint8_t *p, int n)
{
	uint32_t sum = 0, c = 0;
	for (int i = 37, step = n / 4096 | 1; i < n; i += step, c++) sum += p[i];
	return (double)sum / c;
}

static void rq_picture(int camera, rq_ring *r, int slot, int64_t found, int64_t shift, ss_work *work, uint8_t *copy)
{
	const rq_group *g = &rq_groups[camera / 2];
	const rq_stream *s = g->clock;
	const int size = g->w * g->h;
	uint32_t last = s->count;
	/* Pictures and starts count up together. One late look must not shift them against each other, so the usual difference of
	 * the two counters decides. When a picture was missed it is wrong from then on, so it has to be given up quickly */
	while (last && s->count - last < 8 && rq_start(s, last - 1) + shift > found - RQ_SOONEST) last--;
	if (!last || s->count - last >= 8) return;
	uint32_t offset = last - 1 - r->pictures;
	if (r->trust && offset == r->offset) r->trust += r->trust < 40;
	else if (r->trust > 1) r->trust /= 2;
	else { r->offset = offset; r->trust = 1; }
	if (r->trust < 5) return;
	uint32_t index = r->pictures + r->offset;
	if (!rq_is_short(s, index)) { if (!(index % 8)) r->bright += (rq_mean(r->map[slot], size) - r->bright) / 4; return; }
	/* now and then the exposure of the service wins, the picture ends later then */
	int64_t gap = rq_start(s, index) - rq_start(s, index - 1);
	if (!r->gap) r->gap = rq_gap(s);
	if (!r->gap || found < g->ready) return;
	if (gap - r->gap > RQ_SHORTER / 2) { r->late++; return; }
	r->gap += (gap - r->gap) / 16;
	int64_t start = rq_start(s, index) + shift;
	if (found - start < RQ_SOONEST || found - start > RQ_LATEST) { r->odd++; return; }
	if (!r->shorts || found - start < r->soonest) r->soonest = found - start;
	if (found - start > r->latest) r->latest = found - start;

	int64_t began = ss_boot();
	memcpy(copy, r->map[slot], size);
	double mean = rq_mean(copy, size);
	r->dark += (mean - r->dark) / 16;
	ss_spot spot[SS_MAX_SPOTS];
	ssl_spot out[SSL_MAX_SPOTS];
	int low = (int)(mean * 4), n = 0;
	ss_cfg cfg = { low < g->dim ? g->dim : low > 235 ? 235 : low, 250, 400, 2, 32 };
	/* with more lights than fit, the brightest are the ones to keep */
	for (int i = 0; i < 4; i++) {
		n = ss_find(copy, g->w, g->h, g->w, &cfg, work, spot, SS_MAX_SPOTS);
		if (!work->overflow || cfg.t_low >= 235) break;
		cfg.t_low = cfg.t_low * 3 / 2 > 235 ? 235 : cfg.t_low * 3 / 2;
	}
	for (int i = 0; i < n; i++) out[i] = (ssl_spot){ spot[i].x, spot[i].y, spot[i].flux, spot[i].area, spot[i].sat, spot[i].peak, spot[i].back, spot[i].flags, 0 };
	/* the sensor reports a start when it begins to send the picture, that is the end of the exposure */
	ssl_spots h = { (uint8_t)(camera + 1), (uint8_t)n, (uint16_t)work->overflow, ++r->sent, RQ_EXPOSURE, start - RQ_EXPOSURE };
	rd_send(SSL_SPOTS, &h, sizeof h, out, n * sizeof *out);
	r->shorts++;
	int took = (int)((ss_boot() - began) / 1000);
	if (took > rq_longest) rq_longest = took;
}

/* what is in the buffers now is old, the next change tells where the camera is */
static void rq_resync(int camera)
{
	const rq_group *g = &rq_groups[camera / 2];
	rq_ring *r = &rq_rings[camera];
	for (int i = 0; i < g->ring; i++) r->seen[i] = rq_print(r->map[i], g->w * g->h);
	r->lost = 1;
	r->waiting = r->trust = 0;
}

static void rq_look(int camera, int64_t shift, ss_work *work, uint8_t *copy)
{
	const rq_group *g = &rq_groups[camera / 2];
	rq_ring *r = &rq_rings[camera];
	/* the camera fills its buffers in turn, so only the next one has to be watched */
	for (int step = 0; step < (r->lost ? g->ring : 1); step++) {
		int slot = (r->next + step) % g->ring;
		uint32_t print = rq_print(r->map[slot], g->w * g->h);
		if (print == r->seen[slot]) continue;
		int64_t now = ss_boot();
		if (!r->waiting || print != r->fresh) {
			/* new, but maybe still being written. It counts once it looks the same twice */
			if (!r->waiting) r->since = now;
			r->waiting = 1;
			r->fresh = print;
			r->next = slot;
			r->lost = 0;
			return;
		}
		r->seen[slot] = print;
		r->waiting = 0;
		r->next = (slot + 1) % g->ring;
		rq_alive = now;
		if (g->clock) rq_picture(camera, r, slot, r->since, shift, work, copy);
		r->pictures++;
		return;
	}
}

static long rq_whole(const rq_group *g) { return (g->w * g->h + 4095) & ~4095l; }

/* the buffers of all pairs behind each other, 0 if the side cameras do not fit */
static int rq_list(pid_t service, qb_buffer *list)
{
	int all = 0;
	for (int k = 0; k < rq_groupCount; k++) {
		rq_group *g = &rq_groups[k];
		int n = qb_list(service, rq_whole(g), list + all, QB_MAX - all);
		if (n >= 6 && !(n % 2) && n / 2 <= RQ_RING) { g->total = n; g->ring = n / 2; all += n; continue; }
		rd_say("%d buffers of the %s cameras do not fit", n, k ? "front" : "side");
		rq_groupCount = k;
	}
	return all;
}

static void rq_tell(int first)
{
	const rq_ring *a = &rq_rings[first], *b = a + 1;
	rd_say("%s cameras: short pictures %d and %d, brightness %.0f of %.0f and %.0f of %.0f, %d too long, %d without a time, there after %.1f to %.1f ms", first ? "front" : "side",
		a->shorts, b->shorts, a->dark, a->bright, b->dark, b->bright, a->late + b->late, a->odd + b->odd, fmin(a->soonest, b->soonest) / 1e6, fmax(a->latest, b->latest) / 1e6);
}

static void rq_main(int out)
{
	qb_buffer list[QB_MAX], check[QB_MAX];
	char why[160] = "";
	rd_signals(out);

	pid_t service = qb_service();
	if (!service) { rd_say("no sensors service"); _exit(RD_MISSING); }
	int total = rq_list(service, list), cameras = 2 * rq_groupCount, biggest = 0;
	if (!total) _exit(RD_CHECK);
	for (int k = 0; k < rq_groupCount; k++) if (rq_groups[k].w * rq_groups[k].h > biggest) biggest = rq_groups[k].w * rq_groups[k].h;
	ss_work *work = malloc(sizeof *work);
	uint8_t *copy = malloc(biggest);
	if (!work || !copy) _exit(RD_MISSING);
	setpriority(PRIO_PROCESS, 0, -10);
	memcpy(check, list, sizeof check);
	/* never leave the service while its thread is borrowed */
	sigset_t all, before;
	sigfillset(&all);
	sigprocmask(SIG_BLOCK, &all, &before);
	int64_t began = ss_boot();
	int taken = qb_take(service, list, total, why, sizeof why);
	int64_t took = ss_boot() - began;
	sigprocmask(SIG_SETMASK, &before, NULL);
	if (taken) { rd_say("camera buffers: %s", why); _exit(RD_MISSING); }
	for (int k = 0, at = 0; k < rq_groupCount; k++) for (int i = 0; i < rq_groups[k].total; i++, at++) {
		void *map = mmap(NULL, rq_whole(&rq_groups[k]), PROT_READ, MAP_SHARED, list[at].fd, 0);
		if (map == MAP_FAILED) { rd_say("camera buffer %d: %s", at, strerror(errno)); _exit(RD_MISSING); }
		close(list[at].fd);
		rq_rings[2 * k + i / rq_groups[k].ring].map[i % rq_groups[k].ring] = map;
	}
	for (int i = 0; i < cameras; i++) rq_resync(i);
	rd_say("%d camera buffers mapped in %lld ms", total, (long long)(took / 1000000));

	int trace = rq_trace_on(), result = 0, told = 0;
	if (trace < 0) { rd_say("no camera times: %s", strerror(errno)); rq_trace_off(); _exit(RD_CHECK); }
	int control = -1, refused = 0;
	int64_t ordered = 0, ordering = 0, begin = ss_boot(), second = begin, checked = begin, looked = begin, shift = rq_counter_shift();
	rq_alive = begin;
	while (!rd_quit) {
		usleep(1500);
		rq_listen(trace);
		int64_t now = ss_boot();
		/* after a long break of this thread, or of the cameras, it is not known any more which buffer is next */
		if (now - looked > 25000000 || now - rq_alive > 300000000) for (int i = 0; i < cameras; i++) if (!rq_rings[i].lost) rq_resync(i);
		looked = now;
		int heard = 0;
		for (int k = 0; k < RQ_STREAMS; k++) heard |= rq_streams[k].count && now - rq_streams[k].heard < 500000000;
		for (int k = 0; k < rq_groupCount; k++) if (rq_groups[k].clock && now - rq_groups[k].clock->heard > 500000000) heard = 0;
		if (control >= 0 && !heard) {
			/* an open controller could keep it awake while the cameras rest */
			close(control);
			control = -1;
			memset(rq_streams, 0, sizeof rq_streams);
			for (int k = 0; k < rq_groupCount; k++) { rq_groups[k].clock = NULL; rq_groups[k].off = 0; }
			for (int i = 0; i < cameras; i++) rq_rings[i].trust = rq_rings[i].gap = 0;
		}
		if (control >= 0 && now - ordered >= RQ_ORDER_EVERY) {
			int ok = rq_order(control, &rq_groups[0], RQ_EXPOSURE_US);
			if (ok && rq_groupCount > 1 && !rq_groups[1].off) ok = rq_order(control, &rq_groups[1], rq_groups[1].clock ? RQ_EXPOSURE_US : RQ_APART_US);
			refused = ok ? 0 : refused + 1;
			ordered = now;
		}
		if (refused > 40) { rd_say("the camera controller takes no commands: %s", strerror(errno)); result = RD_CHECK; break; }
		for (int i = 0; i < cameras; i++) rq_look(i, shift, work, copy);

		if (now - checked > 100000000) {
			checked = now;
			if (control < 0 && rq_usual()) {
				if ((control = open(RQ_CONTROLLER, O_WRONLY | O_CLOEXEC)) < 0) { rd_say("no camera controller: %s", strerror(errno)); result = RD_CHECK; break; }
				ordering = now;
			}
			int missing = 0;
			for (int k = 0; control >= 0 && k < rq_groupCount; k++) missing += !rq_groups[k].clock && !rq_groups[k].off;
			/* both pairs are told apart by the front exposure, so they are looked for together */
			if (missing && now - ordering > 300000000) for (int k = 0; k < rq_groupCount; k++) {
				rq_group *g = &rq_groups[k];
				if (g->clock || g->off || !(g->clock = rq_choose(k))) continue;
				g->ready = k ? now + 250000000 : now;
				rd_say("%s camera clock found after %.1f s, one cycle takes %.2f ms", k ? "front" : "side", (now - ordering) / 1e9, (rq_start(g->clock, g->clock->count - 1) - rq_start(g->clock, g->clock->count - 4)) / 1e6);
			}
			if (missing && now - ordering > 10000000000) {
				if (!rq_groups[0].clock) { rd_say("the cameras do not take the shorter exposure"); result = RD_CHECK; break; }
				rd_say("the front cameras do not take the shorter exposure, only the side ones are used");
				rq_groups[1].off = 1;
			}
		}
		if (now - second < 1000000000) continue;

		rd_run r = { .hold_max_us = (uint16_t)(rq_longest > 65535 ? 65535 : rq_longest), .dropped = (uint16_t)rd_dropped };
		for (int i = 0; i < cameras; i++) {
			r.fps_x10[i] = (uint16_t)((rq_rings[i].pictures - rq_rings[i].told) * 10000000000ll / (now - second));
			rq_rings[i].told = rq_rings[i].pictures;
		}
		rd_send(RD_RUN, &r, sizeof r, NULL, 0);
		second = now;
		shift = rq_counter_shift();
		if (told < 3 && rq_rings[0].shorts > 40 * (told * 10 + 1)) {
			told++;
			for (int k = 0; k < rq_groupCount; k++) if (rq_groups[k].clock) rq_tell(2 * k);
		}
		/* The cameras rest while the headset is not worn. That is no error, but the buffers have to be the same afterwards */
		if (now - rq_alive > 2000000000) {
			rq_alive = now;
			int groups = rq_groupCount, same = qb_service() == service && rq_list(service, list) == total && groups == rq_groupCount;
			for (int i = 0; same && i < total; i++) same = list[i].id == check[i].id;
			if (!same) { rd_say("the camera service has new buffers"); result = RD_STALL; break; }
		}
	}
	if (control >= 0) close(control);
	close(trace);
	rq_trace_off();
	_exit(result);
}
#endif
