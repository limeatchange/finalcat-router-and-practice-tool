// Signals and tolerances from EBU Tech 3341 (cases 1-5, 15-19 style), Tech 3342 (cases 1-3) and IEC 60268-10.
#include "../Sources/Engine/fc_meter.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failed = 0;
static FCMeter m;
static double phase;

static void near_(const char *name, double got, double want, double lo, double hi) {
    int ok = got >= want + lo && got <= want + hi;
    printf("%s %-34s %8.2f (%.2f %+.2f/%+.2f)\n", ok ? "ok  " : "FAIL", name, got, want, lo, hi);
    failed += !ok;
}

static void tone(double rate, double hz, double dbfs, double seconds) {
    float buf[64];
    double amp = pow(10, dbfs / 20);
    for (long left = lround(rate * seconds); left > 0; left -= 64) {
        uint32_t n = left < 64 ? (uint32_t)left : 64;
        for (uint32_t i = 0; i < n; i++) {
            buf[i] = (float)(amp * sin(phase));
            phase += 2 * M_PI * hz / rate;
        }
        fc_meter_process(&m, buf, buf, n);
    }
}

static FCReadings now(void) { FCReadings r; fc_meter_read(&m, &r); return r; }
static void start(double rate) { fc_meter_init(&m, rate); phase = 0; }

int main(void) {
    double rates[] = {44100, 48000, 96000, 192000};
    for (int i = 0; i < 4; i++) {
        printf("%.0f Hz\n", rates[i]);
        start(rates[i]); tone(rates[i], 1000, -23, 20);
        near_("3341-1 momentary", now().momentary, -23, -0.1, 0.1);
        near_("3341-1 short-term", now().shortTerm, -23, -0.1, 0.1);
        near_("3341-1 integrated", now().integrated, -23, -0.1, 0.1);
        near_("VU steady sine", now().vu[0], -23, -0.2, 0.2);
        near_("PPM steady sine", now().ppm[0], -23, -0.3, 0.3);
        near_("true peak steady sine", now().truePeak[1], -23, -0.4, 0.2);
    }
    const double fs = 48000;
    start(fs); tone(fs, 1000, -33, 20);
    near_("3341-2 integrated", now().integrated, -33, -0.1, 0.1);
    start(fs); tone(fs, 1000, -36, 10); tone(fs, 1000, -23, 60); tone(fs, 1000, -36, 10);
    near_("3341-3 integrated", now().integrated, -23, -0.1, 0.1);
    start(fs); tone(fs, 1000, -72, 10); tone(fs, 1000, -36, 10); tone(fs, 1000, -23, 60); tone(fs, 1000, -36, 10); tone(fs, 1000, -72, 10);
    near_("3341-4 integrated", now().integrated, -23, -0.1, 0.1);
    start(fs); tone(fs, 1000, -26, 20); tone(fs, 1000, -20, 20.1); tone(fs, 1000, -26, 20);
    near_("3341-5 integrated", now().integrated, -23, -0.1, 0.1);

    start(fs); tone(fs, 1000, -20, 20); tone(fs, 1000, -30, 20);
    near_("3342-1 LRA", now().lra, 10, -1, 1);
    start(fs); tone(fs, 1000, -20, 20); tone(fs, 1000, -15, 20);
    near_("3342-2 LRA", now().lra, 5, -1, 1);
    start(fs); tone(fs, 1000, -40, 20); tone(fs, 1000, -20, 20);
    near_("3342-3 LRA", now().lra, 20, -1, 1);

    // fs/4 sine sampled at 45 degrees: samples reach only -3 dB of the real peak. Read after the onset has decayed.
    start(fs); phase = M_PI / 4; tone(fs, fs / 4, -6, 2);
    near_("true peak between samples", now().truePeak[0], -6, -0.4, 0.2);
    start(fs); phase = M_PI / 3; tone(fs, fs / 6, -6, 2);
    near_("true peak fs/6", now().truePeak[0], -6, -0.4, 0.2);

    // IEC 60268-10 Type I tone bursts at 5 kHz, relative to steady state.
    start(fs); tone(fs, 5000, 0, 0.010); near_("PPM 10 ms burst", now().ppmMax[0], -1, -0.5, 0.5);
    start(fs); tone(fs, 5000, 0, 0.005); near_("PPM 5 ms burst", now().ppmMax[0], -2, -1, 1);
    start(fs); tone(fs, 5000, 0, 0.003); near_("PPM 3 ms burst", now().ppmMax[0], -4, -1, 1);
    start(fs); tone(fs, 1000, 0, 1); double top = now().ppm[0]; tone(fs, 1000, -120, 1.7);
    near_("PPM fall in 1.7 s", now().ppm[0] - top, -20, -0.5, 0.5);
    start(fs); tone(fs, 1000, 0, 0.3); near_("VU after 300 ms", now().vu[0], 0, -0.3, 0.3);

    start(fs); tone(fs, 1000, -10, 5);
    fc_meter_reset(&m, FC_RESET_LOUDNESS | FC_RESET_LRA | FC_RESET_PEAKS); tone(fs, 1000, -30, 5);
    near_("integrated after reset", now().integrated, -30, -0.1, 0.1);
    near_("peak hold after reset", now().truePeakMax[0] < -9 ? 1 : 0, 1, 0, 0);
    start(fs);
    float bad[4] = {NAN, INFINITY, -INFINITY, 0};
    fc_meter_process(&m, bad, bad, 4); tone(fs, 1000, -23, 5);
    near_("survives NaN and infinity", now().momentary, -23, -0.1, 0.1);
    start(fs); tone(fs, 1000, -300, 5);
    near_("silence has no integrated value", now().integrated, FC_SILENCE, 0, 0);

    printf(failed ? "%d meter tests failed\n" : "meter tests passed (%d failures)\n", failed);
    return failed != 0;
}
