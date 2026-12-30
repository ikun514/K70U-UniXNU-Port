# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check K70U physical button routing in the effective Android FDT."""
import argparse
from pathlib import Path
import sys


def child(parent, name):
    node, = (n for n in parent.children if n.name == name)
    if "status" in node.properties and node.strings("status") not in (["ok"], ["okay"]):
        raise ValueError(f"{name} disabled")
    return node


def inventory(tree):
    bus = child(tree, "spmi@1cc04000")
    pmic = child(bus, "pmic@4")
    keys = child(pmic, "mt6363keys")
    if (bus.cells("reg")[:4] != [0, 0x1cc04000, 0, 0x8ff] or
            pmic.cells("reg") != [4, 0] or
            "mediatek,mt6363-keys" not in keys.strings("compatible")):
        raise ValueError("unexpected MT6363 route")
    if (child(keys, "power").cells("linux,keycodes") != [116] or
            child(keys, "home").cells("linux,keycodes") != [114]):
        raise ValueError("unexpected power / volume down assignment")

    up = child(child(tree, "gpio_keys"), "volup-key")
    handle, pin, flags = up.cells("gpios")
    gpio, = (node for node in tree.walk() if node.properties.get("phandle") and
             node.cells("phandle") == [handle])
    if (gpio.cells("reg")[:2] != [0, 0x10005000] or (pin, flags) != (196, 1) or
            up.cells("linux,code") != [115]):
        raise ValueError("unexpected volume up GPIO")
    keypad = child(tree, "kp@1c00e000")
    mapping = keypad.cells("mediatek,hw-init-map")
    if (keypad.cells("reg") != [0, 0x1c00e000, 0, 4096] or
            keypad.cells("mediatek,hw-map-num") != [len(mapping)] or
            [(i, code) for i, code in enumerate(mapping) if code] != [(0, 115)]):
        raise ValueError("unexpected keypad mapping")
    debounce, = up.cells("debounce-interval")
    print("MT6363 SID4 power=116 home=114 (volume down)")
    print(f"volume up=115 GPIO{pin} active-low debounce={debounce} ms and keypad slot 0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("core", type=Path, help="UniXNU checkout")
    args = parser.parse_args()
    sys.path.insert(0, str(args.core / "scripts"))
    from unixnu.devicetree import read_fdt
    inventory(read_fdt(sys.stdin.buffer.read()))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, KeyError) as exc:
        sys.exit(f"keys: {exc}")
