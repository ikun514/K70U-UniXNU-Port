// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "CsfAs0.h"

namespace RothkoCsf {
// GPU-side drain while both GPUEB references are held. Only the release
// trial pairs the L2-on notification with a firmware pre-sleep request.
// Record the same reset and AS0 samples for display admission and diagnosis.
struct Shutdown {
    unsigned raw = 0, status = 0, mmu = 0, config = 0, asStatus = 0, mcu = 0;
    bool observed = false;

    enum Decision { defer, hold, release };
    static Decision admission(uint64_t workerUs, bool pilot, bool ack, bool retired) {
        if (workerUs < 160000000) return defer;
        return workerUs < 165000000 && pilot && ack && retired ? release : hold;
    }
    bool clean() const {
        return observed && raw == 0x100 && !status && !mmu && config == 1 && !asStatus && !mcu;
    }

    // Finish handling only the reset completion that this trial requested.
    // Any other pending interrupt or non-idle client prevents a release.
    template<class Bus>
    bool acknowledge(Bus &b) const {
        if (!clean() || b.reg(0x20) != 0x100 || b.status() || b.reg(0x34) ||
            b.reg(0x140) || b.reg(0x150) || b.reg(0x160) ||
            b.reg(0x200) || b.reg(0x210) || b.reg(0x220) ||
            b.asReg(0) || b.asReg(As0::status) || b.asReg(As0::cfg) != 1) return false;
        b.write(0x24, 0x100);
        return !b.reg(0x20);
    }

    template<class Bus>
    void run(Bus &b, unsigned &steps, const As0 &as) {
        if (observed || !(steps & 1) || b.status()) return;
        b.mark(27, b.reg(0x34));
        if (!b.wait(0x200, 0x7700bb, 0) || !b.wait(0x210, 1, 0)) return;
        const unsigned shader = b.reg(0x140) & 0x7700bb;
        const unsigned tiler = b.reg(0x150) & 1;
        b.mark(28, shader | (tiler << 31));
        if (shader) b.write(0x1c0, shader);
        if (tiler) b.write(0x1d0, tiler);
        if (!b.wait(0x140, 0x7700bb, 0) || !b.wait(0x150, 1, 0) ||
            !b.wait(0x200, 0x7700bb, 0) || !b.wait(0x210, 1, 0)) return;
#if defined(ROTHKO_LAB_GPU_RELEASE) || defined(ROTHKO_LAB_MALI_LIVE)
        if (steps != 31 || as.phase != As0::completed || as.pinned || b.fault() ||
            b.reg(0x160) != 1 || b.reg(0x220) || !b.beforeL2Off()) return;
#endif
        b.mark(17, 0);
        b.write(0x1e0, 1);
        if (b.wait(0x160, 1, 0) && b.wait(0x220, 1, 0)) steps |= 32;
        b.mark(18, steps);
        if (steps != 63 || as.phase != As0::completed || as.pinned || b.fault()) return;
        b.mark(42, b.reg(0x34));
        constexpr unsigned reset = 1u << 8;
        b.write(0x24, reset);
        if (b.reg(0x20) & reset) return;
        b.write(0x30, 0x101);
        if (!b.wait(0x20, reset, reset)) return;
        raw = b.reg(0x20);
        status = b.reg(0x34);
        config = b.asReg(As0::cfg);
        mmu = b.asReg(0);
        asStatus = b.asReg(As0::status);
        mcu = b.status();
        observed = true;
        b.mark(43, raw);
        b.mark(44, status);
        b.mark(45, config);
    }
};
}
