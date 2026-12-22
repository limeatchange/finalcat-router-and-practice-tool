#include "../Sources/Engine/fc_metro.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failed++; } } while (0)

static FCMetro m;
static float L[4096], R[4096];

static void set(double bpm, unsigned beats, unsigned unit, unsigned sub, unsigned sound, bool poly) {
    fc_metro_free(&m);
    fc_metro_init(&m);
    fc_metro_prepare(&m, 48000);
    atomic_store(&m.bpm, bpm); atomic_store(&m.beats, beats); atomic_store(&m.unit, unit);
    atomic_store(&m.subdivision, sub); atomic_store(&m.sound, sound); atomic_store(&m.polyphonic, poly);
    atomic_store(&m.gain, 1);
    atomic_store(&m.running, true);
}

// Counts clicks by watching the step counter, one sample at a time; returns the sample of click `want`.
static long click_at(int want) {
    int clicks = 0;
    uint32_t last = m.step;
    for (long t = 0;; t++) {
        float a = 0, b = 0;
        fc_metro_process(&m, &a, &b, 1, false);
        if (m.step != last) { last = m.step; if (clicks++ == want) return t; }
    }
}

static int voices(void) { int n = 0; for (int i = 0; i < FC_VOICES; i++) n += m.voices[i].data != 0; return n; }

int main(void) {
    set(120, 4, 4, 1, 0, false); CHECK(click_at(0) == 0);
    set(120, 4, 4, 1, 0, false); CHECK(labs(click_at(8) - 8 * 24000) <= 1);
    set(120, 6, 8, 1, 0, false); CHECK(labs(click_at(8) - 8 * 12000) <= 1);      // eighths at quarter = 120
    set(90, 4, 4, 3, 0, false); CHECK(labs(click_at(9) - 3 * 32000) <= 1);       // triplets
    set(133, 4, 4, 1, 0, false); CHECK(labs(click_at(400) - lround(400 * 48000 * 60 / 133.0)) <= 2);   // no drift

    // The same length of audio gives the same sound whatever the buffer size.
    static float a[48000], b[48000], z[48000];
    set(140, 3, 4, 2, 1, true);
    for (int i = 0; i < 48000; i += 32) fc_metro_process(&m, a + i, z + i, 32, false);
    set(140, 3, 4, 2, 1, true);
    for (int i = 0; i < 48000; i += 480) fc_metro_process(&m, b + i, z + i, 480, false);
    float worst = 0;
    for (int i = 480; i < 48000; i++) worst = fmaxf(worst, fabsf(a[i] - b[i]));
    CHECK(worst < 1e-5);

    // Fast subdivisions overlap only in polyphonic mode.
    int most[2] = {0, 0};
    for (int poly = 0; poly < 2; poly++) {
        set(300, 4, 4, 4, 3, poly);
        for (int i = 0; i < 2000; i++) {
            memset(L, 0, sizeof L);
            fc_metro_process(&m, L, R, 100, false);
            if (m.phase > 0.3 && voices() > most[poly]) most[poly] = voices();
        }
    }
    CHECK(most[0] == 1);
    CHECK(most[1] > 2);

    // Every sound is audible, bounded, and pitched versions differ.
    for (int s = 0; s < FC_CLICK_SOUNDS; s++) {
        const float *t = m.table + (size_t)m.length * s * FC_CLICK_PITCHES;
        float peak = 0, diff = 0, energy = 0;
        for (uint32_t i = 0; i < m.length; i++) {
            peak = fmaxf(peak, fabsf(t[m.length + i]));
            energy += t[m.length + i] * t[m.length + i];
            diff = fmaxf(diff, fabsf(t[i] - t[2 * m.length + i]));
        }
        CHECK(fabsf(peak - 0.8f) < 0.001f && energy > 1 && diff > 0.1f);
        CHECK(fabsf(t[2 * m.length - 1]) < 1e-4);
    }

    // Silent keeps time without sound; stopping ends every voice.
    set(120, 4, 4, 1, 0, true);
    float peak = 0;
    for (int i = 0; i < 100; i++) {
        memset(L, 0, sizeof L);
        fc_metro_process(&m, L, R, 480, true);
        for (int k = 0; k < 480; k++) peak = fmaxf(peak, fabsf(L[k]));
    }
    CHECK(peak == 0 && atomic_load(&m.beat) == 1);
    atomic_store(&m.running, false);
    fc_metro_process(&m, L, R, 480, false);
    CHECK(voices() == 0 && atomic_load(&m.beat) == -1);

    // Shrinking the bar mid-count wraps instead of running past it.
    set(240, 12, 8, 1, 0, false);
    click_at(9);
    atomic_store(&m.beats, 3);
    for (int i = 0; i < 200; i++) { fc_metro_process(&m, L, R, 512, false); if (i > 20) CHECK(atomic_load(&m.beat) < 3); }

    CHECK(fc_metro_accent(0, 4, 4) == 2 && fc_metro_accent(3, 6, 8) == 1 && fc_metro_accent(3, 6, 4) == 0);
    CHECK(fc_metro_accent(3, 5, 8) == 1 && fc_metro_accent(4, 7, 8) == 1 && fc_metro_accent(6, 9, 8) == 1);
    fc_metro_free(&m);
    if (failed) printf("%d metronome tests failed\n", failed);
    else printf("metronome tests passed\n");
    return failed != 0;
}
