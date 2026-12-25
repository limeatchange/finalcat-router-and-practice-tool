// The windows, drawn with Direct2D. Each window is composed once per change into a bitmap;
// only the meters are redrawn 60 times a second.
#include "model.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windowsx.h>

using std::wstring;

template <class T> static void release(T *&p) {
    if (p) p->Release();
    p = nullptr;
}

static Model M;
static ID2D1Factory *d2d;
static IDWriteFactory *dwrite;
static IWICImagingFactory *wic;
static IWICFormatConverter *pictures[2];    // logo, wordmark
static HICON appIcon, appIconSmall;

// ---- Colours ----

using Color = D2D1_COLOR_F;
static Color rgb(float r, float g, float b, float a = 1) { return {r, g, b, a}; }
static Color white(float a) { return {1, 1, 1, a}; }
static const Color GOLD = rgb(.784f, .635f, .396f), GOLD_LIGHT = rgb(.89f, .76f, .53f), GOLD_DARK = rgb(.58f, .45f, .25f), ORANGE = rgb(1, .416f, .227f),
                   CYAN = rgb(.35f, .85f, .95f), RED = rgb(1, .27f, .23f), GREEN = rgb(.2f, .82f, .35f), BACK = rgb(.075f, .075f, .082f),
                   TEXT = white(.92f), DIM = white(.58f), CONTROL = white(.11f), TRACK = white(.1f), BLACK = rgb(0, 0, 0);

// ---- Meter values ----

struct MeterFrame {
    float levels[4] = {};       // input L, R, output L, R; linear
    FRReadings now, held;       // held: recent peaks, they stay 1.5 s
    int beat = -1;
    MeterFrame() {
        FRReadings e;
        std::fill_n((float *)&e, sizeof e / sizeof(float), SILENT);
        e.lra = 0;
        now = held = e;
    }
};
static MeterFrame F;
static double frameAt, heldAt[5];

static void readMeters() {
    double now = steadySeconds(), dt = std::min(now - frameAt, .25);
    frameAt = now;
    float peaks[4], fall = (float)pow(10, -39 * dt / 20);
    fr_take_peaks(peaks);
    for (int i = 0; i < 4; i++) {
        float old = F.levels[i] * fall;
        F.levels[i] = std::max(peaks[i], old < .0005f ? 0 : old);
    }
    F.now = fr_readings();
    float *from[] = {&F.now.momentary, &F.now.vu[0], &F.now.vu[1], &F.now.ppm[0], &F.now.ppm[1]};
    float *to[] = {&F.held.momentary, &F.held.vu[0], &F.held.vu[1], &F.held.ppm[0], &F.held.ppm[1]};
    for (int i = 0; i < 5; i++)
        if (*from[i] >= *to[i] || now - heldAt[i] > 1.5) {
            *to[i] = *from[i];
            heldAt[i] = now;
        }
    F.beat = fr_metronome_beat();
}

// The bars drop; the integrated value, LRA and maxima stay readable.
static void dropMeters() {
    MeterFrame f;
    f.now.momentaryMax = F.now.momentaryMax;
    f.now.integrated = F.now.integrated;
    f.now.lra = F.now.lra;
    for (int i = 0; i < 2; i++) {
        f.now.ppmMax[i] = F.now.ppmMax[i];
        f.now.truePeakMax[i] = F.now.truePeakMax[i];
    }
    F = f;
}

// ---- Drawing ----

struct Paint {
    ID2D1RenderTarget *t;
    ID2D1SolidColorBrush *brush = nullptr;

    explicit Paint(ID2D1RenderTarget *target) : t(target) { t->CreateSolidColorBrush(TEXT, &brush); }
    ~Paint() { release(brush); }
    Paint(const Paint &) = delete;

    ID2D1Brush *ink(Color c) {
        brush->SetColor(c);
        return brush;
    }
    void fill(float x, float y, float w, float h, Color c, float r = 0) {
        if (w <= 0 || h <= 0) return;
        if (r > 0) t->FillRoundedRectangle(D2D1::RoundedRect({x, y, x + w, y + h}, r, r), ink(c));
        else t->FillRectangle({x, y, x + w, y + h}, ink(c));
    }
    void frame(float x, float y, float w, float h, Color c, float r, float width = 1) {
        t->DrawRoundedRectangle(D2D1::RoundedRect({x + width / 2, y + width / 2, x + w - width / 2, y + h - width / 2}, r, r), ink(c), width);
    }
    void circle(float x, float y, float r, Color c) { t->FillEllipse({{x, y}, r, r}, ink(c)); }
    void ring(float x, float y, float r, Color c, float width) { t->DrawEllipse({{x, y}, r, r}, ink(c), width); }
    void line(float x0, float y0, float x1, float y1, Color c, float width) { t->DrawLine({x0, y0}, {x1, y1}, ink(c), width); }
    void shape(std::initializer_list<D2D1_POINT_2F> points, Color c) {
        ID2D1PathGeometry *g = nullptr;
        ID2D1GeometrySink *s = nullptr;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(*points.begin(), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLines(points.begin() + 1, (UINT32)points.size() - 1);
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            t->FillGeometry(g, ink(c));
        }
        release(s);
        release(g);
    }
    // Degrees, clockwise from three o'clock.
    void arc(float x, float y, float r, float from, float to, Color c, float width) {
        ID2D1PathGeometry *g = nullptr;
        ID2D1GeometrySink *s = nullptr;
        auto at = [&](float a) { return D2D1::Point2F(x + r * cosf(a * .0174533f), y + r * sinf(a * .0174533f)); };
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(at(from), D2D1_FIGURE_BEGIN_HOLLOW);
for (int i = 1; i <= 24; i++) s->AddLine(at(from + (to - from) * (float)i / 24));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            s->Close();
            t->DrawGeometry(g, ink(c), width);
        }
        release(s);
        release(g);
    }

    static IDWriteTextFormat *font(float size, int weight) {
        struct Entry { float size; int weight; IDWriteTextFormat *f; };
        static std::vector<Entry> all;
        for (auto &e : all) if (e.size == size && e.weight == weight) return e.f;
        IDWriteTextFormat *f = nullptr;
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        if (f) {
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            IDWriteInlineObject *dots = nullptr;
            DWRITE_TRIMMING trim = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            dwrite->CreateEllipsisTrimmingSign(f, &dots);
            f->SetTrimming(&trim, dots);
            release(dots);
        }
        all.push_back({size, weight, f});
        return f;
    }
    // Centred vertically in h. align: 0 left, 1 centre, 2 right.
    void text(const wstring &s, float x, float y, float w, float h, float size, Color c, int weight = 400, int align = 0, bool wrap = false) {
        IDWriteTextFormat *f = font(size, weight);
        if (!f) return;
        f->SetTextAlignment(align == 0 ? DWRITE_TEXT_ALIGNMENT_LEADING : align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        t->DrawText(s.c_str(), (UINT32)s.size(), f, {x, y, x + w, y + h}, ink(c));
    }
    static D2D1_SIZE_F measure(const wstring &s, float size, int weight = 400, float wrapAt = 0) {
        IDWriteTextFormat *f = font(size, weight);
        IDWriteTextLayout *l = nullptr;
        DWRITE_TEXT_METRICS m = {};
        if (f) {
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            f->SetWordWrapping(wrapAt > 0 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            if (SUCCEEDED(dwrite->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, wrapAt > 0 ? wrapAt : 4000, 1000, &l))) l->GetMetrics(&m);
        }
        release(l);
        return {ceilf(m.widthIncludingTrailingWhitespace), ceilf(m.height)};
    }
    void picture(int which, float x, float y, float h) {
        ID2D1Bitmap *b = nullptr;
        if (!pictures[which] || FAILED(t->CreateBitmapFromWicBitmap(pictures[which], nullptr, &b))) return;
        D2D1_SIZE_F s = b->GetSize();
        t->DrawBitmap(b, {x, y, x + h * s.width / s.height, y + h}, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, nullptr);
        release(b);
    }
};

enum Icon { I_POWER, I_GEAR, I_INFO, I_METER, I_SOUND, I_MUTED, I_PLAY, I_STOP, I_RESET };

static void drawIcon(Paint &p, Icon i, float x, float y, Color c) {
    switch (i) {
    case I_POWER:
        p.arc(x, y + 1, 8, -58, 238, c, 2);
        p.line(x, y - 9, x, y, c, 2);
        break;
    case I_GEAR:
        p.ring(x, y, 5.4f, c, 1.5f);
        p.circle(x, y, 1.8f, c);
        for (int k = 0; k < 8; k++) {
            float a = (float)k * .785398f, u = cosf(a), v = sinf(a);
            p.line(x + 5.8f * u, y + 5.8f * v, x + 8.2f * u, y + 8.2f * v, c, 2.6f);
        }
        break;
    case I_INFO:
        p.ring(x, y, 7.6f, c, 1.5f);
        p.circle(x, y - 3.4f, 1.1f, c);
        p.line(x, y - .8f, x, y + 4, c, 1.7f);
        break;
    case I_METER:
        p.fill(x - 9, y + 1, 5, 6, c, 1);
        p.fill(x - 3, y - 2, 5, 9, c, 1);
        p.fill(x + 3, y - 7, 5, 14, c, 1);
        break;
    case I_SOUND:
    case I_MUTED:
        p.shape({{x - 8, y - 2.5f}, {x - 5, y - 2.5f}, {x - 1, y - 6}, {x - 1, y + 6}, {x - 5, y + 2.5f}, {x - 8, y + 2.5f}}, c);
        if (i == I_SOUND) {
            p.arc(x - 1, y, 4, -50, 50, c, 1.4f);
            p.arc(x - 1, y, 7.5f, -50, 50, c, 1.4f);
        } else {
            p.line(x + 2, y - 3, x + 8, y + 3, c, 1.6f);
            p.line(x + 8, y - 3, x + 2, y + 3, c, 1.6f);
        }
        break;
    case I_PLAY: p.shape({{x - 4, y - 6}, {x + 6.5f, y}, {x - 4, y + 6}}, c); break;
    case I_STOP: p.fill(x - 5, y - 5, 10, 10, c, 1); break;
    case I_RESET:
        p.arc(x, y, 4.6f, -40, 250, c, 1.4f);
        p.shape({{x - 4.4f, y - 6.8f}, {x + 1.2f, y - 5}, {x - 3, y - 1.2f}}, c);
        break;
    }
}

// ---- Windows and controls ----

enum Id {
    NONE, POWER, OPEN_SETTINGS, OPEN_ABOUT, OPEN_METER, MIC_SETTINGS,
    IN_DEVICE, IN_CHANNELS, IN_GAIN, PLUGIN, EDITOR, BYPASS, OUT_DEVICE, OUT_CHANNELS, OUT_GAIN, MUTE,
    METRO, BPM, BPM_STEP, BPM_SLIDER, TAP, SIGNATURE, SUBDIVISION, SOUND, POLY, METRO_GAIN, BUFFER, AUTOSTART,
    LANGUAGE, EXCLUSIVE, WEBSITE, EMAIL, MEASURED, RESET_ALL, RESET_LOUDNESS, RESET_PPM, RESET_TP, RESET_LRA
};
enum Kind { BUTTON, SLIDER, STEPPER, SEGMENTS, FIELD };

struct Widget {
    Id id;
    Kind kind;
    D2D1_RECT_F r;
    bool enabled;
    double value = 0, low = 0, high = 1;
    wstring tip;
};

struct Live {
    enum { Mini, Dots, Bars } kind;
    D2D1_RECT_F r;
    int which;
};

enum { MAIN, METER, SETTINGS, ABOUT, VIEWS };

struct View {
    HWND h = nullptr;
    int kind = MAIN;
    float w = 460, height = 700, dpi = 96;
    ID2D1HwndRenderTarget *rt = nullptr;
    ID2D1BitmapRenderTarget *cache = nullptr;
    bool dirty = true;
    std::vector<Widget> widgets;
    std::vector<Live> live;
    Id hot = NONE, down = NONE, focus = NONE;
    bool keys = false;          // show the focus ring
    HWND tips = nullptr;
    wstring typed;              // BPM being typed
    bool typing = false;

    Widget *find(Id id) {
        for (auto &x : widgets) if (x.id == id) return &x;
        return nullptr;
    }
    Widget *at(float x, float y) {
        for (auto &k : widgets) if (k.enabled && x >= k.r.left && x < k.r.right && y >= k.r.top && y < k.r.bottom) return &k;
        return nullptr;
    }
};
static View V[VIEWS];

static void refresh() {
    for (auto &v : V) if (v.h) {
        v.dirty = true;
        InvalidateRect(v.h, nullptr, FALSE);
    }
}

// Draws controls and records where they are.
struct Compose {
    View &v;
    Paint &p;

    Widget &add(Id id, Kind k, float x, float y, float w, float h, bool enabled = true) {
        v.widgets.push_back({id, k, {x, y, x + w, y + h}, enabled, 0, 0, 1, {}});
        return v.widgets.back();
    }
    bool hot(Id id) const { return v.hot == id || v.down == id; }
    void focusRing(Id id, float x, float y, float w, float h, float r) {
        if (v.keys && v.focus == id) p.frame(x - 2, y - 2, w + 4, h + 4, GOLD, r + 2, 1.5f);
    }
    void box(Id id, float x, float y, float w, float h, bool enabled) {
        p.fill(x, y, w, h, white(!enabled ? .05f : hot(id) ? .17f : .11f), 6);
        focusRing(id, x, y, w, h, 6);
    }
    void drop(Id id, const wstring &s, float x, float y, float w, float h, bool enabled = true, float size = 13) {
        box(id, x, y, w, h, enabled);
        Color c = enabled ? TEXT : white(.28f);
        p.text(s, x + 12, y, w - 34, h, size, c);
        float cx = x + w - 14, cy = y + h / 2;
        p.line(cx - 3.5f, cy - 2.5f, cx, cy - 6, c, 1.4f);
        p.line(cx, cy - 6, cx + 3.5f, cy - 2.5f, c, 1.4f);
        p.line(cx - 3.5f, cy + 2.5f, cx, cy + 6, c, 1.4f);
        p.line(cx, cy + 6, cx + 3.5f, cy + 2.5f, c, 1.4f);
        add(id, BUTTON, x, y, w, h, enabled).tip = p.measure(s, size).width > w - 34 ? s : L"";
    }
    float button(Id id, const wstring &s, float x, float y, float h, bool on = false, bool enabled = true, float w = 0) {
        if (!w) w = p.measure(s, 13).width + 26;
        box(id, x, y, w, h, enabled);
        if (on) p.fill(x, y, w, h, GOLD, 6);
        p.text(s, x, y, w, h, 13, on ? BLACK : enabled ? TEXT : white(.28f), 400, 1);
        add(id, BUTTON, x, y, w, h, enabled);
        return w;
    }
    void icon(Id id, Icon i, float cx, float cy, float size, Color c, const wstring &tip) {
        if (hot(id)) p.fill(cx - size / 2, cy - size / 2, size, size, white(.08f), 6);
        drawIcon(p, i, cx, cy, c);
        focusRing(id, cx - size / 2, cy - size / 2, size, size, 6);
        add(id, BUTTON, cx - size / 2, cy - size / 2, size, size).tip = tip;
    }
    void round(Id id, Icon i, float cx, float cy, float r, bool on, const wstring &tip) {
        p.circle(cx, cy, r, on ? GOLD : white(hot(id) ? .17f : .1f));
        drawIcon(p, i, cx, cy, on ? BLACK : TEXT);
        if (v.keys && v.focus == id) p.ring(cx, cy, r + 2.5f, GOLD, 1.5f);
        add(id, BUTTON, cx - r, cy - r, 2 * r, 2 * r).tip = tip;
    }
    void slider(Id id, float x, float y, float w, float h, double value, double low, double high, const wstring &tip) {
        float cy = y + h / 2, k = 9, at = x + k + (w - 2 * k) * (float)((value - low) / (high - low));
        p.fill(x, cy - 2, w, 4, white(.13f), 2);
        p.fill(x, cy - 2, at - x, 4, white(.3f), 2);
        p.fill(at - 9, cy - 7, 18, 14, hot(id) ? white(1) : rgb(.87f, .87f, .87f), 7);
        focusRing(id, at - 9, cy - 7, 18, 14, 7);
        Widget &s = add(id, SLIDER, x, y, w, h);
        s.value = value;
        s.low = low;
        s.high = high;
        s.tip = tip;
    }
    void gain(Id id, float x, float y, float right, float h, double value, double low, double high, const wstring &tip) {
        slider(id, x, y, right - 66 - x, h, value, low, high, tip);
        wchar_t s[32];
        swprintf(s, 32, L"%+.1f dB", fabs(value) < .05 ? 0 : value);
        p.text(value <= std::min(low, -40.0) ? L"−∞ dB" : s, right - 66, y, 66, h, 12.5f, DIM, 400, 2);
    }
    float segments(Id id, std::initializer_list<const wchar_t *> names, int chosen, float x, float y, float h) {
        float each = 0;
        for (auto n : names) each = std::max(each, p.measure(n, 13).width + 24);
        float w = each * (float)names.size();
        box(id, x, y, w, h, true);
        int i = 0;
        for (auto n : names) {
            float at = x + each * (float)i;
            if (i++ == chosen) p.fill(at + 1, y + 1, each - 2, h - 2, white(.2f), 5);
            p.text(n, at, y, each, h, 13, TEXT, 400, 1);
        }
        Widget &s = add(id, SEGMENTS, x, y, w, h);
        s.value = chosen;
        s.high = (double)names.size();
        return w;
    }
    // Returns the width; draw it right-aligned by measuring first.
    float check(Id id, const wstring &s, bool on, float x, float y, float h) {
        float w = 22 + p.measure(s, 13).width, cy = y + h / 2;
        p.fill(x, cy - 7.5f, 15, 15, on ? GOLD : white(hot(id) ? .2f : .13f), 4);
        if (on) {
            p.line(x + 3.5f, cy + .5f, x + 6.5f, cy + 3.5f, BLACK, 1.8f);
            p.line(x + 6.3f, cy + 3.6f, x + 11.5f, cy - 3.5f, BLACK, 1.8f);
        }
        p.text(s, x + 22, y, w - 20, h, 13, TEXT);
        focusRing(id, x, cy - 7.5f, 15, 15, 4);
        add(id, BUTTON, x, y, w, h);
        return w;
    }
    void card(const wstring &title, float y, float h) {
        p.fill(20, y, 420, h, white(.055f), 10);
        p.frame(20, y, 420, h, white(.09f), 10);
        p.text(title, 34, y + 11, 200, 16, 11.5f, GOLD, 700);
    }
};

// ---- Main window ----

static const Msg SOUNDS[] = {{L"Digitális", L"Digital"}, {L"Fatömb", L"Woodblock"}, {L"Claves", L"Claves"}, {L"Kolomp", L"Cowbell"},
                             {L"Rimshot", L"Rimshot"}, {L"Cintányér", L"Hi-hat"}, {L"Pattanás", L"Tick"}, {L"Dob", L"Drum"}};
static const Msg SUBDIVISIONS[] = {{L"Osztás nélkül", L"No subdivision"}, {L"2 klikk / ütés", L"2 clicks per beat"}, {L"Triola", L"Triplets"},
                                   {L"4 klikk / ütés", L"4 clicks per beat"}};

static wstring bpmText(double v) {
    wchar_t s[32];
    swprintf(s, 32, v == floor(v) ? L"%.0f" : L"%.1f", v);
    return s;
}

static wstring deviceText(const DeviceRef &r, const FRDevice *d) {
    if (d) return d->name;
    if (r.id.empty()) return M.t(L"Válassz eszközt", L"Choose a device");
    return r.name + M.t(L" (nincs csatlakoztatva)", L" (not connected)");
}

static wstring bufferText(int n) { return std::to_wstring(n) + M.t(L" minta", L" samples"); }

static wstring statusText() {
    switch (M.status) {
    case Status::Off: return M.t(L"Kikapcsolva", L"Off");
    case Status::Starting: return M.t(L"Indítás…", L"Starting…");
    case Status::Running: return M.s.muted ? M.t(L"Némítva", L"Muted") : M.t(L"Szól", L"Live");
    default: return M.problem;
    }
}

static wstring detailText() {
    wchar_t s[160];
    FRStatus i = M.info;
    if (V[MAIN].h) i.latencyMs += fr_extra_delay();
    int n = swprintf(s, 160, L"≈ %.0f ms · %g kHz", i.latencyMs, i.rateOut / 1000);
    if (i.rateIn != i.rateOut) n = swprintf(s, 160, L"≈ %.0f ms · %g → %g kHz", i.latencyMs, i.rateIn / 1000, i.rateOut / 1000);
    if ((int)i.bufferOut != M.s.buffer) n += swprintf(s + n, 160 - n, L" · %u %ls", i.bufferOut, M.t(L"minta", L"samples"));
    if (M.dropouts) swprintf(s + n, 160 - n, L" · %u %ls", M.dropouts, M.t(L"kihagyás", L"dropouts"));
    return s;
}

static float notice(Compose &c, float y, const wstring &s, Id id, const wchar_t *label) {
    float bw = id ? c.p.measure(label, 13).width + 26 : 0, w = 420 - 24 - (id ? bw + 10 : 0);
    float h = std::max(c.p.measure(s, 12.5f, 400, w).height, id ? 28.f : 0) + 20;
    c.p.fill(20, y, 420, h, rgb(1, .416f, .227f, .16f), 9);
    c.p.text(s, 32, y, w, h, 12.5f, TEXT, 400, 0, true);
    if (id) c.button(id, label, 428 - bw, y + (h - 28) / 2, 28);
    return y + h + 14;
}

static float composeMain(Compose &c) {
    Paint &p = c.p;
    const Settings &s = M.s;
    p.picture(0, 22, 6, 58);
    p.picture(1, 88, 15, 22);
    p.text(L"Router", 90, 40, 100, 18, 13, DIM, 500);
    c.icon(OPEN_SETTINGS, I_GEAR, 283, 35, 32, DIM, M.t(L"Beállítások (Ctrl+,)", L"Settings (Ctrl+,)"));
    c.icon(OPEN_ABOUT, I_INFO, 325, 35, 32, DIM, M.t(L"Névjegy", L"About"));
    c.icon(OPEN_METER, I_METER, 367, 35, 32, DIM, M.t(L"Jelszintmérő (Ctrl+L)", L"Level meter (Ctrl+L)"));
    c.round(POWER, I_POWER, 417, 35, 23, M.enabled, M.t(L"Be- és kikapcsolás (Ctrl+Szóköz)", L"Turn on or off (Ctrl+Space)"));
    float y = 74;
    if (M.micDenied)
        y = notice(c, y, M.t(L"Engedélyezd a mikrofon-hozzáférést az asztali alkalmazásoknak. A Windows minden audio bemenetet így hív, az USB-s gitárerősítőt is.",
                             L"Allow microphone access for desktop apps. Windows uses that name for every audio input, including a USB guitar amp."),
                   MIC_SETTINGS, M.t(L"Megnyitás", L"Open"));
    if (M.feedbackRisk())
        y = notice(c, y, M.t(L"A beépített mikrofon és hangszóró együtt begerjedhet.", L"The built-in microphone and speakers can feed back."), NONE, nullptr);

    const FRDevice *in = M.inputDevice(), *out = M.outputDevice();
    c.card(L"INPUT", y, 126);
    c.drop(IN_DEVICE, deviceText(s.input, in), 34, y + 35, 392, 30);
    c.drop(IN_CHANNELS, channelLabel(s.inputChannels), 34, y + 73, 128, 26, in);
    c.gain(IN_GAIN, 174, y + 73, 426, 26, s.inputDB, -24, 24, M.t(L"Bemeneti szint. Dupla kattintás: 0 dB", L"Input level. Double-click: 0 dB"));
    c.v.live.push_back({Live::Mini, {34, y + 107, 426, y + 118}, 0});
    y += 138;

    bool failed = M.pluginState != Model::PluginOk;
    float ph = failed ? 96 : 76;
    c.card(L"PLUGIN (VST3)", y, ph);
    wstring name = M.t(L"Nincs, közvetlen jel", L"None, direct signal");
    if (!s.plugin.empty()) {
        name = s.plugin.substr(s.plugin.find_last_of(L'\\') + 1);
        if (name.size() > 5) name.resize(name.size() - 5);
    }
    float x = 426;
    if (!s.plugin.empty()) {
        float bw = p.measure(L"Bypass", 13).width + 26;
        c.button(BYPASS, L"Bypass", x -= bw, y + 35, 28, s.bypass, true, bw);
        const wchar_t *e = M.t(L"Szerkesztő", L"Editor");
        bw = p.measure(e, 13).width + 26;
        c.button(EDITOR, e, x -= bw + 8, y + 35, 28, false, M.plugin, bw);
        x -= 8;
    }
    c.drop(PLUGIN, name, 34, y + 35, x - 34, 28);
    if (failed)
        p.text(M.pluginState == Model::PluginSkipped
                   ? M.t(L"Az app legutóbb leállt ezzel a pluginnal, ezért most kimaradt.", L"The app stopped with this plug-in last time, so it was left out.")
                   : M.t(L"A plugin nem tölthető be. A jel közvetlenül megy tovább.", L"The plug-in could not be loaded. The signal passes through."),
               34, y + 69, 392, 18, 12, ORANGE);
    y += ph + 12;

    c.card(L"OUTPUT", y, 126);
    c.drop(OUT_DEVICE, deviceText(s.output, out), 34, y + 35, 392, 30);
    c.drop(OUT_CHANNELS, channelLabel(s.outputChannels), 34, y + 73, 128, 26, out);
    c.gain(OUT_GAIN, 174, y + 73, 396, 26, s.outputDB, -60, 12, M.t(L"Kimeneti szint. Dupla kattintás: 0 dB", L"Output level. Double-click: 0 dB"));
    c.icon(MUTE, s.muted ? I_MUTED : I_SOUND, 415, y + 86, 26, s.muted ? ORANGE : DIM, M.t(L"Némítás (Ctrl+.)", L"Mute (Ctrl+.)"));
    c.v.live.push_back({Live::Mini, {34, y + 107, 426, y + 118}, 2});
    y += 138;

    const Metronome &m = s.metronome;
    c.card(M.t(L"METRONÓM", L"METRONOME"), y, 146);
    c.v.live.push_back({Live::Dots, {256, y + 12, 426, y + 26}, m.beats});
    c.round(METRO, M.metronomeOn ? I_STOP : I_PLAY, 50, y + 52, 16, M.metronomeOn,
            M.metronomeOn ? M.t(L"Metronóm leállítása (Ctrl+K)", L"Stop metronome (Ctrl+K)") : M.t(L"Metronóm indítása (Ctrl+K)", L"Start metronome (Ctrl+K)"));
    bool typing = c.v.typing;
    p.fill(76, y + 38, 54, 28, rgb(0, 0, 0, .35f), 5);
    p.frame(76, y + 38, 54, 28, typing ? GOLD : white(.2f), 5);
    p.text(typing ? c.v.typed + L"|" : bpmText(m.bpm), 78, y + 38, 45, 28, 15, TEXT, 600, 2);
    if (!typing) c.focusRing(BPM, 76, y + 38, 54, 28, 5);
    c.add(BPM, FIELD, 76, y + 38, 54, 28).tip = M.t(L"Kattints, és írd be a tempót", L"Click and type the tempo");
    c.box(BPM_STEP, 136, y + 38, 20, 28, true);
    p.line(142, y + 47, 146, y + 43, TEXT, 1.3f);
    p.line(146, y + 43, 150, y + 47, TEXT, 1.3f);
    p.line(142, y + 57, 146, y + 61, TEXT, 1.3f);
    p.line(146, y + 61, 150, y + 57, TEXT, 1.3f);
    c.add(BPM_STEP, STEPPER, 136, y + 38, 20, 28);
    // A drawn quarter note: not every font has one.
    p.circle(168, y + 57, 2.6f, DIM);
    p.line(170, y + 57, 170, y + 45, DIM, 1.2f);
    p.text(L"BPM", 177, y + 38, 30, 28, 13, DIM);
    float tw = p.measure(L"Tap", 13).width + 26;
    c.slider(BPM_SLIDER, 212, y + 38, 426 - tw - 12 - 212, 28, m.bpm, BPM_MIN, BPM_MAX, L"");
    c.button(TAP, L"Tap", 426 - tw, y + 39, 26, false, true, tw);
    c.v.widgets.back().tip = M.t(L"Kopogd be a tempót", L"Tap the tempo");
    float lw = std::max(p.measure(M.t(L"Ütem", L"Time"), 13).width, p.measure(M.t(L"Hang", L"Sound"), 13).width) + 10;
    p.text(M.t(L"Ütem", L"Time"), 34, y + 74, lw, 26, 13, TEXT);
    c.drop(SIGNATURE, std::to_wstring(m.beats) + L"/" + std::to_wstring(m.unit), 34 + lw, y + 74, 78, 26);
    c.drop(SUBDIVISION, M.t(SUBDIVISIONS[m.subdivision - 1]), 34 + lw + 86, y + 74, 150, 26);
    p.text(M.t(L"Hang", L"Sound"), 34, y + 108, lw, 26, 13, TEXT);
    c.drop(SOUND, M.t(SOUNDS[m.sound]), 34 + lw, y + 108, 108, 26);
    float sw = c.segments(POLY, {L"Mono", M.t(L"Poli", L"Poly")}, m.poly, 34 + lw + 116, y + 108, 26);
    c.v.widgets.back().tip = M.t(L"Mono: egyetlen hangmagasság, az új klikk elvágja az előzőt. Poli: a hangsúly, az ütés és az osztás külön hangmagasságon szól.",
                                 L"Mono: one pitch, and each click cuts off the last. Poly: accent, beat and subdivision have their own pitch.");
    c.gain(METRO_GAIN, 34 + lw + 126 + sw, y + 108, 426, 26, m.db, -40, 6, M.t(L"Klikk hangereje. Dupla kattintás: 0 dB", L"Click volume. Double-click: 0 dB"));
    y += 158;

    float bw = p.measure(L"Buffer", 13).width + 10;
    p.text(L"Buffer", 20, y, bw, 26, 13, TEXT);
    c.drop(BUFFER, bufferText(s.buffer), 20 + bw, y, 118, 26);
    const wchar_t *start = M.t(L"Indítás megnyitáskor", L"Start on launch");
    c.check(AUTOSTART, start, s.autoStart, 440 - 22 - p.measure(start, 13).width, y, 26);
    y += 36;
    Color dot = M.status == Status::Running ? s.muted ? ORANGE : GREEN : M.status == Status::Failed ? RED : M.status == Status::Off ? DIM : GOLD;
    p.circle(24, y + 10, 3.5f, dot);
    wstring st = statusText(), detail = M.status == Status::Running ? detailText() : L"";
    p.text(st, 34, y, detail.empty() ? 406.f : 120.f, 20, 12.5f, TEXT);
    p.text(detail, 120, y, 320, 20, 12.5f, DIM, 400, 2);
    return y + 32;
}

// ---- Level meter ----

struct Scale {
    float low, high, major, zero;
    float part(float v) const { return std::clamp((v - low) / (high - low), 0.f, 1.f); }
};
static const Scale LOUDNESS = {-59, -5, 9, 99}, LEVEL = {-40, 5, 5, 99}, TRUE_PEAK = {-40, 5, 5, 0};

struct Row {
    const float *value, *hold, *mark;
};
struct Bars {
    Msg title;
    Id reset;
    const Scale *scale;
    const wchar_t *unit;
    std::vector<Row> rows;
};
static const Bars BARS[] = {
    {{L"BS.1770 Momentary", L"BS.1770 Momentary"}, NONE, &LOUDNESS, L"LUFS", {{&F.now.momentary, &F.held.momentary, &F.now.momentaryMax}}},
    {{L"BS.1770 Short Term és Integrated", L"BS.1770 Short Term and Integrated"}, RESET_LOUDNESS, &LOUDNESS, L"LUFS", {{&F.now.shortTerm, nullptr, &F.now.integrated}}},
    {{L"VU", L"VU"}, NONE, &LEVEL, L"dBFS", {{&F.now.vu[0], &F.held.vu[0], nullptr}, {&F.now.vu[1], &F.held.vu[1], nullptr}}},
    {{L"PPM", L"PPM"}, RESET_PPM, &LEVEL, L"dBFS", {{&F.now.ppm[0], &F.held.ppm[0], &F.now.ppmMax[0]}, {&F.now.ppm[1], &F.held.ppm[1], &F.now.ppmMax[1]}}},
    {{L"True Peak", L"True Peak"}, RESET_TP, &TRUE_PEAK, L"dBTP", {{&F.now.truePeak[0], nullptr, &F.now.truePeakMax[0]}, {&F.now.truePeak[1], nullptr, &F.now.truePeakMax[1]}}},
    {{L"LRA", L"LRA"}, RESET_LRA, nullptr, L"LU", {}},
};

static float readout(int i, Color &c) {
    c = GOLD;
    switch (i) {
    case 0: return F.now.momentary;
    case 1: c = CYAN; return F.now.integrated;
    case 2: return std::max(F.now.vu[0], F.now.vu[1]);
    case 3: return std::max(F.now.ppm[0], F.now.ppm[1]);
    case 4: {
        float top = std::max(F.now.truePeakMax[0], F.now.truePeakMax[1]);
        c = top > 0 ? RED : CYAN;
        return top;
    }
    default: return F.now.lra;
    }
}

static float composeMeter(Compose &c) {
    Paint &p = c.p;
    const float left = 18, right = c.v.w - 18;
    float lw = p.measure(M.t(L"Mért jel", L"Measured signal"), 13).width + 10;
    p.text(M.t(L"Mért jel", L"Measured signal"), left, 16, lw, 26, 13, TEXT);
    c.segments(MEASURED, {L"Input", L"Output"}, M.s.meterInput ? 0 : 1, left + lw, 16, 26);
    const wchar_t *all = M.t(L"Nullázás", L"Reset all");
    float bw = p.measure(all, 13).width + 26;
    c.button(RESET_ALL, all, right - bw, 16, 26, false, true, bw);
    float y = 56;
    for (int i = 0; i < (int)std::size(BARS); i++) {
        const Bars &b = BARS[i];
        wstring title = M.t(b.title);
        p.text(title, left, y, 360, 18, 12, TEXT, 700);
        if (b.reset) c.icon(b.reset, I_RESET, left + p.measure(title, 12, 700).width + 14, y + 9, 20, DIM, M.t(L"Nullázás", L"Reset"));
        p.text(b.unit, right - 32, y, 32, 18, 11, DIM);
        float top = y + 33, bottom = top + (float)b.rows.size() * 11 + 1, x0 = left + 14, x1 = right - 12, w = x1 - x0;
        c.v.live.push_back({Live::Bars, {x0, y, x1, bottom}, i});
        if (!b.scale) {
            y += 32;
            continue;
        }
        const Scale &s = *b.scale;
        p.fill(x0, top, w, bottom - top, BLACK);
        if (s.zero < s.high) p.fill(x0 + w * s.part(s.zero), top, w * (1 - s.part(s.zero)), bottom - top, rgb(.42f, .04f, .03f));
        for (int k = 0; s.low + (float)k <= s.high; k++) {
            float v2 = s.low + (float)k, x = x0 + w * s.part(v2);
            bool major = k % (int)s.major == 0;
            p.line(x, major ? top - 3 : top, x, bottom, white(major ? .28f : .09f), .5f);
            if (major) p.text((v2 > 0 ? L"+" : L"") + std::to_wstring((int)v2), x - 20, y + 17, 40, 13, 9.5f, DIM, 400, 1);
        }
        if (b.rows.size() == 2) {
            p.text(L"L", left, top, 12, 11, 8.5f, DIM, 700);
            p.text(L"R", left, top + 11, 12, 11, 8.5f, DIM, 700);
        }
        p.frame(x0, top, w, bottom - top, white(.3f), 0, .5f);
        y = bottom + 14;
    }
    if (M.status != Status::Running) p.text(M.t(L"Az audio ki van kapcsolva", L"Audio is off"), left, y, right - left, 20, 13, DIM, 400, 1);
    return y + 34;
}

// ---- Settings and About ----

static float composeSettings(Compose &c) {
    Paint &p = c.p;
    p.text(M.t(L"Nyelv", L"Language"), 20, 18, 120, 28, 13, TEXT);
    float w = 2 * (std::max(p.measure(L"Magyar", 13).width, p.measure(L"English", 13).width) + 24);
    c.segments(LANGUAGE, {L"Magyar", L"English"}, M.s.hungarian ? 0 : 1, c.v.w - 20 - w, 18, 28);
    c.check(AUTOSTART, M.t(L"Audio indítása megnyitáskor", L"Start audio on launch"), M.s.autoStart, 20, 60, 24);
    c.check(EXCLUSIVE, M.t(L"Kizárólagos mód", L"Exclusive mode"), M.s.exclusive, 20, 92, 24);
    wstring note = M.t(L"Kisebb késés, de közben más program nem szólhat ezeken az eszközökön, például a böngészőben futó kísérőzene sem.",
                       L"Less delay, but other programs cannot play through these devices meanwhile, such as a backing track in the browser.");
    float h = p.measure(note, 12, 400, c.v.w - 62).height;
    p.text(note, 42, 118, c.v.w - 62, h, 12, DIM, 400, 0, true);
    return 118 + h + 20;
}

static float composeAbout(Compose &c) {
    Paint &p = c.p;
    const float w = c.v.w;
    p.picture(0, w / 2 - 64, 16, 128);
    p.picture(1, w / 2 - 65, 154, 34);
    p.text(L"Router", 0, 194, w, 24, 16, TEXT, 500, 1);
    p.text(wstring(M.t(L"Verzió: ", L"Version ")) + L"" VERSION_TEXT, 0, 220, w, 20, 13, DIM, 400, 1);
    float y = 248;
    for (auto &l : {std::pair{WEBSITE, L"finalcat.sk"}, std::pair{EMAIL, L"hello@finalcat.sk"}}) {
        float lw = p.measure(l.second, 13).width;
        p.text(l.second, 0, y, w, 22, 13, c.hot(l.first) ? GOLD_LIGHT : GOLD, 400, 1);
        if (c.hot(l.first)) p.line(w / 2 - lw / 2, y + 19, w / 2 + lw / 2, y + 19, GOLD_LIGHT, 1);
        c.focusRing(l.first, w / 2 - lw / 2 - 4, y + 1, lw + 8, 20, 4);
        c.add(l.first, BUTTON, w / 2 - lw / 2, y, lw, 22);
        y += 22;
    }
    p.text(M.t(L"A hangosságmérés az ITU-R BS.1770-4\nés az EBU R 128 szerint működik.", L"Loudness is measured to\nITU-R BS.1770-4 and EBU R 128."), 0, y + 8, w, 36, 11.5f, DIM, 400, 1);
    return y + 62;
}

static float compose(View &v, ID2D1RenderTarget *t) {
    Paint p(t);
    v.widgets.clear();
    v.live.clear();
    t->Clear(BACK);
    Compose c{v, p};
    switch (v.kind) {
    case MAIN: return composeMain(c);
    case METER: return composeMeter(c);
    case SETTINGS: return composeSettings(c);
    default: return composeAbout(c);
    }
}

static void drawLive(View &v, ID2D1RenderTarget *t) {
    if (v.live.empty()) return;
    Paint p(t);
    for (auto &l : v.live) {
        const float x = l.r.left, w = l.r.right - l.r.left;
        if (l.kind == Live::Mini) {
            for (int i = 0; i < 2; i++) {
                float level = F.levels[l.which + i], db = level > 0 ? 20 * log10f(level) : -60, y = l.r.top + (float)i * 7;
                p.fill(x, y, w, 4, TRACK, 2);
                p.fill(x, y, w * std::clamp((db + 60) / 60, 0.f, 1.f), 4, db > -.5f ? RED : db > -6 ? ORANGE : GOLD, 2);
            }
        } else if (l.kind == Live::Dots) {
            for (int i = 0; i < l.which; i++)
                p.circle(l.r.right - (float)(l.which - i) * 13 + 9, l.r.top + 7, 4, i != F.beat ? TRACK : i ? GOLD_LIGHT : ORANGE);
        } else {
            const Bars &b = BARS[l.which];
            Color c;
            float value = readout(l.which, c);
            // Digits change ten times a second, so they can be read.
            static wstring shown[std::size(BARS)];
            static double shownAt[std::size(BARS)];
            wchar_t s[16];
            swprintf(s, 16, L"%.1f", value);
            double now = steadySeconds();
            if (now - shownAt[l.which] > .1 || M.status != Status::Running) {
                shown[l.which] = value <= -100 ? L"−∞" : s;
                shownAt[l.which] = now;
            }
            p.text(shown[l.which], l.r.right - 100, l.r.top, 74, 18, 14, c, 600, 2);
            for (size_t r = 0; b.scale && r < b.rows.size(); r++) {
                const Row &row = b.rows[r];
                float y = l.r.top + 34.5f + (float)r * 11;
                ID2D1GradientStopCollection *stops = nullptr;
                ID2D1LinearGradientBrush *g = nullptr;
                D2D1_GRADIENT_STOP two[2] = {{0, GOLD_LIGHT}, {1, GOLD_DARK}};
                t->CreateGradientStopCollection(two, 2, &stops);
                if (stops) t->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, y}, {0, y + 8}), stops, &g);
                if (g) t->FillRectangle({x, y, x + w * b.scale->part(*row.value), y + 8}, g);
                release(g);
                release(stops);
                auto mark = [&](const float *m, Color k) {
                    if (m && *m > b.scale->low) p.fill(x + w * b.scale->part(*m) - 1.5f, y, 3, 8, k);
                };
                mark(row.hold, ORANGE);
                mark(row.mark, CYAN);
            }
        }
    }
}

// ---- Window plumbing ----

static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
static const DWORD STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

static void dropTarget(View &v) {
    release(v.cache);
    release(v.rt);
    v.dirty = true;
}

// The content's height depends on its text, so measure it on an off-screen bitmap.
static float contentHeight(View &v) {
    IWICBitmap *b = nullptr;
    ID2D1RenderTarget *t = nullptr;
    float h = v.height;
    if (SUCCEEDED(wic->CreateBitmap(8, 8, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &b))
        && SUCCEEDED(d2d->CreateWicBitmapRenderTarget(b, D2D1::RenderTargetProperties(), &t))) {
        t->BeginDraw();
        h = compose(v, t);
        t->EndDraw();
    }
    release(t);
    release(b);
    return h;
}

// Sizes the window to its content, smaller than normal if the screen is too low for it.
static void fit(View &v, bool move = false) {
    UINT real = GetDpiForWindow(v.h);
    v.height = contentHeight(v);
    DWORD style = (DWORD)GetWindowLongPtrW(v.h, GWL_STYLE);
    RECT frame = {0, 0, 0, 0};
    AdjustWindowRectExForDpi(&frame, style, FALSE, 0, real);
    MONITORINFO mi = {sizeof mi, {}, {}, 0};
    GetMonitorInfoW(MonitorFromWindow(v.h, MONITOR_DEFAULTTONEAREST), &mi);
    float room = (float)(mi.rcWork.bottom - mi.rcWork.top - (frame.bottom - frame.top));
    v.dpi = std::clamp(room * 96 / v.height, 48.f, (float)real);
    int w = (int)lroundf(v.w * v.dpi / 96) + frame.right - frame.left, h = (int)lroundf(v.height * v.dpi / 96) + frame.bottom - frame.top;
    RECT now;
    GetWindowRect(v.h, &now);
    int x = now.left, y = now.top;
    if (move) {
        RECT o = v.kind != MAIN ? RECT{} : mi.rcWork;
        if (v.kind != MAIN) GetWindowRect(V[MAIN].h, &o);
        x = v.kind == METER ? o.right + 8 : (o.left + o.right - w) / 2;
        y = v.kind == METER ? o.top : (o.top + o.bottom - h) / 2;
    }
    x = std::clamp(x, (int)mi.rcWork.left, std::max((int)mi.rcWork.left, (int)mi.rcWork.right - w));
    y = std::clamp(y, (int)mi.rcWork.top, std::max((int)mi.rcWork.top, (int)mi.rcWork.bottom - h));
    if (w != now.right - now.left || h != now.bottom - now.top || x != now.left || y != now.top)
        SetWindowPos(v.h, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    dropTarget(v);
    InvalidateRect(v.h, nullptr, FALSE);
}

static double paintCost;        // seconds per frame, all meters together, smoothed

static void updateTimer() {
    static UINT current;
    bool visible = false;
    for (auto &v : V) visible = visible || ((v.kind == MAIN || v.kind == METER) && v.h && IsWindowVisible(v.h) && !IsIconic(v.h));
    static bool slow;
    slow = paintCost > (slow ? .004 : .008);
    UINT want = M.status == Status::Running ? (!visible ? 200 : slow ? 50 : 15) : M.plugin ? 100 : 0;
    if (want == current) return;
    current = want;
    if (want) SetTimer(V[MAIN].h, TIMER_LIVE, want, nullptr);
    else KillTimer(V[MAIN].h, TIMER_LIVE);
}

static void modelChanged() {
    static bool wasRunning;
    bool running = M.status == Status::Running;
    if (wasRunning && !running) dropMeters();
    wasRunning = running;
    // Notices make the main window taller.
    if (V[MAIN].h && fabsf(contentHeight(V[MAIN]) - V[MAIN].height) > .5f) fit(V[MAIN]);
    updateTimer();
    refresh();
}

static void open(int kind) {
    View &v = V[kind];
    static const float widths[] = {460, 560, 400, 300};
    static const Msg titles[] = {{L"Finalcat Router", L"Finalcat Router"}, {L"Jelszintmérő", L"Level Meter"}, {L"Beállítások", L"Settings"}, {L"Névjegy", L"About"}};
    if (v.h) {
        if (IsIconic(v.h)) ShowWindow(v.h, SW_RESTORE);
        SetForegroundWindow(v.h);
        return;
    }
    v.kind = kind;
    v.w = widths[kind];
    DWORD style = kind == METER ? STYLE | WS_THICKFRAME : kind == MAIN ? STYLE : STYLE & ~WS_MINIMIZEBOX;
    v.h = CreateWindowExW(0, L"FinalcatRouter", M.t(titles[kind]), style, CW_USEDEFAULT, CW_USEDEFAULT, 460, 700, kind == MAIN ? nullptr : V[MAIN].h, nullptr,
                          GetModuleHandleW(nullptr), &v);
    if (!v.h) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(v.h, 20, &dark, sizeof dark);         // DWMWA_USE_IMMERSIVE_DARK_MODE
    COLORREF caption = RGB(19, 19, 21);
    DwmSetWindowAttribute(v.h, 35, &caption, sizeof caption);   // DWMWA_CAPTION_COLOR, Windows 11
    fit(v, true);
    ShowWindow(v.h, SW_SHOW);
    if (kind == METER) M.setShowMeter(true);
    updateTimer();
}

static void retitle() {
    if (V[METER].h) SetWindowTextW(V[METER].h, M.t(L"Jelszintmérő", L"Level Meter"));
    if (V[SETTINGS].h) SetWindowTextW(V[SETTINGS].h, M.t(L"Beállítások", L"Settings"));
    if (V[ABOUT].h) SetWindowTextW(V[ABOUT].h, M.t(L"Névjegy", L"About"));
    for (auto &v : V) if (v.h) fit(v);
}

static void updateTips(View &v) {
    if (!v.tips) {
        v.tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, v.h, nullptr, nullptr, nullptr);
        if (!v.tips) return;
        SendMessageW(v.tips, TTM_SETMAXTIPWIDTH, 0, 320);
        for (UINT_PTR i = 1; i <= RESET_LRA; i++) {
            TOOLINFOW t = {sizeof t, TTF_SUBCLASS, v.h, i, {}, nullptr, (LPWSTR)L"", 0, nullptr};
            SendMessageW(v.tips, TTM_ADDTOOLW, 0, (LPARAM)&t);
        }
    }
    static wstring last[VIEWS][RESET_LRA + 1];
    static RECT where[VIEWS][RESET_LRA + 1];
    float k = v.dpi / 96;
    for (UINT_PTR i = 1; i <= RESET_LRA; i++) {
        Widget *w = v.find((Id)i);
        bool on = w && !w->tip.empty();
        RECT r = on ? RECT{(LONG)(w->r.left * k), (LONG)(w->r.top * k), (LONG)(w->r.right * k), (LONG)(w->r.bottom * k)} : RECT{};
        TOOLINFOW t = {sizeof t, TTF_SUBCLASS, v.h, i, r, nullptr, (LPWSTR)(on ? w->tip.c_str() : L""), 0, nullptr};
        if (!EqualRect(&r, &where[v.kind][i])) {
            where[v.kind][i] = r;
            SendMessageW(v.tips, TTM_NEWTOOLRECTW, 0, (LPARAM)&t);
        }
        if (last[v.kind][i] != t.lpszText) {
            last[v.kind][i] = t.lpszText;
            SendMessageW(v.tips, TTM_UPDATETIPTEXTW, 0, (LPARAM)&t);
        }
    }
}

static void paint(View &v) {
    if (!v.rt) {
        RECT r;
        GetClientRect(v.h, &r);
        D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties();
        p.dpiX = p.dpiY = v.dpi;
        if (FAILED(d2d->CreateHwndRenderTarget(p, D2D1::HwndRenderTargetProperties(v.h, D2D1::SizeU((UINT)r.right, (UINT)r.bottom), D2D1_PRESENT_OPTIONS_IMMEDIATELY), &v.rt))) return;
        v.dirty = true;
    }
    if (v.dirty) {
        if (!v.cache && FAILED(v.rt->CreateCompatibleRenderTarget(&v.cache))) return dropTarget(v);
        v.cache->BeginDraw();
        compose(v, v.cache);
        if (FAILED(v.cache->EndDraw())) return dropTarget(v);
        v.dirty = false;
        updateTips(v);
    }
    ID2D1Bitmap *b = nullptr;
    v.cache->GetBitmap(&b);
    v.rt->BeginDraw();
    if (b) v.rt->DrawBitmap(b, nullptr, 1, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr);
    release(b);
    drawLive(v, v.rt);
    if (FAILED(v.rt->EndDraw())) {      // the graphics device was reset
        dropTarget(v);
        InvalidateRect(v.h, nullptr, FALSE);
    }
}

// ---- Actions ----

struct Menu {
    HMENU m = CreatePopupMenu();
    ~Menu() { DestroyMenu(m); }
    void add(UINT id, wstring s, bool checked) {
        for (size_t i = 0; (i = s.find(L'&', i)) != wstring::npos; i += 2) s.insert(i, 1, L'&');
        AppendMenuW(m, MF_STRING | (checked ? MF_CHECKED : 0), id, s.c_str());
    }
    void line() { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); }
    int pick(View &v, const Widget &w) {
        POINT at = {(LONG)(w.r.left * v.dpi / 96), (LONG)(w.r.bottom * v.dpi / 96) + 2};
        ClientToScreen(v.h, &at);
        return TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, v.h, nullptr);
    }
};

static void pickDevice(View &v, Widget w, bool input) {
    auto list = input ? M.inputs : M.outputs;
    const FRDevice *now = input ? M.inputDevice() : M.outputDevice();
    wstring current = now ? now->id : L"";
    Menu m;
    for (size_t i = 0; i < list.size(); i++) m.add((UINT)i + 1, list[i].name, current == list[i].id);
    if (list.empty()) AppendMenuW(m.m, MF_STRING | MF_GRAYED, 9999, M.t(L"Nincs eszköz", L"No devices"));
    int k = m.pick(v, w);
    if (k > 0 && k <= (int)list.size()) input ? M.chooseInput(list[k - 1]) : M.chooseOutput(list[k - 1]);
}

static void pickChannels(View &v, Widget w, bool input) {
    const FRDevice *d = input ? M.inputDevice() : M.outputDevice();
    if (!d) return;
    auto list = channelChoices(d->channels);
    Menu m;
    for (size_t i = 0; i < list.size(); i++) m.add((UINT)i + 1, channelLabel(list[i]), list[i] == (input ? M.s.inputChannels : M.s.outputChannels));
    int k = m.pick(v, w);
    if (k > 0) M.chooseChannels(input, list[k - 1]);
}

static void pickPlugin(View &v, Widget w) {
    M.scanPlugins();
    Menu m;
    m.add(1, M.t(L"Nincs, közvetlen jel", L"None, direct signal"), M.s.plugin.empty());
    if (!M.plugins.empty()) m.line();
    for (size_t i = 0; i < M.plugins.size(); i++) m.add((UINT)i + 2, M.plugins[i].name, M.plugins[i].path == M.s.plugin);
    int k = m.pick(v, w);
    if (k == 1) M.choosePlugin(L"");
    if (k > 1) {
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        M.choosePlugin(M.plugins[k - 2].path);
    }
}

static int pickText(View &v, const Widget &w, const std::vector<wstring> &list, int now) {
    Menu m;
    for (size_t i = 0; i < list.size(); i++) m.add((UINT)i + 1, list[i], (int)i == now);
    return m.pick(v, w) - 1;
}

static void endTyping(View &v, bool keep) {
    if (!v.typing) return;
    v.typing = false;
    if (keep && !v.typed.empty()) {
        std::replace(v.typed.begin(), v.typed.end(), L',', L'.');
        Metronome m = M.s.metronome;
        m.bpm = round(wcstod(v.typed.c_str(), nullptr) * 10) / 10;
        M.setMetronome(m);
    }
}

static void stepBpm(double by) {
    Metronome m = M.s.metronome;
    m.bpm += by;
    M.setMetronome(m);
}

static void slide(Id id, double v) {
    double db = round((fabs(v) < .75 ? 0 : v) * 10) / 10;
    Metronome m = M.s.metronome;
    switch (id) {
    case IN_GAIN: M.setInputDB(db); break;
    case OUT_GAIN: M.setOutputDB(db); break;
    case METRO_GAIN: m.db = db; M.setMetronome(m); break;
    case BPM_SLIDER: m.bpm = round(v); M.setMetronome(m); break;
    default: break;
    }
}

static void resetMeter(uint32_t what) {
    fr_reset_meter(what);
    if (M.status != Status::Running) F = MeterFrame();      // the audio thread cannot apply it now
}

static void act(View &v, Id id) {
    Widget *found = v.find(id);
    Widget w = found ? *found : Widget{id, BUTTON, {}, true, 0, 0, 1, {}};
    Metronome m = M.s.metronome;
    int k;
    switch (id) {
    case POWER: M.setEnabled(!M.enabled); break;
    case OPEN_SETTINGS: open(SETTINGS); break;
    case OPEN_ABOUT: open(ABOUT); break;
    case OPEN_METER: open(METER); break;
    case MIC_SETTINGS: ShellExecuteW(nullptr, L"open", L"ms-settings:privacy-microphone", nullptr, nullptr, SW_SHOW); break;
    case IN_DEVICE: pickDevice(v, w, true); break;
    case OUT_DEVICE: pickDevice(v, w, false); break;
    case IN_CHANNELS: pickChannels(v, w, true); break;
    case OUT_CHANNELS: pickChannels(v, w, false); break;
    case PLUGIN: pickPlugin(v, w); break;
    case EDITOR: if (M.plugin) vst_open_editor(M.plugin, appIcon); break;
    case BYPASS: M.setBypass(!M.s.bypass); break;
    case MUTE: M.setMuted(!M.s.muted); break;
    case METRO: M.toggleMetronome(); break;
    case TAP: M.tapTempo(); break;
    case SIGNATURE: {
        std::vector<wstring> l;
        int now = 0;
        for (auto &s : SIGNATURES) {
            if (s[0] == m.beats && s[1] == m.unit) now = (int)l.size();
            l.push_back(std::to_wstring(s[0]) + L"/" + std::to_wstring(s[1]));
        }
        if ((k = pickText(v, w, l, now)) >= 0) {
            m.beats = SIGNATURES[k][0];
            m.unit = SIGNATURES[k][1];
            M.setMetronome(m);
        }
        break;
    }
    case SUBDIVISION: {
        std::vector<wstring> l;
        for (auto &s : SUBDIVISIONS) l.push_back(M.t(s));
        if ((k = pickText(v, w, l, m.subdivision - 1)) >= 0) {
            m.subdivision = k + 1;
            M.setMetronome(m);
        }
        break;
    }
    case SOUND: {
        std::vector<wstring> l;
        for (auto &s : SOUNDS) l.push_back(M.t(s));
        if ((k = pickText(v, w, l, m.sound)) >= 0) {
            m.sound = k;
            M.setMetronome(m);
        }
        break;
    }
    case POLY: m.poly = !m.poly; M.setMetronome(m); break;
    case BUFFER: {
        std::vector<wstring> l;
        int now = -1;
        for (int b : BUFFERS) {
            if (b == M.s.buffer) now = (int)l.size();
            l.push_back(bufferText(b));
        }
        if ((k = pickText(v, w, l, now)) >= 0) M.chooseBuffer(BUFFERS[k]);
        break;
    }
    case AUTOSTART: M.setAutoStart(!M.s.autoStart); break;
    case EXCLUSIVE: M.setExclusive(!M.s.exclusive); break;
    case LANGUAGE: M.setHungarian(!M.s.hungarian); retitle(); break;
    case WEBSITE: ShellExecuteW(nullptr, L"open", L"https://finalcat.sk", nullptr, nullptr, SW_SHOW); break;
    case EMAIL: ShellExecuteW(nullptr, L"open", L"mailto:hello@finalcat.sk", nullptr, nullptr, SW_SHOW); break;
    case MEASURED: M.setMeterInput(!M.s.meterInput); break;
    case RESET_ALL: resetMeter(7); break;
    case RESET_LOUDNESS: resetMeter(1); break;
    case RESET_LRA: resetMeter(2); break;
    case RESET_PPM:
    case RESET_TP: resetMeter(4); break;
    case BPM:
        v.typing = true;
        v.typed.clear();
        break;
    default: break;
    }
    modelChanged();
}

static void drag(View &v, float x) {
    Widget *w = v.find(v.down);
    if (!w) return;
    double part = std::clamp((x - w->r.left - 9) / (w->r.right - w->r.left - 18), 0.f, 1.f);
    slide(w->id, w->low + part * (w->high - w->low));
    refresh();
}

static void press(View &v, float x, float y, bool twice) {
    Widget *w = v.at(x, y);
    if (v.typing && (!w || w->id != BPM)) endTyping(v, true);
    v.keys = false;
    v.focus = w ? w->id : NONE;
    v.down = v.focus;
    if (w && w->kind == SLIDER) {
        SetCapture(v.h);
        if (twice && w->id != BPM_SLIDER) {
            slide(w->id, 0);
            v.down = NONE;
        } else drag(v, x);
    } else if (w && w->kind == STEPPER) stepBpm(y < (w->r.top + w->r.bottom) / 2 ? 1 : -1);
    else if (w && w->kind == SEGMENTS) {
        int i = (int)((x - w->r.left) / ((w->r.right - w->r.left) / (float)w->high));
        v.down = NONE;
        if (i != (int)w->value) act(v, w->id);
    } else if (w && w->id == TAP) act(v, TAP);      // on the way down, for exact timing
    refresh();
}

static void nudge(View &v, int by) {
    Widget *w = v.find(v.focus);
    if (!w) return;
    if (w->kind == SLIDER) slide(w->id, std::clamp(w->value + by * (fabs(w->value + by) < .75 ? 1.0 : 1.0), w->low, w->high));
    if (w->kind == STEPPER || w->kind == FIELD) stepBpm(by);
    if (w->kind == SEGMENTS) act(v, w->id);
    refresh();
}

static bool key(View &v, WPARAM k) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (ctrl) {
        switch (k) {
        case VK_SPACE: act(V[MAIN], POWER); return true;
        case VK_OEM_PERIOD: act(V[MAIN], MUTE); return true;
        case VK_OEM_COMMA: open(SETTINGS); return true;
        case 'K': act(V[MAIN], METRO); return true;
        case 'L': open(METER); return true;
        }
        return false;
    }
    if (v.typing && (k == VK_RETURN || k == VK_ESCAPE)) {
        endTyping(v, k == VK_RETURN);
        refresh();
        return true;
    }
    switch (k) {
    case VK_ESCAPE:
        if (v.kind != MAIN) PostMessageW(v.h, WM_CLOSE, 0, 0);
        return true;
    case VK_TAB: {
        endTyping(v, true);
        std::vector<Id> ids;
        for (auto &w : v.widgets) if (w.enabled) ids.push_back(w.id);
        if (ids.empty()) return true;
        auto at = std::find(ids.begin(), ids.end(), v.focus);
        size_t n = ids.size(), i = at == ids.end() ? (shift ? n - 1 : 0) : ((size_t)(at - ids.begin()) + (shift ? n - 1 : 1)) % n;
        v.focus = ids[i];
        v.keys = true;
        refresh();
        return true;
    }
    case VK_LEFT:
    case VK_DOWN: nudge(v, -1); return true;
    case VK_RIGHT:
    case VK_UP: nudge(v, 1); return true;
    case VK_SPACE:
    case VK_RETURN: {
        Widget *w = v.find(v.focus);
        if (w && v.keys && w->kind != SLIDER && w->kind != STEPPER) act(v, w->id);
        return true;
    }
    }
    return false;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        View *v = (View *)((CREATESTRUCTW *)l)->lpCreateParams;
        v->h = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)v);
        return DefWindowProcW(h, m, w, l);
    }
    View *p = (View *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!p) return DefWindowProcW(h, m, w, l);
    View &v = *p;
    const float x = (float)GET_X_LPARAM(l) * 96 / v.dpi, y = (float)GET_Y_LPARAM(l) * 96 / v.dpi;
    switch (m) {
    case WM_PAINT:
        paint(v);
        ValidateRect(h, nullptr);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) {
            if (v.kind == METER && v.rt) v.w = std::max((float)LOWORD(l) * 96 / v.dpi, 480.f);
            if (v.rt) v.rt->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
            release(v.cache);
            v.dirty = true;
            InvalidateRect(h, nullptr, FALSE);
        }
        updateTimer();
        return 0;
    case WM_GETMINMAXINFO:
        if (v.kind == METER && v.rt) {      // only the width can change
            RECT r = {0, 0, (LONG)(480 * v.dpi / 96), (LONG)lroundf(v.height * v.dpi / 96)};
            AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongPtrW(h, GWL_STYLE), FALSE, 0, GetDpiForWindow(h));
            auto *i = (MINMAXINFO *)l;
            i->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
            i->ptMaxTrackSize.y = r.bottom - r.top;
        }
        return 0;
    case WM_DPICHANGED: {
        auto *r = (RECT *)l;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        fit(v);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (v.down != NONE && GetCapture() == h) {
            drag(v, x);
            return 0;
        }
        Widget *k = v.at(x, y);
        Id id = k ? k->id : NONE;
        if (id != v.hot) {
            v.hot = id;
            v.dirty = true;
            InvalidateRect(h, nullptr, FALSE);
        }
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE:
        v.hot = NONE;
        if (GetCapture() != h) v.down = NONE;
        v.dirty = true;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: press(v, x, y, false); return 0;
    case WM_LBUTTONDBLCLK: press(v, x, y, true); return 0;
    case WM_LBUTTONUP: {
        Widget *k = v.at(x, y);
        Id id = v.down;
        v.down = NONE;
        if (GetCapture() == h) ReleaseCapture();
        if (k && k->id == id && (k->kind == BUTTON || k->kind == FIELD) && id != TAP) act(v, id);
        refresh();
        return 0;
    }
    case WM_CAPTURECHANGED: v.down = NONE; return 0;
    case WM_MOUSEWHEEL: {
        POINT at = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &at);
        Widget *k = v.at((float)at.x * 96 / v.dpi, (float)at.y * 96 / v.dpi);
        int by = GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1;
        if (k && k->kind == SLIDER) slide(k->id, std::clamp(k->value + by, k->low, k->high));
        else if (k && (k->id == BPM || k->id == BPM_STEP)) stepBpm(by);
        refresh();
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, v.hot == WEBSITE || v.hot == EMAIL ? IDC_HAND : v.hot == BPM ? IDC_IBEAM : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
        if (key(v, w)) return 0;
        break;
    case WM_CHAR:
        if (!v.typing && v.keys && v.focus == BPM && iswdigit((wint_t)w)) act(v, BPM);
        if (v.typing) {
            if (w == 8 && !v.typed.empty()) v.typed.pop_back();
            else if ((iswdigit((wint_t)w) || w == L'.' || w == L',') && v.typed.size() < 5) v.typed += (wchar_t)w;
            refresh();
        }
        return 0;
    case WM_KILLFOCUS:
        endTyping(v, true);
        refresh();
        return 0;
    case WM_TIMER:
        M.onTimer(w);
        if (w == TIMER_LIVE && M.status == Status::Running) {
            // Painted here, not on WM_PAINT, to know what it costs: without a graphics card the
            // meters slow down instead of starving the plug-in's own window.
            readMeters();
            double before = steadySeconds();
            for (int i : {MAIN, METER}) if (V[i].h && IsWindowVisible(V[i].h) && !IsIconic(V[i].h)) paint(V[i]);
            paintCost += (steadySeconds() - before - paintCost) * .1;
            updateTimer();
        }
        return 0;
    case FR_WM_STATUS: M.onStatus((uint32_t)w); return 0;
    case FR_WM_DEVICES: M.onDevices(); return 0;
    case FR_WM_PREPARE: return M.onPrepare(*(double *)l);
    case FR_WM_PLUGIN: if (M.enabled) M.reconfigure(200); return 0;
    case WM_COMMAND: return 0;
    case WM_ENDSESSION:
        if (w) M.shutDown();
        return 0;
    case WM_CLOSE:
        if (v.kind == MAIN) {
            M.shutDown();
            PostQuitMessage(0);
        } else {
            if (v.kind == METER) M.setShowMeter(false);
            DestroyWindow(h);
        }
        return 0;
    case WM_DESTROY:
        dropTarget(v);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        v.h = v.tips = nullptr;
        updateTimer();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ---- Snapshots for the documentation: --snapshot <folder> ----

static void savePng(View &v, const wstring &file) {
    v.height = contentHeight(v);
    IWICBitmap *b = nullptr;
    ID2D1RenderTarget *t = nullptr;
    UINT w = (UINT)(v.w * 2), h = (UINT)(v.height * 2);
    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties();
    rp.dpiX = rp.dpiY = 192;
    if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &b)) || FAILED(d2d->CreateWicBitmapRenderTarget(b, rp, &t))) return;
    t->BeginDraw();
    compose(v, t);
    drawLive(v, t);
    t->EndDraw();
    IWICStream *s = nullptr;
    IWICBitmapEncoder *e = nullptr;
    IWICBitmapFrameEncode *f = nullptr;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(wic->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(file.c_str(), GENERIC_WRITE))
        && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e)) && SUCCEEDED(e->Initialize(s, WICBitmapEncoderNoCache))
        && SUCCEEDED(e->CreateNewFrame(&f, nullptr)) && SUCCEEDED(f->Initialize(nullptr))) {
        f->SetSize(w, h);
        f->SetPixelFormat(&format);
        f->WriteSource(b, nullptr);
        f->Commit();
        e->Commit();
    }
    release(f);
    release(e);
    release(s);
    release(t);
    release(b);
}

static void snapshot(const wstring &folder) {
    M.load(false);
    FRDevice in{}, out{};
    lstrcpyW(in.id, L"in");
    lstrcpyW(in.name, L"USB Guitar Amp");
    lstrcpyW(out.id, L"out");
    lstrcpyW(out.name, L"USB Audio Interface");
    in.channels = 4;
    out.channels = 2;
    M.inputs = {in};
    M.outputs = {out};
    M.s.input = {in.id, in.name};
    M.s.output = {out.id, out.name};
    M.status = Status::Running;
    M.enabled = M.metronomeOn = true;
    M.info.rateIn = M.info.rateOut = 48000;
    M.info.bufferOut = 128;
    M.info.latencyMs = 14;
    float levels[] = {.3f, .22f, .6f, .97f};
    std::copy(levels, levels + 4, F.levels);
    F.now = {-17.2f, -12.1f, -19.4f, -21.3f, 6.4f, {-18, -21}, {-9, -12.5f}, {-3, -4.2f}, {-6.1f, -8}, {-1.2f, .8f}};
    F.held = F.now;
    F.held.momentary = -14;
    F.held.vu[0] = -15;
    F.held.vu[1] = -17;
    F.held.ppm[0] = -6;
    F.held.ppm[1] = -8;
    F.beat = 0;
    const wchar_t *names[] = {L"main", L"meter", L"settings", L"about"};
    const float widths[] = {460, 560, 400, 300};
    for (bool hu : {true, false}) {
        M.s.hungarian = hu;
        for (int i = 0; i < VIEWS; i++) {
            V[i].kind = i;
            V[i].w = widths[i];
            savePng(V[i], folder + L"\\" + names[i] + (hu ? L"-hu.png" : L"-en.png"));
        }
    }
}

// ---- Start ----

static IWICFormatConverter *loadPicture(int id) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return nullptr;
    IWICStream *s = nullptr;
    IWICBitmapDecoder *d = nullptr;
    IWICBitmapFrameDecode *f = nullptr;
    IWICFormatConverter *c = nullptr;
    if (SUCCEEDED(wic->CreateStream(&s)) && SUCCEEDED(s->InitializeFromMemory((BYTE *)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r)))
        && SUCCEEDED(wic->CreateDecoderFromStream(s, nullptr, WICDecodeMetadataCacheOnLoad, &d)) && SUCCEEDED(d->GetFrame(0, &f))
        && SUCCEEDED(wic->CreateFormatConverter(&c)))
        c->Initialize(f, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut);
    release(f);
    release(d);
    release(s);
    return c;
}

// Dark drop-down menus. The function has no name in the system library, so its number is used, from version 1903 on.
static void darkMenus() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt || GetProcAddress(nt, "wine_get_version")) return;
    OSVERSIONINFOW v = {sizeof v, 0, 0, 0, 0, {}};
    auto version = (LONG(WINAPI *)(OSVERSIONINFOW *))(void *)GetProcAddress(nt, "RtlGetVersion");
    if (!version || version(&v) || v.dwBuildNumber < 18362) return;
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto mode = ux ? (int(WINAPI *)(int))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135)) : nullptr;
    if (mode) mode(2);      // force dark
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetDllDirectoryW(L"");
    OleInitialize(nullptr);
    int argc = 0;
    PWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool shot = argc == 3 && !lstrcmpW(argv[1], L"--snapshot");
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void **)&d2d))
        || FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dwrite))
        || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), (void **)&wic))) {
        MessageBoxW(nullptr, L"Direct2D is not available.", L"Finalcat Router", MB_ICONERROR);
        return 1;
    }
    pictures[0] = loadPicture(10);
    pictures[1] = loadPicture(11);
    if (shot) {
        snapshot(argv[2]);
        return 0;
    }

    // One copy at a time: a second start brings the first to the front.
    CreateMutexW(nullptr, FALSE, L"FinalcatRouterRunning");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND h = FindWindowW(L"FinalcatRouter", L"Finalcat Router");
        if (h) {
            if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
        }
        return 0;
    }
    darkMenus();
    // Keep the audio thread at full speed while the window is in the background.
    PROCESS_POWER_THROTTLING_STATE full = {PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0};
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &full, sizeof full);
    appIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    appIconSmall = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    WNDCLASSEXW c = {sizeof c, CS_DBLCLKS, proc, 0, 0, instance, appIcon, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"FinalcatRouter", appIconSmall};
    RegisterClassExW(&c);

    M.load(true);
    M.changed = modelChanged;
    open(MAIN);
    M.start(V[MAIN].h);
    modelChanged();
    if (M.s.showMeter) open(METER);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    OleUninitialize();
    return 0;
}
