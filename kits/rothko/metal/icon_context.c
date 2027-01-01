// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone iOS lab diagnostic. Synthetic bitmaps only. No app attachment.
#include <dlfcn.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef void *Object;
typedef struct { double width, height; } Size;
typedef struct { double x, y; } Point;
typedef struct { Point origin; Size size; } Rect;
typedef void *(*Factory)(Object, Object, Size, double, Object);
typedef void *(*Getter)(Object, Object);

#define RESOLVE(handle, result, name, args) \
    result (*name) args = (result (*) args)dlsym(handle, #name); \
    if (!name) { puts("missing " #name); return 2; }

#ifdef ROTHKO_ICON_EMBEDDED
int rothko_icon_context(void) {
#else
int main(void) {
#endif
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

    RESOLVE(objc, unsigned, method_getNumberOfArguments, (Object))
    RESOLVE(objc, void, method_getReturnType, (Object, char *, size_t))
    RESOLVE(objc, void, method_getArgumentType, (Object, unsigned, char *, size_t))
    RESOLVE(cg, Object, CGColorSpaceCreateDeviceGray, (void))
    RESOLVE(cg, Object, CGImageGetColorSpace, (Object))
    RESOLVE(cg, int, CGColorSpaceGetModel, (Object))
    RESOLVE(cg, bool, CGImageIsMask, (Object))
    RESOLVE(cg, uint32_t, CGImageGetAlphaInfo, (Object))
    RESOLVE(cg, void, CGContextDrawImage, (Object, Rect, Object))
    RESOLVE(cg, size_t, CGImageGetBitsPerComponent, (Object))
    RESOLVE(cg, size_t, CGImageGetBitsPerPixel, (Object))

    Getter get = (Getter)dlsym(objc, "objc_msgSend");
    Factory make = (Factory)dlsym(objc, "objc_msgSend");
    Object cls = objc_getClass("IFGraphicsContext");
    Object factory = sel_registerName("bitmapContextWithSize:scale:derivePixelFormatFromCGImage:");
    Object context = sel_registerName("cgContext");
    Object creator = cls ? class_getClassMethod(cls, factory) : NULL;
    Object getter = cls ? class_getInstanceMethod(cls, context) : NULL;
    if (!get || !make || !creator || !getter ||
        method_getNumberOfArguments(creator) != 5 || method_getNumberOfArguments(getter) != 2) {
        puts("missing or unexpected IFGraphicsContext interface");
        return 3;
    }
    char result[96]={0}, dims[96]={0}, factor[96]={0}, input[96]={0}, canvasType[96]={0};
    method_getReturnType(creator, result, sizeof(result));
    method_getArgumentType(creator, 2, dims, sizeof(dims));
    method_getArgumentType(creator, 3, factor, sizeof(factor));
    method_getArgumentType(creator, 4, input, sizeof(input));
    method_getReturnType(getter, canvasType, sizeof(canvasType));
    if (strcmp(result, "@") || strcmp(dims, "{CGSize=dd}") || strcmp(factor, "d") ||
        (strcmp(input, "^{CGImage=}") && strcmp(input, "^{CGImage}")) ||
        (strcmp(canvasType, "^{CGContext=}") && strcmp(canvasType, "^{CGContext}"))) {
        printf("unsupported types %.95s %.95s %.95s %.95s %.95s\n", result, dims, factor, input, canvasType);
        return 3;
    }
    enum { device, named, gray, alpha };
    static const struct {
        const char *tag, *symbol;
        unsigned kind, bits, bytes, info;
    } formats[] = {
        {"device-bgra8", NULL, device, 8, 4, 0x2002},
        {"srgb-bgra8", "kCGColorSpaceSRGB", named, 8, 4, 0x2002},
        {"p3-bgra8", "kCGColorSpaceDisplayP3", named, 8, 4, 0x2002},
        // 16-bit little-endian float, premultiplied last
        {"linear-rgba16f", "kCGColorSpaceExtendedLinearSRGB", named, 16, 8, 0x1101},
        {"p3-rgba16f", "kCGColorSpaceDisplayP3", named, 16, 8, 0x1101},
        {"gray8", NULL, gray, 8, 1, 0},
        {"alpha8", NULL, alpha, 8, 1, 7},
    };
    const unsigned halfPoints[] = {56, 58, 59, 60, 64};
    const unsigned sizes = sizeof(halfPoints)/sizeof(halfPoints[0]);
    const unsigned count = sizeof(formats)/sizeof(formats[0]);
    unsigned cases = 0, passed = 0;
    // A separate conversion control must never replace a failed matrix case.
    bool grayControl = false;
    static unsigned char stripes[60*60];
    static unsigned char bgra[60*60*4];
    for (unsigned i = 0; i < sizeof(stripes); ++i)
        stripes[i] = (i % 60 < 30) ? 0 : 255;
    for (unsigned k = 0; k < count; ++k) {
        Object color = NULL;
        if (formats[k].kind == device) color = CGColorSpaceCreateDeviceRGB();
        if (formats[k].kind == gray) color = CGColorSpaceCreateDeviceGray();
        if (formats[k].kind == named) {
            Object *symbol = dlsym(cg, formats[k].symbol);
            if (symbol && *symbol) color = CGColorSpaceCreateWithName(*symbol);
        }
        const char *tag = formats[k].tag;
        if (!color && formats[k].kind != alpha) {
            printf("format=%s missing color space\n", tag);
            continue;
        }
        const unsigned bits = formats[k].bits, bytes = formats[k].bytes, info = formats[k].info;
        void *pixels = formats[k].kind == gray ? stripes : NULL;
        Object src = CGBitmapContextCreate(pixels, 60, 60, bits, 60*bytes, color, info);
        Object image = src ? CGBitmapContextCreateImage(src) : NULL;
        if (image) {
            printf("format=%s source=%x bpc=%zu bpp=%zu\n", tag, CGImageGetBitmapInfo(image),
                   CGImageGetBitsPerComponent(image), CGImageGetBitsPerPixel(image));
            Object space = CGImageGetColorSpace(image);
            printf("descriptor=%s has_space=%d model=%d mask=%d alpha=%u\n", tag, !!space,
                   space ? CGColorSpaceGetModel(space) : -1, CGImageIsMask(image),
                   CGImageGetAlphaInfo(image));
            for (unsigned j = 0; j < sizes; ++j) {
                for (unsigned scale = 2; scale <= 3; ++scale) {
                    Object pool = objc_autoreleasePoolPush();
                    const unsigned twice = halfPoints[j]*scale;
                    const Size size = {halfPoints[j]*0.5, halfPoints[j]*0.5};
                    const size_t lo = twice/2, hi = (twice+1)/2;
                    Object direct = CGBitmapContextCreate(NULL, lo, lo, bits, lo*bytes, color, info);
                    Object upper = lo == hi ? direct :
                        CGBitmapContextCreate(NULL, hi, hi, bits, hi*bytes, color, info);
                    printf("format=%s halfpoints=%u scale=%u direct=%zu:%d,%zu:%d\n",
                           tag, halfPoints[j], scale, lo, !!direct, hi, !!upper);
                    fflush(stdout);
                    Object wrapper = make(cls, factory, size, scale, image);
                    Object canvas = wrapper ? get(wrapper, context) : NULL;
                    Object output = canvas ? CGBitmapContextCreateImage(canvas) : NULL;
                    const size_t w = output ? CGImageGetWidth(output) : 0;
                    const size_t h = output ? CGImageGetHeight(output) : 0;
                    printf("wrapper=%d canvas=%d output=%zux%zu info=%x bpc=%zu bpp=%zu\n",
                           !!wrapper, !!canvas, w, h, output ? CGImageGetBitmapInfo(output) : 0,
                           output ? CGImageGetBitsPerComponent(output) : 0,
                           output ? CGImageGetBitsPerPixel(output) : 0);
                    fflush(stdout);
                    ++cases;
                    passed += direct && upper && w == h && (w == lo || w == hi);
                    if (output) CGImageRelease(output);
                    if (lo != hi && upper) CGContextRelease(upper);
                    if (direct) CGContextRelease(direct);
                    objc_autoreleasePoolPop(pool);
                }
            }
            if (formats[k].kind == gray) {
                Object pool = objc_autoreleasePoolPush();
                Object rgb = CGColorSpaceCreateDeviceRGB();
                Object bitmap = rgb ? CGBitmapContextCreate(bgra, 60, 60, 8, 240, rgb, 0x2002) : NULL;
                const Rect area = {{0, 0}, {60, 60}};
                if (bitmap) CGContextDrawImage(bitmap, area, image);
                Object converted = bitmap ? CGBitmapContextCreateImage(bitmap) : NULL;
                const Size points = {29.5, 29.5};
                Object wrapper = converted ? make(cls, factory, points, 3.0, converted) : NULL;
                Object canvas = wrapper ? get(wrapper, context) : NULL;
                Object output = canvas ? CGBitmapContextCreateImage(canvas) : NULL;
                const size_t w = output ? CGImageGetWidth(output) : 0;
                const size_t h = output ? CGImageGetHeight(output) : 0;
                // Sample one opaque black pixel and one opaque white pixel.
                const unsigned char expected[] = {0, 0, 0, 255, 255, 255, 255, 255};
                const bool colors = converted && !memcmp(bgra+4*15, expected, 4)
                    && !memcmp(bgra+4*45, expected+4, 4);
                grayControl = colors && w == h && (w == 88 || w == 89);
                printf("gray_to_bgra colors=%d wrapper=%d canvas=%d output=%zux%zu\n",
                       colors, !!wrapper, !!canvas, w, h);
                if (output) CGImageRelease(output);
                if (converted) CGImageRelease(converted);
                if (bitmap) CGContextRelease(bitmap);
                if (rgb) CGColorSpaceRelease(rgb);
                objc_autoreleasePoolPop(pool);
            }
            CGImageRelease(image);
        } else {
            printf("format=%s source=%d image=0\n", tag, !!src);
        }
        if (src) CGContextRelease(src);
        if (color) CGColorSpaceRelease(color);
    }
    printf("cases=%u passed=%u\n", cases, passed);
    if (cases != count*sizes*2 || passed != cases) return 4;
    return grayControl ? 0 : 5;
}
