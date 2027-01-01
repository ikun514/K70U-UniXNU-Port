# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_compute_backend import client, layer_client, surface_io, verify
from test_mali_resident import events, sealed

LOG = """BEGIN RothkoComputeBackend 24B156
INFO gpu=0xc8700008 cores=12 range=23 regs=128
PASS RothkoComputeBackend offscreen marker and sync
PASS RothkoComputeBackend imported marker and sync
SURFACE keys=4 created=0
SURFACE keys=6 created=0
SURFACE max_width=0 backing=mmap
PASS linear backing=mmap bpr=4928 pixels=3308640 bad=0 padding=130176 corrupt=0 sync=1 wait_us=1000
MALI_RC=0
"""


def backend_events():
    yield from events((0,0,1), 1)
    for i in range(3):
        t = 1000*(i+1)
        yield "MENTRY",i+1,t,t+10
        yield "MPOST",i+1,t+20,t+30
        yield "MRUN",i+1,t+40,t+840+i
        yield "MRETURN",i+1,t+850,t+860


class BackendTests(unittest.TestCase):
    def test_layer(self):
        log = "\n".join(LOG.splitlines()[:3]) + (
            "\nPASS layer src=2,2 dst=1050,189,90,89 scoped_bad=0 bad=0 corrupt=0 wait_us=702\nMALI_RC=0\n")
        self.assertEqual(layer_client(log), 702)
        for token in ("scoped_bad=0", " bad=0", "corrupt=0", "MALI_RC=0", "src=2,2", "90,89",
                      "cores=12", "wait_us=702"):
            with self.assertRaises(ValueError):
                layer_client(log.replace(token, token[:-1]+"1" if token != "wait_us=702" else "wait_us=0"))
        for broken in (LOG, log+log, log+"FAIL", log.split("MALI_RC")[0]):
            with self.assertRaises(ValueError):
                layer_client(broken)

    def test_mmap(self):
        rows = list(backend_events())
        raw = sealed(rows)
        self.assertEqual(verify(raw, LOG, "mmap")[0], [800,801,802])
        for bad in (rows[:-1], rows+rows, list(events()), rows+[("MSYNCMAP",2,1,2)],
                    [("MLIVE",1,65537,168) if r[:2] == ("MLIVE",1) else r for r in rows]):
            with self.assertRaises(ValueError):
                verify(sealed(bad), LOG, "mmap")
        for old, new in (("wait_us=1000", "wait_us=850"), ("sync=1", "sync=0"),
                         ("padding=130176", "padding=0"), ("corrupt=0", "corrupt=1"),
                         ("created=0", "created=1"), ("MALI_RC=0", "MALI_RC=20"),
                         ("bad=0", "bad=1"), ("imported", "offscreen")):
            with self.assertRaises(ValueError):
                verify(raw, LOG.replace(old, new), "mmap")
        with self.assertRaises(ValueError):
            client(LOG, "iosurface")

    def test_io_control(self):
        ok = ("MSURFIO", 4, 3, 0)
        fail = ("MSURFIO", 1, 3, (3 << 32) | 0xe00002c1)
        submit = ("MENTRY", 1, 100, 101)
        self.assertEqual(surface_io(sealed([ok, submit])), [])
        self.assertEqual(surface_io(sealed([ok, submit, fail])), [(1, 3, 3, 0xe00002c1)])
        for rows in ([fail], [submit, ok], [ok, ok], [("MSURFIO", 4, 3, 1)],
                     [("MSURFIO", 4, 3, 1 << 32)], [ok, ("MSURFIO", 5, 3, 0)]):
            with self.assertRaises(ValueError):
                surface_io(sealed(rows))

    def test_surface(self):
        text = LOG.replace("keys=6 created=0\nSURFACE max_width=0 backing=mmap",
                           "keys=6 created=1\nSURFACE bytes=13885440 bpr=5120 aligned=1")
        text = text.replace("mmap bpr=4928", "iosurface bpr=5120").replace("130176", "650880")
        self.assertEqual(client(text, "iosurface"), 1000)
        simple = text.replace("keys=4 created=0\nSURFACE keys=6", "keys=4")
        self.assertEqual(client(simple, "iosurface"), 1000)
        with self.assertRaises(ValueError):
            client(text, "mmap")
        for bad in (text.replace("13885440", "4096"), text.replace("aligned=1", "aligned=0"),
                    text.replace("13885440", "13885441"), text.replace("5120", "5121")):
            with self.assertRaises(ValueError):
                client(bad, "iosurface")
