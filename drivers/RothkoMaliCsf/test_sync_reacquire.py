# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Replay lock reacquisition schedules in the service's actual WAIT_SYNC block."""
from pathlib import Path
import subprocess as sp
import tempfile

here = Path(__file__).resolve().parent
src = (here / 'RothkoMaliCsfService.h').read_text(encoding='utf-8')
start = src.index('            AbsoluteTime deadline', src.index('RothkoMaliAbiGroupSubmitReply srep'))
end = src.index('\n        }\n        if (rc == ROTHKO_MALI_OK && selector', start)
code = r"""
#include "RothkoMaliCsfFence.h"
#include <cassert>
#include <cstdio>
using AbsoluteTime = uint64_t;
constexpr int THREAD_AWAKENED=1, THREAD_ABORTSAFE=2, kMillisecondScale=3;
struct Replay {
    RothkoMaliClient client{};
    RothkoMaliClient *kmd_ = &client;
    RothkoMaliAbiGroupSubmit sreq{};
    RothkoMaliAbiGroupSubmitReply srep{};
    bool kmd_ready_=true, live_busy_=true;
    uint64_t live_group_id_=42;
    int lock_=0, deadlines=0, sleeps=0, observed=0, schedule=0, reacquired=0;
    void rothkoTrace35(const char *, uint64_t f, uint32_t q, unsigned same) {
        assert(f==1 && q==0 && same==1 && live_busy_);
        ++reacquired;
    }
    void observeWait(uint64_t g, uint32_t q, uint64_t f) {
        assert(g==42 && q==0 && f==1);
        ++observed;
    }
    void clock_interval_to_deadline(unsigned ms, int, AbsoluteTime *d) {
        assert(ms==5000 && ++deadlines==1); *d=5000;
    }
    int IOLockSleepDeadline(int, bool *event, AbsoluteTime d, int) {
        assert(event==&live_busy_ && d==5000 && ++sleeps<=2);
        if (schedule==2 || (sleeps==2 && schedule!=3)) return 0;
        if (schedule==3 && sleeps==1) return THREAD_AWAKENED;
        auto &g=client.groups[0];
        if (schedule==5) { kmd_ready_=false; return THREAD_AWAKENED; }
        live_busy_=false;
        if (schedule==6) { g.destroying=1; return THREAD_AWAKENED; }
        assert(rothko_mali_complete_and_retire(kmd_,42,0,1,32,
            schedule==4 ? unsigned(ROTHKO_MALI_GROUP_STATE_FATAL_FAULT) : 0U,
            nullptr,nullptr)==ROTHKO_MALI_OK);
        // B wins the lock before A. Only B is still outstanding.
        if (schedule==1 || schedule==7) {
            g.subq[schedule==1 ? 0 : 1].submitted_fence=2;
            client.next_fence=2;
            live_busy_=true;
        }
        return schedule==8 ? 0 : THREAD_AWAKENED;
    }
    int run(int n) {
        schedule=n;
        auto &g=client.groups[0];
        g.in_use=1; g.refcount=1; g.group_id=42; g.subqueue_count=2;
        g.subq[0].submitted_fence=1; g.subq[0].insert_off=32;
        client.next_fence=1;
        sreq.group_id=42; srep.fence=1;
        int rc=ROTHKO_MALI_OK;
""" + src[start:end] + r"""
        assert(g.refcount==1 && reacquired==(n==1 || n==7));
        return rc;
    }
};
int main() {
    const int expected[]={0,0,ROTHKO_MALI_ERR_TIMEOUT,0,ROTHKO_MALI_ERR_FAULT,
        ROTHKO_MALI_ERR_TIMEOUT,ROTHKO_MALI_ERR_NOT_FOUND,0,0};
    int errors=0;
    for (int i=0;i<9;++i) {
        Replay r{};
        int result=r.run(i);
        std::printf("case %d: rc=%d sleeps=%d observed=%d\n",i,result,r.sleeps,r.observed);
        errors+=result!=expected[i] || r.observed!=(expected[i]==0) || r.sleeps!=(i==3?2:1);
    }
    return errors;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cpp = Path(tmp) / 'replay.cpp'
    cpp.write_text(code)
    flags = ['-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(here)]
    obj = []
    for unit in ('Kmd','Lpae'):
        obj.append(unit+'.o')
        sp.run(['cc','-std=c11',*flags,'-c',here/('RothkoMaliCsf'+unit+'.c'),'-o',obj[-1]],cwd=tmp,check=True)
    sp.run(['c++','-std=c++17',*flags,cpp,*obj,'-o','replay'],cwd=tmp,check=True)
    sp.run(['./replay'],cwd=tmp,check=True)
