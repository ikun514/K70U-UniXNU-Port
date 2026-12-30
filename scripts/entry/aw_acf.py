# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Inspect private AW amplifier configuration in memory. No device I/O."""
import argparse
from collections import Counter
from pathlib import Path
import struct
import sys

HEADER = 80
MAGIC = 0x0a15f908
WIDTH = {1: 64, 0x01000000: 96}


def crc8(data):
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x8c if crc & 1 else 0)
    return crc


def inventory(blob):
    if len(blob) < HEADER or struct.unpack_from("<I", blob)[0] != MAGIC:
        raise ValueError("bad ACF header")
    size, count, base, version = struct.unpack_from("<4I", blob, 52)
    width = WIDTH.get(version)
    if not width or not count or size != width * count or base < HEADER or base+size > len(blob):
        raise ValueError("unexpected ACF descriptor table")
    ranges = []
    devices = {}
    for i in range(count):
        at = base + i*width
        kind, index, bus, addr, profile, section, length, off, checksum = struct.unpack_from(
            "<I16x4H4I", blob, at)
        if off < base+size or not length or off+length > len(blob):
            raise ValueError(f"invalid ACF region {i}")
        if crc8(memoryview(blob)[off:off+length]) != checksum:
            raise ValueError(f"ACF checksum mismatch at entry {i}")
        chip = struct.unpack_from("<I", blob, at+76)[0] if width == 96 else 0
        key = (kind, index, bus, addr, chip)
        profiles, sections = devices.setdefault(key, (set(), Counter()))
        profiles.add(profile)
        sections[section] += 1
        ranges.append((off, off+length))
    end = base+size
    for lo, hi in sorted(ranges):
        if lo != end:
            raise ValueError("unexpected gap or shared range in ACF data")
        end = hi
    if end != len(blob):
        raise ValueError("trailing ACF data")
    return version, count, devices


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", help="private aw882xx_acf.bin or - for stdin")
    name = parser.parse_args().file
    data = sys.stdin.buffer.read() if name == "-" else Path(name).read_bytes()
    version, count, devices = inventory(data)
    print(f"ACF version={version:#x} bytes={len(data)} sections={count} CRC8 OK")
    for (kind, index, bus, addr, chip), (profiles, sections) in devices.items():
        print(f"kind={kind} index={index} bus={bus} addr={addr:#x} chip={chip:#x} "
              f"profile_ids={len(profiles)} sections={dict(sections)}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as exc:
        sys.exit(str(exc))
