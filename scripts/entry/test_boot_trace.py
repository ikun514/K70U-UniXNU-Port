# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from boot_trace import decode


class ShutdownStages(unittest.TestCase):
    def test_latest_f44_only(self):
        start = b"K70U-F44:UFSIN!\n"
        for state in ("idle", "busy"):
            log = (start + b"[S]K70BUF: idle\n" + start +
                   b"[S]K70ROOT: balanced\n[S]K70VFS: final pass returned\r\n" +
                   b"[S]K70BUF: idle suffix\n[S]K70BUF: " + state.encode() + b"\n")
            self.assertEqual([s for s in decode(log) if s.startswith("K70")],
                             ["K70ROOT: balanced", "K70VFS: final pass returned", "K70BUF: " + state])

    def test_gpueb_trigger(self):
        start = b"K70U-F44:UFSIN!\n"
        for trigger in ("submit", "timer"):
            log = (start + b"[S]K70GPU: timer\n" + start +
                   b"[S]K70GPU: submit suffix\n[S]K70GPU: close\n" +
                   b"[S]K70GPU: " + trigger.encode() + b"\n")
            self.assertEqual([s for s in decode(log) if s.startswith("K70GPU")],
                             ["K70GPU: " + trigger])

    def test_missing_or_other_boot(self):
        for tag in (b"F43", b"F44"):
            log = b"K70U-" + tag + b":UFSIN!\n[S]K70BUF: idle"
            if tag == b"F43":
                log += b"\n"
            self.assertFalse(any(s.startswith("K70BUF") for s in decode(log)))


if __name__ == "__main__":
    unittest.main()
