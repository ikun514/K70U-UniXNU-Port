# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check coverage of the bounded v12 nmv2 trace. A CB is not a display frame."""
import argparse
from collections import Counter
from pathlib import Path
import re


def analyze(data, *, surfaces=None):
    """Accept only unfused CBs with all advertised ops and draw samples present."""
    if not data.endswith("\n") or not data.startswith("=== CB "):
        raise ValueError("empty or incomplete trace")
    totals = Counter()
    run = 0
    for chunk in data.split("=== CB ")[1:]:
        header, *rows = chunk.splitlines()
        match = re.fullmatch(r"ops=(\d+) fused=0(?: hazard=([01]) pipe=([01]) tib=([01]) split=([01]))? ===", header)
        if not match:
            raise ValueError("unsupported CB header or fused tail")
        cb = Counter(cb=1)
        if match[2] is not None:
            cb["policy_cb"] = 1
            for key, flag in zip(("hazard", "pipe", "tib", "split"), match.groups()[1:], strict=True):
                cb[key] = int(flag)
        targets = set()
        sources = set()
        on_display = False
        target_base = display_base = None
        expected = index = 0
        for line in rows:
            if line.startswith("  D"):
                draw = re.match(r"  D(\d+) fs=(\S+) vs=", line)
                if not draw or index >= expected or int(draw[1]) != index:
                    raise ValueError("missing or unordered draw")
                index += 1
                cb["sampled"] += 1
                if surfaces is not None:
                    for label in re.findall(r" t\d+=1220x2712:f4:tl\d+(?::b(\d+))?\b", line):
                        base = int(label or 0)
                        sources.add(base)
                        if not base or not target_base:
                            cb["unknown_base"] += 1
                        elif base == target_base:
                            cb["same_target_base"] += 1
                        elif not display_base:
                            cb["no_prior_display_base"] += 1
                        elif base == display_base:
                            cb["matches_prior_display_base"] += 1
                        else:
                            cb["other_base"] += 1
                cb["nonlinear"] += sum(int(t) != 0 for t in re.findall(r":tl(\d+)", line))
                if draw[2].startswith("variable_blur"):
                    cb["blur"] += 1
                if draw[2].startswith("glass_background"):
                    cb["glass"] += 1
                    if on_display:
                        cb["display_glass"] += 1
                continue
            if index != expected:
                raise ValueError("incomplete draw samples")
            expected = index = 0
            # Only completed earlier passes in this CB are candidates.
            if on_display:
                display_base = target_base
            on_display = False
            if line.startswith("CS "):
                cb["compute"] += 1
                continue
            rp = re.fullmatch(r"RP (\d+x\d+) fmt=(\d+) ios=([01]) afbc=([01]) ml=[01] "
                              r"load=(?:load|clr|dc) store=[01] disc=[01] draws=(\d+) clear=\([^)]+\)"
                              r"(?: surf=(\d+) base=(\d+) scan=([01]) shadow=([01]))?", line)
            if not rp:
                raise ValueError("unsupported render pass record")
            on_display = rp.groups()[:3] == ("1220x2712", "4", "1")
            if surfaces is not None:
                if rp[6] is None:
                    raise ValueError("surface labels require the 0021 trace")
                target_base = int(rp[7])
                if on_display:
                    targets.add(tuple(map(int, rp.groups()[5:])))
                    cb["display_rp"] += 1
            cb["rp"] += 1
            cb["afbc"] += int(rp[4])
            expected = min(24, int(rp[5]))
            cb["omitted"] += int(rp[5]) - expected
        if index != expected or cb["rp"] + cb["compute"] != int(match[1]):
            raise ValueError("incomplete draw or operation samples")
        # A positive observation applies to the logged subset only. The trace
        # records at most 24 draws per RP and four fragment textures per draw.
        covered = cb["display_glass"] and cb["blur"]
        cb["covered"] = int(bool(covered))
        linear = covered and not cb["afbc"] and not cb["nonlinear"]
        run = run + 1 if linear else 0
        totals["longest_linear_sample_run"] = max(totals["longest_linear_sample_run"], run)
        totals.update(cb)
        if surfaces is not None:
            surfaces.append((sorted(targets), sorted(sources)))
    return totals


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--linear-samples", action="store_true",
                        help="require a covered CB with no observed AFBC RT or non-linear sampled binding")
    parser.add_argument("--surfaces", action="store_true",
                        help="list 0021 target labels and sampled full-size RGhA bases per CB (0 means unknown)")
    args = parser.parse_args()
    surfaces = [] if args.surfaces else None
    try:
        counts = analyze(args.trace.read_text(encoding="utf-8"), surfaces=surfaces)
    except ValueError as exc:
        parser.error(str(exc))
    fields = ("cb rp compute sampled omitted glass blur display_glass afbc nonlinear "
              "covered longest_linear_sample_run").split()
    print(" ".join(f"{k}={counts[k]}" for k in fields))
    if counts["policy_cb"]:
        print(" ".join(f"{k}={counts[k]}" for k in ("policy_cb", "hazard", "pipe", "tib", "split")))
    if surfaces is not None:
        bindings = ("display_rp matches_prior_display_base other_base same_target_base "
                    "no_prior_display_base unknown_base").split()
        print(" ".join(f"{k}={counts[k]}" for k in bindings))
        for i, (targets, sources) in enumerate(surfaces, 1):
            labels = ",".join(f"{sid}/{base}/{scan}/{shadow}" for sid, base, scan, shadow in targets)
            reads = ",".join(map(str, sources))
            print(f"cb={i} surf/base/scan/shadow={labels or '-'} sampled_bases={reads or '-'}")
    if not counts["covered"]:
        parser.error("no CB with both variable blur and full-size RGhA IOSurface glass draws")
    if args.linear_samples and not counts["longest_linear_sample_run"]:
        parser.error("no covered CB with only linear samples")


if __name__ == "__main__":
    main()
