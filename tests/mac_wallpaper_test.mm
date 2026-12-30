// The picture of the desktop sent to the other side: a real one, not blank, and in the colors other systems expect
#import <AppKit/AppKit.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "mac_wallpaper.h"

int main() {
    @autoreleasepool {
        const std::vector<uint8_t> jpeg = openremote::CaptureMacDesktopWallpaperJpeg(2560, 1600, 1600 * 1024);
        if (jpeg.empty()) {
            printf("skipped, no desktop picture to be had here\n");
            return 0;
        }
        NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:[NSData dataWithBytes:jpeg.data() length:jpeg.size()]];
        double low = 1, high = 0;
        for (NSInteger y = 0; y < rep.pixelsHigh; y += 16)
            for (NSInteger x = 0; x < rep.pixelsWide; x += 16) {
                const double g = [rep colorAtX:x y:y].greenComponent;
                low = std::min(low, g);
                high = std::max(high, g);
            }
        const char* space = rep.colorSpace.localizedName.UTF8String;
        printf("%ldx%ld, %zu bytes, %s, green from %.2f to %.2f\n", (long)rep.pixelsWide, (long)rep.pixelsHigh, jpeg.size(), space ? space : "?", low, high);
        const bool ok = rep && high - low > 0.02 && space && strstr(space, "sRGB");
        printf(ok ? "ok\n" : "FAIL\n");
        return ok ? 0 : 1;
    }
}
