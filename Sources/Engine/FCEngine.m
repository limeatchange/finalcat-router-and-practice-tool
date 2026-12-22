#import "FCEngine.h"
#import "fc_dsp.h"
#import <AVFAudio/AVFAudio.h>
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <unistd.h>

_Static_assert(sizeof(FCBuffer) == sizeof(AudioBuffer), "FCBuffer must match AudioBuffer");
_Static_assert(offsetof(FCBuffer, data) == offsetof(AudioBuffer, mData), "FCBuffer must match AudioBuffer");

#define FC_MAX_FRAMES 4096
#define FC_MAX_PAIRS 8

static NSString *const kAggregatePrefix = @"com.finalcat.router.aggregate";

#pragma mark - Property helpers

static AudioObjectPropertyAddress Addr(AudioObjectPropertySelector sel, AudioObjectPropertyScope scope) {
    return (AudioObjectPropertyAddress){sel, scope, kAudioObjectPropertyElementMain};
}

static BOOL GetProp(AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope,
                    void *out, UInt32 size) {
    AudioObjectPropertyAddress a = Addr(sel, scope);
    return AudioObjectGetPropertyData(obj, &a, 0, NULL, &size, out) == noErr;
}

static NSData *GetData(AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress a = Addr(sel, scope);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(obj, &a, 0, NULL, &size) != noErr || size == 0) return nil;
    NSMutableData *d = [NSMutableData dataWithLength:size];
    if (AudioObjectGetPropertyData(obj, &a, 0, NULL, &size, d.mutableBytes) != noErr) return nil;
    d.length = size;
    return d;
}

static NSString *GetString(AudioObjectID obj, AudioObjectPropertySelector sel) {
    CFStringRef s = NULL;
    if (!GetProp(obj, sel, kAudioObjectPropertyScopeGlobal, &s, sizeof s) || !s) return nil;
    return CFBridgingRelease(s);
}

static int ChannelCount(AudioDeviceID dev, AudioObjectPropertyScope scope) {
    NSData *d = GetData(dev, kAudioDevicePropertyStreamConfiguration, scope);
    if (d.length < sizeof(UInt32)) return 0;
    const AudioBufferList *abl = d.bytes;
    int n = 0;
    for (UInt32 i = 0; i < abl->mNumberBuffers; i++) n += (int)abl->mBuffers[i].mNumberChannels;
    return n;
}

static double NominalRate(AudioDeviceID dev) {
    Float64 r = 0;
    GetProp(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, &r, sizeof r);
    return r;
}

static BOOL SupportsRate(AudioDeviceID dev, double rate) {
    NSData *d = GetData(dev, kAudioDevicePropertyAvailableNominalSampleRates, kAudioObjectPropertyScopeGlobal);
    const AudioValueRange *r = d.bytes;
    for (NSUInteger i = 0; i < d.length / sizeof(AudioValueRange); i++)
        if (rate >= r[i].mMinimum - 0.5 && rate <= r[i].mMaximum + 0.5) return YES;
    return fabs(NominalRate(dev) - rate) < 0.5;
}

static BOOL SetRate(AudioDeviceID dev, double rate) {
    if (fabs(NominalRate(dev) - rate) < 0.5) return YES;
    AudioObjectPropertyAddress a = Addr(kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal);
    Float64 v = rate;
    if (AudioObjectSetPropertyData(dev, &a, 0, NULL, sizeof v, &v) != noErr) return NO;
    // The change is asynchronous; USB interfaces can take over a second to relock.
    for (int i = 0; i < 100; i++) {
        if (fabs(NominalRate(dev) - rate) < 0.5) return YES;
        usleep(25000);
    }
    return NO;
}

static UInt32 SetBufferFrames(AudioDeviceID dev, UInt32 frames) {
    AudioValueRange range = {0, 0};
    if (GetProp(dev, kAudioDevicePropertyBufferFrameSizeRange, kAudioObjectPropertyScopeGlobal, &range, sizeof range)
        && range.mMaximum >= range.mMinimum && range.mMinimum > 0) {
        frames = (UInt32)MIN(MAX((double)frames, range.mMinimum), range.mMaximum);
    }
    AudioObjectPropertyAddress a = Addr(kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal);
    AudioObjectSetPropertyData(dev, &a, 0, NULL, sizeof frames, &frames);
    UInt32 actual = 0;
    GetProp(dev, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, &actual, sizeof actual);
    return actual ? actual : frames;
}

static UInt32 DeviceLatency(AudioDeviceID dev, AudioObjectPropertyScope scope) {
    UInt32 latency = 0, safety = 0, stream = 0;
    GetProp(dev, kAudioDevicePropertyLatency, scope, &latency, sizeof latency);
    GetProp(dev, kAudioDevicePropertySafetyOffset, scope, &safety, sizeof safety);
    NSData *streams = GetData(dev, kAudioDevicePropertyStreams, scope);
    if (streams.length >= sizeof(AudioStreamID))
        GetProp(*(const AudioStreamID *)streams.bytes, kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal,
                &stream, sizeof stream);
    return latency + safety + stream;
}

static NSError *Fail(NSString *message) {
    return [NSError errorWithDomain:@"FinalcatRouter" code:1 userInfo:@{NSLocalizedDescriptionKey : message}];
}

/// Both languages travel together, so the app can switch while the message is on screen.
static NSString *Both(NSString *hu, NSString *en) { return [NSString stringWithFormat:@"%@\x1f%@", hu, en]; }

static NSString *StatusText(OSStatus s) {
    UInt32 be = CFSwapInt32HostToBig((UInt32)s);
    const char *c = (const char *)&be;
    BOOL printable = YES;
    for (int i = 0; i < 4; i++) printable = printable && c[i] >= 32 && c[i] < 127;
    return printable ? [NSString stringWithFormat:@"%.4s", c] : [NSString stringWithFormat:@"%d", (int)s];
}

static NSString *CannotStart(OSStatus err) {
    return Both([NSString stringWithFormat:@"Az audio nem indítható (%@).", StatusText(err)],
                [NSString stringWithFormat:@"The audio could not be started (%@).", StatusText(err)]);
}

#pragma mark - FCDevice

@implementation FCDevice
- (instancetype)initWithID:(AudioDeviceID)dev uid:(NSString *)uid {
    if ((self = [super init])) {
        _deviceID = dev;
        _uid = uid;
        _name = GetString(dev, kAudioObjectPropertyName) ?: uid;
        _inputs = ChannelCount(dev, kAudioObjectPropertyScopeInput);
        _outputs = ChannelCount(dev, kAudioObjectPropertyScopeOutput);
        _sampleRate = NominalRate(dev);
        UInt32 transport = 0;
        GetProp(dev, kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, &transport, sizeof transport);
        _builtIn = transport == kAudioDeviceTransportTypeBuiltIn;
    }
    return self;
}
@end

#pragma mark - Render context (touched by the audio thread)

typedef struct {
    int inL, inR;
    int outL[FC_MAX_PAIRS], outR[FC_MAX_PAIRS];
    int outPairs;

    __unsafe_unretained AURenderBlock render;       // kept alive by FCEngine
    __unsafe_unretained AURenderPullInputBlock pull;
    UInt32 auIn, auOut;
    Float64 sampleTime;

    float dry[2][FC_MAX_FRAMES];
    float wet[2][FC_MAX_FRAMES];
    float curIn, curOut;

    _Atomic float inGain, outGain;
    _Atomic bool muted, bypass, fadeOut;
    _Atomic float peaks[4];
    _Atomic uint32_t overloads, pluginErrors;
    _Atomic int busy;
    _Atomic bool meterInput;
    FCMeter meter;
    FCMetro metro;
} FCContext;

static void HoldPeak(_Atomic float *slot, float v) {
    if (v > atomic_load_explicit(slot, memory_order_relaxed)) atomic_store_explicit(slot, v, memory_order_relaxed);
}

// Runs the Audio Unit on ctx->dry. Returns false when the dry signal should be used instead.
static bool RenderPlugin(FCContext *ctx, const AudioTimeStamp *now, UInt32 frames, float **l, float **r) {
    struct {
        UInt32 count;
        AudioBuffer buf[2];
    } list;
    list.count = ctx->auOut;
    for (UInt32 c = 0; c < ctx->auOut; c++)
        list.buf[c] = (AudioBuffer){1, frames * (UInt32)sizeof(float), ctx->wet[c]};
    _Static_assert(offsetof(AudioBufferList, mBuffers) == 8 && sizeof(list) == 40, "AudioBufferList layout");

    AudioTimeStamp ts = {0};
    ts.mSampleTime = ctx->sampleTime;
    ts.mHostTime = now->mHostTime;
    ts.mFlags = kAudioTimeStampSampleTimeValid | (now->mFlags & kAudioTimeStampHostTimeValid);

    AudioUnitRenderActionFlags flags = 0;
    OSStatus err = ctx->render(&flags, &ts, frames, 0, (AudioBufferList *)&list, ctx->pull);
    if (err != noErr || !list.buf[0].mData || (ctx->auOut > 1 && !list.buf[1].mData)) {
        atomic_fetch_add_explicit(&ctx->pluginErrors, 1, memory_order_relaxed);
        return false;
    }
    // The unit may hand back its own buffers instead of filling ours.
    for (UInt32 c = 0; c < ctx->auOut; c++)
        if (list.buf[c].mData != ctx->wet[c]) memcpy(ctx->wet[c], list.buf[c].mData, frames * sizeof(float));
    *l = ctx->wet[0];
    *r = ctx->auOut > 1 ? ctx->wet[1] : ctx->wet[0];
    return true;
}

static OSStatus IOProc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *inData,
                       const AudioTimeStamp *inTime, AudioBufferList *outData, const AudioTimeStamp *outTime,
                       void *client) {
    FCContext *ctx = client;
    if (!outData) return noErr;
    atomic_store(&ctx->busy, 1);
    FCBuffer *outs = (FCBuffer *)outData->mBuffers;
    fc_silence(outs, outData->mNumberBuffers);

    UInt32 frames = 0;
    for (UInt32 i = 0; i < outData->mNumberBuffers && !frames; i++)
        if (outData->mBuffers[i].mNumberChannels)
            frames = outData->mBuffers[i].mDataByteSize / (outData->mBuffers[i].mNumberChannels * sizeof(float));

    if (frames && frames <= FC_MAX_FRAMES && inData) {
        const FCBuffer *ins = (const FCBuffer *)inData->mBuffers;
        fc_read_channel(ins, inData->mNumberBuffers, ctx->inL, ctx->dry[0], frames);
        if (ctx->inR >= 0) fc_read_channel(ins, inData->mNumberBuffers, ctx->inR, ctx->dry[1], frames);
        else memcpy(ctx->dry[1], ctx->dry[0], frames * sizeof(float));

        float inTarget = atomic_load_explicit(&ctx->inGain, memory_order_relaxed);
        for (int c = 0; c < 2; c++) {
            fc_ramp(ctx->dry[c], frames, ctx->curIn, inTarget);
            HoldPeak(&ctx->peaks[c], fc_peak(ctx->dry[c], frames));
        }
        ctx->curIn = inTarget;
        bool meterInput = atomic_load_explicit(&ctx->meterInput, memory_order_relaxed);
        if (meterInput) fc_meter_process(&ctx->meter, ctx->dry[0], ctx->dry[1], frames);

        float *l = ctx->dry[0], *r = ctx->dry[1];
        if (ctx->render && !atomic_load_explicit(&ctx->bypass, memory_order_relaxed))
            RenderPlugin(ctx, now, frames, &l, &r);
        ctx->sampleTime += frames;

        // A mono unit returns one buffer for both sides; split it so each side gets its gain once.
        if (l == r) {
            memcpy(ctx->wet[1], l, frames * sizeof(float));
            r = ctx->wet[1];
        }

        bool silent = atomic_load_explicit(&ctx->muted, memory_order_relaxed)
                   || atomic_load_explicit(&ctx->fadeOut, memory_order_relaxed);
        float target = silent ? 0 : atomic_load_explicit(&ctx->outGain, memory_order_relaxed);
        fc_ramp(l, frames, ctx->curOut, target);
        fc_ramp(r, frames, ctx->curOut, target);
        ctx->curOut = target;
        if (!meterInput) fc_meter_process(&ctx->meter, l, r, frames);
        HoldPeak(&ctx->peaks[2], fc_peak(l, frames));
        HoldPeak(&ctx->peaks[3], fc_peak(r, frames));

        fc_metro_process(&ctx->metro, l, r, frames, silent);

        for (int p = 0; p < ctx->outPairs; p++) {
            if (ctx->outR[p] >= 0) {
                fc_write_channel(outs, outData->mNumberBuffers, ctx->outL[p], l, frames);
                fc_write_channel(outs, outData->mNumberBuffers, ctx->outR[p], r, frames);
            } else {
                if (p == 0) for (UInt32 i = 0; i < frames; i++) l[i] = 0.5f * (l[i] + r[i]);
                fc_write_channel(outs, outData->mNumberBuffers, ctx->outL[p], l, frames);
            }
        }
    }
    atomic_store(&ctx->busy, 0);
    return noErr;
}

#pragma mark - FCEngine

@implementation FCEngine {
    FCContext *_ctx;
    AudioDeviceID _device;      // the device the IOProc runs on
    AudioDeviceID _aggregate;   // non-zero when we own a private aggregate
    AudioDeviceIOProcID _proc;
    AURenderBlock _render;
    AURenderPullInputBlock _pull;
    AUAudioUnit *_unit;
    dispatch_queue_t _listenerQueue;
    AudioObjectPropertyListenerBlock _overloadListener, _rateListener;
}

- (instancetype)init {
    if ((self = [super init])) {
        _ctx = calloc(1, sizeof *_ctx);
        fc_meter_init(&_ctx->meter, 48000);
        fc_metro_init(&_ctx->metro);
        atomic_store(&_ctx->inGain, 1);
        atomic_store(&_ctx->outGain, 1);
        _listenerQueue = dispatch_queue_create("com.finalcat.router.listeners", DISPATCH_QUEUE_SERIAL);
        FCContext *ctx = _ctx;
        _pull = ^AUAudioUnitStatus(AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts,
                                   AUAudioFrameCount frames, NSInteger bus, AudioBufferList *data) {
            for (UInt32 c = 0; c < data->mNumberBuffers; c++) {
                AudioBuffer *b = &data->mBuffers[c];
                float *src = ctx->dry[c < 2 ? c : 1];
                if (!b->mData) b->mData = src;
                else if (b->mData != src) memcpy(b->mData, src, frames * sizeof(float));
                b->mDataByteSize = frames * (UInt32)sizeof(float);
            }
            return bus == 0 ? noErr : kAudioUnitErr_NoConnection;
        };
    }
    return self;
}

- (void)dealloc {
    [self stop];
    fc_metro_free(&_ctx->metro);
    free(_ctx);
}

+ (NSArray<NSNumber *> *)deviceIDs {
    NSData *d = GetData(kAudioObjectSystemObject, kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal);
    const AudioDeviceID *ids = d.bytes;
    NSMutableArray *out = [NSMutableArray array];
    for (NSUInteger i = 0; i < d.length / sizeof(AudioDeviceID); i++) [out addObject:@(ids[i])];
    return out;
}

+ (NSArray<FCDevice *> *)devices {
    NSMutableArray *out = [NSMutableArray array];
    for (NSNumber *n in [self deviceIDs]) {
        AudioDeviceID dev = n.unsignedIntValue;
        NSString *uid = GetString(dev, kAudioDevicePropertyDeviceUID);
        if (!uid.length || [uid hasPrefix:kAggregatePrefix]) continue;
        UInt32 hidden = 0;
        GetProp(dev, kAudioDevicePropertyIsHidden, kAudioObjectPropertyScopeGlobal, &hidden, sizeof hidden);
        if (hidden) continue;
        [out addObject:[[FCDevice alloc] initWithID:dev uid:uid]];
    }
    return out;
}

+ (void)observeDevicesOnQueue:(dispatch_queue_t)queue handler:(void (^)(void))handler {
    AudioObjectPropertyAddress a = Addr(kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal);
    AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &a, queue,
                                        ^(UInt32 n, const AudioObjectPropertyAddress *x) { handler(); });
}

+ (AudioDeviceID)deviceForUID:(NSString *)uid {
    for (NSNumber *n in [self deviceIDs])
        if ([GetString(n.unsignedIntValue, kAudioDevicePropertyDeviceUID) isEqualToString:uid]) return n.unsignedIntValue;
    return kAudioObjectUnknown;
}

/// An aggregate cannot contain another one, so user-made aggregates are replaced by their members.
static NSArray<NSString *> *MemberUIDs(AudioDeviceID dev, NSString *uid, BOOL *stacked) {
    *stacked = NO;
    UInt32 transport = 0;
    GetProp(dev, kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, &transport, sizeof transport);
    if (transport != kAudioDeviceTransportTypeAggregate) return @[ uid ];
    CFArrayRef list = NULL;
    GetProp(dev, kAudioAggregateDevicePropertyFullSubDeviceList, kAudioObjectPropertyScopeGlobal, &list, sizeof list);
    NSArray *members = CFBridgingRelease(list);
    CFDictionaryRef comp = NULL;
    GetProp(dev, kAudioAggregateDevicePropertyComposition, kAudioObjectPropertyScopeGlobal, &comp, sizeof comp);
    NSDictionary *composition = CFBridgingRelease(comp);
    *stacked = [composition[@kAudioAggregateDeviceIsStackedKey] boolValue];
    return members.count ? members : @[ uid ];
}

- (BOOL)startWithInput:(NSString *)inputUID left:(NSInteger)inLeft right:(NSInteger)inRight
                output:(NSString *)outputUID left:(NSInteger)outLeft right:(NSInteger)outRight
          bufferFrames:(UInt32)bufferFrames audioUnit:(AUAudioUnit *)unit error:(NSError **)error {
    [self stop];
    NSString *message = [self configureInput:inputUID left:(int)inLeft right:(int)inRight
                                      output:outputUID left:(int)outLeft right:(int)outRight
                                bufferFrames:bufferFrames audioUnit:unit];
    if (message) {
        [self stop];
        if (error) *error = Fail(message);
        return NO;
    }
    return YES;
}

/// Returns nil on success, otherwise the message to show.
- (NSString *)configureInput:(NSString *)inputUID left:(int)inLeft right:(int)inRight
                      output:(NSString *)outputUID left:(int)outLeft right:(int)outRight
                bufferFrames:(UInt32)bufferFrames audioUnit:(AUAudioUnit *)unit {
    AudioDeviceID inDev = [FCEngine deviceForUID:inputUID], outDev = [FCEngine deviceForUID:outputUID];
    if (!inDev) return Both(@"A bemeneti eszköz nincs csatlakoztatva.", @"The input device is not connected.");
    if (!outDev) return Both(@"A kimeneti eszköz nincs csatlakoztatva.", @"The output device is not connected.");

    // 1. Members of the combined device: outputs first, so output channel numbers stay unshifted.
    BOOL inStacked, outStacked;
    NSArray<NSString *> *inMembers = MemberUIDs(inDev, inputUID, &inStacked);
    NSArray<NSString *> *outMembers = MemberUIDs(outDev, outputUID, &outStacked);
    NSMutableArray<NSString *> *all = [NSMutableArray array];
    for (NSString *u in [outMembers arrayByAddingObjectsFromArray:inMembers])
        if (![all containsObject:u]) [all addObject:u];

    enum { kMaxMembers = 32 };
    if (all.count > kMaxMembers) return Both(@"Túl sok eszköz van az összevont eszközben.", @"The aggregate device has too many members.");
    int n = (int)all.count, ins[kMaxMembers], outs[kMaxMembers];
    AudioDeviceID ids[kMaxMembers];
    for (int i = 0; i < n; i++) {
        ids[i] = [FCEngine deviceForUID:all[i]];
        if (!ids[i]) return Both(@"Az összevont eszköz egyik tagja nincs csatlakoztatva.", @"A member of the aggregate device is not connected.");
        ins[i] = ChannelCount(ids[i], kAudioObjectPropertyScopeInput);
        outs[i] = ChannelCount(ids[i], kAudioObjectPropertyScopeOutput);
    }

    // 2. Translate the chosen channels into combined channel numbers.
    int (^mapChannel)(NSArray<NSString *> *, const int *, int) = ^int(NSArray<NSString *> *members, const int *counts, int ch) {
        for (NSString *m in members) {
            int i = (int)[all indexOfObject:m];
            if (ch < counts[i]) return fc_offset(counts, n, i) + ch;
            ch -= counts[i];
        }
        return -1;
    };
    const int *insP = ins, *outsP = outs;
    _ctx->inL = mapChannel(inMembers, insP, inLeft);
    _ctx->inR = inRight >= 0 ? mapChannel(inMembers, insP, inRight) : -1;
    if (_ctx->inL < 0 || (inRight >= 0 && _ctx->inR < 0)) return Both(@"A kiválasztott bemeneti csatorna nem létezik.", @"The chosen input channel does not exist.");
    _ctx->outPairs = 0;
    if (outStacked) {
        // Multi-Output Device: every member plays the same signal on its first pair.
        for (int i = 0; i < (int)outMembers.count && _ctx->outPairs < FC_MAX_PAIRS; i++) {
            if (!outs[i]) continue;
            int base = fc_offset(outs, n, i);
            _ctx->outL[_ctx->outPairs] = base;
            _ctx->outR[_ctx->outPairs++] = outs[i] > 1 ? base + 1 : base;
        }
    } else {
        _ctx->outL[0] = mapChannel(outMembers, outsP, outLeft);
        _ctx->outR[0] = outRight >= 0 ? mapChannel(outMembers, outsP, outRight) : -1;
        _ctx->outPairs = (_ctx->outL[0] < 0 || (outRight >= 0 && _ctx->outR[0] < 0)) ? 0 : 1;
    }
    if (!_ctx->outPairs) return Both(@"A kiválasztott kimeneti csatorna nem létezik.", @"The chosen output channel does not exist.");

    // 3. One sample rate for every member. The input leads: units like the FM3 run at 48 kHz only.
    double candidates[] = {NominalRate(inDev), NominalRate(outDev), 48000, 44100, 96000, 88200, 192000, 176400};
    double rate = 0;
    for (int c = 0; c < 8 && !rate; c++) {
        BOOL ok = candidates[c] > 0;
        for (int i = 0; i < n && ok; i++) ok = SupportsRate(ids[i], candidates[c]);
        if (ok) rate = candidates[c];
    }
    if (!rate) return Both(@"A két eszköznek nincs közös mintavételi frekvenciája.", @"The two devices share no sample rate.");
    for (int i = 0; i < n; i++)
        if (!SetRate(ids[i], rate)) {
            NSString *name = GetString(ids[i], kAudioObjectPropertyName) ?: all[i];
            return Both([NSString stringWithFormat:@"%@: nem állítható %.1f kHz-re. Lehet, hogy egy másik program foglalja.", name, rate / 1000],
                        [NSString stringWithFormat:@"%@: cannot be set to %.1f kHz. Another app may be using it.", name, rate / 1000]);
        }

    // 4. One device is used directly; several are joined in a private aggregate.
    if (n == 1) {
        _device = ids[0];
    } else {
        NSMutableArray *subs = [NSMutableArray array];
        for (int i = 0; i < n; i++)
            [subs addObject:@{
                @kAudioSubDeviceUIDKey : all[i],
                @kAudioSubDeviceDriftCompensationKey : @(i == 0 ? 0 : 1),
                @kAudioSubDeviceDriftCompensationQualityKey : @(kAudioSubDeviceDriftCompensationHighQuality),
            }];
        NSDictionary *desc = @{
            @kAudioAggregateDeviceNameKey : @"Finalcat Router",
            @kAudioAggregateDeviceUIDKey : [NSString stringWithFormat:@"%@.%@", kAggregatePrefix, NSUUID.UUID.UUIDString],
            @kAudioAggregateDeviceSubDeviceListKey : subs,
            @kAudioAggregateDeviceMainSubDeviceKey : all[0],
            @kAudioAggregateDeviceIsPrivateKey : @1,
            @kAudioAggregateDeviceIsStackedKey : @0,
        };
        OSStatus err = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)desc, &_aggregate);
        if (err != noErr || !_aggregate) {
            _aggregate = 0;
            return Both([NSString stringWithFormat:@"A két eszköz összekapcsolása nem sikerült (%@).", StatusText(err)],
                        [NSString stringWithFormat:@"The two devices could not be joined (%@).", StatusText(err)]);
        }
        _device = _aggregate;
        // Its streams appear asynchronously.
        int needIn = fc_offset(ins, n, n), needOut = fc_offset(outs, n, n);
        BOOL ready = NO;
        for (int i = 0; i < 120 && !ready; i++) {
            ready = ChannelCount(_device, kAudioObjectPropertyScopeInput) == needIn
                 && ChannelCount(_device, kAudioObjectPropertyScopeOutput) == needOut;
            if (!ready) usleep(25000);
        }
        if (!ready) return Both(@"Az összekapcsolt eszköz nem állt készen időben. Húzd ki és dugd vissza az USB-t.",
                                @"The combined device was not ready in time. Unplug the USB cable and plug it back in.");
        SetRate(_device, rate);
    }
    _sampleRate = NominalRate(_device) ?: rate;
    _bufferFrames = SetBufferFrames(_device, bufferFrames);

    // 5. Plug-in.
    if (unit) {
        NSString *problem = [self prepareUnit:unit];
        if (problem) return problem;
    }

    // 6. Go.
    OSStatus err = AudioDeviceCreateIOProcID(_device, IOProc, _ctx, &_proc);
    if (err != noErr || !_proc) return CannotStart(err);
    [self disableUnusedInputs];
    [self addListeners];

    _ctx->curIn = atomic_load(&_ctx->inGain);
    _ctx->curOut = 0;   // fades in over the first block
    _ctx->sampleTime = 0;
    atomic_store(&_ctx->fadeOut, false);
    if (!fc_metro_prepare(&_ctx->metro, _sampleRate)) return Both(@"Kevés a memória.", @"Not enough memory.");
    // Same rate: a restart keeps the integrated reading going.
    if (_ctx->meter.rate != _sampleRate) fc_meter_init(&_ctx->meter, _sampleRate);
    atomic_store(&_ctx->overloads, 0);
    atomic_store(&_ctx->pluginErrors, 0);
    err = AudioDeviceStart(_device, _proc);
    if (err != noErr) return CannotStart(err);

    double latencyFrames = DeviceLatency(_device, kAudioObjectPropertyScopeInput)
                         + DeviceLatency(_device, kAudioObjectPropertyScopeOutput) + 2.0 * _bufferFrames;
    _latencyMs = 1000.0 * (latencyFrames / _sampleRate + (unit ? unit.latency : 0));
    return nil;
}

- (NSString *)prepareUnit:(AUAudioUnit *)unit {
    if (unit.renderResourcesAllocated) [unit deallocateRenderResources];
    if (unit.inputBusses.count == 0 || unit.outputBusses.count == 0) return Both(@"A plugin nem audio effekt.", @"The plug-in is not an audio effect.");
    unit.maximumFramesToRender = FC_MAX_FRAMES;
    const UInt32 layouts[3][2] = {{2, 2}, {1, 2}, {1, 1}};
    NSError *last = nil;
    for (int i = 0; i < 3; i++) {
        AVAudioFormat *in = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:_sampleRate channels:layouts[i][0]];
        AVAudioFormat *out = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:_sampleRate channels:layouts[i][1]];
        if (![unit.inputBusses[0] setFormat:in error:&last]) continue;
        if (![unit.outputBusses[0] setFormat:out error:&last]) continue;
        unit.inputBusses[0].enabled = YES;
        unit.outputBusses[0].enabled = YES;
        if (![unit allocateRenderResourcesAndReturnError:&last]) continue;
        _unit = unit;
        _render = unit.renderBlock;
        _ctx->auIn = layouts[i][0];
        _ctx->auOut = layouts[i][1];
        _ctx->pull = _pull;
        _ctx->render = _render;
        return nil;
    }
    return Both([NSString stringWithFormat:@"A plugin nem indítható: %@", last.localizedDescription ?: @"ismeretlen hiba"],
                [NSString stringWithFormat:@"The plug-in could not be started: %@", last.localizedDescription ?: @"unknown error"]);
}

/// Leaves unused input streams off, so e.g. a headset used only as output keeps its microphone closed.
- (void)disableUnusedInputs {
    NSData *streams = GetData(_device, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput);
    UInt32 count = (UInt32)(streams.length / sizeof(AudioStreamID));
    NSData *config = GetData(_device, kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput);
    const AudioBufferList *abl = config.bytes;
    if (count < 2 || !abl || abl->mNumberBuffers != count) return;

    size_t size = offsetof(AudioHardwareIOProcStreamUsage, mStreamIsOn) + count * sizeof(UInt32);
    AudioHardwareIOProcStreamUsage *usage = calloc(1, size);
    usage->mIOProc = (void *)_proc;
    usage->mNumberStreams = count;
    int first = 0;
    for (UInt32 i = 0; i < count; i++) {
        int end = first + (int)abl->mBuffers[i].mNumberChannels;
        usage->mStreamIsOn[i] = (_ctx->inL >= first && _ctx->inL < end) || (_ctx->inR >= first && _ctx->inR < end);
        first = end;
    }
    AudioObjectPropertyAddress a = Addr(kAudioDevicePropertyIOProcStreamUsage, kAudioObjectPropertyScopeInput);
    AudioObjectSetPropertyData(_device, &a, 0, NULL, (UInt32)size, usage);
    free(usage);
}

- (void)addListeners {
    __weak FCEngine *weak = self;
    double expected = _sampleRate;
    AudioDeviceID dev = _device;
    _overloadListener = ^(UInt32 n, const AudioObjectPropertyAddress *x) {
        FCEngine *me = weak;
        if (me) atomic_fetch_add(&me->_ctx->overloads, 1);
    };
    _rateListener = ^(UInt32 n, const AudioObjectPropertyAddress *x) {
        double now = NominalRate(dev);
        if (now > 0 && fabs(now - expected) > 0.5) {
            void (^changed)(void) = weak.formatChanged;
            if (changed) changed();
        }
    };
    AudioObjectPropertyAddress o = Addr(kAudioDeviceProcessorOverload, kAudioObjectPropertyScopeGlobal);
    AudioObjectAddPropertyListenerBlock(_device, &o, _listenerQueue, _overloadListener);
    AudioObjectPropertyAddress r = Addr(kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal);
    AudioObjectAddPropertyListenerBlock(_device, &r, _listenerQueue, _rateListener);
}

- (void)stop {
    if (_overloadListener) {
        AudioObjectPropertyAddress o = Addr(kAudioDeviceProcessorOverload, kAudioObjectPropertyScopeGlobal);
        AudioObjectRemovePropertyListenerBlock(_device, &o, _listenerQueue, _overloadListener);
        AudioObjectPropertyAddress r = Addr(kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal);
        AudioObjectRemovePropertyListenerBlock(_device, &r, _listenerQueue, _rateListener);
        _overloadListener = nil;
        _rateListener = nil;
    }
    if (_proc) {
        atomic_store(&_ctx->fadeOut, true);
        usleep((useconds_t)(1e6 * 2.5 * _bufferFrames / MAX(_sampleRate, 8000)) + 2000);
        AudioDeviceStop(_device, _proc);
        AudioDeviceDestroyIOProcID(_device, _proc);
        _proc = NULL;
        for (int i = 0; i < 200 && atomic_load(&_ctx->busy); i++) usleep(1000);
    }
    _ctx->render = nil;
    _render = nil;
    if (_unit.renderResourcesAllocated) [_unit deallocateRenderResources];
    _unit = nil;
    if (_aggregate) {
        AudioHardwareDestroyAggregateDevice(_aggregate);
        _aggregate = 0;
    }
    _device = 0;
}

- (void)setInputGain:(float)g { atomic_store_explicit(&_ctx->inGain, g, memory_order_relaxed); }
- (void)setOutputGain:(float)g { atomic_store_explicit(&_ctx->outGain, g, memory_order_relaxed); }
- (void)setMuted:(BOOL)m { atomic_store_explicit(&_ctx->muted, m, memory_order_relaxed); }
- (void)setBypass:(BOOL)b { atomic_store_explicit(&_ctx->bypass, b, memory_order_relaxed); }
- (void)takePeaks:(float *)four {
    for (int i = 0; i < 4; i++) four[i] = atomic_exchange_explicit(&_ctx->peaks[i], 0, memory_order_relaxed);
}
- (FCReadings)readings {
    FCReadings r;
    fc_meter_read(&_ctx->meter, &r);
    return r;
}
- (void)resetMeter:(uint32_t)what { fc_meter_reset(&_ctx->meter, what); }
- (void)setMeterInput:(BOOL)input {
    atomic_store_explicit(&_ctx->meterInput, input, memory_order_relaxed);
    [self resetMeter:FC_RESET_LOUDNESS | FC_RESET_LRA | FC_RESET_PEAKS];
}
- (void)setMetronomeRunning:(BOOL)running { atomic_store_explicit(&_ctx->metro.running, running, memory_order_relaxed); }
- (void)setMetronomeBPM:(float)bpm beats:(uint32_t)beats unit:(uint32_t)unit subdivision:(uint32_t)subdivision
                  sound:(uint32_t)sound polyphonic:(BOOL)polyphonic gain:(float)gain {
    FCMetro *m = &_ctx->metro;
    atomic_store_explicit(&m->bpm, bpm, memory_order_relaxed);
    atomic_store_explicit(&m->beats, beats, memory_order_relaxed);
    atomic_store_explicit(&m->unit, unit, memory_order_relaxed);
    atomic_store_explicit(&m->subdivision, subdivision, memory_order_relaxed);
    atomic_store_explicit(&m->sound, sound, memory_order_relaxed);
    atomic_store_explicit(&m->polyphonic, polyphonic, memory_order_relaxed);
    atomic_store_explicit(&m->gain, gain, memory_order_relaxed);
}
- (NSInteger)metronomeBeat { return atomic_load_explicit(&_ctx->metro.beat, memory_order_relaxed); }
- (uint32_t)overloads { return atomic_load(&_ctx->overloads); }
- (uint32_t)pluginErrors { return atomic_load(&_ctx->pluginErrors); }

@end
