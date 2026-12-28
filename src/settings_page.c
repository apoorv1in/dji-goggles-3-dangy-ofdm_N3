/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * settings_page.c — the page "Settings": all of the mod's settings in tabs, as tinkerglass' own page is one long list.
 *
 * What a setting may be (its type, its values, its default) comes from mod.json by way of tgc_cfg_*; here is only where it
 * stands, its name, what it does in a few words, and when it is shown. A key mod.json does not have is left out.
 *
 * Keys: the tab bar has the focus first. LEFT and RIGHT there change the tab, DOWN or OK go into its rows; in the rows LEFT
 * and RIGHT change the value, UP from the first row and BACK go back to the tabs, BACK there closes.
 * A value is stored when the joystick has rested for STORE_MS, or the row is left: going past "DSP race" to "E3T" does not
 * restart the decoder three times.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tgc.h"
#include "../view/dev_conf.h"
#include "paths.h"
#include "settings_page.h"
#include "osd_page.h"
#include "tester_page.h"

#define STORE_MS 700
#define VALUES   16

/* When a row is shown */
enum { ADV = 1, E3T = 2, MATCH = 4, OSD = 8, HUD = 16, RX34 = 32, G3 = 64, DSP = 128, REC = 256 };
/* What a row without a key opens */
enum { GO_NONE, GO_PICTURE, GO_OSD, GO_RECORDINGS, GO_LOGS, GO_IQ };

typedef struct { const char *key, *label, *text; int when, go; } srow_t;
typedef struct { const char *name; int when; const srow_t *row; int n; } stab_t;
#define TAB(name, when, rows) { name, when, rows, (int)(sizeof rows / sizeof rows[0]) }

static const srow_t PICTURE[] = {
    { "look",   "Look", "The picture's colours. Natural is as received. Custom is what you set under Adjust colours.", 0, 0 },
    { NULL,     "Adjust colours", "Brightness, contrast, saturation, gamma and warmth.", 0, GO_PICTURE },
    { "aspect", "Shape", "Native shows every pixel 1:1 in the middle, 1.5 to 3 ms later. Camera aspect ratio adds side bars for 4:3 cameras and the 540 modes.", 0, 0 },
    { "broken", "Glitch cleanup", "Broken blocks: Soften blurs them, Hide fills them from the last pictures, Hide rows takes whole rows. Hide (cells) is a test. E3T: no Hide.", ADV, 0 },
    { "sparkle", "Sparkle filter", "Paints over single white, black or coloured specks, from the picture around them. Works together with Glitch cleanup. Tip: it does not remove bands, and leaves a very broken picture as it came.", 0, 0 },
};
static const srow_t RADIO[] = {
    { "engine",     "Engine", "DSP: lowest latency, for most flights. E3T: about 10 ms later, for 540p60. Tests, with Advanced settings: 16-bit with finer samples; race and ultra with still lower latency. The picture is gone for some seconds: never change it in flight.", 0, 0 },
    { "side_ant",   "Antennas", "The two in the middle are always in use. Left and right use the fold-out antenna or the one in the forehead pad. From the next channel you open.", ADV | G3 | DSP, 0 },
    { "video_mode", "Video mode", "Auto follows the video transmitter. A fixed mode starts sooner.", 0, 0 },
    { "hold",       "On signal loss", "How long the last picture stays with SIGNAL LOST while the goggles search. Then the search page.", 0, 0 },
    { "at_start",   "Resume last channel", "Opens the last channel when the goggles start. Not while Analog has the radio.", 0, 0 },
    { "scan_open",  "Open what the scan finds", "Opens the channel at once when the scan finds a single transmitter.", ADV, 0 },
    { "band",       "RF band", "Auto detects Wide (720p60, 540p90, 1080p30) or Narrow (540p60).", ADV, 0 },
    { "diversity",  "E3T antennas", "Only for E3T. Quad: always the strongest of four antennas. Single: the one that was strongest at the start.", ADV | E3T, 0 },
    { "rx",         "E3T receiver", "Flown: most flights so far. v3: new gain control, not flown. v4: holds on through short fades.", ADV | E3T, 0 },
    { "dc_frame",   "DC per radio frame", "Takes the DC offset out in every radio frame, for weak signals.", ADV | E3T | RX34, 0 },
};
static const srow_t OSDHUD[] = {
    { "osd",      "OSD", "What your flight controller draws: battery, timer, warnings.", 0, 0 },
    { NULL,       "OSD size, place, elements", "Move and resize the OSD, choose its characters, hide parts of it.", OSD, GO_OSD },
    { "hud_side", "HUD", "The goggles' own line: antennas, channel, signal, video mode, battery.", 0, 0 },
    { "hud_vpos", "HUD position", "With HUD in the center: at which edge it is.", HUD, 0 },
    { "hud_size", "HUD size", "How large the HUD is.", HUD, 0 },
    { "warnings", "Warnings", "SIGNAL LOST and the goggles' battery. Recording too: also when nothing is recorded, or the SD card is missing or full.", ADV, 0 },
};
static const srow_t RECORD[] = {
    { "recording", "Record", "Lossless: every picture, about 620 MB a minute. DJI: small files, 30 pictures a second. Both: the two at once."
#if !TG_CAPS_WIDE                             /* the Goggles N3 */
      " AVI: plays on a computer as it is, up to 450 MB a minute."
#endif
      , 0, 0 },
    { "rec_start", "Start", "With the Record button or a switch on your radio (Betaflight AUX value in the OSD), or by itself at the first picture.", 0, 0 },
    { NULL,        "Watch recordings", "Watch lossless recordings, export a video, delete.", REC, GO_RECORDINGS },
    { "rec_all",   "DJI: all 60 pictures", "With Panel at camera rate, DJI's recordings get all 60 pictures a second. Not tested.", ADV | MATCH, 0 },
    { "rec_times", "DJI: true speed", "Corrects the times in finished files, so that they play at true speed. Hardly tested.", ADV, 0 },
    { "match_first", "DJI: wait for the panel", "A recording starts only when the panel is set, 6 seconds at the most. Not flown.", ADV | MATCH, 0 },
};
static const srow_t DISPLAY[] = {
    { "early",        "Early display", "Shows each picture before its last rows are there: up to 10 ms sooner. Off if the bottom tears.", 0, 0 },
    { "match",        "Panel at camera rate", "The panel runs at the camera's rate: about 6 ms sooner. Black for a moment when it is set.", 0, 0 },
    { "panel_follow", "Panel follows the camera", "Keeps the panel in step with the camera, so that the delay does not grow while you fly.", MATCH, 0 },
    { "manual_sync",  "Manual resync", "On the ground: hold RIGHT for 2 seconds, then let go. Black for a moment.", MATCH, 0 },
    { "sync_offset",  "Show sync offset", "How far the panel is from the camera, in ms. Positive: late.", MATCH, 0 },
};
static const srow_t MORE[] = {
    { "ui_mode", "Advanced settings", "Shows more rows, and the tab Display. Full list: also every setting in one list on tinkerglass' own page.", 0, 0 },
    { NULL,      "Tester Logs", "For testers: full logs, and the links to the tester app.", ADV, GO_LOGS },
    { NULL,      "IQ", "For testers: raw radio samples to the SD card or over USB-C. No picture meanwhile.", ADV, GO_IQ },
};
static const stab_t TABS[] = {
    TAB("Picture", 0, PICTURE), TAB("Radio", 0, RADIO), TAB("OSD & HUD", 0, OSDHUD), TAB("Recording", 0, RECORD),
    TAB("Display", ADV, DISPLAY), TAB("More", 0, MORE),
};
#define NTABS   ((int)(sizeof TABS / sizeof TABS[0]))
#define ROW_MAX 12

typedef struct {
    tgc_cfg_field f;                    /* type "": mod.json does not have it */
    char v[TGC_CFG_VALUE];
} sval_t;
typedef struct {
    sval_t val[NTABS][ROW_MAX];
    int tab, sel;                       /* sel: of the rows shown, -1: the tab bar */
    int dirty_tab, dirty_row;           /* a value not stored yet; dirty_row -1: none */
    int failed, watching;
    char sparkle[512];                  /* the file of "Sparkle filter", the one row mod.json does not have */
} set_t;

static const char *mod_id(void) {
    const char *m = getenv("TG_MOD_ID");
    return m && *m ? m : "open_ofdm";
}

/* A key's value as it is on the page, "" if it is not there */
static const char *val(const set_t *s, const char *key) {
    for (int t = 0; t < NTABS; t++)
        for (int r = 0; r < TABS[t].n; r++)
            if (TABS[t].row[r].key && !strcmp(TABS[t].row[r].key, key)) return s->val[t][r].v;
    return "";
}
static int shown(const set_t *s, int when) {
    if (when & ADV && (!val(s, "ui_mode")[0] || !strcmp(val(s, "ui_mode"), "Simple"))) return 0;
    if (when & E3T && strcmp(val(s, "engine"), "E3T")) return 0;
    if (when & DSP && !strcmp(val(s, "engine"), "E3T")) return 0;
    if (when & RX34 && !strcmp(val(s, "rx"), "Flown")) return 0;
    if (when & MATCH && val(s, "match")[0] != '1') return 0;
    if (when & OSD && val(s, "osd")[0] != '1') return 0;
    if (when & HUD && !strcmp(val(s, "hud_side"), "Off")) return 0;
    if (when & G3 && !TG_CAPS_WIDE) return 0;
    if (when & REC && !TG_CAPS_RECORDINGS) return 0;
    return 1;
}
/* The rows of tab t that are shown now, by their place in TABS; how many */
static int rows_of(const set_t *s, int t, int out[ROW_MAX]) {
    int n = 0;
    for (int r = 0; r < TABS[t].n; r++) {
        const srow_t *w = &TABS[t].row[r];
        if ((!w->key || s->val[t][r].f.type[0]) && shown(s, w->when)) out[n++] = r;
    }
    return n;
}

/* 1: something is not as it was. A value that waits to be stored stays */
static int load(set_t *s, int first) {
    int changed = 0;
    for (int t = 0; t < NTABS; t++)
        for (int r = 0; r < TABS[t].n; r++) {
            const char *key = TABS[t].row[r].key;
            sval_t *v = &s->val[t][r];
            char now[TGC_CFG_VALUE] = "";
            if (!key || (s->dirty_row == r && s->dirty_tab == t)) continue;
            if (!strcmp(key, "sparkle")) {
                char file[32] = "";
                if (first) {
                    memset(&v->f, 0, sizeof v->f);
                    snprintf(v->f.key, sizeof v->f.key, "%s", key);
                    snprintf(v->f.type, sizeof v->f.type, "bool");
                    snprintf(v->f.def, sizeof v->f.def, "0");
                }
                if (tgc_read(s->sparkle, file, sizeof file) < 0) file[0] = 0;
                snprintf(now, sizeof now, "%d", strstr(file, "on=1") != NULL);
            } else {
                if (first && tgc_cfg_field_get(mod_id(), key, &v->f) != 1) v->f.type[0] = 0;
                if (!v->f.type[0] || tgc_cfg_get(mod_id(), key, now, sizeof now) < 0) continue;
            }
            if (strcmp(now, v->v)) { snprintf(v->v, sizeof v->v, "%s", now); changed = 1; }
        }
    return changed;
}

static void store(set_t *s) {
    if (s->dirty_row < 0) return;
    const sval_t *v = &s->val[s->dirty_tab][s->dirty_row];
    const char *k = TABS[s->dirty_tab].row[s->dirty_row].key, *x = v->v;
    s->dirty_row = -1;
    if (!strcmp(k, "sparkle")) s->failed = tgc_write_atomic(s->sparkle, x[0] == '1' ? "on=1\n" : "on=0\n", 5, 0644) < 0;
    else s->failed = tgc_cfg_set(mod_id(), 1, &k, &x, NULL, NULL, 0) < 0;
    if (s->failed) { tgc_log('W', "open_ofdm", "settings: %s not stored", k); load(s, 0); }
}

static void step(set_t *s, int r, int dir) {
    sval_t *v = &s->val[s->tab][r];
    if (s->dirty_row >= 0 && (s->dirty_row != r || s->dirty_tab != s->tab)) store(s);
    if (!strcmp(v->f.type, "bool")) snprintf(v->v, sizeof v->v, "%d", v->v[0] != '1');
    else {
        char o[sizeof v->f.opts], *opt[VALUES], *save = NULL;
        int n = 0, at = 0;
        snprintf(o, sizeof o, "%s", v->f.opts);
        for (char *p = strtok_r(o, "|", &save); p && n < VALUES; p = strtok_r(NULL, "|", &save)) {
            if (!strcmp(p, v->v)) at = n;
            else if (strcmp(p, v->f.def) && strcmp(p, "E3T") && !strcmp(v->f.key, "engine") && !shown(s, ADV)) continue;
            else if (TG_CAPS_WIDE && !strcmp(p, "AVI")) continue;      /* the N3's: it has the JPEG encoder */
            opt[n++] = p;
        }
        if (!n) return;
        snprintf(v->v, sizeof v->v, "%s", opt[(at + dir + n) % n]);
    }
    s->failed = 0;
    s->dirty_tab = s->tab;
    s->dirty_row = r;
}

/* ---- the antennas' picture ----
 * assets/the-antennas.raw: "OAP1", width, height (LE16), then twice (every antenna lit; only the two in the middle) 256
 * colours of 3 bytes and a byte a pixel. The goggles from the front, so the wearer's left is at the right. */
#define ANT_W 600
#define ANT_H 340
static uint32_t *ant_picture(void) {        /* both, one below the other; NULL: none */
    static uint32_t *px;
    static int tried;
    char p[512];
    uint8_t h[8], pal[768], line[ANT_W];
    if (tried) return px;
    tried = 1;
    FILE *f = fopen(ofdm_file(p, sizeof p, "assets/the-antennas.raw"), "re");
    if (!f) return NULL;
    int ok = fread(h, 1, 8, f) == 8 && !memcmp(h, "OAP1", 4) && (h[4] | h[5] << 8) == ANT_W && (h[6] | h[7] << 8) == ANT_H;
    if (ok) ok = (px = malloc((size_t)ANT_W * ANT_H * 2 * 4)) != NULL;
    for (int i = 0; ok && i < 2; i++) {
        ok = fread(pal, 1, sizeof pal, f) == sizeof pal;
        for (int y = 0; ok && y < ANT_H; y++) {
            ok = fread(line, 1, ANT_W, f) == ANT_W;
            for (int x = 0; ok && x < ANT_W; x++) {
                const uint8_t *c = &pal[line[x] * 3];
                px[(size_t)(i * ANT_H + y) * ANT_W + (size_t)x] = 0xff000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            }
        }
    }
    fclose(f);
    if (!ok) { free(px); px = NULL; }
    return px;
}
/* What is below it: y */
static int draw_antennas(tg_ui *ui, int x, int y, const char *v) {
    const uint32_t *const px = ant_picture();
    const int both = !strcmp(v, "Forehead"), left = both || !strcmp(v, "Left forehead"), right = both || !strcmp(v, "Right forehead");
    if (!px || x + ANT_W > TG_UI_W || y + ANT_H > TG_UI_H) return y;
    uint32_t *const out = tg_ui_pixels(ui);
    for (int l = 0; l < ANT_H; l++)
        for (int k = 0; k < ANT_W; k++) {
            const int fore = k >= 160 && k < 440 && l < 90, blade = (k < 125 || k >= 475) && l < 160;     /* where each one is in the picture */
            const int hb = k < ANT_W / 2 ? right : left, lit = fore ? hb : blade ? !hb : 1;
            out[(size_t)(y + l) * TG_UI_W + (size_t)(x + k)] = px[(size_t)((lit ? 0 : ANT_H) + l) * ANT_W + (size_t)k];
        }
    const int ty = y + ANT_H + 10;
    kit_text(ui, TG_FONT_BODY, x + 40, ty, ANT_W / 3, "Right", K_TEXT);
    kit_text(ui, TG_FONT_BODY, x + ANT_W - 40 - kit_w(ui, TG_FONT_BODY, "Left"), ty, ANT_W / 3, "Left", K_TEXT);
    kit_centre(ui, TG_FONT_BODY, x, ANT_W, ty, "Seen from the front", K_OFF);
    return ty + 56;
}

/* ---- the screen ---- */
#define BAR_H (CH_POPUP ? 64 : 80)
static void draw_tabs(tg_ui *ui, const set_t *s) {
    const int gap = CH_POPUP ? 6 : 12, font = CH_POPUP ? TG_FONT_BODY : TG_FONT_STRONG;
    int n = 0, words = 0;
    for (int t = 0; t < NTABS; t++) if (shown(s, TABS[t].when)) { n++; words += kit_w(ui, font, TABS[t].name); }
    const int pad = (K_W - gap * (n - 1) - words) / (2 * n);             /* the bar is as wide as the page */
    for (int t = 0, x = K_X; t < NTABS; t++) {
        if (!shown(s, TABS[t].when)) continue;
        const int w = kit_w(ui, font, TABS[t].name) + 2 * pad, is = t == s->tab;
        kit_row(ui, x, K_TOP, w, BAR_H, is && s->sel < 0, is ? K_RAISED : K_PANEL);
        kit_centre(ui, font, x, w, kit_mid(ui, font, K_TOP, BAR_H), TABS[t].name, is ? K_TEXT : K_MUTED);
        if (is && s->sel >= 0) tg_ui_rect(ui, x + 20, K_TOP + BAR_H - 6, w - 40, 4, 2, K_ACCENT);
        x += w + gap;
    }
}

static void draw(tg_ui *ui, const set_t *s, const page_env_t *env) {
    int row[ROW_MAX];
    const int n = rows_of(s, s->tab, row), top = K_TOP + BAR_H + 24, gap = 8, most = CH_POPUP ? 84 : 96;
    const int w = CH_POPUP ? 660 : 1040, pad = CH_POPUP ? 20 : 28, right = K_X + w - pad, sx = K_X + w + (CH_POPUP ? 32 : 56), sw = K_X + K_W - sx;
    int rh = n ? (K_END - top + gap) / n : most;
    if (rh > most) rh = most;
    const int h = rh - gap;
    char keys[96];
    kit_page(ui, "Settings", s->failed ? "Could not be stored" : "");
    draw_tabs(ui, s);
    for (int i = 0; i < n; i++) {
        const srow_t *r = &TABS[s->tab].row[row[i]];
        const sval_t *v = &s->val[s->tab][row[i]];
        const int y = top + i * rh, on = i == s->sel, lw = kit_w(ui, TG_FONT_STRONG, r->label);
        kit_row(ui, K_X, y, w, h, on, K_PANEL);
        kit_text(ui, TG_FONT_STRONG, K_X + pad, kit_mid(ui, TG_FONT_STRONG, y, h), w - 2 * pad - 60, r->label, on ? K_TEXT : K_MUTED);
        if (!r->key) kit_tri(ui, right - 12, y + h / 2, 13, KIT_RIGHT, on ? K_ACCENT : K_OFF);
        else if (!strcmp(v->f.type, "bool")) kit_switch(ui, right, y, h, v->v[0] == '1');
        else kit_choice(ui, K_X + pad + lw + 20, right, y, h, v->v, on, K_TEXT);
    }
    if (s->sel >= 0 && s->sel < n) {
        const srow_t *r = &TABS[s->tab].row[row[s->sel]];
        const sval_t *v = &s->val[s->tab][row[s->sel]];
        const int busy = s->watching && r->go == GO_IQ;
        int y = kit_wrap(ui, TG_FONT_STRONG, sx, top + 8, sw, 2, r->label, K_TEXT) + 12;
        if (r->key && !strcmp(r->key, "side_ant")) y = draw_antennas(ui, sx, y, v->v);
        y = kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 10, r->text, K_MUTED) + 20;
        if (busy) kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 2, "Close the picture first.", K_WARN);
        else if (r->key) {
            char d[TGC_CFG_VALUE + 16];
            const int b = !strcmp(v->f.type, "bool");
            snprintf(d, sizeof d, "Standard: %s", b ? v->f.def[0] == '1' ? "On" : "Off" : v->f.def);
            kit_wrap(ui, TG_FONT_BODY, sx, y, sw, 2, d, strcmp(v->v, v->f.def) ? K_WARN : K_OFF);
        }
        snprintf(keys, sizeof keys, "%s|BACK|Tabs", busy ? "^v|Choose" : !r->key ? "OK|Open" : !strcmp(v->f.type, "bool") ? "OK|On or off" : "<>|Change");
    } else snprintf(keys, sizeof keys, "<>|Tab|OK|Choose|BACK|%s", env->alone ? "Close" : "Channels");
    kit_keys(ui, keys);
    tg_ui_present(ui);
}

static void tab_step(set_t *s, int dir) {
    for (int t = s->tab + dir; t >= 0 && t < NTABS; t += dir) if (shown(s, TABS[t].when)) { s->tab = t; return; }
}

int settings_page(tg_ui *ui, const page_env_t *env, int watching) {
    static set_t s;                     /* large */
    static int last_tab;                /* back from a page of its own: the same tab */
    const page_env_t sub = { .data_dir = env->data_dir, .alone = env->alone, .back = "Settings" };
    memset(&s, 0, sizeof s);
    s.dirty_row = s.sel = -1;
    s.watching = watching;
    snprintf(s.sparkle, sizeof s.sparkle, "%s/%s", env->data_dir, OFDM_SPARKLE_FILE);
    load(&s, 1);
    s.tab = shown(&s, TABS[last_tab].when) ? last_tab : 0;
    int ret = -1;
    for (int again = 1; ret < 0;) {
        int row[ROW_MAX];
        const int n = rows_of(&s, s.tab, row);
        if (s.sel >= n) s.sel = n - 1;                      /* a row above took it away */
        if (again) draw(ui, &s, env);
        again = 1;
        const int k = kit_key(ui, s.dirty_row >= 0 ? STORE_MS : 2000);
        if (k == TG_UI_NONE) {
            const int waits = s.dirty_row >= 0;
            store(&s);
            again = load(&s, 0) || (waits && s.failed);     /* also what the web app changed meanwhile */
            continue;
        }
        if (k == TG_UI_EXIT) { ret = PAGE_EXIT; break; }
        if (s.sel < 0) {
            if (k == TG_UI_BACK) ret = PAGE_LIST;
            else if (k == TG_UI_LEFT) tab_step(&s, -1);
            else if (k == TG_UI_RIGHT) tab_step(&s, 1);
            else if ((k == TG_UI_OK || k == TG_UI_DOWN) && n) s.sel = 0;
            continue;
        }
        const srow_t *r = &TABS[s.tab].row[row[s.sel]];
        if (k == TG_UI_BACK) { store(&s); s.sel = -1; }
        else if (k == TG_UI_UP) { store(&s); s.sel--; }
        else if (k == TG_UI_DOWN) { store(&s); if (s.sel < n - 1) s.sel++; }
        else if (r->key) step(&s, row[s.sel], k == TG_UI_LEFT ? -1 : 1);
        else if (k == TG_UI_OK || k == TG_UI_RIGHT) {
            store(&s);
            int got = PAGE_LIST;
            if (r->go == GO_PICTURE) { if (watching) ret = PAGE_RUN_PICTURE; else got = picture_page(ui, &sub); }
            else if (r->go == GO_OSD) got = osd_page(ui, &sub);
            else if (r->go == GO_LOGS) got = tester_page(ui, &sub);
            else if (r->go == GO_RECORDINGS) ret = PAGE_RUN_RECORDINGS;
            else if (r->go == GO_IQ && !watching) ret = PAGE_RUN_IQ;
            if (got != PAGE_LIST) ret = got;
            load(&s, 0);
        }
    }
    store(&s);
    last_tab = s.tab;
    return ret;
}
