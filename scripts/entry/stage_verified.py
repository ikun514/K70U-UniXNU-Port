"""Add the F36 UFS read filter to an isolated copy of the F35 media sources."""
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[2]


def replace(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise ValueError("unexpected transport source in " + path.name)
    path.write_text(text.replace(old, new))


def stage(media, anchor, g1=False, probe_io=False, matching=None, trust=False):
    key = anchor.read_bytes()
    if len(key) != 395 or key[:8] != b"VROOTKEY" or key[-3:] != b"\x01\x00\x01":
        raise ValueError("use a 395-byte independent VerifiedRoot public anchor")
    for file in ("VerifiedPair.h", "PolicyWindow.h"):
        shutil.copyfile(ROOT / "drivers/RothkoRamMedia" / file, media / file)
    for name in ("include/verified_root.h", "src/verified_root.c", "adapters/xnu_crypto.c"):
        shutil.copyfile(ROOT / "kits/VerifiedRoot" / name, media / Path(name).name)
    replace(media / "LabLog.h", "K70U-F35:", "K70U-F36:")
    engine = media / "RothkoUfsEngine.cpp"
    replace(engine, '#include "LabLog.h"', '''#include "LabLog.h"
#include "PolicyWindow.h"
Rothko::VerifiedPair rothkoMediaPolicy;
static const uint8_t rothkoAnchor[] = {''' + ",".join(map(str, key)) + '''};
struct PolicyAllocation {
    uint8_t *allocate(size_t n) { return static_cast<uint8_t *>(IOMalloc(n)); }
    void release(uint8_t *p, size_t n) { IOFree(p, n); }
};''')
    replace(engine, "        layoutValid = true;", '''        PolicyAllocation memory;
        if (!Rothko::loadPolicy(*this, total, rothkoAnchor, &vr_xnu_crypto, memory, rothkoMediaPolicy))
            return false;
        layoutValid = true;''')
    io = media / "RothkoUfsMedia.cpp"
    replace(io, '#include "LabLog.h"', '#include "LabLog.h"\n#include "PolicyWindow.h"')
    replace(io, '''if (!rothkoUfsRead(static_cast<unsigned>(ufsIndex), rel, chunkBlocks, bounce) ||
                buffer->writeBytes(done, bounce, chunkBytes) != chunkBytes)''',
            '''if (!rothkoMediaPolicy.transfer(static_cast<unsigned>(ufsIndex), rel, chunkBlocks,
                    bounce, 128 * 1024, rothkoUfsRead, buffer, done))''')
    builder = media / "build.py"
    replace(builder, 'HERE / "Runtime.cpp", HERE / "LabLog.cpp")',
            '''HERE / "Runtime.cpp", HERE / "LabLog.cpp",
                   HERE / "verified_root.c", HERE / "xnu_crypto.c")''')
    replace(builder, '        for path in sources:', '''        cpp_record = record
        c_record = json.loads((obj.parents[1] / "osfmk/DEVELOPMENT/startup.o.json").read_text().strip().rstrip(","))
        for path in sources:
            record = c_record if path.suffix == ".c" else cpp_record''')
    replace(builder, "(F34 read-only UFS OS + SystemOS + AppOS RAM)", "(F36 signed UFS and AppOS RAM)")

    if g1:
        for name in ("G1Host.h", "LinkG1.h"):
            shutil.copyfile(ROOT / "drivers/RothkoRamMedia" / name, media / name)
        replace(media / "LabLog.h", "K70U-F36:", "K70U-F37:")
        replace(media / "LabLog.cpp", "'F','3','0',':'", "'F','3','7',':'")
        replace(builder, "(F36 signed UFS and AppOS RAM)", "(F37 signed HS-G1 UFS and AppOS RAM)")
        replace(engine, '#include "PolicyWindow.h"', '#include "LinkG1.h"\n#include "PolicyWindow.h"')
        replace(engine, "    bool initLayout()", '#include "G1Host.h"\n    bool initLayout()')
        replace(engine, "        PolicyAllocation memory;", """        G1Host link{*this, 0};
        ROTHKO_MARK("G1REQ!");
        if (!Rothko::fastG1(link)) { ROTHKO_MARK("G1FAIL"); return false; }
        ROTHKO_MARK("G1GOOD");
        policyStart = mach_absolute_time();
        PolicyAllocation memory;""")
        replace(media / "PolicyWindow.h", "        done += n;", """        done += n;
        if (done <= 128 || !(done % 1024) || done == policyBlocks)
            engine.policyProgress(done);""")

    if probe_io:
        shutil.copyfile(ROOT / "drivers/RothkoRamMedia/MediaProbe.h", media / "MediaProbe.h")
        replace(media / "LabLog.h", "K70U-F37:", "K70U-F38:")
        replace(media / "LabLog.cpp", "'F','3','7',':'", "'F','3','8',':'")
        replace(builder, "(F37 signed HS-G1 UFS and AppOS RAM)", "(F38 signed media probe)")
        replace(media / "PolicyWindow.h", '    ROTHKO_MARK("VROK!!");', """    engine.policyProgress(policyBlocks);
    ROTHKO_MARK("VROK!!");""")
        replace(engine, '#include "LinkG1.h"', '#include "LinkG1.h"\n#include "MediaProbe.h"')
        replace(engine, "    if (!gEngine.start()) return false;", """    if (!gEngine.start()) return false;
    static uint8_t privatePage[VR_BLOCK_BYTES];
    if (!Rothko::probeMedia(rothkoMediaPolicy, rothkoUfsRead, privatePage)) return false;""")
        replace(io, "        *present = (ufsIndex", """        static unsigned seenState;
        if (!__atomic_exchange_n(&seenState, 1u, __ATOMIC_RELAXED)) ROTHKO_MARK("MSTATE");
        *present = (ufsIndex""")
        replace(io, "    if (!buffer || !completion", """    static unsigned entered[3];
    const unsigned slot = ufsIndex == 0 ? 0 : ufsIndex == 1 ? 1 : 2;
    const bool first = !__atomic_exchange_n(&entered[slot], 1u, __ATOMIC_RELAXED);
    if (first) {
        if (slot == 0) ROTHKO_MARK("OSCALL");
        else if (slot == 1) ROTHKO_MARK("SYCALL");
        else ROTHKO_MARK("APCALL");
    }
    if (!buffer || !completion""")
        replace(io, "    const UInt64 length = count", """    if (first) ROTHKO_MARK("ARGOK!");
    const UInt64 length = count""")
        replace(io, "        IOLockLock(ioLock);", """        IOLockLock(ioLock);
        if (first) ROTHKO_MARK("LOCKIN");""")
        replace(io, "    completion->action(", """    if (first) ROTHKO_MARK("IODONE");
    completion->action(""")
        replace(io, "    auto *uuid = OSDynamicCast(OSString, service->getProperty(", """    static unsigned observed;
    if (!__atomic_exchange_n(&observed, 1u, __ATOMIC_RELAXED)) ROTHKO_MARK("MEDPUB");
    auto *uuid = OSDynamicCast(OSString, service->getProperty(""")

    if matching in ("audit", "trust"):
        audit_storage(media, engine, builder, trust=(matching == "trust" or trust))
    elif matching:
        replace(media / "LabLog.h", "K70U-F38:", "K70U-F39:")
        replace(media / "LabLog.cpp", "'F','3','8',':'", "'F','3','9',':'")
        replace(builder, "(F38 signed media probe)", "(F39 synchronous OS match)")
        replace(io, "static bool mediaPublished(", '''static bool osPublished(void *target, void *, IOService *service, IONotifier *)
{
    if (target == service) ROTHKO_MARK("OSPUB!");
    return true;
}

static bool osMatched(void *target, void *, IOService *service, IONotifier *)
{
    if (target == service) ROTHKO_MARK("OSMAT!");
    return true;
}

static bool mediaPublished(''')
        notification = '''    auto *pub = IOService::serviceMatching("RothkoRamMedia");
    auto *matched = IOService::serviceMatching("RothkoRamMedia");
    // The target is used only for identity comparisons while osDev is retained.
    auto *pn = pub ? IOService::addMatchingNotification(gIOPublishNotification, pub, osPublished, osDev) : nullptr;
    auto *mn = matched ? IOService::addMatchingNotification(gIOMatchedNotification, matched, osMatched, osDev) : nullptr;
    if (pn && mn) ROTHKO_MARK("NOTIFY");
    else ROTHKO_MARK("NONOT!");
'''
        sync = '''    ROTHKO_MARK("OSSYNC");
    osDev->registerService(kIOServiceSynchronous);
    ROTHKO_MARK("OSBACK");
    rothkoHex32("STA", osDev->getState());
    rothkoHex32("BSY", osDev->getBusyState());
    if (osDev->getClient()) ROTHKO_MARK("CLIENT");
    else ROTHKO_MARK("NOCLNT");
'''
        cleanup = '''    if (mn) mn->remove();
    if (pn) pn->remove();
    if (matched) matched->release();
    if (pub) pub->release();'''
        if matching in ("sample", "wake"):
            replace(media / "LabLog.h", "K70U-F39:", "K70U-F40:")
            replace(media / "LabLog.cpp", "'F','3','9',':'", "'F','4','0',':'")
            replace(builder, "(F39 synchronous OS match)", "(F40 cooperative async OS match)")
            # At this point the raw discovery window is closed and there is no outstanding DMA.
            replace(media / "PolicyWindow.h", "        done += n;", '''        done += n;
        if (!(done % 256) && done < policyBlocks) {
            if (done == 256) ROTHKO_MARK("VRYLD!");
            IOSleep(1);
            if (done == 256) ROTHKO_MARK("VRWAKE");
        }''')
            shutil.copyfile(ROOT / "drivers/RothkoRamMedia/MatchWindow.h", media / "MatchWindow.h")
            replace(io, '#include "LabLog.h"', '#include "LabLog.h"\n#include "MatchWindow.h"')
            sync = '''    ROTHKO_MARK("OASYNC");
    osDev->registerService(kIOServiceAsynchronous);
    ROTHKO_MARK("OSBACK");
    sampleOsMatch(osDev);
'''
        replace(io, "    osDev->registerService();", notification + sync + cleanup)

        if matching == "wake":
            replace(media / "LabLog.h", "K70U-F40:", "K70U-F41:")
            replace(media / "LabLog.cpp", "'F','4','0',':'", "'F','4','1',':'")
            replace(builder, "(F40 cooperative async OS match)", "(F41 wake trace)")
            replace(engine, '        ROTHKO_MARK("G1REQ!");', '''        ROTHKO_MARK("PREYLD");
        IOSleep(1);
        ROTHKO_MARK("PREWAK");
        ROTHKO_MARK("G1REQ!");''')
            replace(engine, '        policyStart = mach_absolute_time();', '''        ROTHKO_MARK("G1YLD!");
        IOSleep(1);
        ROTHKO_MARK("G1WAKE");
        policyStart = mach_absolute_time();''')
            replace(media / "PolicyWindow.h", '    ROTHKO_MARK("VRLOAD");', '''    ROTHKO_MARK("VRLOAD");
    ROTHKO_MARK("MEMYLD");
    IOSleep(1);
    ROTHKO_MARK("MEMWAK");''')

def audit_storage(media, engine, builder, trust=False):
    # Extend F38's two prepublication checks without synchronous matching or sleeps.
    tag = "F43" if trust else "F42"
    desc = "(F43 verified owner root trust)" if trust else "(F42 read-only root audit)"
    replace(media / "LabLog.h", "K70U-F38:", f"K70U-{tag}:")
    replace(media / "LabLog.cpp", "'F','3','8',':'", "'F','4','3',':'" if trust else "'F','4','2',':'")
    replace(builder, "(F38 signed media probe)", desc)
    replace(engine, "    bool readRawLocked(uint64_t lba, uint32_t blocks, void *dst)",
            "    bool readRawLocked(uint64_t lba, uint32_t blocks, void *dst, bool policy = false)")
    replace(engine, "        const bool allowed = layoutValid", """        const uint64_t base = kApprovedUnixnuFirst + Rothko::policyOffset;
        const bool allowed = policy
            ? (layoutValid && blocks == 1 && lba >= base && lba - base < Rothko::policyBlocks)
            : layoutValid""")
    replace(engine, "struct PolicyAllocation {", """static bool fetchPolicyPage(uint32_t page, uint8_t *dst);
struct PolicyAllocation {
    bool pin(Rothko::VerifiedPair &pair, const uint8_t *bundle) {
        uint8_t *memory = allocate(Rothko::VerifiedPair::resident);
        if (!memory) return false;
        if (pair.pinPages(bundle, memory, Rothko::VerifiedPair::resident, fetchPolicyPage)) return true;
        release(memory, Rothko::VerifiedPair::resident);
        return false;
    }""")
    with engine.open("a") as f:
        f.write("""
static bool fetchPolicyPage(uint32_t page, uint8_t *dst)
{
    if (page >= Rothko::policyBlocks || !gEngine.lock || !dst) return false;
    IOLockLock(gEngine.lock);
    bool ok = gEngine.readRawLocked(kApprovedUnixnuFirst + Rothko::policyOffset + page, 1, dst, true);
    IOLockUnlock(gEngine.lock);
    return ok;
}
""")
    replace(media / "PolicyWindow.h", '    ROTHKO_MARK("VROK!!");', """    const bool ready = memory.pin(pair, data);
    memory.release(data, allocation);
    if (!ready) { ROTHKO_MARK("PINERR"); return false; }
    ROTHKO_MARK("VRFREE");
    ROTHKO_MARK("VROK!!");""")

    for header in ("AuditOnly.h", "MediaAudit.h"):
        shutil.copyfile(ROOT / "drivers/RothkoRamMedia" / header, media / header)
    io = media / "RothkoUfsMedia.cpp"
    replace(io, 'static char gSysDevPath[64];', '#include "MediaAudit.h"\nstatic char gSysDevPath[64];')
    replace(io, '    sysDev->registerService();', '''    osDev->retain();
    sysDev->retain();
    rothkoDisks[0] = osDev;
    rothkoDisks[1] = sysDev;
    sysDev->registerService();''')
