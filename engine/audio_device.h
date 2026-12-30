#pragma once

#include <cstddef>
#include <functional>
#include <memory>

namespace openremote {

// All audio is 48 kHz, stereo, interleaved float.
constexpr int kAudioRate = 48000;

enum class AudioDeviceState { Starting, Running, Failed };

// Everything this computer plays
class AudioCapturer {
public:
    using Sink = std::function<void(const float* pcm, size_t frames)>;
    virtual ~AudioCapturer() = default;
    virtual bool Start(Sink sink) = 0; // may finish starting in the background, see State()
    virtual void Stop() = 0;           // no sink call after it returns
    virtual AudioDeviceState State() const = 0; // Failed: stop, then start again later
};

// The default output device
class AudioPlayer {
public:
    using Source = std::function<void(float* pcm, size_t frames)>; // called on the real-time audio thread
    virtual ~AudioPlayer() = default;
    virtual bool Start(Source source) = 0;
    virtual void Stop() = 0;
    virtual AudioDeviceState State() const = 0;
};

// Silences the speakers without affecting what AudioCapturer hears
class SpeakerMuter {
public:
    virtual ~SpeakerMuter() = default;
    virtual bool Mute() = 0;     // also call it periodically: follows a changed default device
    virtual void Restore() = 0;  // as it was before, unless the user already changed it
};

bool AudioCaptureSupported();
std::unique_ptr<AudioCapturer> CreateAudioCapturer();
std::unique_ptr<AudioPlayer> CreateAudioPlayer();
std::unique_ptr<SpeakerMuter> CreateSpeakerMuter();

} // namespace openremote
