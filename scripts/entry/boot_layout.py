#!/usr/bin/env python3
"""Read-only K70U boot layout check. Does not authenticate images or authorize deployment."""
import argparse
from pathlib import Path
import struct


PAGE = 4096
CAPACITY = 64 << 20


def require(ok, message):
    if not ok:
        raise ValueError(message)


def take(data, offset, length, label):
    require(0 <= offset <= len(data) and 0 <= length <= len(data)-offset,
            f"{label} exceeds its container")
    return data[offset:offset+length]


def metadata(blob):
    header = take(blob, 0, 256, "vbmeta header")
    require(header[:4] == b"AVB0", "missing AVB0 header")
    auth, aux, algorithm = struct.unpack_from(">QQI", header, 12)
    require(algorithm and auth and aux and not (auth % 64 or aux % 64), "expected signed layout")
    require(struct.unpack_from(">I", header, 120)[0] == 0, "unexpected vbmeta flags")
    aux_data = take(blob, 256 + auth, aux, "auxiliary block")
    public = take(aux_data, *struct.unpack_from(">QQ", header, 64), "public key")
    require(public, "missing public key")
    descriptors = take(aux_data, *struct.unpack_from(">QQ", header, 96), "descriptors")
    pos = 0
    items = []
    while pos < len(descriptors):
        tag, size = struct.unpack(">QQ", take(descriptors, pos, 16, "descriptor header"))
        require(size % 8 == 0, "descriptor alignment")
        items.append((tag, take(descriptors, pos+16, size, "descriptor")))
        pos += 16 + size
    return public, items, 256 + auth + aux


def boot_key(vbmeta):
    keys = []
    for tag, data in metadata(vbmeta)[1]:
        if tag == 4:
            index, name_len, key_len = struct.unpack(">III", take(data, 0, 12, "chain"))
            if take(data, 76, name_len, "partition") == b"boot":
                require(index == 3 and key_len > 0, "unexpected boot chain")
                keys.append(take(data, 76+name_len, key_len, "boot key"))
    require(len(keys) == 1, "expected exactly one boot chain")
    return keys[0]


def covered(desc, partition):
    lengths = []
    for tag, raw in desc:
        if tag == 2:
            require(len(raw) >= 116, "truncated hash descriptor")
            n, = struct.unpack_from(">I", raw, 40)
            if take(raw, 116, n, "image partition") == partition:
                lengths.append(struct.unpack_from(">Q", raw)[0])
    return lengths


def inspect(data, parent=None):
    require(len(data) == CAPACITY, f"boot size {len(data)}, expected {CAPACITY}")
    require(data[:8] == b"ANDROID!" and struct.unpack_from("<I", data, 40)[0] == 4
            and struct.unpack_from("<I", data, 20)[0] == 1584, "expected Android v4")
    kernel, ramdisk = struct.unpack_from("<II", data, 8)
    signature, = struct.unpack_from("<I", data, 1580)
    body = PAGE + sum((n + PAGE - 1) // PAGE * PAGE for n in (kernel, ramdisk, signature))
    magic, major, minor, original, offset, size = struct.unpack_from(">4sIIQQQ", data, CAPACITY-64)
    require((magic, major, minor) == (b"AVBf", 1, 0), "missing or incompatible AVB footer")
    # This ROM carries its 16 KiB GKI certificate area outside the v4 length.
    require(signature == 0, "unexpected v4 signature field for this reference")
    require(0 < kernel and body + 16384 == original <= offset and offset % PAGE == 0
            and offset+size <= CAPACITY-PAGE, "v4 body and footer disagree")
    cursor = body
    for partition, expected in ((b"boot", body), (b"generic_kernel", kernel)):
        _, entries, used = metadata(data[cursor:original])
        require(covered(entries, partition) == [expected], "GKI certificate extent mismatch")
        cursor += used
    require(not any(data[cursor:original]), "unexpected GKI certificate tail")
    public, desc, consumed = metadata(data[offset:offset+size])
    require(consumed == size, "inconsistent vbmeta length")
    lengths = covered(desc, b"boot")
    require(lengths == [original], "boot descriptor does not cover the original image")
    if parent is not None:
        require(boot_key(parent) == public, "boot public key differs from the supplied chain")
    return body, offset, size


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("boot", type=Path)
    p.add_argument("vbmeta", type=Path)
    args = p.parse_args()
    try:
        body, off, n = inspect(args.boot.read_bytes(), args.vbmeta.read_bytes())
    except (ValueError, OSError) as e:
        p.error(str(e))
    print(f"boot body {body}, metadata [{off}, {off+n}), matching boot chain key field")
    print("Layout only. Payload authenticity and signatures have not been verified.")
