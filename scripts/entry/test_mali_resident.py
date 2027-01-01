# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest
import zlib

from check_mali_resident import latency, session


def sealed(rows):
    data = b"K70U-F44:UFSIN!\n"
    for tag, a, b, c in rows:
        data += f"[S]{tag}: 0x0 {a:#x} {b:#x} {c:#x}\n".encode()
    return data + f"F44:R5:{zlib.crc32(data):08x}\n".encode()


def events(queues=(0,1)*4, hits=3):
    count = len(queues)
    yield "MALISVC",1,11,1
    for i,queue in enumerate(queues):
        yield "MLIVE",1,1+65536*queue,168
        if i==0:
            yield "MLIVE",3,196,1
            yield "GREF",40,1,1
            yield "MLIVE",4,0x3060000,0x7700bb
        yield "MLIVE",6,786600,3 if not i else 0x7700bb
        yield "MLIVE",5,15 if not i else 7,800+i
        yield "MLIVECMP",0,i+1,0
    yield "GQUIET",31,7,0
    yield "GRESET",256,0,0
    yield "GASEND",1,0,0
    yield "MLIVE",7,1,7
    yield "GREF",41,1,0
    yield "GREF",42,0,0
    yield "MLIVE",8,1,count
    yield "MLIVE",9,0,15
    yield "MALICLOSE",0,count,count
    yield "MSYNCMAP",2,hits,2


class ResidentTests(unittest.TestCase):
    def test_profiles(self):
        rows = list(events())
        self.assertEqual(session(sealed(rows), True), list(range(800,808)))
        self.assertEqual(session(sealed(rows[:-1])), list(range(800,808)))
        upgraded = [("MALISVC", 1, 75, 1), *rows[1:]]
        self.assertEqual(session(sealed(upgraded), True), list(range(800,808)))
        for raw, flag in [(sealed(rows), False), (sealed(rows[:-1]), True),
                          (sealed(rows)+b"x", True), (sealed(rows)*2, True),
                          (sealed(rows).replace(b"0x3", b"0x2", 1), True)]:
            with self.assertRaises(ValueError):
                session(raw,flag)

    def test_worker_timing(self):
        rows = []
        for i in range(8):
            t = (1<<32) + i*2000
            rows.extend([("MPOST",i+1,t,t+100),("MRUN",i+1,t+120,t+920+i),
                         ("MRETURN",i+1,t+950,t+1000)])
        def times(items):
            return list(latency(sealed(items),range(800,808)))
        self.assertEqual(times(rows)[7],(100,20,807,23,50))
        for bad in (rows[1:],rows[:-1]+[rows[2]],rows[:-1]+[("MRETURN",8,t+949,t+900)],
                    rows[:-2]+[("MRUN",8,t+120,t+930),rows[-1]],rows[:3]+rows):
            with self.assertRaises(ValueError):
                times(bad)

    def test_entry_timing(self):
        rows = []
        for i in range(8):
            t = 100 + i*2000
            rows.extend([("MENTRY",i+1,t-40,t-15), ("MPOST",i+1,t,t+100),
                         ("MRUN",i+1,t+120,t+920+i), ("MRETURN",i+1,t+950,t+1000)])
        def spans(items):
            return list(latency(sealed(items),range(800,808),True))
        self.assertEqual(spans(rows)[7],(25,15,100,20,807,23,50))
        for mutation in [rows[1:], rows+rows[:1], [("MENTRY",2,60,85)]+rows[1:],
                         [("MENTRY",1,60,101)]+rows[1:],
                         rows[:4]+[("MENTRY",2,1050,2085)]+rows[5:]]:
            with self.assertRaises(ValueError):
                spans(mutation)

    def test_loss_and_corruption(self):
        rows = list(events())
        for i in range(len(rows)):
            with self.assertRaises(ValueError):
                session(sealed(rows[:i]+rows[i+1:]),True)
        for bad in [("MLIVECMP",0,7,1), ("GREF",42,1,0), ("MSYNCMAP",2,3,1),
                    ("MLIVE",6,786599,3), ("MLIVE",5,0,811), ("MLIVE",1,2,168),
                    ("MALISVC",1,63,1), ("GQUIET",31,7,1)]:
            with self.assertRaises(ValueError):
                session(sealed([bad if r[:2]==bad[:2] else r for r in rows]),True)
