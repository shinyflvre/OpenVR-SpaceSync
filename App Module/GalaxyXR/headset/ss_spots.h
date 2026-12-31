/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef SS_SPOTS_H
#define SS_SPOTS_H
#include <stdint.h>
#if defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#define SS_NEON 1
#elif defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define SS_SSE2 1
#endif

#define SS_MAX_RUNS 6000
#define SS_MAX_SPOTS 64
#define SS_MAX_BOX 4096

enum { SS_SAT = 1, SS_BIG = 2, SS_EDGE = 4, SS_NEAR = 8 };

typedef struct {
  float x, y;
  uint32_t flux;
  uint16_t area, sat;
  uint8_t peak, back, flags, pad;
} ss_spot;

typedef struct { int t_low, t_sat, big_px, min_px, min_contrast; } ss_cfg;
typedef struct { uint16_t y, x0, x1; uint16_t lab; } ss_run;
typedef struct {
  ss_run lo[SS_MAX_RUNS], hi[SS_MAX_RUNS];
  uint16_t par[SS_MAX_RUNS], id[SS_MAX_RUNS];
  uint16_t hpar[SS_MAX_RUNS], hn[SS_MAX_RUNS], own[SS_MAX_RUNS];
  uint16_t cores[SS_MAX_RUNS], most[SS_MAX_RUNS];
  struct { int x0, y0, x1, y1, n, sat, pk; } box[SS_MAX_SPOTS];
  int overflow;
} ss_work;

static int ss_root(uint16_t *p, int i) {
  while (p[i] != i) { p[i] = p[p[i]]; i = p[i]; }
  return i;
}

static int ss_any64(const uint8_t *p, int t) {
#if defined(SS_NEON)
  uint8x16_t m = vmaxq_u8(vmaxq_u8(vld1q_u8(p), vld1q_u8(p + 16)), vmaxq_u8(vld1q_u8(p + 32), vld1q_u8(p + 48)));
  return vmaxvq_u8(m) >= t;
#elif defined(SS_SSE2)
  __m128i a = _mm_max_epu8(_mm_loadu_si128((const __m128i *)p), _mm_loadu_si128((const __m128i *)(p + 16)));
  __m128i b = _mm_max_epu8(_mm_loadu_si128((const __m128i *)(p + 32)), _mm_loadu_si128((const __m128i *)(p + 48)));
  __m128i m = _mm_max_epu8(a, b), v = _mm_set1_epi8((char)t);
  return _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_max_epu8(m, v), m)) != 0;
#else
  for (int i = 0; i < 64; i++) if (p[i] >= t) return 1;
  return 0;
#endif
}

static void ss_join(ss_run *r, int n, uint16_t *par) {
  int prev = 0, cur = 0;
  for (int i = 0; i < n; i++) par[i] = (uint16_t)i;
  while (cur < n) {
    int y = r[cur].y, end = cur;
    while (end < n && r[end].y == y) end++;
    while (prev < cur && r[prev].y < y - 1) prev++;
    int a = prev;
    for (int b = cur; b < end; b++) {
      while (a < cur && r[a].x1 < r[b].x0) a++;
      for (int c = a; c < cur && r[c].x0 <= r[b].x1; c++) {
        int p = ss_root(par, c), q = ss_root(par, b);
        if (p != q) { if (p < q) par[q] = (uint16_t)p; else par[p] = (uint16_t)q; }
      }
    }
    prev = cur; cur = end;
  }
}

static int ss_find(const uint8_t *img, int w, int h, int stride, const ss_cfg *c, ss_work *k, ss_spot *out, int cap) {
  int nl = 0, nh = 0, ns = 0;
  if (cap > SS_MAX_SPOTS) cap = SS_MAX_SPOTS;
  k->overflow = 0;
  for (int y = 0; y < h && !k->overflow; y++) {
    const uint8_t *row = img + (long)y * stride;
    int open = -1, hopen = -1;
    for (int x = 0; x < w;) {
      if (open < 0 && w - x >= 64 && !ss_any64(row + x, c->t_low)) { x += 64; continue; }
      int e = w - x >= 64 ? x + 64 : w;
      for (; x < e; x++) {
        int v = row[x];
        if (v >= c->t_low) { if (open < 0) open = x; }
        else if (open >= 0) {
          if (nl == SS_MAX_RUNS) { k->overflow = 1; break; }
          k->lo[nl].y = (uint16_t)y; k->lo[nl].x0 = (uint16_t)open; k->lo[nl++].x1 = (uint16_t)x; open = -1;
        }
        if (v >= c->t_sat) { if (hopen < 0) hopen = x; }
        else if (hopen >= 0) {
          if (nh == SS_MAX_RUNS) { k->overflow = 1; break; }
          k->hi[nh].y = (uint16_t)y; k->hi[nh].x0 = (uint16_t)hopen; k->hi[nh++].x1 = (uint16_t)x; hopen = -1;
        }
      }
      if (k->overflow) break;
    }
    if (open >= 0 && nl < SS_MAX_RUNS) { k->lo[nl].y = (uint16_t)y; k->lo[nl].x0 = (uint16_t)open; k->lo[nl++].x1 = (uint16_t)w; }
    if (hopen >= 0 && nh < SS_MAX_RUNS) { k->hi[nh].y = (uint16_t)y; k->hi[nh].x0 = (uint16_t)hopen; k->hi[nh++].x1 = (uint16_t)w; }
  }

  ss_join(k->hi, nh, k->hpar);
  ss_join(k->lo, nl, k->par);
  for (int i = 0; i < nh; i++) k->hn[i] = 0;
  for (int i = 0; i < nl; i++) k->cores[i] = k->most[i] = 0;
  for (int i = 0; i < nh; i++) { int q = ss_root(k->hpar, i), n = k->hn[q] + k->hi[i].x1 - k->hi[i].x0; k->hn[q] = (uint16_t)(n > 65535 ? 65535 : n); }
  for (int i = 0, j = 0; i < nh; i++) {
    if (ss_root(k->hpar, i) != i) continue;
    while (j < nl && (k->lo[j].y < k->hi[i].y || (k->lo[j].y == k->hi[i].y && k->lo[j].x1 <= k->hi[i].x0))) j++;
    int g = j < nl ? ss_root(k->par, j) : 0;
    k->own[i] = (uint16_t)g;
    if (k->hn[i] >= 2) k->cores[g]++;
    if (k->hn[i] > k->most[g]) k->most[g] = k->hn[i];
  }
  for (int pass = 0; pass < 2; pass++) {
    ss_run *r = pass ? k->lo : k->hi;
    uint16_t *par = pass ? k->par : k->hpar;
    int n = pass ? nl : nh;
    for (int i = 0; i < n; i++) k->id[i] = 0xffff;
    for (int i = 0; i < n; i++) {
      int q = ss_root(par, i), s, g = pass ? q : k->own[q], whole = k->most[g] < 3 && k->cores[g] < 2;
      if (pass ? !whole : (whole || k->hn[q] < 2)) continue;
      if (k->id[q] == 0xffff) {
        if (ns == cap) { k->overflow = 1; continue; }
        k->id[q] = (uint16_t)ns;
        k->box[ns].x0 = w; k->box[ns].y0 = h; k->box[ns].x1 = k->box[ns].y1 = -1;
        k->box[ns].n = k->box[ns].sat = k->box[ns].pk = 0;
        ns++;
      }
      s = k->id[q];
      if (r[i].x0 < k->box[s].x0) k->box[s].x0 = r[i].x0;
      if (r[i].x1 - 1 > k->box[s].x1) k->box[s].x1 = r[i].x1 - 1;
      if (r[i].y < k->box[s].y0) k->box[s].y0 = r[i].y;
      if (r[i].y > k->box[s].y1) k->box[s].y1 = r[i].y;
      k->box[s].n += r[i].x1 - r[i].x0;
      const uint8_t *row = img + (long)r[i].y * stride;
      for (int x = r[i].x0; x < r[i].x1; x++) { if (row[x] > k->box[s].pk) k->box[s].pk = row[x]; k->box[s].sat += row[x] >= c->t_sat; }
    }
  }

  int m = 0;
  for (int s = 0; s < ns; s++) {
    int bx0 = k->box[s].x0 - 2, by0 = k->box[s].y0 - 2, bx1 = k->box[s].x1 + 2, by1 = k->box[s].y1 + 2, edge = 0, near_ = 0;
    if (k->box[s].n < c->min_px) continue;
    if (bx0 < 0) bx0 = 0, edge = 1;
    if (by0 < 0) by0 = 0, edge = 1;
    if (bx1 > w - 1) bx1 = w - 1, edge = 1;
    if (by1 > h - 1) by1 = h - 1, edge = 1;

    int hist[256], nb = 0, back = 0;
    for (int i = 0; i < 256; i++) hist[i] = 0;
    for (int x = bx0; x <= bx1; x++) { hist[img[(long)by0 * stride + x]]++; hist[img[(long)by1 * stride + x]]++; nb += 2; }
    for (int y = by0 + 1; y < by1; y++) { hist[img[(long)y * stride + bx0]]++; hist[img[(long)y * stride + bx1]]++; nb += 2; }
    for (int acc = 0; back < 255 && (acc += hist[back]) * 4 < nb; back++) {}
    if (k->box[s].pk - back < c->min_contrast) continue;
    double sw = 0, sx = 0, sy = 0;
    int huge = (bx1 - bx0 + 1) * (by1 - by0 + 1) > SS_MAX_BOX;
    if (huge) { sw = 255.0 * k->box[s].n; sx = sw * (bx0 + bx1) / 2; sy = sw * (by0 + by1) / 2; by1 = by0 - 1; }

    int rival[8], nr = 0;
    for (int o = 0; o < ns && nr < 8 && !huge; o++)
      if (o != s && k->box[o].x0 - 2 <= bx1 && k->box[o].x1 + 2 >= bx0 && k->box[o].y0 - 2 <= by1 && k->box[o].y1 + 2 >= by0)
        rival[nr++] = o, near_ = 1;
    for (int y = by0; y <= by1; y++) {
      const uint8_t *row = img + (long)y * stride;
      for (int x = bx0; x <= bx1; x++) {
        int v = row[x] - back;
        if (v <= 0) continue;
        if (nr) {
          int dx = x < k->box[s].x0 ? k->box[s].x0 - x : x > k->box[s].x1 ? x - k->box[s].x1 : 0;
          int dy = y < k->box[s].y0 ? k->box[s].y0 - y : y > k->box[s].y1 ? y - k->box[s].y1 : 0;
          int d = dx * dx + dy * dy, lost = 0;
          for (int o = 0; o < nr && !lost; o++) {
            int q = rival[o];
            int ex = x < k->box[q].x0 ? k->box[q].x0 - x : x > k->box[q].x1 ? x - k->box[q].x1 : 0;
            int ey = y < k->box[q].y0 ? k->box[q].y0 - y : y > k->box[q].y1 ? y - k->box[q].y1 : 0;
            lost = ex * ex + ey * ey < d;
          }
          if (lost) continue;
        }
        sw += v; sx += (double)v * x; sy += (double)v * y;
      }
    }
    if (sw <= 0) continue;
    ss_spot *o = &out[m++];
    o->x = (float)(sx / sw); o->y = (float)(sy / sw); o->flux = (uint32_t)sw;
    o->area = (uint16_t)(k->box[s].n > 65535 ? 65535 : k->box[s].n);
    o->sat = (uint16_t)(k->box[s].sat > 65535 ? 65535 : k->box[s].sat);
    o->peak = (uint8_t)k->box[s].pk; o->back = (uint8_t)back; o->pad = 0;
    o->flags = (uint8_t)((k->box[s].sat ? SS_SAT : 0) | (huge || k->box[s].n > c->big_px ? SS_BIG : 0) | (edge ? SS_EDGE : 0) | (near_ ? SS_NEAR : 0));
  }
  return m;
}
#endif
