/* SPDX-License-Identifier: AGPL-3.0-only */
/* The meaning of the calibration file and the infrared factor were learned from LHSync by CreoleVR (MIT), see NOTICE.md */
#ifndef SS_QUEST_LENS_H
#define SS_QUEST_LENS_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The lenses are measured in visible light. In the infrared of the base stations the image of an OV7251 is this much larger */
#define QL_INFRARED 1.00434

/* R and t place the camera in the head: x right, y up, z back, the same axes OpenVR uses. The front cameras also have a
 * table that moves each pixel a bit, one entry every step pixels */
typedef struct { int id, front, w, h; double f, c[2], k[6], p[2], R[9], t[3], infrared, step; float *fine; int columns, rows; } ql_lens;
typedef struct { const char *at, *end; } ql_text;

static const char *ql_blank(const char *p, const char *e)
{
	while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',' || *p == ':')) p++;
	return p;
}

/* the end of the value that starts at p */
static const char *ql_skip(const char *p, const char *e)
{
	int depth = 0;
	while (p < e) {
		if (*p == '"') {
			for (p++; p < e && *p != '"'; p++) if (*p == '\\' && p + 1 < e) p++;
			if (p >= e) return e;
			p++;
		} else if (*p == '{' || *p == '[') { depth++; p++; }
		else if (*p == '}' || *p == ']') { if (!depth) return p; p++; depth--; }
		else if (!depth) {
			while (p < e && !strchr(",]} \t\r\n", *p)) p++;
			return p;
		} else { p++; continue; }
		if (!depth) return p;
	}
	return e;
}

/* the value of a name directly inside the object in */
static int ql_find(ql_text in, const char *name, ql_text *out)
{
	const char *p = ql_blank(in.at, in.end), *e = in.end;
	size_t n = strlen(name);
	if (p >= e || *p != '{') return 0;
	for (p = ql_blank(p + 1, e); p < e && *p == '"'; p = ql_blank(p, e)) {
		const char *key = p + 1, *keyEnd = ql_skip(p, e), *value = ql_blank(keyEnd, e);
		p = ql_skip(value, e);
		if ((size_t)(keyEnd - 1 - key) == n && !memcmp(key, name, n)) { out->at = value; out->end = p; return 1; }
	}
	return 0;
}

static int ql_is(ql_text in, const char *name, const char *want)
{
	ql_text v;
	size_t n = strlen(want);
	return ql_find(in, name, &v) && v.end - v.at == (long)n + 2 && *v.at == '"' && !memcmp(v.at + 1, want, n);
}

static int ql_numbers(ql_text in, const char *name, double *out, int n)
{
	ql_text v;
	if (!ql_find(in, name, &v) || v.at >= v.end || *v.at != '[') return 0;
	const char *p = v.at + 1;
	for (int i = 0; i < n; i++) {
		char *stop;
		p = ql_blank(p, v.end);
		out[i] = strtod(p, &stop);
		if (stop == p || stop > v.end || !isfinite(out[i])) return 0;
		p = stop;
	}
	return 1;
}

/* base64 text to exactly size bytes */
static int ql_bytes(ql_text in, uint8_t *out, size_t size)
{
	static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	uint32_t bits = 0;
	int have = 0;
	size_t n = 0;
	for (const char *p = in.at; p < in.end; p++) {
		if (*p == '"' || *p == '\\' || *p == '=') continue;
		const char *d = *p ? strchr(digits, *p) : NULL;
		if (!d) return 0;
		bits = bits << 6 | (uint32_t)(d - digits);
		if ((have += 6) < 8) continue;
		have -= 8;
		if (n == size) return 0;
		out[n++] = (uint8_t)(bits >> have);
	}
	return n == size;
}

static int ql_table(ql_text in, ql_lens *l)
{
	ql_text v;
	if (!ql_find(in, "LookupTableSpacingPx", &v)) return 0;
	l->step = strtod(v.at, NULL);
	if (!(l->step >= 1 && l->step <= 100) || !ql_find(in, "LookupTableData", &v)) return 0;
	l->columns = (int)(l->w / l->step) + 1;
	l->rows = (int)(l->h / l->step) + 1;
	size_t n = (size_t)l->columns * l->rows * 2;
	if (!(l->fine = malloc(n * sizeof(float)))) return 0;
	int ok = l->columns > 1 && l->rows > 1 && ql_bytes(v, (uint8_t *)l->fine, n * sizeof(float));
	for (size_t i = 0; ok && i < n; i++) ok = fabsf(l->fine[i]) < 50;
	if (!ok) { free(l->fine); l->fine = NULL; }
	return ok;
}

/* text has to end with a zero byte. Finds the tracking cameras, the side ones (OV7251) first and then the front ones (OG01A),
 * both by rising id. Returns how many, free fine afterwards */
static int ql_load(const char *text, size_t size, ql_lens *out, int cap)
{
	ql_text all = { text, text + size }, list;
	int n = 0;
	if (!ql_find(all, "CameraCalibration", &list) || *list.at != '[') return 0;
	for (const char *p = ql_blank(list.at + 1, list.end); p < list.end && *p == '{'; p = ql_blank(p, list.end)) {
		ql_text cam = { p, ql_skip(p, list.end) }, v, lens;
		double size2[2], place[12], centre[3], bend[8];
		p = cam.end;
		const int front = ql_is(cam, "SensorType", "OG01A");
		if (!front && !ql_is(cam, "SensorType", "OV7251")) continue;
		if (n == cap || !ql_find(cam, "Id", &v) || !ql_numbers(cam, "ImageSize", size2, 2) || !ql_numbers(cam, "DeviceFromCamera", place, 12)) break;
		if (!ql_find(cam, "Projection", &lens) || !ql_is(lens, "Model", "PinholeSymmetric") || !ql_numbers(lens, "Coefficients", centre, 3)) continue;
		if (!ql_find(cam, "Distortion", &lens) || !ql_numbers(lens, "Coefficients", bend, 8)) continue;
		ql_lens l = { .id = atoi(*v.at == '"' ? v.at + 1 : v.at), .front = front, .w = (int)size2[0], .h = (int)size2[1], .f = centre[0], .c = { centre[1], centre[2] }, .infrared = front ? 1 : QL_INFRARED };
		if (!(l.w > 1 && l.h > 1 && l.w <= 4096 && l.h <= 4096 && l.f > 0)) continue;
		if (!ql_is(lens, "Model", "Fisheye62") && !(ql_is(lens, "Model", "Fisheye62Lut") && ql_table(lens, &l))) continue;
		memcpy(l.k, bend, sizeof l.k);
		memcpy(l.p, bend + 6, sizeof l.p);
		for (int i = 0; i < 3; i++) { memcpy(l.R + 3 * i, place + 4 * i, 3 * sizeof(double)); l.t[i] = place[4 * i + 3]; }
		int at = n++;
		for (; at > 0 && (out[at - 1].front > l.front || (out[at - 1].front == l.front && out[at - 1].id > l.id)); at--) out[at] = out[at - 1];
		out[at] = l;
	}
	return n;
}

static double ql_bend(const ql_lens *l, double th)
{
	double s = th * th, sum = 0;
	for (int i = 5; i >= 0; i--) sum = (sum + l->k[i]) * s;
	return th * (1 + sum);
}

/* what the table adds to a pixel */
static void ql_fine(const ql_lens *l, double px, double py, double out[2])
{
	double x = fmin(fmax(px / l->step, 0), l->columns - 1.001), y = fmin(fmax(py / l->step, 0), l->rows - 1.001);
	int a = (int)x, b = (int)y;
	for (int i = 0; i < 2; i++) {
		const float *p = l->fine + 2 * (b * l->columns + a) + i, *q = p + 2 * l->columns;
		out[i] = (p[0] * (1 - x + a) + p[2] * (x - a)) * (1 - y + b) + (q[0] * (1 - x + a) + q[2] * (x - a)) * (y - b);
	}
}

/* pixel to the angle from the optical axis, split into x and y. 0 when the lens does not reach that pixel */
static int ql_angle(const ql_lens *l, double px, double py, double out[2])
{
	double fine[2] = { 0, 0 };
	for (int i = 0; l->fine && i < 12; i++) ql_fine(l, px - fine[0], py - fine[1], fine);
	double x = (px - fine[0] - l->c[0]) / l->f / l->infrared, y = (py - fine[1] - l->c[1]) / l->f / l->infrared, u = x, v = y;
	for (int i = 0; i < 20; i++) {
		double d = 2 * (u * l->p[0] + v * l->p[1]), r2 = u * u + v * v, nu = (x - r2 * l->p[0]) / (1 + d), nv = (y - r2 * l->p[1]) / (1 + d);
		u = nu;
		v = nv;
	}
	double r = hypot(u, v), lo = 0, hi = 0, last = 0;
	while (last < r && hi < 2.0) {
		double next = ql_bend(l, hi + 0.01);
		if (next <= last) break;
		lo = hi;
		hi += 0.01;
		last = next;
	}
	int ok = last >= r;
	for (int i = 0; ok && i < 40; i++) { double m = (lo + hi) / 2; if (ql_bend(l, m) < r) lo = m; else hi = m; }
	double th = (lo + hi) / 2;
	out[0] = r > 1e-12 ? u / r * th : 0;
	out[1] = r > 1e-12 ? v / r * th : 0;
	return ok;
}
#endif
