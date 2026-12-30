#pragma once
// Windows shows the lock screen, the sign-in screen and UAC prompts on a desktop of their own that normal programs can
// neither see nor control. The optional system service (service/) runs an agent as SYSTEM in the user's session; the
// app forwards its input there and takes the picture from it while such a desktop is showing.

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include "dxgi_capturer.h"
#include "protocol.h"

namespace openremote {

constexpr uint32_t kSecureProtocol = 1; // app and service must agree; raise it whenever anything below changes
constexpr wchar_t kSecureServiceName[] = L"OpenRemoteService";
constexpr wchar_t kSecureRegKey[] = L"SOFTWARE\\OpenRemote\\Service";

std::wstring SecurePipeName(DWORD session);

enum SecureMsgType : uint32_t {
    SEC_HELLO = 1,   // app -> agent, first
    SEC_WELCOME,     // agent -> app, once; after that only the app sends
    SEC_PING,
    SEC_INPUT,
    SEC_RELEASE_ALL,
    SEC_FOCUS_DISPLAY,
    SEC_DISPLAY      // which display to capture
};

#pragma pack(push, 1)
struct SecureMsg {
    uint32_t type = 0;
    uint32_t protocol = kSecureProtocol;
    InputEventPayload input{};
    int32_t left = 0, top = 0;
    uint32_t width = 0, height = 0;
    uint32_t display_id = 0;
    uint64_t section = 0;     // SEC_WELCOME: handles that are valid in the app
    uint64_t frame_event = 0;
    uint64_t section_size = 0;
};
#pragma pack(pop)

constexpr uint32_t kSecureSlots = 3;
struct SecureShared { // start of the section, read-only for the app; the picture slots follow at kSecureHeader
    std::atomic<uint32_t> secure;   // such a desktop is showing right now
    std::atomic<uint32_t> seq;      // pictures so far, the newest is in slot seq % kSecureSlots
    uint64_t slot_size;
    struct { uint32_t width, height; } slot[kSecureSlots];
};
constexpr size_t kSecureHeader = 4096;

// The app's end. One per process, active during a session as host.
class SecureDesktopLink {
public:
    static SecureDesktopLink& Instance();

    void Start();
    void Stop();
    bool Connected() const { return connected_.load(); }
    bool Secure() const { return connected_.load() && secure_view_.load(); }

    // Both return false if the agent is not there: then do it yourself
    bool Input(const InputEventPayload& ev, const DisplayRect& display) { return SendFor(SEC_INPUT, &ev, display); }
    bool Send(SecureMsgType type, const DisplayRect& display = {}) { return SendFor(type, nullptr, display); }

    // Only while Secure(). False: nothing new within the time (or not secure any more).
    bool Capture(CapturedFrame& out, int timeout_ms, bool force, const DisplayRect& display);

private:
    bool Connect();
    void Disconnect();
    bool SendFor(SecureMsgType type, const InputEventPayload* ev, const DisplayRect& display);

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> secure_view_{false};
    std::mutex pipe_mtx_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    std::mutex view_mtx_;
    HANDLE section_ = nullptr;
    HANDLE frame_event_ = nullptr;
    const uint8_t* view_ = nullptr;
    size_t view_size_ = 0;
    uint32_t last_seq_ = 0;
    uint32_t asked_display_ = 0;
};

enum class SecureServiceState { NotInstalled, Stopped, Running, OtherVersion, OtherPath };
SecureServiceState QuerySecureService(); // OtherPath: installed for an OpenRemote.exe in another folder

} // namespace openremote
