#include "fc_meter.h"
#include <math.h>
#include <stdbool.h>
#include <string.h>

enum { O_M, O_MMAX, O_S, O_I, O_LRA, O_VU, O_PPM = O_VU + 2, O_PPMMAX = O_PPM + 2, O_TP = O_PPMMAX + 2, O_TPMAX = O_TP + 2, O_COUNT = O_TPMAX + 2 };
_Static_assert(O_COUNT <= 16, "FCMeter.out is too small");
_Static_assert(sizeof(FCReadings) == O_COUNT * sizeof(float), "FCReadings must follow the O_ order");

static void put(FCMeter *m, int i, float v) { atomic_store_explicit(&m->out[i], v, memory_order_relaxed); }
static float get(FCMeter *m, int i) { return atomic_load_explicit(&m->out[i], memory_order_relaxed); }

static float db(float x) { return x > 1e-10f ? 20 * log10f(x) : FC_SILENCE; }
static double lufs(double energy) { return energy > 1e-20 ? -0.691 + 10 * log10(energy) : FC_SILENCE; }

static int bin(double l) {
    if (l < -70) return -1;
    int i = (int)((l + 70) * 20);
    return i < FC_BINS ? i : FC_BINS - 1;
}

// The BS.1770 K-weighting filters, re-derived for any sample rate (the standard lists 48 kHz only).
static void kweighting(FCMeter *m) {
    double K = tan(M_PI * 1681.974450955533 / m->rate), Q = 0.7071752369554196;
    double Vh = pow(10, 3.999843853973347 / 20), Vb = pow(Vh, 0.4996667741545416);
    double a0 = 1 + K / Q + K * K;
    m->shelf = (FCBiquad){{(Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0},
                          {2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0}, {{0}}};
    K = tan(M_PI * 38.13547087602444 / m->rate);
    Q = 0.5003270373238773;
    a0 = 1 + K / Q + K * K;
    m->highpass = (FCBiquad){{1, -2, 1}, {2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0}, {{0}}};
}

static inline double biquad(FCBiquad *f, int ch, double x) {
    double *z = f->z[ch];
    double y = f->b[0] * x + z[0];
    z[0] = f->b[1] * x - f->a[0] * y + z[1];
    z[1] = f->b[2] * x - f->a[1] * y;
    return y;
}

void fc_meter_init(FCMeter *m, double rate) {
    memset(m, 0, sizeof *m);
    m->rate = rate;
    m->blockFrames = (uint32_t)lround(rate / 40);
    kweighting(m);

    // 4x interpolator for true peak: windowed sinc, one row per fractional delay.
    for (int p = 0; p < FC_PHASES; p++) {
        double sum = 0, row[FC_FIR_TAPS];
        for (int t = 0; t < FC_FIR_TAPS; t++) {
            double x = t - (FC_FIR_TAPS / 2 - 1) - (double)p / FC_PHASES;
            double w = 0.5 + 0.5 * cos(M_PI * x / (FC_FIR_TAPS / 2.0));
            row[t] = (fabs(x) < 1e-9 ? 1 : sin(M_PI * x) / (M_PI * x)) * (fabs(x) < FC_FIR_TAPS / 2.0 ? w : 0);
            sum += row[t];
        }
        for (int t = 0; t < FC_FIR_TAPS; t++) m->fir[p][t] = (float)(row[t] / sum);
    }
    m->attack = (float)(1 - exp(-1 / (0.0012 * rate)));
    m->decay = (float)pow(10, -20 / (20 * 1.7 * rate));             // 20 dB in 1.7 s
    m->vuCoef = (float)(1 - exp(-22.1 / rate));                     // 99 % in 300 ms
    for (int i = 0; i < O_COUNT; i++) put(m, i, FC_SILENCE);
    put(m, O_LRA, 0);
}

static double window(const FCMeter *m, uint32_t n) {
    double e = 0;
    for (uint32_t i = 1; i <= n; i++) e += m->sub[(m->subNext + FC_SUBBLOCKS - i) % FC_SUBBLOCKS];
    return e / n;
}

static float integrated(const FCMeter *m) {
    double e = 0;
    uint64_t n = 0;
    for (int i = 0; i < FC_BINS; i++) { e += m->gateEnergy[i]; n += m->gateCount[i]; }
    if (!n) return FC_SILENCE;
    int from = bin(lufs(e / (double)n) - 10);
    if (from < 0) from = 0;
    e = 0;
    n = 0;
    for (int i = from; i < FC_BINS; i++) { e += m->gateEnergy[i]; n += m->gateCount[i]; }
    return n ? (float)lufs(e / (double)n) : FC_SILENCE;
}

static float range(const FCMeter *m) {
    double e = 0;
    uint64_t n = 0;
    for (int i = 0; i < FC_BINS; i++) {
        if (!m->lraCount[i]) continue;
        e += m->lraCount[i] * pow(10, ((i + 0.5) / 20 - 70 + 0.691) / 10);
        n += m->lraCount[i];
    }
    if (!n) return 0;
    int from = bin(lufs(e / (double)n) - 20);
    if (from < 0) from = 0;
    n = 0;
    for (int i = from; i < FC_BINS; i++) n += m->lraCount[i];
    if (n < 2) return 0;
    double lo = 0.10 * (double)(n - 1), hi = 0.95 * (double)(n - 1);
    int loBin = -1, hiBin = -1;
    uint64_t seen = 0;
    for (int i = from; i < FC_BINS && hiBin < 0; i++) {
        seen += m->lraCount[i];
        if (loBin < 0 && (double)seen > lo) loBin = i;
        if ((double)seen > hi) hiBin = i;
    }
    return (float)(hiBin - loBin) / 20;
}

static void finish_block(FCMeter *m) {
    m->sub[m->subNext] = m->energy / m->blockFrames;
    m->subNext = (m->subNext + 1) % FC_SUBBLOCKS;
    if (m->subCount < FC_SUBBLOCKS) m->subCount++;
    m->energy = 0;
    m->filled = 0;
    // BS.1770 gating blocks overlap by 75 %: one every 100 ms.
    bool gate = ++m->sinceGate >= 4;
    if (gate) m->sinceGate = 0;

    if (m->subCount >= 16) {
        double e = window(m, 16), l = lufs(e);
        put(m, O_M, (float)l);
        if (l > get(m, O_MMAX)) put(m, O_MMAX, (float)l);
        int i = gate ? bin(l) : -1;
        if (i >= 0) {
            m->gateEnergy[i] += e;
            m->gateCount[i]++;
            put(m, O_I, integrated(m));
        }
    }
    if (m->subCount >= FC_SUBBLOCKS) {
        double l = lufs(window(m, FC_SUBBLOCKS));
        put(m, O_S, (float)l);
        int i = gate ? bin(l) : -1;
        if (i >= 0) {
            m->lraCount[i]++;
            put(m, O_LRA, range(m));
        }
    }
}

static void apply_resets(FCMeter *m) {
    uint32_t what = atomic_exchange_explicit(&m->resets, 0, memory_order_relaxed);
    if (!what) return;
    if (what & FC_RESET_LOUDNESS) {
        memset(m->gateEnergy, 0, sizeof m->gateEnergy);
        memset(m->gateCount, 0, sizeof m->gateCount);
        m->subCount = 0;
        m->energy = 0;
        m->filled = 0;
        put(m, O_M, FC_SILENCE);
        put(m, O_MMAX, FC_SILENCE);
        put(m, O_S, FC_SILENCE);
        put(m, O_I, FC_SILENCE);
    }
    if (what & FC_RESET_LRA) {
        memset(m->lraCount, 0, sizeof m->lraCount);
        put(m, O_LRA, 0);
    }
    if (what & FC_RESET_PEAKS)
        for (int c = 0; c < 2; c++) m->ppmMax[c] = m->tpMax[c] = 0;
}

void fc_meter_process(FCMeter *m, const float *l, const float *r, uint32_t frames) {
    apply_resets(m);
    const float *in[2] = {l, r};
    for (uint32_t i = 0; i < frames; i++) {
        uint32_t pos = m->historyPos = (m->historyPos + FC_FIR_TAPS - 1) % FC_FIR_TAPS;
        for (int c = 0; c < 2; c++) {
            float x = in[c][i];
            if (!isfinite(x)) x = 0;    // one bad plug-in sample must not poison the filters
            double k = biquad(&m->highpass, c, biquad(&m->shelf, c, x));
            m->energy += k * k;

            // Newest sample first, stored twice so the window is always contiguous.
            float *h = m->history[c];
            h[pos] = h[pos + FC_FIR_TAPS] = x;
            float top = 0;
            for (int p = 0; p < FC_PHASES; p++) {
                float y = 0;
                for (int t = 0; t < FC_FIR_TAPS; t++) y += m->fir[p][t] * h[pos + t];
                y = fabsf(y);
                if (y > top) top = y;
            }
            m->tp[c] = top > m->tp[c] * m->decay ? top : m->tp[c] * m->decay;
            if (top > m->tpMax[c]) m->tpMax[c] = top;

            m->ppm[c] *= m->decay;
            float a = fabsf(x);
            if (a > m->ppm[c]) m->ppm[c] += m->attack * (a - m->ppm[c]);
            if (m->ppm[c] > m->ppmMax[c]) m->ppmMax[c] = m->ppm[c];

            m->vu1[c] += m->vuCoef * (a - m->vu1[c]) + 1e-20f;
            m->vu2[c] += m->vuCoef * (m->vu1[c] - m->vu2[c]);
        }
        if (++m->filled >= m->blockFrames) finish_block(m);
    }
    for (int c = 0; c < 2; c++) {
        put(m, O_VU + c, db(m->vu2[c] * (float)M_PI_2));    // average-responding, sine-calibrated
        put(m, O_PPM + c, db(m->ppm[c]));
        put(m, O_PPMMAX + c, db(m->ppmMax[c]));
        put(m, O_TP + c, db(m->tp[c]));
        put(m, O_TPMAX + c, db(m->tpMax[c]));
    }
}

void fc_meter_reset(FCMeter *m, uint32_t what) { atomic_fetch_or_explicit(&m->resets, what, memory_order_relaxed); }

void fc_meter_read(FCMeter *m, FCReadings *out) {
    float *f = (float *)out;
    for (int i = 0; i < O_COUNT; i++) f[i] = get(m, i);
}
