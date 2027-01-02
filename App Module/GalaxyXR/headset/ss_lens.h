/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef SS_LENS_H
#define SS_LENS_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SS_PI 3.14159265358979323846
#define SS_WIN 1000

typedef struct {
	double f[2], c[2], k[6], off[2], axis[3], win[SS_WIN], rmax, t[3], R[9];
	int w, h;
} ss_lens;

typedef struct { const char *at, *end; } ss_text;

static const char *ss_skip(const char *p, const char *e)
{
	while (p < e) {
		if (*p == '#') while (p < e && *p != '\n') p++;
		else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',' || *p == ';') p++;
		else break;
	}
	return p;
}

static const char *ss_string_end(const char *p, const char *e)
{
	for (p++; p < e && *p != '"'; p++) if (*p == '\\' && p + 1 < e) p++;
	return p < e ? p + 1 : e;
}

static int ss_field(ss_text *in, ss_text *name, ss_text *value, int *block)
{
	const char *p = ss_skip(in->at, in->end), *e = in->end;
	if (p >= e) return 0;
	name->at = p;
	while (p < e && (*p == '_' || (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z'))) p++;
	name->end = p;
	if (name->at == name->end) return 0;
	p = ss_skip(p, e);
	if (p < e && *p == ':') p = ss_skip(p + 1, e);
	if (p >= e) return 0;
	*block = *p == '{';
	if (*block) {
		int depth = 0;
		value->at = p + 1;
		while (p < e) {
			if (*p == '"') { p = ss_string_end(p, e); continue; }
			if (*p == '{') depth++;
			if (*p == '}' && !--depth) break;
			p++;
		}
		if (p >= e) return 0;
		value->end = p++;
	} else if (*p == '"') {
		value->at = p + 1;
		p = ss_string_end(p, e);
		value->end = p - 1;
	} else {
		value->at = p;
		while (p < e && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '}' && *p != ',' && *p != ';') p++;
		value->end = p;
		if (value->at == value->end) return 0;
	}
	in->at = p;
	return 1;
}

static int ss_is(ss_text t, const char *s) { size_t n = strlen(s); return (size_t)(t.end - t.at) == n && !memcmp(t.at, s, n); }

static int ss_find_field(ss_text in, const char *want, int block, ss_text *out)
{
	ss_text name, value;
	int b;
	while (ss_field(&in, &name, &value, &b)) if (b == block && ss_is(name, want)) { *out = value; return 1; }
	return 0;
}

static double ss_number(ss_text in, const char *want)
{
	ss_text v;
	char s[64];
	if (!ss_find_field(in, want, 0, &v) || v.end - v.at >= (long)sizeof s) return 0;
	memcpy(s, v.at, v.end - v.at);
	s[v.end - v.at] = 0;
	return strtod(s, NULL);
}

static int ss_vector(ss_text in, const char *want, const char *const *names, int n, double *out)
{
	ss_text b;
	if (!ss_find_field(in, want, 1, &b)) return 0;
	for (int i = 0; i < n; i++) out[i] = ss_number(b, names[i]);
	return 1;
}

static int ss_named(ss_text in, const char *kind, const char *id, ss_text *out)
{
	ss_text name, value, v;
	int b;
	while (ss_field(&in, &name, &value, &b))
		if (b && ss_is(name, kind) && ss_find_field(value, "camera_id", 0, &v) && ss_is(v, id)) { *out = value; return 1; }
	return 0;
}

static double ss_spline(const double *k, double th)
{
	int s = (int)(th / (SS_PI / 6));
	if (s > 2) s = 2;
	double u = th / (SS_PI / 6) - s;
	double a = s ? k[2 * s - 2] : 0, da = s ? k[2 * s - 1] : 0, b = k[2 * s], db = k[2 * s + 1];
	return th * (1 + a + u * (da + u * ((3 * (b - a) - 2 * da - db) + u * (2 * (a - b) + da + db))));
}

static int ss_window(ss_lens *l, double radius, double thick, double index, double dist)
{
	if (!(radius > 0 && thick >= 0 && thick < radius && index >= 1 && dist > 0 && dist <= radius - thick / 2)) return 0;
	memset(l->win, 0, sizeof l->win);
	for (int i = 1; i < SS_WIN - 1; i++) {
		double c = -1 + 2.0 * i / (SS_WIN - 1), s = sqrt(fmax(0, 1 - c * c)), dx = c, dy = s, ox = 0, oy = 0;
		for (int side = 0; side < 2; side++) {
			double r = radius + (side ? 0.5 : -0.5) * thick, eta = side ? index : 1 / index, ex = ox + dist;
			double pr = ex * dx + oy * dy, disc = pr * pr - (ex * ex + oy * oy) + r * r;
			if (disc < 0) return 0;
			double go = -pr + sqrt(disc);
			ox += go * dx; oy += go * dy;
			double nx = (ox + dist) / r, ny = oy / r, inc = nx * dx + ny * dy, t2 = 1 - eta * eta * (1 - inc * inc);
			if (t2 < 0) return 0;
			double a = sqrt(t2) - eta * inc;
			dx = eta * dx + a * nx; dy = eta * dy + a * ny;
			double n = hypot(dx, dy);
			dx /= n; dy /= n;
		}
		double go = (1 - ox) / dx;
		l->win[i] = c - s * (ox + go * dx) / (oy + go * dy);
		if (!isfinite(l->win[i])) return 0;
	}
	return 1;
}

static int ss_lens_load(const char *text, size_t size, const char *id, ss_lens *l)
{
	static const char *const xy[] = { "x", "y" }, *const xyz[] = { "x", "y", "z" }, *const wxyz[] = { "w", "x", "y", "z" };
	static const char *const ks[] = { "k0", "k1", "k2", "k3", "k4", "k5" };
	ss_text all = { text, text + size }, cam, ext, pose, layer, win;
	double o[3], q[4];
	memset(l, 0, sizeof *l);
	if (!ss_named(all, "cameras", id, &cam) || !ss_named(all, "camera_extrinsics", id, &ext)) return 0;
	if (!ss_vector(cam, "calibrated_focal_length", xy, 2, l->f) || !ss_vector(cam, "calibrated_principal_point", xy, 2, l->c)) return 0;
	if (!ss_vector(cam, "distortion_fisheye_spline3", ks, 6, l->k) || !ss_vector(cam, "distortion_offset", xy, 2, l->off)) return 0;
	if (!ss_find_field(cam, "layered_distortion", 1, &layer) || !ss_find_field(layer, "curved_window", 1, &win) || !ss_vector(win, "center", xyz, 3, o)) return 0;
	if (!ss_find_field(ext, "frame_t_camera", 1, &pose) || !ss_vector(pose, "p", xyz, 3, l->t) || !ss_vector(pose, "q", wxyz, 4, q)) return 0;
	l->w = (int)ss_number(cam, "calibrated_width");
	l->h = (int)ss_number(cam, "calibrated_height");
	l->rmax = ss_number(cam, "max_valid_distorted_radius");
	double d = sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]), n = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (!(l->f[0] > 0 && l->f[1] > 0 && l->rmax > 0 && d > 0 && n > 0.5)) return 0;
	for (int i = 0; i < 3; i++) l->axis[i] = -o[i] / d;
	if (!ss_window(l, ss_number(win, "radius"), ss_number(win, "thickness"), ss_number(win, "refractive_index"), d)) return 0;
	double last = 0;
	for (int i = 1; i <= 1024; i++) { double r = ss_spline(l->k, (SS_PI / 2 - 1e-6) * i / 1024); if (!isfinite(r) || r <= last) return 0; last = r; }
	double w = q[0] / n, x = q[1] / n, y = q[2] / n, z = q[3] / n;
	double R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
	                2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
	                2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y) };
	memcpy(l->R, R, sizeof R);
	return 1;
}

static int ss_ray(const ss_lens *l, double px, double py, double out[3])
{
	double x = (px - l->c[0]) / l->f[0], y = (py - l->c[1]) / l->f[1], r = hypot(x, y), lo = 0, hi = SS_PI / 2 - 1e-6;
	int ok = r <= l->rmax;
	for (int i = 0; i < 45; i++) { double m = (lo + hi) / 2; if (ss_spline(l->k, m) < r) lo = m; else hi = m; }
	double s = r > 1e-9 ? tan((lo + hi) / 2) / r : 1;
	double d[3] = { x * s + l->off[0], y * s + l->off[1], 1 }, n = sqrt(d[0] * d[0] + d[1] * d[1] + 1);
	for (int i = 0; i < 3; i++) d[i] /= n;
	double pos = (d[0] * l->axis[0] + d[1] * l->axis[1] + d[2] * l->axis[2] + 1) * (SS_WIN - 1) / 2;
	pos = pos < 0 ? 0 : pos > SS_WIN - 1 ? SS_WIN - 1 : pos;
	int i = pos > SS_WIN - 2 ? SS_WIN - 2 : (int)pos;
	double b = l->win[i] + (pos - i) * (l->win[i + 1] - l->win[i]);
	for (int k = 0; k < 3; k++) d[k] -= b * l->axis[k];
	n = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	for (int k = 0; k < 3; k++) out[k] = d[k] / n;
	return ok;
}
#endif
