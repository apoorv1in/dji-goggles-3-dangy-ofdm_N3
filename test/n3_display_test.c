/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* cc -O2 -Iview test/n3_display_test.c -lm -o t && ./t
 * Also run with -include <zv300 generated tg_open_ofdm_contract.h>. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "../gen/tg_open_ofdm_contract.h"
#if !TG_PANEL_FIXED
/* The committed header is for G3. Use the N3 values of contract.json on a host. */
#undef TG_PANEL_FIXED
#undef TG_PANEL_KHZ
#undef TG_PANEL_H
#undef TG_PANEL_V
#undef TG_PANEL_BLANK
#define TG_PANEL_FIXED 1
#define TG_PANEL_KHZ 148500
#define TG_PANEL_H 2200
#define TG_PANEL_V 1125
#define TG_PANEL_BLANK 33
#endif
#include "display_sync.h"
#include "n3_follow.h"
#include "ofdm_mode.h"
#include "ofdm_tables.h"

static void near_us(double got, double expected) {
    assert(fabs(got - expected) < 2.0);
}

static void control(double period, int responds, int jitter) {
    const double T = BEAM_PERIOD, start = 1e8;
    genlock_t g = {0};
    beam_t b = {0};
    n3_follow_t s = {0};
    double refresh = start + 3920, ppm = 0;
    int ticks = 0;
    for (int i = 0; i < 60 * 150; i++) {
        /* Seven-frame 720p60 cadence, delayed callbacks and missing returns. */
        const double extra = jitter ? (i * 11 % 31) - (i % 7) * (1056.0 / 27.0) / 7.0 : 0;
        const double t = start + i * period + extra;
        if (!jitter || i % 23) beam_seen(&b, llround(refresh + (jitter ? (i % 41 ? i * 19 % 65 : 500) : 0)));
        sync_fixed_measure(&g, 16666.921, t, t + N3_TARGET - GL_AHEAD, 1);
        if (g.would > 0) g.req = N3_TARGET;
        const uint64_t now = llround(t + 9000);
        if (!(i % 3)) {
            const int a = n3_action(&s, &g, &b, now, 1, 1, 1);
            assert(a != N3_ALIGN);
            if (a == N3_TRACK) {
                const double was = ppm;
                ppm = n3_correct(&s, &g, b, now);
                if (s.failed) break;
                assert(fabs(ppm - was) <= N3_STEP + 1e-6 && fabs(ppm) <= N3_TRIM_MOST);
                assert(!b.own && !g.set && !g.lock);
                ticks++;
            }
        }
        refresh += T / (1.0 + (responds ? ppm : 0.0) * 1e-6);
    }
    assert(ticks > 100 && s.failed == !responds);
    if (responds) {
        assert(fabs(ppm - gl_fit(T, period)) < (jitter ? 10.0 : 1.0));
        assert(fabs(sync_fixed_phase(&g, &b) - N3_TARGET) < (jitter ? 100.0 : 2.0));
    }
}

static void acquisition(void) {
    const uint64_t now = 100000000;
    genlock_t g = { .T0 = BEAM_PERIOD, .t0 = now, .last = now, .req = N3_TARGET, .every = 1, .m = 6 };
    beam_t b = { .at = now - 100, .period = BEAM_PERIOD, .steady = BEAM_STEADY };
    n3_follow_t s = {0};
    assert(n3_allowed(-1, -1, REC_OFF) && n3_allowed(1, 0, REC_OFF));
    assert(!n3_allowed(0, -1, REC_OFF) && !n3_allowed(-1, 1, REC_OFF));
    assert(!n3_allowed(-1, -1, REC_RUNS) && !n3_allowed(1, 0, REC_WAITS));
    assert(n3_action(&s, &g, &b, now, 1, 0, 1) == N3_IDLE);
    assert(n3_action(&s, &g, &b, now, 1, 1, 0) == N3_ALIGN);
    assert(n3_action(&s, &g, &b, now, 1, 1, 1) == N3_IDLE);
    for (int delay = 0; delay < BEAM_PERIOD; delay += 215) {
        const double at = gl_sync(&g), first = n3_start(now, at, 0);
        const double e = n3_error(first + delay, at);
        const double next = n3_start(now + 145678, at, e);
        assert(next >= now + 145978 - 0.01 && next < now + 145978 + BEAM_PERIOD);
        near_us(n3_error(next + delay, at), 0);
    }
    s.aligned = 1;
    b.at = gl_sync(&g) - BEAM_PERIOD;
    assert(n3_action(&s, &g, &b, now, 1, 1, 0) == N3_IDLE);
    assert(n3_action(&s, &g, &b, now, 1, 1, 1) == N3_TRACK);
    assert(n3_action(&s, &g, &b, now, 0, 1, 1) == N3_IDLE);
    assert(n3_action(&s, &g, &b, now + 201000, 1, 1, 1) == N3_IDLE);
    assert(n3_action(&s, &g, &b, now + 2000000, 0, 1, 1) == N3_IDLE && s.attempted);
    assert(n3_action(&s, &g, &b, now + 9000000, 0, 1, 1) == N3_IDLE && !s.attempted);
    g.every = 2;
    assert(n3_action(&s, &g, &b, now, 1, 1, 1) == N3_TRACK);
    g.every = 3;
    assert(n3_action(&s, &g, &b, now, 1, 1, 1) == N3_IDLE);
    g.every = 1;
    g.b = 3.0;
    assert(n3_action(&s, &g, &b, now, 1, 1, 1) == N3_IDLE);
    g.b = 0;
    s.first = now - N3_WINDOW;
    b.at = now - 500;
    assert(n3_action(&s, &g, &b, now, 1, 1, 1) == N3_TRACK);
    assert(n3_action(&s, &g, &b, now, 1, 1, 0) == N3_IDLE);

    /* Recording/armed track-only (enabled=2): tracks without restarting the panel
     * or burning N3_WINDOW, and aligns cleanly once disarmed/recording stops (enabled=1). */
    s = (n3_follow_t){0};
    g.every = 2; g.req = 18250.0;
    for (uint64_t t = now; t <= now + 60000000u; t += 1000000u) {
        g.t0 = (double)t; g.last = (double)t; b.at = (double)t + 7760.0;
        assert(n3_action(&s, &g, &b, t, 1, 2, 1) == N3_TRACK && !s.first && !s.attempted);
    }
    g.t0 = now + 61000000u; g.last = g.t0; b.at = g.t0 + 7760.0;
    assert(n3_action(&s, &g, &b, (uint64_t)g.t0, 1, 1, 1) == N3_ALIGN && s.attempted);
    s.aligned = 1;

    /* Switching frame cadence (60 fps <-> 1080p30) resets alignment for the new target. */
    g.every = 1; g.req = N3_TARGET;
    assert(n3_action(&s, &g, &b, (uint64_t)g.t0, 1, 1, 1) == N3_ALIGN && s.every == 1);
}

int main(void) {
    acquisition();
    control(16667.154, 1, 0);       /* measured N3 bench drift */
    control(16667.154, 1, 1);       /* irregular input and display timestamps */
    control(16666.3, 1, 0);         /* a faster source */
    control(16667.154, 0, 0);       /* writes have no effect */
    const double T = 1e6 / 60.0, start = 1e8;
    genlock_t g = {0};
    beam_t b = {0};
    char log[112], hud[24];
    near_us(BEAM_PERIOD, T);
    assert(fabs(BEAM_ROW - T / 1125) < 1e-6);
    near_us(gl_row_direct(0, 12, BEAM_ROW, start), start - 33 * T / 1125);
    near_us(beam_last(0), (33 + 1080 - 16) * T / 1125);
    near_us(beam_last_of(0, 720), beam_last(0) - 180 * T / 1125);
    assert(!gl_can(1e6 / 90, 0));
    assert(!sync_fixed_ready(&g, &b, start));

    /* A 60 Hz source. Pop callbacks arrive 9 ms after the fitted picture start.
     * The decoder needs 4 ms including its guard. Skip one callback in 11. */
    for (int i = 0; i <= 360; i++) {
        const double t = start + i * T;
        if (i % 11 != 10) beam_seen(&b, llround(t + 9000));
        sync_fixed_measure(&g, T, t, t + 4000 - GL_AHEAD, 1);
        if (i <= 120) assert(!sync_fixed_ready(&g, &b, t + 10000));
        assert(!g.set && !g.due && !g.lock && !b.own);
    }
    const uint64_t now = start + 360 * T + 10000;
    assert(sync_fixed_ready(&g, &b, now));
    near_us(b.period, T);
    near_us(sync_fixed_phase(&g, &b), 9000);
    near_us(gl_slack(&g, &b), 5000);
    near_us(beam_next(&b, now), b.at + T);
    assert(beam_go(&b, now, now + 30000));
    assert(!beam_go(&b, now, now + 32000));
    sync_text(hud, sizeof hud, &g, &b, now, 1);
    assert(!strcmp(hud, "SYNC +5.0 MS"));
    sync_fixed_log(log, sizeof log, &g, &b, now, 1);
    assert(strstr(log, "n3phase=9.000ms slack=+5.000ms"));
    sync_fixed_log(log, sizeof log, &g, &b, now, 0);
    assert(strstr(log, "n3phase=na slack=na"));
    g.req += 1000;
    near_us(sync_fixed_phase(&g, &b), 9000);
    near_us(gl_slack(&g, &b), 4000);
    for (int ground = -1; ground <= 1; ++ground)
        assert(gl_panel(&g, &b, 0, ground, now) == GL_LEAVE);
    sync_text(hud, sizeof hud, &g, &b, now + 300000, 1);
    assert(!strcmp(hud, "SYNC --"));
    beam_t old = b;
    old.at -= GL_OLD;
    assert(!sync_fixed_ready(&g, &old, now));
    assert(!beam_next(&old, now));
    beam_seen(&old, now);
    assert(!old.steady && !beam_next(&old, now));

    /* After an interruption the camera starts 8 ms later. No old target
     * survives the gap, and the signed offset wraps across a refresh. */
    for (int i = 600; i <= 900; i++) {
        const double t = start + i * T + 8000;
        beam_seen(&b, llround(t + 1000));
        sync_fixed_measure(&g, T, t, t + 4000 - GL_AHEAD, 1);
        if (i == 600) assert(!g.m && !g.req && !sync_fixed_ready(&g, &b, t + 1500));
    }
    assert(sync_fixed_ready(&g, &b, b.at + 100));
    near_us(sync_fixed_phase(&g, &b), 1000);
    near_us(gl_slack(&g, &b), -3000);
    g.req = 8000;
    near_us(gl_slack(&g, &b), T - 7000);

    /* A camera running 10 ppm faster gains 600 us per minute on the LCD. */
    for (int i = 1; i <= 3600; i++) {
        const double t = start + (900 + i) * T + 8000;
        const double camera = t - i * T * 1e-5;
        beam_seen(&b, llround(t + 1000));
        sync_fixed_measure(&g, T, camera, camera + 4000 - GL_AHEAD, 1);
    }
    assert(sync_fixed_ready(&g, &b, b.at + 100));
    assert(fabs(gl_ppm(&g) + 10) < 0.1);
    near_us(sync_fixed_phase(&g, &b), 1600);
    /* A 30 fps picture lasts two refreshes. The normalized period may stay the same. */
    sync_fixed_measure(&g, T, b.at + 2 * T, b.at + 2 * T + 4000, 2);
    assert(!g.m && !g.req && g.every == 2);

    /* A nominal 720p60 stream has one extra symbol every seventh picture.
     * Zero ppm against the source mode still drifts against the LCD. */
    const ofdm_mode_t *m = &OFDM_MODE_720P60;
    const double sym = (double)OFDM_T / ofdm_band_msps(m->band);
    const double nominal = ofdm_mode_cycle(m) * sym / m->long_every;
    const double base = b.at + 1e6;
    for (int i = 0; i <= 3600; ++i) {
        const double t = base + (i * m->frame + i / m->long_every) * sym;
        beam_seen(&b, llround(base + i * T + 9000));
        sync_fixed_measure(&g, nominal, t, t + 4000 - GL_AHEAD, 1);
    }
    assert(sync_fixed_ready(&g, &b, b.at + 100));
    assert(fabs(gl_ppm(&g)) < 0.1);
    assert(fabs(sync_fixed_phase(&g, &b) - (9000 - (nominal - T) * 3600)) < sym);
    sync_fixed_log(log, sizeof log, &g, &b, b.at + 100, 1);
    assert(strstr(log, "cam_us=16666.92"));
    puts("n3_display: ok");
}
