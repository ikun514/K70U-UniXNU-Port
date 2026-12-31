# SPDX-License-Identifier: BSD-2-Clause-Patent
import struct
import unittest
from cache_linkedit import chunks
from cache_stubs import symbols, render, libraries
from probe_cache_stubs import inspect
from probe_classic import source


class StubTests(unittest.TestCase):
    def test_resource_fork(self):
        table = struct.pack("<III",12,14,18)
        self.assertEqual(list(chunks(table+b"abcdxy",65537)), [(b"ab",65536),(b"cdxy",1)])
        for offsets in [(11,14,18), (12,19,18), (12,12,18), (12,14,17)]:
            with self.assertRaises(ValueError):
                list(chunks(struct.pack("<III",*offsets)+b"abcdef",65537))

    def test_exports(self):
        self.assertEqual(symbols(b"\0\1_x\0\6\2\4\0\0"),{"_x":4})
        for data in [b"",b"\x80"*11,b"\0\1x\0\0",b"\0\1x\0\7",b"\0\1\0\0",
                     b"\0\1_x\0\6\2\4\0",b"\0\1_x\0\6\1\x80\0"]:
            with self.assertRaises(ValueError):
                symbols(data)
        text = render("/test",{"_weak":4,"_abs":2,"_tls":1,"_a'b":0})
        for key in ("weak-symbols:", "thread-local-symbols:", "'_a''b'"):
            self.assertIn(key,text)
        self.assertNotIn("_abs",text)

    def test_classic_assembly(self):
        stub = render("/test", {"_a'b":0, "_weak":4})
        asm = source(stub, "/test")
        self.assertIn('"_a\'b":',asm)
        self.assertEqual(asm.count(".weak_definition"),1)
        self.assertIn('.weak_definition "_weak"',asm)
        with self.assertRaises(ValueError):
            source(stub, "/wrong")
        for exports in ({"_tls":1}, {"_x":0, "_tls":1}, {'_a"b':0}, {"a\\b":0}, {}):
            with self.assertRaises(ValueError):
                source(render("/test",exports),"/test")

    def test_install_names(self):
        deps = [path for path,_ in libraries()]
        commands = b""
        for path in deps:
            data = path.encode()+b"\0"
            commands += struct.pack("<6I",12,24+len(data),24,0,0,0)+data
        for cpu in (0,2,0x80000002):
            blob = struct.pack("<8I",0xfeedfacf,0x100000c,cpu,8,len(deps),len(commands),0,0)+commands
            self.assertEqual(inspect(blob),cpu)
            with self.assertRaises(ValueError):
                inspect(blob.replace(b"Metal",b"Other"))
