// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

// MT6989 usb0 only. No USB1, FIFO, interrupt acknowledgement or PHY access.
// Check each parent before dereferencing the next MMIO aperture.
namespace Rothko {
template<class IO>
void probeMtu3(IO &io)
{
    if (!io.map(0x1c001000)) return;
    const unsigned power = io.sample("UPW", 0xe10);
    if (!io.map(0x10000000)) return;
    const unsigned sys = io.sample("UCK", 0xa0);
    const unsigned host = io.sample("UXC", 0xb0);
    if (!io.map(0x11036000)) return;
    const unsigned frame = io.sample("UFC", 0x14);
    // Both PWR_ACK, reset released, no isolation or clock disable.
    if ((power & 0xc0000013U) != 0xc0000001U ||
        (sys & 0x80000000U) || (host & 0x80) || (frame & 0x10)) return;
    if (!io.map(0x11203000)) return;
    if (io.sample("UID", 0xea0) != 0x20180724 ||
        io.sample("USI", 0xea4) != 0x10060000) return;
    const unsigned ctrl = io.sample("UC0", 0xe00);
    const unsigned dev = io.sample("UC2", 0xe08);
    const unsigned sts = io.sample("US1", 0xe10);
    const unsigned u2 = io.sample("US2", 0xe14);
    const unsigned port = io.sample("UP2", 0xe50);
    io.sample("UDC", 0xe28);
    if ((ctrl & 1) || (dev & 1) || (port & 7) ||
        (sts & 0x40000501) != 0x501 || !(u2 & 1)) return;
    io.sample("UPM", 0x404);
    io.sample("UCT", 0x40c);
    if (!io.map(0x11201000)) return;
    io.sample("UCF", 0x800);
    io.sample("UTX", 0xc08);
    io.sample("URX", 0xc0c);
    io.sample("UEP", 0xc10);
    io.sample("UMC", 0xc84);
}
} // namespace Rothko
