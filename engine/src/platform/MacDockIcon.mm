#import <Cocoa/Cocoa.h>

#include <cstring>

#include "platform/MacDockIcon.hpp"

namespace N2Engine::Platform
{
    void SetDockIcon(const std::uint8_t *rgba, const int width, const int height)
    {
        @autoreleasepool
        {
            NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil
                                                                               pixelsWide:width
                                                                               pixelsHigh:height
                                                                            bitsPerSample:8
                                                                          samplesPerPixel:4
                                                                                 hasAlpha:YES
                                                                                 isPlanar:NO
                                                                           colorSpaceName:NSDeviceRGBColorSpace
                                                                             bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
                                                                              bytesPerRow:width * 4
                                                                             bitsPerPixel:32];
            if (bitmap == nil)
            {
                return;
            }
            std::memcpy([bitmap bitmapData], rgba, static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
            NSImage *image = [[NSImage alloc] initWithSize:NSMakeSize(width, height)];
            [image addRepresentation:bitmap];
            [NSApp setApplicationIconImage:image];
        }
    }
}
