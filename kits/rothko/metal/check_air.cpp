// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "air_to_nir/bitcode_reader.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#ifdef NM_AIR_HAS_MESA
#include "air_to_nir_internal.hpp"
extern "C" const nir_shader_compiler_options *rothko_options();
extern "C" int rothko_compile(nir_shader *, const char *, unsigned);
#endif
using namespace nm::air;

int main(int argc, char **argv) {
#ifdef NM_AIR_HAS_MESA
    if (argc != 3) return 2;
#else
    if (argc != 2) return 2;
#endif
    std::ifstream file(argv[1], std::ios::binary);
    if (!file) return 2;
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(file), {});
    AirModule module;
    std::string err;
    if (!parse_air_bitcode(bytes.data(), bytes.size(), module, err) ||
        !parse_air_metadata(module, err)) {
        std::cerr << err << "\n";
        return 1;
    }
    if (module.target_triple != "air64-apple-ios27.2.0" || module.entries.size() != 1) return 3;
    const auto &ep = module.entries[0];
    const auto *fn = module.lookup_function(ep.func_val_id);
    const bool band = ep.func_name == "rothko_band";
    const bool blend = band || ep.func_name == "rothko_blend" || ep.func_name == "rothko_over";
    if (!fn || fn->is_declaration || (!blend && ep.func_name != "rothko_tile") ||
        ep.stage != AirStage::Compute || ep.inputs.size() != 2 || !ep.outputs.empty() ||
        ep.reqd_workgroup_size[0] != 8 || ep.reqd_workgroup_size[1] != 4 ||
        ep.reqd_workgroup_size[2] != 1) return 4;
    const auto &buf = ep.inputs[0], &gid = ep.inputs[1];
    if (buf.kind != AirArgKind::Buffer || buf.arg_index || !buf.has_location_index ||
        buf.location_index || buf.address_space != 1 || buf.access != (blend ? 3u : 2u) ||
        buf.type_size != 8 || buf.type_align != 8 || buf.type_name != "uint2" ||
        gid.arg_index != 1 || gid.kind != AirArgKind::ThreadPosInGrid ||
        gid.type_name != "uint2") return 5;
    std::cout << "NativeMetal parsed " << ep.func_name << ", 8x4x1, " << (blend ? "read/write" : "write") << " buffer(0), uint2 grid\n";
#ifdef NM_AIR_HAS_MESA
    glsl_type_singleton_init_or_ref();
    LoweringOptions opts{};
    opts.bindless = false;
    auto out = lower_air_to_nir(rothko_options(), module, ep, opts);
    if (!out.nir || out.status != NM_AIR_OK) {
        std::cerr << out.error_detail << "\n";
        return 6;
    }
    int rc = rothko_compile(out.nir, argv[2], band ? 117504u : 3456u);
    ralloc_free(out.nir);
    glsl_type_singleton_decref();
    return rc;
#endif
}
