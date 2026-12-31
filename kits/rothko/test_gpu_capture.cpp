// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "GpuCapture.h"
#include <cassert>
#include <cstdio>
using Capture = Rothko::GpuCapture;
static unsigned checksum(const volatile uint32_t *p, unsigned bytes) {
    assert(bytes == (2+p[1]*8)*4 && p[0] == 0x31555047);
    return 42;
}
int main() {
    assert(Capture::code("GSCAN") == 13 && Capture::code("GFIRST") == 14);
    assert(Capture::code("GFENCE") == 15);
    assert(Capture::code("GAPPEND") == 16);
    assert(Capture::code("GSOURCE") == 17 && Capture::code("GBLEND") == 18);
    assert(Capture::code("GSTREAM")==21 && Capture::code("GOVER")==22);
    assert(Capture::code("GWORK")==23);
    Capture c{};
    alignas(4) uint8_t out[sizeof(c.data)]{};
    c.record("APPFAULT", 1, 2, 3, 4, checksum);
    c.record("GCLK", 1, 2, 3, 4, checksum);
    assert(!c.data[1] && !c.copy(out));
    c.record("GPIXEL", 0, 382, 0xaabbccdd11223344ULL, 0x1234567887654321ULL, checksum);
    assert(c.data[2] == 4 && c.data[4] == 382 && c.data[6] == 0x11223344 &&
           c.data[7] == 0xaabbccdd && c.data[9] == 0x12345678);
    c.record("GREF", 0, 34, 1, 0, checksum);
    assert(!c.copy(out));
    c.record("GREF", 0, 34, 0, 0, checksum);
    assert(c.copy(out) == 108 && !c.copy(nullptr) && c.data[26] == 42);
    c.record("GREF", 0, 34, 0, 0, checksum);
    assert(c.copy(out) == 108 && c.data[1] == 3);
    for (unsigned i = 0; i < 3; ++i) {
        Capture t{};
        t.busy = i == 2;
        for (unsigned j = 0; j < Capture::capacity - (i == 0); ++j)
            t.record("MCOMMIT", 1, 2, 3, 4, checksum);
        t.record("GREF", 0, 34, 0, 0, checksum);
        assert(t.copy(out) == (i ? 0u : sizeof(out)));
    }
    puts("GPU capture limits, contention, tag filter and immutable release passed");
}
