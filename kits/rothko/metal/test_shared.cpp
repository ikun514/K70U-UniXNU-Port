// SPDX-License-Identifier: MIT
#ifdef NDEBUG
#error "Shared buffer checks require assertions"
#endif
#include "RothkoShared.hpp"
#include <cassert>
#include <memory>
#include <vector>

struct Buffer {
    bool exposed = true, staged = false, imported = false;
    bool upload_ok = true, readback_ok = true;
    unsigned size = 257;
    mutable unsigned uploads = 0, readbacks = 0;
    bool rothko_exposed() const { return exposed; }
    bool is_wc_staged() const { return staged; }
    bool is_host_imported() const { return imported; }
    unsigned length() const { return size; }
    bool sync_cpu_to_gpu(unsigned off, unsigned n) const {
        assert(off == 0 && n == size);
        ++uploads;
        return upload_ok;
    }
    bool sync_gpu_to_cpu(unsigned off, unsigned n) const {
        assert(off == 0 && n == size);
        ++readbacks;
        return readback_ok;
    }
};
struct Texture {
    std::shared_ptr<Buffer> backing;
    bool direct;
    bool is_zero_copy_alias() const { return direct; }
    auto backing_buffer() const { return backing; }
};
struct Pass {
    std::vector<std::shared_ptr<Buffer>> keep_bufs;
    std::vector<std::shared_ptr<Texture>> keep_texs;
};

int main() {
    auto plain = std::make_shared<Buffer>(), staged = std::make_shared<Buffer>();
    auto opaque = std::make_shared<Buffer>(), imp = std::make_shared<Buffer>();
    auto empty = std::make_shared<Buffer>(), other = std::make_shared<Buffer>();
    auto hidden = std::make_shared<Buffer>();
    staged->staged = true;
    opaque->exposed = false;
    imp->imported = true;
    empty->size = 0;
    Pass pass{{nullptr, opaque, staged, imp, empty}, {nullptr, std::make_shared<Texture>(hidden, false)}};
    RothkoShared<Buffer> first;
    first.collect(pass);
    assert(first.empty());
    pass.keep_bufs.push_back(plain);
    pass.keep_texs.push_back(std::make_shared<Texture>(plain, true));
    pass.keep_texs.push_back(std::make_shared<Texture>(other, true));
    first.collect(pass);
    first.collect(pass);
    assert(!first.empty() && first.upload() && first.readback());
    assert(plain->uploads == 1 && plain->readbacks == 1 && other->uploads == 1 && other->readbacks == 1);
    for (auto &p : {staged, opaque, imp, empty, hidden}) assert(!p->uploads && !p->readbacks);
    RothkoShared<Buffer> next;
    next.collect(pass);
    assert(next.upload() && next.readback());
    assert(plain->uploads == 2 && plain->readbacks == 2);
    plain->upload_ok = false;
    assert(!next.upload());
    other->readback_ok = false;
    assert(!next.readback());
}
