// Stereo programme meter: ITU-R BS.1770-4 / EBU R 128 loudness, LRA (EBU Tech 3342), true peak,
// PPM (IEC 60268-10 Type I) and VU. Real-time safe after fc_meter_init: no allocation, no locks.
#ifndef FC_METER_H
#define FC_METER_H
#include <stdatomic.h>
#include <stdint.h>

#define FC_SILENCE -200.0f      // reported when there is nothing to show

enum { FC_RESET_LOUDNESS = 1, FC_RESET_LRA = 2, FC_RESET_PEAKS = 4 };

typedef struct {
    float momentary, momentaryMax, shortTerm, integrated;   // LUFS
    float lra;                                              // LU
    float vu[2], ppm[2], ppmMax[2];                         // dBFS, a sine reads its peak level
    float truePeak[2], truePeakMax[2];                      // dBTP
} FCReadings;

enum { FC_FIR_TAPS = 16, FC_PHASES = 4, FC_SUBBLOCKS = 120, FC_BINS = 1600 };

typedef struct {
    double b[3], a[2], z[2][2];
} FCBiquad;

typedef struct {
    double rate;
    FCBiquad shelf, highpass;
    // 25 ms sub-blocks, so the bars move 40 times a second; 16 make a momentary window, 120 a short-term one.
    double energy, sub[FC_SUBBLOCKS];
    uint32_t filled, blockFrames, subCount, subNext, sinceGate;
    // 0.05 LU bins from -70 LUFS up.
    double gateEnergy[FC_BINS];
    uint32_t gateCount[FC_BINS], lraCount[FC_BINS];

    float fir[FC_PHASES][FC_FIR_TAPS];
    float history[2][2 * FC_FIR_TAPS];
    uint32_t historyPos;
    float attack, decay, vuCoef;
    float ppm[2], tp[2], vu1[2], vu2[2];
    float ppmMax[2], tpMax[2];

    _Atomic uint32_t resets;
    _Atomic float out[16];
} FCMeter;

void fc_meter_init(FCMeter *m, double rate);
void fc_meter_process(FCMeter *m, const float *l, const float *r, uint32_t frames);
// From any thread; takes effect at the next processed block.
void fc_meter_reset(FCMeter *m, uint32_t what);
void fc_meter_read(FCMeter *m, FCReadings *out);
#endif
