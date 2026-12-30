// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../Ufs/VarStore.h"
#include <assert.h>
using V = Rothko::VarStore;
int main() {
    uint8_t cmd[10]{};
    for (unsigned i = 0; i < V::count; ++i) {
        unsigned n = V::count - i > 32 ? 32 : V::count - i;
        assert(V::cdb(cmd, true, false, i, n));
        uint32_t lba = (uint32_t(cmd[2]) << 24) | (cmd[3] << 16) | (cmd[4] << 8) | cmd[5];
        assert(lba == kApprovedUnixnuFirst + V::first + i && cmd[8] == n);
        assert(cmd[0] == 0x2a && cmd[1] == 8);
        assert(!V::cdb(cmd, true, false, i, n + 1));
    }
    assert(!V::cdb(cmd, true, false, UINT64_MAX, 1));
    assert(!V::cdb(cmd, true, false, V::count, 1));
    assert(!V::cdb(cmd, true, true, 1, 1));
    assert(V::cdb(cmd, true, true, 0, 1));
}
