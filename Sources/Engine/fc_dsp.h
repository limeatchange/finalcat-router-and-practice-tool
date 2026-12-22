// Real-time safe helpers: no allocation, no locks, no system calls.
#ifndef FC_DSP_H
#define FC_DSP_H
#include <stdbool.h>
#include <stdint.h>

// Same memory layout as CoreAudio's AudioBuffer.
typedef struct {
    uint32_t channels;
    uint32_t bytes;
    void *data;
} FCBuffer;

// Copies device channel `channel` (counted across all buffers) into dst.
// Writes silence and returns false when the channel is absent or its stream is off.
bool fc_read_channel(const FCBuffer *bufs, uint32_t count, int channel, float *dst, uint32_t frames);
// Overwrites device channel `channel` with src.
bool fc_write_channel(FCBuffer *bufs, uint32_t count, int channel, const float *src, uint32_t frames);
void fc_silence(FCBuffer *bufs, uint32_t count);

// Applies a linear ramp from `from` to `to` over the block.
void fc_ramp(float *x, uint32_t frames, float from, float to);
float fc_peak(const float *x, uint32_t frames);

// First channel of sub-device `sub` inside a combined device; counts[i] is the size of sub-device i.
int fc_offset(const int *counts, int n, int sub);
#endif
