"""F24 transport for the existing 96 MiB RothkoRamDiskDxe memory reservation."""
import struct
from strict_fileset import require

PAGE = 4096
SLOT = 96 << 20
LOGICAL = 112 << 20
PREFIX = 512
START = 16


def pack_sparse(raw):
    require(len(raw) == LOGICAL and raw[13] == 1 and raw[71:90] == b"K70UTEST   FAT32   ",
            "expected 112 MiB FAT32")
    reserved, = struct.unpack_from("<H", raw, 14)
    fat, = struct.unpack_from("<I", raw, 36)
    root, = struct.unpack_from("<I", raw, 44)
    require(root == 2 and (reserved + 2 * fat + 1) * 512 <= PREFIX * PAGE, "root prefix")
    data = bytearray(SLOT)
    struct.pack_into("<8sII", data, 0, b"K70USP01", LOGICAL, PAGE)
    page = START
    zero = bytes(PAGE)
    for i in range(LOGICAL // PAGE):
        block = raw[i * PAGE:(i + 1) * PAGE]
        if i >= PREFIX and block == zero:
            continue
        require(page < SLOT // PAGE, "sparse FAT exceeds reserved slot")
        struct.pack_into("<H", data, 16 + 2 * i, page)
        data[page * PAGE:(page + 1) * PAGE] = block
        page += 1
    print(f"Sparse FAT {LOGICAL} logical, {page * PAGE} stored in {SLOT}")
    return bytes(data)
