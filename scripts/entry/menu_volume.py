#!/usr/bin/env python3
"""Create the 1 MiB FAT12 menu fixture. No kernel, boot header or device access."""
import argparse
from pathlib import Path
import struct
import tomllib

from pyfatfs.PyFat import PyFat
from pyfatfs.PyFatFS import PyFatFS

SIZE = 1 << 20
CONFIG = b"""version = 1
[boot]
timeout = -1
fallback_timeout = 30
default = "tools"

[ui]
title = "K70U M01"

[[entry]]
id = "tools"
title = "K70U M01 - Tools"
type = "action"
action = "tools"

[[entry]]
id = "reset"
title = "Restart"
type = "action"
action = "reset"

[[entry]]
id = "off"
title = "Power off"
type = "action"
action = "shutdown"
"""
MENU = "/EFI/UniXNU/unixnu.toml"


def build(out):
    if not out.name.endswith(".menu.fat") or out.resolve().is_relative_to(
            Path(__file__).resolve().parents[2]):
        raise ValueError("use a fresh *.menu.fat outside the source tree")
    with out.open("xb") as stream:
        stream.truncate(SIZE)
    fs = PyFat()
    fs.mkfs(str(out), PyFat.FAT_TYPE_FAT12, size=SIZE, label="K70UMENU")
    fs.close()
    with PyFatFS(str(out)) as volume:
        volume.makedirs("/EFI/UniXNU")
        volume.writebytes(MENU, CONFIG)
    with PyFatFS(str(out), read_only=True) as volume:
        data = tomllib.loads(volume.readbytes(MENU).decode("ascii"))
        if data != tomllib.loads(CONFIG.decode("ascii")):
            raise ValueError("unexpected menu")
    with out.open("rb") as stream:
        sector = stream.read(512)
    if (sector[43:62] != b"K70UMENU   FAT12   " or sector[510:] != b"\x55\xaa"
            or struct.unpack_from("<H", sector, 19)[0] != SIZE // 512):
        raise ValueError("unexpected BPB")
    print(f"M01 FAT12 menu, {SIZE // 512} sectors. No OS. Do not flash the raw volume.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    build(parser.parse_args().output)
