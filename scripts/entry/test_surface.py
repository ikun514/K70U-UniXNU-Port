# SPDX-License-Identifier: BSD-2-Clause-Patent
import struct
import unittest
import zlib

from check_surface import GPU_TAGS, history, records


def usb(rows):
    body = b"GPU1" + struct.pack("<I", len(rows))
    for tag, a, b, c in rows:
        body += struct.pack("<IIQQQ", GPU_TAGS.index(tag)+1, a if tag=="MCOMMIT" else 0, a,b,c)
    return body + struct.pack("<I", zlib.crc32(body))


class SurfaceTest(unittest.TestCase):
    def test_history(self):
        def trace(rows):
            return b"K70U-F44:UFSIN!\n"+b"".join(
                f"[S]{tag}: 0x0 {i:#x} {b:#x} {c:#x}\n".encode() for tag,i,b,c in rows)
        rows = []
        for i in range(1,49):
            rows.append(("MDIRTY",i,13234560 if i==1 else 64,9000))
            if 2<=i<=4:
                rows += [("GTILE",i,14640,14640), ("MBLIT",i,4000,60), ("MBAND",i,14640,138)]
            rows.append(("MCOMMIT",i,150,3))
            if 2<=i<=4:
                rows.append(("GSCAN",i,1,1))
        self.assertEqual(len(history(trace(rows),2,4)),5)
        old = [r for r in rows if r[0]!="MBLIT"]
        self.assertEqual(len(history(trace(old),2,4)),2)
        for at in (3,4,5,6,7):
            with self.assertRaises(ValueError):
                history(trace(rows[:at]+rows[at+1:]),2,4)
        rows[3],rows[5] = rows[5],rows[3]
        with self.assertRaises(ValueError):
            history(trace(rows),2,4)

    def test_recycle(self):
        rows = []
        for i in range(1,25):
            rows += [("MSWAP",65,0,0x42475241), ("MQUEUE",1,1,0), ("GSOURCE",i,1600,1)]
            if i==1:
                rows += [("GREF",31,0,0), ("GREF",38,1,0), ("GREF",39,1,1)]
            rows += [("GWORK",i,245,195), ("GSTEP",i,224+256*i,i),
                     ("GBLEND",i,0xffffff,0xffffff), ("GOVER",i,min(224,32+64*i),100),
                     ("GWAIT",i,0,3), ("GTILE",i,14640,14640), ("MCOMMIT",i,43000,3),
                     ("GSCAN",i,1,1)]
        rows += [("GSTREAM",24,0,1400000), ("GCORES",12,0x7700bb,0x7700bb),
                 ("GFENCE",168,1,1), ("GAPPEND",256,224,480),
                 ("GFIRST",168,0x4b37305543534630,1), ("GQUEUE",6368,1,6),
                 ("GRESULT",0x4b37305543534631,24,0xffffff), ("GPRE",0x86,0x87,0x100),
                 ("GRESET",256,0,0), ("GASEND",1,0,0), ("GQUIET",63,7,0),
                 ("GREF",40,1,1), ("GREF",41,1,0), ("GREF",32,1,0),
                 ("GREF",33,0,0), ("GREF",34,0,0)]
        def check(items):
            return records(usb(items), True, True, True, True)[1:]
        self.assertEqual(check(rows),(1,24))
        ramp = [(tag,i,i+221 if tag=="GOVER" and i>3 else a,b) for tag,i,a,b in rows]
        def fresh(items):
            return records(usb(items), True, True, True, True, ramp=True)[1:]
        self.assertEqual(fresh(ramp),(1,24))
        with self.assertRaises(ValueError):
            check(ramp)
        with self.assertRaises(ValueError):
            fresh(rows)
        for i in (4,17,24):
            with self.assertRaises(ValueError):
                fresh([(tag,n,a-1 if tag=="GOVER" and n==i else a,b) for tag,n,a,b in ramp])
        with self.assertRaises(ValueError):
            records(usb(rows),True,True,True)
        for key in (("GSCAN",4),("GWORK",15),("GCORES",12),("GBLEND",24)):
            with self.assertRaises(ValueError):
                check([r for r in rows if r[:2]!=key])
        for t in [("GOVER",4,96,100), ("GSTEP",24,6368,22),
                  ("GTILE",19,14639,14640), ("GSTREAM",24,0,4000000)]:
            with self.assertRaises(ValueError):
                check([t if r[:2]==t[:2] else r for r in rows])

    def test_stream(self):
        rows = []
        for i in range(1,4):
            rows += [("MSWAP", 65, 0, 0x42475241), ("MQUEUE", 1, 1, 0),
                     ("GSOURCE", i, 72, 1)]
            if i == 1:
                rows += [("GREF",31,0,0), ("GREF",38,1,0), ("GREF",39,1,1)]
            rows += [("GSTEP", i, 224+256*i, i), ("GBLEND", i, 0xffffff, 0xffffff),
                     ("GWAIT", i, 152, 3), ("GTILE", i, 768, 768),
                     ("MCOMMIT", i, 4421, 3), ("GSCAN", i, 1, 1)]
        rows += [("GSTREAM",3,0,312000), ("GFENCE",168,1,1), ("GAPPEND",256,224,480),
                 ("GFIRST",168,0x4b37305543534630,1), ("GQUEUE",992,1,6),
                 ("GRESULT",0x4b37305543534631,3,0xffffff), ("GPRE",0x86,0x87,0x100),
                 ("GRESET",256,0,0), ("GASEND",1,0,0), ("GQUIET",63,7,0),
                 ("GREF",40,1,1), ("GREF",41,1,0), ("GREF",32,1,0),
                 ("GREF",33,0,0), ("GREF",34,0,0)]
        self.assertEqual(records(usb(rows), True)[1:], (1,3))
        over = []
        for tag, seq, b, c in rows:
            over.append((tag, seq, 384, 384) if tag == "GTILE" else (tag, seq, b, c))
            if tag == "GBLEND":
                over.append(("GOVER", seq, 32+64*seq, 48))
        self.assertEqual(records(usb(over), True, True)[1:], (1,3))
        band = [(r[0],r[1],14640,14640) if r[0]=="GTILE" else r for r in over]
        self.assertEqual(records(usb(band), True, True, True)[1:], (1,3))
        pos = next(i for i,r in enumerate(band) if r[0]=="GFENCE")
        for limit in (1,12):
            core = ("GCORES",limit,0x30001,0x30000)
            self.assertEqual(records(usb(band[:pos]+[core]+band[pos:]),True,True,True)[1:],(1,3))
        for bad in ([core,core], [("GCORES",13,1,1)], [("GCORES",12,1,3)],
                    [("GCORES",12,4,4)], [("GCORES",12,3,0)]):
            with self.assertRaises(ValueError):
                records(usb(band[:pos]+bad+band[pos:]),True,True,True)
        for candidate, mode in ((band,False), (over,True)):
            with self.assertRaises(ValueError):
                records(usb(candidate), True, True, mode)
        for bad in (("GTILE",3,14640,14639), ("GSOURCE",2,14641,1), ("GOVER",2,160,14641)):
            with self.assertRaises(ValueError):
                records(usb([bad if r[:2]==bad[:2] else r for r in band]), True, True, True)
        timed = []
        for row in over:
            if row[0] == "GSTEP":
                timed.append(("GWORK", row[1], 135, 18))
            timed.append(row)
        self.assertEqual(records(usb(timed), True, True)[1:], (1,3))
        i = timed.index(("GWORK", 2, 135, 18))
        for replacement in ([], [timed[i]]*2, [("GWORK", 3, 135, 18)], [("GWORK", 2, 1 << 63, 18)]):
            with self.assertRaises(ValueError):
                records(usb(timed[:i] + replacement + timed[i+1:]), True, True)
        for bad in (("GOVER",1,96,0), ("GOVER",2,160,385), ("GOVER",3,225,1),
                    ("GTILE",3,768,768), ("GSOURCE",2,385,1)):
            corrupt = [bad if r[:2]==bad[:2] else r for r in over]
            with self.assertRaises(ValueError):
                records(usb(corrupt), True, True)
        for candidate, mode in ((rows, True), (over, False), (over[:-1], True)):
            with self.assertRaises(ValueError):
                records(usb(candidate), True, mode)
        # The last display can acknowledge after reset but never after IDLE.
        for before, success in [(40,True), (41,True), (32,False)]:
            delayed = rows.copy()
            ack = delayed.pop(delayed.index(("GSCAN",3,1,1)))
            at = next(i for i,r in enumerate(delayed) if r[:2]==("GREF",before))
            delayed.insert(at,ack)
            if success:
                self.assertEqual(records(usb(delayed), True)[1:], (1,3))
            else:
                with self.assertRaises(ValueError):
                    records(usb(delayed), True)
        with self.assertRaises(ValueError):
            records(usb(rows))
        for i in range(len(rows)):
            with self.subTest(dropped=i), self.assertRaises(ValueError):
                records(usb(rows[:i]+rows[i+1:]), True)
        for bad in [("GSTEP",2,736,1), ("GSTEP",2,480,2), ("GWAIT",2,32000,3),
                    ("GBLEND",2,0xffffff,0xfffffe), ("GSCAN",2,0,1), ("GTILE",2,767,768),
                    ("MCOMMIT",2,4101,1), ("GSOURCE",2,0,1), ("GSTREAM",3,1,220000)]:
            corrupt = [bad if row[:2] == bad[:2] else row for row in rows]
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                records(usb(corrupt), True)

    def test_same_frame_result(self):
        rows = [
            ("MSWAP", 65, 0, 0x42475241), ("MQUEUE", 1, 1, 0),
            ("GSOURCE", 1, 72, 1), ("GREF", 31, 0, 0), ("GREF", 38, 1, 0), ("GREF", 39, 1, 1),
            ("GFENCE", 168, 1, 1), ("GAPPEND", 256, 224, 480),
            ("GFIRST", 168, 0x4b37305543534630, 1), ("GQUEUE", 480, 1, 6),
            ("GRESULT", 0x4b37305543534631, 1, 0xffffff), ("GBLEND", 1, 0xffffff, 0xffffff),
            ("GPRE", 0x86, 0x87, 0x100), ("GRESET", 256, 0, 0), ("GASEND", 1, 0, 0),
            ("GQUIET", 63, 7, 0), ("GREF", 40, 1, 1), ("GWAIT", 1, 12000, 3),
            ("GTILE", 1, 768, 768), ("MCOMMIT", 1, 3100, 3), ("GSCAN", 1, 1, 1),
            ("GREF", 41, 1, 1), ("GREF", 32, 1, 0), ("GREF", 33, 0, 0), ("GREF", 34, 0, 0)]
        self.assertEqual(records(usb(rows))[1:], (1, 1))
        for bad in [("GSOURCE", 1, 0, 1), ("GBLEND", 2, 0xffffff, 0xffffff),
                    ("GBLEND", 1, 0xfffffe, 0xffffff), ("GTILE", 1, 768, 767),
                    ("GWAIT", 1, 32000, 3), ("GWAIT", 1, 10, 1), ("GWAIT", 2, 1, 3),
                    ("GTILE", 2, 768, 768),
                    ("GSCAN", 2, 1, 1), ("GFENCE", 168, 0, 1)]:
            with self.assertRaises(ValueError):
                records(usb([bad if t[0]==bad[0] else t for t in rows]))
        with self.assertRaises(ValueError):
            records(usb(rows+[("GPIXEL",0,1,2)]))


if __name__ == "__main__":
    unittest.main()
