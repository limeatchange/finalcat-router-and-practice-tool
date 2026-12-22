// Sample-accurate metronome with synthesised clicks.
// Real-time safe except fc_metro_prepare / fc_metro_free, which allocate.
#ifndef FC_METRO_H
#define FC_METRO_H
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

enum { FC_CLICK_SOUNDS = 8, FC_CLICK_PITCHES = 3, FC_VOICES = 12, FC_MAX_BEATS = 16 };

typedef struct {
    const float *data;      // NULL = free
    uint32_t pos;
    float gain;
    float fade;             // 1 = playing; falls to 0 when cut off
    bool cut;
} FCVoice;

typedef struct {
    double rate;
    float *table;           // sounds x pitches x length
    uint32_t length;
    FCVoice voices[FC_VOICES];
    double phase;           // progress towards the next click, 0...1
    uint32_t step;          // clicks since the start of the bar
    bool wasRunning;
    float level;            // smoothed output level

    _Atomic bool running;
    _Atomic bool polyphonic;
    _Atomic float bpm;      // quarter notes per minute, whatever the time signature
    _Atomic uint32_t beats, unit, subdivision, sound;
    _Atomic float gain;
    _Atomic int beat;       // beat now sounding, -1 when stopped
} FCMetro;

void fc_metro_init(FCMetro *m);
// Renders the clicks for this sample rate. Only while no audio is running.
bool fc_metro_prepare(FCMetro *m, double rate);
void fc_metro_free(FCMetro *m);
// Mixes the clicks into l and r. `silent` keeps the beat but fades the sound out.
void fc_metro_process(FCMetro *m, float *l, float *r, uint32_t frames, bool silent);
// 2 = first beat, 1 = start of a group (3+3 in 6/8, 3+2 in 5/8, 2+2+3 in 7/8), 0 = plain.
int fc_metro_accent(uint32_t beat, uint32_t beats, uint32_t unit);
#endif
