# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Replay K70U scheduled notification policy from a staged Metal build."""
from pathlib import Path
import subprocess
import sys
import tempfile

from build_metal_bundle import require, stage


def fragments(root):
    src = root / "runtime/src"
    cmd = (src / "nm_mali_cmdbuf.cpp").read_text(encoding="utf8")
    batch = (src / "nm_mali_cmdbuf_batch.cpp").read_text(encoding="utf8")
    retire = (src / "nm_mali_device.cpp").read_text(encoding="utf8")
    a = cmd.index("static bool rothko_hold_display_schedule")
    policy = cmd[cmd.rindex("#if", 0, a):cmd.index("#endif", a)+6]
    b = cmd.index("auto fire_all_scheduled_handlers")
    hold = cmd.index("const bool hold_display_schedule", a, b)
    fire = cmd[cmd.rindex("#if", 0, hold):cmd.index("auto ensure_scanout_begun", b)]
    start = batch.index("void NmMaliCommandBuffer::finish_with_status")
    fallback = batch[batch.index("if (!scheduled_fired_atomic_", start):
                     batch.index("std::vector", start)]
    require(cmd.count("fire_scheduled_handlers();") == 2 and
            cmd.count("fire_all_scheduled_handlers();") == 3, "recheck early notification sites")
    require(retire.count("done_cb->finish_with_status(") == 2 and
            "finish_cb_after_pre_drain(NmCommandBufferStatus::Completed" in cmd,
            "recheck synchronous and asynchronous retirement")
    return MOCK.replace("// POLICY", policy).replace("// FIRE", fire).replace("// FALLBACK", fallback)


MOCK = r'''
#include <atomic>
#include <cassert>
#include <cstring>
#include <memory>
#include <vector>
const char *prog = "backboardd";
const char *getprogname() { return prog; }
enum { NM_MALI_CSF_FMT_RGBA16_FLOAT = 4 };
struct Texture {
    bool surface=true;
    unsigned w=1220, h=2712, fmt=4;
    bool is_iosurface() const { return surface; }
    unsigned base_width() const { return w; }
    unsigned base_height() const { return h; }
    unsigned base_format() const { return fmt; }
};
using NmMaliTexture = Texture;
using Ref = std::shared_ptr<Texture>;
struct Color { Ref texture, resolve_texture; };
struct Pass {
    std::vector<Ref> iosurface_writes, shadow_writes, iosurface_reads;
    struct { std::vector<Color> colors; } pass;
};
struct NmMaliCommandBuffer {
    struct RecordedOp {
        enum class Kind { Compute, RenderPass, EventOp } kind=Kind::Compute;
        Pass compute, render_pass;
        struct { bool is_signal=false; } event_op;
    };
    std::atomic<bool> scheduled_fired_atomic_{false};
    int calls=0;
    void fire_scheduled_handlers() {
        if (!scheduled_fired_atomic_.exchange(true)) ++calls;
    }
    void run(std::vector<RecordedOp>, bool);
};
// POLICY
void NmMaliCommandBuffer::run([[maybe_unused]] std::vector<RecordedOp> ops_, bool expected) {
        std::vector<NmMaliCommandBuffer *> fused_cbs;
        // FIRE
#if defined(ROTHKO_RGHA_LIVE)
        if (rothko_target) {
            assert(expected && rothko_target->is_iosurface());
            assert(rothko_target->base_width() == 1220 && rothko_target->base_height() == 2712);
        }
        if (!ops_.empty() && expected && ops_[0].kind == RecordedOp::Kind::Compute &&
            !ops_[0].compute.iosurface_writes.empty())
            assert(rothko_target == ops_[0].compute.iosurface_writes.back());
#endif
        fire_all_scheduled_handlers();
        fire_all_scheduled_handlers();
#if defined(NM_TARGET_IOS_24B156) && PAN_ARCH == 12
        assert(calls == (expected ? 0 : 1));
#else
        (void)expected;
        assert(calls == 1);
#endif
        // FALLBACK
        assert(calls == 1);
}
int main() {
    using CB = NmMaliCommandBuffer;
    using Op = CB::RecordedOp;
    using Kind = Op::Kind;
    auto ref = std::make_shared<Texture>();
    Texture &t = *ref;
    Op op, event;
    event.kind = Kind::EventOp;
    op.compute.iosurface_reads = {ref};
    CB{}.run({op}, false);
    op.compute.shadow_writes = {nullptr, ref};
    CB{}.run({op}, true);
    op.compute.shadow_writes.clear();
    op.compute.iosurface_writes = {ref};
    CB{}.run({op}, true);
    CB{}.run({event, op}, false);
    CB{}.run({op, event}, false);
    event.event_op.is_signal = true;
    CB{}.run({op, event}, true);
    op.kind = Kind::RenderPass;
    CB{}.run({op}, false);
    op.render_pass.pass.colors = {{ref, nullptr}};
    CB{}.run({op}, true);
    std::swap(t.w,t.h);
    op.render_pass.pass.colors = {{nullptr, ref}};
    CB{}.run({op}, true);
    op.render_pass.pass.colors.clear();
    op.render_pass.iosurface_writes = {ref};
    CB{}.run({op}, true);
    t.surface = false;
    CB{}.run({op}, false);
    t.surface = true;
    --t.w;
    CB{}.run({op}, false);
    ++t.w;
    t.fmt = 1;
    CB{}.run({op}, false);
    t.fmt = 4;
    prog = "SpringBoard";
    CB{}.run({op}, false);
    prog = nullptr;
    CB{}.run({op}, false);
}
'''


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("test_display_schedule.py NM_REPOSITORY CXX [FLAGS...]")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        stage(Path(sys.argv[1]).resolve(), root)
        source = root / "schedule.cpp"
        source.write_text(fragments(root), encoding="utf8")
        binary = root / "schedule.exe"
        for arch, ios, live in ((12, True, True), (12, True, False), (12, False, False), (13, True, False)):
            flags = [f"-DPAN_ARCH={arch}"] + (["-DNM_TARGET_IOS_24B156=1"] if ios else [])
            if live:
                flags.append("-DROTHKO_RGHA_LIVE=1")
            subprocess.run([*sys.argv[2:], "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            "-UNDEBUG", *flags, source, "-o", binary], check=True)
            subprocess.run([binary], check=True)
            print(f"PASS display notification PAN_ARCH={arch} 24B156={ios} live={live}")
