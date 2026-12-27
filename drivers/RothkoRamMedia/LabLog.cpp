// SPDX-License-Identifier: BSD-2-Clause-Patent
// First reserved pmsg page of the rothko lab phone, shared with the F24 FD.
#include <mach/mach_types.h>
#include "LabLog.h"
extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);

static volatile unsigned int *header;
static unsigned busy;

void rothkoMapLabLog()
{
    header = reinterpret_cast<volatile unsigned int *>(ml_io_map(0x480f0000, 4096));
}

void rothkoAppendLabRecord(const char *record)
{
    if (!header || __atomic_exchange_n(&busy, 1u, __ATOMIC_ACQUIRE)) return;
    const unsigned tail = header[1];
    if (header[0] == 0x43474244 && tail == header[2] && tail <= 4096 - 12 - 16) {
        volatile auto *out = reinterpret_cast<volatile unsigned char *>(header + 3) + tail;
        for (unsigned i = 0; i < 16; ++i) out[i] = record[i];
        __asm__ volatile("dsb sy" ::: "memory");
        header[1] = tail + 16;
        header[2] = tail + 16;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    __atomic_store_n(&busy, 0u, __ATOMIC_RELEASE);
}
