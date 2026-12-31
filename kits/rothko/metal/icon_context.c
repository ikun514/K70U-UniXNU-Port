// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone iOS lab diagnostic. Synthetic bitmaps only. No app attachment.
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef void *Object;
typedef struct { double width, height; } Size;
typedef void *(*Factory)(Object, Object, Size, double, Object);
typedef void *(*Getter)(Object, Object);

#define RESOLVE(handle, result, name, args) \
    result (*name) args = (result (*) args)dlsym(handle, #name); \
    if (!name) { puts("missing " #name); return 2; }

int main(void) {
    void *cg = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_NOW);
    void *objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOW);
    void *icon = dlopen("/System/Library/PrivateFrameworks/IconFoundation.framework/IconFoundation", RTLD_NOW);
    if (!cg || !objc || !icon) {
        printf("loaded cg=%d objc=%d icon=%d\n", !!cg, !!objc, !!icon);
        return 1;
    }
    RESOLVE(objc, Object, objc_getClass, (const char *))
    RESOLVE(objc, Object, sel_registerName, (const char *))
    RESOLVE(objc, Object, class_getClassMethod, (Object, Object))
    RESOLVE(objc, Object, class_getInstanceMethod, (Object, Object))
    RESOLVE(objc, Object, objc_autoreleasePoolPush, (void))
    RESOLVE(objc, void, objc_autoreleasePoolPop, (Object))
    RESOLVE(cg, Object, CGColorSpaceCreateDeviceRGB, (void))
    RESOLVE(cg, Object, CGColorSpaceCreateWithName, (Object))
    RESOLVE(cg, void, CGColorSpaceRelease, (Object))
    RESOLVE(cg, Object, CGBitmapContextCreate, (void *, size_t, size_t, size_t, size_t, Object, uint32_t))
    RESOLVE(cg, Object, CGBitmapContextCreateImage, (Object))
    RESOLVE(cg, void, CGContextRelease, (Object))
    RESOLVE(cg, void, CGImageRelease, (Object))
    RESOLVE(cg, size_t, CGImageGetWidth, (Object))
    RESOLVE(cg, size_t, CGImageGetHeight, (Object))
    RESOLVE(cg, uint32_t, CGImageGetBitmapInfo, (Object))

    Getter get = (Getter)dlsym(objc, "objc_msgSend");
    Factory make = (Factory)dlsym(objc, "objc_msgSend");
    Object cls = objc_getClass("IFGraphicsContext");
    Object factory = sel_registerName("bitmapContextWithSize:scale:derivePixelFormatFromCGImage:");
    Object context = sel_registerName("cgContext");
    if (!get || !make || !cls || !class_getClassMethod(cls, factory) ||
        !class_getInstanceMethod(cls, context)) {
        puts("missing IFGraphicsContext interface");
        return 3;
    }
    const char *const spaces[] = {NULL, "kCGColorSpaceSRGB", "kCGColorSpaceDisplayP3"};
    const double points[] = {28, 29, 29.5, 30, 32};
    unsigned cases = 0, passed = 0;
    for (unsigned k = 0; k < 3; ++k) {
        Object *symbol = spaces[k] ? dlsym(cg, spaces[k]) : NULL;
        Object color = k ? (symbol ? CGColorSpaceCreateWithName(*symbol) : NULL)
                         : CGColorSpaceCreateDeviceRGB();
        if (!color) {
            printf("space=%u missing\n", k);
            continue;
        }
        // 32-bit little endian premultiplied first, as used by the BGRA display.
        Object src = CGBitmapContextCreate(NULL, 60, 60, 8, 240, color, 0x2002);
        Object image = src ? CGBitmapContextCreateImage(src) : NULL;
        if (image) {
            for (unsigned j = 0; j < sizeof(points)/sizeof(points[0]); ++j) {
                for (unsigned scale = 2; scale <= 3; ++scale) {
                    Object pool = objc_autoreleasePoolPush();
                    const Size size = {points[j], points[j]};
                    const size_t px = (size_t)(points[j]*scale);
                    Object direct = CGBitmapContextCreate(NULL, px, px, 8, px*4, color, 0x2002);
                    Object wrapper = make(cls, factory, size, scale, image);
                    Object canvas = wrapper ? get(wrapper, context) : NULL;
                    Object output = canvas ? CGBitmapContextCreateImage(canvas) : NULL;
                    const size_t w = output ? CGImageGetWidth(output) : 0;
                    const size_t h = output ? CGImageGetHeight(output) : 0;
                    printf("space=%u halfpoints=%u scale=%u source=%x direct=%d wrapper=%d canvas=%d output=%zux%zu\n",
                           k, (unsigned)(points[j]*2), scale, CGImageGetBitmapInfo(image),
                           !!direct, !!wrapper, !!canvas, w, h);
                    fflush(stdout);
                    ++cases;
                    passed += direct && w && h;
                    if (output) CGImageRelease(output);
                    if (direct) CGContextRelease(direct);
                    objc_autoreleasePoolPop(pool);
                }
            }
            CGImageRelease(image);
        } else {
            printf("space=%u source=%d image=0\n", k, !!src);
        }
        if (src) CGContextRelease(src);
        CGColorSpaceRelease(color);
    }
    printf("cases=%u passed=%u\n", cases, passed);
    return cases == 30 && passed == cases ? 0 : 4;
}
