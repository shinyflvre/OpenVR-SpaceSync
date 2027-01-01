/* SPDX-License-Identifier: AGPL-3.0-only */
/* Added by Shinyflvres. Part of SpaceSync, see NOTICE.md */
#ifndef SS_LINK_H
#define SS_LINK_H
#include <stdint.h>
#include <string.h>
#include "monocypher.h"
#include "ss_headsets.h"

#define SSL_MAGIC 0x4B4C5353u
#define SSL_PROTO 1
#define SSL_PORT 28470
#define SSL_GRID 65
#define SSL_MAX_SPOTS 64
#define SSL_MAX_PLAIN 36000
#define SSL_MAX_FRAME (SSL_MAX_PLAIN + 16)

enum { SSL_ASK = 1, SSL_ANSWER = 2, SSL_KNOCK = 3 };
enum { SSL_HELLO = 1, SSL_CAMERA = 2, SSL_SPOTS = 3, SSL_PONG = 4, SSL_STATE = 5, SSL_REALIGN = 6,
       SSL_PING = 65, SSL_WANT = 66, SSL_RESULT = 67 };
enum { SSL_CAMS_OFF = 0, SSL_CAMS_STARTING = 1, SSL_CAMS_RUNNING = 2, SSL_CAMS_BLOCKED = 3 };
enum { SSL_SEARCHING = 0, SSL_CHECKING = 1, SSL_ALIGNED = 2, SSL_HOLDING = 3 };
enum { SSL_LOOK_AROUND = 1, SSL_ONE_STATION = 2, SSL_BRIGHT_LIGHT = 3, SSL_NO_DEVICES = 4, SSL_DISAGREE = 5, SSL_NO_POSE = 6 };

#pragma pack(push, 1)
typedef struct ssl_datagram { uint32_t magic; uint16_t proto, kind; uint8_t nonce[16], tag[16]; char name[32]; uint16_t port, headset; uint8_t open, busy, ip[4], pad[82]; } ssl_datagram;
typedef struct ssl_head { uint16_t type, flags; } ssl_head;
typedef struct ssl_hello { uint16_t headset, cameras; char model[32], firmware[32], build[16]; uint8_t boot[16]; } ssl_hello;
typedef struct ssl_camera { uint8_t id, grid; uint16_t width, height, pad; double q[4], t[3]; float angle[SSL_GRID * SSL_GRID][2]; } ssl_camera;
typedef struct ssl_spots { uint8_t camera, count; uint16_t overflow; uint32_t sequence, exposure_ns; int64_t start_ns; } ssl_spots;
typedef struct ssl_spot { float x, y; uint32_t flux; uint16_t area, sat; uint8_t peak, back, flags, pad; } ssl_spot;
typedef struct ssl_pong { uint64_t token; int64_t got_ns, sent_ns; } ssl_pong;
typedef struct ssl_state { uint8_t cameras, reason; uint16_t fps_x10[8], hold_max_us, dropped, temperature_x10, battery; } ssl_state;
typedef struct ssl_ping { uint64_t token; } ssl_ping;
/* flashes: there are base stations 1.0, some cameras need more gain for them */
typedef struct ssl_want { uint8_t run, flashes, pad[2]; } ssl_want;
typedef struct ssl_result { uint8_t state, hint; uint16_t known, confirmed, candidate; uint32_t age_ms[16]; } ssl_result;
#pragma pack(pop)

static int ssl_valid(uint16_t type, const uint8_t *p, uint32_t n)
{
	switch (type) {
		case SSL_HELLO: return n >= sizeof(ssl_hello);
		case SSL_CAMERA: return n == sizeof(ssl_camera) && p[1] == SSL_GRID;
		case SSL_SPOTS: return n >= sizeof(ssl_spots) && p[0] < 32 && p[1] <= SSL_MAX_SPOTS && n == sizeof(ssl_spots) + p[1] * sizeof(ssl_spot);
		case SSL_PONG: return n >= sizeof(ssl_pong);
		case SSL_STATE: return n >= sizeof(ssl_state);
		case SSL_PING: return n >= sizeof(ssl_ping);
		case SSL_WANT: return n >= sizeof(ssl_want);
		case SSL_RESULT: return n >= sizeof(ssl_result);
		case SSL_REALIGN: return 1;
	}
	return 0;
}

enum { SSX_SEND = 1, SSX_FAIL = -1, SSX_WAIT = 0, SSX_READY = 2 };
typedef struct {
	int pc, step, known;
	uint8_t secret[32], own[32], eph_secret[32], eph[32], peer_eph[32], peer[32], commit[32], hash[64];
	char name[32], peer_name[32], code[7];
	crypto_aead_ctx tx, rx;
} ssx_session;

static void ssx_mix(uint8_t hash[64], const void *data, size_t n)
{
	crypto_blake2b_keyed(hash, 64, hash, 64, (const uint8_t *)data, n);
}

static int ssx_shared(uint8_t hash[64], const uint8_t secret[32], const uint8_t public_key[32])
{
	static const uint8_t zero[32] = { 0 };
	uint8_t s[32];
	crypto_x25519(s, secret, public_key);
	int bad = !crypto_verify32(s, zero);
	ssx_mix(hash, s, 32);
	crypto_wipe(s, 32);
	return !bad;
}

static void ssx_keys(ssx_session *s, const char *label)
{
	static const uint8_t nonce[24] = { 0 };
	uint8_t k[64];
	crypto_blake2b_keyed(k, 64, s->hash, 64, (const uint8_t *)label, strlen(label));
	crypto_aead_init_x(&s->tx, s->pc ? k : k + 32, nonce);
	crypto_aead_init_x(&s->rx, s->pc ? k + 32 : k, nonce);
	crypto_wipe(k, 64);
}

static uint32_t ssx_seal(ssx_session *s, uint8_t *out, uint32_t cap, const void *plain, uint32_t n)
{
	uint32_t len = n + 16;
	if (n > SSL_MAX_PLAIN || cap < 4 + len) return 0;
	memcpy(out, &len, 4);
	crypto_aead_write(&s->tx, out + 20, out + 4, out, 4, (const uint8_t *)plain, n);
	return 4 + len;
}

static int ssx_open(ssx_session *s, uint8_t *plain, const uint8_t *frame, uint32_t len)
{
	if (len < 16 || len > SSL_MAX_FRAME) return -1;
	return crypto_aead_read(&s->rx, plain, frame + 4, frame, 4, frame + 20, len - 16) ? -1 : (int)len - 16;
}

static uint32_t ssx_plain(uint8_t *out, const void *data, uint32_t n) { memcpy(out, &n, 4); memcpy(out + 4, data, n); return 4 + n; }

static void ssx_begin(ssx_session *s, int pc, const uint8_t secret[32], const uint8_t random[32], const char *name)
{
	static const char label[] = "SpaceSync link 1";
	memset(s, 0, sizeof *s);
	s->pc = pc;
	memcpy(s->secret, secret, 32);
	memcpy(s->eph_secret, random, 32);
	crypto_x25519_public_key(s->own, secret);
	crypto_x25519_public_key(s->eph, random);
	for (int i = 0; i < 31 && name[i]; i++) s->name[i] = name[i];
	crypto_blake2b(s->hash, 64, (const uint8_t *)label, sizeof label);
}

static uint32_t ssx_first(ssx_session *s, uint8_t *out)
{
	uint8_t m[40] = { 0 };
	uint32_t magic = SSL_MAGIC;
	uint16_t proto = SSL_PROTO;
	memcpy(m, &magic, 4);
	memcpy(m + 4, &proto, 2);
	crypto_blake2b(m + 8, 32, s->eph, 32);
	ssx_mix(s->hash, m, 40);
	s->step = 1;
	return ssx_plain(out, m, 40);
}

static void ssx_code(ssx_session *s)
{
	uint8_t k[8];
	uint64_t v;
	crypto_blake2b_keyed(k, 8, s->hash, 64, (const uint8_t *)"code", 4);
	memcpy(&v, k, 8);
	v %= 1000000;
	for (int i = 5; i >= 0; i--) { s->code[i] = (char)('0' + v % 10); v /= 10; }
	s->code[6] = 0;
}

static uint32_t ssx_identity(ssx_session *s, uint8_t *out)
{
	uint8_t m[64];
	memcpy(m, s->own, 32);
	memcpy(m + 32, s->name, 32);
	return ssx_seal(s, out, 256, m, 64);
}

static int ssx_peer(ssx_session *s, const uint8_t *frame, uint32_t len)
{
	uint8_t m[64];
	if (len != 80 || ssx_open(s, m, frame, len) != 64) return 0;
	memcpy(s->peer, m, 32);
	memcpy(s->peer_name, m + 32, 32);
	s->peer_name[31] = 0;
	return 1;
}

static void ssx_order(ssx_session *s)
{
	ssx_mix(s->hash, s->pc ? s->own : s->peer, 32);
	ssx_mix(s->hash, s->pc ? s->peer : s->own, 32);
	ssx_mix(s->hash, s->pc ? s->name : s->peer_name, 32);
	ssx_mix(s->hash, s->pc ? s->peer_name : s->name, 32);
}

static int ssx_final(ssx_session *s)
{
	int ok;
	ssx_order(s);
	ok = s->pc ? ssx_shared(s->hash, s->eph_secret, s->peer) : ssx_shared(s->hash, s->secret, s->peer_eph);
	ok &= s->pc ? ssx_shared(s->hash, s->secret, s->peer_eph) : ssx_shared(s->hash, s->eph_secret, s->peer);
	ssx_code(s);
	ssx_keys(s, "data");
	crypto_wipe(s->eph_secret, 32);
	crypto_wipe(s->secret, 32);
	return ok;
}

static int ssx_step(ssx_session *s, const uint8_t *frame, uint32_t len, uint8_t *out, uint32_t *n)
{
	const uint8_t *p = frame + 4;
	uint8_t check[32], proof[16];
	*n = 0;
	if (!s->pc && s->step == 0) {
		uint32_t magic;
		uint16_t proto;
		if (len != 40) return SSX_FAIL;
		memcpy(&magic, p, 4);
		memcpy(&proto, p + 4, 2);
		if (magic != SSL_MAGIC || proto != SSL_PROTO) return SSX_FAIL;
		memcpy(s->commit, p + 8, 32);
		ssx_mix(s->hash, p, 40);
		ssx_mix(s->hash, s->eph, 32);
		*n = ssx_plain(out, s->eph, 32);
		s->step = 1;
		return SSX_SEND;
	}
	if (s->pc && s->step == 1) {
		if (len != 32) return SSX_FAIL;
		memcpy(s->peer_eph, p, 32);
		ssx_mix(s->hash, s->peer_eph, 32);
		ssx_mix(s->hash, s->eph, 32);
		if (!ssx_shared(s->hash, s->eph_secret, s->peer_eph)) return SSX_FAIL;
		ssx_keys(s, "identity");
		*n = ssx_plain(out, s->eph, 32);
		*n += ssx_identity(s, out + *n);
		s->step = 2;
		return SSX_SEND;
	}
	if (!s->pc && s->step == 1) {
		if (len != 32) return SSX_FAIL;
		memcpy(s->peer_eph, p, 32);
		crypto_blake2b(check, 32, s->peer_eph, 32);
		if (crypto_verify32(check, s->commit)) return SSX_FAIL;
		ssx_mix(s->hash, s->peer_eph, 32);
		if (!ssx_shared(s->hash, s->eph_secret, s->peer_eph)) return SSX_FAIL;
		ssx_keys(s, "identity");
		s->step = 2;
		return SSX_WAIT;
	}
	if (!s->pc && s->step == 2) {
		if (!ssx_peer(s, frame, len)) return SSX_FAIL;
		*n = ssx_identity(s, out);
		if (!ssx_final(s)) return SSX_FAIL;
		s->step = 3;
		return SSX_SEND;
	}
	if (s->pc && s->step == 2) {
		if (!ssx_peer(s, frame, len) || !ssx_final(s)) return SSX_FAIL;
		*n = ssx_seal(s, out, 256, "SpaceSync proof", 16);
		s->step = 3;
		return SSX_SEND;
	}
	if (s->step == 3) {
		if (len != 32 || ssx_open(s, proof, frame, len) != 16 || memcmp(proof, "SpaceSync proof", 16)) return SSX_FAIL;
		if (!s->pc) *n = ssx_seal(s, out, 256, "SpaceSync proof", 16);
		s->step = 4;
		return SSX_READY;
	}
	return SSX_FAIL;
}

static void ssx_tag(uint8_t tag[16], const uint8_t headset[32], const uint8_t nonce[16])
{
	crypto_blake2b_keyed(tag, 16, headset, 32, nonce, 16);
}
#endif
