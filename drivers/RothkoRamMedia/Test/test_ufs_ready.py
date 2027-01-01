# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the exact no-data UFS readiness path with synthetic UPIUs."""
from pathlib import Path
import subprocess
import sys
import tempfile

src = (Path(__file__).resolve().parents[1] / "Ufs/RothkoUfsEngine.cpp").read_text()
body = src[src.index("    bool userLunReady()"):src.index("    bool initLayout()")]
mock = r"""
#include <cassert>
#include <stdint.h>
#include <cstring>
#define bzero(p,n) std::memset(p,0,n)
static unsigned be16(const uint8_t *p){return p[0]*256u+p[1];}
static unsigned be32(const uint8_t *p){return be16(p)*65536u+be16(p+2);}
struct Engine {
    static constexpr int kUcdPayload=1024,kUcdOffset=0,kUpiuRespOff=512,kUserLun=2;
    uint8_t hostPtr[1024]{};
    unsigned calls=0, sleeps=0, events=0, mode=0;
    unsigned cmdType(bool dm){ assert(!dm); return 1; }
    void IOSleep(unsigned ms){ assert(ms==10); ++sleeps; }
    void rothkoHex32(const char *s,unsigned n){
        if(!std::strcmp(s,"TURUA")){assert((n&65535)==0x2900); ++events;}
    }
    bool runUtp(unsigned t,unsigned c,unsigned dir,unsigned bytes,unsigned ms,uint32_t *ocs){
        assert(!t && c==1 && !dir && !bytes && ms==5000);
        for(int i=0;i<1024;i++) assert(hostPtr[i]==(i==0 ? 1 : i==2 ? 2 : 0));
        ++calls;
        *ocs=(mode==3);
        if(mode==4) return false;
        auto *r=hostPtr+kUpiuRespOff;
        r[0]=0x21; r[2]=2;
        if(!mode || (mode==1 && calls>1)) return true;
        r[6]=1; r[7]=2; r[33]=18; r[34]=0x70; r[36]=6; r[41]=10; r[46]=0x29;
        switch(mode){
        case 5:r[2]=1;break; case 6:r[3]=1;break; case 7:r[33]=13;break;
        case 8:r[36]=3;break; case 9:r[34]=0x71;break; case 10:r[7]=8;break;
        case 11:r[1]=0x20;break; case 12:r[15]=1;break; case 13:r[41]=5;break;
        }
        return true;
    }
"""
main = r"""
};
int main() {
    for(unsigned mode=0;mode<=13;mode++){
        Engine e;
        e.mode=mode;
        assert(e.userLunReady()==(mode<2));
        assert(e.calls==(mode==1?2:mode==2?3:1));
        assert(e.events==(mode==1?1:mode==2?3:0));
        assert(e.sleeps==(mode==1?1:mode==2?2:0));
    }
}
"""
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / "tur.cpp"
    test.write_text(mock + body + main)
    exe = Path(tmp) / "tur.exe"
    subprocess.run([*sys.argv[1:], "-std=c++17", "-UNDEBUG", "-fsanitize=undefined",
                    "-fno-sanitize-recover=undefined", str(test), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("PASS 14 LU2 readiness and UPIU error paths")
