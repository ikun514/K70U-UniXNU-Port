"""Offline identity and configuration checks. No device operations."""

from pathlib import Path
import re
import tomllib

ROOT = Path(__file__).resolve().parents[2]


def require(ok, message):
    if not ok:
        raise ValueError(message)


def load(name):
    with (ROOT / name).open("rb") as file:
        return tomllib.load(file)


def check_inputs():
    board = load("board.toml")["board"]
    record = load("porting.toml")["device"]
    for key in ("name", "soc", "os_profile"):
        require(board[key] == record[key], f"Board / record mismatch: {key}")
    require((board["name"], board["soc"]) == ("rothko", "MT6989"), "Wrong target")
    lock = load("iphone-reference.toml")
    xnu = lock["legacy_xnu"]
    feeds = {item["name"]: item for item in load("feeds.toml")["source"]}
    soc = board["soc_source"]
    require(feeds[soc]["commit"] == lock["source"][soc]["commit"], "SoC pin mismatch")
    cfg = load("board.toml")
    ipsw = cfg["ipsw"]
    profile = "ios-27.2.1-24B156"
    require(board["os_profile"] == profile, "Expected iPhone iOS 27.2.1")
    require((ipsw["product"], ipsw["version"], ipsw["build"], ipsw["device_class"],
             ipsw["chip_id"], ipsw["board_id"]) ==
            ("iPhone18,2", "27.2.1", "24B156", "v54ap", 0x8150, 14), "IPSW mismatch")
    require(ipsw["url"].endswith("/iPhone18,2_27.2.1_24B156_Restore.ipsw"), "IPSW URL")
    require(cfg["adt"]["root"]["string"]["model"] == ipsw["product"], "ADT model")
    product = cfg["adt"]["product"]["string"]
    require(product["artwork-device-idiom"] == "phone" and
            product["app-macho-architecture"] == "arm64e", "Phone ABI mismatch")
    require(cfg["package"]["defconfig"] == {profile: cfg["kernel"]["defconfig"]},
            "Unexpected package profile")
    require((ROOT / "configs" / cfg["kernel"]["defconfig"]).is_file(), "No defconfig")
    require("os:configs/ios.config" in cfg["kernel"]["config_fragments"] and
            "ipad" not in str(cfg).lower(), "Unexpected tablet configuration")
    require("device:" + xnu["series"] not in cfg["kernel"]["patch_series"] and
            "xnu" not in feeds, "Historical XNU source must stay separate")
    require(lock["iphone_reference"]["path"] == f"os-profiles/{profile}/profile.toml",
            "External profile path mismatch")
    require(re.fullmatch("[0-9a-f]{40}", feeds[soc]["commit"]), "Bad SoC revision")
    print(f"OK rothko MT6989 {profile} {ipsw['product']} (candidate only)", flush=True)


def check_profile(profile):
    reference = load(profile.resolve())
    cfg = load("board.toml")
    for key, value in cfg["ipsw"].items():
        require(reference["ipsw"].get(key) == value, f"External IPSW: {key}")
    for section in ("root", "product"):
        for key, value in cfg["adt"][section]["string"].items():
            require(reference["adt"][section]["string"].get(key) == value,
                    f"External ADT: {key}")
    require(reference["os"]["name"] == cfg["board"]["os_profile"] and
            reference["os"]["arch"] == "arm64e" and reference["os"]["xnu_revision"]
            == load("iphone-reference.toml")["iphone_reference"]["xnu_revision"],
            "External OS or kernel revision mismatch")
    print("OK external iPhone identity and source revision")

