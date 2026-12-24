/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The Goggles N3's look of the picture (look.h), for both engines.
 *
 * As received, the colours are strong and the shadows go to black. "balanced" was picked by eye out of the same frames of two
 * quads' recordings, next to the others. test.txt look = 0 or 1: as received (nothing is run then), 2: balanced (default),
 * 3: softer, 4: like an HDZero recording of the same flight. */
#ifndef OFDM_N3_LOOK_H
#define OFDM_N3_LOOK_H

#include <stdio.h>
#include "look.h"

enum { N3_LOOK_RECEIVED = 1, N3_LOOK_BALANCED, N3_LOOK_SOFTER, N3_LOOK_HDZERO, N3_LOOK_END };
static const char *const N3_LOOK_NAME[N3_LOOK_END] = { "as received", "as received", "balanced", "softer", "like HDZero" };
static const look_set_t N3_LOOK_SET[N3_LOOK_END] = {        /* brightness, contrast, saturation, gamma, warmth */
    { { 0, 100, 100, 100, 0 } }, { { 0, 100, 100, 100, 0 } },
    { { 8, 100, 80, 85, 0 } }, { { 14, 95, 75, 100, 0 } }, { { 24, 85, 60, 100, 0 } },
};

/* The one that test.txt asks for; without the file, the key or a number that is known: balanced */
static inline int n3_look_wanted(const char *test_txt) {
    int k = N3_LOOK_BALANCED, v;
    FILE *f = fopen(test_txt, "r");
    if (!f) return k;
    char ln[96];
    while (fgets(ln, sizeof ln, f)) if (sscanf(ln, " look = %d", &v) == 1 && v >= 0 && v < N3_LOOK_END) k = v;
    fclose(f);
    return k;
}
#endif
