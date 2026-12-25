// A small VST3 host for one stereo effect.
#ifndef FR_VST_H
#define FR_VST_H
#include "engine.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { FR_BLOCK = 1024 };       // largest block given to a plug-in

// Window thread.
VstPlugin *vst_load(const wchar_t *path, HWND notify);
void vst_free(VstPlugin *p);
const wchar_t *vst_name(const VstPlugin *p);
bool vst_prepare(VstPlugin *p, double rate);
bool vst_save(VstPlugin *p, const wchar_t *file);
bool vst_restore(VstPlugin *p, const wchar_t *file);
void vst_open_editor(VstPlugin *p, HICON icon);
// Passes on parameter changes; call it regularly. `audio`: the audio thread is running.
void vst_idle(VstPlugin *p, bool audio);

// Audio thread.
void vst_begin(VstPlugin *p);
void vst_end(VstPlugin *p);
bool vst_process(VstPlugin *p, float *const in[2], float *const out[2], uint32_t frames, double bpm, int beats, int unit, bool playing);
uint32_t vst_latency(const VstPlugin *p);

#ifdef __cplusplus
}
#endif
#endif
