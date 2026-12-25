#include "bridge.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double bessel(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

bool fc_bridge_init(FCBridge *b, double rateIn, double rateOut, uint32_t periodIn, uint32_t maxOut) {
    memset(b, 0, sizeof *b);
    b->rateIn = rateIn;
    b->rateOut = rateOut;
    b->periodIn = periodIn;
    b->margin = 0.001 * rateIn;
    double ratio = rateIn / rateOut, wide = ratio > 1 ? ratio : 1;
    b->taps = ((uint32_t)ceil(FC_KERNEL_TAPS * wide) + 3) & ~3u;
    double step = ratio * maxOut;
    b->capacity = (uint32_t)(4 * step + 8 * periodIn + 0.1 * rateIn) + b->taps;
    b->kernel = malloc(sizeof(float) * (FC_KERNEL_PHASES + 1) * b->taps);
    b->fifo[0] = malloc(sizeof(float) * b->capacity);
    b->fifo[1] = malloc(sizeof(float) * b->capacity);
    if (!b->kernel || !b->fifo[0] || !b->fifo[1]) {
        fc_bridge_free(b);
        return false;
    }
    // Kaiser-windowed sinc; the cut-off sits just under the lower of the two Nyquist frequencies.
    const double cutoff = 0.93 / wide, beta = 8.5, half = b->taps / 2.0;
    for (uint32_t p = 0; p <= FC_KERNEL_PHASES; p++) {
        float *k = b->kernel + (size_t)p * b->taps;
        double sum = 0;
        for (uint32_t i = 0; i < b->taps; i++) {
            double t = (double)i - (half - 1) - (double)p / FC_KERNEL_PHASES, w = t / half;
            double x = M_PI * cutoff * t, s = fabs(x) < 1e-9 ? 1 : sin(x) / x;
            double v = fabs(w) >= 1 ? 0 : s * bessel(beta * sqrt(1 - w * w));
            k[i] = (float)v;
            sum += v;
        }
        for (uint32_t i = 0; i < b->taps; i++) k[i] = (float)(k[i] / sum);
    }
    return true;
}

void fc_bridge_free(FCBridge *b) {
    free(b->kernel);
    free(b->fifo[0]);
    free(b->fifo[1]);
    memset(b, 0, sizeof *b);
}

static void drop(FCBridge *b, uint32_t n) {
    for (int c = 0; c < 2; c++) memmove(b->fifo[c], b->fifo[c] + n, (b->length - n) * sizeof(float));
    b->length -= n;
    b->pos = b->pos > n ? b->pos - n : 0;
}

void fc_bridge_push(FCBridge *b, const float *l, const float *r, uint32_t frames, double now) {
    if (frames > b->capacity) {
        l += frames - b->capacity;
        r += frames - b->capacity;
        frames = b->capacity;
    }
    if (b->length + frames > b->capacity) {     // the output has stopped: keep the newest
        drop(b, b->length + frames - b->capacity);
        b->primed = false;
    }
    memcpy(b->fifo[0] + b->length, l, frames * sizeof(float));
    memcpy(b->fifo[1] + b->length, r, frames * sizeof(float));
    b->length += frames;
    b->arrived = now;
}

void fc_bridge_pull(FCBridge *b, float *l, float *r, uint32_t frames, double now) {
    const double base = b->rateIn / b->rateOut, dt = frames / b->rateOut;
    // Input arrives in blocks; counting the time since the last one turns the staircase into a straight line.
    const double since = fmax(now - b->arrived, 0) * b->rateIn;
    const double want = b->periodIn + b->margin;    // what should be left after this block

    if (!b->primed) {
        double pos = b->length + since - (double)b->taps - want - base * frames;
        if (pos >= 0 && pos + base * frames + b->taps + 2 <= b->length) {
            b->pos = pos;
            b->primed = true;
            b->error = 0;
            b->age = 0;
            b->fade = 0;
        }
    }
    if (!b->primed) {
        memset(l, 0, frames * sizeof(float));
        memset(r, 0, frames * sizeof(float));
        return;
    }

    // The loop starts fast and settles slow, so the pitch never wobbles audibly.
    const double w = b->age < 8 ? 0.35 : 0.07;
    double correction = 1.4 * w * b->error + b->drift;
    correction = fmin(fmax(correction, -0.004), 0.004);
    const double step = base * (1 + correction);

    const float *inL = b->fifo[0], *inR = b->fifo[1];
    const float fadeStep = (float)(1 / (0.005 * b->rateOut));
    uint32_t i = 0;
    for (; i < frames; i++) {
        uint32_t at = (uint32_t)b->pos;
        if (at + b->taps > b->length) break;
        double phase = (b->pos - at) * FC_KERNEL_PHASES;
        uint32_t p = (uint32_t)phase;
        float f = (float)(phase - p);
        const float *k0 = b->kernel + (size_t)p * b->taps, *k1 = k0 + b->taps;
        float x = 0, y = 0;
        for (uint32_t t = 0; t < b->taps; t++) {
            float k = k0[t] + f * (k1[t] - k0[t]);
            x += k * inL[at + t];
            y += k * inR[at + t];
        }
        if (b->fade < 1) b->fade = fminf(b->fade + fadeStep, 1);
        l[i] = x * b->fade;
        r[i] = y * b->fade;
        b->pos += step;
    }
    if (i < frames) {
        memset(l + i, 0, (frames - i) * sizeof(float));
        memset(r + i, 0, (frames - i) * sizeof(float));
        b->primed = false;
        b->dropouts++;
        // Some devices deliver late or in bigger lumps than they say: wait as much longer as was missing.
        b->margin = fmin(b->margin + base * (frames - i) + 0.001 * b->rateIn, 0.08 * b->rateIn);
        return;
    }

    double left = b->length + since - b->taps - b->pos;
    double e = (left - want) / b->rateIn;
    b->error += (e - b->error) * dt / (0.5 + dt);
    b->drift = fmin(fmax(b->drift + w * w * b->error * dt, -0.003), 0.003);
    b->age += dt;
    // Far off, e.g. after the computer was suspended: jump instead of bending the pitch for minutes.
    if (fabs(b->error) > 0.02 + b->periodIn / b->rateIn) b->primed = false;
    uint32_t used = (uint32_t)b->pos;
    if (used) drop(b, used < b->length ? used : b->length);
}

double fc_bridge_delay(const FCBridge *b) { return (b->periodIn + b->margin + b->taps / 2.0) / b->rateIn; }

uint32_t fc_format_bytes(FCFormat f) { return f == FC_S24 ? 3 : f == FC_S16 ? 2 : 4; }

void fc_unpack(const void *src, FCFormat f, uint32_t channels, uint32_t channel, float *dst, uint32_t frames) {
    const uint32_t size = fc_format_bytes(f), stride = size * channels;
    const uint8_t *p = (const uint8_t *)src + (size_t)size * channel;
    for (uint32_t i = 0; i < frames; i++, p += stride) {
        int32_t v;
        int16_t s;
        switch (f) {
        case FC_F32: memcpy(&dst[i], p, 4); break;
        case FC_S32: memcpy(&v, p, 4); dst[i] = (float)(v / 2147483648.0); break;
        case FC_S24:
            v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
            dst[i] = (float)(v / 2147483648.0);
            break;
        case FC_S16: memcpy(&s, p, 2); dst[i] = s / 32768.0f; break;
        }
    }
}

void fc_pack(void *dst, FCFormat f, uint32_t channels, uint32_t channel, const float *src, uint32_t frames) {
    const uint32_t size = fc_format_bytes(f), stride = size * channels;
    uint8_t *p = (uint8_t *)dst + (size_t)size * channel;
    for (uint32_t i = 0; i < frames; i++, p += stride) {
        if (f == FC_F32) {
            memcpy(p, &src[i], 4);
            continue;
        }
        double x = src[i] > 1 ? 1 : src[i] < -1 ? -1 : src[i] == src[i] ? src[i] : 0;   // NaN becomes silence
        if (f == FC_S16) {
            int16_t s = (int16_t)lrint(x * 32767);
            memcpy(p, &s, 2);
        } else {
            int32_t v = (int32_t)lrint(x * 8388607) * 256;      // 24 bits, left-justified
            if (f == FC_S32) memcpy(p, &v, 4);
            else {
                p[0] = (uint8_t)((uint32_t)v >> 8);
                p[1] = (uint8_t)((uint32_t)v >> 16);
                p[2] = (uint8_t)((uint32_t)v >> 24);
            }
        }
    }
}
