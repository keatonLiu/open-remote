#include "mac_wallpaper.h"
#include "logger.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace openremote {

std::vector<uint8_t> CaptureMacDesktopWallpaperJpeg(int max_w, int max_h) {
    std::vector<uint8_t> out;
    @autoreleasepool {
        NSScreen* screen = [NSScreen mainScreen];
        if (!screen && [NSScreen screens].count > 0) {
            screen = [NSScreen screens][0];
        }
        if (!screen) return out;

        NSURL* url = [[NSWorkspace sharedWorkspace] desktopImageURLForScreen:screen];
        NSImage* img = nil;
        if (url) {
            BOOL isDir = NO;
            if ([[NSFileManager defaultManager] fileExistsAtPath:url.path isDirectory:&isDir] && isDir) {
                NSArray<NSURL*>* files = [[NSFileManager defaultManager]
                    contentsOfDirectoryAtURL:url
                  includingPropertiesForKeys:nil
                                     options:NSDirectoryEnumerationSkipsHiddenFiles
                                       error:nil];
                for (NSURL* f in files) {
                    NSString* ext = f.pathExtension.lowercaseString;
                    if ([ext isEqualToString:@"jpg"] || [ext isEqualToString:@"jpeg"] ||
                        [ext isEqualToString:@"png"] || [ext isEqualToString:@"heic"] ||
                        [ext isEqualToString:@"tiff"]) {
                        url = f;
                        break;
                    }
                }
            }
            img = [[NSImage alloc] initWithContentsOfURL:url];
            if (url.path) {
                Logf("Wallpaper", "macOS desktopImageURL=%s loaded=%d",
                     url.path.UTF8String, (img && img.size.width > 0) ? 1 : 0);
            }
        }

        if (!img || img.size.width <= 0 || img.size.height <= 0) {
            Logf("Wallpaper", "Failed to load macOS desktop wallpaper image");
            return out;
        }

        double sw = img.size.width;
        double sh = img.size.height;
        double scale = std::min(1.0, std::min(static_cast<double>(max_w) / sw, static_cast<double>(max_h) / sh));
        int dw = std::max(64, static_cast<int>(std::round(sw * scale)));
        int dh = std::max(64, static_cast<int>(std::round(sh * scale)));

        NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:nil
                          pixelsWide:dw
                          pixelsHigh:dh
                       bitsPerSample:8
                     samplesPerPixel:4
                            hasAlpha:YES
                            isPlanar:NO
                      colorSpaceName:NSCalibratedRGBColorSpace
                         bytesPerRow:0
                        bitsPerPixel:0];
        if (!rep) return out;

        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext* ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        [NSGraphicsContext setCurrentContext:ctx];
        ctx.imageInterpolation = NSImageInterpolationHigh;
        [img drawInRect:NSMakeRect(0, 0, dw, dh) fromRect:NSZeroRect operation:NSCompositingOperationCopy fraction:1.0];
        [NSGraphicsContext restoreGraphicsState];

        NSData* jpg = [rep representationUsingType:NSBitmapImageFileTypeJPEG
                                        properties:@{NSImageCompressionFactor: @0.78}];
        if (jpg && jpg.length > 0 && jpg.length <= 220 * 1024) {
            out.resize(jpg.length);
            std::memcpy(out.data(), jpg.bytes, jpg.length);
            Logf("Wallpaper", "Captured macOS desktop wallpaper %dx%d -> %zu bytes JPEG", dw, dh, out.size());
        }
    }
    return out;
}

} // namespace openremote
