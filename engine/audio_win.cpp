// WASAPI: loopback capture, playback and speaker mute on the default output device
#include "audio_device.h"

#include <windows.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <string>
#include <thread>
#include <vector>

namespace openremote {

namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

struct ComScope {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

WAVEFORMATEX FloatStereo() {
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    f.nChannels = 2;
    f.nSamplesPerSec = kAudioRate;
    f.wBitsPerSample = 32;
    f.nBlockAlign = 8;
    f.nAvgBytesPerSec = kAudioRate * 8;
    return f;
}

ComPtr<IMMDevice> DefaultOutput(std::wstring* id) {
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> dev;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) return nullptr;
    if (id) {
        LPWSTR s = nullptr;
        if (SUCCEEDED(dev->GetId(&s)) && s) {
            *id = s;
            CoTaskMemFree(s);
        }
    }
    return dev;
}

// Runs a WASAPI stream on its own thread and reports when the default device changed
class Stream {
public:
    ~Stream() { StopThread(); }

protected:
    virtual bool Open(IMMDevice* dev) = 0;
    virtual bool Step() = 0; // false: device lost
    virtual void Close() = 0;

    bool StartThread() {
        StopThread();
        quit_ = false;
        std::promise<bool> opened;
        auto result = opened.get_future();
        thread_ = std::thread([this, &opened] {
            ComScope com;
            std::wstring id;
            ComPtr<IMMDevice> dev = DefaultOutput(&id);
            const bool ok = dev && Open(dev.Get());
            state_ = ok ? AudioDeviceState::Running : AudioDeviceState::Failed;
            opened.set_value(ok);
            auto check = Clock::now();
            while (ok && !quit_) {
                if (!Step()) break;
                if (Clock::now() - check > std::chrono::seconds(1)) {
                    check = Clock::now();
                    std::wstring now_id;
                    if (!DefaultOutput(&now_id) || now_id != id) break;
                }
            }
            if (!quit_) state_ = AudioDeviceState::Failed;
            Close();
        });
        return result.get();
    }
    void StopThread() {
        quit_ = true;
        if (thread_.joinable()) thread_.join();
    }

    std::atomic<AudioDeviceState> state_{AudioDeviceState::Failed};

private:
    std::thread thread_;
    std::atomic<bool> quit_{false};
};

class WasapiCapturer : public AudioCapturer, private Stream {
public:
    ~WasapiCapturer() override { StopThread(); }
    bool Start(Sink sink) override { sink_ = std::move(sink); return StartThread(); }
    void Stop() override { StopThread(); }
    AudioDeviceState State() const override { return state_; }

private:
    bool Open(IMMDevice* dev) override {
        const WAVEFORMATEX f = FloatStereo();
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_)) ||
            FAILED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                2000000, 0, &f, nullptr)) ||
            FAILED(client_->GetService(IID_PPV_ARGS(&capture_))) || FAILED(client_->Start())) return false;
        last_ = Clock::now();
        return true;
    }
    bool Step() override {
        Sleep(8);
        UINT32 n = 0;
        for (;;) {
            if (FAILED(capture_->GetNextPacketSize(&n))) return false;
            if (n == 0) break;
            BYTE* data = nullptr;
            DWORD flags = 0;
            if (FAILED(capture_->GetBuffer(&data, &n, &flags, nullptr, nullptr))) return false;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                zeros_.assign(size_t(n) * 2, 0.0f);
                sink_(zeros_.data(), n);
            } else {
                sink_(reinterpret_cast<const float*>(data), n);
            }
            capture_->ReleaseBuffer(n);
            last_ = Clock::now();
        }
        // Loopback delivers nothing at all while no program plays; the stream needs to hear that as silence
        if (Clock::now() - last_ > std::chrono::milliseconds(60)) {
            last_ += std::chrono::milliseconds(20);
            zeros_.assign(960 * 2, 0.0f);
            sink_(zeros_.data(), 960);
        }
        return true;
    }
    void Close() override {
        if (client_) client_->Stop();
        capture_.Reset();
        client_.Reset();
    }

    Sink sink_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioCaptureClient> capture_;
    std::vector<float> zeros_;
    Clock::time_point last_;
};

class WasapiPlayer : public AudioPlayer, private Stream {
public:
    ~WasapiPlayer() override { StopThread(); }
    bool Start(Source source) override { source_ = std::move(source); return StartThread(); }
    void Stop() override { StopThread(); }
    AudioDeviceState State() const override { return state_; }

private:
    bool Open(IMMDevice* dev) override {
        const WAVEFORMATEX f = FloatStereo();
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event_ || FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_)) ||
            FAILED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                300000, 0, &f, nullptr)) ||
            FAILED(client_->SetEventHandle(event_)) || FAILED(client_->GetBufferSize(&size_)) ||
            FAILED(client_->GetService(IID_PPV_ARGS(&render_)))) return false;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        return Fill() && SUCCEEDED(client_->Start());
    }
    bool Fill() {
        UINT32 pad = 0;
        if (FAILED(client_->GetCurrentPadding(&pad))) return false;
        const UINT32 n = size_ - pad;
        if (n == 0) return true;
        BYTE* data = nullptr;
        if (FAILED(render_->GetBuffer(n, &data))) return false;
        source_(reinterpret_cast<float*>(data), n);
        return SUCCEEDED(render_->ReleaseBuffer(n, 0));
    }
    bool Step() override {
        WaitForSingleObject(event_, 100);
        return Fill();
    }
    void Close() override {
        if (client_) client_->Stop();
        render_.Reset();
        client_.Reset();
        if (event_) CloseHandle(event_);
        event_ = nullptr;
    }

    Source source_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> render_;
    HANDLE event_ = nullptr;
    UINT32 size_ = 0;
};

class WasapiMuter : public SpeakerMuter {
public:
    ~WasapiMuter() override { Restore(); }
    bool Mute() override {
        ComScope com;
        std::wstring id;
        ComPtr<IMMDevice> dev = DefaultOutput(&id);
        if (!dev) return false;
        if (id == id_) return true; // unmuting by hand during the session is respected
        Restore();
        ComPtr<IAudioEndpointVolume> vol;
        BOOL was = FALSE;
        if (FAILED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &vol)) ||
            FAILED(vol->GetMute(&was)) || (!was && FAILED(vol->SetMute(TRUE, nullptr)))) return false;
        id_ = id;
        changed_ = !was;
        return true;
    }
    void Restore() override {
        if (id_.empty()) return;
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioEndpointVolume> vol;
        if (changed_ && SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
            SUCCEEDED(en->GetDevice(id_.c_str(), &dev)) &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &vol))) {
            vol->SetMute(FALSE, nullptr);
        }
        id_.clear();
        changed_ = false;
    }

private:
    std::wstring id_;
    bool changed_ = false;
};

} // namespace

bool AudioCaptureSupported() { return true; }
std::unique_ptr<AudioCapturer> CreateAudioCapturer() { return std::make_unique<WasapiCapturer>(); }
std::unique_ptr<AudioPlayer> CreateAudioPlayer() { return std::make_unique<WasapiPlayer>(); }
std::unique_ptr<SpeakerMuter> CreateSpeakerMuter() { return std::make_unique<WasapiMuter>(); }

} // namespace openremote
