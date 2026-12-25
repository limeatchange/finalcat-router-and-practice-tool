#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <initguid.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <math.h>
#include <mmdeviceapi.h>
#include <stdlib.h>
#include <string.h>

#include "../../Sources/Engine/fc_dsp.h"
#include "../../Sources/Engine/fc_meter.h"
#include "../../Sources/Engine/fc_metro.h"
#include "bridge.h"
#include "engine.h"
#include "vst.h"

_Static_assert(sizeof(FRReadings) == sizeof(FCReadings), "FRReadings mirrors FCReadings");

#define LOAD(x) atomic_load_explicit(&(x), memory_order_relaxed)
#define STORE(x, v) atomic_store_explicit(&(x), v, memory_order_relaxed)
#define RELEASE(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *capture;
    IAudioRenderClient *render;
    HANDLE event;
    double rate;
    uint32_t channels, period, frames;  // period: frames per wake-up, frames: size of the device buffer
    FCFormat format;
    bool exclusive;
} Stream;

static struct {
    HWND notify;
    IMMDeviceEnumerator *devices;
    HANDLE thread, quit;
    FRConfig config;
    uint32_t session;
    CRITICAL_SECTION lock;      // guards status
    FRStatus status;

    _Atomic float inGain, outGain;
    _Atomic bool muted, bypass, fadeOut, meterInput;
    _Atomic float peaks[4];
    _Atomic uint32_t dropouts;
    _Atomic float extraDelay;    // ms the bridge added since the start
    FCMeter meter;
    FCMetro metro;
} E;

static double seconds(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

// ---- Device list ----

static HRESULT STDMETHODCALLTYPE n_query(IMMNotificationClient *c, REFIID iid, void **out) {
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMMNotificationClient)) {
        *out = c;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE n_ref(IMMNotificationClient *c) { (void)c; return 1; }
static HRESULT changed(void) { PostMessageW(E.notify, FR_WM_DEVICES, 0, 0); return S_OK; }
static HRESULT STDMETHODCALLTYPE n_state(IMMNotificationClient *c, LPCWSTR id, DWORD s) { (void)c; (void)id; (void)s; return changed(); }
static HRESULT STDMETHODCALLTYPE n_added(IMMNotificationClient *c, LPCWSTR id) { (void)c; (void)id; return changed(); }
static HRESULT STDMETHODCALLTYPE n_default(IMMNotificationClient *c, EDataFlow f, ERole r, LPCWSTR id) {
    (void)c; (void)f; (void)r; (void)id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE n_property(IMMNotificationClient *c, LPCWSTR id, const PROPERTYKEY key) {
    (void)c; (void)id; (void)key;
    return S_OK;
}
static IMMNotificationClientVtbl notifyVtbl = {n_query, n_ref, n_ref, n_state, n_added, n_added, n_default, n_property};
static IMMNotificationClient notifyClient = {&notifyVtbl};

// PKEY_Device_EnumeratorName
static const PROPERTYKEY KeyEnumerator = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 24};

static bool describe(IMMDevice *dev, FRDevice *d) {
    memset(d, 0, sizeof *d);
    LPWSTR id = NULL;
    if (FAILED(IMMDevice_GetId(dev, &id)) || !id) return false;
    lstrcpynW(d->id, id, ARRAYSIZE(d->id));
    CoTaskMemFree(id);
    IPropertyStore *props = NULL;
    if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(IPropertyStore_GetValue(props, &PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
            lstrcpynW(d->name, v.pwszVal, ARRAYSIZE(d->name));
        PropVariantClear(&v);
        if (SUCCEEDED(IPropertyStore_GetValue(props, &PKEY_AudioEngine_DeviceFormat, &v)) && v.vt == VT_BLOB
            && v.blob.cbSize >= sizeof(PCMWAVEFORMAT)) {
            const WAVEFORMATEX *f = (const WAVEFORMATEX *)v.blob.pBlobData;
            d->channels = f->nChannels;
            d->rate = f->nSamplesPerSec;
        }
        PropVariantClear(&v);
        DWORD form = UnknownFormFactor;
        if (SUCCEEDED(IPropertyStore_GetValue(props, &PKEY_AudioEndpoint_FormFactor, &v)) && v.vt == VT_UI4) form = v.ulVal;
        PropVariantClear(&v);
        bool external = true;
        if (SUCCEEDED(IPropertyStore_GetValue(props, &KeyEnumerator, &v)) && v.vt == VT_LPWSTR)
            external = !_wcsnicmp(v.pwszVal, L"USB", 3) || !_wcsnicmp(v.pwszVal, L"BTH", 3) || !_wcsicmp(v.pwszVal, L"SWD");
        PropVariantClear(&v);
        d->builtIn = !external && (form == Speakers || form == Microphone);
        IPropertyStore_Release(props);
    }
    if (!d->name[0]) lstrcpynW(d->name, d->id, ARRAYSIZE(d->name));
    if (!d->channels) {
        IAudioClient *c = NULL;
        WAVEFORMATEX *f = NULL;
        if (SUCCEEDED(IMMDevice_Activate(dev, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&c)) && SUCCEEDED(IAudioClient_GetMixFormat(c, &f))) {
            d->channels = f->nChannels;
            d->rate = f->nSamplesPerSec;
            CoTaskMemFree(f);
        }
        RELEASE(c);
    }
    return d->channels > 0;
}

int fr_devices(bool input, FRDevice *list, int max) {
    IMMDeviceCollection *all = NULL;
    if (!E.devices || FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(E.devices, input ? eCapture : eRender, DEVICE_STATE_ACTIVE, &all))) return 0;
    UINT count = 0;
    IMMDeviceCollection_GetCount(all, &count);
    int n = 0;
    for (UINT i = 0; i < count && n < max; i++) {
        IMMDevice *dev = NULL;
        if (FAILED(IMMDeviceCollection_Item(all, i, &dev))) continue;
        if (describe(dev, &list[n])) n++;
        IMMDevice_Release(dev);
    }
    IMMDeviceCollection_Release(all);
    return n;
}

// ---- Streams ----

static void close_stream(Stream *s) {
    if (s->client) IAudioClient_Stop(s->client);
    RELEASE(s->capture);
    RELEASE(s->render);
    RELEASE(s->client);
    if (s->event) CloseHandle(s->event);
    memset(s, 0, sizeof *s);
}

static bool read_format(const WAVEFORMATEX *f, Stream *s) {
    WORD tag = f->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22) {
        const GUID *g = &((const WAVEFORMATEXTENSIBLE *)f)->SubFormat;
        tag = IsEqualGUID(g, &KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) ? WAVE_FORMAT_IEEE_FLOAT : IsEqualGUID(g, &KSDATAFORMAT_SUBTYPE_PCM) ? WAVE_FORMAT_PCM : 0;
    }
    if (tag == WAVE_FORMAT_IEEE_FLOAT && f->wBitsPerSample == 32) s->format = FC_F32;
    else if (tag == WAVE_FORMAT_PCM && f->wBitsPerSample == 32) s->format = FC_S32;
    else if (tag == WAVE_FORMAT_PCM && f->wBitsPerSample == 24) s->format = FC_S24;
    else if (tag == WAVE_FORMAT_PCM && f->wBitsPerSample == 16) s->format = FC_S16;
    else return false;
    s->rate = f->nSamplesPerSec;
    s->channels = f->nChannels;
    return true;
}

static HRESULT activate(IMMDevice *dev, IAudioClient **c) {
    return IMMDevice_Activate(dev, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)c);
}

// Asks for the signal without echo cancelling, noise suppression and similar effects.
static bool ask_raw(IAudioClient *c) {
    IAudioClient2 *c2 = NULL;
    if (FAILED(IAudioClient_QueryInterface(c, &IID_IAudioClient2, (void **)&c2))) return false;
    AudioClientProperties p = {0};
    p.cbSize = sizeof p;
    p.eCategory = AudioCategory_Other;
    p.Options = AUDCLNT_STREAMOPTIONS_RAW;
    HRESULT hr = IAudioClient2_SetClientProperties(c2, &p);
    IAudioClient2_Release(c2);
    return SUCCEEDED(hr);
}

// Windows 10 can run the shared engine in blocks shorter than 10 ms where the driver allows it.
static HRESULT init_low_latency(IAudioClient *c, const WAVEFORMATEX *f, uint32_t want, uint32_t *period) {
    IAudioClient3 *c3 = NULL;
    HRESULT hr = IAudioClient_QueryInterface(c, &IID_IAudioClient3, (void **)&c3);
    if (FAILED(hr)) return hr;
    UINT32 def = 0, step = 0, min = 0, max = 0;
    hr = IAudioClient3_GetSharedModeEnginePeriod(c3, f, &def, &step, &min, &max);
    if (SUCCEEDED(hr) && min && step) {
        uint32_t p = min;
        while (p < want && p + step <= max) p += step;
        hr = IAudioClient3_InitializeSharedAudioStream(c3, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, p, f, NULL);
        if (hr == AUDCLNT_E_ENGINE_PERIODICITY_LOCKED) {        // another program already chose
            WAVEFORMATEX *now = NULL;
            if (SUCCEEDED(IAudioClient3_GetCurrentSharedModeEnginePeriod(c3, &now, &p))) {
                CoTaskMemFree(now);
                hr = IAudioClient3_InitializeSharedAudioStream(c3, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, p, f, NULL);
            }
        }
        *period = p;
    } else if (SUCCEEDED(hr)) hr = E_FAIL;
    IAudioClient3_Release(c3);
    return hr;
}

static HRESULT open_shared(IMMDevice *dev, bool input, uint32_t want, double wantRate, Stream *s) {
    HRESULT hr = E_FAIL;
    for (int attempt = input ? 0 : 1; attempt < 3; attempt++) {     // 0: raw + short blocks, 1: short blocks, 2: plain
        RELEASE(s->client);
        if (FAILED(hr = activate(dev, &s->client))) return hr;
        if (attempt == 0 && !ask_raw(s->client)) continue;
        WAVEFORMATEX *f = NULL;
        if (FAILED(hr = IAudioClient_GetMixFormat(s->client, &f))) return hr;
        if (!read_format(f, s)) {
            CoTaskMemFree(f);
            return AUDCLNT_E_UNSUPPORTED_FORMAT;
        }
        uint32_t frames = (uint32_t)lround(want * s->rate / (wantRate > 0 ? wantRate : s->rate));
        if (attempt < 2) hr = init_low_latency(s->client, f, frames, &s->period);
        else {
            hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, f, NULL);
            REFERENCE_TIME def = 0;
            IAudioClient_GetDevicePeriod(s->client, &def, NULL);
            s->period = (uint32_t)lround(def * s->rate / 1e7);
        }
        CoTaskMemFree(f);
        if (SUCCEEDED(hr)) return hr;
        if (hr == AUDCLNT_E_DEVICE_IN_USE || hr == E_ACCESSDENIED || hr == AUDCLNT_E_DEVICE_INVALIDATED) return hr;
    }
    return hr;
}

static HRESULT open_exclusive(IMMDevice *dev, uint32_t want, double wantRate, Stream *s) {
    HRESULT hr = activate(dev, &s->client);
    if (FAILED(hr)) return hr;
    WAVEFORMATEX *mix = NULL;
    if (FAILED(hr = IAudioClient_GetMixFormat(s->client, &mix))) return hr;
    const uint32_t channels = mix->nChannels;
    const DWORD mask = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? ((WAVEFORMATEXTENSIBLE *)mix)->dwChannelMask : channels == 1 ? 4 : channels == 2 ? 3 : 0;
    const double rates[] = {wantRate, mix->nSamplesPerSec, 48000, 44100, 96000, 88200, 192000};
    CoTaskMemFree(mix);
    static const struct { WORD bits, valid; bool isFloat; } kinds[] = {{32, 24, false}, {24, 24, false}, {32, 32, false}, {16, 16, false}, {32, 32, true}};

    WAVEFORMATEXTENSIBLE f = {0};
    bool found = false;
    for (size_t r = 0; r < ARRAYSIZE(rates) && !found; r++)
        for (size_t k = 0; k < ARRAYSIZE(kinds) && !found && rates[r] > 0; k++) {
            f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            f.Format.nChannels = (WORD)channels;
            f.Format.nSamplesPerSec = (DWORD)rates[r];
            f.Format.wBitsPerSample = kinds[k].bits;
            f.Format.nBlockAlign = (WORD)(channels * kinds[k].bits / 8);
            f.Format.nAvgBytesPerSec = f.Format.nSamplesPerSec * f.Format.nBlockAlign;
            f.Format.cbSize = 22;
            f.Samples.wValidBitsPerSample = kinds[k].valid;
            f.dwChannelMask = mask;
            f.SubFormat = kinds[k].isFloat ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
            found = IAudioClient_IsFormatSupported(s->client, AUDCLNT_SHAREMODE_EXCLUSIVE, &f.Format, NULL) == S_OK;
        }
    if (!found) return AUDCLNT_E_UNSUPPORTED_FORMAT;
    read_format(&f.Format, s);

    REFERENCE_TIME def = 0, min = 0;
    IAudioClient_GetDevicePeriod(s->client, &def, &min);
    REFERENCE_TIME time = (REFERENCE_TIME)llround(1e7 * want / (wantRate > 0 ? wantRate : s->rate));
    if (time < min) time = min;
    for (int attempt = 0; attempt < 2; attempt++) {
        hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, time, time, &f.Format, NULL);
        UINT32 aligned = 0;
        if (hr != AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED || FAILED(IAudioClient_GetBufferSize(s->client, &aligned))) break;
        time = (REFERENCE_TIME)(1e7 * aligned / s->rate + 0.5);
        RELEASE(s->client);
        if (FAILED(hr = activate(dev, &s->client))) return hr;
    }
    s->exclusive = SUCCEEDED(hr);
    return hr;
}

static HRESULT open_stream(const wchar_t *id, bool input, uint32_t want, double wantRate, bool exclusive, Stream *s) {
    IMMDevice *dev = NULL;
    HRESULT hr = IMMDeviceEnumerator_GetDevice(E.devices, id, &dev);
    if (FAILED(hr)) return hr;
    hr = exclusive ? open_exclusive(dev, want, wantRate, s) : open_shared(dev, input, want, wantRate, s);
    IMMDevice_Release(dev);
    UINT32 frames = 0;
    if (SUCCEEDED(hr)) hr = IAudioClient_GetBufferSize(s->client, &frames);
    if (FAILED(hr)) return hr;
    s->frames = frames;
    if (s->exclusive || !s->period || s->period > frames) s->period = frames;
    s->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (FAILED(hr = IAudioClient_SetEventHandle(s->client, s->event))) return hr;
    return input ? IAudioClient_GetService(s->client, &IID_IAudioCaptureClient, (void **)&s->capture)
                 : IAudioClient_GetService(s->client, &IID_IAudioRenderClient, (void **)&s->render);
}

// ---- Audio thread ----

typedef struct {
    const FRConfig *c;
    Stream in, out;
    FCBridge bridge;
    float *l, *r;               // one output block
    float wet[2][FR_BLOCK];
    float curIn, curOut;
    float *capL, *capR;
    uint32_t capMax, outMax;
    double heard;               // when input last arrived
    double delay;               // of the bridge at the start, in seconds
} Run;

static void hold_peak(_Atomic float *slot, float v) {
    if (v > LOAD(*slot)) STORE(*slot, v);
}

static HRESULT drain(Run *x) {
    IAudioCaptureClient *cap = x->in.capture;
    for (;;) {
        UINT32 packet = 0;
        HRESULT hr;
        if (!x->in.exclusive) {
            if (FAILED(hr = IAudioCaptureClient_GetNextPacketSize(cap, &packet))) return hr;
            if (!packet) return S_OK;
        }
        BYTE *data = NULL;
        UINT32 frames = 0;
        DWORD flags = 0;
        hr = IAudioCaptureClient_GetBuffer(cap, &data, &frames, &flags, NULL, NULL);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) return S_OK;
        if (FAILED(hr)) return hr;
        const double now = x->heard = seconds();
        const uint32_t size = fc_format_bytes(x->in.format) * x->in.channels;
        for (uint32_t done = 0; done < frames;) {
            uint32_t n = frames - done < x->capMax ? frames - done : x->capMax;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                memset(x->capL, 0, n * sizeof(float));
                memset(x->capR, 0, n * sizeof(float));
            } else {
                const BYTE *from = data + (size_t)done * size;
                fc_unpack(from, x->in.format, x->in.channels, (uint32_t)x->c->inL, x->capL, n);
                if (x->c->inR >= 0) fc_unpack(from, x->in.format, x->in.channels, (uint32_t)x->c->inR, x->capR, n);
                else memcpy(x->capR, x->capL, n * sizeof(float));
            }
            fc_bridge_push(&x->bridge, x->capL, x->capR, n, now);
            done += n;
        }
        if (FAILED(hr = IAudioCaptureClient_ReleaseBuffer(cap, frames))) return hr;
        if (x->in.exclusive) return S_OK;
    }
}

// The same chain as IOProc in FCEngine.m.
static void process(Run *x, float *l, float *r, uint32_t frames) {
    float *dry[2] = {l, r};
    float inTarget = LOAD(E.inGain);
    for (int c = 0; c < 2; c++) {
        fc_ramp(dry[c], frames, x->curIn, inTarget);
        hold_peak(&E.peaks[c], fc_peak(dry[c], frames));
    }
    x->curIn = inTarget;
    bool meterInput = LOAD(E.meterInput);
    if (meterInput) fc_meter_process(&E.meter, l, r, frames);

    if (x->c->plugin && !LOAD(E.bypass)) {
        float *wet[2] = {x->wet[0], x->wet[1]};
        if (vst_process(x->c->plugin, dry, wet, frames, LOAD(E.metro.bpm), (int)LOAD(E.metro.beats), (int)LOAD(E.metro.unit), LOAD(E.metro.running))) {
            memcpy(l, wet[0], frames * sizeof(float));
            memcpy(r, wet[1], frames * sizeof(float));
        }
    }
    bool silent = LOAD(E.muted) || LOAD(E.fadeOut);
    float target = silent ? 0 : LOAD(E.outGain);
    fc_ramp(l, frames, x->curOut, target);
    fc_ramp(r, frames, x->curOut, target);
    x->curOut = target;
    if (!meterInput) fc_meter_process(&E.meter, l, r, frames);
    hold_peak(&E.peaks[2], fc_peak(l, frames));
    hold_peak(&E.peaks[3], fc_peak(r, frames));
    fc_metro_process(&E.metro, l, r, frames, silent);
}

static uint32_t queue_target(const Stream *s) {
    if (s->exclusive) return s->frames;
    // Very short blocks get one spare, so a late thread does not click.
    uint32_t want = s->period < s->rate * 0.005 ? 2 * s->period : s->period;
    return want < s->frames ? want : s->frames;
}

static HRESULT feed(Run *x) {
    UINT32 frames = x->out.frames;
    HRESULT hr;
    if (!x->out.exclusive) {
        UINT32 queued = 0;
        if (FAILED(hr = IAudioClient_GetCurrentPadding(x->out.client, &queued))) return hr;
        uint32_t want = queue_target(&x->out);
        if (queued >= want) return S_OK;
        frames = want - queued;
    }
    BYTE *data = NULL;
    if (FAILED(hr = IAudioRenderClient_GetBuffer(x->out.render, frames, &data))) return hr;
    fc_bridge_pull(&x->bridge, x->l, x->r, frames, seconds());
    STORE(E.dropouts, x->bridge.dropouts);
    STORE(E.extraDelay, (float)(1000 * (fc_bridge_delay(&x->bridge) - x->delay)));
    for (uint32_t o = 0; o < frames; o += FR_BLOCK)
        process(x, x->l + o, x->r + o, frames - o < FR_BLOCK ? frames - o : FR_BLOCK);

    memset(data, 0, (size_t)frames * x->out.channels * fc_format_bytes(x->out.format));
    if (x->c->outR < 0) {
        for (uint32_t i = 0; i < frames; i++) x->l[i] = 0.5f * (x->l[i] + x->r[i]);
    } else fc_pack(data, x->out.format, x->out.channels, (uint32_t)x->c->outR, x->r, frames);
    fc_pack(data, x->out.format, x->out.channels, (uint32_t)x->c->outL, x->l, frames);
    return IAudioRenderClient_ReleaseBuffer(x->out.render, frames, 0);
}

static FRError explain(HRESULT hr, bool input) {
    switch (hr) {
    case E_ACCESSDENIED: return FR_ACCESS;
    case AUDCLNT_E_DEVICE_IN_USE:
    case AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED: return FR_IN_USE;
    case AUDCLNT_E_UNSUPPORTED_FORMAT: return FR_FORMAT;
    case AUDCLNT_E_DEVICE_INVALIDATED: return FR_LOST;
    case E_OUTOFMEMORY: return FR_MEMORY;
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return input ? FR_NO_INPUT : FR_NO_OUTPUT;
    return FR_OTHER;
}

static void report(FRStatus s) {
    EnterCriticalSection(&E.lock);
    E.status = s;
    LeaveCriticalSection(&E.lock);
    PostMessageW(E.notify, FR_WM_STATUS, s.session, 0);
}

static FRError set_up(Run *x, FRStatus *st) {
    HRESULT hr = open_stream(x->c->input, true, x->c->buffer, 0, x->c->exclusive, &x->in);
    if (FAILED(hr)) {
        st->code = hr;
        return explain(hr, true);
    }
    hr = open_stream(x->c->output, false, x->c->buffer, x->in.rate, x->c->exclusive, &x->out);
    if (FAILED(hr)) {
        st->code = hr;
        return explain(hr, false);
    }
    if (x->c->inL >= (int)x->in.channels || x->c->inR >= (int)x->in.channels || x->c->outL >= (int)x->out.channels
        || x->c->outR >= (int)x->out.channels) return FR_CHANNEL;

    x->capMax = 4096;
    x->outMax = x->out.frames;
    x->l = malloc(x->outMax * sizeof(float));
    x->r = malloc(x->outMax * sizeof(float));
    x->capL = malloc(x->capMax * sizeof(float));
    x->capR = malloc(x->capMax * sizeof(float));
    if (!x->l || !x->r || !x->capL || !x->capR || !fc_bridge_init(&x->bridge, x->in.rate, x->out.rate, x->in.period, x->outMax)
        || !fc_metro_prepare(&E.metro, x->out.rate)) return FR_MEMORY;
    // Same rate: a restart keeps the integrated reading going.
    if (E.meter.rate != x->out.rate) fc_meter_init(&E.meter, x->out.rate);

    double rate = x->out.rate;
    if (x->c->plugin && !SendMessageW(E.notify, FR_WM_PREPARE, 0, (LPARAM)&rate)) ((FRConfig *)x->c)->plugin = NULL;

    // Silence first: an exclusive stream must not start on an empty buffer.
    BYTE *data = NULL;
    uint32_t fill = queue_target(&x->out);
    if (SUCCEEDED(IAudioRenderClient_GetBuffer(x->out.render, fill, &data))) IAudioRenderClient_ReleaseBuffer(x->out.render, fill, AUDCLNT_BUFFERFLAGS_SILENT);
    if (FAILED(hr = IAudioClient_Start(x->in.client)) || FAILED(hr = IAudioClient_Start(x->out.client))) {
        st->code = hr;
        return explain(hr, false);
    }

    x->delay = fc_bridge_delay(&x->bridge);
    REFERENCE_TIME outLatency = 0;
    IAudioClient_GetStreamLatency(x->out.client, &outLatency);
    st->rateIn = x->in.rate;
    st->rateOut = x->out.rate;
    st->bufferIn = x->in.period;
    st->bufferOut = x->out.period;
    st->latencyMs = 1000 * (fc_bridge_delay(&x->bridge) + queue_target(&x->out) / x->out.rate) + outLatency / 1e4;
    if (x->c->plugin) st->latencyMs += 1000 * vst_latency(x->c->plugin) / x->out.rate;
    return FR_OK;
}

static DWORD WINAPI audio_thread(void *arg) {
    (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    Run *x = calloc(1, sizeof *x);
    FRStatus st = {0};
    st.session = E.session;
    x->c = &E.config;
    st.error = set_up(x, &st);
    if (st.error == FR_OK) {
        DWORD task = 0;
        HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        if (mm) AvSetMmThreadPriority(mm, AVRT_PRIORITY_CRITICAL);
        else SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        x->curIn = LOAD(E.inGain);
        if (x->c->plugin) vst_begin(x->c->plugin);
        report(st);

        HANDLE wait[3] = {E.quit, x->in.event, x->out.event};
        double fed = seconds(), stopAt = 0;
        x->heard = fed;
        HRESULT hr = S_OK;
        for (;;) {
            DWORD w = WaitForMultipleObjects(stopAt > 0 ? 2 : 3, stopAt > 0 ? wait + 1 : wait, FALSE, 200);
            if (stopAt > 0 && w != WAIT_TIMEOUT) w++;
            if (w == WAIT_OBJECT_0) {       // fade out first, then leave
                STORE(E.fadeOut, true);
                stopAt = seconds() + (2.0 * queue_target(&x->out) + x->out.period) / x->out.rate + 0.002;
            }
            // An exclusive input hands out one buffer per event; a shared one may have more waiting.
            if (w == WAIT_OBJECT_0 + 1 || (w == WAIT_OBJECT_0 + 2 && !x->in.exclusive)) hr = drain(x);
            if (SUCCEEDED(hr) && w == WAIT_OBJECT_0 + 2) {
                hr = feed(x);
                fed = seconds();
            }
            if (stopAt > 0 && seconds() >= stopAt) break;
            if (FAILED(hr) || seconds() - fed > 2 || seconds() - x->heard > 3) {      // some drivers just fall silent when unplugged
                st.error = FAILED(hr) ? explain(hr, false) : FR_LOST;
                st.code = hr;
                break;
            }
        }
        if (x->c->plugin) vst_end(x->c->plugin);
        if (mm) AvRevertMmThreadCharacteristics(mm);
    }
    close_stream(&x->in);
    close_stream(&x->out);
    fc_bridge_free(&x->bridge);
    free(x->l);
    free(x->r);
    free(x->capL);
    free(x->capR);
    free(x);
    if (st.error != FR_OK) report(st);
    CoUninitialize();
    return 0;
}

// ---- Window thread ----

bool fr_init(HWND notify) {
    E.notify = notify;
    InitializeCriticalSection(&E.lock);
    E.quit = CreateEventW(NULL, FALSE, FALSE, NULL);
    STORE(E.inGain, 1);
    STORE(E.outGain, 1);
    fc_metro_init(&E.metro);
    fc_meter_init(&E.meter, 48000);
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&E.devices))) return false;
    IMMDeviceEnumerator_RegisterEndpointNotificationCallback(E.devices, &notifyClient);
    return true;
}

uint32_t fr_start(const FRConfig *c) {
    fr_stop();
    E.config = *c;
    E.session++;
    STORE(E.fadeOut, false);
    STORE(E.dropouts, 0);
    STORE(E.extraDelay, 0);
    ResetEvent(E.quit);
    E.thread = CreateThread(NULL, 0, audio_thread, NULL, 0, NULL);
    return E.session;
}

void fr_stop(void) {
    if (!E.thread) return;
    SetEvent(E.quit);
    // The thread may be waiting for FR_WM_PREPARE, so sent messages are served meanwhile.
    while (MsgWaitForMultipleObjects(1, &E.thread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
        MSG m;
        PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    }
    CloseHandle(E.thread);
    E.thread = NULL;
}

void fr_shutdown(void) {
    fr_stop();
    if (E.devices) {
        IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(E.devices, &notifyClient);
        RELEASE(E.devices);
    }
    fc_metro_free(&E.metro);
}

FRStatus fr_status(void) {
    EnterCriticalSection(&E.lock);
    FRStatus s = E.status;
    LeaveCriticalSection(&E.lock);
    return s;
}

void fr_set_input_gain(float g) { STORE(E.inGain, g); }
void fr_set_output_gain(float g) { STORE(E.outGain, g); }
void fr_set_muted(bool m) { STORE(E.muted, m); }
void fr_set_bypass(bool b) { STORE(E.bypass, b); }
void fr_set_meter_input(bool input) {
    STORE(E.meterInput, input);
    fr_reset_meter(FC_RESET_LOUDNESS | FC_RESET_LRA | FC_RESET_PEAKS);
}
void fr_take_peaks(float four[4]) {
    for (int i = 0; i < 4; i++) four[i] = atomic_exchange_explicit(&E.peaks[i], 0, memory_order_relaxed);
}
FRReadings fr_readings(void) {
    FCReadings r;
    FRReadings out;
    fc_meter_read(&E.meter, &r);
    memcpy(&out, &r, sizeof out);
    return out;
}
void fr_reset_meter(uint32_t what) { fc_meter_reset(&E.meter, what); }
uint32_t fr_dropouts(void) { return LOAD(E.dropouts); }
float fr_extra_delay(void) { return LOAD(E.extraDelay); }
void fr_metronome_run(bool on) { STORE(E.metro.running, on); }
void fr_metronome(float bpm, uint32_t beats, uint32_t unit, uint32_t subdivision, uint32_t sound, bool poly, float gain) {
    STORE(E.metro.bpm, bpm);
    STORE(E.metro.beats, beats);
    STORE(E.metro.unit, unit);
    STORE(E.metro.subdivision, subdivision);
    STORE(E.metro.sound, sound);
    STORE(E.metro.polyphonic, poly);
    STORE(E.metro.gain, gain);
}
int fr_metronome_beat(void) { return LOAD(E.metro.beat); }
