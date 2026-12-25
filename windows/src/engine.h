// Audio engine for Windows: WASAPI input -> plug-in -> meters, metronome -> WASAPI output.
// Call everything from the window thread. Plain C types only, so the C++ interface can include it.
#ifndef FR_ENGINE_H
#define FR_ENGINE_H
#include <stdbool.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VstPlugin VstPlugin;

typedef struct {
    wchar_t id[260];
    wchar_t name[200];
    int channels;
    double rate;
    bool builtIn;               // part of the computer, not USB or Bluetooth
} FRDevice;

// Same order as FCReadings in fc_meter.h.
typedef struct {
    float momentary, momentaryMax, shortTerm, integrated, lra;
    float vu[2], ppm[2], ppmMax[2], truePeak[2], truePeakMax[2];
} FRReadings;

typedef enum { FR_OK, FR_NO_INPUT, FR_NO_OUTPUT, FR_ACCESS, FR_IN_USE, FR_FORMAT, FR_CHANNEL, FR_MEMORY, FR_OTHER, FR_LOST } FRError;

typedef struct {
    wchar_t input[260], output[260];
    int inL, inR, outL, outR;   // R is -1 for mono
    uint32_t buffer;            // wanted block, in output frames
    bool exclusive;
    VstPlugin *plugin;
} FRConfig;

typedef struct {
    uint32_t session;           // as returned by fr_start
    FRError error;
    long code;                  // HRESULT for FR_OTHER
    double rateIn, rateOut, latencyMs;
    uint32_t bufferIn, bufferOut;
} FRStatus;

// Messages to the window given to fr_init.
enum {
    FR_WM_STATUS = WM_APP + 1,  // started or failed: read fr_status
    FR_WM_DEVICES,              // a device came, went or changed
    FR_WM_PREPARE,              // sent, not posted: prepare the plug-in for *(double *)lParam
    FR_WM_PLUGIN                // the plug-in asks for a restart
};

bool fr_init(HWND notify);
void fr_shutdown(void);
int fr_devices(bool input, FRDevice *list, int max);

uint32_t fr_start(const FRConfig *c);
void fr_stop(void);
FRStatus fr_status(void);

void fr_set_input_gain(float g);
void fr_set_output_gain(float g);
void fr_set_muted(bool m);
void fr_set_bypass(bool b);
void fr_set_meter_input(bool input);
void fr_take_peaks(float four[4]);
FRReadings fr_readings(void);
void fr_reset_meter(uint32_t what);     // 1 loudness, 2 LRA, 4 peaks
uint32_t fr_dropouts(void);
float fr_extra_delay(void);             // ms added after dropouts, on top of FRStatus.latencyMs
void fr_metronome_run(bool on);
void fr_metronome(float bpm, uint32_t beats, uint32_t unit, uint32_t subdivision, uint32_t sound, bool poly, float gain);
int fr_metronome_beat(void);

#ifdef __cplusplus
}
#endif
#endif
