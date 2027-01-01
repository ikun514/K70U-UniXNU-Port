// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read only the fixed 24B156 inventory. No installed-app enumeration, launch,
// registration requests, identifier strings or URLs supplied by the device.
#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef void *Obj;
typedef const void *Value;
extern Value CFStringCreateWithCString(Value, const char *, unsigned);
extern unsigned char CFEqual(Value, Value);
extern unsigned long CFGetTypeID(Value);
extern unsigned long CFBooleanGetTypeID(void);
extern unsigned char CFBooleanGetValue(Value);
extern void CFRelease(Value);

struct App { const char *identifier, *path; };
static const struct App targets[] = {
#include "RothkoAppTargets.inc"
};
_Static_assert(sizeof(targets)/sizeof(*targets) == 52, "24B156 full view");

static Obj (*classOf)(Obj);
static Obj (*selector)(const char *);
static Obj (*method)(Obj, Obj);
static unsigned (*argcOf)(Obj);
static void (*resultType)(Obj, char *, size_t);
static void (*argType)(Obj, unsigned, char *, size_t);
static Obj (*get)(Obj, Obj);
static Obj (*lookup)(Obj, Obj, Value);
static bool (*flag)(Obj, Obj);
static signed char (*legacyFlag)(Obj, Obj);

static char signature(Obj value, Obj sel, unsigned count) {
    if (!value || !sel) return 0;
    Obj m = method(classOf(value), sel);
    if (!m || argcOf(m) != count) return 0;
    char type[32] = {0};
    if (count == 3) {
        argType(m, 2, type, sizeof(type));
        if (type[0] != '@') return 0;
    }
    resultType(m, type, sizeof(type));
    return type[0];
}

static Obj property(Obj value, const char *key) {
    Obj sel = selector(key);
    return signature(value, sel, 2) == '@' ? get(value, sel) : NULL;
}

static int boolean(Obj value, const char *key) {
    Obj sel = selector(key);
    switch (signature(value, sel, 2)) {
    case 'B': return flag(value, sel);
    case 'c': return !!legacyFlag(value, sel);
    default: return -1;
    }
}

static Value string(const char *s) {
    return CFStringCreateWithCString(NULL, s, 0x08000100); // UTF-8
}

static void capabilities(void) {
    void *mg = dlopen("/usr/lib/libMobileGestalt.dylib", RTLD_NOW | RTLD_LOCAL);
    Value (*copy)(Value) = mg ? (Value (*)(Value))dlsym(mg, "MGCopyAnswer") : NULL;
    const char *keys[] = {"still-camera", "watch-companion"};
    for (unsigned i = 0; i < 2; ++i) {
        Value key = string(keys[i]);
        Value result = key && copy ? copy(key) : NULL;
        int bit = result && CFGetTypeID(result) == CFBooleanGetTypeID() ?
                  !!CFBooleanGetValue(result) : -1;
        printf("CAP %s value=%d\n", keys[i], bit);
        if (result) CFRelease(result);
        if (key) CFRelease(key);
    }
}

int rothko_app_state(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    void *lib = dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOW | RTLD_LOCAL);
    if (!lib || !dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices",
                        RTLD_NOW | RTLD_LOCAL)) return 81;
    Obj (*cls)(const char *) = dlsym(lib, "objc_getClass");
    Obj (*push)(void) = dlsym(lib, "objc_autoreleasePoolPush");
    void (*pop)(Obj) = dlsym(lib, "objc_autoreleasePoolPop");
    classOf = dlsym(lib, "object_getClass");
    selector = dlsym(lib, "sel_registerName");
    method = dlsym(lib, "class_getInstanceMethod");
    argcOf = dlsym(lib, "method_getNumberOfArguments");
    resultType = dlsym(lib, "method_getReturnType");
    argType = dlsym(lib, "method_getArgumentType");
    get = dlsym(lib, "objc_msgSend");
    lookup = dlsym(lib, "objc_msgSend");
    flag = dlsym(lib, "objc_msgSend");
    legacyFlag = dlsym(lib, "objc_msgSend");
    if (!cls || !push || !pop || !classOf || !selector || !method || !argcOf ||
        !resultType || !argType || !get || !lookup || !flag || !legacyFlag) return 82;
    Obj pool = push();
    capabilities();
    Obj proxy = cls("LSApplicationProxy");
    Obj sel = selector("applicationProxyForIdentifier:");
    if (signature(proxy, sel, 3) != '@') {
        pop(pool);
        return 83;
    }
    unsigned matches = 0;
    for (unsigned i = 0; i < 52; ++i) {
        const struct App *t = targets + i;
        Value key = string(t->identifier), expected = string(t->path);
        Obj app = key ? lookup(proxy, sel, key) : NULL;
        Obj ident = property(app, "bundleIdentifier");
        Obj path = property(property(app, "bundleURL"), "path");
        int exact = ident && key && CFEqual(ident, key);
        int os = path && expected && CFEqual(path, expected);
        int installed = boolean(app, "isInstalled");
        int placeholder = boolean(app, "isPlaceholder");
        printf("LS index=%u proxy=%d id=%d os=%d installed=%d placeholder=%d "
               "prohibited=%d restricted=%d removed=%d hidden=%d\n",
               i, !!app, exact, os, installed, placeholder,
               boolean(app, "isLaunchProhibited"), boolean(app, "isRestricted"),
               boolean(app, "isRemovedSystemApp"), boolean(app, "isHidden"));
        matches += exact && os && installed == 1 && placeholder == 0;
        if (key) CFRelease(key);
        if (expected) CFRelease(expected);
    }
    printf("LS checked=52 confirmed=%u\n", matches);
    pop(pool);
    return matches == 52 ? 0 : 84;
}
