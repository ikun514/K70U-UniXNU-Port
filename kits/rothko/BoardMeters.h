// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include "Gpueb.h"

namespace Rothko {
// MT6989 K70U. A USB query selects an entire fixed row. Never follow an
// address supplied by a client. No changes to firmware power or clock state.
struct BoardMeters {
    const volatile uint32_t *spm, *cpu, *mcu, *rpc, *infra, *mali, *gpio, *sram, *mbox;

    const volatile uint32_t *asPage, *smmu;

    template<typename Map>
    void map(Map io) {
        spm = io(0x1c001000);
        cpu = io(0x0c0dd000);
        mcu = io(0x10316000);
        rpc = io(0x13f91000);
        infra = io(0x1002c000);
        mali = io(0x13000000);
#if defined(ROTHKO_LAB_GPU_ID)
        asPage = io(0x13002000);
        smmu = io(0x13a00000);
#endif
        gpio = io(0x10005000);
        sram = io(Gpueb::sram);
        mbox = io(Gpueb::doorbell);
    }
    static bool powered(uint32_t word) {
        // Both acknowledgements and requests set, isolation and clock gate clear.
        return (word & 0xc000001eU) == 0xc000000cU;
    }

    bool gpuPath(unsigned *v) const {
        if (!spm || !rpc || !infra || !powered(spm[0xf04/4])) return false;
        v[0] = rpc[0x70/4];      // MFG1_PWR_CON
        v[1] = rpc[0x48/4];      // MFG_RPC_SLP_PROT_EN_STA
        v[2] = (infra[0x10c/4] >> 19) & 3;
        v[3] = (infra[0x12c/4] >> 19) & 3;
        return true;
    }

    // Only called by the same worker during its active reference, after
    // the guarded GPU_ID read identified a G720. No external MMIO arguments.
    void capabilities(unsigned *present, unsigned *features) const {
        present[0] = mali[0x100/4];
        present[1] = mali[0x110/4];
        present[2] = mali[0x120/4];
        present[3] = mali[0x300/4]; // coherency protocols supported
        features[0] = mali[0x014/4]; // MMU VA and PA widths
        features[1] = mali[0x018/4]; // address spaces
        features[2] = mali[0x01c/4]; // CSF ID
        features[3] = mali[0x704/4]; // MCU status
    }

    // Snapshot the idle translation state. Never return a table address,
    // change an address space, write a bypass bit or acknowledge a fault.
    void translation(unsigned *as0, unsigned *system) const {
        if (!asPage || !smmu) return;
        as0[0] = asPage[0x428/4]; // AS_STATUS
        as0[1] = asPage[0x430/4]; // TRANSCFG_LO
        as0[2] = asPage[0x41c/4]; // FAULTSTATUS
        as0[3] = 2 | ((asPage[0x400/4] | asPage[0x404/4]) != 0);
        system[0] = smmu[0];       // IDR0
        system[1] = smmu[0x20/4];  // CR0
        system[2] = smmu[0x24/4];  // CR0ACK
        system[3] = smmu[0x44/4];  // GBPA
    }

    bool read(unsigned op, unsigned *v) const {
        if (op == 10 && spm) {
            // MFG0_PWR_CON in the always-on sleep controller.
            const unsigned power = spm[0xf04/4];
            v[0] = power >> 30;
            v[1] = (power >> 2) & 3;
            v[2] = (power >> 1) & 1;
            v[3] = (power >> 4) & 1;
        } else if (op >= 11 && op <= 13 && cpu) {
            // Firmware LUT row 0, enable, request, status. No clock estimate.
            const auto *domain = cpu + (0x360 + (op-11) * 0x120)/4;
            v[0] = domain[0] & 0xfff;
            v[1] = domain[0x84/4];
            v[2] = domain[0x88/4];
            v[3] = domain[0x8c/4];
        } else if (op >= 14 && op <= 17 && mcu) {
            const auto *msr = mcu + (0x90 + (op-14) * 0x100)/4;
            for (unsigned i = 0; i < 4; ++i) v[i] = msr[i] & 0x1ffff;
        } else if (op == 19) {
            return gpuPath(v);
        } else if (op == 20 && mali) {
            unsigned path[4];
            if (!gpuPath(path) || !powered(path[0]) ||
                (path[1] & 0xef006fu) || path[2] || path[3]) return false;
            // Read identity first. Other status registers are G720 specific.
            v[0] = mali[0];
            if ((v[0] >> 16) != 0xc870) return false;
            // READY masks, distinct from the GPUEB shader_present field.
            v[1] = mali[0x140/4];
            v[2] = mali[0x150/4];
            v[3] = mali[0x160/4];
        } else if (op == 21 && gpio) {
            // GPIO196 is volume up on this board. Preserve the boot pinmux.
            v[0] = (gpio[0x480/4] >> 16) & 15;
            v[1] = (gpio[0xc0/4] >> 4) & 1;
            v[2] = (gpio[0x2c0/4] >> 4) & 1;
            v[3] = 0;
        } else if (op == 25 && spm && sram && mbox) {
            if (!powered(spm[0xf04/4])) return false;
            // GPUEB GPR13 is a one-shot handoff. Never clear or export its value.
            // Read only the GPUFREQ bit on the send/receive status registers.
            const uint32_t before = sram[Gpueb::gpr13/4];
            v[0] = Gpueb::present(before);
            v[1] = (mbox[Gpueb::send/4] & Gpueb::mask) != 0;
            v[2] = (mbox[Gpueb::recv/4] & Gpueb::mask) != 0;
            v[3] = before == sram[Gpueb::gpr13/4];
        } else return false;
        return true;
    }
};
} // namespace Rothko
