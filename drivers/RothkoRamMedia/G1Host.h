// SPDX-License-Identifier: BSD-2-Clause-Patent
// Include inside the staged Engine. The generic UIC function acknowledges
// power events, so the transition needs a separate completion loop.
struct G1Host {
    Engine &e;
    uint64_t until;
    bool idle() const {
        return !r32(e.ufs, kUtrlDoorbell) && !r32(e.ufs, kUtmrDoorbell) &&
               (r32(e.ufs, kHcs) & kHcsDevPresent);
    }
    bool ready() { return e.waitMask(kHcs, kHcsUicReady, kHcsUicReady, 100000, 10); }
    bool get(uint16_t id, uint32_t &value) { return e.dmeGet(id, &value); }
    bool peer(uint16_t id, uint32_t &value) {
        return e.uic(0x03, uint32_t(id) << 16, 0, 0, nullptr, &value);
    }
    bool set(uint16_t id, uint32_t value) { return e.dmeSet(id, value); }
    void record(const char *tag, uint32_t value) { rothkoHex32(tag, value); }
    uint32_t status() const { return r32(e.ufs, kIs); }
    uint32_t errors() const { return kIsUicError | kIsFatalMask; }
    void ack(uint32_t bits) { w32(e.ufs, kIs, bits); }
    void start(uint32_t mode) {
        until = deadlineMs(500);
        w32(e.ufs, kUicArg1, 0x1571U << 16);
        w32(e.ufs, kUicArg2, 0);
        w32(e.ufs, kUicArg3, mode);
        w32(e.ufs, kUicCmd, 2);
    }
    bool next() {
        IODelay(10);
        return mach_absolute_time() < until;
    }
    uint32_t result() const { return r32(e.ufs, kUicArg2) & 255; }
    uint32_t upmcrs() const { return (r32(e.ufs, kHcs) >> 8) & 7; }
    bool power(uint32_t mode) { return Rothko::requestPower(*this, mode); }
};
uint64_t policyStart = 0;
void policyProgress(uint32_t blocks) {
    uint64_t elapsed = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - policyStart, &elapsed);
    rothkoHex32("BLK", blocks);
    rothkoHex32("USE", static_cast<uint32_t>(elapsed / 1000));
}
