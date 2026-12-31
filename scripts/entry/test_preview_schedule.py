# SPDX-License-Identifier: BSD-2-Clause-Patent
import unittest

from usb_debug import PreviewSchedule


class PreviewTest(unittest.TestCase):
    def test_frame_after_transition(self):
        plan = PreviewSchedule([175, 203], settled=True)
        seen = []
        for frame in (0, 0, 164, 179, 181, 197, 198, 198, 198, 212, 212, 221, 221):
            if plan.due(frame):
                seen.append(frame)
                plan.captured(frame)
        self.assertEqual(seen, [179, 198, 212, 221])

    def test_busy_and_newer_screen(self):
        plan = PreviewSchedule([1, 20, 36], settled=True)
        self.assertTrue(plan.due(1))
        self.assertTrue(plan.due(5))  # prior screen was busy
        plan.captured(40)
        self.assertFalse(plan.due(40))
        self.assertFalse(plan.due(40))
        self.assertFalse(plan.due(45))
        self.assertTrue(plan.due(45))
        self.assertTrue(plan.due(45))  # retry a busy settled capture

    def test_default_capture_limit(self):
        plan = PreviewSchedule([1, 20])
        self.assertTrue(plan.due(24))
        plan.captured(24)
        self.assertFalse(plan.due(25))
        self.assertFalse(plan.due(25))


if __name__ == "__main__":
    unittest.main()
