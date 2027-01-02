/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* N3: change the phase once at acquisition, then only the fractional clock.
 * The display keeps its native timing and the picture writer's beam.own stays zero. */
#ifndef OFDM_N3_FOLLOW_H
#define OFDM_N3_FOLLOW_H
#include "display_sync.h"
#include "trim.h"

#define N3_TARGET 3700.0
#define N3_WINDOW 10000000u
#define N3_LOST    3000000u
#define N3_STEP   4.0
enum { N3_IDLE, N3_ALIGN, N3_TRACK };
typedef struct {
    uint64_t first, seen;
    int attempted, aligned, failed, every;
    genlock_t loop;                  /* gl_follow's history, separate from the camera fit */
} n3_follow_t;

static inline int n3_allowed(int ground, int armed, int rec) {
    return ground != 0 && armed != 1 && rec != REC_RUNS && rec != REC_WAITS;
}

static inline int n3_close(double x) { return x >= -200.0 && x <= 350.0; }

/* now and at in us. Learn the output-enable delay modulo a native refresh
 * from the median VSYNC, including starts on the other side of a wrap. */
static inline double n3_start(double now, double at, double delay) {
    return at + ceil((now + 300.0 + delay - at) / BEAM_PERIOD) * BEAM_PERIOD - delay;
}
static inline double n3_error(double sync, double at) {
    const double d = sync - at;
    return d - BEAM_PERIOD * floor(d / BEAM_PERIOD + 0.5);
}

/* A short fade, a bad fit or a settings change must never cause another
 * blackout. A new VTX session after N3_LOST of silence (or a frame-cadence
 * change such as 60 fps <-> 1080p30) gets its own window.
 * enabled: 0 = off, 1 = align + track (disarmed, not recording),
 *          2 = track only (armed or recording: never restart the panel and
 *              do not burn N3_WINDOW, but keep smooth PLL tracking active). */
static inline int n3_action(n3_follow_t *s, const genlock_t *g, const beam_t *b, uint64_t now,
                            int locked, int enabled, int follow) {
    if (s->seen && now - s->seen >= N3_LOST) {
        s->first = s->seen = 0;
        s->attempted = s->aligned = s->every = 0;
    }
    if (!locked) return N3_IDLE;
    s->seen = now;
    if (!enabled || (g->every != 1 && g->every != 2)) return N3_IDLE;
    if (s->every && s->every != g->every) {
        s->first = 0;
        s->attempted = s->aligned = 0;
        s->loop = (genlock_t){0};
    }
    s->every = g->every;
    if (enabled == 1 && !s->first) s->first = now;
    if (!gl_can(g->T0, 0) || !sync_fixed_ready(g, b, now) ||
        fabs(gl_fit(BEAM_PERIOD, gl_period(g))) > N3_TRIM_MOST) return N3_IDLE;
    const double x = gl_slack(g, b);
    if (enabled == 1 && !s->attempted && now - s->first < N3_WINDOW) {
        s->attempted = 1;
        if (!n3_close(x)) return N3_ALIGN;
        s->aligned = 1;
    }
    const int can_track = s->aligned || enabled == 2 || (s->first && now - s->first >= N3_WINDOW);
    return can_track && !s->failed && follow && g->m >= 6 ? N3_TRACK : N3_IDLE;
}

/* Reuse the rate fit, phase feedback, integral and ineffective-clock watchdog.
 * Only this local copy represents the native LCD as a controlled panel. */
static inline double n3_correct(n3_follow_t *s, const genlock_t *g, beam_t b, uint64_t now) {
    genlock_t *c = &s->loop;
    const double last = c->clock;
    c->lock = c->set = c->known = 1;
    c->m = g->m;
    c->T0 = g->T0;
    c->b = g->b;
    c->last = g->last;
    c->t0 = gl_at(g, g->k);
    c->req = g->req;
    b.own = BEAM_PERIOD;
    const double ppm = gl_follow(c, &b, 1, (double)now);
    if (!c->lock) { s->failed = 1; return 0.0; }
    c->clock = fmax(-N3_TRIM_MOST, fmin(N3_TRIM_MOST, fmax(last - N3_STEP, fmin(last + N3_STEP, ppm))));
    return c->clock;
}
#endif
