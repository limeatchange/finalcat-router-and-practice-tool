#include "fc_metro.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { S_DIGITAL, S_WOOD, S_CLAVES, S_COWBELL, S_RIM, S_HAT, S_TICK, S_DRUM };
_Static_assert(S_DRUM + 1 == FC_CLICK_SOUNDS, "one enum entry per sound");

static double sine(double hz, double t) { return sin(2 * M_PI * hz * t); }

static void render(float *out, uint32_t n, double rate, int sound, double pitch) {
    uint32_t seed = 0x9E3779B9u;
    double low = 0, sweep = 0, peak = 0;
    for (uint32_t i = 0; i < n; i++) {
        double t = i / rate, x = 0;
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        double noise = (double)seed / 2147483648.0 - 1;
        low += (1 - exp(-2 * M_PI * 5000 / rate)) * (noise - low);
        double bright = noise - low;    // high-passed near 5 kHz
        switch (sound) {
        case S_DIGITAL: x = sine(1000 * pitch, t) * exp(-t / 0.018); break;
        case S_WOOD:
            x = sine(820 * pitch, t) * exp(-t / 0.014) + 0.55 * sine(1370 * pitch, t) * exp(-t / 0.008) + 0.25 * noise * exp(-t / 0.0015);
            break;
        case S_CLAVES: x = sine(2350 * pitch, t) * exp(-t / 0.022) + 0.15 * noise * exp(-t / 0.001); break;
        case S_COWBELL: {
            double a = tanh(3 * sine(562 * pitch, t)), b = tanh(3 * sine(845 * pitch, t));
            x = (a + b) * (0.6 * exp(-t / 0.012) + 0.4 * exp(-t / 0.055));
            break;
        }
        case S_RIM: x = sine(1720 * pitch, t) * exp(-t / 0.005) + 0.7 * sine(480 * pitch, t) * exp(-t / 0.009) + 0.5 * noise * exp(-t / 0.004); break;
        case S_HAT: x = bright * exp(-t / (0.014 * pitch * pitch)) ; break;
        case S_TICK: x = bright * exp(-t / 0.0012) + 0.6 * sine(3200 * pitch, t) * exp(-t / 0.0025); break;
        case S_DRUM:
            sweep += (150 * pitch + 260 * exp(-t / 0.012)) / rate;
            x = sin(2 * M_PI * sweep) * exp(-t / 0.05) + 0.2 * noise * exp(-t / 0.002);
            break;
        }
        double in = t / 0.0003, tail = (n - 1 - i) / (0.01 * rate);     // no edge clicks
        x *= (in < 1 ? in : 1) * (tail < 1 ? tail : 1);
        out[i] = (float)x;
        if (fabs(x) > peak) peak = fabs(x);
    }
    for (uint32_t i = 0; i < n && peak > 0; i++) out[i] = (float)(out[i] * 0.8 / peak);
}

void fc_metro_init(FCMetro *m) {
    memset(m, 0, sizeof *m);
    atomic_store(&m->bpm, 120);
    atomic_store(&m->beats, 4);
    atomic_store(&m->unit, 4);
    atomic_store(&m->subdivision, 1);
    atomic_store(&m->gain, 0.5f);
    atomic_store(&m->beat, -1);
}

bool fc_metro_prepare(FCMetro *m, double rate) {
    if (m->table && m->rate == rate) return true;
    static const double pitch[FC_CLICK_PITCHES] = {0.75, 1, 1.5};
    uint32_t n = (uint32_t)(rate * 0.2);
    float *table = calloc((size_t)n * FC_CLICK_SOUNDS * FC_CLICK_PITCHES, sizeof(float));
    if (!table) return false;
    for (int s = 0; s < FC_CLICK_SOUNDS; s++)
        for (int p = 0; p < FC_CLICK_PITCHES; p++)
            render(table + (size_t)n * (s * FC_CLICK_PITCHES + p), n, rate, s, pitch[p]);
    memset(m->voices, 0, sizeof m->voices);
    free(m->table);
    m->table = table;
    m->length = n;
    m->rate = rate;
    return true;
}

void fc_metro_free(FCMetro *m) {
    free(m->table);
    m->table = 0;
}

int fc_metro_accent(uint32_t beat, uint32_t beats, uint32_t unit) {
    if (beat == 0) return 2;
    if (unit != 8) return 0;
    if (beats == 5) return beat == 3;
    if (beats == 7) return beat == 2 || beat == 4;
    return beats > 3 && beats % 3 == 0 && beat % 3 == 0;
}

static void trigger(FCMetro *m, bool onBeat, int accent) {
    bool poly = atomic_load_explicit(&m->polyphonic, memory_order_relaxed);
    uint32_t sound = atomic_load_explicit(&m->sound, memory_order_relaxed);
    if (sound >= FC_CLICK_SOUNDS) sound = 0;
    // Monophonic: one pitch, and a new click cuts off the old one.
    int pitch = !poly ? 1 : !onBeat ? 0 : accent ? 2 : 1;
    float gain = !onBeat ? 0.4f : accent == 2 ? 1.0f : accent == 1 ? 0.8f : 0.6f;

    FCVoice *slot = 0;
    for (int i = 0; i < FC_VOICES; i++) {
        FCVoice *v = &m->voices[i];
        if (!poly) v->cut = true;
        if (!v->data) slot = slot && !slot->data ? slot : v;
        else if (!slot || (slot->data && v->pos > slot->pos)) slot = v;
    }
    *slot = (FCVoice){m->table + (size_t)m->length * (sound * FC_CLICK_PITCHES + (uint32_t)pitch), 0, gain, 1, false};
}

void fc_metro_process(FCMetro *m, float *l, float *r, uint32_t frames, bool silent) {
    if (!m->table || !frames) return;
    bool running = atomic_load_explicit(&m->running, memory_order_relaxed);
    uint32_t beats = atomic_load_explicit(&m->beats, memory_order_relaxed);
    uint32_t unit = atomic_load_explicit(&m->unit, memory_order_relaxed);
    uint32_t sub = atomic_load_explicit(&m->subdivision, memory_order_relaxed);
    double bpm = atomic_load_explicit(&m->bpm, memory_order_relaxed);
    if (beats < 1 || beats > FC_MAX_BEATS) beats = 4;
    if (unit != 8) unit = 4;
    if (sub < 1 || sub > 4) sub = 1;
    if (!(bpm >= 20 && bpm <= 400)) bpm = 120;
    double advance = bpm / 60 * (unit / 4.0) * sub / m->rate;

    if (running && !m->wasRunning) {
        m->phase = 1;           // first click at once
        m->step = 0;
    }
    if (!running && m->wasRunning) {
        for (int i = 0; i < FC_VOICES; i++) m->voices[i].cut = true;
        atomic_store_explicit(&m->beat, -1, memory_order_relaxed);
    }
    m->wasRunning = running;

    float target = silent ? 0 : atomic_load_explicit(&m->gain, memory_order_relaxed);
    float slope = (target - m->level) / (float)frames;
    float fadeStep = (float)(1 / (0.002 * m->rate));
    for (uint32_t i = 0; i < frames; i++) {
        if (running) {
            if (m->phase >= 1) {
                m->phase -= 1;
                if (m->step >= beats * sub) m->step = 0;
                uint32_t beat = m->step / sub;
                bool onBeat = m->step % sub == 0;
                trigger(m, onBeat, onBeat ? fc_metro_accent(beat, beats, unit) : 0);
                if (onBeat) atomic_store_explicit(&m->beat, (int)beat, memory_order_relaxed);
                m->step++;
            }
            m->phase += advance;
        }
        float x = 0;
        for (int v = 0; v < FC_VOICES; v++) {
            FCVoice *o = &m->voices[v];
            if (!o->data) continue;
            x += o->data[o->pos] * o->gain * o->fade;
            if (o->cut) o->fade -= fadeStep;
            if (++o->pos >= m->length || o->fade <= 0) o->data = 0;
        }
        m->level += slope;
        l[i] += x * m->level;
        r[i] += x * m->level;
    }
    m->level = target;
}
