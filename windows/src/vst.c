#include "vst.h"
#include <math.h>
#include <ole2.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define char16_t vst_char16_t
#include "../vendor/vst3_c_api.h"
#undef char16_t

#define V(o) ((o)->lpVtbl)
#define API SMTG_STDMETHODCALLTYPE
typedef Steinberg_tresult Result;
typedef Steinberg_uint32 U32;
typedef Steinberg_int32 I32;

enum { OK = 0, NOT_OK = 1, MAX_BUSES = 8, MAX_CHANNELS = 16, MAX_CHANGES = 128, RING = 1024 };

static bool same(const void *a, const void *b) { return !memcmp(a, b, sizeof(Steinberg_TUID)); }

// Objects that live as long as the plug-in, or on the stack, need no counting.
static U32 API one(void *x) { (void)x; return 1; }

#define QUERY(name, IID_)                                                                  \
    static Result API name(void *x, const Steinberg_TUID iid, void **out) {                \
        if (same(iid, Steinberg_FUnknown_iid) || same(iid, IID_)) { *out = x; return OK; } \
        *out = NULL;                                                                       \
        return Steinberg_kNoInterface;                                                     \
    }

// ---- Memory stream ----

typedef struct {
    Steinberg_IBStreamVtbl *lpVtbl;
    BYTE *data;
    int64_t size, capacity, pos;
} Stream;

QUERY(s_query, Steinberg_IBStream_iid)
static Result API s_read(void *x, void *to, I32 n, I32 *done) {
    Stream *s = x;
    int64_t left = s->size - s->pos;
    I32 k = left <= 0 || n <= 0 ? 0 : n < left ? n : (I32)left;
    if (k) memcpy(to, s->data + s->pos, (size_t)k);
    s->pos += k;
    if (done) *done = k;
    return OK;
}
static Result API s_write(void *x, void *from, I32 n, I32 *done) {
    Stream *s = x;
    if (done) *done = 0;
    if (n < 0) return NOT_OK;
    int64_t end = s->pos + n;
    if (end > s->capacity) {
        int64_t cap = end * 2 + 4096;
        BYTE *d = realloc(s->data, (size_t)cap);
        if (!d) return NOT_OK;
        s->data = d;
        s->capacity = cap;
    }
    if (s->pos > s->size) memset(s->data + s->size, 0, (size_t)(s->pos - s->size));
    memcpy(s->data + s->pos, from, (size_t)n);
    s->pos = end;
    if (end > s->size) s->size = end;
    if (done) *done = n;
    return OK;
}
static Result API s_seek(void *x, Steinberg_int64 pos, I32 mode, Steinberg_int64 *now) {
    Stream *s = x;
    int64_t to = mode == 0 ? pos : mode == 1 ? s->pos + pos : s->size + pos;
    if (to < 0) return NOT_OK;
    s->pos = to;
    if (now) *now = to;
    return OK;
}
static Result API s_tell(void *x, Steinberg_int64 *pos) { *pos = ((Stream *)x)->pos; return OK; }
static Steinberg_IBStreamVtbl streamVtbl = {s_query, one, one, s_read, s_write, s_seek, s_tell};

// ---- Attribute lists and messages, used between a plug-in's two halves ----

typedef struct Attr {
    struct Attr *next;
    char id[64];
    int kind;                   // 1 int, 2 float, 3 string, 4 binary
    union { int64_t i; double d; } v;
    void *data;
    U32 size;
} Attr;
typedef struct {
    Steinberg_Vst_IAttributeListVtbl *lpVtbl;
    LONG refs;
    Attr *first;
} List;
typedef struct {
    Steinberg_Vst_IMessageVtbl *lpVtbl;
    LONG refs;
    char id[128];
    List *list;
} Message;

QUERY(l_query, Steinberg_Vst_IAttributeList_iid)
static U32 API l_add(void *x) { return (U32)InterlockedIncrement(&((List *)x)->refs); }
static U32 API l_release(void *x) {
    List *l = x;
    LONG n = InterlockedDecrement(&l->refs);
    if (!n) {
        for (Attr *a = l->first, *next; a; a = next) {
            next = a->next;
            free(a->data);
            free(a);
        }
        free(l);
    }
    return (U32)n;
}
static Attr *l_find(List *l, const char *id, int kind) {
    for (Attr *a = l->first; a; a = a->next)
        if (!strncmp(a->id, id, sizeof a->id - 1)) return a->kind == kind ? a : NULL;
    return NULL;
}
static Attr *l_put(List *l, const char *id, int kind, const void *data, U32 size) {
    Attr *a = l->first;
    while (a && strncmp(a->id, id, sizeof a->id - 1)) a = a->next;
    if (!a) {
        if (!(a = calloc(1, sizeof *a))) return NULL;
        strncpy(a->id, id, sizeof a->id - 1);
        a->next = l->first;
        l->first = a;
    }
    free(a->data);
    a->data = NULL;
    a->size = 0;
    a->kind = kind;
    if (size) {
        if (!(a->data = malloc(size))) return NULL;
        memcpy(a->data, data, size);
        a->size = size;
    }
    return a;
}
static Result API l_setInt(void *x, const char *id, Steinberg_int64 v) {
    Attr *a = l_put(x, id, 1, NULL, 0);
    if (a) a->v.i = v;
    return a ? OK : NOT_OK;
}
static Result API l_getInt(void *x, const char *id, Steinberg_int64 *v) {
    Attr *a = l_find(x, id, 1);
    if (a) *v = a->v.i;
    return a ? OK : NOT_OK;
}
static Result API l_setFloat(void *x, const char *id, double v) {
    Attr *a = l_put(x, id, 2, NULL, 0);
    if (a) a->v.d = v;
    return a ? OK : NOT_OK;
}
static Result API l_getFloat(void *x, const char *id, double *v) {
    Attr *a = l_find(x, id, 2);
    if (a) *v = a->v.d;
    return a ? OK : NOT_OK;
}
static Result API l_setString(void *x, const char *id, const Steinberg_Vst_TChar *s) {
    U32 n = 0;
    while (s[n]) n++;
    return l_put(x, id, 3, s, (n + 1) * 2) ? OK : NOT_OK;
}
static Result API l_getString(void *x, const char *id, Steinberg_Vst_TChar *s, U32 bytes) {
    Attr *a = l_find(x, id, 3);
    if (!a || bytes < 2) return NOT_OK;
    U32 n = a->size < bytes ? a->size : bytes & ~1u;
    memcpy(s, a->data, n);
    s[n / 2 - 1] = 0;
    return OK;
}
static Result API l_setBinary(void *x, const char *id, const void *d, U32 n) { return l_put(x, id, 4, d, n) ? OK : NOT_OK; }
static Result API l_getBinary(void *x, const char *id, const void **d, U32 *n) {
    Attr *a = l_find(x, id, 4);
    if (!a) return NOT_OK;
    *d = a->data;
    *n = a->size;
    return OK;
}
static Steinberg_Vst_IAttributeListVtbl listVtbl = {l_query, l_add, l_release, l_setInt, l_getInt, l_setFloat, l_getFloat,
                                                    l_setString, l_getString, l_setBinary, l_getBinary};
static List *new_list(void) {
    List *l = calloc(1, sizeof *l);
    if (l) {
        l->lpVtbl = &listVtbl;
        l->refs = 1;
    }
    return l;
}

QUERY(m_query, Steinberg_Vst_IMessage_iid)
static U32 API m_add(void *x) { return (U32)InterlockedIncrement(&((Message *)x)->refs); }
static U32 API m_release(void *x) {
    Message *m = x;
    LONG n = InterlockedDecrement(&m->refs);
    if (!n) {
        l_release(m->list);
        free(m);
    }
    return (U32)n;
}
static Steinberg_FIDString API m_id(void *x) { return ((Message *)x)->id; }
static void API m_setId(void *x, Steinberg_FIDString id) {
    Message *m = x;
    m->id[0] = 0;
    if (id) strncat(m->id, id, sizeof m->id - 1);
}
static struct Steinberg_Vst_IAttributeList *API m_list(void *x) { return (struct Steinberg_Vst_IAttributeList *)((Message *)x)->list; }
static Steinberg_Vst_IMessageVtbl messageVtbl = {m_query, m_add, m_release, m_id, m_setId, m_list};

// ---- Host ----

static void copy16(Steinberg_Vst_TChar *to, const wchar_t *from, size_t max) {
    size_t i = 0;
    for (; from[i] && i + 1 < max; i++) to[i] = (Steinberg_Vst_TChar)from[i];
    to[i] = 0;
}

QUERY(h_query, Steinberg_Vst_IHostApplication_iid)
static Result API h_name(void *x, Steinberg_Vst_String128 name) { (void)x; copy16(name, L"Finalcat Router", 128); return OK; }
static Result API h_create(void *x, Steinberg_TUID cid, Steinberg_TUID iid, void **out) {
    (void)x;
    *out = NULL;
    if (same(cid, Steinberg_Vst_IMessage_iid) && same(iid, Steinberg_Vst_IMessage_iid)) {
        Message *m = calloc(1, sizeof *m);
        if (!m) return NOT_OK;
        m->lpVtbl = &messageVtbl;
        m->refs = 1;
        if (!(m->list = new_list())) {
            free(m);
            return NOT_OK;
        }
        *out = m;
        return OK;
    }
    if (same(cid, Steinberg_Vst_IAttributeList_iid) && same(iid, Steinberg_Vst_IAttributeList_iid)) *out = new_list();
    return *out ? OK : NOT_OK;
}
static Steinberg_Vst_IHostApplicationVtbl hostVtbl = {h_query, one, one, h_name, h_create};
static struct { Steinberg_Vst_IHostApplicationVtbl *lpVtbl; } host = {&hostVtbl};

// ---- Parameter changes for one block, one value per parameter ----

typedef struct {
    Steinberg_Vst_IParamValueQueueVtbl *lpVtbl;
    Steinberg_Vst_ParamID id;
    double value;
    I32 points;
} Queue;
typedef struct {
    Steinberg_Vst_IParameterChangesVtbl *lpVtbl;
    I32 count;
    Queue queues[MAX_CHANGES];
} Changes;

QUERY(q_query, Steinberg_Vst_IParamValueQueue_iid)
static Steinberg_Vst_ParamID API q_id(void *x) { return ((Queue *)x)->id; }
static I32 API q_count(void *x) { return ((Queue *)x)->points; }
static Result API q_get(void *x, I32 i, I32 *offset, double *v) {
    if (i < 0 || i >= ((Queue *)x)->points) return NOT_OK;
    *offset = 0;
    *v = ((Queue *)x)->value;
    return OK;
}
static Result API q_put(void *x, I32 offset, double v, I32 *i) {
    (void)offset;
    ((Queue *)x)->value = v;
    ((Queue *)x)->points = 1;
    if (i) *i = 0;
    return OK;
}
static Steinberg_Vst_IParamValueQueueVtbl queueVtbl = {q_query, one, one, q_id, q_count, q_get, q_put};

QUERY(c_query, Steinberg_Vst_IParameterChanges_iid)
static I32 API c_count(void *x) { return ((Changes *)x)->count; }
static struct Steinberg_Vst_IParamValueQueue *API c_get(void *x, I32 i) {
    Changes *c = x;
    return i >= 0 && i < c->count ? (struct Steinberg_Vst_IParamValueQueue *)&c->queues[i] : NULL;
}
static struct Steinberg_Vst_IParamValueQueue *API c_put(void *x, const Steinberg_Vst_ParamID *id, I32 *index) {
    Changes *c = x;
    I32 i = 0;
    while (i < c->count && c->queues[i].id != *id) i++;
    if (i == MAX_CHANGES) return NULL;
    if (i == c->count) {
        c->queues[i] = (Queue){&queueVtbl, *id, 0, 0};
        c->count++;
    }
    if (index) *index = i;
    return (struct Steinberg_Vst_IParamValueQueue *)&c->queues[i];
}
static Steinberg_Vst_IParameterChangesVtbl changesVtbl = {c_query, one, one, c_count, c_get, c_put};

QUERY(e_query, Steinberg_Vst_IEventList_iid)
static I32 API e_count(void *x) { (void)x; return 0; }
static Result API e_get(void *x, I32 i, struct Steinberg_Vst_Event *e) { (void)x; (void)i; (void)e; return NOT_OK; }
static Result API e_put(void *x, struct Steinberg_Vst_Event *e) { (void)x; (void)e; return OK; }
static Steinberg_Vst_IEventListVtbl eventsVtbl = {e_query, one, one, e_count, e_get, e_put};
static struct { Steinberg_Vst_IEventListVtbl *lpVtbl; } noEvents = {&eventsVtbl};

// Single producer, single consumer.
typedef struct {
    struct { Steinberg_Vst_ParamID id; double value; } slot[RING];
    _Atomic uint32_t head, tail;
} Ring;
static void ring_put(Ring *r, Steinberg_Vst_ParamID id, double v) {
    uint32_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    if (h - atomic_load_explicit(&r->tail, memory_order_acquire) >= RING) return;
    r->slot[h % RING].id = id;
    r->slot[h % RING].value = v;
    atomic_store_explicit(&r->head, h + 1, memory_order_release);
}
static bool ring_get(Ring *r, Steinberg_Vst_ParamID *id, double *v) {
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);
    if (t == atomic_load_explicit(&r->head, memory_order_acquire)) return false;
    *id = r->slot[t % RING].id;
    *v = r->slot[t % RING].value;
    atomic_store_explicit(&r->tail, t + 1, memory_order_release);
    return true;
}

// ---- Plug-in ----

typedef struct { Steinberg_Vst_IComponentHandlerVtbl *lpVtbl; VstPlugin *owner; } Handler;
typedef struct { Steinberg_IPlugFrameVtbl *lpVtbl; VstPlugin *owner; } Frame;

struct VstPlugin {
    HMODULE module;
    wchar_t name[128];
    HWND notify;
    Steinberg_IPluginFactory *factory;
    Steinberg_Vst_IComponent *component;
    Steinberg_Vst_IAudioProcessor *processor;
    Steinberg_Vst_IEditController *controller;
    Steinberg_Vst_IConnectionPoint *linkA, *linkB;
    bool ownController;
    Handler handler;
    Frame frame;

    bool active, processing;
    int inputs, outputs, inChannels, outChannels;
    U32 latency;
    struct Steinberg_Vst_AudioBusBuffers inBus[MAX_BUSES], outBus[MAX_BUSES];
    float *inPtr[MAX_BUSES][MAX_CHANNELS], *outPtr[MAX_BUSES][MAX_CHANNELS];
    float silence[FR_BLOCK], scrap[FR_BLOCK];
    struct Steinberg_Vst_ProcessContext context;
    Changes in, out;
    Ring edits, results;        // editor -> audio, audio -> editor
    CRITICAL_SECTION editLock;

    HWND window;
    HICON icon;
    Steinberg_IPlugView *view;
    bool resizing;
};

QUERY(ch_query, Steinberg_Vst_IComponentHandler_iid)
static Result API ch_edit(void *x, Steinberg_Vst_ParamID id) { (void)x; (void)id; return OK; }
static Result API ch_perform(void *x, Steinberg_Vst_ParamID id, double v) {
    VstPlugin *p = ((Handler *)x)->owner;
    EnterCriticalSection(&p->editLock);     // some plug-ins call from more than one thread
    ring_put(&p->edits, id, v);
    LeaveCriticalSection(&p->editLock);
    return OK;
}
static Result API ch_restart(void *x, I32 flags) {
    if (flags & (Steinberg_Vst_RestartFlags_kReloadComponent | Steinberg_Vst_RestartFlags_kIoChanged | Steinberg_Vst_RestartFlags_kLatencyChanged))
        PostMessageW(((Handler *)x)->owner->notify, FR_WM_PLUGIN, 0, 0);
    return OK;
}
static Steinberg_Vst_IComponentHandlerVtbl handlerVtbl = {ch_query, one, one, ch_edit, ch_perform, ch_edit, ch_restart};

static void fit_window(VstPlugin *p, int w, int h) {
    RECT r = {0, 0, w, h};
    DWORD style = (DWORD)GetWindowLongPtrW(p->window, GWL_STYLE);
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, GetDpiForWindow(p->window));
    p->resizing = true;
    SetWindowPos(p->window, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    p->resizing = false;
}

QUERY(f_query, Steinberg_IPlugFrame_iid)
static Result API f_resize(void *x, struct Steinberg_IPlugView *view, struct Steinberg_ViewRect *r) {
    VstPlugin *p = ((Frame *)x)->owner;
    if (!p->window || !r) return NOT_OK;
    fit_window(p, r->right - r->left, r->bottom - r->top);
    V((Steinberg_IPlugView *)view)->onSize(view, r);
    return OK;
}
static Steinberg_IPlugFrameVtbl frameVtbl = {f_query, one, one, f_resize};

// A .vst3 is either a DLL or a folder that holds one.
static HMODULE load_module(const wchar_t *path) {
    wchar_t file[MAX_PATH * 2];
    DWORD a = GetFileAttributesW(path);
    if (a == INVALID_FILE_ATTRIBUTES) return NULL;
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        const wchar_t *base = wcsrchr(path, L'\\');
        swprintf(file, ARRAYSIZE(file), L"%ls\\Contents\\x86_64-win\\%ls", path, base ? base + 1 : path);
    } else swprintf(file, ARRAYSIZE(file), L"%ls", path);
    return LoadLibraryExW(file, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}

typedef bool(API *ModuleCall)(void);

static bool open_classes(VstPlugin *p) {
    I32 n = V(p->factory)->countClasses(p->factory);
    for (I32 i = 0; i < n; i++) {
        struct Steinberg_PClassInfo info;
        memset(&info, 0, sizeof info);
        if (V(p->factory)->getClassInfo(p->factory, i, &info) != OK || strncmp(info.category, "Audio Module Class", 32)) continue;
        if (V(p->factory)->createInstance(p->factory, info.cid, Steinberg_Vst_IComponent_iid, (void **)&p->component) != OK || !p->component) continue;
        MultiByteToWideChar(CP_UTF8, 0, info.name, (int)strnlen(info.name, 64), p->name, ARRAYSIZE(p->name) - 1);
        break;
    }
    if (!p->component || V(p->component)->initialize(p->component, (struct Steinberg_FUnknown *)&host) != OK) return false;
    if (V(p->component)->queryInterface(p->component, Steinberg_Vst_IAudioProcessor_iid, (void **)&p->processor) != OK) return false;

    // The controller is either the same object or a class of its own.
    if (V(p->component)->queryInterface(p->component, Steinberg_Vst_IEditController_iid, (void **)&p->controller) != OK) {
        p->controller = NULL;
        Steinberg_TUID cid;
        if (V(p->component)->getControllerClassId(p->component, cid) == OK
            && V(p->factory)->createInstance(p->factory, cid, Steinberg_Vst_IEditController_iid, (void **)&p->controller) == OK && p->controller) {
            p->ownController = true;
            if (V(p->controller)->initialize(p->controller, (struct Steinberg_FUnknown *)&host) != OK) return false;
        }
    }
    if (p->controller) {
        V(p->controller)->setComponentHandler(p->controller, (struct Steinberg_Vst_IComponentHandler *)&p->handler);
        if (p->ownController) {
            V(p->component)->queryInterface(p->component, Steinberg_Vst_IConnectionPoint_iid, (void **)&p->linkA);
            V(p->controller)->queryInterface(p->controller, Steinberg_Vst_IConnectionPoint_iid, (void **)&p->linkB);
            if (p->linkA && p->linkB) {
                V(p->linkA)->connect(p->linkA, (struct Steinberg_Vst_IConnectionPoint *)p->linkB);
                V(p->linkB)->connect(p->linkB, (struct Steinberg_Vst_IConnectionPoint *)p->linkA);
            }
            Stream s = {&streamVtbl, 0, 0, 0, 0};
            if (V(p->component)->getState(p->component, (struct Steinberg_IBStream *)&s) == OK) {
                s.pos = 0;
                V(p->controller)->setComponentState(p->controller, (struct Steinberg_IBStream *)&s);
            }
            free(s.data);
        }
    }
    p->inputs = V(p->component)->getBusCount(p->component, 0, 0);
    p->outputs = V(p->component)->getBusCount(p->component, 0, 1);
    return p->inputs > 0 && p->outputs > 0 && p->inputs <= MAX_BUSES && p->outputs <= MAX_BUSES;
}

VstPlugin *vst_load(const wchar_t *path, HWND notify) {
    VstPlugin *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    InitializeCriticalSection(&p->editLock);
    p->notify = notify;
    p->handler = (Handler){&handlerVtbl, p};
    p->frame = (Frame){&frameVtbl, p};
    p->in.lpVtbl = p->out.lpVtbl = &changesVtbl;
    if ((p->module = load_module(path))) {
        ModuleCall init = (ModuleCall)(void *)GetProcAddress(p->module, "InitDll");
        Steinberg_IPluginFactory *(API *get)(void) = (void *)GetProcAddress(p->module, "GetPluginFactory");
        if ((!init || init()) && get && (p->factory = get()) && open_classes(p) && vst_prepare(p, 48000)) return p;
    }
    vst_free(p);
    return NULL;
}

static void deactivate(VstPlugin *p) {
    if (!p->active) return;
    V(p->component)->setActive(p->component, 0);
    p->active = false;
}

void vst_free(VstPlugin *p) {
    if (!p) return;
    if (p->window) DestroyWindow(p->window);
    if (p->component) deactivate(p);
    if (p->linkA && p->linkB) {
        V(p->linkA)->disconnect(p->linkA, (struct Steinberg_Vst_IConnectionPoint *)p->linkB);
        V(p->linkB)->disconnect(p->linkB, (struct Steinberg_Vst_IConnectionPoint *)p->linkA);
    }
    if (p->linkA) V(p->linkA)->release(p->linkA);
    if (p->linkB) V(p->linkB)->release(p->linkB);
    if (p->controller) {
        V(p->controller)->setComponentHandler(p->controller, NULL);
        if (p->ownController) V(p->controller)->terminate(p->controller);
        V(p->controller)->release(p->controller);
    }
    if (p->processor) V(p->processor)->release(p->processor);
    if (p->component) {
        V(p->component)->terminate(p->component);
        V(p->component)->release(p->component);
    }
    if (p->factory) V(p->factory)->release(p->factory);
    if (p->module) {
        ModuleCall leave = (ModuleCall)(void *)GetProcAddress(p->module, "ExitDll");
        if (leave) leave();
        FreeLibrary(p->module);
    }
    DeleteCriticalSection(&p->editLock);
    free(p);
}

const wchar_t *vst_name(const VstPlugin *p) { return p->name; }

static int bus_channels(VstPlugin *p, int dir, int index) {
    struct Steinberg_Vst_BusInfo b;
    memset(&b, 0, sizeof b);
    if (V(p->component)->getBusInfo(p->component, 0, dir, index, &b) != OK) return 0;
    return b.channelCount;
}

bool vst_prepare(VstPlugin *p, double rate) {
    deactivate(p);
    if (V(p->processor)->canProcessSampleSize(p->processor, 0) != OK) return false;
    static const Steinberg_Vst_SpeakerArrangement mono = 1 << 19, stereo = 3;
    const Steinberg_Vst_SpeakerArrangement tries[3][2] = {{stereo, stereo}, {mono, stereo}, {mono, mono}};
    Steinberg_Vst_SpeakerArrangement in[MAX_BUSES], out[MAX_BUSES];
    for (int t = 0; t < 3; t++) {
        for (int i = 0; i < p->inputs; i++)
            if (V(p->processor)->getBusArrangement(p->processor, 0, i, &in[i]) != OK) in[i] = 0;
        for (int i = 0; i < p->outputs; i++)
            if (V(p->processor)->getBusArrangement(p->processor, 1, i, &out[i]) != OK) out[i] = 0;
        in[0] = tries[t][0];
        out[0] = tries[t][1];
        if (V(p->processor)->setBusArrangements(p->processor, in, p->inputs, out, p->outputs) == OK) break;
    }
    struct Steinberg_Vst_ProcessSetup setup = {0, 0, FR_BLOCK, rate};
    if (V(p->processor)->setupProcessing(p->processor, &setup) != OK) return false;

    memset(p->inBus, 0, sizeof p->inBus);
    memset(p->outBus, 0, sizeof p->outBus);
    for (int i = 0; i < p->inputs; i++) {
        V(p->component)->activateBus(p->component, 0, 0, i, i == 0);
        int n = bus_channels(p, 0, i);
        if (n > MAX_CHANNELS || (i == 0 && n < 1)) return false;
        for (int c = 0; c < n; c++) p->inPtr[i][c] = p->silence;
        p->inBus[i].numChannels = n;
        p->inBus[i].silenceFlags = i ? (1ull << n) - 1 : 0;
        p->inBus[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = p->inPtr[i];
    }
    for (int i = 0; i < p->outputs; i++) {
        V(p->component)->activateBus(p->component, 0, 1, i, i == 0);
        int n = bus_channels(p, 1, i);
        if (n > MAX_CHANNELS || (i == 0 && n < 1)) return false;
        for (int c = 0; c < n; c++) p->outPtr[i][c] = p->scrap;
        p->outBus[i].numChannels = n;
        p->outBus[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = p->outPtr[i];
    }
    p->inChannels = p->inBus[0].numChannels;
    p->outChannels = p->outBus[0].numChannels;
    memset(&p->context, 0, sizeof p->context);
    p->context.sampleRate = rate;
    if (V(p->component)->setActive(p->component, 1) != OK) return false;
    p->active = true;
    p->latency = V(p->processor)->getLatencySamples(p->processor);
    return true;
}

uint32_t vst_latency(const VstPlugin *p) { return p->latency; }

void vst_begin(VstPlugin *p) { V(p->processor)->setProcessing(p->processor, 1); }
void vst_end(VstPlugin *p) { V(p->processor)->setProcessing(p->processor, 0); }

static bool run(VstPlugin *p, uint32_t frames) {
    p->in.count = p->out.count = 0;
    Steinberg_Vst_ParamID id;
    double v;
    while (p->in.count < MAX_CHANGES && ring_get(&p->edits, &id, &v)) q_put(c_put(&p->in, &id, NULL), 0, v, NULL);
    struct Steinberg_Vst_ProcessData d;
    memset(&d, 0, sizeof d);
    d.numSamples = (I32)frames;
    if (frames) {
        d.numInputs = p->inputs;
        d.numOutputs = p->outputs;
        d.inputs = p->inBus;
        d.outputs = p->outBus;
    }
    d.inputParameterChanges = (struct Steinberg_Vst_IParameterChanges *)&p->in;
    d.outputParameterChanges = (struct Steinberg_Vst_IParameterChanges *)&p->out;
    d.inputEvents = d.outputEvents = (struct Steinberg_Vst_IEventList *)&noEvents;
    d.processContext = &p->context;
    bool ok = V(p->processor)->process(p->processor, &d) == OK;
    for (I32 i = 0; i < p->out.count; i++)
        if (p->out.queues[i].points) ring_put(&p->results, p->out.queues[i].id, p->out.queues[i].value);
    return ok;
}

bool vst_process(VstPlugin *p, float *const in[2], float *const out[2], uint32_t frames, double bpm, int beats, int unit, bool playing) {
    p->inPtr[0][0] = in[0];
    if (p->inChannels == 1) for (uint32_t i = 0; i < frames; i++) in[0][i] = 0.5f * (in[0][i] + in[1][i]);
    else p->inPtr[0][1] = in[1];
    p->outPtr[0][0] = out[0];
    if (p->outChannels > 1) p->outPtr[0][1] = out[1];
    struct Steinberg_Vst_ProcessContext *c = &p->context;
    c->state = Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid | Steinberg_Vst_ProcessContext_StatesAndFlags_kTimeSigValid
             | (playing ? Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying : 0);
    c->tempo = bpm;
    c->timeSigNumerator = beats;
    c->timeSigDenominator = unit;
    bool ok = run(p, frames);
    c->projectTimeSamples += frames;
    c->continousTimeSamples += frames;
    if (ok && p->outChannels == 1) memcpy(out[1], out[0], frames * sizeof(float));
    for (uint32_t i = 0; ok && i < frames; i++)
        if (!isfinite(out[0][i]) || !isfinite(out[1][i])) ok = false;
    return ok;
}

void vst_idle(VstPlugin *p, bool audio) {
    // Without audio nobody else hands the editor's changes to the processor.
    if (!audio && p->active && atomic_load(&p->edits.head) != atomic_load(&p->edits.tail)) {
        vst_begin(p);
        run(p, 0);
        vst_end(p);
    }
    Steinberg_Vst_ParamID id;
    double v;
    while (ring_get(&p->results, &id, &v))
        if (p->controller) V(p->controller)->setParamNormalized(p->controller, id, v);
}

// ---- State file: "FCV1", length of the component's part, that part, then the controller's ----

bool vst_save(VstPlugin *p, const wchar_t *file) {
    Stream a = {&streamVtbl, 0, 0, 0, 0}, b = a;
    if (V(p->component)->getState(p->component, (struct Steinberg_IBStream *)&a) != OK) {
        free(a.data);
        return false;
    }
    if (p->controller) V(p->controller)->getState(p->controller, (struct Steinberg_IBStream *)&b);
    wchar_t temp[MAX_PATH * 2];
    swprintf(temp, ARRAYSIZE(temp), L"%ls.new", file);
    HANDLE f = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    bool ok = f != INVALID_HANDLE_VALUE;
    if (ok) {
        DWORD done, size = (DWORD)a.size;
        ok = WriteFile(f, "FCV1", 4, &done, NULL) && WriteFile(f, &size, 4, &done, NULL) && WriteFile(f, a.data, size, &done, NULL)
          && WriteFile(f, b.data, (DWORD)b.size, &done, NULL);
        CloseHandle(f);
        ok = ok && MoveFileExW(temp, file, MOVEFILE_REPLACE_EXISTING);
    }
    free(a.data);
    free(b.data);
    return ok;
}

bool vst_restore(VstPlugin *p, const wchar_t *file) {
    HANDLE f = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD total = GetFileSize(f, NULL), done = 0, size = 0;
    BYTE *all = total >= 8 && total < 0x10000000 ? malloc(total) : NULL;
    bool ok = all && ReadFile(f, all, total, &done, NULL) && done == total && !memcmp(all, "FCV1", 4);
    CloseHandle(f);
    if (ok) memcpy(&size, all + 4, 4);
    if (ok && size <= total - 8) {
        // Changes the plug-in reported while loading carry its defaults; they must not override the saved values.
        atomic_store(&p->edits.tail, atomic_load(&p->edits.head));
        atomic_store(&p->results.tail, atomic_load(&p->results.head));
        Stream s = {&streamVtbl, all + 8, size, size, 0};
        V(p->component)->setState(p->component, (struct Steinberg_IBStream *)&s);
        if (p->controller) {
            s.pos = 0;
            V(p->controller)->setComponentState(p->controller, (struct Steinberg_IBStream *)&s);
            Stream t = {&streamVtbl, all + 8 + size, total - 8 - size, total - 8 - size, 0};
            if (t.size) V(p->controller)->setState(p->controller, (struct Steinberg_IBStream *)&t);
        }
    } else ok = false;
    free(all);
    return ok;
}

// ---- Editor window ----

static LRESULT CALLBACK editor_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    VstPlugin *p = (VstPlugin *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)l)->lpCreateParams);
        break;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (p && p->view && !p->resizing && w != SIZE_MINIMIZED) {
            struct Steinberg_ViewRect r = {0, 0, LOWORD(l), HIWORD(l)};
            V(p->view)->checkSizeConstraint(p->view, &r);
            if (r.right != LOWORD(l) || r.bottom != HIWORD(l)) fit_window(p, r.right - r.left, r.bottom - r.top);
            V(p->view)->onSize(p->view, &r);
        }
        return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        if (p && p->view) {
            V(p->view)->setFrame(p->view, NULL);
            V(p->view)->removed(p->view);
            V(p->view)->release(p->view);
            p->view = NULL;
        }
        if (p) p->window = NULL;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void vst_open_editor(VstPlugin *p, HICON icon) {
    if (p->window) {
        ShowWindow(p->window, SW_SHOWNORMAL);
        SetForegroundWindow(p->window);
        return;
    }
    if (!p->controller) return;
    p->view = (Steinberg_IPlugView *)V(p->controller)->createView(p->controller, "editor");
    if (!p->view) return;
    if (V(p->view)->isPlatformTypeSupported(p->view, "HWND") != OK) {
        V(p->view)->release(p->view);
        p->view = NULL;
        return;
    }
    static ATOM cls;
    if (!cls) {
        WNDCLASSEXW c = {.cbSize = sizeof c};
        c.lpfnWndProc = editor_proc;
        c.hInstance = GetModuleHandleW(NULL);
        c.hCursor = LoadCursorW(NULL, IDC_ARROW);
        c.hIcon = icon;
        c.lpszClassName = L"FinalcatRouterEditor";
        cls = RegisterClassExW(&c);
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    if (V(p->view)->canResize(p->view) == OK) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    p->window = CreateWindowExW(0, L"FinalcatRouterEditor", p->name, style, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, NULL, NULL, GetModuleHandleW(NULL), p);
    if (!p->window) return;
    V(p->view)->setFrame(p->view, (struct Steinberg_IPlugFrame *)&p->frame);
    Steinberg_IPlugViewContentScaleSupport *scale = NULL;
    if (V(p->view)->queryInterface(p->view, Steinberg_IPlugViewContentScaleSupport_iid, (void **)&scale) == OK && scale) {
        V(scale)->setContentScaleFactor(scale, (float)GetDpiForWindow(p->window) / 96);
        V(scale)->release(scale);
    }
    struct Steinberg_ViewRect r = {0, 0, 0, 0};
    if (V(p->view)->getSize(p->view, &r) == OK && r.right > r.left) fit_window(p, r.right - r.left, r.bottom - r.top);
    if (V(p->view)->attached(p->view, p->window, "HWND") != OK) {
        DestroyWindow(p->window);
        return;
    }
    if (V(p->view)->getSize(p->view, &r) == OK && r.right > r.left) fit_window(p, r.right - r.left, r.bottom - r.top);
    ShowWindow(p->window, SW_SHOW);
}
