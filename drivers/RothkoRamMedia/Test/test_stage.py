"""Exercise all Linux media profiles offline, without a toolchain or real public key."""
import os
from pathlib import Path
import runpy
import struct
import subprocess
import tempfile
import unittest
import uuid

ROOT = Path(__file__).resolve().parents[3]
builder = runpy.run_path(str(ROOT / "scripts/build-iphone-linux.py"))["trace_builder"]
media = runpy.run_path(str(ROOT / "scripts/entry/stage_verified.py"))
seed_pages = media["seed_pages"]


def seal(page):
    words = struct.unpack_from("<1022I", page, 8)
    mod = 0xffffffff
    weighted = sum(i*w for i, w in enumerate(reversed(words), 1))
    struct.pack_into("<II", page, 0, mod-(sum(words)+weighted)%mod, mod-(-weighted)%mod)


class Staging(unittest.TestCase):
    @unittest.skipUnless(os.getenv("ROTHKO_SPARSE_APFS_TEST") == "1", "requires Linux mkapfs, apfsck and sparse storage")
    def test_linux_apfs(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "blank.apfs"
            container = "ec33ae88-75b3-46db-a4b2-cc9836607c21"
            volume = "494a59af-2014-46b5-b96a-a2942e2a7bee"
            for size in (2 << 30, 256 << 30):
                with path.open("wb") as f:
                    f.truncate(size)
                subprocess.run(["mkapfs", "-s", "-L", "Data", "-U", container, "-u", volume, path], check=True)
                subprocess.run(["apfsck", path], check=True)
                pages = seed_pages(path, size, container, volume)
                indices = [index for index, _ in pages]
                self.assertEqual(indices, sorted(set(indices)))
                self.assertLess(indices[-1], size//4096)
                if size == 2 << 30:
                    with path.open("rb") as f:
                        reference = [(i, page) for i in range(size//4096)
                                     if (page := f.read(4096)) != bytes(4096)]
                    self.assertEqual(pages, reference)
                print(f"APFS bytes={size} nonzero_pages={len(pages)} last={indices[-1]}")

    def test_unsupported_ram_capacity(self):
        with tempfile.TemporaryDirectory() as tmp:
            for mib in (True, 0, 513, 2048.0, 262144):
                with self.assertRaises(ValueError):
                    media["ram_var"](Path(tmp), mib)
            self.assertFalse(list(Path(tmp).iterdir()))

    def test_nonzero_seed_pages(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "empty.apfs"
            size = (1 << 20) + 8192
            container, volume = uuid.uuid4(), uuid.uuid4()
            header = bytearray(4096)
            struct.pack_into("<4sIQ", header, 32, b"NXSB", 4096, size//4096)
            header[72:88] = container.bytes
            tail = bytearray(4096)
            tail[32:36] = b"APSB"
            tail[240:256] = volume.bytes
            seal(header)
            seal(tail)
            with path.open("wb") as f:
                f.write(header)
                f.seek(size-4096)
                f.write(tail)
            self.assertEqual(seed_pages(path, size, str(container), str(volume)),
                             [(0, header), (size//4096-1, tail)])
            for length, first, second in ((size-4096, container, volume),
                                          (size, volume, container), (size, container, container)):
                with self.assertRaises(ValueError):
                    seed_pages(path, length, str(first), str(second))

            for offset, original in ((0, header), (size-4096, tail)):
                bad = original.copy()
                bad[384] ^= 1
                with path.open("r+b") as f:
                    f.seek(offset)
                    f.write(bad)
                with self.assertRaises(ValueError):
                    seed_pages(path, size, str(container), str(volume))
                with path.open("r+b") as f:
                    f.seek(offset)
                    f.write(original)
            tail[240:256] = bytes(16)
            tail[320:336] = volume.bytes
            seal(tail)
            with path.open("r+b") as f:
                f.seek(size-4096)
                f.write(tail)
            with self.assertRaises(ValueError):
                seed_pages(path, size, str(container), str(volume))

    def test_profiles(self):
        with tempfile.TemporaryDirectory() as tmp:
            anchor = Path(tmp) / "fixture"
            anchor.write_bytes(b"VROOTKEY" + bytes(384) + b"\x01\x00\x01")
            for number, mode in enumerate((None, None, None, None, "sync", "sample",
                                           "wake", "audit", "trust"), 35):
                if mode == "trust":
                    number = 44
                with self.subTest(number=number):
                    work = Path(tmp) / str(number)
                    work.mkdir()
                    script = builder(work, anchor if number >= 36 else None,
                                     number >= 37, number >= 38, mode)
                    media = script.parent
                    self.assertTrue(script.is_file())
                    config = (media / "UfsConfig.h").read_text()
                    self.assertIn(f'ROTHKO_UFS_PREFIX "K70U-F{number}:"', config)
                    for flag, enabled in {
                        "VERIFIED": number >= 36, "G1": number >= 37, "PROBE": number >= 38,
                        "MATCH": 39 <= number <= 41, "SAMPLE": number in (40, 41),
                        "WAKE": number == 41, "TRACE": number == 44, "PAGED": number in (42, 44),
                    }.items():
                        self.assertIn(f"ROTHKO_UFS_{flag} {int(enabled)}\n", config)
                    for name in ("UfsAnchor.h", "verified_root.c", "xnu_crypto.c"):
                        self.assertEqual((media / name).exists(), number >= 36)
                    for name in ("RothkoUfsEngine.cpp", "RothkoUfsMedia.cpp", "LabLog.cpp"):
                        self.assertEqual((media / name).read_bytes(),
                                         (ROOT / "drivers/RothkoRamMedia/Ufs" / name).read_bytes())

    def test_trust_requires_anchor_and_probes(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            bad = work / "bad"
            bad.write_bytes(b"invalid")
            for key, probe in ((None, True), (bad, False), (bad, True)):
                with self.assertRaises(ValueError):
                    builder(work, key, True, probe, "trust")
            self.assertFalse((work / "trace-media").exists())


if __name__ == "__main__":
    unittest.main()
