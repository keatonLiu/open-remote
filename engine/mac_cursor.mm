#include "mac_cursor.h"
#include "protocol.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>

#include <cstring>
#include <vector>

namespace openremote {

namespace {

uint64_t HashCursorBytes(NSCursor* cur) {
    if (!cur) return 0;
    NSImage* img = [cur image];
    if (!img) return 0;
    NSData* tiff = [img TIFFRepresentation];
    if (!tiff || tiff.length == 0) return 0;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(tiff.bytes);
    size_t n = tiff.length;
    uint64_t h = 14695981039346656037ULL;
    // Stride-sample large TIFFs so hashing is <0.02ms
    size_t step = (n > 4096) ? (n / 1024) : 1;
    for (size_t i = 0; i < n; i += step) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    NSPoint hs = [cur hotSpot];
    uint64_t hsk = (static_cast<uint64_t>(static_cast<int>(hs.x)) << 16) ^
                   static_cast<uint64_t>(static_cast<int>(hs.y));
    return h ^ hsk ^ static_cast<uint64_t>(n);
}

struct CursorSig {
    uint64_t hash;
    uint8_t code;
};

const std::vector<CursorSig>& StandardSignatures() {
    static std::vector<CursorSig> sigs = []() {
        std::vector<CursorSig> v;
        @autoreleasepool {
            auto add = [&](NSCursor* c, uint8_t code) {
                uint64_t h = HashCursorBytes(c);
                if (h != 0) v.push_back({h, code});
            };
            add([NSCursor arrowCursor],               CURSOR_ARROW);
            add([NSCursor IBeamCursor],               CURSOR_IBEAM);
            add([NSCursor pointingHandCursor],        CURSOR_HAND);
            add([NSCursor crosshairCursor],           CURSOR_CROSS);
            add([NSCursor resizeLeftRightCursor],     CURSOR_SIZE_HOR);
            add([NSCursor resizeLeftCursor],          CURSOR_SIZE_HOR);
            add([NSCursor resizeRightCursor],         CURSOR_SIZE_HOR);
            add([NSCursor resizeUpDownCursor],        CURSOR_SIZE_VER);
            add([NSCursor resizeUpCursor],            CURSOR_SIZE_VER);
            add([NSCursor resizeDownCursor],          CURSOR_SIZE_VER);
            add([NSCursor operationNotAllowedCursor], CURSOR_FORBIDDEN);
            add([NSCursor openHandCursor],            CURSOR_SIZE_ALL);
            add([NSCursor closedHandCursor],          CURSOR_SIZE_ALL);
        }
        return v;
    }();
    return sigs;
}

} // namespace

bool QueryMacCursorShape(uint8_t& out_visible, uint8_t& out_shape) {
    @autoreleasepool {
        out_visible = 1;
        out_shape = CURSOR_ARROW;

        NSCursor* sys = [NSCursor currentSystemCursor];
        if (!sys) return true;

        uint64_t h = HashCursorBytes(sys);
        if (h == 0) return true;

        // Fast cache hit for unchanged cursor hash
        static thread_local uint64_t last_hash = 0;
        static thread_local uint8_t last_code = CURSOR_ARROW;
        if (h == last_hash) {
            out_shape = last_code;
            return true;
        }

        uint8_t matched = CURSOR_ARROW;
        for (const auto& s : StandardSignatures()) {
            if (s.hash == h) {
                matched = s.code;
                break;
            }
        }
        last_hash = h;
        last_code = matched;
        out_shape = matched;
        return true;
    }
}

} // namespace openremote
