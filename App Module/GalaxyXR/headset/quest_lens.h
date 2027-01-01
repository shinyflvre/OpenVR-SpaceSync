/* SPDX-License-Identifier: AGPL-3.0-only */
/* The meaning of the calibration file and the infrared factor were learned from LHSync by CreoleVR (MIT), see NOTICE.md */
#ifndef SS_QUEST_LENS_H
#define SS_QUEST_LENS_H
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The lenses are measured in visible light. In the infrared of the base stations the image of an OV7251 is this much larger */
#define QL_INFRARED 1.00434

/* R and t place the camera in the head: x right, y up, z back, the same axes OpenVR uses */
typedef struct { int id, w, h; double f, c[2], k[6], p[2], R[9], t[3]; } ql_lens;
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

/* text has to end with a zero byte. Returns how many side cameras (OV7251, global shutter) were found, by rising id */
static int ql_load(const char *text, size_t size, ql_lens *out, int cap)
{
	ql_text all = { text, text + size }, list;
	int n = 0;
	if (!ql_find(all, "CameraCalibration", &list) || *list.at != '[') return 0;
	for (const char *p = ql_blank(list.at + 1, list.end); p < list.end && *p == '{'; p = ql_blank(p, list.end)) {
		ql_text cam = { p, ql_skip(p, list.end) }, v, lens;
		double size2[2], place[12], centre[3], bend[8];
		p = cam.end;
		if (!ql_is(cam, "SensorType", "OV7251")) continue;
		if (n == cap || !ql_find(cam, "Id", &v) || !ql_numbers(cam, "ImageSize", size2, 2) || !ql_numbers(cam, "DeviceFromCamera", place, 12)) return 0;
		if (!ql_find(cam, "Projection", &lens) || !ql_is(lens, "Model", "PinholeSymmetric") || !ql_numbers(lens, "Coefficients", centre, 3)) return 0;
		if (!ql_find(cam, "Distortion", &lens) || !ql_is(lens, "Model", "Fisheye62") || !ql_numbers(lens, "Coefficients", bend, 8)) return 0;
		ql_lens l = { .id = atoi(*v.at == '"' ? v.at + 1 : v.at), .w = (int)size2[0], .h = (int)size2[1], .f = centre[0], .c = { centre[1], centre[2] } };
		if (!(l.w > 1 && l.h > 1 && l.w <= 4096 && l.h <= 4096 && l.f > 0)) return 0;
		memcpy(l.k, bend, sizeof l.k);
		memcpy(l.p, bend + 6, sizeof l.p);
		for (int i = 0; i < 3; i++) { memcpy(l.R + 3 * i, place + 4 * i, 3 * sizeof(double)); l.t[i] = place[4 * i + 3]; }
		int at = n++;
		for (; at > 0 && out[at - 1].id > l.id; at--) out[at] = out[at - 1];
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

/* pixel to the angle from the optical axis, split into x and y. 0 when the lens does not reach that pixel */
static int ql_angle(const ql_lens *l, double px, double py, double out[2])
{
	double x = (px - l->c[0]) / l->f / QL_INFRARED, y = (py - l->c[1]) / l->f / QL_INFRARED, u = x, v = y;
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
