#pragma once

#include <cstdint>

namespace openremote {

// Manages an optional macOS extended virtual display via Apple's CGVirtualDisplay runtime API.
// Automatically destroyed when the session stops so no phantom display is ever left behind.
class MacVirtualDisplayController {
public:
    MacVirtualDisplayController();
    ~MacVirtualDisplayController();

    bool IsSupported() const;
    bool IsActive() const;
    uint32_t DisplayId() const;

    bool Create(uint16_t width = 1920, uint16_t height = 1080);
    void Destroy();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace openremote
