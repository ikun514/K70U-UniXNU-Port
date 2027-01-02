// SPDX-License-Identifier: MIT
#include "RothkoIconStats.hpp"
#include "RothkoMaliCsfABI.h"
#include <cassert>
#include <vector>
using namespace RothkoIcons;
static_assert(Count == ROTHKO_MALI_ICON_WORDS);
struct Sink {
    unsigned calls = 0;
    void rothko_icon_counts(const uint32_t *words, uint32_t count) {
        assert(count == Count && words[Surface204] == 1 && words[Binding204] == 1);
        ++calls;
        assert(words[Completed] == (calls <= 1024 ? calls : 1024 + (calls - 1024) * 16));
    }
};

int main() {
    assert(!classify(204, 205, false));
    assert(!classify(128, 128, false));
    assert(!classify(180, 180, true));
    assert(classify(204, 204, false) && classify(204, 204, true));
    assert(totals[NearBinding] == 1 && totals[Small] == 1 && totals[Surface] == 3);
    { Attempt failed{true, Failed}; }
    { Attempt ok{true, Failed}; ok.done(); }
    { Attempt other{false, Failed}; }
    assert(totals[Failed] == 1);

    for (unsigned pitch : {1632u, 1664u}) {
        const unsigned span = 203 * pitch + 1632;
        std::vector<uint8_t> bytes(1 + span, 0);
        uint8_t *data = bytes.data() + 1;
        center(nullptr, pitch, span, false);
        center(data, 1631, span, false);
        center(data, pitch, span - 1, false);
        center(data, UINT64_MAX, UINT64_MAX, false);
        data[pitch * 102 + 102 * 8 + 1] = 0x80; // negative zero
        center(data, pitch, span, false);
        data[pitch * 94 + 110 * 8 + 5] = 0x3c;
        data[pitch * 110 + 94 * 8 + 7] = 0x3c;
        center(data, pitch, span, true);
    }
    assert(totals[SourceSampled] == 2 && totals[SourceColor] == 0 && totals[SourceAlpha] == 0);
    assert(totals[CopySampled] == 2 && totals[CopyColor] == 2 && totals[CopyAlpha] == 2);
    struct Texture { unsigned width, height; bool is_storage; };
    struct Bindings { Texture *textures; unsigned texture_count; };
    struct Draw { Bindings fs_bindings; bool use_custom_scissor; unsigned scissor_x, scissor_y, scissor_w, scissor_h; };
    struct Pass { unsigned width, height; Draw *draws; unsigned draw_count; };
    Texture textures[] = {{204, 204, true}, {204, 204, false}, {204, 204, false}};
    Draw draws[] = {
        {{textures, 1}, true, 700, 608, 136, 64},
        {{textures, 3}, true, 700, 608, 136, 64},
        {{textures, 2}, true, 836, 608, 1, 64},
        {{textures, 2}, true, 0, 608, 700, 64},
        {{textures, 2}, false, 700, 608, 136, 64},
        {{textures, 2}, true, 700, 673, UINT32_MAX, UINT32_MAX},
        {{textures, 2}, true, 0, 0, 1220, 2712},
    };
    bounds(Pass{1220, 2712, draws, 1}, true);
    assert(!totals[Prepared204] && !totals[Expanded204]);
    bounds(Pass{1220, 2712, draws, 7}, true);
    bounds(Pass{1220, 2712, draws + 4, 1}, false);
    assert(totals[Prepared] == 3 && totals[Expanded] == 2);
    assert(totals[Prepared204] == 2 && totals[Expanded204] == 1);
    assert(totals[Draw204] == 7 && totals[Scissor204] == 4);
    assert(totals[Top608] == 1 && totals[Bottom672] == 1);
    struct Binding {
        uint32_t view_format, format, row_stride_bytes;
        bool has_swizzle, tiling, baked_sampled;
        uint64_t gpu_va;
    };
    Binding view{5, 1, 0, true, true, true, 0};
    descriptor(view, 5);
    descriptor(view, 5);
    const Binding plain{0, 4, 1664, false, false, false, 1};
    for (unsigned i : {0u, 23u, 24u, 48u, 72u, 96u, 110u, 119u, 120u, UINT32_MAX})
        descriptor(plain, i);
    assert(totals[Fmt0] == ((1u << 23) | 33u));
    assert(totals[Fmt24] == 1 && totals[Fmt48] == 1 && totals[Fmt72] == 1);
    assert(totals[Fmt96] == ((1u << 23) | (1u << 14) | 1u));
    assert(totals[OutOfRange] == 2 && totals[MissingVa] == 2);
    assert(totals[ViewOverride] == 2 && totals[Swizzled] == 2);
    assert(totals[Tiled] == 2 && totals[NativePitch] == 2 && totals[Baked] == 2);
    // Test 0019 RGBA8 / FP16 origin and pixel sampling helpers.
    {
        std::vector<uint8_t> rgba(204 * 832, 0);
        recordReplace204(1u, rgba.data(), 832u, 204u, 204u, 0u, 0u);
        recordBind204(1u, rgba.data(), 832u, rgba.size());
        // Gray pixel at (102, 102)
        rgba[102 * 832 + 102 * 4 + 0] = 156;
        rgba[102 * 832 + 102 * 4 + 1] = 158;
        rgba[102 * 832 + 102 * 4 + 2] = 156;
        rgba[102 * 832 + 102 * 4 + 3] = 255;
        recordBind204(1u, rgba.data(), 832u, rgba.size());
        // Chromatic pixel at (94, 94) inside partial replace rect
        rgba[94 * 832 + 94 * 4 + 0] = 240;
        rgba[94 * 832 + 94 * 4 + 1] = 40;
        rgba[94 * 832 + 94 * 4 + 2] = 20;
        recordReplace204(1u, rgba.data() + 94 * 832 + 94 * 4, 832u, 17u, 17u, 94u, 94u);
        recordBind204(5u, rgba.data(), 832u, rgba.size());
        // Partial replace that misses center region -> counted in Replace204 only
        recordReplace204(1u, rgba.data(), 832u, 32u, 32u, 0u, 0u);
        // FP16 zero + chromatic (1.0, 0.0, 0.0, 1.0)
        std::vector<uint8_t> half(204 * 1664, 0);
        recordBind204(4u, half.data(), 1664u, half.size());
        half[102 * 1664 + 102 * 8 + 1] = 0x3c; // 1.0 in fp16 R
        recordBind204(4u, half.data(), 1664u, half.size());
        assert(totals[Replace204] == 3 && totals[ReplaceZero] == 1 &&
               totals[ReplaceNonZero] == 1 && totals[ReplaceColor] == 1);
        assert(totals[BindSampled204] == 5 && totals[BindZeroRgb] == 2 &&
               totals[BindGrayRgb] == 1 && totals[BindColorRgb] == 2);
        assert(totals[BindRgba8Zero] == 1 && totals[BindRgba8NonZero] == 2 &&
               totals[BindHalfZero] == 1 && totals[BindHalfNonZero] == 1);
    }
    static_assert(Count == 92);
    add(OffscreenRp);
    add(ComputeDisp);
    add(PipeFail);
    add(AfbcTex);
    assert(totals[OffscreenRp] == 1 && totals[ComputeDisp] == 1 &&
           totals[PipeFail] == 1 && totals[AfbcTex] == 1);
    Sink sink;
    for (unsigned i = 0; i < 50500; ++i) publish(sink);
    assert(sink.calls == 4096);
}
