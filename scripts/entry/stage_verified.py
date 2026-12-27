"""Add the F36 UFS read filter to an isolated copy of the F35 media sources."""
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[2]


def replace(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise ValueError("unexpected transport source in " + path.name)
    path.write_text(text.replace(old, new))


def stage(media, anchor, g1=False):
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
