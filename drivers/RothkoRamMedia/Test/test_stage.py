"""Exercise all Linux media profiles offline, without a toolchain or real public key."""
from pathlib import Path
import runpy
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
builder = runpy.run_path(str(ROOT / "scripts/build-iphone-linux.py"))["trace_builder"]


class Staging(unittest.TestCase):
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
