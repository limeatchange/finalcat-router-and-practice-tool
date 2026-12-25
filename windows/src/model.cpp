#include "model.h"
#include <algorithm>
#include <cmath>
#include <shlobj.h>

using std::wstring;

static const wchar_t *KEY = L"Software\\Finalcat\\Router";

double steadySeconds() {
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

static float linear(double db, double floor) { return db <= floor ? 0 : (float)pow(10, db / 20); }

std::vector<Channels> channelChoices(int count) {
    std::vector<Channels> c;
    for (int i = 0; i + 1 < count; i += 2) c.push_back({i, i + 1});
    for (int i = 0; i < count; i++) c.push_back({i, -1});
    return c;
}

wstring channelLabel(Channels c) {
    wstring l = std::to_wstring(c.left + 1);
    return c.right < 0 ? l + L" · mono" : l + L"–" + std::to_wstring(c.right + 1) + L" · stereo";
}

// ---- Registry ----

static int readInt(const wchar_t *name, int fallback) {
    DWORD v = 0, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, KEY, name, RRF_RT_REG_DWORD, nullptr, &v, &n) ? fallback : (int)v;
}
static wstring readText(const wchar_t *name) {
    wchar_t v[1024];
    DWORD n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, KEY, name, RRF_RT_REG_SZ, nullptr, v, &n) ? L"" : v;
}
static void write(const wchar_t *name, int v) {
    DWORD d = (DWORD)v;
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, name, REG_DWORD, &d, sizeof d);
}
static void write(const wchar_t *name, const wstring &v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, name, REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}

void Model::load(bool stored) {
    s = Settings();
    s.hungarian = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_HUNGARIAN;
    if (!stored) return;
    persist = true;
    wstring lang = readText(L"Language");       // the installer writes it too
    if (!lang.empty()) s.hungarian = lang == L"hu";
    s.input = {readText(L"InputId"), readText(L"InputName")};
    s.output = {readText(L"OutputId"), readText(L"OutputName")};
    auto channel = [](const wchar_t *n, int d, int low) { return std::clamp(readInt(n, d), low, 255); };
    s.inputChannels = {channel(L"InputLeft", 0, 0), channel(L"InputRight", 1, -1)};
    s.outputChannels = {channel(L"OutputLeft", 0, 0), channel(L"OutputRight", 1, -1)};
    s.buffer = std::clamp(readInt(L"Buffer", 128), 16, 4096);
    s.inputDB = std::clamp(readInt(L"InputDB10", 0) / 10.0, -24.0, 24.0);
    s.outputDB = std::clamp(readInt(L"OutputDB10", 0) / 10.0, -60.0, 12.0);
    s.plugin = readText(L"Plugin");
    s.bypass = readInt(L"Bypass", 0);
    s.autoStart = readInt(L"AutoStart", 1);
    s.muted = readInt(L"Muted", 0);
    s.showMeter = readInt(L"ShowMeter", 0);
    s.meterInput = readInt(L"MeterInput", 0);
    s.exclusive = readInt(L"Exclusive", 0);
    Metronome &m = s.metronome;
    m.bpm = std::clamp(readInt(L"MetroBPM10", 1200) / 10.0, BPM_MIN, BPM_MAX);
    int sig = std::clamp(readInt(L"MetroSignature", 2), 0, (int)std::size(SIGNATURES) - 1);
    m.beats = SIGNATURES[sig][0];
    m.unit = SIGNATURES[sig][1];
    m.subdivision = std::clamp(readInt(L"MetroSubdivision", 1), 1, 4);
    m.sound = std::clamp(readInt(L"MetroSound", 0), 0, 7);
    m.poly = readInt(L"MetroPoly", 1);
    m.db = std::clamp(readInt(L"MetroDB10", -90) / 10.0, -40.0, 6.0);
}

void Model::save() {
    if (!persist) return;
    write(L"Language", s.hungarian ? L"hu" : L"en");
    write(L"InputId", s.input.id);
    write(L"InputName", s.input.name);
    write(L"OutputId", s.output.id);
    write(L"OutputName", s.output.name);
    write(L"InputLeft", s.inputChannels.left);
    write(L"InputRight", s.inputChannels.right);
    write(L"OutputLeft", s.outputChannels.left);
    write(L"OutputRight", s.outputChannels.right);
    write(L"Buffer", s.buffer);
    write(L"InputDB10", (int)lround(s.inputDB * 10));
    write(L"OutputDB10", (int)lround(s.outputDB * 10));
    write(L"Plugin", s.plugin);
    write(L"Bypass", s.bypass);
    write(L"AutoStart", s.autoStart);
    write(L"Muted", s.muted);
    write(L"ShowMeter", s.showMeter);
    write(L"MeterInput", s.meterInput);
    write(L"Exclusive", s.exclusive);
    const Metronome &m = s.metronome;
    write(L"MetroBPM10", (int)lround(m.bpm * 10));
    for (int i = 0; i < (int)std::size(SIGNATURES); i++)
        if (SIGNATURES[i][0] == m.beats && SIGNATURES[i][1] == m.unit) write(L"MetroSignature", i);
    write(L"MetroSubdivision", m.subdivision);
    write(L"MetroSound", m.sound);
    write(L"MetroPoly", m.poly);
    write(L"MetroDB10", (int)lround(m.db * 10));
}

// ---- Start and end ----

void Model::start(HWND notify) {
    hwnd = notify;
    if (!fr_init(notify)) {
        status = Status::Failed;
        problem = t(L"A Windows audiorendszere nem érhető el.", L"The Windows audio system is not available.");
        return;
    }
    fr_set_input_gain(linear(s.inputDB, -60));
    fr_set_output_gain(linear(s.outputDB, -60));
    fr_set_bypass(s.bypass);
    fr_set_muted(s.muted);
    fr_set_meter_input(s.meterInput);
    applyMetronome();
    refreshDevices();
    if (!s.plugin.empty()) {
        // The mark is still there if the app crashed soon after loading this plug-in.
        if (readInt(L"PluginGuard", 0)) pluginState = PluginSkipped;
        else loadPlugin();
    }
    if (s.autoStart && !s.input.id.empty() && !s.output.id.empty() && !feedbackRisk()) setEnabled(true);
}

void Model::shutDown() {
    if (quitting) return;
    quitting = true;
    save();
    savePluginState();
    enabled = false;
    fr_shutdown();
    unloadPlugin();
}

// ---- Devices ----

void Model::refreshDevices() {
    static FRDevice list[128];
    int n = fr_devices(true, list, 128);
    inputs.assign(list, list + n);
    n = fr_devices(false, list, 128);
    outputs.assign(list, list + n);
}

// Another USB port can give a device a new id, so the name is the fallback.
const FRDevice *Model::find(const DeviceRef &r, const std::vector<FRDevice> &list) {
    if (r.id.empty()) return nullptr;
    for (auto &d : list) if (r.id == d.id) return &d;
    for (auto &d : list) if (r.name == d.name) return &d;
    return nullptr;
}

bool Model::feedbackRisk() const {
    auto i = inputDevice(), o = outputDevice();
    return i && o && i->builtIn && o->builtIn;
}

void Model::onDevices() { SetTimer(hwnd, TIMER_DEVICES, 250, nullptr); }    // changes arrive in bursts

// ---- Choices ----

static Channels firstChoice(int count) { return count > 1 ? Channels{0, 1} : Channels{0, -1}; }

void Model::chooseInput(const FRDevice &d) {
    if (s.input.id == d.id) return;
    s.input = {d.id, d.name};
    s.inputChannels = firstChoice(d.channels);
    save();
    if (enabled) reconfigure(50);
}

void Model::chooseOutput(const FRDevice &d) {
    if (s.output.id == d.id) return;
    s.output = {d.id, d.name};
    s.outputChannels = firstChoice(d.channels);
    save();
    if (enabled) reconfigure(50);
}

void Model::chooseChannels(bool input, Channels c) {
    Channels &mine = input ? s.inputChannels : s.outputChannels;
    if (mine == c) return;
    mine = c;
    save();
    if (enabled) reconfigure(50);
}

void Model::chooseBuffer(int frames) {
    if (s.buffer == frames) return;
    s.buffer = frames;
    save();
    if (enabled) reconfigure(50);
}

void Model::setExclusive(bool v) {
    s.exclusive = v;
    save();
    if (enabled) reconfigure(50);
}

void Model::setInputDB(double v) { s.inputDB = v; fr_set_input_gain(linear(v, -60)); save(); }
void Model::setOutputDB(double v) { s.outputDB = v; fr_set_output_gain(linear(v, -60)); save(); }
void Model::setMuted(bool v) { s.muted = v; fr_set_muted(v); save(); }
void Model::setBypass(bool v) { s.bypass = v; fr_set_bypass(v); save(); }
void Model::setAutoStart(bool v) { s.autoStart = v; save(); }
void Model::setMeterInput(bool v) { s.meterInput = v; fr_set_meter_input(v); save(); }
void Model::setShowMeter(bool v) { if (!quitting) { s.showMeter = v; save(); } }
void Model::setHungarian(bool v) { s.hungarian = v; save(); }

// ---- Metronome ----

void Model::toggleMetronome() {
    metronomeOn = !metronomeOn;
    fr_metronome_run(metronomeOn);
    // The click needs the audio; never open a built-in microphone onto built-in speakers for it.
    if (metronomeOn && !enabled && !feedbackRisk()) setEnabled(true);
}

void Model::setMetronome(Metronome m) {
    m.bpm = std::clamp(m.bpm, BPM_MIN, BPM_MAX);
    s.metronome = m;
    applyMetronome();
    save();
}

void Model::applyMetronome() {
    const Metronome &m = s.metronome;
    fr_metronome((float)m.bpm, (uint32_t)m.beats, (uint32_t)m.unit, (uint32_t)m.subdivision, (uint32_t)m.sound, m.poly, linear(m.db, -40));
}

// Averages up to the last five taps; a pause of two seconds starts over.
void Model::tapTempo() {
    double now = steadySeconds();
    if (!taps.empty() && now - taps.back() > 2) taps.clear();
    taps.push_back(now);
    if (taps.size() > 5) taps.erase(taps.begin());
    if (taps.size() < 2) return;
    Metronome m = s.metronome;
    m.bpm = round(60 / ((now - taps[0]) / (double)(taps.size() - 1)) * 4 / m.unit);
    setMetronome(m);
}

// ---- Engine ----

void Model::setEnabled(bool on) {
    enabled = on;
    if (on) {
        status = Status::Starting;
        reconfigure(0);
    } else {
        if (metronomeOn) toggleMetronome();
        halt(Status::Off);
    }
    if (changed) changed();
}

void Model::halt(Status next, const wstring &text) {
    KillTimer(hwnd, TIMER_RESTART);
    session = 0;
    runningIn.clear();
    runningOut.clear();
    fr_stop();
    status = next;
    problem = text;
    SetThreadExecutionState(ES_CONTINUOUS);
    if (changed) changed();
}

void Model::reconfigure(UINT ms) { SetTimer(hwnd, TIMER_RESTART, ms, nullptr); }

void Model::startNow() {
    if (!enabled || quitting) return;
    if (s.input.id.empty()) return halt(Status::Waiting, t(L"Válassz bemenetet.", L"Choose an input."));
    if (s.output.id.empty()) return halt(Status::Waiting, t(L"Válassz kimenetet.", L"Choose an output."));
    auto waiting = [&](const DeviceRef &d) { return s.hungarian ? L"Várakozás: " + d.name : L"Waiting for " + d.name; };
    const FRDevice *in = inputDevice(), *out = outputDevice();
    if (!in) return halt(Status::Waiting, waiting(s.input));
    if (!out) return halt(Status::Waiting, waiting(s.output));
    if (std::max(s.inputChannels.left, s.inputChannels.right) >= in->channels) s.inputChannels = firstChoice(in->channels);
    if (std::max(s.outputChannels.left, s.outputChannels.right) >= out->channels) s.outputChannels = firstChoice(out->channels);
    save();

    if (status != Status::Failed) status = Status::Starting;    // an automatic retry leaves the reason on screen
    runningIn = in->id;
    runningOut = out->id;
    FRConfig c{};
    lstrcpynW(c.input, in->id, (int)std::size(c.input));
    lstrcpynW(c.output, out->id, (int)std::size(c.output));
    c.inL = s.inputChannels.left;
    c.inR = s.inputChannels.right;
    c.outL = s.outputChannels.left;
    c.outR = s.outputChannels.right;
    c.buffer = (uint32_t)s.buffer;
    c.exclusive = s.exclusive;
    c.plugin = plugin;
    session = fr_start(&c);
    if (changed) changed();
}

void Model::onStatus(uint32_t which) {
    if (which != session || !enabled) return;
    info = fr_status();
    if (info.session != session) return;
    micDenied = info.error == FR_ACCESS;
    if (info.error == FR_OK) {
        status = Status::Running;
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
        if (changed) changed();
        return;
    }
    if (info.error == FR_LOST || info.error == FR_NO_INPUT || info.error == FR_NO_OUTPUT) {
        // Unplugged, or its settings were changed in Windows: look again shortly.
        halt(Status::Waiting, t(L"Újracsatlakozás…", L"Reconnecting…"));
        SetTimer(hwnd, TIMER_DEVICES, 250, nullptr);
        reconfigure(1000);
        return;
    }
    wchar_t code[16];
    swprintf(code, std::size(code), L"0x%08lX", (unsigned long)info.code);
    wstring text;
    switch (info.error) {
    case FR_ACCESS: text = t(L"A Windows nem engedi az audio bemenetet.", L"Windows does not allow audio input."); break;
    case FR_IN_USE: text = t(L"Egy másik program foglalja az egyik eszközt.", L"Another program is using one of the devices."); break;
    case FR_FORMAT:
        text = s.exclusive ? t(L"Az eszköz nem tud kizárólagos módban működni.", L"The device cannot run in exclusive mode.")
                           : t(L"Az eszköz hangformátuma nem támogatott.", L"The device uses an unsupported sound format.");
        break;
    case FR_CHANNEL: text = t(L"A kiválasztott csatorna nem létezik.", L"The chosen channel does not exist."); break;
    case FR_MEMORY: text = t(L"Kevés a memória.", L"Not enough memory."); break;
    default: text = wstring(t(L"Az audio nem indítható (", L"The audio could not be started (")) + code + L")."; break;
    }
    halt(Status::Failed, text);
    // Another program may let go of the device, or its driver may come back.
    if (info.error == FR_OTHER || info.error == FR_IN_USE) reconfigure(3000);
}

bool Model::onPrepare(double rate) { return plugin && vst_prepare(plugin, rate); }

void Model::onTimer(UINT_PTR id) {
    if (id == TIMER_LIVE) {
        if (plugin) vst_idle(plugin, status == Status::Running);
        uint32_t n = status == Status::Running ? fr_dropouts() : 0;
        if (n != dropouts) {
            dropouts = n;
            if (changed) changed();
        }
        return;
    }
    KillTimer(hwnd, id);
    if (id == TIMER_RESTART) startNow();
    if (id == TIMER_GUARD) write(L"PluginGuard", 0);
    if (id == TIMER_DEVICES) {
        refreshDevices();
        auto in = inputDevice(), out = outputDevice();
        if (enabled && (!in || !out || runningIn != in->id || runningOut != out->id)) reconfigure(50);
        if (changed) changed();
    }
}

// ---- Plug-ins ----

static void scan(const wstring &folder, int depth, std::vector<PluginFile> &out) {
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wstring name = f.cFileName;
        if (name == L"." || name == L"..") continue;
        size_t n = name.size();
        if (n > 5 && !_wcsicmp(name.c_str() + n - 5, L".vst3")) out.push_back({folder + L"\\" + name, name.substr(0, n - 5)});
        else if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && depth) scan(folder + L"\\" + name, depth - 1, out);
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

void Model::scanPlugins() {
    plugins.clear();
    const std::pair<const KNOWNFOLDERID *, const wchar_t *> places[] = {{&FOLDERID_ProgramFilesCommon, L"\\VST3"}, {&FOLDERID_LocalAppData, L"\\Programs\\Common\\VST3"}};
    for (auto &p : places) {
        PWSTR base = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*p.first, 0, nullptr, &base))) scan(wstring(base) + p.second, 3, plugins);
        CoTaskMemFree(base);
    }
    std::sort(plugins.begin(), plugins.end(), [](const PluginFile &a, const PluginFile &b) {
        bool x = a.name.find(L"Helix") != wstring::npos, y = b.name.find(L"Helix") != wstring::npos;
        return x != y ? x : lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
    });
}

wstring Model::stateFile() const {
    PWSTR base = nullptr;
    wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) dir = wstring(base) + L"\\Finalcat Router";
    CoTaskMemFree(base);
    CreateDirectoryW(dir.c_str(), nullptr);
    size_t from = s.plugin.find_last_of(L'\\') + 1;
    return dir + L"\\" + s.plugin.substr(from) + L".state";
}

void Model::loadPlugin() {
    write(L"PluginGuard", 1);
    plugin = vst_load(s.plugin.c_str(), hwnd);
    pluginState = plugin ? PluginOk : PluginFailed;
    if (plugin) vst_restore(plugin, stateFile().c_str());
    SetTimer(hwnd, TIMER_GUARD, plugin ? 10000 : 10, nullptr);
}

void Model::unloadPlugin() {
    if (plugin) vst_free(plugin);
    plugin = nullptr;
    if (persist) write(L"PluginGuard", 0);
}

void Model::savePluginState() {
    if (!plugin) return;
    vst_idle(plugin, status == Status::Running);
    vst_save(plugin, stateFile().c_str());
}

void Model::choosePlugin(const wstring &path) {
    if (path == s.plugin && plugin) return;
    savePluginState();
    fr_stop();                  // the audio thread uses the plug-in
    unloadPlugin();
    pluginState = PluginOk;
    s.plugin = path;
    save();
    if (!path.empty()) loadPlugin();
    if (enabled) reconfigure(0);
    if (changed) changed();
}
