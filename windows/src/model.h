// Settings and behaviour, without any drawing.
#pragma once
#include "engine.h"
#include "vst.h"
#include <string>
#include <vector>

struct Msg {
    const wchar_t *hu, *en;
};

struct Channels {
    int left = 0, right = 1;    // right is -1 for mono
    bool operator==(const Channels &o) const { return left == o.left && right == o.right; }
};
std::vector<Channels> channelChoices(int count);
std::wstring channelLabel(Channels c);

struct DeviceRef {              // remembered even while unplugged
    std::wstring id, name;
};

struct Metronome {
    double bpm = 120;
    int beats = 4, unit = 4, subdivision = 1, sound = 0;
    bool poly = true;
    double db = -9;
};

struct Settings {
    DeviceRef input, output;
    Channels inputChannels, outputChannels;
    int buffer = 128;
    double inputDB = 0, outputDB = 0;
    std::wstring plugin;        // path of the .vst3
    bool bypass = false, autoStart = true, muted = false, showMeter = false, meterInput = false, exclusive = false, hungarian = false;
    Metronome metronome;
};

struct PluginFile {
    std::wstring path, name;
};

enum class Status { Off, Starting, Waiting, Running, Failed };

constexpr float SILENT = -200;
constexpr double BPM_MIN = 30, BPM_MAX = 300;
constexpr int BUFFERS[] = {32, 64, 128, 256, 512, 1024};
constexpr int SIGNATURES[][2] = {{2, 4}, {3, 4}, {4, 4}, {5, 4}, {6, 4}, {7, 4}, {3, 8}, {5, 8}, {6, 8}, {7, 8}, {9, 8}, {12, 8}};

struct Model {
    Settings s;
    std::vector<FRDevice> inputs, outputs;
    std::vector<PluginFile> plugins;
    Status status = Status::Off;
    std::wstring problem;       // text for Waiting and Failed
    FRStatus info{};
    uint32_t dropouts = 0;
    bool enabled = false, metronomeOn = false, micDenied = false;
    VstPlugin *plugin = nullptr;
    enum { PluginOk, PluginFailed, PluginSkipped } pluginState = PluginOk;

    void (*changed)() = nullptr;    // the windows need redrawing

    const wchar_t *t(const wchar_t *hu, const wchar_t *en) const { return s.hungarian ? hu : en; }
    const wchar_t *t(Msg m) const { return t(m.hu, m.en); }

    void load(bool stored);
    void start(HWND notify);
    void shutDown();
    void savePluginState();

    const FRDevice *inputDevice() const { return find(s.input, inputs); }
    const FRDevice *outputDevice() const { return find(s.output, outputs); }
    bool feedbackRisk() const;

    void setEnabled(bool on);
    void chooseInput(const FRDevice &d);
    void chooseOutput(const FRDevice &d);
    void chooseChannels(bool input, Channels c);
    void chooseBuffer(int frames);
    void choosePlugin(const std::wstring &path);
    void setInputDB(double v);
    void setOutputDB(double v);
    void setMuted(bool v);
    void setBypass(bool v);
    void setAutoStart(bool v);
    void setExclusive(bool v);
    void setMeterInput(bool v);
    void setShowMeter(bool v);
    void setHungarian(bool v);
    void toggleMetronome();
    void setMetronome(Metronome m);
    void tapTempo();
    void scanPlugins();

    // From the window procedure.
    void onStatus(uint32_t session);
    void onDevices();
    bool onPrepare(double rate);
    void onTimer(UINT_PTR id);
    void reconfigure(UINT ms);

private:
    HWND hwnd = nullptr;
    uint32_t session = 0;
    std::wstring runningIn, runningOut;
    std::vector<double> taps;
    bool quitting = false, persist = false;

    static const FRDevice *find(const DeviceRef &r, const std::vector<FRDevice> &list);
    void startNow();
    void halt(Status next, const std::wstring &text = L"");
    void save();
    void applyMetronome();
    void loadPlugin();
    void unloadPlugin();
    void refreshDevices();
    std::wstring stateFile() const;
};

enum : UINT_PTR { TIMER_LIVE = 1, TIMER_RESTART, TIMER_GUARD, TIMER_DEVICES };
double steadySeconds();
