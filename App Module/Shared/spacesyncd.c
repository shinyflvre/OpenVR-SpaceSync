/* SPDX-License-Identifier: AGPL-3.0-only */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "reader.h"
#include "ss_lens.h"
#include "quest_lens.h"
#include "quest_reader.h"
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#define BUILD "0.1.0"
#define SEC 1000000000ll
#define LINKS 3
#define PCS 8
#define PAIRED 8
#define OUT_CAP (512 * 1024)

typedef struct { uint8_t key[32]; char name[32]; } Known;
typedef struct { uint8_t id[4]; char name[32]; struct sockaddr_in at; int64_t seen; int paired; } Pc;
typedef struct { int fd, ready, live; int64_t since, heard; struct sockaddr_in at; ssx_session s; uint8_t *in, *out; uint32_t got, queued; } Link;

static Link links[LINKS];
static Pc pcs[PCS];
static Known known[PAIRED];
static int knownCount;
static uint8_t secret[32], own[32], bootId[16];
static char dir[200] = "/data/adb/spacesync", model[32] = "Headset", firmware[32] = "unknown";
static ssl_camera lenses[4];
static int lensCount, headsetType = SSL_GALAXY_XR;

static int enabled, wanted, udp = -1, tcp = -1, readerFd = -1, readerRunning, failures, stopping;
static pid_t reader;
static const char *problem;
static int64_t nextStart, versionAt, firstFailure, readerSince, startedAt, pairOpen, pairBlocked;
static rd_run run;
static ssl_result result;
static int resultFresh, battery = 100, temperature = 250, charging;
static Link *asking;
static int64_t askUntil;

static char logText[120000];
static size_t logSize;
static char *outText;
static size_t outSize;
static volatile sig_atomic_t leave;
/* started by the app the commands come from stdin. As a service one order at a time comes over the control socket */
static int service, control = -1, inFd = 0, outFd = 1, answered, leaveCode;

static void Leave(int s) { (void)s; leave = 1; }

static void Log(const char *format, ...)
{
	char line[320];
	int64_t now = ss_boot();
	int n = snprintf(line, sizeof line, "%lld.%03lld ", (long long)(now / SEC), (long long)(now / 1000000 % 1000));
	va_list a;
	va_start(a, format);
	n += vsnprintf(line + n, sizeof line - n - 1, format, a);
	va_end(a);
	if (n > (int)sizeof line - 2) n = sizeof line - 2;
	line[n++] = '\n';
	if (logSize + n > sizeof logText) {
		size_t cut = sizeof logText / 3;
		while (cut < logSize && logText[cut - 1] != '\n') cut++;
		memmove(logText, logText + cut, logSize - cut);
		logSize -= cut;
	}
	memcpy(logText + logSize, line, n);
	logSize += n;
}

static void Clean(char *s, size_t n)
{
	s[n - 1] = 0;
	for (; *s; s++) if (*s < 32 || *s > 126 || *s == '"' || *s == '\\') *s = '_';
}

static void Hex(const uint8_t *p, int n, char *out) { for (int i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", p[i]); }
static void PcId(const uint8_t key[32], uint8_t id[4]) { uint8_t h[32]; crypto_blake2b(h, 32, key, 32); memcpy(id, h, 4); }

static char *ReadAll(const char *path, size_t *size, size_t cap)
{
	int f = open(path, O_RDONLY | O_CLOEXEC);
	if (f < 0) return NULL;
	char *p = malloc(cap + 1);
	size_t n = 0;
	for (ssize_t r; p && n < cap && (r = read(f, p + n, cap - n)) > 0;) n += r;
	close(f);
	if (p) p[n] = 0;
	*size = n;
	return p;
}

static int ReadNumber(const char *path, int fallback)
{
	size_t n;
	char *p = ReadAll(path, &n, 64);
	int v = p && n ? atoi(p) : fallback;
	free(p);
	return v;
}

static int Save(const char *name, const void *data, size_t size)
{
	char path[260], temp[264];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	snprintf(temp, sizeof temp, "%s.new", path);
	int f = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (f < 0) return 0;
	int ok = write(f, data, size) == (ssize_t)size && !fsync(f);
	close(f);
	return ok && !rename(temp, path);
}

static int LoadKeys(void)
{
	char path[260];
	size_t n = 0;
	struct stat st;
	if (mkdir(dir, 0700) && errno != EEXIST) return 0;
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077)) return 0;
	snprintf(path, sizeof path, "%s/key", dir);
	char *p = ReadAll(path, &n, 64);
	if (p && n == 32) memcpy(secret, p, 32);
	else {
		if (getrandom(secret, 32, 0) != 32 || !Save("key", secret, 32)) { free(p); return 0; }
	}
	free(p);
	crypto_x25519_public_key(own, secret);
	snprintf(path, sizeof path, "%s/paired", dir);
	p = ReadAll(path, &n, sizeof known);
	if (p) { knownCount = (int)(n / sizeof(Known)); memcpy(known, p, knownCount * sizeof(Known)); }
	free(p);
	for (int i = 0; i < knownCount; i++) Clean(known[i].name, 32);
	return 1;
}

static int FindKnown(const uint8_t key[32])
{
	for (int i = 0; i < knownCount; i++) if (!crypto_verify32(known[i].key, key)) return i;
	return -1;
}

static void Remember(const uint8_t key[32], const char *name)
{
	if (FindKnown(key) >= 0) return;
	if (knownCount == PAIRED) { memmove(known, known + 1, sizeof(Known) * (PAIRED - 1)); knownCount--; }
	memcpy(known[knownCount].key, key, 32);
	memcpy(known[knownCount].name, name, 32);
	knownCount++;
	if (!Save("paired", known, knownCount * sizeof(Known))) Log("pairing could not be saved");
}

static uint32_t Turn(uint32_t x, int n) { return x >> n | x << (32 - n); }

static int Sha256(const char *path, char hex[65])
{
	static const uint32_t k[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
		0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
		0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
		0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
	uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	size_t n;
	uint8_t *d = (uint8_t *)ReadAll(path, &n, 16 << 20);
	if (!d) return 0;
	size_t total = (n + 9 + 63) / 64 * 64;
	uint8_t *grown = realloc(d, total);
	if (!grown) { free(d); return 0; }
	d = grown;
	memset(d + n, 0, total - n);
	d[n] = 0x80;
	for (int i = 0; i < 8; i++) d[total - 1 - i] = (uint8_t)((uint64_t)n * 8 >> (8 * i));
	for (size_t at = 0; at < total; at += 64) {
		uint32_t w[64], v[8];
		for (int i = 0; i < 16; i++) w[i] = (uint32_t)d[at + 4 * i] << 24 | d[at + 4 * i + 1] << 16 | d[at + 4 * i + 2] << 8 | d[at + 4 * i + 3];
		for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (Turn(w[i - 15], 7) ^ Turn(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (Turn(w[i - 2], 17) ^ Turn(w[i - 2], 19) ^ w[i - 2] >> 10);
		memcpy(v, h, 32);
		for (int i = 0; i < 64; i++) {
			uint32_t a = v[7] + (Turn(v[4], 6) ^ Turn(v[4], 11) ^ Turn(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
			uint32_t b = (Turn(v[0], 2) ^ Turn(v[0], 13) ^ Turn(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
			memmove(v + 1, v, 28);
			v[4] += a;
			v[0] = a + b;
		}
		for (int i = 0; i < 8; i++) h[i] += v[i];
	}
	free(d);
	for (int i = 0; i < 8; i++) sprintf(hex + 8 * i, "%08x", h[i]);
	return 1;
}

static int FirmwareKnown(void)
{
	/* the Quest reader looks at what it finds when it starts, there is no list of known versions */
	if (headsetType == SSL_QUEST_PRO) return 1;
#ifdef __ANDROID__
	static const char *const files[] = { "/vendor/lib64/libqvrcamera_client.qti.so", "/vendor/lib64/libqvrcameraservice.so" };
	static const char *const good[][2] = { { "cd34ddf44087a764d67f654b2be77f31fad74fedf164c39193ff5af1f6a62a94", "0e33dd338e6a12e0a298067ff30cb3af169f9b235e57fe51700950b9ef10dfc9" } };
	char hash[2][65] = { "", "" };
	for (int i = 0; i < 2; i++) if (!Sha256(files[i], hash[i])) { Log("cannot read %s", files[i]); return 0; }
	for (size_t i = 0; i < sizeof good / sizeof *good; i++) if (!strcmp(hash[0], good[i][0]) && !strcmp(hash[1], good[i][1])) return 1;
	Log("unknown camera libraries %s %s", hash[0], hash[1]);
	return 0;
#else
	return 1;
#endif
}

static void Turned(const double R[9], double q[4])
{
	double x = sqrt(fmax(0, 1 + R[0] - R[4] - R[8])) / 2, y = sqrt(fmax(0, 1 - R[0] + R[4] - R[8])) / 2, z = sqrt(fmax(0, 1 - R[0] - R[4] + R[8])) / 2;
	q[0] = sqrt(fmax(0, 1 + R[0] + R[4] + R[8])) / 2;
	q[1] = copysign(x, R[7] - R[5]);
	q[2] = copysign(y, R[2] - R[6]);
	q[3] = copysign(z, R[3] - R[1]);
}

static int LoadLenses(const char *path)
{
	static const char *const names[] = { "trackingA_curved", "trackingB_curved", "trackingC_curved", "trackingD_curved" };
	static ss_lens l;
	size_t n;
	char *text = ReadAll(path, &n, 16 << 20);
	if (!text) return 0;
	lensCount = 0;
	for (int c = 0; c < 4; c++) {
		ssl_camera *o = &lenses[c];
		if (!ss_lens_load(text, n, names[c], &l) || l.w != RD_SIDE || l.h != RD_SIDE) { Log("lens %s not usable", names[c]); break; }
		o->id = (uint8_t)(c + 1);
		o->grid = SSL_GRID;
		o->width = (uint16_t)l.w;
		o->height = (uint16_t)l.h;
		Turned(l.R, o->q);
		memcpy(o->t, l.t, sizeof o->t);
		for (int i = 0; i < SSL_GRID * SSL_GRID; i++) {
			double d[3], step = (RD_SIDE - 1.0) / (SSL_GRID - 1);
			ss_ray(&l, i % SSL_GRID * step, i / SSL_GRID * step, d);
			double s = hypot(d[0], d[1]), t = atan2(s, d[2]);
			o->angle[i][0] = (float)(s > 1e-12 ? d[0] / s * t : 0);
			o->angle[i][1] = (float)(s > 1e-12 ? d[1] / s * t : 0);
		}
		lensCount++;
	}
	free(text);
	return lensCount == 4;
}

/* the newest calibration the headset made itself, else the one from the factory */
static void QuestCalibration(char *out, size_t size)
{
	static const char folder[] = "/persist/calibration/online";
	DIR *d = opendir(folder);
	struct dirent *e;
	time_t best = 0;
	snprintf(out, size, "/persist/calibration/camera_calibration.json");
	while (d && (e = readdir(d))) {
		char path[300];
		struct stat st;
		snprintf(path, sizeof path, "%s/%s", folder, e->d_name);
		if (e->d_name[0] == '.' || stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size < 1000 || st.st_mtime < best) continue;
		best = st.st_mtime;
		snprintf(out, size, "%s", path);
	}
	if (d) closedir(d);
}

static int LoadQuestLenses(const char *path)
{
	ql_lens l[RQ_CAMERAS] = { 0 };
	size_t n;
	char *text = ReadAll(path, &n, 16 << 20);
	lensCount = 0;
	int found = text ? ql_load(text, n, l, RQ_CAMERAS) : 0, side = 0;
	free(text);
	while (side < found && !l[side].front) side++;
	if (side != 2 || l[0].w != l[1].w || l[0].h != l[1].h) { Log("%d side cameras in %s", side, path); found = 0; }
	else if (found != 4 || l[2].w != l[3].w || l[2].h != l[3].h) { Log("%d front cameras in %s, only the side ones are used", found - side, path); found = 2; }
	rq_groupCount = found / 2;
	for (int c = 0; c < found; c += 2) { rq_groups[c / 2].w = l[c].w; rq_groups[c / 2].h = l[c].h; }
	for (int c = 0; c < found; c++) {
		ssl_camera *o = &lenses[c];
		o->id = (uint8_t)(c + 1);
		o->grid = SSL_GRID;
		o->width = (uint16_t)l[c].w;
		o->height = (uint16_t)l[c].h;
		Turned(l[c].R, o->q);
		memcpy(o->t, l[c].t, sizeof o->t);
		for (int i = 0; i < SSL_GRID * SSL_GRID; i++) {
			double a[2];
			ql_angle(&l[c], i % SSL_GRID * (l[c].w - 1.0) / (SSL_GRID - 1), i / SSL_GRID * (l[c].h - 1.0) / (SSL_GRID - 1), a);
			o->angle[i][0] = (float)a[0];
			o->angle[i][1] = (float)a[1];
		}
		lensCount++;
	}
	for (int c = 0; c < RQ_CAMERAS; c++) free(l[c].fine);
	return found > 0;
}

static void Property(const char *name, char *out, size_t n)
{
#ifdef __ANDROID__
	char v[PROP_VALUE_MAX] = "";
	if (__system_property_get(name, v) > 0) snprintf(out, n, "%s", v);
#endif
	(void)name;
	Clean(out, n);
}

static void Print(const char *text, size_t n)
{
	if (outSize + n > OUT_CAP) return;
	memcpy(outText + outSize, text, n);
	outSize += n;
}

static void Detach(void)
{
	if (inFd >= 0) close(inFd);
	inFd = outFd = -1;
	outSize = 0;
	answered = 0;
}

static void Flush(void)
{
	if (outFd < 0) outSize = 0;
	while (outSize) {
		ssize_t n = write(outFd, outText, outSize);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { if (service && errno != EAGAIN) Detach(); return; }
		memmove(outText, outText + n, outSize - n);
		outSize -= n;
	}
	if (answered) Detach();
}

static Link *Live(void) { for (int i = 0; i < LINKS; i++) if (links[i].fd >= 0 && links[i].live) return &links[i]; return NULL; }

static void Drop(Link *l, const char *why)
{
	if (l->fd < 0) return;
	if (why) Log("connection closed: %s", why);
	close(l->fd);
	if (asking == l) asking = NULL;
	if (l->live) { wanted = 0; resultFresh = 0; }
	l->fd = -1;
	l->live = l->ready = 0;
	l->got = l->queued = 0;
	crypto_wipe(&l->s, sizeof l->s);
}

static void Push(Link *l)
{
	while (l->queued) {
		ssize_t n = send(l->fd, l->out, l->queued, MSG_DONTWAIT | MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
		if (n <= 0) { Drop(l, "send failed"); return; }
		memmove(l->out, l->out + n, l->queued - n);
		l->queued -= n;
	}
}

static int Tell(Link *l, const void *plain, uint32_t n)
{
	uint32_t room = OUT_CAP - l->queued;
	if (room < n + 20) return 0;
	l->queued += ssx_seal(&l->s, l->out + l->queued, room, plain, n);
	return 1;
}

static int TellType(Link *l, uint16_t type, const void *data, uint32_t n)
{
	static uint8_t m[SSL_MAX_PLAIN];
	ssl_head h = { type, 0 };
	memcpy(m, &h, sizeof h);
	if (n) memcpy(m + sizeof h, data, n);
	return Tell(l, m, sizeof h + n);
}

static void TellState(void)
{
	Link *l = Live();
	if (!l) return;
	ssl_state s = { .hold_max_us = run.hold_max_us, .dropped = run.dropped, .temperature_x10 = (uint16_t)temperature, .battery = (uint16_t)battery };
	s.cameras = problem || !enabled ? SSL_CAMS_BLOCKED : readerRunning ? SSL_CAMS_RUNNING : reader ? SSL_CAMS_STARTING : SSL_CAMS_OFF;
	s.reason = problem ? 1 : enabled ? 0 : 2;
	for (int i = 0; i < 4; i++) s.fps_x10[i] = readerRunning ? run.fps_x10[i] : 0;
	TellType(l, SSL_STATE, &s, sizeof s);
}

static void Welcome(Link *l)
{
	for (int i = 0; i < LINKS; i++) if (&links[i] != l && links[i].fd >= 0 && links[i].live) Drop(&links[i], "replaced by a new connection");
	ssl_hello h = { .headset = (uint16_t)headsetType, .cameras = (uint16_t)lensCount };
	memcpy(h.model, model, 32);
	memcpy(h.firmware, firmware, 32);
	strcpy(h.build, BUILD);
	memcpy(h.boot, bootId, 16);
	l->live = 1;
	l->heard = ss_boot();
	wanted = 0;
	resultFresh = 0;
	Log("PC %s connected", l->s.peer_name);
	TellType(l, SSL_HELLO, &h, sizeof h);
	for (int i = 0; i < lensCount; i++) TellType(l, SSL_CAMERA, &lenses[i], sizeof lenses[i]);
	TellState();
}

static int KnownNear(int64_t now)
{
	for (int i = 0; i < PCS; i++) if (pcs[i].seen && pcs[i].paired && now - pcs[i].seen < 10 * SEC) return 1;
	return 0;
}

static int PairingOpen(void)
{
	int64_t now = ss_boot();
	/* a service only takes the PCs it was given with --pair */
	if (service) return 0;
	if (now < pairOpen) return 1;
	if (!enabled || now <= pairBlocked) return 0;
	return !knownCount || (now - startedAt > 4 * SEC && now - startedAt < 180 * SEC && !KnownNear(now));
}

static void Ready(Link *l)
{
	Clean(l->s.peer_name, 32);
	l->ready = 1;
	Link *other = Live();
	if (FindKnown(l->s.peer) >= 0) {
		if (other && memcmp(other->s.peer, l->s.peer, 32)) { Drop(l, "another PC is connected"); return; }
		Welcome(l);
		return;
	}
	if (asking || !PairingOpen()) { Drop(l, "unknown PC, pairing is closed"); return; }
	asking = l;
	askUntil = ss_boot() + 60 * SEC;
	Log("PC %s wants to pair", l->s.peer_name);
}

static void Receive(Link *l, const uint8_t *m, uint32_t n)
{
	ssl_head h;
	if (n < sizeof h) { Drop(l, "bad message"); return; }
	memcpy(&h, m, sizeof h);
	m += sizeof h;
	n -= sizeof h;
	if (h.type < SSL_PING) return;
	if (h.type <= SSL_RESULT && !ssl_valid(h.type, m, n)) { Drop(l, "bad message"); return; }
	if (h.type == SSL_PING) {
		ssl_pong p;
		p.got_ns = l->heard;
		memcpy(&p.token, m, 8);
		p.sent_ns = ss_boot();
		TellType(l, SSL_PONG, &p, sizeof p);
	} else if (h.type == SSL_WANT) {
		wanted = m[0] == 1;
		if (rq_faint) *rq_faint = m[1] == 1;
	} else if (h.type == SSL_RESULT) { memcpy(&result, m, sizeof result); resultFresh = 1; }
}

static void Hear(Link *l)
{
	static uint8_t plain[SSL_MAX_PLAIN];
	ssize_t r = recv(l->fd, l->in + l->got, 4 + SSL_MAX_FRAME - l->got, MSG_DONTWAIT);
	if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
	if (r <= 0) { Drop(l, "PC left"); return; }
	int64_t now = ss_boot();
	l->got += r;
	uint32_t at = 0, len;
	while (l->fd >= 0 && l->got - at >= 4) {
		memcpy(&len, l->in + at, 4);
		if (len > SSL_MAX_FRAME || (!l->ready && len > 200)) { Drop(l, "bad length"); return; }
		if (l->got - at < 4 + len) break;
		if (!l->ready) {
			uint32_t made = 0;
			int s = ssx_step(&l->s, l->in + at, len, l->out + l->queued, &made);
			l->queued += made;
			if (s == SSX_FAIL) { Drop(l, "handshake failed"); return; }
			if (s == SSX_READY) Ready(l);
		} else {
			int n = ssx_open(&l->s, plain, l->in + at, len);
			if (n < 0) { Drop(l, "message could not be verified"); return; }
			l->heard = now;
			if (l->live) Receive(l, plain, n);
		}
		at += 4 + len;
	}
	if (l->fd < 0) return;
	if (at) { memmove(l->in, l->in + at, l->got - at); l->got -= at; }
	Push(l);
}

static void Accept(void)
{
	struct sockaddr_in a;
	socklen_t n = sizeof a;
	int fd = accept4(tcp, (struct sockaddr *)&a, &n, SOCK_CLOEXEC | SOCK_NONBLOCK), one = 1;
	uint8_t random[32];
	if (fd < 0) return;
	for (int i = 0; i < LINKS; i++) {
		if (links[i].fd >= 0) continue;
		Link *l = &links[i];
		if (getrandom(random, 32, 0) != 32) break;
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
		l->fd = fd;
		l->at = a;
		l->since = l->heard = ss_boot();
		l->got = l->queued = 0;
		l->ready = l->live = 0;
		ssx_begin(&l->s, 0, secret, random, model);
		crypto_wipe(random, 32);
		return;
	}
	close(fd);
}

static uint32_t OwnAddressNear(uint32_t other)
{
	struct ifaddrs *list, *i;
	uint32_t found = 0;
	if (getifaddrs(&list)) return 0;
	for (i = list; i && !found; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask || !(i->ifa_flags & IFF_UP)) continue;
		uint32_t a = ((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr, m = ((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr;
		if (m && m != 0xffffffffu && (a & m) == (other & m) && other != (a | ~m) && other != (a & m)) found = a;
		if (m && m != 0xffffffffu && other == (a | ~m) && (i->ifa_flags & IFF_BROADCAST)) found = a;
	}
	freeifaddrs(list);
	return found;
}

static int Claimed(const ssl_datagram *d, const struct sockaddr_in *from, struct sockaddr_in *out)
{
	uint32_t ip, own;
	memcpy(&ip, d->ip, 4);
	if (!ip || !d->port || ip == from->sin_addr.s_addr) return 0;
	own = OwnAddressNear(ip);
	if (!own || own == ip) return 0;
	*out = *from;
	out->sin_addr.s_addr = ip;
	out->sin_port = htons(d->port);
	return 1;
}

static void Datagram(uint16_t kind, const struct sockaddr_in *to, const uint8_t *nonce)
{
	ssl_datagram d = { .magic = SSL_MAGIC, .proto = SSL_PROTO, .kind = kind, .port = SSL_PORT, .headset = (uint16_t)headsetType };
	uint32_t ip = OwnAddressNear(to->sin_addr.s_addr);
	memcpy(d.ip, &ip, 4);
	if (nonce) { memcpy(d.nonce, nonce, 16); ssx_tag(d.tag, own, nonce); }
	memcpy(d.name, model, 32);
	d.open = (uint8_t)PairingOpen();
	d.busy = (uint8_t)(Live() != NULL);
	sendto(udp, &d, sizeof d, MSG_DONTWAIT | MSG_NOSIGNAL, (const struct sockaddr *)to, sizeof *to);
}

static void KnockAll(void)
{
	struct ifaddrs *list, *i;
	if (getifaddrs(&list)) return;
	for (i = list; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_BROADCAST) || !(i->ifa_flags & IFF_UP) || !i->ifa_broadaddr) continue;
		struct sockaddr_in a = *(struct sockaddr_in *)i->ifa_broadaddr;
		a.sin_port = htons(SSL_PORT);
		Datagram(SSL_KNOCK, &a, NULL);
	}
	freeifaddrs(list);
}

static void Ask(void)
{
	ssl_datagram d;
	struct sockaddr_in a;
	socklen_t n = sizeof a;
	ssize_t r;
	while ((r = recvfrom(udp, &d, sizeof d, MSG_DONTWAIT, (struct sockaddr *)&a, &n)) >= 0) {
		n = sizeof a;
		if (r != sizeof d || d.magic != SSL_MAGIC || d.kind != SSL_ASK) continue;
		if (d.proto != SSL_PROTO && enabled && !Live()) { problem = "version"; versionAt = ss_boot(); }
		Pc *p = NULL, *old = &pcs[0];
		for (int i = 0; i < PCS; i++) {
			if (pcs[i].seen && !memcmp(pcs[i].id, d.tag, 4)) p = &pcs[i];
			if (pcs[i].seen < old->seen) old = &pcs[i];
		}
		if (!p) { p = old; memset(p, 0, sizeof *p); }
		memcpy(p->id, d.tag, 4);
		memcpy(p->name, d.name, 32);
		Clean(p->name, 32);
		struct sockaddr_in direct;
		int claimed = Claimed(&d, &a, &direct);
		p->at = claimed ? direct : a;
		p->seen = ss_boot();
		p->paired = 0;
		for (int i = 0; i < knownCount; i++) { uint8_t id[4]; PcId(known[i].key, id); p->paired |= !memcmp(id, d.tag, 4); }
		Datagram(SSL_ANSWER, &a, d.nonce);
		if (claimed) Datagram(SSL_ANSWER, &direct, d.nonce);
	}
}

static void StopReader(void)
{
	if (reader > 0 && !stopping) { kill(reader, SIGTERM); stopping = 1; readerSince = ss_boot(); }
}

static void StartReader(void)
{
	int pair[2];
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return;
	reader = fork();
	if (!reader) {
		close(pair[0]);
		close(udp);
		close(tcp);
		for (int i = 0; i < LINKS; i++) if (links[i].fd >= 0) close(links[i].fd);
		if (service) { close(control); if (inFd >= 0) close(inFd); }
		int none = open("/dev/null", O_RDWR);
		for (int i = 0; i < 3; i++) dup2(none, i);
		crypto_wipe(secret, 32);
		for (int i = 0; i < LINKS; i++) crypto_wipe(&links[i].s, sizeof links[i].s);
		if (headsetType == SSL_QUEST_PRO) rq_main(pair[1]);
		rd_main(pair[1]);
	}
	close(pair[1]);
	if (reader < 0) { reader = 0; close(pair[0]); return; }
	readerFd = pair[0];
	readerRunning = stopping = 0;
	readerSince = ss_boot();
	memset(&run, 0, sizeof run);
	Log("cameras starting");
}

static void FromReader(void)
{
	uint8_t m[4096];
	ssize_t n;
	while ((n = recv(readerFd, m, sizeof m, MSG_DONTWAIT)) >= (ssize_t)sizeof(ssl_head)) {
		ssl_head h;
		memcpy(&h, m, sizeof h);
		if (h.type == SSL_SPOTS) { Link *l = Live(); if (l && l->queued < OUT_CAP / 2) Tell(l, m, (uint32_t)n); }
		else if (h.type == RD_RUN && n == sizeof h + sizeof run) { memcpy(&run, m + sizeof h, sizeof run); readerRunning = 1; }
		else if (h.type == RD_LOG) { m[n < 4095 ? n : 4095] = 0; Log("cameras: %s", (char *)m + sizeof h); }
	}
}

static void Watch(void)
{
	int64_t now = ss_boot();
	int status;
	if (reader > 0 && waitpid(reader, &status, WNOHANG) == reader) {
		FromReader();
		close(readerFd);
		readerFd = -1;
		reader = 0;
		if (headsetType == SSL_QUEST_PRO) rq_trace_off();
		int code = WIFEXITED(status) ? WEXITSTATUS(status) : 100 + WTERMSIG(status);
		Log("cameras stopped (%d)", code);
		if (!stopping && code) {
			if (!failures || now - firstFailure > 600 * SEC) { failures = 0; firstFailure = now; }
			failures++;
			nextStart = now + (1ll << (failures > 6 ? 6 : failures - 1)) * SEC;
			if (failures >= 5 || code == RD_CHECK) { problem = "camera"; nextStart = now + 60 * SEC; }
		}
		readerRunning = stopping = 0;
	}
	if (reader > 0 && stopping && now - readerSince > 5 * SEC) kill(reader, SIGKILL);
	if (enabled && problem && ((!strcmp(problem, "camera") && now >= nextStart) || (!strcmp(problem, "version") && (Live() || now - versionAt > 20 * SEC)))) { Log("%s, trying again", problem); problem = NULL; }
	int run_it = enabled && wanted && !problem && Live();
	if (reader > 0 && !run_it) StopReader();
	if (!reader && run_it && now >= nextStart) StartReader();
}

static void LeaveAppGroup(void)
{
#ifdef __ANDROID__
	char id[16];
	int n = snprintf(id, sizeof id, "%d", (int)getpid());
	int f = open("/sys/fs/cgroup/cgroup.procs", O_WRONLY | O_CLOEXEC);
	int ok = f >= 0 && write(f, id, n) == n;
	if (f >= 0) close(f);
	size_t size;
	char *now = ReadAll("/proc/self/cgroup", &size, 300);
	if (now) for (char *c = now; *c; c++) if (*c == '\n') *c = ' ';
	Log("process group %s: %s", ok ? "changed" : "kept", now ? now : "?");
	free(now);
#endif
}

static void Health(void)
{
	battery = ReadNumber("/sys/class/power_supply/battery/capacity", 100);
	temperature = ReadNumber("/sys/class/power_supply/battery/temp", 250);
	charging = ReadNumber("/sys/class/power_supply/usb/online", 0) || ReadNumber("/sys/class/power_supply/ac/online", 0);
	const char *was = problem;
	if (enabled && !problem && temperature >= 460) problem = "hot";
	else if (enabled && !problem && battery < 15 && !charging) problem = "battery";
	else if (problem && !strcmp(problem, "hot") && temperature < 430) problem = NULL;
	else if (problem && !strcmp(problem, "battery") && (battery >= 17 || charging)) problem = NULL;
	if (problem != was) Log("%s, battery %d %%, %d.%d C", problem ? problem : "continues", battery, temperature / 10, temperature % 10);
}

static void Status(void)
{
	static const char *const stateNames[] = { "searching", "checking", "aligned", "holding" };
	static const char *const hints[] = { "null", "null", "\"one_station\"", "\"bright_light\"", "\"no_devices\"", "null", "\"no_pose\"" };
	char m[4096], id[9] = "";
	int64_t now = ss_boot();
	Link *l = Live();
	Pc *found = NULL;
	uint8_t raw[4];
	int n = 0;
	for (int i = 0; i < PCS; i++) if (pcs[i].seen && now - pcs[i].seen < 10 * SEC && (!found || pcs[i].paired > found->paired)) found = &pcs[i];
	const char *state = !enabled ? "stopped" : problem ? "error" : !l ? (asking || (found && (found->paired || PairingOpen())) ? "starting" : "missing") : !readerRunning ? "starting" : resultFresh && result.state < 4 ? stateNames[result.state] : "searching";
	int live = enabled && !problem && l && readerRunning && resultFresh;
#define ADD(...) do { if (n < (int)sizeof m - 1) n += snprintf(m + n, sizeof m - n, __VA_ARGS__); } while (0)
	ADD("{\"protocol\":1,\"state\":\"%s\",\"reason\":", state);
	if (!strcmp(state, "error")) ADD("\"%s\"", problem);
	else ADD("null");
	ADD(",\"hint\":%s,\"pc\":{", live && (result.state == SSL_SEARCHING || result.hint == SSL_NO_POSE) && result.hint < sizeof hints / sizeof *hints ? hints[result.hint] : "null");
	if (l) { PcId(l->s.peer, raw); Hex(raw, 4, id); ADD("\"link\":\"connected\",\"id\":\"%s\",\"name\":\"%s\",\"paired\":true}", id, l->s.peer_name); }
	else if (found) { Hex(found->id, 4, id); ADD("\"link\":\"found\",\"id\":\"%s\",\"name\":\"%s\",\"paired\":%s}", id, found->name, found->paired ? "true" : "false"); }
	else ADD("\"link\":\"none\"}");
	ADD(",\"pcs\":[");
	for (int i = 0, c = 0; i < PCS; i++) if (pcs[i].seen && now - pcs[i].seen < 10 * SEC) { Hex(pcs[i].id, 4, id); ADD("%s{\"id\":\"%s\",\"name\":\"%s\",\"paired\":%s}", c++ ? "," : "", id, pcs[i].name, pcs[i].paired ? "true" : "false"); }
	ADD("],\"pair\":");
	if (asking) { PcId(asking->s.peer, raw); Hex(raw, 4, id); ADD("{\"id\":\"%s\",\"name\":\"%s\",\"code\":\"%s\",\"expiresSec\":%d}", id, asking->s.peer_name, asking->s.code, (int)((askUntil - now) / SEC) + 1); }
	else ADD("null");
	ADD(",\"knownChannels\":[");
	for (int i = 0, c = 0; l && resultFresh && i < 16; i++) if (result.known >> i & 1) ADD("%s%d", c++ ? "," : "", i + 1);
	ADD("],\"stations\":[");
	for (int i = 0, c = 0; live && i < 16; i++) if ((result.confirmed | result.candidate) >> i & 1) ADD("%s{\"channel\":%d,\"state\":\"%s\",\"ageMs\":%u}", c++ ? "," : "", i + 1, result.confirmed >> i & 1 ? "confirmed" : "candidate", result.age_ms[i]);
	ADD("],\"cameras\":[");
	for (int i = 0; i < lensCount; i++) ADD("%s{\"id\":%d,\"running\":%s,\"fps\":%d}", i ? "," : "", i + 1, readerRunning && run.fps_x10[i] ? "true" : "false", readerRunning ? (run.fps_x10[i] + 5) / 10 : 0);
	ADD("],\"known\":%d,\"info\":{\"app\":\"" BUILD "\",\"headset\":\"%s\",\"firmware\":\"%s\"}}\n", knownCount, model, firmware);
#undef ADD
	if (n < (int)sizeof m && outSize < 8192) Print(m, n);
}

static int Field(const char *line, const char *name, char *out, size_t cap)
{
	char key[40];
	int n = snprintf(key, sizeof key, "\"%s\"", name);
	const char *p = strstr(line, key);
	size_t c = 0;
	if (!p) return 0;
	for (p += n; *p == ' ' || *p == ':'; p++) {}
	if (*p == '"') for (p++; *p && *p != '"' && *p != '\\' && c + 1 < cap; p++) out[c++] = *p;
	else for (; *p && *p != ',' && *p != '}' && *p != ' ' && c + 1 < cap; p++) out[c++] = *p;
	out[c] = 0;
	return 1;
}

static void SendLog(void)
{
	static const char digits[] = "0123456789abcdef";
	char head[120];
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	if (outSize + 2 * logSize + 200 > OUT_CAP) return;
	int n = snprintf(head, sizeof head, "{\"log\":{\"name\":\"SpaceSync-%04d%02d%02d-%02d%02d.txt\",\"text\":\"", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
	Print(head, n);
	for (size_t i = 0; i < logSize; i++) {
		unsigned char c = logText[i];
		char e[6] = { '\\', 'u', '0', '0', digits[c >> 4], digits[c & 15] };
		if (c == '\n') Print("\\n", 2);
		else if (c == '"' || c == '\\') { Print("\\", 1); Print((char *)&c, 1); }
		else if (c < 32 || c > 126) Print(e, 6);
		else Print((char *)&c, 1);
	}
	Print("\"}}\n", 4);
}

static void StartWork(void)
{
	if (!enabled) startedAt = ss_boot();
	enabled = 1;
	failures = 0;
	nextStart = 0;
	problem = !lensCount ? "calibration" : FirmwareKnown() ? NULL : "firmware";
	Log("start");
	KnockAll();
}

static socklen_t ControlName(struct sockaddr_un *a)
{
	static const char name[] = "app.spacesync.headset";
	memset(a, 0, sizeof *a);
	a->sun_family = AF_UNIX;
	memcpy(a->sun_path + 1, name, sizeof name - 1);
	return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + sizeof name);
}

static int OpenControl(void)
{
	struct sockaddr_un a;
	socklen_t n = ControlName(&a);
	control = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	return control >= 0 && !bind(control, (struct sockaddr *)&a, n) && !listen(control, 2);
}

static int Owner(int fd)
{
	struct ucred c;
	socklen_t n = sizeof c;
	return !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &n) && c.uid == geteuid();
}

static int Attached(void)
{
	int fd = accept4(control, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return 0;
	if (!Owner(fd)) { close(fd); return 0; }
	Detach();
	inFd = outFd = fd;
	return 1;
}

/* hands one order to the running service and prints what it answers */
static int Tool(const char *order, const char *value)
{
	struct sockaddr_un a;
	socklen_t n = ControlName(&a);
	char m[4096];
	int fd = -1, size = snprintf(m, sizeof m, "{\"cmd\":\"%s\",\"key\":\"%s\"}\n", order, value);
	if (size >= (int)sizeof m) return 2;
	for (int i = 0; i < 50 && fd < 0; i++) {
		if (i) usleep(200000);
		fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd >= 0 && connect(fd, (struct sockaddr *)&a, n)) { close(fd); fd = -1; }
		if (fd < 0 && !strcmp(order, "quit")) return 5;
	}
	if (fd < 0 || !Owner(fd)) { fprintf(stderr, "SpaceSync is not running\n"); return 5; }
	struct timeval limit = { 10, 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
	if (write(fd, m, size) != size) return 5;
	int any = 0;
	for (ssize_t got; (got = read(fd, m, sizeof m)) > 0; any = 1)
		for (ssize_t at = 0, w; at < got; at += w) if ((w = write(1, m + at, got - at)) <= 0) return 0;
	return any ? 0 : 6;
}

/* a service from an older installation makes room for the app */
static void TakeOver(void)
{
	static const char order[] = "{\"cmd\":\"quit\"}\n";
	struct sockaddr_un a;
	socklen_t n = ControlName(&a);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0 && !connect(fd, (struct sockaddr *)&a, n) && Owner(fd) && write(fd, order, sizeof order - 1) > 0) Log("the service makes room for the app");
	if (fd >= 0) close(fd);
}

static int FromHex(const char *text, uint8_t key[32])
{
	if (strlen(text) != 64 || strspn(text, "0123456789abcdef") != 64) return 0;
	for (int i = 0; i < 32; i++) { unsigned v; sscanf(text + 2 * i, "%2x", &v); key[i] = (uint8_t)v; }
	return 1;
}

static void Order(const char *line)
{
	char cmd[16] = "", value[80] = "", text[80];
	uint8_t key[32];
	if (answered) return;
	answered = 1;
	if (!Field(line, "cmd", cmd, sizeof cmd)) return;
	if (!strcmp(cmd, "pair") && Field(line, "key", value, sizeof value) && FromHex(value, key)) {
		static const char name[32] = "PC";
		Remember(key, name);
		if (FindKnown(key) < 0) return;
		for (int i = 0; i < PCS; i++) { uint8_t id[4]; PcId(key, id); pcs[i].paired |= !memcmp(pcs[i].id, id, 4); }
		Log("a PC was paired over adb");
		Hex(own, 32, text);
		text[64] = '\n';
		Print(text, 65);
		KnockAll();
	} else if (!strcmp(cmd, "status")) Status();
	else if (!strcmp(cmd, "log")) Print(logText, logSize);
	else if (!strcmp(cmd, "quit")) { Print("ok\n", 3); Flush(); leave = 1; leaveCode = 10; }
}

static void Command(const char *line)
{
	char cmd[16] = "", value[40] = "";
	if (!Field(line, "cmd", cmd, sizeof cmd)) return;
	int64_t now = ss_boot();
	if (!strcmp(cmd, "start")) {
		StartWork();
	} else if (!strcmp(cmd, "stop")) {
		enabled = 0;
		problem = NULL;
		Log("stop");
	} else if (!strcmp(cmd, "realign")) {
		Link *l = Live();
		if (l) { TellType(l, SSL_REALIGN, NULL, 0); resultFresh = 0; }
	} else if (!strcmp(cmd, "scan")) {
		for (int i = 0; i < PCS; i++) pcs[i].seen = 0;
		KnockAll();
	} else if (!strcmp(cmd, "choose") && Field(line, "id", value, sizeof value)) {
		for (int i = 0; i < PCS; i++) {
			char id[9];
			Hex(pcs[i].id, 4, id);
			if (!pcs[i].seen || strcmp(id, value)) continue;
			struct sockaddr_in a = pcs[i].at;
			a.sin_port = htons(SSL_PORT);
			pairOpen = now + 120 * SEC;
			Link *l = Live();
			if (l) { uint8_t raw[4]; PcId(l->s.peer, raw); if (memcmp(raw, pcs[i].id, 4)) Drop(l, "another PC was chosen"); }
			Datagram(SSL_KNOCK, &a, NULL);
			Datagram(SSL_KNOCK, &pcs[i].at, NULL);
		}
	} else if (!strcmp(cmd, "connect") && Field(line, "ip", value, sizeof value)) {
		struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(SSL_PORT) };
		if (inet_pton(AF_INET, value, &a.sin_addr) == 1) { pairOpen = now + 120 * SEC; Datagram(SSL_KNOCK, &a, NULL); }
	} else if (!strcmp(cmd, "pair") && asking) {
		char id[9];
		uint8_t raw[4];
		PcId(asking->s.peer, raw);
		Hex(raw, 4, id);
		if (!Field(line, "id", value, sizeof value) || strcmp(id, value)) return;
		Link *l = asking;
		asking = NULL;
		if (Field(line, "allow", value, sizeof value) && !strcmp(value, "true")) {
			Remember(l->s.peer, l->s.peer_name);
			for (int i = 0; i < PCS; i++) pcs[i].paired |= !memcmp(pcs[i].id, raw, 4);
			pairOpen = 0;
			Welcome(l);
		} else {
			pairOpen = 0;
			pairBlocked = now + 60 * SEC;
			Drop(l, "pairing declined");
		}
	} else if (!strcmp(cmd, "log")) SendLog();
	Status();
}

static int Listen(void)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(SSL_PORT) };
	int one = 1;
	if (udp >= 0) close(udp);
	if (tcp >= 0) close(tcp);
	udp = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	tcp = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (udp < 0 || tcp < 0) return 0;
	setsockopt(udp, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
	setsockopt(tcp, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	return !bind(udp, (struct sockaddr *)&a, sizeof a) && !bind(tcp, (struct sockaddr *)&a, sizeof a) && !listen(tcp, LINKS);
}

int main(int argc, char **argv)
{
	char profile[300] = "", device[32] = "";
	static char input[4096];
	size_t have = 0, n;
	if (argc > 2 && !strcmp(argv[1], "--pair")) { uint8_t key[32]; return FromHex(argv[2], key) ? Tool("pair", argv[2]) : 2; }
	if (argc > 1 && (!strcmp(argv[1], "--status") || !strcmp(argv[1], "--log") || !strcmp(argv[1], "--quit"))) return Tool(argv[1] + 2, "");
	if (argc > 1 && !strcmp(argv[1], "--service")) { service = 1; inFd = outFd = -1; }
	for (int i = 1 + service; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--dir")) snprintf(dir, sizeof dir, "%s", argv[i + 1]);
		if (!strcmp(argv[i], "--profile")) snprintf(profile, sizeof profile, "%s", argv[i + 1]);
	}
	umask(077);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, Leave);
	signal(SIGINT, Leave);
	signal(SIGHUP, Leave);
	outText = malloc(OUT_CAP);
	for (int i = 0; i < LINKS; i++) { links[i].fd = -1; links[i].in = malloc(4 + SSL_MAX_FRAME); links[i].out = malloc(OUT_CAP); if (!links[i].in || !links[i].out) return 1; }
	if (!outText) return 1;
	Property("ro.product.model", model, sizeof model);
	Property("ro.build.version.incremental", firmware, sizeof firmware);
	Property("ro.product.device", device, sizeof device);
	if (!strncmp(device, "seacliff", 8)) headsetType = SSL_QUEST_PRO;
	char *boot = ReadAll("/proc/sys/kernel/random/boot_id", &n, 64);
	if (boot) { crypto_blake2b(bootId, 16, (uint8_t *)boot, n); free(boot); }
	if (!service) {
		fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
		fcntl(1, F_SETFL, fcntl(1, F_GETFL) | O_NONBLOCK);
	}
	if (!LoadKeys()) { static const char text[] = "{\"protocol\":1,\"state\":\"error\",\"reason\":\"module\"}\n"; Print(text, sizeof text - 1); Flush(); return 3; }
	if (!service) TakeOver();
	int listening = Listen();
	for (int i = 0; !listening && !leave && i < 30; i++) { usleep(200000); listening = Listen(); }
	if (!listening) { static const char text[] = "{\"protocol\":1,\"state\":\"error\",\"reason\":\"busy\"}\n"; Print(text, sizeof text - 1); Flush(); return 4; }
	if (service && !OpenControl()) return 4;
	LeaveAppGroup();
	if (headsetType == SSL_QUEST_PRO) {
		if (!profile[0]) QuestCalibration(profile, sizeof profile);
		LoadQuestLenses(profile);
		void *shared = mmap(NULL, sizeof *rq_faint, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
		if (shared != MAP_FAILED) rq_faint = shared;
	} else LoadLenses(profile[0] ? profile : "/mnt/vendor/efs/device_profile.textproto");
	Health();
	Log("SpaceSync " BUILD " on %s %s, %d lenses, %d paired", model, firmware, lensCount, knownCount);
	if (service) StartWork();
	int64_t tick = 0, slow = 0, knock = 0;
	char shown[64] = "";
	signal(SIGALRM, rd_crash);
	while (!leave) {
		alarm(10);
		struct pollfd f[5 + LINKS] = { { inFd, POLLIN, 0 }, { udp, POLLIN, 0 }, { tcp, POLLIN, 0 }, { readerFd, POLLIN, 0 } };
		for (int i = 0; i < LINKS; i++) f[4 + i] = (struct pollfd){ links[i].fd, (short)(POLLIN | (links[i].queued ? POLLOUT : 0)), 0 };
		f[4 + LINKS] = (struct pollfd){ control, POLLIN, 0 };
		poll(f, 5 + LINKS, 100);
		if (f[0].revents) {
			ssize_t r = read(inFd, input + have, sizeof input - 1 - have);
			if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) { if (!service) break; Detach(); have = 0; }
			if (r > 0) have += r;
			input[have] = 0;
			for (char *end; (end = memchr(input, '\n', have));) {
				*end = 0;
				if (service) Order(input);
				else Command(input);
				have -= end + 1 - input;
				memmove(input, end + 1, have);
				input[have] = 0;
			}
			if (have == sizeof input - 1) have = 0;
		}
		if (f[4 + LINKS].revents && Attached()) have = 0;
		if (f[1].revents) Ask();
		if (f[2].revents) Accept();
		if (f[3].revents) FromReader();
		int64_t now = ss_boot();
		for (int i = 0; i < LINKS; i++) {
			Link *l = &links[i];
			if (l->fd >= 0 && l->fd == f[4 + i].fd && f[4 + i].revents & (POLLIN | POLLHUP | POLLERR)) Hear(l);
			if (l->fd >= 0) Push(l);
			if (l->fd < 0) continue;
			if (!l->ready && now - l->since > 5 * SEC) Drop(l, "handshake too slow");
			else if (l->live && now - l->heard > 5 * SEC) Drop(l, "PC is silent");
			else if (asking == l && now > askUntil) Drop(l, "pairing timed out");
		}
		Watch();
		if (now - slow > 10 * SEC) { slow = now; Health(); }
		if (enabled && !Live() && now - knock > 3 * SEC) { knock = now; KnockAll(); }
		char key[64];
		snprintf(key, sizeof key, "%d%d%d%d%d%d%d%d%s", enabled, readerRunning, !!Live(), asking != NULL, wanted, resultFresh, result.state, result.confirmed, problem ? problem : "");
		if (now - tick > SEC || strcmp(key, shown)) { tick = now; strcpy(shown, key); if (!service) Status(); TellState(); Link *l = Live(); if (l) Push(l); }
		Flush();
	}
	enabled = 0;
	if (reader > 0) {
		StopReader();
		for (int64_t end = ss_boot() + 5 * SEC; waitpid(reader, NULL, WNOHANG) == 0 && ss_boot() < end;) usleep(10000);
	}
	for (int i = 0; i < LINKS; i++) Drop(&links[i], NULL);
	crypto_wipe(secret, 32);
	return leaveCode;
}
