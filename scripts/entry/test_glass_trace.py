# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from check_glass_trace import analyze


def render(size="1220x2712", shader="glass_background_cr_lph", count=1):
    return (f"RP {size} fmt=4 ios=1 afbc=0 ml=0 load=load store=1 disc=0 draws={count} "
            "clear=(0.00,0.00,0.00,0.00)\n" +
            "".join(f"  D{i} fs={shader} vs=v t0=128x128:f4:tl0\n" for i in range(min(24, count))))


def cb(*passes):
    return f"=== CB ops={len(passes)} fused=0 ===\n" + "".join(passes)


class GlassTraceTests(unittest.TestCase):
    def setUp(self):
        self.blur = render("128x128", "variable_blur_downsample_frag_lph")
        self.sample = cb(self.blur, render())

    def test_same_buffer(self):
        self.assertEqual(analyze(cb(self.blur) + cb(render()))["covered"], 0)
        self.assertEqual(analyze(cb(self.blur, render("128x128")))["covered"], 0)
        for wrong in ("fmt=1 ios=1", "fmt=4 ios=0"):
            self.assertEqual(analyze(self.sample.replace("fmt=4 ios=1", wrong))["covered"], 0)

    def test_coverage_and_run(self):
        for key, alternate in (("afbc=0", "afbc=1"), ("tl0", "tl1"), ("tl0", "tl2")):
            result = analyze(self.sample * 2 + self.sample.replace(key, alternate, 1) + self.sample)
            self.assertEqual(result["covered"], 4)
            self.assertEqual(result["longest_linear_sample_run"], 2)

    def test_policy(self):
        traced = self.sample.replace("fused=0", "fused=0 hazard=0 pipe=0 tib=1 split=0")
        counts = analyze(traced + traced.replace("hazard=0", "hazard=1") + self.sample)
        self.assertEqual([counts[k] for k in ("cb", "policy_cb", "hazard", "pipe", "tib", "split")],
                         [3, 2, 1, 0, 2, 0])
        with self.assertRaises(ValueError):
            analyze(traced.replace("pipe=0", "pipe=2"))

    def test_bounded_batches(self):
        traced = self.sample.replace("fused=0", "fused=0 v=18 hazard=0 pipe=0 tib=1 split=0")
        end = "END state=done peak=85672 largest=64000 pieces=2 submitted=2\n"
        good = traced + end
        bad = traced + end.replace("done", "submit").replace("submitted=2", "submitted=1")
        rows = []
        counts = analyze(good + bad + self.sample, batches=rows)
        self.assertEqual(rows, [(1, "done", 85672, 64000, 2, 2), (2, "submit", 85672, 64000, 2, 1)])
        self.assertEqual([counts[k] for k in ("cb", "retired", "failed_cb", "oversized", "max_piece")],
                         [3, 1, 1, 2, 64000])
        for malformed in (traced, good.replace("64000", "65536"), good.replace("submitted=2", "submitted=1"),
                          good.replace("pieces=2 submitted=2", "pieces=1 submitted=1"), good.replace("64000", "64004")):
            with self.assertRaises(ValueError):
                analyze(malformed)

    def test_surface_labels(self):
        rows = []
        data = self.sample.replace("0.00)\n", "0.00) surf=2 base=17 scan=0 shadow=1\n")
        data = data.replace("128x128:f4:tl0", "1220x2712:f4:tl0:b17")
        analyze(data, surfaces=rows)
        self.assertEqual(rows, [([(2, 17, 0, 1)], [17])])
        with self.assertRaises(ValueError):
            analyze(self.sample, surfaces=[])

    def test_binding_order_and_unknown_bases(self):
        def labeled(rp, target, read):
            return (rp.replace("0.00)\n", f"0.00) surf=1 base={target} scan=0 shadow=0\n")
                    .replace("128x128:f4:tl0", f"1220x2712:f4:tl0:b{read}"))

        display = labeled(render(), 17, 17)
        blur = labeled(self.blur, 20, 17)
        data = (cb(display, blur, labeled(self.blur, 21, 8), labeled(self.blur, 21, 0))
                + cb(blur))
        pair = analyze(cb(display, labeled(render(), 21, 17)), surfaces=[])
        self.assertEqual(pair["matches_prior_display_base"], 1)
        self.assertEqual(analyze(cb(blur.replace(":b17", "")), surfaces=[])["unknown_base"], 1)
        counts = analyze(data, surfaces=[])
        for key in ("matches_prior_display_base", "other_base", "same_target_base",
                    "no_prior_display_base", "unknown_base"):
            self.assertEqual(counts[key], 1, key)

    def test_caps(self):
        result = analyze(cb(render(count=30), "CS kernel\n"))
        self.assertEqual((result["sampled"], result["omitted"], result["compute"]), (24, 6, 1))

    def test_incomplete(self):
        for data in ("", self.sample[:-1], self.sample.split("  D0")[0],
                     self.sample.replace("D0", "D1"), self.sample.replace("ops=2", "ops=3"),
                     self.sample.replace("fused=0", "fused=1"), self.sample + "unknown\n"):
            with self.assertRaises(ValueError):
                analyze(data)


if __name__ == "__main__":
    unittest.main()
