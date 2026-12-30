// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "CsfLayout.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace RothkoCsf;
static uint8_t input[1024*1024];
static uint8_t page[pageSize];
int main(int argc, char **)
{
    Layout l{};
    uint32_t image[] = {
        0xc3f13a6e, 3, 0, 0, 92,
        24 << 8, 5, 0x800000, 0x820000, 92, 96,
        24 << 8, 3 | sharedFlag, 0x4000000, 0x400c000, 0, 0,
        24 << 8, 3 | protectedFlag, 0x5000000, 0x5001000, 0, 0, 0xaabbccdd
    };
    const auto *bytes = reinterpret_cast<const uint8_t *>(image);
    assert(l.parse(bytes, sizeof(image)) && l.pages == 44 && l.protectedPages == 1);
    assert(l.stage(bytes, sizeof(image), 0, 0, page));
    assert(!memcmp(page, image+23, 4) && !page[4]);
    assert(l.stage(bytes, sizeof(image), 0, 1, page) && !page[0]);
    assert(!l.stage(bytes, sizeof(image), 2, 0, page));
    image[19] = 0x810000;
    assert(!l.parse(bytes, sizeof(image)) && l.count == 0);
    if (argc == 1) return 0;
#ifdef _WIN32
    _setmode(0, _O_BINARY);
#endif
    const size_t size = fread(input, 1, sizeof(input), stdin);
    if (size == sizeof(input) || ferror(stdin) || !l.parse(input, size)) return 1;
    unsigned staged = 0;
    for (unsigned i = 0; i < l.count; ++i) {
        const auto &s = l.segments[i];
        for (unsigned j = 0; j < s.pages(); ++j) {
            memset(page, 0x55, sizeof(page));
            const bool ok = l.stage(input, size, i, j, page);
            if (s.secure()) {
                if (ok || page[0] != 0x55) return 2;
                continue;
            }
            if (!ok) return 3;
            for (unsigned k = 0; k < pageSize; ++k) {
                const unsigned off = j*pageSize+k;
                if (page[k] != (off < s.length ? input[s.src+off] : 0)) return 4;
            }
            ++staged;
        }
    }
    printf("segments=%u staged=%u protected=%u shared=%u\n",
           l.count, staged, l.protectedPages, l.sharedPages);
    return staged == l.pages ? 0 : 5;
}
