#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>
#import "fc_meter.h"
#import "fc_metro.h"

NS_ASSUME_NONNULL_BEGIN

@interface FCDevice : NSObject
@property(nonatomic, readonly) AudioDeviceID deviceID;
@property(nonatomic, readonly) NSString *uid;
@property(nonatomic, readonly) NSString *name;
@property(nonatomic, readonly) NSInteger inputs;
@property(nonatomic, readonly) NSInteger outputs;
@property(nonatomic, readonly) double sampleRate;
@property(nonatomic, readonly) BOOL builtIn;
@end

/// Routes one device's input to another device's output inside a single CoreAudio IO cycle.
///
/// Two different devices are joined in a private aggregate device, so CoreAudio itself corrects the
/// drift between their clocks and no extra ring buffer adds latency.
///
/// `start` and `stop` block for up to a few seconds: call them on one serial background queue.
@interface FCEngine : NSObject

+ (NSArray<FCDevice *> *)devices;
/// The block runs on `queue` whenever devices come or go.
+ (void)observeDevicesOnQueue:(dispatch_queue_t)queue handler:(void (^)(void))handler;

/// Error texts hold the Hungarian and the English message, separated by U+001F.
/// Channel numbers count from 0 within the chosen device; right = -1 means mono.
- (BOOL)startWithInput:(NSString *)inputUID
                  left:(NSInteger)inLeft
                 right:(NSInteger)inRight
                output:(NSString *)outputUID
                  left:(NSInteger)outLeft
                 right:(NSInteger)outRight
          bufferFrames:(UInt32)bufferFrames
             audioUnit:(nullable AUAudioUnit *)audioUnit
                 error:(NSError **)error;
- (void)stop;

// Safe from any thread while running.
- (void)setInputGain:(float)linear;
- (void)setOutputGain:(float)linear;
- (void)setMuted:(BOOL)muted;
- (void)setBypass:(BOOL)bypass;
/// Peaks since the last call: input L, input R, output L, output R.
- (void)takePeaks:(float *)fourPeaks;
/// Loudness and peak readings of the output, or of the input when `setMeterInput:YES`.
- (FCReadings)readings;
/// FC_RESET_* bits.
- (void)resetMeter:(uint32_t)what;
- (void)setMeterInput:(BOOL)input;
/// Clicks are mixed in after the output gain and the meters.
- (void)setMetronomeRunning:(BOOL)running;
- (void)setMetronomeBPM:(float)bpm
                  beats:(uint32_t)beats
                   unit:(uint32_t)unit
            subdivision:(uint32_t)subdivision
                  sound:(uint32_t)sound
             polyphonic:(BOOL)polyphonic
                   gain:(float)gain;
/// The beat now sounding, from 0; -1 when stopped.
- (NSInteger)metronomeBeat;
- (uint32_t)overloads;
- (uint32_t)pluginErrors;

// Valid after a successful start.
@property(nonatomic, readonly) double sampleRate;
@property(nonatomic, readonly) UInt32 bufferFrames;
@property(nonatomic, readonly) double latencyMs;

/// Called on an arbitrary queue when another app changed the sample rate under us.
@property(nonatomic, copy, nullable) void (^formatChanged)(void);
@end

NS_ASSUME_NONNULL_END
