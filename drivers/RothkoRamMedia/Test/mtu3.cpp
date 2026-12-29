// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <map>
#include "../Ufs/Mtu3Probe.h"

int main()
{
    struct IO {
        std::map<unsigned, unsigned> regs;
        unsigned page = 0, maps = 0, reads = 0;
        bool map(unsigned p) { ++maps; page = p; return true; }
        unsigned sample(const char *, unsigned offset) {
            ++reads;
            assert(offset < 4096 && !(offset % 4));
            return regs[page + offset];
        }
    } valid;
    valid.regs = {{0x1c001e10, 0xc000000d}, {0x11203ea0, 0x20180724},
                  {0x11203ea4, 0x10060000}, {0x11203e10, 0x01013d0f}, {0x11203e14, 1},
                  {0x11203e50, 0x1848}};
    for (auto addr : {0x1c001e10, 0x100000a0, 0x100000b0, 0x11036014,
                      0x11203ea0, 0x11203ea4, 0x11203e00, 0x11203e08,
                      0x11203e10, 0x11203e14, 0x11203e50}) {
        auto bad = valid;
        bad.regs[addr] ^= ~0U;
        Rothko::probeMtu3(bad);
        assert(bad.maps == (addr >= 0x11203000 && addr < 0x11204000 ? 4U : 3U));
        assert(bad.reads <= 12);
    }
    Rothko::probeMtu3(valid);
    assert(valid.maps == 5 && valid.reads == 19);
}
