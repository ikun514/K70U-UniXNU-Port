# SPDX-License-Identifier: BSD-2-Clause-Patent
import json
from pathlib import Path
import struct
import tempfile
import unittest

from strict_fileset import native_page_site, verify


class NativePages(unittest.TestCase):
    def test_native_slot_only(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "sites.json"
            entry = dict(site="0xfffffe0008143ee0", native_symbol="_unixnu_kernel_stack_shift")
            for bad in ([], [entry, entry], [dict(entry, addend=4)],
                        [dict(entry, site="0xfffffe0008143ee8")], [dict(entry, native_symbol="_other")]):
                path.write_text(json.dumps({"sites": bad}))
                with self.assertRaises(ValueError):
                    native_page_site(path)
            path.write_text(json.dumps({"sites": [entry], "data": ["unchanged"]}))
            native_page_site(path)
            result = json.loads(path.read_text())
            self.assertEqual(result["data"], ["unchanged"])
            self.assertEqual(result["sites"][0]["native_symbol"], "_PAGE_SHIFT_CONST")
            with self.assertRaises(ValueError):
                native_page_site(path)

    def test_reject_old_report(self):
        with tempfile.TemporaryDirectory() as folder:
            dest = Path(folder) / "kernel.macho"
            dest.write_bytes(struct.pack("<4I", 0xfeedfacf, 0x100000c, 2, 12))
            report = dict(format="MH_FILESET", mapping_complete=True, candidate_written=True,
                          allow_missing=False, page_size=16384, missing={}, stubbed={})
            verify(report, dest)
            for change in (dict(page_size=4096), dict(missing={"data": 1}),
                           dict(stubbed={"functions": 1}), dict(mapping_complete=False)):
                with self.assertRaises(ValueError):
                    verify({**report, **change}, dest)
