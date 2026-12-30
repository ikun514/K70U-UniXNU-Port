# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the real ECM packet builder and host decoder without a USB device."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts/entry"))
import usb_debug as debug

SOURCE = r"""
#include "Mtu3Ecm.h"
#include <stdio.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
using namespace Rothko;
static uint8_t image[Ecm::bytes];

int main() {
#ifdef _WIN32
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
#endif
    Ecm e{};
    uint8_t p[60];
    for (unsigned i = 0; i < Ecm::bytes; ++i) image[i] = uint8_t(i);
    if (fread(p, 1, 60, stdin) != 60) return 1;
    e.request(p, 60);
    if (!e.command) return 2;
    e.response(0, 1234, 56, e.command == 3 ? Ecm::bytes : 0);
    if (e.command == 2) Ecm::store(e.reply + 44, 123);
    do {
        e.next(image);
        if (fwrite(e.reply, 1, e.len, stdout) != e.len) return 3;
        e.len = 0;
    } while (e.cursor < e.total);
}
"""


class Loopback:
    def __init__(self, exe):
        self.exe = exe

    def send(self, frame):
        self.output = subprocess.check_output([self.exe], input=frame)
        self.width = 508 if frame[18] == 3 else 60
        self.pos = 0

    def receive(self):
        self.pos += self.width
        return self.output[self.pos-self.width:self.pos]


def main():
    with tempfile.TemporaryDirectory() as directory:
        src = Path(directory) / "loop.cpp"
        exe = src.with_suffix(".exe")
        src.write_text(SOURCE, encoding="ascii")
        compiler = sys.argv[1:] or ["c++"]
        subprocess.run([*compiler, "-std=c++17", "-I", ROOT / "drivers/RothkoRamMedia/Ufs",
                        src, "-o", exe], check=True)
        link = Loopback(exe)
        for op in (1, 2, 3):
            seq, ms, data = debug.command(link, op)
            assert (seq, ms) == (56, 1234)
            assert link.pos == len(link.output)
            if op < 3:
                assert data == (123 if op == 2 else 0, 0, 0, 0)
        assert data == (bytes(range(256)) * (1 + debug.SIZE // 256))[:debug.SIZE]
        encoded = debug.png(data)
        assert struct.unpack(">II", encoded[16:24]) == (610, 1356)
        rgb = zlib.decompress(encoded[41:-16])
        assert len(rgb) == 1356 * (1 + 610 * 3)
        assert rgb[:4] == bytes((0, 0, 32, 0))
        print("ECM ping, status, complete frame and PNG OK")


if __name__ == "__main__":
    main()
