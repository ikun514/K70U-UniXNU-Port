// SPDX-License-Identifier: BSD-2-Clause-Patent
// Accept only the offline K70U projection. No block device or partition writer.
#define ROTHKO_DEDICATED_DATA 1
#define ROTHKO_VAR_BYTES 274877906944ULL
#include "../Ufs/VarStore.h"
#include <cassert>
#include <initializer_list>
#include <cstring>
using V = Rothko::VarStore;

static void put(uint8_t *p, uint64_t v) { std::memcpy(p,&v,8); }
int main() {
    uint8_t h[4096]{}, e[128*128]{}, cmd[10]{};
    put(h+8,(92ULL<<32)|65536);
    put(h+40,34);
    put(h+48,V::capacity-9);
    auto row = [&](unsigned number, const char *s, uint64_t first, uint64_t end) {
        auto r = e+(number-1)*128;
        r[0] = 1;
        r[16] = uint8_t(number);
        put(r+32,first);
        put(r+40,end-1);
        for (unsigned i = 0; s[i]; ++i) r[56+2*i] = s[i];
    };
    row(1,"misc",8,136);
    for (unsigned i=2; i<=90; ++i) {
        row(i,"test",200+i,201+i);
        e[(i-1)*128+64]=uint8_t(i+32);
    }
    row(91,"userdata",2963712,V::start);
    row(92,"flashinfo",129150968,V::capacity-8);
    row(93,"unixnu",123907840,129150968);
    assert(!V::layout(h,e,V::capacity));
    row(94,"unixnu_data",V::start,123907840);
    assert(V::layout(h,e,V::capacity));
    assert(!V::layout(h,e,V::capacity-1));
    uint8_t tail[8*4096]{};
    assert(!V::mirror(h,e,tail));
    std::memcpy(tail+3*4096,e,sizeof(e));
    auto *alt = tail+7*4096;
    std::memcpy(alt,h,sizeof(h));
    put(alt+24,V::capacity-1);
    put(alt+32,1);
    put(alt+72,V::capacity-5);
    assert(V::mirror(h,e,tail));
    for (auto off : {0, 3*4096, 7*4096-1, 7*4096, 7*4096+24,
                     7*4096+32, 7*4096+72, 7*4096+88, 8*4096-1}) {
        tail[off] ^= 1;
        assert(!V::mirror(h,e,tail));
        tail[off] ^= 1;
    }
    for (auto off : {90*128+40, 93*128, 93*128+32, 93*128+48, 93*128+56, 94*128}) {
        e[off] ^= 1;
        assert(!V::layout(h,e,V::capacity));
        e[off] ^= 1;
    }
    assert(!V::cdb(cmd,true,true,0,1));
    assert(V::cdb(cmd,false,true,0,1));
    assert(V::cdb(cmd,true,false,V::count-32,32));
    assert(((uint32_t(cmd[2])<<24)|(cmd[3]<<16)|(cmd[4]<<8)|cmd[5]) == 123907840-32);
    assert(!V::cdb(cmd,true,false,V::count-31,32));
    assert(!V::cdb(cmd,true,false,UINT64_MAX,1));
    uint8_t nx[4096]{};
    const uint8_t id[] = {0x7a,0xd6,0xbd,0x15,0x57,0xcf,0x4a,0x67,0x88,0,0x83,0x86,0xfe,0x88,0x81,0x23};
    std::memcpy(nx+32,"NXSB",4);
    nx[37]=16;
    put(nx+40,V::count);
    std::memcpy(nx+72,id,16);
    assert(!V::container(nx));
    put(nx,0xaa0087ade89ee0abULL);
    assert(V::container(nx));
    nx[4095]=1;
    assert(!V::container(nx));
}
