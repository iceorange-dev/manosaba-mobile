// The sound card under an audio output: CoreAudio's output unit on Apple systems, an AAudio stream on Android.
#include "hle_local.h"
enum { RATE = 48000 };

#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#include <TargetConditionals.h>
struct sound_device { AudioUnit unit; void (*fill)(void *context, void *out, uint32_t bytes); void *context; };

static OSStatus render(void *p, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *out) {
    (void)flags; (void)time; (void)bus; (void)frames;
    sound_device *d = p;
    d->fill(d->context, out->mBuffers[0].mData, out->mBuffers[0].mDataByteSize);
    return noErr;
}
static bool set_up(sound_device *d, int channels) {
    AudioComponentDescription wanted = {.componentType = kAudioUnitType_Output, .componentManufacturer = kAudioUnitManufacturer_Apple,
#if TARGET_OS_IPHONE
                                        .componentSubType = kAudioUnitSubType_RemoteIO};
#else
                                        .componentSubType = kAudioUnitSubType_DefaultOutput};
#endif
    AudioComponent component = AudioComponentFindNext(NULL, &wanted);
    if (!component || AudioComponentInstanceNew(component, &d->unit)) return false;
    UInt32 frame = 2 * (UInt32)channels;
    AudioStreamBasicDescription format = {.mSampleRate = RATE, .mFormatID = kAudioFormatLinearPCM, .mBitsPerChannel = 16, .mFramesPerPacket = 1,
                                          .mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked,
                                          .mChannelsPerFrame = (UInt32)channels, .mBytesPerPacket = frame, .mBytesPerFrame = frame};
    AURenderCallbackStruct callback = {render, d};
    return !AudioUnitSetProperty(d->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof format) &&
           !AudioUnitSetProperty(d->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof callback) &&
           !AudioUnitInitialize(d->unit);
}
sound_device *sound_device_open(int channels, void (*fill)(void *, void *, uint32_t), void *context) {
    sound_device *d = calloc(1, sizeof *d);
    d->fill = fill;
    d->context = context;
    if (set_up(d, channels)) return d;
    sound_device_close(d);
    return NULL;
}
bool sound_device_start(sound_device *d, bool stalled) { (void)stalled; return !AudioOutputUnitStart(d->unit); }
void sound_device_stop(sound_device *d) { AudioOutputUnitStop(d->unit); }
void sound_device_close(sound_device *d) {
    if (d->unit) AudioComponentInstanceDispose(d->unit);
    free(d);
}

#else
#include <aaudio/AAudio.h>
struct sound_device { AAudioStream *stream; int channels; bool legacy; void (*fill)(void *context, void *out, uint32_t bytes); void *context; };

static aaudio_data_callback_result_t render(AAudioStream *stream, void *p, void *out, int32_t frames) {
    (void)stream;
    sound_device *d = p;
    d->fill(d->context, out, (uint32_t)frames * 2 * (uint32_t)d->channels);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
static void close_stream(sound_device *d) {
    if (d->stream) AAudioStream_close(d->stream);
    d->stream = NULL;
}
static bool open_stream(sound_device *d) {
    AAudioStreamBuilder *b;
    if (AAudio_createStreamBuilder(&b)) return false;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, d->channels);
    AAudioStreamBuilder_setSampleRate(b, RATE);
    AAudioStreamBuilder_setPerformanceMode(b, d->legacy ? AAUDIO_PERFORMANCE_MODE_NONE : AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setDataCallback(b, render, d);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &d->stream);
    AAudioStreamBuilder_delete(b);
    if (r) { d->stream = NULL; LOG("[red] audio: AAudio opens no stream: %s", AAudio_convertResultToText(r)); return false; }
    AAudioStream_setBufferSizeInFrames(d->stream, 2 * AAudioStream_getFramesPerBurst(d->stream));
    return true;
}
sound_device *sound_device_open(int channels, void (*fill)(void *, void *, uint32_t), void *context) {
    sound_device *d = calloc(1, sizeof *d);
    *d = (sound_device){.channels = channels, .fill = fill, .context = context};
    if (open_stream(d)) return d;
    free(d);
    return NULL;
}
// A stream that lost its device (a headset unplugged) never starts again, and on some phones the low-latency path stalls where the other one plays:
// a new stream in both cases
bool sound_device_start(sound_device *d, bool stalled) {
    d->legacy |= stalled;
    if (stalled || !d->stream || AAudioStream_getState(d->stream) == AAUDIO_STREAM_STATE_DISCONNECTED) close_stream(d);
    return (d->stream || open_stream(d)) && !AAudioStream_requestStart(d->stream);
}
void sound_device_stop(sound_device *d) { if (d->stream) AAudioStream_requestStop(d->stream); }
void sound_device_close(sound_device *d) { close_stream(d); free(d); }
#endif
