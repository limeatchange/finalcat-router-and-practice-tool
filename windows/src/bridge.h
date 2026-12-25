// Carries stereo audio from one device clock to another: a FIFO, a variable-ratio sinc resampler, and a slow
// control loop that keeps the delay constant while the two clocks drift apart.
// One thread only. Real-time safe after fc_bridge_init: no allocation, no locks.
#ifndef FC_BRIDGE_H
#define FC_BRIDGE_H
#include <stdbool.h>
#include <stdint.h>

enum { FC_KERNEL_PHASES = 256, FC_KERNEL_TAPS = 48 };

typedef struct {
    double rateIn, rateOut;
    float *kernel;              // (phases + 1) x taps
    uint32_t taps;
    float *fifo[2];
    uint32_t capacity, length;
    double pos;                 // read position in the FIFO
    double arrived;             // when the last block came in, in seconds
    double periodIn;            // capture block, in input frames
    double margin;              // extra delay against late threads, in input frames; grows after a dropout
    double error, drift, age;   // control loop: smoothed error (s), learned clock difference, running time (s)
    bool primed;
    float fade;
    uint32_t dropouts;
} FCBridge;

bool fc_bridge_init(FCBridge *b, double rateIn, double rateOut, uint32_t periodIn, uint32_t maxOut);
void fc_bridge_free(FCBridge *b);
// `now` is any steady clock in seconds, the same for both calls.
void fc_bridge_push(FCBridge *b, const float *l, const float *r, uint32_t frames, double now);
// Always fills l and r; silence until enough input has arrived.
void fc_bridge_pull(FCBridge *b, float *l, float *r, uint32_t frames, double now);
// Delay added by the bridge, in seconds, without the output block itself.
double fc_bridge_delay(const FCBridge *b);

// Interleaved device samples. S32 also covers 24 bits in a 32-bit container.
typedef enum { FC_F32, FC_S32, FC_S24, FC_S16 } FCFormat;
uint32_t fc_format_bytes(FCFormat f);
void fc_unpack(const void *src, FCFormat f, uint32_t channels, uint32_t channel, float *dst, uint32_t frames);
void fc_pack(void *dst, FCFormat f, uint32_t channels, uint32_t channel, const float *src, uint32_t frames);
#endif
