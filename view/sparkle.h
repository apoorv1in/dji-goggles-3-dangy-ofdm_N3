/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The switch "Sparkle filter": single blocks of a wrong brightness or colour (salt and pepper) are painted over, in a
 * picture that is good otherwise. Nothing else is touched, and a bad picture not at all.
 *
 * A block is a sparkle if its mean (or, luma, how much it varies inside) lies outside of what its neighbours have, and
 * outside of what this place and those around it had in the picture before, as that came. So what is new in the picture and
 * real is taken for one at most once, in its first picture. (The row above counts as it came, not as mended: else a mast that is
 * new in a column of blocks would lose its top, and then all of it.) A smooth patch between the neighbours is put there: nothing old is shown.
 *
 * With a weak signal most of the picture is broken; the neighbours are no help then, and mending would spoil what is left.
 * How much is broken is told twice, and the higher one counts: by the sparkles found, and by the blocks coded as no encoder
 * does (ofdm_row_odd). From SP_OFF of the picture on the rows stay as they came, until it is under SP_ON again. (Simulated,
 * with noise on the cells of three scenes: 15 % broken are 5.4 % found and 12.5 % odd; pure noise is 8 % and 15 %, so neither
 * falls below what turns it off however bad it gets.)
 *
 * The work is about the same for every row, whatever the picture is like and also while nothing is mended, so that the time a
 * picture takes does not jump: every block is compared; one unit in SP_ODD_OF of each row is looked at for impossible coding; and
 * there is a limit a row to the blocks looked at closer (SP_CLOSER) and to those painted over (SP_ROW).
 *
 * Works on a row just after it was decoded: nothing waits for it. Modes with 22 cells a luma block only (720p60, 540p60,
 * 540p90 crop): ofdm_row_odd knows no others, and without it a bad picture could not be told; the others stay as they came. */
#ifndef OFDM_SPARKLE_H
#define OFDM_SPARKLE_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "ofdm_blocks.h"
#include "ofdm_mode.h"

#ifndef SP_TUNE
#define SP_TUNE static const
#endif
SP_TUNE int SP_OFF = 150;           /* of 1000 luma blocks broken: from here on nothing is mended */
SP_TUNE int SP_ON = 100;            /* under this it is again */
SP_TUNE int SP_ROW = 12;            /* a row with more than 1/this of its blocks found (some 23 % broken): left as it came, as in a short burst */
SP_TUNE int SP_BY[3] = { 35, 30, 16 };           /* levels outside of the neighbours: mean of luma, its spread, mean of colour */
SP_TUNE int SP_BEFORE[3] = { 21, 18, 9 };     /* and outside of the picture before */
SP_TUNE int SP_ODD_BY[2] = { 4, 4 };               /* the same for a luma block that is coded as no encoder does */
#define SP_X_FOUND   28             /* of 10: broken blocks for one found */
#define SP_X_ODD     12             /* of 10: broken blocks for one coded impossibly */
#define SP_ROWS      32             /* the share is that of the last 32 rows: a third of a 720p60 picture */
#define SP_ODD_OF    4              /* of a row's units one in this many is looked at for impossible coding, each time others */
#define SP_CLOSER    24             /* at most so many blocks a row are looked at closer, for the easier limit */
#define SP_GAP_US    45000u         /* longer since the picture before began: it is too old */
#define SP_PLANE     192            /* bytes a row of one plane of block values, the first of them at 8 */
enum { SP_Y, SP_SPREAD, SP_CB, SP_CR, SP_PLANES };

_Static_assert(8 + 2 * 72 + 17 <= SP_PLANE, "sp_find reads that far");      /* 72 units: 1152 pixels, more than any of these modes has */

typedef struct {
    uint8_t  *mem;
    uint8_t  *came[2];              /* rows of SP_PLANES planes as they came, of this picture and the one before by turns */
    uint32_t  drawn[2][OFDM_MAX_ROWS];      /* atomic: the picture that a row of came[] is of */
    uint32_t  bad[OFDM_MAX_ROWS];   /* atomic: of the row when last drawn: impossibly coded blocks << 16 | sparkles found */
    const ofdm_mode_t *mode;
    uint64_t  t_us;
    uint32_t  pic;
    int       off;                  /* atomic: too much is broken */
    uint32_t  mended, coloured;     /* atomic: blocks painted over since the start: luma; colour */
    uint32_t  rows, rows_off;       /* atomic: rows since the start; those of them left alone as too much was broken */
} sparkle_t;

static inline int sparkle_init(sparkle_t *k) {          /* < 0: no memory */
    memset(k, 0, sizeof *k);
    const size_t n = (size_t)OFDM_MAX_ROWS * SP_PLANES * SP_PLANE;
    k->mem = (uint8_t *)calloc(2, n);
    if (!k->mem) return -1;
    k->came[0] = k->mem; k->came[1] = k->mem + n;
    k->pic = 4;
    return 0;
}
static inline void sparkle_free(sparkle_t *k) { free(k->mem); memset(k, 0, sizeof *k); }

/* Before each picture, by one thread. t_us: when it began to come */
static inline void sparkle_begin(sparkle_t *k, const ofdm_mode_t *mode, uint64_t t_us) {
    const int next = k->mode == mode && t_us - k->t_us < SP_GAP_US;
    k->pic += next ? 1u : 3u;                           /* 3: nothing is of the picture before */
    if (k->pic < 4u) { k->pic = 4u; memset(k->drawn, 0, sizeof k->drawn); }
    if (k->mode != mode) { memset(k->bad, 0, sizeof k->bad); k->off = 0; }
    k->mode = mode;
    k->t_us = t_us;
}

/* The values of a row's blocks: n blocks of 8 x 8 (mean and mean distance from it); u colour blocks of 8 x 4, Cb and Cr.
 * Of every second line only: half the work, and as many sparkles are found */
#ifndef SP_STEP
#define SP_STEP 2
#endif
static inline void sp_values(const uint8_t *y, const uint8_t *uv, int stride, int n, uint8_t *m, uint8_t *v, uint8_t *cb, uint8_t *cr) {
    enum { Y_N = 64 / SP_STEP, C_N = 32 / SP_STEP };
    int i = 0;
#if defined(__aarch64__) && SP_STEP == 2
    for (; i + 4 <= n; i += 4) {                        /* 4 blocks: 32 pixels of a line */
        const uint8_t *const p = y + 8 * i;
        uint8x16_t a[4], b[4];
        uint16x8_t s = vdupq_n_u16(0), t = s, d = s, e = s;
        for (int l = 0; l < 4; l++) {
            a[l] = vld1q_u8(p + 2 * l * stride); b[l] = vld1q_u8(p + 2 * l * stride + 16);
            s = vpadalq_u8(s, a[l]); t = vpadalq_u8(t, b[l]);
        }
        s = vpaddq_u16(s, t); s = vpaddq_u16(s, s);
        const uint8x8_t c = vrshrn_n_u16(s, 5);
        const uint8x16_t ca = vcombine_u8(vdup_lane_u8(c, 0), vdup_lane_u8(c, 1)), cd = vcombine_u8(vdup_lane_u8(c, 2), vdup_lane_u8(c, 3));
        for (int l = 0; l < 4; l++) { d = vpadalq_u8(d, vabdq_u8(a[l], ca)); e = vpadalq_u8(e, vabdq_u8(b[l], cd)); }
        d = vpaddq_u16(d, e); d = vpaddq_u16(d, d);
        uint8_t o[8];
        vst1_u8(o, c); memcpy(m + i, o, 4);
        vst1_u8(o, vrshrn_n_u16(d, 5)); memcpy(v + i, o, 4);
    }
#endif
    for (; i < n; i++) {
        const uint8_t *const p = y + 8 * i;
        int s = Y_N / 2, d = Y_N / 2;
        for (int l = 0; l < 8; l += SP_STEP) for (int x = 0; x < 8; x++) s += p[l * stride + x];
        m[i] = (uint8_t)(s / Y_N);
        for (int l = 0; l < 8; l += SP_STEP) for (int x = 0; x < 8; x++) d += abs(p[l * stride + x] - m[i]);
        v[i] = (uint8_t)(d / Y_N);
    }
    int u = 0;
#if defined(__aarch64__) && SP_STEP == 2
    for (; u + 4 <= n / 2; u += 4) {
        const uint8_t *const p = uv + 16 * u;
        const uint8x16x4_t a = vld1q_u8_x4(p), b = vld1q_u8_x4(p + 2 * stride);
#define SP_BOTH(W, I) vpaddq_u16(vpadalq_u8(vpaddlq_u8(W(a.val[I], a.val[(I) + 1])), W(b.val[I], b.val[(I) + 1])), \
                                 vpadalq_u8(vpaddlq_u8(W(a.val[(I) + 2], a.val[(I) + 3])), W(b.val[(I) + 2], b.val[(I) + 3])))
        const uint16x8_t s = SP_BOTH(vuzp1q_u8, 0), t = SP_BOTH(vuzp2q_u8, 0);
#undef SP_BOTH
        const uint8x8_t c = vrshrn_n_u16(vpaddq_u16(s, t), 4);
        uint8_t o[8];
        vst1_u8(o, c); memcpy(cb + u, o, 4); memcpy(cr + u, o + 4, 4);
    }
#endif
    for (; u < n / 2; u++) {
        const uint8_t *const p = uv + 16 * u;
        int s = C_N / 2, t = C_N / 2;
        for (int l = 0; l < 4; l += SP_STEP) for (int x = 0; x < 16; x += 2) { s += p[l * stride + x]; t += p[l * stride + x + 1]; }
        cb[u] = (uint8_t)(s / C_N); cr[u] = (uint8_t)(t / C_N);
    }
}

#define SP_MAX(A, B) ((A) > (B) ? (A) : (B))
#define SP_MIN(A, B) ((A) < (B) ? (A) : (B))
/* Bytes o[0..n): how far v is outside of its neighbours left, right and above (a, NULL: not there), or, if that is less, how
 * far plus `slack` outside of the three rows p, q, r of the picture before; 0: not. low 0: only what is above them counts.
 * (All rows can be read from -1 to n + 16, and o written to n + 15. The compiler does not make vectors of the plain way.) */
static inline void sp_find(const uint8_t *v, const uint8_t *a, const uint8_t *p, const uint8_t *q, const uint8_t *r, int n, int slack, int low, uint8_t *restrict o) {
    if (!a) a = v;                                      /* (v's own value there is no neighbour: put right below) */
    const int self = a == v;
    const uint8_t b = (uint8_t)slack, lo_on = low ? 255 : 0;
    int i = 0;
#if defined(__aarch64__)
    const uint8x16_t bb = vdupq_n_u8(b), on = vdupq_n_u8(lo_on);
    for (; i < n; i += 16) {
        const uint8x16_t l = vld1q_u8(v + i - 1), g = vld1q_u8(v + i + 1), x = vld1q_u8(v + i), c = self ? l : vld1q_u8(a + i);
        const uint8x16_t al = vld1q_u8(a + i - 1), ag = vld1q_u8(a + i + 1);
        const uint8x16_t hi = vmaxq_u8(vmaxq_u8(vmaxq_u8(l, g), vmaxq_u8(al, ag)), c), lo = vminq_u8(vminq_u8(vminq_u8(l, g), vminq_u8(al, ag)), c);
        uint8x16_t ph = vld1q_u8(q + i), pl = ph;
#define SP_ALSO(P) do { const uint8x16_t w_ = vld1q_u8(P); ph = vmaxq_u8(ph, w_); pl = vminq_u8(pl, w_); } while (0)
        SP_ALSO(p + i - 1); SP_ALSO(p + i); SP_ALSO(p + i + 1); SP_ALSO(q + i - 1); SP_ALSO(q + i + 1);
        SP_ALSO(r + i - 1); SP_ALSO(r + i); SP_ALSO(r + i + 1);
#undef SP_ALSO
        const uint8x16_t upp = vqsubq_u8(x, ph), dnp = vqsubq_u8(pl, x);
        const uint8x16_t u2 = vminq_u8(vqsubq_u8(x, hi), vandq_u8(vqaddq_u8(upp, bb), vtstq_u8(upp, upp)));
        const uint8x16_t d2 = vminq_u8(vqsubq_u8(lo, x), vandq_u8(vqaddq_u8(dnp, bb), vtstq_u8(dnp, dnp)));
        vst1q_u8(o + i, vmaxq_u8(u2, vandq_u8(d2, on)));
    }
#endif
    for (; i < n; i++) {
        const uint8_t l = v[i - 1], g = v[i + 1], c = self ? l : a[i];
        const uint8_t h0 = SP_MAX(l, g), h1 = SP_MAX(a[i - 1], a[i + 1]), l0 = SP_MIN(l, g), l1 = SP_MIN(a[i - 1], a[i + 1]);
        const uint8_t h2 = SP_MAX(h0, h1), l2 = SP_MIN(l0, l1), hi = SP_MAX(h2, c), lo = SP_MIN(l2, c);
        const uint8_t h3 = SP_MAX(p[i - 1], p[i]), h4 = SP_MAX(p[i + 1], q[i - 1]), h5 = SP_MAX(q[i], q[i + 1]), h6 = SP_MAX(r[i - 1], r[i]);
        const uint8_t l3 = SP_MIN(p[i - 1], p[i]), l4 = SP_MIN(p[i + 1], q[i - 1]), l5 = SP_MIN(q[i], q[i + 1]), l6 = SP_MIN(r[i - 1], r[i]);
        const uint8_t h7 = SP_MAX(h3, h4), h8 = SP_MAX(h5, h6), h9 = SP_MAX(h7, h8), ph = SP_MAX(h9, r[i + 1]);
        const uint8_t l7 = SP_MIN(l3, l4), l8 = SP_MIN(l5, l6), l9 = SP_MIN(l7, l8), pl = SP_MIN(l9, r[i + 1]);
        const uint8_t x = v[i];
        /* how far outside, 0 inside: x - min(x, hi) */
        const uint8_t up = (uint8_t)(x - SP_MIN(x, hi)), upp = (uint8_t)(x - SP_MIN(x, ph));
        const uint8_t dn = (uint8_t)(SP_MAX(x, lo) - x), dnp = (uint8_t)(SP_MAX(x, pl) - x);
        const uint8_t u1 = upp ? (uint8_t)SP_MIN(upp, 255 - b) + b : 0, d1 = dnp ? (uint8_t)SP_MIN(dnp, 255 - b) + b : 0;
        const uint8_t u2 = SP_MIN(up, u1), d2 = (uint8_t)(SP_MIN(dn, d1) & lo_on);
        o[i] = SP_MAX(u2, d2);
    }
}
static inline void sp_margin(uint8_t *v, int n) { v[-1] = v[1]; v[n] = v[n - 2]; }     /* a row's ends: the block on the other side */

static const uint8_t SP_FROM_L[8] = { 15, 13, 11, 9, 7, 5, 3, 1 }, SP_FROM_R[8] = { 1, 3, 5, 7, 9, 11, 13, 15 };
static inline void sp_blend(uint8_t *p, int l, int r) {         /* 8 pixels from l to r */
#if defined(__aarch64__)
    vst1_u8(p, vrshrn_n_u16(vmlal_u8(vmull_u8(vdup_n_u8((uint8_t)l), vld1_u8(SP_FROM_L)), vdup_n_u8((uint8_t)r), vld1_u8(SP_FROM_R)), 4));
#else
    for (int x = 0; x < 8; x++) p[x] = (uint8_t)((l * SP_FROM_L[x] + r * SP_FROM_R[x] + 8) >> 4);
#endif
}
/* a luma block between the pixels left (l) and right (r) of it, softened along the edge; one of them may be NULL */
static inline void sp_paint(uint8_t *p, int stride, const uint8_t *l, const uint8_t *r) {
    if (!l) l = r;
    if (!r) r = l;
#define SP_SOFT(Q, Y) ((Q[((Y) ? (Y) - 1 : 0) * stride] + 2 * Q[(Y) * stride] + Q[((Y) < 7 ? (Y) + 1 : 7) * stride] + 2) >> 2)
    int a[8], b[8];
    for (int y = 0; y < 8; y++) { a[y] = SP_SOFT(l, y); b[y] = SP_SOFT(r, y); }
#undef SP_SOFT
    for (int y = 0; y < 8; y++) sp_blend(p + y * stride, a[y], b[y]);
}

/* what is broken of the picture down to `row`, of 1000 luma blocks */
static inline int sp_broken(const sparkle_t *k, int row) {
    const int rows = k->mode->rows, units = k->mode->units;
    unsigned odd = 0, found = 0;
    for (int g = 0, i = row; g < SP_ROWS; g++) {
        const uint32_t b = __atomic_load_n(&k->bad[i], __ATOMIC_RELAXED);
        odd += b >> 16; found += b & 0xffffu;
        if (--i < 0) i = rows - 1;
    }
    odd *= SP_X_ODD * SP_ODD_OF; found *= SP_X_FOUND;
    return (int)((odd > found ? odd : found) * 100u / (unsigned)(SP_ROWS * 2 * units));
}

/* The row `row`, decoded from row_cells: 8 lines of luma at y, 4 of Cb, Cr at uv, changed in place. Different rows may be done
 * at the same time; the row above should be done before (it counts only if it is). */
static inline void sparkle_row(sparkle_t *k, const uint8_t *cells, size_t n_cells, int row, uint8_t *y, uint8_t *uv, int stride) {
    const ofdm_mode_t *const m = k->mode;
    if (!m || m->unit.luma != 22 || m->units > 72 || row < 0 || row >= m->rows) return;
    const int units = m->units, n = 2 * units, now = (int)(k->pic & 1u);
    __atomic_fetch_add(&k->rows, 1u, __ATOMIC_RELAXED);
    if (n_cells < ofdm_mode_row_cells(m)) return;           /* cut short: as it came, and nobody is to look at it */
    unsigned odd = 0;
    for (int u = (int)(((unsigned)row + k->pic) % SP_ODD_OF); u < units; u += SP_ODD_OF)
        odd += (unsigned)ofdm_luma_odd(m, cells + (size_t)u * 62u) + (unsigned)ofdm_luma_odd(m, cells + (size_t)u * 62u + 22u);
    const size_t line = (size_t)SP_PLANES * SP_PLANE, at = (size_t)row * line + 8u;
    uint8_t *const v = k->came[now] + at;
    const uint8_t *const was = k->came[!now] + at;
#define SP_OF(P, W) ((P) + (W) * SP_PLANE)
    sp_values(y, uv, stride, n, SP_OF(v, SP_Y), SP_OF(v, SP_SPREAD), SP_OF(v, SP_CB), SP_OF(v, SP_CR));
    for (int w = 0; w < SP_PLANES; w++) sp_margin(SP_OF(v, w), w < SP_CB ? n : units);
#define SP_THERE(T, R, P) (__atomic_load_n(&k->drawn[T][R], __ATOMIC_ACQUIRE) == (P))
    const int up = row ? row - 1 : row + 1, down = row + 1 < m->rows ? row + 1 : row - 1;
    int f = 0, fc = 0, was_off = __atomic_load_n(&k->off, __ATOMIC_RELAXED);
    if (SP_THERE(!now, row, k->pic - 1u) && SP_THERE(!now, up, k->pic - 1u) && SP_THERE(!now, down, k->pic - 1u)) {
        const ptrdiff_t dp = (ptrdiff_t)(up - row) * (ptrdiff_t)line, dn = (ptrdiff_t)(down - row) * (ptrdiff_t)line;
        const uint8_t *const top = row && SP_THERE(now, row - 1, k->pic) ? v - line : NULL;
        uint8_t o[SP_PLANES][SP_PLANE];
        for (int w = 0; w < SP_PLANES; w++) {
            const int t = w < SP_CB ? w : 2;
            sp_find(SP_OF(v, w), top ? SP_OF(top, w) : NULL, SP_OF(was + dp, w), SP_OF(was, w), SP_OF(was + dn, w), w < SP_CB ? n : units,
                    SP_BY[t] - SP_BEFORE[t], w != SP_SPREAD, o[w]);
        }
        unsigned mended = 0, coloured = 0;
        uint8_t most = 0, most_c = 0;                       /* nearly every row of a good picture has nothing */
        for (int i = 0; i < n; i++) { const uint8_t a = SP_MAX(o[SP_Y][i], o[SP_SPREAD][i]); most = SP_MAX(most, a); }
        for (int u = 0; u < units; u++) { const uint8_t a = SP_MAX(o[SP_CB][u], o[SP_CR][u]); most_c = SP_MAX(most_c, a); }
        int closer = SP_CLOSER;
        if (most > SP_MIN(SP_ODD_BY[0], SP_ODD_BY[1])) for (int i = 0; i < n; i++) {
            const int a = o[SP_Y][i], b = o[SP_SPREAD][i];
            int is = a > SP_BY[0] || b > SP_BY[1];
            if (!is && (a > SP_ODD_BY[0] || b > SP_ODD_BY[1]) && closer-- > 0) is = ofdm_luma_odd(m, cells + (size_t)(i >> 1) * 62u + 22u * (unsigned)(i & 1));
            o[SP_Y][i] = (uint8_t)is; o[SP_SPREAD][i] = 0;
            f += is;
        }
        if (most_c > SP_BY[2]) for (int u = 0; u < units; u++) for (int c = SP_CB; c <= SP_CR; c++) fc += o[c][u] = o[c][u] > SP_BY[2];
        __atomic_store_n(&k->bad[row], odd << 16 | (uint32_t)f, __ATOMIC_RELAXED);
        const int off = sp_broken(k, row) >= (was_off ? SP_ON : SP_OFF);
        if (off != was_off) __atomic_store_n(&k->off, off, __ATOMIC_RELAXED);
        was_off = off;
        if (!off && f && f * SP_ROW <= n) {
            for (int i = 0; i < n; i++) {
                if (!o[SP_Y][i]) continue;
                const int right = i + 1 < n && !o[SP_Y][i + 1];     /* (the one on the left was mended) */
                if (!i && !right) continue;
                uint8_t *const p = y + 8 * i;
                sp_paint(p, stride, i ? p - 1 : NULL, right ? p + 8 : NULL);
                mended++;
            }
        }
        if (!off && fc && f * SP_ROW <= n && fc * SP_ROW <= 2 * units) {
            for (int c = 0; c < 2; c++) {
                uint8_t cs[SP_PLANE];                       /* the row's values as mended */
                memcpy(cs, SP_OF(v, SP_CB + c), (size_t)units);
                for (int u = 0; u < units; u++) {
                    if (!o[SP_CB + c][u]) continue;
                    const int right = u + 1 < units && !o[SP_CB + c][u + 1];
                    if (!u && !right) continue;
                    const int l = u ? cs[u - 1] : cs[1], r = right ? cs[u + 1] : l;
                    cs[u] = (uint8_t)((l + r + 1) / 2);
                    uint8_t e[8];
                    sp_blend(e, l, r);
                    for (int i = 0; i < 4; i++) for (int x = 0; x < 8; x++) uv[i * stride + 16 * u + 2 * x + c] = e[x];
                    coloured++;
                }
            }
        }
        if (mended) __atomic_fetch_add(&k->mended, mended, __ATOMIC_RELAXED);
        if (coloured) __atomic_fetch_add(&k->coloured, coloured, __ATOMIC_RELAXED);
    }
    else __atomic_store_n(&k->bad[row], odd << 16, __ATOMIC_RELAXED);
    if (was_off) __atomic_fetch_add(&k->rows_off, 1u, __ATOMIC_RELAXED);
#undef SP_THERE
#undef SP_OF
    __atomic_store_n(&k->drawn[now][row], k->pic, __ATOMIC_RELEASE);
}

#endif
