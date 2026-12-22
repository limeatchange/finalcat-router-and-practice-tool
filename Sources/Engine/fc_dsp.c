#include "fc_dsp.h"
#include <math.h>
#include <string.h>

static float *channel_ptr(const FCBuffer *bufs, uint32_t count, int channel, uint32_t frames, uint32_t *stride) {
    if (channel < 0) return 0;
    uint32_t c = (uint32_t)channel;
    for (uint32_t i = 0; i < count; i++) {
        if (c < bufs[i].channels) {
            if (!bufs[i].data) return 0;
            if (bufs[i].bytes < (uint64_t)frames * bufs[i].channels * sizeof(float)) return 0;
            *stride = bufs[i].channels;
            return (float *)bufs[i].data + c;
        }
        c -= bufs[i].channels;
    }
    return 0;
}

bool fc_read_channel(const FCBuffer *bufs, uint32_t count, int channel, float *dst, uint32_t frames) {
    uint32_t stride = 1;
    const float *src = channel_ptr(bufs, count, channel, frames, &stride);
    if (!src) {
        memset(dst, 0, frames * sizeof(float));
        return false;
    }
    for (uint32_t i = 0; i < frames; i++) dst[i] = src[(size_t)i * stride];
    return true;
}

bool fc_write_channel(FCBuffer *bufs, uint32_t count, int channel, const float *src, uint32_t frames) {
    uint32_t stride = 1;
    float *dst = channel_ptr(bufs, count, channel, frames, &stride);
    if (!dst) return false;
    for (uint32_t i = 0; i < frames; i++) dst[(size_t)i * stride] = src[i];
    return true;
}

void fc_silence(FCBuffer *bufs, uint32_t count) {
    for (uint32_t i = 0; i < count; i++)
        if (bufs[i].data) memset(bufs[i].data, 0, bufs[i].bytes);
}

void fc_ramp(float *x, uint32_t frames, float from, float to) {
    if (!frames) return;
    if (from == to) {
        if (to == 1.0f) return;
        for (uint32_t i = 0; i < frames; i++) x[i] *= to;
        return;
    }
    const float step = (to - from) / (float)frames;
    for (uint32_t i = 0; i < frames; i++) x[i] *= from + step * (float)(i + 1);
}

float fc_peak(const float *x, uint32_t frames) {
    float p = 0;
    for (uint32_t i = 0; i < frames; i++) {
        float a = fabsf(x[i]);
        if (a > p) p = a;
    }
    return p;
}

int fc_offset(const int *counts, int n, int sub) {
    int o = 0;
    for (int i = 0; i < sub && i < n; i++) o += counts[i];
    return o;
}
