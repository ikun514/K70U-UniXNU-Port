# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only, aggregate inspection of the observed 24B156 icon cache.

The key offset and pixel layout are observations from this build. A matching
key need not be the variant requested by SpringBoard in a particular frame.
No names, identifiers or pixels from the cache are returned.
"""
from array import array
from collections import defaultdict
import re
import stat
import struct
import sys
from uuid import UUID

GROUP = "/containers/Shared/SystemGroup"
SIDE = 204
PIXELS = SIDE * SIDE
BODY = PIXELS * 8
BIAS = 266


def key_links(mapping, bundles, ids):
    # Only exact, space-delimited system identifiers from the pinned allowlist.
    labels = defaultdict(set)
    hits = 0
    for app, ident in bundles.items():
        pattern = rb" " + re.escape(ident.encode("ascii")) + rb"(?= )"
        for match in re.finditer(pattern, mapping):
            pos = match.start() + 1 - BIAS
            if pos < 0:
                continue
            uid = mapping[pos:pos+16]
            if uid in ids:
                labels[uid].add(app)
                hits += 1
    if any(len(vals) != 1 for vals in labels.values()):
        raise ValueError("ambiguous icon cache key")
    return hits, {key: next(iter(vals)) for key, vals in labels.items()}


def populated(data):
    """Count nonzero RGB at opaque pixels under the RGBA16F hypothesis."""
    if len(data) != 48 + BODY or struct.unpack_from("<4I", data) != (9, BODY, 0, 3):
        raise ValueError("unexpected 204 icon candidate header")
    words = array("H")
    words.frombytes(memoryview(data)[48:])
    if sys.byteorder != "little":
        words.byteswap()
    return sum(a == 0x3c00 and ((r | g | b) & 0x7fff) != 0
               and max(r & 0x7fff, g & 0x7fff, b & 0x7fff) < 0x7c00
               for r, g, b, a in zip(words[::4], words[1::4], words[2::4], words[3::4]))


def summary(volume, known):
    def child(folder, pred):
        found = [oid for name, oid, kind in volume.dir_entries(folder) if kind == 4 and pred(name)]
        if len(found) != 1:
            raise ValueError("missing or ambiguous icon cache directory")
        return found[0]

    def read(node):
        if not (stat.S_ISREG(node.mode) and node.nlink == 1 and 0 < node.size <= 8 << 20):
            raise ValueError("invalid icon cache file")
        data = node.contents()
        if len(data) != node.size:
            raise ValueError("short icon cache read")
        return data

    top = volume.lookup(GROUP)
    if not top or top[1] != 4:
        raise ValueError("missing system group parent")
    folder = child(top[0], lambda n: n.startswith("systemgroup.") and "iconscache" in n.lower())
    for part in ("Library", "Caches", "com.apple.IconsCache"):
        folder = child(folder, part.__eq__)
    folder = child(folder, lambda _: True)
    files, maps = {}, []
    for name, oid, kind in volume.dir_entries(folder):
        if kind != 8:
            continue
        if name.endswith(".map"):
            maps.append(oid)
        elif name.endswith(".isdata"):
            if len(files) >= 512 or len(name) != 43:
                raise ValueError("unexpected icon cache layout")
            try:
                uid = UUID(name[:-7]).bytes
            except ValueError:
                raise ValueError("unexpected cache entry name") from None
            if uid in files:
                raise ValueError("duplicate cache entry")
            files[uid] = oid
    if len(maps) != 1 or not files:
        raise ValueError("missing or ambiguous icon cache map")
    hits, labels = key_links(read(volume.inode(maps[0])), known, files)
    if not hits:
        raise ValueError("no matching 24B156 cache keys")
    total = filled = 0
    unique = set()
    for uid, app in labels.items():
        node = volume.inode(files[uid])
        if node.size != 48 + BODY:
            continue
        total += 1
        if populated(read(node)) > PIXELS // 2:
            filled += 1
            unique.add(app)
    return dict(entries=len(files), key_hits=hits, linked=len(labels),
                system_apps=len(set(labels.values())), candidates_204=total,
                opaque_rgb_majority=filled, apps_with_color=len(unique))
