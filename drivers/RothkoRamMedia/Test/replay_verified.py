#!/usr/bin/env python3
"""Exercise the K70U chunk transfer with the independent OpenSSL provider."""
import argparse
from pathlib import Path
import runpy
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
KIT = ROOT / "kits/VerifiedRoot"


def replay(bundle, public, images, zig, sdk, discovery=False):
    if any(p.resolve().is_relative_to(ROOT) for p in (bundle, public, images)):
        raise ValueError("keep inputs outside Git")
    media = runpy.run_path(str(ROOT / "scripts/entry/signed_media.py"))["MEDIA"]
    anchor = runpy.run_path(str(KIT / "tools/manifest.py"))["public_anchor"](public)
    with tempfile.TemporaryDirectory() as t:
        d = Path(t)
        key = d / "anchor.bin"
        key.write_bytes(anchor)
        provider = d / "provider.c"
        provider.write_text('#include "openssl_provider.c"\n'
                            'const struct vr_crypto *host_provider(void) { return &provider; }\n')
        exe = d / "replay.exe"
        common = [zig, "cc", "-I", KIT / "include", "-I", KIT / "tests", "-I", sdk / "include"]
        objects = []
        for source in (provider, KIT / "src/verified_root.c"):
            obj = d / (source.stem + ".o")
            subprocess.run([*common, "-std=c11", "-c", source, "-o", obj], check=True)
            objects.append(obj)
        fixture = ROOT / "experiments/f27-f34/f34-final"
        if not discovery:
            (d / "MediaProbe.h").write_bytes((HERE.parent / "MediaProbe.h").read_bytes())
            (d / "VerifiedPair.h").write_bytes((HERE.parent / "VerifiedPair.h").read_bytes())
            log = (fixture / "LabLog.h").read_text().replace("K70U-F34:", "K70U-F38:")
            (d / "LabLog.h").write_text(log)
        if discovery:
            for name in ("PolicyWindow.h", "VerifiedPair.h"):
                (d / name).write_bytes((HERE.parent / name).read_bytes())
            engine = fixture / "RothkoUfsEngine.h"
            (d / engine.name).write_bytes(engine.read_bytes())
            log = (fixture / "LabLog.h").read_text().replace("K70U-F34:", "K70U-F36:")
            (d / "LabLog.h").write_text(log)
        source = HERE / ("policy-window.cpp" if discovery else "verified-pair.cpp")
        subprocess.run([*common, "-I", d, "-std=c++17", source, *objects,
                        sdk / "lib/libcrypto.dll.a", "-o", exe], check=True)
        inputs = [] if discovery else [images / m[1] for m in media]
        subprocess.run([exe, bundle, key, *inputs], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("bundle", "public", "images", "zig", "sdk"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--discovery", action="store_true")
    replay(**vars(parser.parse_args()))
