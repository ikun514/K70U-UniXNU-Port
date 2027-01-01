# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check 24B156 publication, view and LaunchServices boot-argument combinations."""
from types import SimpleNamespace
import unittest

from uuid import UUID
from fileset_volume import app_arguments, check_data_kernel

LEGACY = b"K70U-VAR-1/17409/2048/24B156\0"
LARGE = b"K70U-VAR-2/16384/4096/24B156\0"
DEDICATED = b"K70U-VAR-3/unixnu_data/512/262144/24B156\0"
BOTH = b"rothko-full-view\0"
MARKERS = (b"rothko-view\0APPVIEW\0APPLIVE\0rothko-ls\0APPLS\0rothko-apps\0APPSEED\0APPFILES\0APPSTEP\0"
           b"/private/var/db/.rothko-24B156-ls-v1\0/private/var/db/.rothko-24B156-ls-v2\0"
           b"rothko-ca-sync\0CASYNC\0CA_DISABLE_ASYNCHRONOUS=1\0K70U-F44:RESIDE\0")


def args(layout, *modes, markers=MARKERS, **changes):
    options = dict(lab_full_apps=False, lab_app_view=False, lab_ca_sync=False, lab_ls_rebuild=False,
                   lab_ls_v2=False, lab_staged_apps=False, lab_app_migration=False,
                   lab_dram_12g=True, lab_ssh=True, window_mib=7744, ram_var=True)
    for mode in modes:
        options["lab_" + mode] = True
    options.update(changes)
    return app_arguments(SimpleNamespace(**options), markers + layout, "F44", 8).split()


class ProfileTests(unittest.TestCase):
    def test_kernel_data_identity(self):
        reader = b"rothko-var\0RAMDIR2\0"
        volume = UUID("11d026ae-d2ce-41fb-bdc3-61ad7a156e55").bytes
        container = UUID("7ad6bd15-57cf-4a67-8800-8386fe888123").bytes
        mirror = b"K70U-F44:VDMIR!\n"
        v3 = DEDICATED + reader + container + mirror
        check_data_kernel("F44", reader + LARGE + volume)
        check_data_kernel("F44", v3)
        for bad in (v3 + LARGE, v3 + LEGACY, v3.replace(container, volume),
                    v3.replace(mirror, b""), v3.replace(reader, b""), LARGE + reader,
                    reader + b"K70U-VAR-3/foreign" + volume):
            with self.assertRaises(ValueError):
                check_data_kernel("F44", bad)
        with self.assertRaises(ValueError):
            check_data_kernel("F43", v3)

    def test_existing_kernels(self):
        self.assertEqual(args(LARGE, "ca_sync", "full_apps"), ["rothko-ca-sync=1", "rothko-apps=2"])
        self.assertEqual(args(LARGE, "ca_sync", "app_view", "ls_rebuild"),
                         ["rothko-ca-sync=1", "rothko-view=1", "rothko-ls=1"])
        self.assertEqual(args(LEGACY, "app_view", "ls_v2"), ["rothko-view=1", "rothko-ls=2"])
        self.assertEqual(args(LEGACY, "staged_apps"), ["rothko-apps=1"])
        for bad in ("APPLIVE", "APPLS", "ls-v1", "CASYNC"):
            with self.assertRaises(ValueError):
                args(LARGE, "ca_sync", "app_view", "ls_rebuild", markers=MARKERS.replace(bad.encode(), b""))

    def test_publication_and_view(self):
        for layout in (LARGE + BOTH, DEDICATED + BOTH):
            self.assertEqual(args(layout, "ca_sync", "full_apps", "app_view"),
                             ["rothko-ca-sync=1", "rothko-view=1", "rothko-full-view=2"])
            self.assertEqual(args(layout, "full_apps"), ["rothko-apps=2"])
            self.assertEqual(args(layout, "app_view"), ["rothko-view=1"])
            for flag in ("ls_rebuild", "ls_v2", "staged_apps", "app_migration"):
                with self.assertRaises(ValueError):
                    args(layout, "app_view", "full_apps", flag)
        for layout in (LARGE, DEDICATED, DEDICATED + BOTH + LARGE, LEGACY + BOTH, BOTH):
            with self.assertRaises(ValueError):
                args(layout, "app_view", "full_apps")
        for flag in ("lab_ssh", "lab_dram_12g", "ram_var", "window_mib"):
            with self.assertRaises(ValueError):
                args(LARGE + BOTH, "app_view", "full_apps", **{flag: False})

    def test_dedicated_refresh(self):
        layout = DEDICATED + BOTH + b"/private/var/db/.rothko-24B156-ls-last\0"
        modes = ("ca_sync", "app_view", "ls_refresh")
        self.assertEqual(args(layout, *modes), ["rothko-ca-sync=1", "rothko-view=1", "rothko-ls=3"])
        for bad in (DEDICATED + BOTH, layout.replace(DEDICATED, LARGE), layout.replace(BOTH, b"")):
            with self.assertRaises(ValueError):
                args(bad, *modes)
        for conflict in ("full_apps", "ls_v2", "ls_rebuild", "app_migration", "staged_apps"):
            with self.assertRaises(ValueError):
                args(layout, *modes, conflict)
        for key in ("lab_ssh", "lab_ca_sync", "lab_app_view"):
            with self.assertRaises(ValueError):
                args(layout, *modes, **{key: False})
        with self.assertRaises(ValueError):
            args(layout, *modes, markers=MARKERS.replace(b"ls-v2", b"other"))

    def test_no_accidental_rebuild(self):
        for layout, modes in ((DEDICATED + BOTH, []), (DEDICATED, ["full_apps"]),
                              (LARGE, ["ls_rebuild"]), (LARGE, ["full_apps", "ls_v2"]),
                              (LARGE, ["app_view", "ls_rebuild", "ls_v2"])):
            with self.assertRaises(ValueError):
                args(layout, *modes)


if __name__ == "__main__":
    unittest.main()
