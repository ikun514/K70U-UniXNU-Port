// SPDX-License-Identifier: BSD-2-Clause-Patent
// Replay the kernel discovery loop with a local read-only bundle.
#include "PolicyWindow.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

extern "C" const vr_crypto *host_provider(void);
static const char *marker;
extern "C" void rothkoAppendLabRecord(const char *value) { marker = value; }

struct Memory {
    uint8_t *data;
    bool refuse;
    uint8_t *allocate(size_t n) {
        assert(!data && n == 132059136);
        if (refuse) return nullptr;
        return data = static_cast<uint8_t *>(malloc(n));
    }
    void release(uint8_t *p, size_t n) {
        assert(data && p == data && n == 132059136);
        free(p);
        data = nullptr;
    }
};

struct Engine {
    bool layoutValid = false;
    RothkoDiskWindow discovery = {};
    RothkoDiskWindow windows[2] = {{123908096, 2583040}, {126491136, 1543680}};
    FILE *bundle = nullptr;
    uint32_t done = 0;
    bool interrupt = false;
    bool readRawLocked(uint64_t lba, uint32_t count, void *out) {
        assert(lba == 128036608 + done && count && count <= 32);
        assert(discovery.firstLba == lba && discovery.blockCount == count);
        if (interrupt && done == 64) return false;
        const size_t n = count*4096;
        const size_t have = fread(out, 1, n, bundle);
        done += count;
        if (have != n) {
            assert(feof(bundle) && done == 32241 && have == (count - 1)*4096 + 1152);
            memset(static_cast<uint8_t *>(out) + have, 0, n - have);
        }
        return true;
    }
};

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    uint8_t anchor[VR_KEY_BYTES];
    FILE *f = fopen(argv[2], "rb");
    assert(f && fread(anchor, 1, sizeof(anchor), f) == sizeof(anchor));
    fclose(f);
    Engine engine;
    engine.bundle = fopen(argv[1],"rb");
    assert(engine.bundle);
    Memory memory = {};
    Rothko::VerifiedPair pair;
    constexpr uint64_t used = 16904093696;
    auto load = [&](uint64_t bytes) {
        bool ok = Rothko::loadPolicy(engine, bytes, anchor, host_provider(), memory, pair);
        assert(!engine.discovery.blockCount && !engine.discovery.firstLba);
        if (!ok) assert(!memory.data);
        return ok;
    };
    assert(!load(16911433729) && strstr(marker,"VRRNG!") && !engine.done);
    memory.refuse=true;
    assert(!load(used) && strstr(marker,"VRMEM!") && !engine.done);
    memory.refuse=false;
    engine.interrupt=true;
    assert(!load(used) && strstr(marker,"VRIO!!") && engine.done == 64);
    engine.interrupt=false;
    rewind(engine.bundle);
    engine.done=0;
    assert(load(used) && engine.done==32241 && strstr(marker,"VROK!!"));
    fclose(engine.bundle);
    memory.release(memory.data,132059136);
    puts("F36 discovery: overlap, no memory, short read rejected; 32241-block handoff accepted.");
}
