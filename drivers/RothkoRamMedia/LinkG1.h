// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// MT6989 experiment, after successful UFS discovery and before bulk reads.
// No SCSI writes or changes to LU configuration. A failed transition is
// terminal for this attempt. Do not issue READ(10) with an uncertain link.
namespace Rothko {
template<class Link>
bool fastG1(Link &link) {
    struct Setting { uint16_t id; uint32_t value; };
    uint32_t rx = 0, tx = 0, mode = 0;
    if (!link.idle() || !link.get(0x1571, mode) ||
        !link.get(0x1580, rx) || !link.get(0x1560, tx) ||
        !rx || rx > 2 || !tx || tx > 2) return false;
    link.record("PRE", mode);
    if (mode != 0x55 && mode != 0x22) return false;
    const Setting attrs[] = {
        {0x1583, 1}, {0x1580, rx}, {0x1584, 1}, // RX gear, active lanes, termination
        {0x1568, 1}, {0x1560, tx}, {0x1569, 1},
        {0x156a, 1}, {0x15d4, 3}, // HS series A, PA_NO_ADAPT for G1
        {0x15b0, 8191}, {0x15b1, 65535}, {0x15b2, 32767},
        {0x15b3, 8191}, {0x15b4, 65535}, {0x15b5, 32767},
        {0xd041, 8191}, {0xd042, 65535}, {0xd043, 32767}
    };
    for (const auto &a : attrs) {
        if (!link.set(a.id, a.value)) {
            link.record("REJ", a.id);
            return false;
        }
    }
    if (!link.idle() || !link.power(0x11)) return false;
    const Setting checks[] = {{0x1571, 0x11}, {0x1583, 1}, {0x1568, 1},
                              {0x1580, rx}, {0x1560, tx}, {0x156a, 1}};
    for (const auto &a : checks) {
        uint32_t actual = 0;
        if (!link.get(a.id, actual) || actual != a.value) {
            link.record("BAD", a.id);
            link.record("GOT", actual);
            return false;
        }
    }
    return link.idle();
}

// Require the known F46u single-lane G1 Rate A state. Preserve lane counts,
// termination, rate and controller clocks. Never resume reads on failure.
template<class Link>
bool tryG3(Link &link) {
    const uint16_t id[] = {0x1571,0x1580,0x1560,0x1584,0x1569,0x156a,0x1583,0x1568};
    const uint32_t before[] = {0x11,1,1,1,1,1,1,1};
    const uint32_t after[] = {0x11,1,1,1,1,1,3,3};
    auto verify = [&](const uint32_t *expect) {
        for (unsigned i = 0; i < sizeof(id)/sizeof(*id); ++i) {
            uint32_t got = 0;
            if (!link.get(id[i], got) || got != expect[i]) {
                link.record("BAD", id[i]);
                link.record("GOT", got);
                return false;
            }
        }
        return link.idle();
    };
    uint32_t host = 0, peer = 0;
    if (!link.idle() || !verify(before) ||
        !link.get(0x1587, host) || !link.peer(0x1587, peer)) return false;
    link.record("HSG", host);
    link.record("PSG", peer);
    if (host < 3 || host > 5 || peer < 3 || peer > 5 || !link.idle()) return false;
    const uint16_t change[] = {0x1583,0x1568,0x15d4};
    for (const uint16_t attr : change) {
        if (!link.set(attr, 3)) { link.record("REJ", attr); return false; }
    }
    return link.idle() && link.power(0x11) && verify(after);
}

// The lab starts from the verified G3 x1 state. Keep Rate A, FAST,
// termination and both controller clocks. Only promote a connected pair.
enum class G4Result { singleLane, promoted, failed };
template<class Link>
G4Result tryG4x2(Link &link) {
    uint32_t rx = 0, tx = 0, host = 0, peer = 0;
    if (!link.idle() || !link.get(0x1581, rx) || !link.get(0x1561, tx))
        return G4Result::failed;
    link.record("CRX", rx);
    link.record("CTX", tx);
    if (!rx || !tx || rx > 2 || tx > 2) return G4Result::failed;
    if (rx < 2 || tx < 2) return G4Result::singleLane;
    if (!link.get(0x1587, host) || !link.peer(0x1587, peer) ||
        host < 4 || host > 5 || peer < 4 || peer > 5 || !link.idle())
        return G4Result::failed;
    struct Setting { uint16_t id; uint32_t value; };
    // PA_INITIAL_ADAPT is selected for the G4 transition.
    const Setting change[] = {{0x15d4, 1}, {0x1583, 4}, {0x1580, 2},
                              {0x1568, 4}, {0x1560, 2}};
    for (const auto &a : change) {
        if (!link.set(a.id, a.value)) {
            link.record("REJ", a.id);
            return G4Result::failed;
        }
    }
    if (!link.idle() || !link.power(0x11)) return G4Result::failed;
    const Setting checks[] = {{0x1571, 0x11}, {0x1583, 4}, {0x1568, 4},
                              {0x1580, 2}, {0x1560, 2}, {0x1584, 1},
                              {0x1569, 1}, {0x156a, 1}};
    for (const auto &a : checks) {
        uint32_t actual = 0;
        if (!link.get(a.id, actual) || actual != a.value) {
            link.record("BAD", a.id);
            link.record("GOT", actual);
            return G4Result::failed;
        }
    }
    return link.idle() ? G4Result::promoted : G4Result::failed;
}

// UIC command completion and power-mode completion may arrive in either
// order. Clear both stale events before starting, consume only observed bits.
template<class Host>
bool requestPower(Host &h, uint32_t mode) {
    constexpr uint32_t command = 1U << 10, power = 1U << 4;
    if (!h.ready()) return false;
    h.ack(command | power);
    if (h.status() & (command | power | h.errors())) return false;
    h.start(mode);
    uint32_t seen = 0;
    do {
        const uint32_t status = h.status();
        if (status & h.errors()) { h.record("ERR", status); return false; }
        const uint32_t events = status & (command | power);
        if (events) h.ack(events);
        seen |= events;
        if ((seen & command) && h.result()) return false;
        if (seen == (command | power)) {
            const uint32_t code = h.upmcrs();
            h.record("PMC", code);
            return code == 1; // PWR_LOCAL for a locally initiated transition.
        }
    } while (h.next());
    h.record("TMO", seen);
    return false;
}
} // namespace Rothko
