"""Generate private PID 1 inputs from the matching vendor and b17208 images."""
import argparse
from pathlib import Path
import struct
import re
import lz4.block
from pack import BLOCK, MAGIC, decode, require


def order(vendor):
    require(vendor[:12] == b"VNDRBOOT\x04\0\0\0" and vendor[4096:4100] == MAGIC
            and struct.unpack_from("<I", vendor, 24)[0] == 55688480, "wrong vendor image")
    p, end = 4100, 4096+41094598
    archive = bytearray()
    while p < end:
        n, = struct.unpack_from("<I", vendor, p)
        require(0 < n <= end-p-4 and len(archive) < 256 << 20, "vendor archive size")
        archive.extend(lz4.block.decompress(vendor[p+4:p+4+n], uncompressed_size=BLOCK))
        p += n+4
    p, files = 0, {}
    while archive[p:p+6] == b"070701":
        fields = [int(archive[p+6+i*8:p+14+i*8], 16) for i in range(13)]
        name = archive[p+110:p+109+fields[11]].decode()
        p = (p+110+fields[11]+3) & ~3
        files[name] = archive[p:p+fields[6]]
        p = (p+fields[6]+3) & ~3
    lines = files["lib/modules/modules.dep"].decode().splitlines()
    deps = {Path(k).name: [Path(x).name for x in v.split()]
            for k, v in (line.split(":") for line in lines)}
    queue = files["lib/modules/modules.load"].decode().splitlines()
    require(queue[99] == "mediatek-drm.ko" and queue[103] == "mtk_dpc.ko", "module order")
    result = []

    def add(name):
        if name in result:
            return
        require(re.fullmatch(r"[a-zA-Z0-9_-]+\.ko", name) and "ufs" not in name
                and "mmc" not in name and "lib/modules/"+name in files, "module scope")
        for item in deps[name]:
            add(item)
        result.append(name)

    for name in (["mtk_sync.ko", "mtk_disp_notify.ko", "nvmem_mtk-devinfo.ko",
                  "timer-mediatek.ko", "device-apc-mt6989.ko", "mtk-mbox-mailbox.ko",
                  "tinysys-scmi.ko"] + queue[30:104] + ["leds-mtk-disp.ko"]):
        if name != "panel-n12-42-02-0a-dsc-cmd.ko":
            add(name)
    return result


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("vendor", "boot", "out"):
        cli.add_argument(key, type=Path)
    args = cli.parse_args()
    require(not args.out.resolve().is_relative_to(Path(__file__).resolve().parents[2]), "external output")
    modules = order(args.vendor.read_bytes())
    b = args.boot.read_bytes()
    require(b[44:68] == b"k70u.xnu=b17208:pending!", "unexpected carrier")
    n, = struct.unpack_from("<I", b, 8)
    raw = decode(b[4096:4096+n])
    pic = raw[0x3be0000:0x3be4000]
    require(len(pic) == 16384 and pic.count(0) == 10623, "picture")
    with args.out.open("x", encoding="ascii") as stream:
        print("static const char *const modules[] = {", file=stream)
        for name in modules:
            print(f'"/lib/modules/{name}",', file=stream)
        print("0};", file=stream)
        print("static const unsigned char picture[] = {"+",".join(map(str, pic))+"};", file=stream)
    print(len(modules), "modules for display, 128x128 picture")
