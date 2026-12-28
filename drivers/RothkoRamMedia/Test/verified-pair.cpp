// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host replay. Link with VerifiedRoot and the OpenSSL test provider.
#include "MediaProbe.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

extern "C" const vr_crypto *host_provider(void);
static const char *lastMarker;
extern "C" void rothkoAppendLabRecord(const char *value) { lastMarker = value; }
static FILE *images[2];
static unsigned calls;
static bool damage;
static uint8_t *bundle;
static bool corruptPage, readFail;
static bool fetchPage(uint32_t n, uint8_t *out) {
    if (readFail || n >= Rothko::VerifiedPair::pageCount) return false;
    size_t offset = size_t(n) * 4096;
    size_t remaining = Rothko::VerifiedPair::bundleSize - offset;
    memcpy(out, bundle + offset, remaining < 4096 ? remaining : 4096);
    if (corruptPage) out[0] ^= 1;
    return true;
}
static uint8_t scratch[32*4096];

static bool readWindow(unsigned which, uint64_t start, uint32_t count, void *out) {
    ++calls;
#ifdef _WIN32
    if (_fseeki64(images[which], start * 4096, SEEK_SET)) return false;
#else
    if (fseeko(images[which], start * 4096, SEEK_SET)) return false;
#endif
    if (fread(out, 4096, count, images[which]) != count) return false;
    if (damage) static_cast<uint8_t *>(out)[count*4096 - 1] ^= 1;
    return true;
}

struct Dest {
    uint8_t bytes[sizeof(scratch)+4096];
    unsigned writes;
    size_t getLength() const { return sizeof(bytes); }
    size_t writeBytes(uint64_t offset, const void *src, size_t len) {
        assert(offset <= sizeof(bytes) && len <= sizeof(bytes)-offset);
        ++writes;
        memcpy(bytes + offset, src, len);
        return len;
    }
};
static Dest dest;

static void load(const char *name, uint8_t *p, size_t bytes) {
    FILE *f = fopen(name,"rb");
    assert(f && fread(p,1,bytes,f)==bytes && fgetc(f)==EOF && !ferror(f));
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
    using Pair = Rothko::VerifiedPair;
    auto b = static_cast<uint8_t *>(malloc(Pair::bundleSize));
    assert(b);
    load(argv[1], b, Pair::bundleSize);
    uint8_t key[VR_KEY_BYTES];
    load(argv[2], key, sizeof(key));
    const auto *crypto = host_provider();
    Pair pair;
    auto open = [&](uint64_t generation) {
        return pair.open(b, Pair::bundleSize, key, sizeof(key), generation, crypto, 2583040, 1543680);
    };
    auto io = [&](unsigned which, uint64_t first, uint32_t n) {
        return pair.transfer(which, first, n, scratch, sizeof(scratch), readWindow, &dest, 4096);
    };
    assert(!io(0,0,1) && !calls);
    assert(!open(2));
    for (unsigned i=0;i<16;++i) {
        uint8_t tmp = b[32+i]; b[32+i] = b[48+i]; b[48+i] = tmp;
    }
    assert(!open(1));
    for (unsigned i=0;i<16;++i) {
        uint8_t tmp = b[32+i]; b[32+i] = b[48+i]; b[48+i] = tmp;
    }
    const size_t sysSignature = 64 + 544 + 2583040*32 + VR_HEADER_BYTES;
    b[sysSignature] ^= 1;
    assert(!open(1) && !io(0,0,1) && !calls);
    b[sysSignature] ^= 1;
    assert(open(1));
    assert(!io(0,2583039,2) && !io(1,UINT64_MAX,1) && !io(2,0,1) &&
           !io(0,0,33) && !io(0,0,0) && !calls);
    for (unsigned i=0; i<2; ++i) {
        images[i]=fopen(argv[i+3],"rb");
        assert(images[i]);
        assert(io(i,0,32) && !memcmp(dest.bytes+4096+32,"NXSB",4));
        const uint64_t end = i ? 1543680 : 2583040;
        assert(io(i,end-1,1));
        memset(dest.bytes,0xa5,sizeof(dest.bytes));
        damage=true;
        assert(!io(i,0,32));
        damage=false;
        for (auto byte:dest.bytes) assert(byte == 0xa5);

    }
    assert(calls==6 && dest.writes==4);
    assert(Rothko::probeMedia(pair, readWindow, scratch) && strstr(lastMarker,"SYPASS"));
    damage=true;
    assert(!Rothko::probeMedia(pair, readWindow, scratch) && strstr(lastMarker,"PRBAD!"));
    auto failedRead = [](unsigned, uint64_t, uint32_t, void *) { return false; };
    assert(!Rothko::probeMedia(pair, failedRead, scratch) && strstr(lastMarker,"PRIO!!"));
    damage = false;
    bundle = b;
    static uint8_t memory[Pair::resident];
    assert(!pair.ready() && !pair.pinPages(b,memory,sizeof(memory)-1,fetchPage));
    assert(pair.pinPages(b,memory,sizeof(memory),fetchPage) && pair.ready());
    assert(!pair.pinPages(b,memory,sizeof(memory),fetchPage));
    for (unsigned i=0; i<2; ++i) {
        const uint64_t end = i ? 1543680 : 2583040;
        assert(io(i,0,32) && io(i,90,32) && io(i,end-1,1));
        auto saved = dest.writes;
        corruptPage = true;
        assert(!io(i,0,1));
        corruptPage = false;
        readFail = true;
        assert(!io(i,90,32));
        readFail = false;
        damage = true;
        assert(!io(i,end-1,1));
        damage = false;
        assert(dest.writes == saved);
    }
    printf("Pinned policy pages, %zu bytes retained, both boundary reads and rejection tests passed.\n",sizeof(memory));
    for (auto file:images) fclose(file);
    free(b);
    puts("Verified both signed windows. Ordered pair, generation, signature, range and copy-out checks passed.");
    return 0;
}
