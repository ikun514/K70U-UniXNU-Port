// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../Ufs/VarStore.h"
#include <assert.h>
// Projected extent only. This executable has no transport or device handles.
using Projected = Rothko::VarExtent<56798464, 123907840, 0, 512, 256U * 262144>;

static uint32_t address(const uint8_t *cmd) {
    return (uint32_t(cmd[2]) << 24) | (cmd[3] << 16) | (cmd[4] << 8) | cmd[5];
}

template<class V>
static void check(uint32_t marker, uint32_t start, uint32_t end) {
    uint8_t cmd[10]{};
    assert(end - start == V::count);
    for (unsigned write = 0; write <= 1; ++write) {
        assert(V::cdb(cmd, write, true, 0, 1));
        assert(address(cmd) == marker && marker < start && cmd[8] == 1);
        assert(!V::cdb(cmd, write, true, 0, 2));
        assert(!V::cdb(cmd, write, true, 1, 1));
        assert(!V::cdb(cmd, write, false, UINT64_MAX, 1));
        assert(!V::cdb(cmd, write, false, V::count, 1));
        assert(!V::cdb(cmd, write, false, 0, 0));
        for (unsigned i = 0; i < V::count; ++i) {
            const unsigned n = V::count - i > 32 ? 32 : V::count - i;
            assert(V::cdb(cmd, write, false, i, n));
            assert(address(cmd) == start + i && address(cmd) + n <= end);
            assert(cmd[0] == (write ? 0x2a : 0x28) && cmd[1] == (write ? 8 : 0));
            assert(!cmd[6] && !cmd[7] && cmd[8] == n && !cmd[9]);
            assert(!V::cdb(cmd, write, false, i, n + 1));
        }
    }
}

int main() {
#if defined(ROTHKO_VAR_BYTES) && ROTHKO_VAR_BYTES == 4294967296ULL
    check<Rothko::VarStore>(128101888, 128102144, 129150720);
    assert(Rothko::VarStore::signature[10] == '2');
#else
    check<Rothko::VarStore>(128364288, 128364544, 128888832);
    assert(Rothko::VarStore::signature[10] == '1');
#endif
    check<Projected>(56798464, 56798976, 123907840);
}
