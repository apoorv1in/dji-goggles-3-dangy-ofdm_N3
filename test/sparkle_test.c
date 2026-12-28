/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The switch "Sparkle filter" (view/sparkle.h), on pictures coded as a camera does and with noise on their cells:
 *   cc -O2 -std=gnu11 -Wall -Wextra -Iview -Itest -o t test/sparkle_test.c view/ofdm_blocks.c view/ofdm_tables.c -lm && ./t */
#include <stdio.h>
#include "sparkle.h"
#include "host/encode720.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define W 960
#define H 720
#define ROW 3720
typedef struct { uint8_t y[W * H], uv[W * H / 2]; } pic_t;
static uint8_t cells[90 * ROW + 96];
static pic_t src, clean, came, shown;
static unsigned long long rnd = 88172645463325252ull;
static uint64_t t_us;

/* sky, ground with some grain, a few masts and a road, moving on by `at` pixels */
static void scene(int at) {
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const int u = x + at, grain = (u * 7 + y * 13) % 11 + (u / 3 * 5 + y / 2 * 3) % 7;
        int v = y < 300 ? 190 - y / 6 : 90 + grain * 3 + (y - 300) / 10;
        if (u % 300 < 12 && y > 120 && y < 420) v = 40;
        if (abs((u % 960) - 480 - (y - 300) / 2) < 30 && y >= 300) v = 170;
        src.y[y * W + x] = (uint8_t)v;
    }
    for (int y = 0; y < H / 2; y++) for (int x = 0; x < W; x += 2) { src.uv[y * W + x] = y < 150 ? 160 : 110; src.uv[y * W + x + 1] = y < 150 ? 110 : 150; }
}
/* one picture through it, with noise; force < 0: as it is. Returns the blocks of luma that were changed */
static int run(sparkle_t *k, int at, double sigma) {
    scene(at);
    en_picture(&OFDM_MODE_720P60, src.y, src.uv, cells);
    ofdm_decode_frame_nv12(&OFDM_MODE_720P60, cells, 90 * ROW, clean.y, clean.uv, W);
    if (sigma > 0) en_noise(cells, 90 * ROW, sigma, &rnd);
    ofdm_decode_frame_nv12(&OFDM_MODE_720P60, cells, 90 * ROW, came.y, came.uv, W);
    shown = came;
    sparkle_begin(k, &OFDM_MODE_720P60, t_us += 16667);
    for (int r = 0; r < 90; r++) sparkle_row(k, cells + r * ROW, ROW, r, shown.y + r * 8 * W, shown.uv + r * 4 * W, W);
    int n = 0;
    for (int b = 0; b < 10800; b++) {
        int d = 0;
        for (int i = 0; i < 8; i++) d |= memcmp(shown.y + (b / 120 * 8 + i) * W + b % 120 * 8, came.y + (b / 120 * 8 + i) * W + b % 120 * 8, 8);
        n += d != 0;
    }
    return n;
}
static double error(const pic_t *a) {
    double s = 0;
    for (int i = 0; i < W * H; i++) { const double d = a->y[i] - clean.y[i]; s += d * d; }
    for (int i = 0; i < W * H / 2; i++) { const double d = a->uv[i] - clean.uv[i]; s += d * d; }
    return s / (W * H);
}
static int broken(void) {
    int n = 0;
    for (int b = 0; b < 10800; b++) {
        int s = 0;
        for (int i = 0; i < 64; i++) { const int at = (b / 120 * 8 + i / 8) * W + b % 120 * 8 + i % 8, d = came.y[at] - clean.y[at]; s += d * d; }
        n += s > 64 * 400;
    }
    return n;
}

int main(void) {
    ofdm_blocks_init();
    sparkle_t k;
    CHECK(sparkle_init(&k) == 0);

    /* the test's own coder: what comes back is what went in, and nothing of it is coded impossibly */
    int most = 0;
    unsigned odd = 0;
    for (int i = 0; i < 6; i++) {
        const int n = run(&k, 4 * i, 0);
        most = n > most ? n : most;
        for (int r = 0; r < 90; r++) odd += ofdm_row_odd(&OFDM_MODE_720P60, cells + r * ROW, ROW);
    }
    double e = 0;
    for (int i = 0; i < W * H; i++) e += (src.y[i] - clean.y[i]) * (src.y[i] - clean.y[i]);
    CHECK(e / (W * H) < 60 && !odd);
    CHECK(most <= 5 && !k.rows_off);                        /* a good picture is left alone */

    /* some sparkles: most of the error goes, and it is on; much: fully off, and on again afterwards */
    static const struct { double sigma; int on; } N[] = { { 0.36, 1 }, { 0.42, 1 }, { 0.60, 0 }, { 1.0, 0 }, { 5.0, 0 }, { 0.38, 1 } };
    for (unsigned q = 0; q < sizeof N / sizeof *N; q++) {
        double was = 0, is = 0;
        int touched = 0, bad = 0;
        for (int i = 0; i < 12; i++) {
            const int n = run(&k, 24 + 4 * i, N[q].sigma);
            if (i < 3) continue;                            /* (it changes over within a picture or two) */
            was += error(&came); is += error(&shown); touched += n; bad += broken();
        }
        printf("noise %.2f: %4.1f %% broken, error %7.1f -> %7.1f, %5.1f blocks a picture painted over\n", N[q].sigma, bad / 972.0, was / 9, is / 9, touched / 9.0);
        if (N[q].on) CHECK(is < 0.6 * was && touched);
        else CHECK(!touched && is == was);
    }

    /* a short burst: a few rows of noise in a good picture stay as they came, but for the odd one of them */
    for (int i = 0; i < 3; i++) run(&k, 0, 0);
    scene(0); en_picture(&OFDM_MODE_720P60, src.y, src.uv, cells); en_noise(cells + 40 * ROW, 6 * ROW, 3.0, &rnd);
    ofdm_decode_frame_nv12(&OFDM_MODE_720P60, cells, 90 * ROW, came.y, came.uv, W); shown = came;
    sparkle_begin(&k, &OFDM_MODE_720P60, t_us += 16667);
    const uint32_t m0 = k.mended;
    for (int r = 0; r < 90; r++) sparkle_row(&k, cells + r * ROW, ROW, r, shown.y + r * 8 * W, shown.uv + r * 4 * W, W);
    printf("burst of 6 rows: %u of its 720 blocks painted over\n", k.mended - m0);
    CHECK(k.mended - m0 < 72);

    /* something real and new, a light in the sky: gone for its first picture at most */
    for (int i = 0; i < 3; i++) run(&k, 0, 0);
    for (int i = 0; i < 3; i++) {
        scene(0);
        for (int y = 80; y < 88; y++) memset(src.y + y * W + 400 + 3 * i, 255, 8);
        en_picture(&OFDM_MODE_720P60, src.y, src.uv, cells);
        ofdm_decode_frame_nv12(&OFDM_MODE_720P60, cells, 90 * ROW, came.y, came.uv, W); shown = came;
        sparkle_begin(&k, &OFDM_MODE_720P60, t_us += 16667);
        for (int r = 0; r < 90; r++) sparkle_row(&k, cells + r * ROW, ROW, r, shown.y + r * 8 * W, shown.uv + r * 4 * W, W);
        if (i) CHECK(shown.y[84 * W + 405 + 3 * i] > 220 && !memcmp(shown.y + 80 * W, came.y + 80 * W, 8 * W));
        else CHECK(shown.y[84 * W + 405] < 200);
    }

    /* after a gap nothing is of the picture before: as it came. A row cut short and a mode it does not know: too */
    t_us += 1000000;
    CHECK(run(&k, 0, 0.38) == 0);
    CHECK(run(&k, 0, 0.38) > 0);
    shown = came;
    const pic_t *const same = &came;
    sparkle_begin(&k, &OFDM_MODE_720P60, t_us += 16667);
    for (int r = 0; r < 90; r++) sparkle_row(&k, cells + r * ROW, ROW - 1, r, shown.y + r * 8 * W, shown.uv + r * 4 * W, W);
    CHECK(!memcmp(&shown, same, sizeof shown));
    for (int i = 0; i < 3; i++) {
        sparkle_begin(&k, &OFDM_MODE_960X720P60, t_us += 16667);
        for (int r = 0; r < 90; r++) sparkle_row(&k, cells + r * ROW, ROW, r, shown.y + r * 8 * W, shown.uv + r * 4 * W, W);
    }
    CHECK(!memcmp(&shown, same, sizeof shown));

    sparkle_free(&k);
    puts(fails ? "sparkle: FAILED" : "sparkle: all good");
    return fails != 0;
}
