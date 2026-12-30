// ScreenCaptureKit system sound capture (same permission as the picture, no driver), CoreAudio playback and mute.
// Compiled with ARC.
#include "audio_device.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreMedia/CoreMedia.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include "logger.h"

namespace openremote {
namespace {

struct CaptureBox {
    std::mutex mtx;
    AudioCapturer::Sink sink; // empty once stopped
    std::atomic<AudioDeviceState> state{AudioDeviceState::Starting};
    SCStream* stream = nil;   // guarded by mtx
    id output = nil;          // the stream does not retain it; guarded by mtx
    std::vector<float> pcm;
};

} // namespace
} // namespace openremote

API_AVAILABLE(macos(13.0))
@interface ORAudioOutput : NSObject <SCStreamOutput, SCStreamDelegate>
- (instancetype)initWithBox:(std::shared_ptr<openremote::CaptureBox>)box;
@end

@implementation ORAudioOutput {
    std::shared_ptr<openremote::CaptureBox> _box;
}

- (instancetype)initWithBox:(std::shared_ptr<openremote::CaptureBox>)box {
    if ((self = [super init])) _box = std::move(box);
    return self;
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    (void)stream;
    openremote::Logf("Audio", "Sound capture stopped: %s", error.localizedDescription.UTF8String ?: "");
    _box->state.store(openremote::AudioDeviceState::Failed);
}

- (void)stream:(SCStream*)stream
didOutputSampleBuffer:(CMSampleBufferRef)sample
        ofType:(SCStreamOutputType)type
{
    (void)stream;
    if (type != SCStreamOutputTypeAudio || !sample || !CMSampleBufferDataIsReady(sample)) return;
    const AudioStreamBasicDescription* f =
        CMAudioFormatDescriptionGetStreamBasicDescription(CMSampleBufferGetFormatDescription(sample));
    const size_t frames = static_cast<size_t>(CMSampleBufferGetNumSamples(sample));
    if (!f || frames == 0 || !(f->mFormatFlags & kAudioFormatFlagIsFloat) || f->mBitsPerChannel != 32 ||
        static_cast<int>(f->mSampleRate) != openremote::kAudioRate) return;

    struct { AudioBufferList list; AudioBuffer more[7]; } buffers;
    CMBlockBufferRef block = nullptr;
    if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sample, nullptr, &buffers.list, sizeof(buffers), nullptr,
            nullptr, kCMSampleBufferFlag_AudioBufferList_Assure16ByteAlignment, &block) != noErr) return;

    std::lock_guard<std::mutex> lk(_box->mtx);
    if (_box->sink && buffers.list.mNumberBuffers > 0) {
        auto& pcm = _box->pcm;
        pcm.resize(frames * 2);
        const AudioBuffer* b = buffers.list.mBuffers;
        const bool planar = (f->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;
        const UInt32 nb = buffers.list.mNumberBuffers;
        for (int c = 0; c < 2; ++c) {
            const UInt32 step = planar ? 1 : f->mChannelsPerFrame;
            const UInt32 ch = std::min<UInt32>(c, f->mChannelsPerFrame - 1);
            const AudioBuffer& src = planar ? b[std::min<UInt32>(ch, nb - 1)] : b[0];
            const auto* p = static_cast<const float*>(src.mData) + (planar ? 0 : ch);
            const size_t n = p ? std::min<size_t>(frames, src.mDataByteSize / sizeof(float) / step) : 0;
            for (size_t i = 0; i < frames; ++i) pcm[i * 2 + c] = i < n ? p[i * step] : 0.0f;
        }
        _box->sink(pcm.data(), frames);
    }
    if (block) CFRelease(block);
}
@end

namespace openremote {
namespace {

class API_AVAILABLE(macos(13.0)) SckCapturer : public AudioCapturer {
public:
    ~SckCapturer() override { Stop(); }

    bool Start(Sink sink) override {
        Stop();
        auto box = std::make_shared<CaptureBox>();
        box->sink = std::move(sink);
        box_ = box;
        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError* error) {
            if (!content || content.displays.count == 0) {
                Logf("Audio", "No display to attach the sound capture to: %s", error.localizedDescription.UTF8String ?: "");
                box->state.store(AudioDeviceState::Failed);
                return;
            }
            SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:content.displays.firstObject
                                                              excludingWindows:@[]];
            SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
            cfg.capturesAudio = YES;
            cfg.excludesCurrentProcessAudio = YES;
            cfg.sampleRate = kAudioRate;
            cfg.channelCount = 2;
            cfg.width = 2; // a picture cannot be switched off; the real one has its own stream
            cfg.height = 2;
            cfg.minimumFrameInterval = CMTimeMake(1, 1);
            cfg.showsCursor = NO;
            ORAudioOutput* out = [[ORAudioOutput alloc] initWithBox:box];
            SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:out];
            dispatch_queue_t q = dispatch_queue_create("com.openremote.audio", DISPATCH_QUEUE_SERIAL);
            NSError* err = nil;
            if (![stream addStreamOutput:out type:SCStreamOutputTypeAudio sampleHandlerQueue:q error:&err] ||
                ![stream addStreamOutput:out type:SCStreamOutputTypeScreen sampleHandlerQueue:q error:&err]) {
                Logf("Audio", "Sound capture setup failed: %s", err.localizedDescription.UTF8String ?: "");
                box->state.store(AudioDeviceState::Failed);
                return;
            }
            {
                std::lock_guard<std::mutex> lk(box->mtx);
                if (!box->sink) return; // stopped meanwhile
                box->stream = stream;
                box->output = out;
            }
            [stream startCaptureWithCompletionHandler:^(NSError* start_err) {
                if (start_err) {
                    Logf("Audio", "Sound capture failed: %s", start_err.localizedDescription.UTF8String ?: "");
                    box->state.store(AudioDeviceState::Failed);
                    return;
                }
                bool stopped = false;
                {
                    std::lock_guard<std::mutex> lk(box->mtx);
                    stopped = !box->sink;
                }
                if (stopped) [stream stopCaptureWithCompletionHandler:nil];
                else box->state.store(AudioDeviceState::Running);
            }];
        }];
        return true;
    }

    void Stop() override {
        if (!box_) return;
        SCStream* stream = nil;
        id output = nil;
        {
            std::lock_guard<std::mutex> lk(box_->mtx);
            box_->sink = nullptr;
            stream = box_->stream;
            output = box_->output;
            box_->stream = nil; // breaks the cycle box -> output -> box
            box_->output = nil;
        }
        if (stream) {
            [stream stopCaptureWithCompletionHandler:^(NSError*) {
                (void)stream; // both stay alive until the stream has really stopped
                (void)output;
            }];
        }
        box_.reset();
    }

    AudioDeviceState State() const override { return box_ ? box_->state.load() : AudioDeviceState::Failed; }

private:
    std::shared_ptr<CaptureBox> box_;
};

class CoreAudioPlayer : public AudioPlayer {
public:
    ~CoreAudioPlayer() override { Stop(); }
    bool Start(Source source) override {
        Stop();
        source_ = std::move(source);
        AudioComponentDescription d{kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
        AudioComponent comp = AudioComponentFindNext(nullptr, &d);
        if (!comp || AudioComponentInstanceNew(comp, &unit_) != noErr) { unit_ = nullptr; return false; }
        AudioStreamBasicDescription f{};
        f.mSampleRate = kAudioRate;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        f.mBytesPerPacket = f.mBytesPerFrame = 8;
        f.mFramesPerPacket = 1;
        f.mChannelsPerFrame = 2;
        f.mBitsPerChannel = 32;
        AURenderCallbackStruct cb{&CoreAudioPlayer::Render, this};
        if (AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof(f)) != noErr ||
            AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb)) != noErr ||
            AudioUnitInitialize(unit_) != noErr || AudioOutputUnitStart(unit_) != noErr) {
            Stop();
            return false;
        }
        return true;
    }
    void Stop() override {
        if (!unit_) return;
        AudioOutputUnitStop(unit_);
        AudioUnitUninitialize(unit_);
        AudioComponentInstanceDispose(unit_);
        unit_ = nullptr;
    }
    // This unit follows the default output device by itself
    AudioDeviceState State() const override { return unit_ ? AudioDeviceState::Running : AudioDeviceState::Failed; }

private:
    static OSStatus Render(void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames,
                           AudioBufferList* data) {
        static_cast<CoreAudioPlayer*>(self)->source_(static_cast<float*>(data->mBuffers[0].mData), frames);
        return noErr;
    }
    Source source_;
    AudioUnit unit_ = nullptr;
};

class CoreAudioMuter : public SpeakerMuter {
public:
    ~CoreAudioMuter() override { Restore(); }
    bool Mute() override {
        AudioObjectPropertyAddress a{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
                                     kAudioObjectPropertyElementMain};
        AudioObjectID dev = kAudioObjectUnknown;
        UInt32 size = sizeof(dev);
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, &dev) != noErr ||
            dev == kAudioObjectUnknown) return false;
        if (dev == dev_) return true; // unmuting by hand during the session is respected
        Restore();
        // A mute switch if the device has one, otherwise its volume controls
        UInt32 on = 1, was = 0;
        size = sizeof(was);
        AudioObjectPropertyAddress m = Address(kAudioDevicePropertyMute, 0);
        if (Settable(dev, m) && AudioObjectGetPropertyData(dev, &m, 0, nullptr, &size, &was) == noErr) {
            if (!was) {
                if (AudioObjectSetPropertyData(dev, &m, 0, nullptr, sizeof(on), &on) != noErr) return false;
                unmute_ = true;
            }
            dev_ = dev;
            return true;
        }
        for (UInt32 ch = 0; ch <= 2; ++ch) {
            AudioObjectPropertyAddress v = Address(kAudioDevicePropertyVolumeScalar, ch);
            Float32 old = 0, zero = 0;
            size = sizeof(old);
            if (Settable(dev, v) && AudioObjectGetPropertyData(dev, &v, 0, nullptr, &size, &old) == noErr &&
                AudioObjectSetPropertyData(dev, &v, 0, nullptr, sizeof(zero), &zero) == noErr) {
                volumes_.push_back({ch, old});
            }
        }
        if (volumes_.empty()) return false;
        dev_ = dev;
        return true;
    }
    void Restore() override {
        if (dev_ == kAudioObjectUnknown) return;
        if (unmute_) {
            UInt32 off = 0;
            AudioObjectPropertyAddress m = Address(kAudioDevicePropertyMute, 0);
            AudioObjectSetPropertyData(dev_, &m, 0, nullptr, sizeof(off), &off);
        }
        for (const auto& v : volumes_) {
            AudioObjectPropertyAddress a = Address(kAudioDevicePropertyVolumeScalar, v.channel);
            Float32 now = 0;
            UInt32 size = sizeof(now);
            if (AudioObjectGetPropertyData(dev_, &a, 0, nullptr, &size, &now) == noErr && now < 0.001f) {
                AudioObjectSetPropertyData(dev_, &a, 0, nullptr, sizeof(v.value), &v.value);
            }
        }
        dev_ = kAudioObjectUnknown;
        unmute_ = false;
        volumes_.clear();
    }

private:
    struct Volume { UInt32 channel; Float32 value; };
    static AudioObjectPropertyAddress Address(AudioObjectPropertySelector s, UInt32 channel) {
        return {s, kAudioDevicePropertyScopeOutput, channel};
    }
    static bool Settable(AudioObjectID dev, const AudioObjectPropertyAddress& a) {
        Boolean ok = false;
        return AudioObjectHasProperty(dev, &a) && AudioObjectIsPropertySettable(dev, &a, &ok) == noErr && ok;
    }
    AudioObjectID dev_ = kAudioObjectUnknown;
    bool unmute_ = false;
    std::vector<Volume> volumes_;
};

} // namespace

bool AudioCaptureSupported() {
    if (@available(macOS 13.0, *)) return true;
    return false;
}
std::unique_ptr<AudioCapturer> CreateAudioCapturer() {
    if (@available(macOS 13.0, *)) return std::make_unique<SckCapturer>();
    return nullptr;
}
std::unique_ptr<AudioPlayer> CreateAudioPlayer() { return std::make_unique<CoreAudioPlayer>(); }
std::unique_ptr<SpeakerMuter> CreateSpeakerMuter() { return std::make_unique<CoreAudioMuter>(); }

} // namespace openremote
