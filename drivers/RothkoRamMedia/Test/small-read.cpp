// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../Ufs/SmallReadCache.h"
#include <assert.h>
#include <string.h>

int main() {
    Rothko::SmallReadCache<4> c{};
    uint8_t memory[c.bytes], src[4*c.page], dst[4*c.page];
    for (unsigned i = 0; i < sizeof(src); ++i) src[i] = i/c.page + 1;
    c.start(nullptr);
    c.fill(0, 1, src);
    assert(!c.lookup(0, 1, dst));
    c.start(memory);
    assert(!c.lookup(0, 1, dst));
    c.fill(0, 4, src);
    assert(c.lookup(0, 4, dst) && !memcmp(src, dst, sizeof(src)));
    assert(c.lookup(1, 2, dst) && dst[0] == 2 && dst[c.page] == 3);
    dst[0] = 99;
    assert(!c.lookup(3, 2, dst) && dst[0] == 99);
    assert(!c.lookup(0, 5, dst) && !c.lookup(0, 0, dst));
    for (unsigned i = 1; i < 4; ++i) c.fill(4*i, 1, src+i*c.page);
    for (unsigned i = 0; i < 4; ++i) assert(c.lookup(4*i, 1, dst) && dst[0] == i+1);
    c.fill(16, 1, src);
    assert(!c.lookup(0, 1, dst) && c.lookup(16, 1, dst));
    c.start(memory);
    assert(!c.lookup(16, 1, dst) && c.requests == 1 && !c.hits);
}
