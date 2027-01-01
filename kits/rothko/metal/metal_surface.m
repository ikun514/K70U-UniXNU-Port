// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offscreen only. Require the registered device and an actual shared texture.
// Do not load a private bundle by path or substitute a different renderer.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { side = 128, pitch = side * 4, planeBytes = pitch * side };

static int draw(id<MTLDevice> dev, id<MTLCommandQueue> queue, IOSurfaceRef surface) {
    if (IOSurfaceGetWidth(surface) != side || IOSurfaceGetHeight(surface) != side ||
        IOSurfaceGetBytesPerRow(surface) != pitch || IOSurfaceGetAllocSize(surface) != planeBytes ||
        IOSurfaceGetPixelFormat(surface) != 0x42475241 || IOSurfaceGetPlaneCount(surface) != 0)
        return 14;
    if (IOSurfaceLock(surface, 0, NULL)) return 15;
    void *base = IOSurfaceGetBaseAddress(surface);
    if (base) memset(base, 0xcc, planeBytes);
    if (IOSurfaceUnlock(surface, 0, NULL) || !base) return 16;

    MTLTextureDescriptor *desc = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:side height:side mipmapped:NO];
    desc.storageMode = MTLStorageModeShared;
    desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    id<MTLTexture> tex = [dev newTextureWithDescriptor:desc iosurface:surface plane:0];
    if (!tex || tex.iosurface != surface || tex.iosurfacePlane != 0 ||
        tex.width != side || tex.height != side || tex.pixelFormat != desc.pixelFormat)
        return 17;

    // Reuse one surface and change every color lane to catch stale results.
    const uint8_t expected[2][4] = {{0,0,255,255}, {255,255,0,255}};
    for (unsigned pass = 0; pass < 2; ++pass) {
        @autoreleasepool {
            MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
            MTLRenderPassColorAttachmentDescriptor *color = rp.colorAttachments[0];
            color.texture = tex;
            color.loadAction = MTLLoadActionClear;
            color.storeAction = MTLStoreActionStore;
            color.clearColor = pass ? MTLClearColorMake(0,1,1,1) : MTLClearColorMake(1,0,0,1);
            id<MTLCommandBuffer> command = [queue commandBuffer];
            id<MTLRenderCommandEncoder> encoder = [command renderCommandEncoderWithDescriptor:rp];
            if (!encoder) return 18;
            [encoder endEncoding];
            [command commit];
            [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted || command.error) return 19;
            if (IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL)) return 20;
            const uint8_t *ptr = IOSurfaceGetBaseAddress(surface);
            unsigned wrong = 0;
            if (ptr && ptr == base) {
                for (unsigned i = 0; i < side * side; ++i)
                    wrong += memcmp(ptr + i * 4, expected[pass], 4) != 0;
            }
            if (IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL)) return 21;
            if (!ptr || ptr != base) return 22;
            printf("MTLSURFACE pass=%u pixels=%u wrong=%u\n", pass, side*side, wrong);
            if (wrong) return 23;
        }
    }
    return 0;
}

static int probe(void) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    if (!dev) return 10;
    if (![NSStringFromClass([dev class]) isEqualToString:@"NativeMaliMetalV2Device"]) return 11;
    id<MTLCommandQueue> queue = [dev newCommandQueue];
    if (!queue) return 12;
    NSDictionary *props = @{
        (__bridge NSString *)kIOSurfaceWidth: @(side),
        (__bridge NSString *)kIOSurfaceHeight: @(side),
        (__bridge NSString *)kIOSurfacePixelFormat: @(0x42475241),
        (__bridge NSString *)kIOSurfaceBytesPerElement: @4,
        (__bridge NSString *)kIOSurfaceBytesPerRow: @(pitch),
        (__bridge NSString *)kIOSurfaceAllocSize: @(planeBytes)
    };
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)props);
    if (!surface) return 13;
    int rc = draw(dev, queue, surface);
    CFRelease(surface);
    return rc;
}

int main(void) {
    @autoreleasepool {
        setvbuf(stdout, NULL, _IONBF, 0);
        int rc = probe();
        printf("MTLSURFACE rc=%d\n", rc);
        return rc;
    }
}
