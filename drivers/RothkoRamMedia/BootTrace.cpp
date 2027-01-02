// SPDX-License-Identifier: BSD-2-Clause-Patent
// DEVELOPMENT only. No pathnames, userspace buffers or userspace pointers.
extern "C" void rothkoPmsgStage(const char *, const char *);

#if defined(ROTHKO_LAB_SWIPE)
unsigned rothkoPresentationCount();
#endif
namespace {
using Word = unsigned long long;
static unsigned faults, calls, resumes, failures, events;
#if defined(ROTHKO_LAB_GPU_RECYCLE)
static constexpr unsigned streamSwaps = 24;
#else
[[maybe_unused]] static constexpr unsigned streamSwaps = 3;
#endif

static unsigned next(unsigned &counter)
{
    return __atomic_add_fetch(&counter, 1U, __ATOMIC_RELAXED);
}

#if ROTHKO_UFS_TRACE
static unsigned current(unsigned &counter)
{
    return __atomic_load_n(&counter, __ATOMIC_RELAXED);
}

// Reserve pmsg space for late client stacks in extended samples.
#if defined(ROTHKO_LOW_LOG)
constexpr unsigned denseCalls = 16;
#elif defined(ROTHKO_LIVE_ACM) && ROTHKO_GRAPHICS_SECONDS > 110
constexpr unsigned denseCalls = 512;
#elif defined(ROTHKO_GRAPHICS_SECONDS) && ROTHKO_GRAPHICS_SECONDS > 110
constexpr unsigned denseCalls = ROTHKO_GRAPHICS_SECONDS > 300 ? 512 :
                                ROTHKO_GRAPHICS_SECONDS > 210 ? 1024 : 2048;
#elif defined(ROTHKO_LIVE_ACM) && ROTHKO_GRAPHICS_SECONDS == 80
// Keep space for up to eight CPUs and the CRC trailer in the short SMP lab.
constexpr unsigned denseCalls = 2048;
#else
constexpr unsigned denseCalls = 4096;
#endif

static bool milestone(Word n)
{
    return n && (!(n & (n - 1)) || (n <= 32768 && !(n % 1024)));
}

static const char *strip(const char *name, const char *prefix)
{
    while (*prefix) if (*name++ != *prefix++) return nullptr;
    return name;
}

static bool under(const char *name, const char *prefix)
{
    const char *rest = strip(name, prefix);
    return rest && (!*rest || *rest == '/');
}
#endif

static bool same(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static char *hex(char *p, Word word)
{
    *p++ = '0';
    *p++ = 'x';
    unsigned shift = 60;
    while (shift && !(word >> shift)) shift -= 4;
    for (;;) {
        *p++ = "0123456789abcdef"[(word >> shift) & 15];
        if (!shift) return p;
        shift -= 4;
    }
}
} // namespace

#if ROTHKO_UFS_TRACE
extern "C" unsigned rothkoWindow()
{
#if defined(ROTHKO_GRAPHICS_SECONDS) && defined(ROTHKO_FAST_RESET)
#if defined(ROTHKO_RESIDENT)
    if (residentActive()) return 0;
#endif
    return frozen() ? 0 : ROTHKO_GRAPHICS_SECONDS;
#else
    return 0;
#endif
}

// A missing retained log must not promote an automatic retry to a fresh A/B selection.
extern "C" int rothkoLsPilot(void)
{
#if defined(ROTHKO_LAB_ECM) && defined(ROTHKO_DEDICATED_DATA) && defined(ROTHKO_RESIDENT)
    return rothkoUsbPilot();
#else
    return 0;
#endif
}

extern "C" unsigned rothkoResidentPolling()
{
#if defined(ROTHKO_RESIDENT) && defined(ROTHKO_LAB_ECM)
    return residentActive() && !frozen();
#else
    return 0;
#endif
}

extern "C" void rothkoIconSize(uint64_t width, uint64_t height)
{
#if defined(ROTHKO_RESIDENT) && defined(ROTHKO_LAB_ECM)
    if (rothkoResidentPolling()) labSamples.iconSize(width, height);
#else
    (void)width; (void)height;
#endif
}

extern "C" void rothkoResidentExit(unsigned kind)
{
#if defined(ROTHKO_RESIDENT) && defined(ROTHKO_LAB_ECM)
    if (!rothkoResidentPolling()) return;
    if (kind == 1) labSamples.error(Rothko::LabSamples::appTrap);
    if (kind == 2) labSamples.error(Rothko::LabSamples::appFault);
#else
    (void)kind;
#endif
}

#if defined(ROTHKO_LAB_TIMED_RETURN)
#if !defined(ROTHKO_RESIDENT) || !defined(ROTHKO_DEDICATED_DATA) || !defined(ROTHKO_LAB_ECM)
#error "timed return requires a dedicated resident USB lab"
#endif
// Built into the same kernel. Use the ordinary BSD shutdown path on its own
// thread, never a timer callback, USB receive handler or user-supplied command.
extern "C" int reboot_kernel(int, char *);
// WINDOW can expire between a USB shutdown request and vfs_unmountall,
// before resident mode is admitted. Arbitrate normal reset and BSD shutdown
// at their entry points. Panic and hardware watchdog paths remain independent.
enum : unsigned { labIdle, labReturning, labResetting };
static unsigned returningToAndroid;
static unsigned claimLabExit(unsigned state)
{
    unsigned prior = labIdle;
    __atomic_compare_exchange_n(&returningToAndroid, &prior, state, false,
                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return prior;
}
static void labShutdown(void *, wait_result_t)
{
    liveEvent("AUTORET", 360, 1);
    // RB_AUTOBOOT is zero. Preserve sync, process shutdown and unmounts.
    const int error = reboot_kernel(0, nullptr);
    liveEvent("AUTORET", 360, unsigned(error));
    thread_terminate(current_thread());
}

static void requestLabReturn(unsigned seconds)
{
    if (seconds < 360 || !residentPilot() || claimLabExit(labReturning) != labIdle) return;
    thread_t worker = nullptr;
    const auto rc = kernel_thread_start(labShutdown, nullptr, &worker);
    if (rc == KERN_SUCCESS) {
        thread_deallocate(worker);
        return;
    }
    liveEvent("AUTORET", seconds, unsigned(rc));
    // A failed allocation did not start shutdown. Retry on the next census.
    __atomic_store_n(&returningToAndroid, 0u, __ATOMIC_RELEASE);
}

extern "C" unsigned rothkoHostShutdown()
{
    if (!residentPilot()) return 0u;
    const unsigned prior = claimLabExit(labReturning);
    if (prior != labIdle) return prior == labReturning ? 2u : 0u;
    thread_t worker = nullptr;
    const auto rc = kernel_thread_start(labShutdown, nullptr, &worker);
    if (rc == KERN_SUCCESS) {
        thread_deallocate(worker);
        return 1u;
    }
    liveEvent("AUTORET", 999, unsigned(rc));
    __atomic_store_n(&returningToAndroid, 0u, __ATOMIC_RELEASE);
    return 0u;
}
#endif

#if defined(ROTHKO_LAB_SWIPE)
#if !defined(ROTHKO_LAB_TIMED_RETURN) || !defined(ROTHKO_LAB_MALI_METAL) || !defined(ROTHKO_FOCAL_HID)
#error "swipe test needs timed Metal and touch"
#endif
#include "LabSwipe.h"
static_assert(Ecm::width == RothkoSwipe::width && Ecm::height == RothkoSwipe::height);
static unsigned swipeRequest;
extern "C" unsigned rothkoSwipeRequest()
{
    return __atomic_load_n(&swipeRequest, __ATOMIC_ACQUIRE);
}
extern "C" void rothkoSwipeGap(unsigned sample, unsigned status)
{
    liveEvent("SWGAP", sample, status);
}
extern "C" void rothkoSwipeEvent(unsigned step, unsigned result)
{
    liveEvent("SWIPE", step, result);
}
extern "C" void rothkoRghaEvent(unsigned stage, unsigned value)
{
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
    conversionLog.frame(stage, value, rothkoTraceUsec());
#endif
    liveEvent("RGFRAME", stage, value);
}
extern "C" void rothkoScanEvent(unsigned seq, const RothkoSwipe::Scan *scan)
{
    unsigned split;
    unsigned result = scan->compare(nullptr, split);
    if (!__atomic_exchange_n(&previewBusy, 1u, __ATOMIC_ACQUIRE)) {
        if (__atomic_load_n(&previewSeq, __ATOMIC_ACQUIRE) == seq)
            result = scan->compare(preview, split);
        __atomic_store_n(&previewBusy, 0u, __ATOMIC_RELEASE);
    }
    liveEvent("MSCAN", RothkoSwipe::Scan::wire(seq, split), result);
}
static void scheduleSwipe(unsigned seconds)
{
    // The startup census has one producer.
    static RothkoSwipe::Schedule schedule{};
    unsigned step = schedule.offer(seconds);
    if (step) {
        unsigned permit = 0;
        // Exercise the first lock frame while it is fresh. This checks
        // startup progress without advancing admission or the watchdog.
        constexpr unsigned needed = windowStarted | dataMounted | framePresented | touchBound;
        unsigned spring[4], backboard[4];
        if (residentPilot() && !frozen() &&
            __atomic_load_n(&residentEvidence, __ATOMIC_ACQUIRE) == needed &&
            labSamples.read(4, spring) && labSamples.read(5, backboard) &&
            RothkoSwipe::current(seconds, spring, backboard) &&
            !__atomic_exchange_n(&previewBusy, 1u, __ATOMIC_ACQUIRE)) {
            const unsigned seq = __atomic_load_n(&previewSeq, __ATOMIC_RELAXED);
            const unsigned presented = rothkoPresentationCount();
            bool matches = RothkoSwipe::scene(preview, step == 4 ? 1 : step);
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
            matches = matches || startupLock.allow(step, seq, presented);
#endif
            if (schedule.matches(step, seq, presented) && matches) permit = seq;
            __atomic_store_n(&previewBusy, 0u, __ATOMIC_RELEASE);
        }
        if (schedule.finish(seconds, permit)) rothkoSwipeEvent(step, 3);
        if (!permit) step = 0;
    }
    __atomic_store_n(&swipeRequest, step, __ATOMIC_RELEASE);
}
#endif

extern "C" void rothkoResidentSample(unsigned seconds, unsigned spring, unsigned backboard)
{
#if defined(ROTHKO_RESIDENT) && defined(ROTHKO_LAB_ECM)
    if (!rothkoResidentPolling() || seconds <= ROTHKO_GRAPHICS_SECONDS) return;
    // Publish zero for a missing process instead of keeping its last PID.
    const uint64_t stamp = uint64_t(seconds) << 8;
    labSamples.census(stamp | 1, spring, UINT64_MAX);
    labSamples.census(stamp | 2, backboard, UINT64_MAX);
#if defined(ROTHKO_LAB_TIMED_RETURN)
    requestLabReturn(seconds);
#endif
#else
    (void)seconds; (void)spring; (void)backboard;
#endif
}

extern "C" unsigned rothkoMaliWindow()
{
#if defined(ROTHKO_LAB_MALI_LIVE)
    return rothkoWindow();
#else
    return 0;
#endif
}
#endif

#if defined(ROTHKO_MOBILE_DISPLAY)
static unsigned volatileDataReady;
extern "C" bool native_aks_state_enabled()
{
    return __atomic_load_n(&volatileDataReady, __ATOMIC_ACQUIRE) != 0;
}
#endif

#if defined(ROTHKO_LAB_DAMAGE)
// Only a successful HID down can start a measurement. Do not store coordinates.
static uint64_t lastTouchDown;
extern "C" uint64_t rothkoTouchDown()
{
    return __atomic_load_n(&lastTouchDown, __ATOMIC_ACQUIRE);
}
#endif

// One producer increments the sequence under the display copy lock.
// Share the sampling decision so dropped records cost no full RGB pass.
extern "C" bool rothkoSampleCommit(unsigned sequence)
{
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
    if (sequence && sequence <= 8) return true;
#endif
#if defined(ROTHKO_RESIDENT)
    if (residentActive()) return false;
#endif
    return sequence && (sequence <= 48 || (!(sequence % 128) && sequence <= 16384));
}

extern "C" unsigned rothkoTrace35(const char *kind, Word a, Word b, Word c)
{
#if defined(ROTHKO_LAB_SWIPE) && defined(ROTHKO_LAB_DAMAGE) && defined(ROTHKO_LAB_MALI_METAL)
    if (same(kind, "MCOMMIT") && a <= 8) conversionLog.commit(a, b, c, rothkoTraceUsec());
#endif
    unsigned ticket = 0;
#if defined(ROTHKO_RESIDENT)
    if (residentActive()) {
#if defined(ROTHKO_LAB_TIMED_RETURN)
        // PID 1 may exit before vfs_unmountall. A fast reset here would
        // interrupt the orderly shutdown already in progress.
        if (same(kind, "CLEAN") && __atomic_load_n(&returningToAndroid, __ATOMIC_ACQUIRE)) return 0;
#endif
        // PID 1 event returns still need a nonzero call ticket. Drop hot
        // trace records without touching the rolling pmsg slot or USB FIFO.
        if (same(kind, "CALL")) return next(calls);
        if (!same(kind, "CLEAN") && !same(kind, "KSTATE") && !same(kind, "APPTRAP") &&
            !same(kind, "VMERR") && !same(kind, "UFSERR") && !same(kind, "BIOERR") &&
            !same(kind, "VRERR") && !same(kind, "NOSPACE")) return 0;
    } else {
        unsigned bit = 0;
        if (same(kind, "WINDOW") && a == ROTHKO_GRAPHICS_SECONDS && b == 4096 && !c) bit = windowStarted;
        if (same(kind, "RAMVAR") && a == 8 && !b && c == 197) bit = dataMounted;
        if (same(kind, "MCOMMIT") && a >= 2 && b && c == 3) bit = framePresented;
        if (same(kind, "FTHID") && a == 4 && b) bit = touchBound;
        if (same(kind, "LIVE") && (a >> 8) == ROTHKO_GRAPHICS_SECONDS && b > 1) {
            if ((a & 255) == 1) bit = springBoardLive;
            if ((a & 255) == 2) bit = backboardLive;
        }
        if ((same(kind, "FTHID") && (a == 5 || (a == 4 && !b && c))) ||
            same(kind, "BIOERR") || same(kind, "VRERR") || same(kind, "NOSPACE") ||
            (same(kind, "APPSEED") && b)) bit = startupError;
        if (bit) __atomic_fetch_or(&residentEvidence, bit, __ATOMIC_RELEASE);
#if defined(ROTHKO_LAB_SWIPE)
        if (same(kind, "CENSUS")) scheduleSwipe(unsigned(a));
#endif
    }
#endif
#if defined(ROTHKO_LAB_ECM)
    using S = Rothko::LabSamples;
    if (kind[0] == 'K' && same(kind, "KSTATE")) labSamples.error(S::kstate);
    else if (kind[0] == 'A' && same(kind, "APPFAULT")) labSamples.error(S::appFault);
    else if (kind[0] == 'A' && same(kind, "APPTRAP")) labSamples.error(S::appTrap);
    else if (kind[0] == 'V' && same(kind, "VMERR")) labSamples.error(S::vmError);
    else if (kind[0] == 'U' && same(kind, "UFSERR")) labSamples.ufsFailure(b, c);
    else if (kind[0] == 'T' && same(kind, "TURUA"))
        labSamples.tur.save(1, unsigned(a), unsigned(b), unsigned(c));
    else if (kind[0] == 'S' && same(kind, "SMPCORE")) labSamples.core(a, unsigned(b), unsigned(c));
    else if (kind[0] == 'V' && same(kind, "VRERR")) labSamples.error(S::verifyError);
    else if (kind[0] == 'B' && same(kind, "BIOERR")) labSamples.error(S::bioError);
    else if (kind[0] == 'N' && same(kind, "NOSPACE")) labSamples.error(S::noSpace);
#if defined(ROTHKO_DISPLAY_AB)
    else if (kind[0] == 'M' && same(kind, "MCPY")) labSamples.present(a, false, b, c);
    else if (kind[0] == 'M' && same(kind, "MTAIL")) labSamples.present(a, true, b, c);
#endif
    else if (kind[0] == 'M' && same(kind, "MREAD")) labSamples.readback(c != 0);
    else if (kind[0] == 'L' && same(kind, "LIVE")) labSamples.census(a, unsigned(b), c);
    else if (kind[0] == 'S' && same(kind, "SETWAIT")) labSamples.setup(a, unsigned(b), c);
    else if (kind[0] == 'R' && same(kind, "RAMVAR")) labSamples.data(unsigned(a), unsigned(b), unsigned(c));
#endif
#if defined(ROTHKO_MOBILE_DISPLAY)
    if (same(kind, "RAMVAR") && a == 8 && !b && c == 197)
        __atomic_store_n(&volatileDataReady, 1u, __ATOMIC_RELEASE);
#endif
    if (same(kind, "FAULT")) {
        ticket = next(faults);
#if ROTHKO_UFS_TRACE
        if (ticket > (denseCalls < 512 ? denseCalls : 512) && !milestone(ticket)) return 0;
#else
        if (ticket > 32 && ticket != 128 && ticket != 512 && ticket != 2048) return 0;
#endif
    } else if (same(kind, "CALL")) {
        ticket = next(calls);
#if ROTHKO_UFS_TRACE
        if (ticket > denseCalls) {
            rothkoLastCall(ticket, static_cast<unsigned>(a), ~0u);
            if (!milestone(ticket)) return ticket;
        }
        b = current(faults);
        c = rothkoTraceUsec();
    } else if (same(kind, "RETURN") && a > denseCalls) {
        rothkoLastCall(static_cast<unsigned>(a), static_cast<unsigned>(b), static_cast<unsigned>(c));
        if (!milestone(a)) return 0;
    } else if (same(kind, "FCNTL") || same(kind, "SIGREAD") ||
               same(kind, "SIGADD") || same(kind, "SIGDONE")) {
        static unsigned steps;
        if (next(steps) > 512) return 0;
    } else if (same(kind, "IOFEED")) {
        static unsigned ioReloads;
        if (next(ioReloads) > 6) return 0;
    } else if (same(kind, "WDT") || same(kind, "RELOAD") || same(kind, "SYSIO")) {
#if (defined(ROTHKO_SPARSE_VAR) || defined(ROTHKO_DEDICATED_DATA)) && \
    defined(ROTHKO_CPU_COMPOSITOR) && defined(ROTHKO_FAST_RESET)
        // SYSIO counts successful requests under the SystemOS device lock.
        // A timer tick or a repeated census alone cannot renew the watchdog.
        if (same(kind, "SYSIO") && a >= 32768 && !(a % 16384)) {
            const unsigned call = current(calls);
            if (call >= 4096) rothkoEventProgress(call, unsigned(a));
        }
#endif
        static unsigned samples;
        if (next(samples) > 192) return 0;
    } else if (same(kind, "CACHE")) {
        static unsigned reads;
        if (next(reads) > 256) return 0;
    } else if (same(kind, "UFSERR") || same(kind, "VRERR") ||
               same(kind, "BIOERR") || same(kind, "VMERR") ||
               same(kind, "UTPEND") || same(kind, "UTPREG")) {
        static unsigned transport, verify, media, faultsVM, end, regs;
        unsigned &budget = same(kind, "UFSERR") ? transport : same(kind, "VRERR") ? verify :
            same(kind, "BIOERR") ? media : same(kind, "VMERR") ? faultsVM :
            same(kind, "UTPEND") ? end : regs;
        if (next(budget) > 32) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "SLIDE")) {
        // Keep launchd's shared cache placement even when generic events fill up.
        static unsigned slides;
        if (next(slides) > 1) return 0;
    } else if (same(kind, "APPMAP") || same(kind, "MAIR")) {
        static unsigned maps, registers;
        if (same(kind, "MAIR") ? next(registers) > 1 : next(maps) > 16) return 0;
    } else if ((same(kind, "CHILD") && (c >> 32) == 10) ||
               (same(kind, "APPSTART") && a == 20)) {
        // Preserve Setup launches and SpringBoard exits past the shared quota.
        static unsigned launches, exits;
        if (next(same(kind, "CHILD") ? exits : launches) > 32) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "KLOCK") || same(kind, "KVNODE") || same(kind, "KFRAME")) {
        static unsigned context;
        if (next(context) > 17) return 0;
    } else if (same(kind, "PIDSLOW") || same(kind, "PIDRET")) {
        static unsigned slow, result;
        if (next(same(kind, "PIDSLOW") ? slow : result) > 64) return 0;
    } else if (same(kind, "SMALLIO")) {
        static unsigned small;
        if (next(small) > 128) return 0;
    } else if (same(kind, "ACTIVE")) {
        // Keep every permitted renewal even after the task log fills up.
        static unsigned renewals;
        if (next(renewals) > 42) return 0;
    } else if (same(kind, "SPAWN") || same(kind, "EXEC") || same(kind, "CHILD") ||
               same(kind, "KEVENT") ||
               same(kind, "SERVICES")) {
        static unsigned jobs;
        if (next(jobs) > 768) return 0;
    } else if (same(kind, "FRAMEPATH") || same(kind, "DSISNAP") || same(kind, "DSISTART") || same(kind, "DSICON") ||
               same(kind, "DSICMD") || same(kind, "DSIFSM") || same(kind, "OVLDMA") ||
               same(kind, "OVLDMAB") || same(kind, "DISPCG") || same(kind, "DSICG") ||
               same(kind, "OVLCG") || same(kind, "DISPPWR") || same(kind, "DISPPWRB") ||
               same(kind, "DSISYNC") || same(kind, "DISPLAY") || same(kind, "DSIEND") || same(kind, "MIRROR") ||
               same(kind, "CHECKFB") || same(kind, "DSIMODE") || same(kind, "MUTEX") ||
               same(kind, "OVERLAY") || same(kind, "EXTENT") || same(kind, "LAYER") ||
               same(kind, "FORMAT") || same(kind, "FBMAP") || same(kind, "FBATTR") || same(kind, "FBPAGE") ||
               same(kind, "GOP") || same(kind, "PANEL") || same(kind, "SCANOUT") ||
               same(kind, "WINDOW") || same(kind, "CENSUS") || same(kind, "REGISTRY") ||
               same(kind, "APPSTART") || same(kind, "APPCALL") || same(kind, "APPERROR") ||
               same(kind, "LIVE")) {
        static unsigned samples;
        if (same(kind, "WINDOW")) ticket = static_cast<unsigned>(rothkoTraceUsec());
        else if (next(samples) > 2850) {
#if defined(ROTHKO_GRAPHICS_SECONDS) && ROTHKO_GRAPHICS_SECONDS > 300
            // Reserve 3 roles per census after the shared budget is exhausted.
            static unsigned lateLive;
            unsigned role = unsigned(a & 255);
            if (!same(kind, "LIVE") || (role != 1 && role != 2 && role != 20) ||
                next(lateLive) > 96) return 0;
#else
            return 0;
#endif
        }
    } else if (same(kind, "MPOWER") || same(kind, "MWAIT")) {
        static unsigned powers, waits;
        if (next(same(kind, "MPOWER") ? powers : waits) > 8) return 0;
    } else if (same(kind, "LSFOOT") || same(kind, "LSHIWAT") ||
               same(kind, "LSBAND") || same(kind, "LSPRESS")) {
        static unsigned lsmem;
        if (next(lsmem) > 96) return 0;
    } else if (same(kind, "RAWIO")) {
        static unsigned rawSamples;
        if (next(rawSamples) > 48) return 0;
    } else if (same(kind, "BLKCALL")) {
        static unsigned blocks;
        ticket = next(blocks);
        if (ticket > 24) return 0;
        c = ticket;
    } else if (same(kind, "BLKDONE")) {
        if (!a || a > 24) return 0;
    } else if (same(kind, "VARPAGES")) {
        static unsigned pages;
        if (next(pages) > 72) return 0;
    } else if (same(kind, "NOSPACE")) {
        static unsigned full;
        if (next(full) > 40) return 0;
    } else if (same(kind, "ACTWAIT") || same(kind, "ACTFRAME")) {
        static unsigned waits, frames;
        if (same(kind, "ACTWAIT") ? next(waits) > 16 : next(frames) > 384) return 0;
    } else if (same(kind, "SETWAIT") || same(kind, "SETFRAME")) {
        static unsigned waits, frames;
        if (same(kind, "SETWAIT") ? next(waits) > 32 : next(frames) > 384) return 0;
    } else if (same(kind, "LSWAIT") || same(kind, "LSRECV")) {
        static unsigned waits, frames;
        if (same(kind, "LSWAIT") ? next(waits) > 64 : next(frames) > 800) return 0;
    } else if (same(kind, "LSAPPS")) {
        static unsigned appSamples;
        if (next(appSamples) > 64) return 0;
    } else if (same(kind, "LSLOOK")) {
        static unsigned look;
        if (next(look) > 128) return 0;
    } else if (same(kind, "LSWORK") || same(kind, "LSWPC") || same(kind, "LSLIVE")) {
        static unsigned work;
        if (next(work) > 400) return 0;
    } else if (same(kind, "CPUS")) {
        static unsigned summaries;
        if (next(summaries) > 72) return 0;
    } else if (same(kind, "CPUVOTE") || same(kind, "VOTELVT") || same(kind, "VOTERAW")) {
        static unsigned votes;
        if (next(votes) > 12) return 0;
    } else if (same(kind, "FDVOTE") || same(kind, "FDAPPLY") || same(kind, "FDRESET")) {
        static unsigned frequencyRecords;
        if (next(frequencyRecords) > 24) return 0;
    } else if (same(kind, "GCLIENT")) {
        static unsigned stages[5];
        if (!a || a > 5 || next(stages[a-1]) > 1) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "APPVIEW") || same(kind, "APPLIVE")) {
        static unsigned appView;
        if (next(appView) > 2) return 0;
    } else if (same(kind, "APPLS")) {
        static unsigned appLs;
        if (next(appLs)>1) return 0;
    } else if (same(kind, "LSRENAME")) {
        static unsigned renameResults[2];
        if (!a || a > 2 || next(renameResults[a-1]) > 16) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "APPLOOK")) {
        static unsigned lookups[32];
        if (!a || a > 32 || next(lookups[a-1]) > 6) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "APPEXEC")) {
        // Keep service and app images independent of the high volume task quota.
        static unsigned images[15];
        if (!a || a > 15 || next(images[a - 1]) > 8) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "APPSTEP")) {
#if defined(ROTHKO_FAST_RESET) && (defined(ROTHKO_VARSTORE) || defined(ROTHKO_SPARSE_VAR)) && (ROTHKO_VAR_BYTES == 4294967296ULL || defined(ROTHKO_DEDICATED_DATA))
        // Before the first dyld header. Only advance on completed file
        // syncs, bounded by the sealed manifest and a separate deadline.
        static Word files, copied, began, last;
        if (!a || a > 6016 || a % 64 || a <= files || !b || b > 1243458174ULL ||
            b < copied || c || finalHeader || !timedPilot()) return 0;
        files = a;
        copied = b;
        const Word now = rothkoTraceUsec();
        if (!began) began = now;
        if (now - began <= 180000000ULL && (!last || now - last >= 10000000ULL)) {
            cacheWdt[2] = 0x1971;
            __asm__ volatile("dsb sy" ::: "memory");
            last = now;
        }
        if (a != 64 && a % 512 && a != 6016) return 0;
#else
        return 0;
#endif
    } else if (same(kind, "APPMIG")) {
        static unsigned appMigration;
        if (next(appMigration) > 1) return 0;
    } else if (same(kind, "APPSEED") || same(kind, "APPFILES")) {
        static unsigned appCopy;
        if (next(appCopy) > 2) return 0;
    } else if (same(kind, "RAMBEGIN") || same(kind, "RAMCHECK") ||
               same(kind, "RAMBANK") || same(kind, "RAMEND")) {
        static unsigned sweepEvents;
        if (next(sweepEvents) > 8) return 0;
    } else if (same(kind, "CORECHECK")) {
        static unsigned checks;
        if (a >= 8 || next(checks) > 8) return 0;
    } else if (same(kind, "SMPTICK")) {
        static unsigned ticks[8];
        const unsigned cpu = (a >> 16) & 255;
        if (cpu >= 8 || next(ticks[cpu]) > 72) return 0;
    } else if (same(kind, "SMPCORE") || same(kind, "SMPHAND")) {
        static unsigned snapshots[8], transitions[8];
        const unsigned cpu = (a >> 16) & 255;
        if (cpu >= 8) return 0;
        if (same(kind, "SMPCORE") ? next(snapshots[cpu]) > 72 : next(transitions[cpu]) > 8) return 0;
    } else if (same(kind, "SMPSTEP") || same(kind, "SMPIRQ") || same(kind, "SMPBOOT") || same(kind, "SMPRESET")) {
        static unsigned smpEvents;
        if (next(smpEvents) > 192) return 0;
    } else if (same(kind, "SPAWNLIM")) {
        static unsigned limits;
        if (next(limits) > 192) return 0;
    } else if (same(kind, "LSKERN")) {
        static unsigned kernelFrames;
        if (next(kernelFrames) > 320) return 0;
    } else if (same(kind, "LSEXIT") || same(kind, "LSFLAGS") || same(kind, "LSMEM") ||
               same(kind, "LSLAST") || same(kind, "LSSEND") || same(kind, "LSFAIL") ||
               same(kind, "LSPATH") || same(kind, "LSFRAME") || same(kind, "LSSTACK") ||
               same(kind, "LSTRAP")) {
        static unsigned lsEvents;
        if (next(lsEvents) > 608) return 0;
    } else if (same(kind, "MSBWAIT") || same(kind, "MSBFRAME")) {
        static unsigned reports, frames;
        if (same(kind, "MSBWAIT") ? next(reports) > 64 : next(frames) > 1500) return 0;
    } else if (same(kind, "MARM") || same(kind, "MCTX") || same(kind, "MWORDS") ||
               same(kind, "MSEED") || same(kind, "MGATE") || same(kind, "MLIST")) {
        static unsigned contexts;
        if (next(contexts) > 1000) return 0;
    } else if (same(kind, "MUPDATE")) {
        static unsigned updates;
        if (next(updates) > 8) return 0;
    } else if (same(kind, "MBLOCK")) {
        static unsigned blocks;
        if (next(blocks) > 24) return 0;
    } else if (same(kind, "MRENDER") || same(kind, "MSLIMIT")) {
        static unsigned renders, limits;
        if (next(same(kind, "MRENDER") ? renders : limits) > 8) return 0;
    } else if (same(kind, "MSABI")) {
        static unsigned replies;
        if (next(replies) > 8) return 0;
    } else if (same(kind, "FTHEAD") || same(kind, "FTGRID")) {
        static unsigned grid;
        if (next(grid) > 40) return 0;
    } else if (same(kind, "FTSCAN")) {
        // The poller emits at 0, 500, ... 10000. Never lose cumulative
        // report counts just because down/up traces reached their limit.
        static unsigned scans;
        if (next(scans) > 21) return 0;
#if defined(ROTHKO_LAB_KEYS)
    } else if (same(kind, "KEYHID") || same(kind, "KEYSCAN") || same(kind, "KEYSEND")) {
        static unsigned keys, scans, sent;
        if (same(kind, "KEYHID") ? next(keys) > 24 :
            same(kind, "KEYSCAN") ? next(scans) > 48 : next(sent) > 96) return 0;
#endif
    } else if (same(kind, "FTHID") || same(kind, "FTRX") || same(kind, "FTSEND")) {
        static unsigned input;
        if (next(input) > 96) return 0;
#if defined(ROTHKO_LAB_DAMAGE)
        if (!a && !b && same(kind,"FTSEND")) {
            const uint64_t stamp = rothkoTraceUsec();
            ticket = unsigned(stamp);
            __atomic_store_n(&lastTouchDown, stamp, __ATOMIC_RELEASE);
        }
    } else if (same(kind,"MTOUCH")) {
        static unsigned samples;
        if (next(samples)>48) return 0;
#endif
    } else if (same(kind, "FTBUS") || same(kind, "FTPINS") || same(kind, "FTPOWER") ||
               same(kind, "FTVOLT") || same(kind, "FTSTART") ||
               same(kind, "FTID") || same(kind, "MBOX") || same(kind, "MREAD")) {
        static unsigned observations;
        if (next(observations) > 48) return 0;
#if defined(ROTHKO_USB_SERVER)
    } else if (same(kind, "SSHLOAD")) {
        static unsigned mounts;
        if (next(mounts) > 6) return 0;
    } else if (same(kind, "SSHSTART") || same(kind, "SSHIMAGE") || same(kind, "SSHEXIT") || same(kind, "SSHLOOK") ||
               same(kind, "SSHPOL") || same(kind, "SSHLCOK")) {
        static unsigned jobs;
        if (next(jobs) > 96) return 0;
#endif
    } else if (same(kind, "MFENCE")) {
        // A synchronous submit returned while another job owned the slot.
        static unsigned reacquired;
        if (next(reacquired) > 8) return 0;
    } else if (kind[0] == 'M' && (same(kind, "MALISVC") || same(kind, "MLIVE") ||
               same(kind, "MLIVECMP") || same(kind, "MPOST") || same(kind, "MRUN") ||
               same(kind, "MRETURN") || same(kind, "MENTRY"))) {
        // One eight-submit trace needs 67 records before shutdown. F46dq
        // exhausted the shared 64-event limit during the seventh submit.
        static unsigned residentRecords;
        if (next(residentRecords) > 80) return 0;
    } else if (same(kind, "MALICLOSE") || same(kind, "MSYNCMAP")) {
        static unsigned closeRecords;
        if (next(closeRecords) > 8) return 0;
    } else if (same(kind, "GRESET") || same(kind, "GASEND") ||
               same(kind, "GQUIET") || same(kind, "GREF")) {
        static unsigned powerRecords;
        if (next(powerRecords) > 16) return 0;
#if defined(ROTHKO_LAB_GPU_PAIR)
    } else if (same(kind, "GSOURCE") || same(kind, "GBLEND") || same(kind, "GWAIT")) {
        static unsigned surfaces;
#if defined(ROTHKO_LAB_GPU_STREAM)
        if (next(surfaces) > 3*streamSwaps) return 0;
    } else if (same(kind, "GCORES")) {
        static unsigned coreMasks;
        if (next(coreMasks)>1) return 0;
    } else if (same(kind, "GWORK")) {
        static unsigned timings;
        if (next(timings)>streamSwaps) return 0;
    } else if (same(kind, "GOVER")) {
        static unsigned overlays;
        if (next(overlays)>streamSwaps) return 0;
    } else if (same(kind, "GSTEP") || same(kind, "GSTREAM")) {
        static unsigned steps;
        if (next(steps) > streamSwaps+1) return 0;
#else
        if (next(surfaces) > 3) return 0;
#endif
    } else if (same(kind, "GAPPEND")) {
        static unsigned append;
        if (next(append) > 1) return 0;
    } else if (same(kind, "GFENCE")) {
        static unsigned fence;
        if (next(fence) > 1) return 0;
    } else if (same(kind, "GFIRST")) {
        static unsigned firstJob;
        if (next(firstJob) > 1) return 0;
#endif
    } else if (same(kind,"GLOSS")) {
        static unsigned losses;
        if (next(losses)>1) return 0;
    } else if (same(kind, "GQUEUE") || same(kind, "GRESULT") || same(kind, "GPIXEL")) {
        static unsigned gpuRecords;
#if defined(ROTHKO_LAB_GPU_TILE)
        if (next(gpuRecords) > 194) return 0;
    } else if (same(kind, "GTILE") || same(kind, "GSCAN")) {
        static unsigned tileRecords;
#if defined(ROTHKO_LAB_GPU_STREAM)
        if (next(tileRecords) > 2*streamSwaps) return 0;
#else
        if (next(tileRecords) > 2) return 0;
#endif
    } else if (same(kind, "GPRE")) {
        static unsigned sleepRecords;
        if (next(sleepRecords) > 1) return 0;
    } else if (same(kind, "GDVM") || same(kind, "GCLK")) {
        static unsigned meterRecords;
        if (next(meterRecords) > 4) return 0;
#else
        if (next(gpuRecords) > 50) return 0;
#endif
    } else if (same(kind, "DSIPATH") || same(kind, "DSIGATE") || same(kind, "DSIPULSE") || same(kind, "DSIDRAIN")) {
        static unsigned lightSamples;
        if (next(lightSamples) > 128) return 0;
    } else if (same(kind, "DSILIGHT") || same(kind, "DSIWAIT")) {
        static unsigned lights;
        if (next(lights) > 32) return 0;
    } else if (same(kind, "MCPY") || same(kind, "MTAIL")) {
        static unsigned presentation;
        if (next(presentation) > 96) return 0;
    } else if (same(kind, "MQUEUE")) {
        static unsigned queued;
        if (next(queued) > 56) return 0;
    } else if (same(kind, "MLAYER") || same(kind, "MDIMS")) {
        static unsigned layers;
        if (next(layers) > 48) return 0;
    } else if (same(kind, "MSURFIO")) {
        // Independent of the display roles and the resident timing quota.
        static unsigned clientIo;
        if (next(clientIo) > 24) return 0;
    } else if (same(kind, "MFBOP") || same(kind, "MSURFOP")) {
        static unsigned fb, surf;
        if (next(same(kind, "MFBOP") ? fb : surf) > 160) return 0;
    } else if (same(kind, "CPUDISP")) {
        static unsigned publication;
        if (next(publication) > 8) return 0;
    } else if (same(kind, "MSTACK") || same(kind, "MFRAME")) {
        static unsigned stacks;
        if (next(stacks) > 22 * 17) return 0;
    } else if (same(kind, "MREFRESH") || same(kind, "MKICK")) {
        static unsigned refresh, kicks;
        if (next(same(kind, "MKICK") ? kicks : refresh) > 48) return 0;
    } else if (same(kind, "MSEND") || same(kind, "AKSPID")) {
        static unsigned sends, openers;
        if (next(same(kind, "MSEND") ? sends : openers) > 48) return 0;
    } else if (same(kind, "MOBILE") || same(kind, "MCLIENT") || same(kind, "AKSSTATE") ||
               same(kind, "MSWAP")) {
        static unsigned init, clients, aks, swaps;
        unsigned &budget = same(kind, "MOBILE") ? init : same(kind, "MCLIENT") ? clients :
            same(kind, "AKSSTATE") ? aks : swaps;
        if (next(budget) > 48) return 0;
#if defined(ROTHKO_LAB_DAMAGE)
    } else if (same(kind, "MBLIT")) {
        static unsigned blits;
        if (next(blits) > streamSwaps) return 0;
    } else if (same(kind, "MBAND")) {
        static unsigned bands;
        if (next(bands) > streamSwaps) return 0;
    } else if (same(kind, "MDIRTY")) {
        static unsigned copies;
        if (next(copies) > 48) return 0;
#endif
    } else if (same(kind, "MCOMMIT")) {
        if (!rothkoSampleCommit(unsigned(a))) return 0;
        ticket = static_cast<unsigned>(rothkoTraceUsec());
    } else if (same(kind, "APPFAULT") || same(kind, "APPATTR") || same(kind, "APPTRAP") || same(kind, "APPESR") ||
               same(kind, "APPSTACK") || same(kind, "APPFRAME")) {
        static unsigned traps;
        // Four full traps already require 76 records, before other roles.
        if (next(traps) > 128) return 0;
    } else if (same(kind, "IOPATH") || same(kind, "IOCHILD") || same(kind, "IOPROP")) {
        static unsigned discovery[3];
        if (a < 1 || a > 3 || !b || next(discovery[a - 1]) > 96) return 0;
    } else if (same(kind, "IOFIND") || same(kind, "IOITER") || same(kind, "IONOTIFY") ||
               same(kind, "IOOPEN") || same(kind, "IOMETHOD")) {
        // Per-role budgets prevent IOSurface traffic from hiding later matches.
        static unsigned matches[3], methods[3];
        if (a < 1 || a > 3) return 0;
        if (same(kind, "IOMETHOD")) {
            if (next(methods[a - 1]) > 48) return 0;
        } else if (next(matches[a - 1]) > 128) return 0;
    } else if (same(kind, "SPRING") || same(kind, "BACKBOARD")) {
        static unsigned samples;
        if (next(samples) > 64) return 0;
    } else if (same(kind, "SIGNAL") || same(kind, "FRAME") || same(kind, "MEMORY") ||
               same(kind, "EFIRUN") || same(kind, "EFISPAN") || same(kind, "EFIHOLE") || same(kind, "RAMDIR2")) {
        static unsigned samples;
        if (next(samples) > 160) return 0;
    } else if (same(kind, "LOOKUP")) {
        static unsigned lookups;
        if (next(lookups) > 256) return 0;
    } else if (same(kind, "PROGRESS") || same(kind, "REGION") || same(kind, "REASON")) {
        // Keep terminal evidence independent of the generic event budget.
        static unsigned critical;
        if (!same(kind, "REASON") && next(critical) > 128) return 0;
#else
        if (ticket > 128 && ticket != 512 && ticket != 2048) return 0;
#endif
    } else if (same(kind, "RESUME")) {
        if (next(resumes) > 32) return 0;
    } else if (same(kind, "FAIL") || same(kind, "BREAK") || same(kind, "CONTEXT") ||
               same(kind, "KSTATE")) {
        if (next(failures) > 16) return 0;
    } else if (!same(kind, "RESULT") && !same(kind, "RETURN")) {
        if (next(events) > 64) return 0;
    }
    // Four hexadecimal fields. CALL, FAULT and BLKCALL issue tickets. RETURN/RESULT
    // carry the corresponding request ticket in field a, even across sleeps.
    char line[4 * 19];
    char *p = hex(line, ticket);
    const Word values[] = {a, b, c};
    for (Word value : values) {
        *p++ = ' ';
        p = hex(p, value);
    }
    *p = 0;
#if defined(ROTHKO_LAB_GPU_RELEASE)
    if (const unsigned tag = Rothko::GpuCapture::code(kind)) {
        char buf[192];
        const unsigned n = formatStage(buf, kind, line);
        bool finish = false;
        unsigned reason = 0;
        // Never enter the unlocked panic fallback for a GPU record.
        if (!writeRecord(buf, n, kPmsgCap, false, [&] {
            finish = gpuCapture.append(tag, ticket, a, b, c);
        }, &reason)) gpuCapture.reject(tag,reason);
        if (finish) gpuCapture.seal(logCrc);
    } else
#endif
    {
        rothkoPmsgStage(kind, line);
    }
#if defined(ROTHKO_RESIDENT)
#if defined(ROTHKO_LAB_TIMED_RETURN)
    if (same(kind, "WINDOW") && c == 1 &&
        __atomic_load_n(&returningToAndroid, __ATOMIC_ACQUIRE) == labReturning) return ticket;
#endif
    if (same(kind, "WINDOW") && c == 1 && a == ROTHKO_GRAPHICS_SECONDS && b > 4096 && enterResident()) {
        ROTHKO_MARK("RESIDE");
        return ticket;
    }
#endif
#if defined(ROTHKO_LIVE_ACM)
    // No raw pmsg, pointer fields, names or data supplied by applications.
#if defined(ROTHKO_USB_SERVER)
    if (same(kind, "SSHLOAD") || same(kind, "SSHSTART") || same(kind, "SSHIMAGE") || same(kind, "SSHEXIT") ||
        same(kind, "SSHLCOK"))
        liveEvent(kind, unsigned(a), unsigned(b));
#endif
#if defined(ROTHKO_LAB_KEYS)
    if (same(kind, "KEYHID") || same(kind, "KEYSEND")) liveEvent(kind, unsigned(a), unsigned(b));
#endif
#if defined(ROTHKO_LAB_BACKLIGHT)
    if (same(kind, "DSILIGHT")) liveEvent(kind, unsigned(a), unsigned(b));
#endif
    bool sendCpus = same(kind, "CPUS");
#if defined(ROTHKO_SPARSE_VAR)
    // One TX FIFO. Leave alternate snapshots free for the adjacent
    // VARPAGES packet without polling or waiting for a host transfer.
    static unsigned cpuPackets;
    if (sendCpus) sendCpus = next(cpuPackets) & 1u;
#endif
    if (same(kind, "RELOAD") || same(kind, "ACTIVE") || sendCpus ||
        same(kind, "MCOMMIT") || same(kind, "FTHID") || same(kind, "FTSEND") ||
        same(kind, "SYSIO") || same(kind, "VARPAGES") ||
        same(kind, "APPLS") || same(kind, "LSRENAME"))
        liveEvent(kind, unsigned(a), unsigned(b));
    if (same(kind, "MREAD") || same(kind, "FTSCAN"))
        liveEvent(kind, unsigned(a), unsigned(c));
    if (same(kind, "WINDOW")) {
        if (c == 1) stopLive();
        else liveEvent("WINDOW", unsigned(c), 0);
    }
#endif
#if defined(ROTHKO_FAST_RESET)
#if defined(ROTHKO_DEDICATED_DATA) && defined(ROTHKO_RESIDENT) && defined(ROTHKO_LAB_ECM)
    // A resident without a log cannot commit a reset trailer. On PID 1
    // exit stop all reloads and let the original hardware timer expire.
    if (residentActive() && same(kind, "CLEAN") && !b && c == 1 && firstWithoutLog())
        __atomic_store_n(&sealed, 1u, __ATOMIC_RELEASE);
#endif
    static bool timed;
    if (same(kind, "WINDOW") && !c && rothkoWindow()) timed = true;
    if ((same(kind, "CLEAN") && !b && c == 1) || (same(kind, "WINDOW") && c == 1) ||
        (!timed && same(kind, "RETURN") && a >= 8192)) {
#if defined(ROTHKO_LAB_TIMED_RETURN)
        if (claimLabExit(labResetting) != labIdle) return ticket;
#endif
        finishSample();
#if defined(ROTHKO_LAB_TIMED_RETURN)
        // If sealing was unavailable, permit another request.
        __atomic_store_n(&returningToAndroid, labIdle, __ATOMIC_RELEASE);
#endif
    }
#endif
    return ticket;
}

#if ROTHKO_UFS_TRACE
// A name outside this list is recorded only as zero. No dictionary or method payload.
extern "C" void rothkoIORequest(const char *actor, const char *op, const char *name,
                                unsigned argument, unsigned result)
{
    // proc_selfname may return the 16-byte short name. This is only a
    // diagnostic filter, never an identity or authorization decision.
    if (same(actor, "rothko-mali-smok") || same(actor, "rothko-mali-smoke")) {
        if (!name) return;
        const unsigned target = same(name, "IOSurfaceRoot") ? 1 :
            same(name, "IOSurfaceRootUserClient") ? 2 :
            same(name, "IOSurfaceUserClient") ? 3 :
            same(name, "RothkoMaliCsfService") ? 4 : 0;
        const unsigned action = same(op, "IOFIND") ? 1 : same(op, "IOITER") ? 2 :
            same(op, "IOOPEN") ? 3 : same(op, "IOMETHOD") ? 4 : 0;
        if (target && action) {
            rothkoTrace35("MSURFIO", target, action, (static_cast<Word>(argument) << 32) | result);
        }
        return;
    }
    unsigned role = same(actor, "SpringBoard") ? 1 : same(actor, "backboardd") ? 2 :
                    same(actor, "WindowServer") ? 3 : 0;
    if (!role) return;
    static const char *const classes[] = {
        "other", "IOService", "IOFramebuffer", "IOMobileFramebuffer",
        "IOMobileFramebufferService", "IOMobileFramebufferAP", "IOMobileFramebufferLegacy",
        "IOMobileFramebufferShim", "IOMobileFramebufferUserClient", "AppleMobileFramebuffer",
        "IODisplay", "AppleDisplay", "IOSurfaceRoot", "IOSurfaceRootUserClient",
        "IOSurfaceUserClient", "IOGPU", "IOGPUDevice", "IOAccelerator", "AGXAccelerator",
        "AGXDevice", "IOHIDSystem", "IOHIDEventSystem", "IOHIDEventService", "IOHIDDevice",
        "IOHIDInterface", "AppleMultitouchDevice", "AppleKeyStore", "AppleSEPManager",
        "IOAESAccelerator", "IOCryptoAccelerator", "AppleARMWatchdogTimer",
        "IOHIDEventSystemUserClient", "IOHIDUserDevice", "IOResources", "AppleCLCD",
        "AppleM2ScalerCSCDriver", "AppleDCP", "IOMFB", "AppleBacklightDisplay",
        "IOPlatformExpertDevice", "IOHIDEventDriver", "IOHIDEventServiceUserClient",
        "AppleMCCSControl", "AppleEmbeddedOSSupportHost", "AppleHIDTransportDevice",
        "AppleMultitouchSPI", "IOGPUDeviceUserClient", "AppleDisplayCrossbar",
        "IODeviceTree:/arm-io", "IODeviceTree:/arm-io/disp0", "IODeviceTree:/arm-io/clcd",
        "IODeviceTree:/arm-io/displaypipe", "IODeviceTree:/arm-io/dispext0",
        "IODeviceTree:/arm-io/exdisplaypipe", "IODeviceTree:/chosen", "arm-io", "disp0", "clcd",
        "displaypipe", "exdisplaypipe", "dispext0", "device_type", "display-subsystem",
        "dot-pitch", "dot-pitch-float", "display-timing-info", "IOMFBDisplayRefresh",
        "IOMFBNumLayers", "IOFBDependentID", "IOFBDependentIndex", "IOFBOnline",
        "IOFBMainDisplay", "IOFBDisplayType", "DisplayVendorID", "DisplayProductID",
        "DisplayAttributes", "display-size", "display-id", "display-count", "display-pipes",
        "panel-id", "IOHIDEventServiceProperties", "NativeLegacyDisplay", "AppleKeyStoreUserClient",
        "IOAcceleratorES", "RothkoCPUDisplay", "IOSurfaceAccelerator",
        "TimingElements", "ColorElements",
    };
    unsigned id = 0;
    if (name) {
        for (unsigned i = 1; i < sizeof(classes) / sizeof(classes[0]); ++i) {
            if (same(name, classes[i])) { id = i; break; }
        }
    }
    if (same(op, "MSABI")) {
        if (role == 2) rothkoTrace35(op, role, argument, result);
        return;
    }
    // Keep the original per-role stream intact. Repeated queries
    // must not hide the first surface or a later, different framebuffer call.
    if (role == 2 && same(op, "IOMETHOD") && name && argument < 128) {
        bool display = same(name, "IOMobileFramebufferUserClient");
        if (display || same(name, "IOSurfaceRootUserClient") || same(name, "IOSurfaceUserClient")) {
            static unsigned counts[2][128], errors[2][128];
            unsigned family = display ? 0 : 1;
            unsigned n = next(counts[family][argument]);
            unsigned e = result ? next(errors[family][argument]) : 0;
            if (n <= 2 || milestone(n) || e == 1)
                rothkoTrace35(display ? "MFBOP" : "MSURFOP", argument, n, result);
        }
    }
    rothkoTrace35(op, role, id, (static_cast<Word>(argument) << 32) | result);
}

// F45j. Only lsd calls these hooks. No allocation, waiting or pmsg writes
// from namei or signal delivery. Slots are claimed once for this boot.
namespace {
struct LsdTail {
    unsigned count;
    Word records[8];
    void put(unsigned operation, unsigned detail, unsigned error) {
        unsigned seq = next(count);
        Word packed = (Word(seq & 0xffff) << 48) | (Word(operation & 0xffff) << 32) |
                      (Word(detail & 0xffff) << 16) | (error & 0xffff);
        __atomic_store_n(&records[seq % 8], packed, __ATOMIC_RELEASE);
    }
    void dump(const char *kind, unsigned pid) {
        unsigned end = current(count);
        for (unsigned back = end < 8 ? end : 8; back; --back) {
            unsigned seq = end - back + 1;
            Word packed = __atomic_load_n(&records[seq % 8], __ATOMIC_ACQUIRE);
            if ((packed >> 48) == (seq & 0xffff))
                rothkoTrace35(kind, pid, seq, packed & 0xffffffffffffULL);
        }
    }
};
struct LsdHistory {
    unsigned pid, calls;
    Word last, delivery, kill;
    unsigned frameCount, kernel[20];
    LsdTail failures, paths;
    // A successful namei may still have no leaf (for example O_CREAT).
    struct Lookup { unsigned found, absent, failed, lastError; } lookups[21];
    void reportLookups() {
        for (unsigned i = 1; i < 21; ++i) {
            auto &l = lookups[i];
            Word successes = (Word(current(l.found)) << 32) | current(l.absent);
            Word errors = (Word(current(l.failed)) << 32) | current(l.lastError);
            if (successes || errors)
                rothkoTrace35("LSLOOK", (Word(current(pid)) << 32) | i, successes, errors);
        }
    }
};
static LsdHistory lsHistory[16];

// Boot-wide lsd namei attempts. Only count top-level /Applications/*.app
// components. Do not retain names or log identifiers. A lookup is not a
// registration. Bounded probes, no allocation and no pmsg from namei.
static Word bundles[1024];
static unsigned distinctApps, appPaths, infoPaths, skipped;
static void observeApp(const char *path)
{
    const char *start = strip(path, "/Applications/");
    if (!start) return;
    const char *end = start;
    Word key = 14695981039346656037ULL;
    while (*end && *end != '/') {
        key = (key ^ static_cast<unsigned char>(*end++)) * 1099511628211ULL;
    }
    if (end - start <= 4 || !strip(end - 4, ".app")) return;
    next(appPaths);
    if (same(end, "/Info.plist")) next(infoPaths);
    if (!key) key = 1;
    for (unsigned n = 0; n < 16; ++n) {
        Word &slot = bundles[(key + n) & 1023];
        Word empty = 0;
        if (__atomic_compare_exchange_n(&slot, &empty, key, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            next(distinctApps);
            return;
        }
        if (empty == key) return;
    }
    next(skipped);
}
static void reportApps(unsigned pid, unsigned calls)
{
    rothkoTrace35("LSAPPS", (Word(pid) << 32) | calls,
                  (Word(current(distinctApps)) << 32) | current(skipped),
                  (Word(current(appPaths)) << 32) | current(infoPaths));
}
static LsdHistory *lsEntry(unsigned pid) {
    if (pid <= 1 || !rothkoWindow()) return nullptr;
    for (auto &h : lsHistory) {
        unsigned owner = current(h.pid);
        if (owner == pid) return &h;
        if (!owner && (__atomic_compare_exchange_n(&h.pid, &owner, pid, false,
                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) || owner == pid)) return &h;
    }
    return nullptr;
}
}

extern "C" unsigned rothkoLsPath(const char *path)
{
    observeApp(path);
    if (under(path, "/private/var")) path += 8;
    if (same(path, "/System/Library/CoreServices/com.apple.launchservices.lsd.csdb"))
        return 18u << 16;
    if (under(path, "/var/db/lsd")) return 19u << 16;
    const char *end = path;
    while (*end) ++end;
    if (end - path >= 8 && same(end - 8, ".csstore")) return 20u << 16;
    static const char *const roots[] = {
        "/var/mobile/Library/Caches", "/var/mobile/Library/Preferences",
        "/var/mobile/Library", "/var/mobile/Containers", "/var/mobile",
        "/var/db", "/var/folders", "/var/containers", "/var/tmp", "/var/run",
        "/var", "/System/Library", "/Applications", "/usr", "/Library"
    };
    for (unsigned i = 0; i < sizeof(roots) / sizeof(*roots); ++i) {
        if (!under(path, roots[i])) continue;
        unsigned hash = 2166136261u;
        for (; *path; ++path) hash = (hash ^ static_cast<unsigned char>(*path)) * 16777619u;
        return ((i + 1) << 16) | (hash & 0xffff);
    }
    return (*path == '/' ? 16u : 17u) << 16;
}

extern "C" void rothkoLsSignal(unsigned pid, unsigned sender, unsigned flavor,
                                const unsigned *offsets, unsigned count)
{
    auto *h = lsEntry(pid);
    if (!h) return;
    Word vacant = 0;
    Word info = (Word(sender) << 32) | (Word(flavor) << 1) | 1;
    if (!__atomic_compare_exchange_n(&h->delivery, &vacant, info, false,
                                      __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    if (count > 20) count = 20;
    for (unsigned i = 0; i < count; ++i) h->kernel[i] = offsets[i];
    __atomic_store_n(&h->frameCount, count, __ATOMIC_RELEASE);
}

extern "C" void rothkoLsEvent(unsigned pid, unsigned event, unsigned a, unsigned b, unsigned error)
{
    auto *h = lsEntry(pid);
    if (!h) return;
    switch (event) {
    case 1: {
        unsigned n = next(h->calls);
        if (!(n % 32768)) reportApps(pid, n);
        __atomic_store_n(&h->last, (Word(a) << 32) | 0xffffffffu, __ATOMIC_RELEASE);
        break;
    }
    case 2:
        __atomic_store_n(&h->last, (Word(a) << 32) | error, __ATOMIC_RELEASE);
        if (error) h->failures.put(a, b, error);
        break;
    case 3: {
        unsigned group = a >> 16;
        if (!group || group >= 21) break;
        auto &l = h->lookups[group];
        if (error) {
            h->paths.put(group, a, error);
            __atomic_store_n(&l.lastError, error, __ATOMIC_RELAXED);
            next(l.failed);
        } else {
            next(b ? l.found : l.absent);
        }
        break;
    }
    case 5: {
        Word vacant = 0;
        __atomic_compare_exchange_n(&h->kill, &vacant,
            (Word(a) << 32) | (Word(b) << 1) | 1, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
        break;
    }
    case 7:
        rothkoTrace35("LSLIVE", pid, a, current(h->calls));
        reportApps(pid, current(h->calls));
        h->reportLookups();
        h->failures.dump("LSFAIL", pid);
        h->paths.dump("LSPATH", pid);
        break;
    case 6:
        rothkoTrace35("LSLAST", pid, current(h->calls), __atomic_load_n(&h->last, __ATOMIC_ACQUIRE));
        rothkoTrace35("LSSEND", pid, __atomic_load_n(&h->delivery, __ATOMIC_ACQUIRE),
                      __atomic_load_n(&h->kill, __ATOMIC_ACQUIRE));
        for (unsigned i = 0, n = __atomic_load_n(&h->frameCount, __ATOMIC_ACQUIRE); i < n; ++i)
            rothkoTrace35("LSKERN", pid, i, h->kernel[i]);
        h->failures.dump("LSFAIL", pid);
        h->paths.dump("LSPATH", pid);
        break;
    }
}

// Match only system executable paths against the on-host launchd catalog.
// FNV-1a is an identifier, never a trust or authorization decision.
extern "C" unsigned rothkoJobId(const char *path)
{
    unsigned job = 0;
    if (same(path, "/Applications/Setup.app/Setup") || strip(path, "/usr/") || strip(path, "/System/") ||
        strip(path, "/bin/") || strip(path, "/sbin/")) {
        job = 2166136261u;
        while (*path) job = (job ^ static_cast<unsigned char>(*path++)) * 16777619u;
    }
    return job;
}

extern "C" void rothkoSpawnProgress(unsigned call)
{
    rothkoEventProgress(call);
}

extern "C" void rothkoEventReturn(unsigned call, unsigned count)
{
    static unsigned returns;
    const unsigned n = next(returns);
    if (n <= 128 || milestone(n))
        rothkoTrace35("KEVENT", call, count, rothkoTraceUsec());
    if (count && count <= 4096) rothkoEventProgress(call);
}

extern "C" void rothkoProgress(unsigned requests)
{
    rothkoTrace35("PROGRESS", requests, current(calls), rothkoTraceUsec());
}

// Compare against the 24B156 cache table. Record no pathname or file contents.
// Part zero is the main cache. Exclude .atlas, .symbols and malformed suffixes.
extern "C" void rothkoCacheRead(const char *leaf, unsigned error, Word bytes)
{
    const char *part = strip(leaf, "dyld_shared_cache_arm64e");
    if (!part) return;
    unsigned index = 0;
    if (*part) {
        if (part[0] != '.' || part[1] < '0' || part[1] > '9' ||
            part[2] < '0' || part[2] > '9') return;
        index = (part[1] - '0') * 10 + part[2] - '0';
        if (!index || index > 81) return;
        const char *suffix = index == 81 ? ".dyldlinkedit" :
            (index == 25 || index == 54 || index == 79) ? ".dylddata" :
            (index == 26 || index == 55 || index == 80) ? ".dyldreadonly" : "";
        if (!same(part + 3, suffix)) return;
    }
    rothkoTrace35("CACHE", index, error, bytes);
    if (index && !error && bytes == 16384) rothkoCacheProgress(index);
}

extern "C" void rothkoCacheStep(unsigned step, unsigned value)
{
    const char *tag = step == 0 ? "FCNTL" : step == 1 ? "SIGREAD" :
                      step == 2 ? "SIGADD" : "SIGDONE";
    rothkoTrace35(tag, current(calls), value, rothkoTraceUsec());
}

extern "C" void rothkoLookupClass(const char *path)
{
    if (!path) return;
    const char *rest = strip(path, "/private/");
    if (!rest) rest = strip(path, "/");
    if (!rest) return;
    unsigned group = 0;
#if defined(ROTHKO_USB_SERVER)
    unsigned probe = same(rest, "usr/libexec/dropbear") ? 1 :
        same(rest, "var/db/rothko-ssh/keys/server.log") ? 2 :
        same(rest, "System/Library/xpc/launchd.plist") ? 3 : 0;
    if (probe) rothkoTrace35("SSHLOOK", probe, current(calls), rothkoTraceUsec());
#endif
    if (under(rest, "var/db/com.apple.xpc.launchd")) group = 1;
    else if (under(rest, "var/log")) group = 2;
    else if (under(rest, "var/run")) group = 3;
    else if (under(rest, "var")) group = 4;
    else if (under(rest, "System/Library/LaunchDaemons")) group = 5;
    else if (under(rest, "System/Library/LaunchAgents")) group = 6;
    else if (under(rest, "usr/libexec")) group = 7;
    if (group) rothkoTrace35("LOOKUP", group, current(calls), rothkoTraceUsec());
}
#endif
