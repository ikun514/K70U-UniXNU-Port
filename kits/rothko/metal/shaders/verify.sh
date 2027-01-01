#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -eu
MESA=${1:?expected Mesa source directory}
MB=${2:-"$MESA/build-v12"}
test "$(git -C "$MESA" rev-parse HEAD)" = 44945d704522ab12da29e6ab039c437337e2ee10
grep -q 'git-44945d7045' "$MB/src/git_sha1.h"
WORK=$(mktemp -d)
trap 'rm -f "$WORK/probe.o" "$WORK/probe" "$WORK/probe.bin"; rmdir "$WORK"' EXIT
HERE=$(cd "$(dirname "$0")" && pwd)
for name in over_linear over_bo; do
    gcc -std=gnu11 -O2 -DPAN_ARCH=12 \
      -DUTIL_ARCH_LITTLE_ENDIAN=1 -DUTIL_ARCH_BIG_ENDIAN=0 \
      -DHAVE_STRUCT_TIMESPEC=1 -DHAVE_PTHREAD=1 -DHAVE_FUNC_ATTRIBUTE_PACKED=1 \
      -DHAVE___BUILTIN_FFS=1 -DHAVE___BUILTIN_FFSLL=1 \
      -DHAVE___BUILTIN_CTZ=1 -DHAVE___BUILTIN_CTZLL=1 \
      -DHAVE___BUILTIN_CLZ=1 -DHAVE___BUILTIN_CLZLL=1 \
      -DHAVE___BUILTIN_POPCOUNT=1 -DHAVE___BUILTIN_POPCOUNTLL=1 \
      -DHAVE___BUILTIN_BSWAP32=1 -DHAVE___BUILTIN_BSWAP64=1 \
      -I"$MESA/include" -I"$MESA/src" -I"$MESA/src/compiler" -I"$MESA/src/compiler/nir" \
      -I"$MESA/src/panfrost" -I"$MESA/src/panfrost/lib" -I"$MESA/src/panfrost/compiler" \
      -I"$MESA/src/panfrost/compiler/bifrost" -I"$MESA/src/panfrost/compiler/valhall" \
      -I"$MB/src" -I"$MB/src/compiler" -I"$MB/src/compiler/nir" \
      -I"$MB/src/panfrost" -I"$MB/src/panfrost/lib" -I"$MB/src/panfrost/compiler" \
      -I"$MB/src/panfrost/compiler/bifrost" -I"$MB/src/panfrost/compiler/bifrost/valhall" \
      -I"$MB/src/panfrost/compiler/valhall" -I"$MB/src/panfrost/lib/genxml" \
      -c "$HERE/$name.c" -o "$WORK/probe.o"
    g++ -O2 "$WORK/probe.o" \
      -Wl,--start-group \
      "$MB/src/panfrost/compiler/libpanfrost_compiler.a" \
      "$MB/src/panfrost/compiler/bifrost/libpanfrost_bifrost.a" \
      "$MB/src/panfrost/compiler/bifrost/libpanfrost_bifrost_disasm.a" \
      "$MB/src/panfrost/compiler/bifrost/valhall/libpanfrost_valhall_disasm.a" \
      "$MB/src/panfrost/compiler/midgard/libpanfrost_midgard.a" \
      "$MB/src/panfrost/compiler/midgard/libpanfrost_midgard_disasm.a" \
      "$MB/src/panfrost/model/libpanfrost_model_lib.a" \
      "$MB/src/compiler/nir/libnir.a" \
      "$MB/src/compiler/libcompiler.a" \
      "$MB/src/util/libmesa_util.a" \
      "$MB/src/util/libmesa_util_simd.a" \
      "$MB/src/util/libmesa_util_clflush.a" \
      "$MB/src/util/libmesa_util_clflushopt.a" \
      "$MB/src/c11/impl/libmesa_util_c11.a" \
      "$MB/src/util/blake3/libblake3.a" \
      -Wl,--end-group \
      -lpthread -lm -ldl -lz -o "$WORK/probe"
    "$WORK/probe" "$WORK/probe.bin"
    python3 - "$HERE" "$name" "$WORK/probe.bin" <<'PY'
import hashlib
from pathlib import Path
import re
import struct
import sys

here, name, binary = sys.argv[1:]
source, symbol = {
    "over_linear": ("ComputeLinear.h", "kOverLinearV12"),
    "over_bo": ("mali_csf_smoke.c", "kOverBoV12"),
}[name]
header = (Path(here).parent / source).read_text(encoding="utf8")
array = header.split(symbol + "[64] = {", 1)[1].split("};", 1)[0]
words = re.findall(r"0x([0-9a-fA-F]{16})ULL", array)
expected = struct.pack("<64Q", *(int(word, 16) for word in words))
actual = Path(binary).read_bytes()
if actual != expected:
    raise SystemExit(f"{name} differs from {symbol}")
print(f"{name} matches {symbol} {hashlib.sha256(actual).hexdigest()}")
PY
done
