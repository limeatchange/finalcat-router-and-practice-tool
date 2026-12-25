// Two simulated devices with drifting clocks, block jitter and different sample rates.
#include "../windows/src/bridge.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failed++; } } while (0)

static double rnd(void) { return rand() / (double)RAND_MAX; }

// Runs `seconds` of simulated time. Returns the residual of the last second against a fitted sine, in dB.
static double run(const char *name, double rateIn, double rateOut, double ppm, uint32_t pIn, uint32_t pOut, double jitter,
                  double hz, double seconds, double *gain, double *delayDrift, uint32_t *drops) {
    FCBridge b;
    CHECK(fc_bridge_init(&b, rateIn, rateOut, pIn, pOut));
    double trueIn = rateIn * (1 + ppm * 1e-6);
    float a[4096], z[4096], l[4096], r[4096];
    uint64_t inFrames = 0, outFrames = 0;
    double nextIn = pIn / trueIn, nextOut = 0.00137, lagA = 0, lagB = 0;
    size_t cap = (size_t)rateOut, n = 0;
    double *y = malloc(cap * sizeof *y), *t = malloc(cap * sizeof *t);
    while (nextOut < seconds) {
        if (nextIn <= nextOut) {
            for (uint32_t i = 0; i < pIn; i++) {
                a[i] = (float)(0.5 * sin(2 * M_PI * hz * ((double)(inFrames + i) / trueIn)));
                z[i] = -a[i];
            }
            inFrames += pIn;
            fc_bridge_push(&b, a, z, pIn, nextIn + jitter * rnd());
            nextIn = (double)(inFrames + pIn) / trueIn;
        } else {
            fc_bridge_pull(&b, l, r, pOut, nextOut + jitter * rnd());
            double lag = nextOut - ((double)inFrames - b.length + b.pos) / trueIn;
            if (nextOut < seconds / 2) lagA = lag;
            lagB = lag;
            for (uint32_t i = 0; i < pOut; i++) {
                if (l[i] != -r[i]) { CHECK(!"channels differ"); break; }
                if (nextOut > seconds - 1 && n < cap) { y[n] = l[i]; t[n++] = (double)(outFrames + i) / rateOut; }
            }
            outFrames += pOut;
            nextOut += pOut / rateOut;
        }
    }
    // Least squares in 50 ms pieces, so the tiny remaining pitch correction does not count as distortion.
    double noise = 0, power = 0;
    size_t piece = (size_t)(rateOut / 20), used = 0;
    for (size_t o = 0; o + piece <= n; o += piece) {
        double ss = 0, cc = 0, sc = 0, sy = 0, cy = 0;
        for (size_t i = o; i < o + piece; i++) {
            double s = sin(2 * M_PI * hz * t[i]), c = cos(2 * M_PI * hz * t[i]);
            ss += s * s; cc += c * c; sc += s * c; sy += s * y[i]; cy += c * y[i];
        }
        double det = ss * cc - sc * sc, A = (sy * cc - cy * sc) / det, B = (cy * ss - sy * sc) / det;
        for (size_t i = o; i < o + piece; i++) {
            double e = y[i] - A * sin(2 * M_PI * hz * t[i]) - B * cos(2 * M_PI * hz * t[i]);
            noise += e * e;
        }
        power += A * A + B * B;
        used++;
    }
    double amp = sqrt(power / used), res = 10 * log10(noise / (used * piece) / (amp * amp / 2) + 1e-20);
    *gain = 20 * log10(amp / 0.5);
    *delayDrift = 1000 * fabs(lagB - lagA);
    *drops = b.dropouts;
    printf("%-26s gain %+6.2f dB, residual %7.1f dB, delay moved %.3f ms, dropouts %u, delay %.1f ms\n", name, *gain, res,
           *delayDrift, *drops, 1000 * lagB);
    fc_bridge_free(&b);
    free(y);
    free(t);
    return res;
}

int main(void) {
    double g, d;
    uint32_t n;
    CHECK(run("same clock", 48000, 48000, 0, 128, 128, 0, 997, 20, &g, &d, &n) < -90 && fabs(g) < 0.01 && !n);
    CHECK(run("+100 ppm", 48000, 48000, 100, 128, 128, 0.0003, 997, 60, &g, &d, &n) < -55 && fabs(g) < 0.01 && !n && d < 0.6);
    CHECK(run("-300 ppm, 10 ms blocks", 48000, 48000, -300, 480, 480, 0.0005, 997, 60, &g, &d, &n) < -55 && !n && d < 0.6);
    CHECK(run("unequal blocks", 48000, 48000, 60, 480, 128, 0.0003, 997, 60, &g, &d, &n) < -55 && !n && d < 0.6);
    CHECK(run("48 to 44.1 kHz", 48000, 44100, 50, 480, 441, 0.0002, 997, 40, &g, &d, &n) < -55 && fabs(g) < 0.01 && !n);
    CHECK(run("44.1 to 96 kHz", 44100, 96000, -50, 64, 960, 0.0002, 997, 40, &g, &d, &n) < -55 && fabs(g) < 0.01 && !n);
    run("treble, 18 kHz", 48000, 48000, 0, 128, 128, 0, 18000, 5, &g, &d, &n);
    CHECK(fabs(g) < 0.5);
    run("96 to 48 kHz alias, 30 kHz", 96000, 48000, 0, 128, 128, 0, 30000, 5, &g, &d, &n);
    CHECK(g < -80);

    // Input that stops is one dropout, then silence, then sound again.
    FCBridge b;
    float x[128], l[128], r[128], l480[480];
    for (int i = 0; i < 128; i++) x[i] = 0.5f;
    fc_bridge_init(&b, 48000, 48000, 128, 128);
    double t = 0, T = 128 / 48000.0;
    for (int i = 0; i < 400; i++, t += T) {
        if (i < 100 || i > 200) fc_bridge_push(&b, x, x, 128, t);
        fc_bridge_pull(&b, l, r, 128, t + 0.0001);
        if (i == 90 || i == 399) CHECK(fabsf(l[127] - 0.5f) < 1e-3f);
        if (i == 150) CHECK(l[127] == 0);
    }
    CHECK(b.dropouts == 1);
    fc_bridge_free(&b);

    // A device that says 10 ms but delivers 40 ms at a time: a few dropouts, then none.
    static float big[1920];
    fc_bridge_init(&b, 48000, 48000, 480, 480);
    uint32_t early = 0;
    t = 0;
    for (int i = 0; i < 3000; i++, t += 0.01) {
        if (i % 4 == 3) fc_bridge_push(&b, big, big, 1920, t);
        fc_bridge_pull(&b, l480, l480, 480, t + 0.001);
        if (i == 300) early = b.dropouts;
    }
    CHECK(early > 0 && early < 6 && b.dropouts == early);
    fc_bridge_free(&b);

    // Every device format there and back.
    for (int f = FC_F32; f <= FC_S16; f++) {
        float in[5] = {0, 0.25f, -0.5f, 1, -1}, out[5];
        uint8_t raw[5 * 3 * 4];
        memset(raw, 0x55, sizeof raw);
        fc_pack(raw, (FCFormat)f, 3, 1, in, 5);
        CHECK(raw[0] == 0x55 && raw[2 * fc_format_bytes((FCFormat)f)] == 0x55);
        fc_unpack(raw, (FCFormat)f, 3, 1, out, 5);
        for (int i = 0; i < 5; i++) CHECK(fabsf(in[i] - out[i]) < 1e-4f);
    }
    printf(failed ? "%d failed\n" : "bridge tests passed\n", failed);
    return failed != 0;
}
