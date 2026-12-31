# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage the pinned NativeMetal frontend inside a disposable Mesa checkout."""
import shutil
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
nm, mesa = map(Path, sys.argv[1:])

for repo, pin in ((nm, "100be55dc19f8387753a0dee00e3eee9fc9fedf5"),
                  (mesa, "85fda3b36405bcaea8bffc64aa4f2651dc90770d")):
    rev = subprocess.check_output(["git", "-C", repo, "rev-parse", "HEAD"], text=True).strip()
    if rev != pin:
        sys.exit(f"unexpected revision {rev}")
    subprocess.run(["git", "-C", repo, "diff", "--quiet", "HEAD"], check=True)

dest = mesa / "src/panfrost/rothko"
src = nm / "cpp/air-to-nir"
# No GL/Vulkan driver is built. Otherwise this configuration links nir_stub.c.
nir = mesa / "src/compiler/nir/meson.build"
config = nir.read_text()
anchor = "files_libnir = []"
if config.count(anchor) != 1 or dest.exists():
    sys.exit("need a fresh pinned Mesa tree")
dest.mkdir()
nir.write_text(config.replace(anchor, "with_nir_headers_only = false\n" + anchor))
shutil.copytree(src / "include", dest / "include")
for f in ("air_to_nir.cpp", "air_to_nir_internal.hpp", "air_imageblock.inc",
          "air_metadata.cpp", "bitcode_reader.cpp", "mtlb_parser.cpp"):
    shutil.copyfile(src / "src" / f, dest / f)
for f in ("check_air.cpp", "pan_tile.c"):
    shutil.copyfile(here / f, dest / f)
for name in ("air_to_nir_internal.hpp", "air_to_nir.cpp"):
    path = dest / name
    text = path.read_text()
    text = "".join(s for s in text.splitlines(True) if not s.startswith('#include "freedreno/'))
    text = text.replace("struct ir3_compiler *compiler", "const nir_shader_compiler_options *compiler")
    text = text.replace("ir3_get_compiler_options(compiler_)", "compiler_")
    if "struct ir3_compiler" in text or "ir3_get_compiler_options" in text:
        sys.exit("IR3 compiler dependency remains")
    path.write_text(text)

(dest / "meson.build").write_text("""
executable('rothko-air',
  ['check_air.cpp', 'pan_tile.c', 'bitcode_reader.cpp', 'air_metadata.cpp',
   'mtlb_parser.cpp', 'air_to_nir.cpp'],
  include_directories : [inc_include, inc_src, inc_panfrost, include_directories('include')],
  cpp_args : ['-DNM_AIR_HAS_MESA=1', '-std=c++20'],
  dependencies : [idep_nir, idep_mesautil, idep_bi_opcodes_h, dep_libdrm],
  link_with : [libpanfrost_compiler],
  build_by_default : false,
)
""")
with (dest.parent / "meson.build").open("a") as f:
    f.write("\nsubdir('rothko')\n")
