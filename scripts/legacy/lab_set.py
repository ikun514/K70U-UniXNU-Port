#!/usr/bin/env python3
"""Assemble a signed, RAM-only K70U experiment using AOSP avbtool 1.3.0.

Input on stdin is the reference B partition manifest. No device access.
No key enrollment, slot operations, persistent mounts or LK components.
"""
import argparse
from collections import Counter
import importlib.util
from pathlib import Path
import secrets
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "entry"))
from boot_layout import PAGE, boot_key, covered, inspect, metadata, require
from lab_ramdisk import ramdisk, init_body
from lab_sign import SOURCE, build


def descriptors(avb, blob):
    h = avb.AvbVBMetaHeader(blob[:256])
    require(h.flags == 0 and h.rollback_index == 0 and h.rollback_index_location == 0
            and h.required_libavb_version_minor == 0, "different reference policy")
    start = 256 + h.authentication_data_block_size + h.descriptors_offset
    return avb.parse_descriptors(blob[start:start+h.descriptors_size])


def unchanged(avb, blob, lab=False):
    metadata(blob)
    keep = []
    chains, parts, trees = {}, {}, []
    for d in descriptors(avb, blob):
        require(not getattr(d, "flags", 0), "unexpected partition flags")
        if isinstance(d, avb.AvbChainPartitionDescriptor):
            require(d.partition_name not in chains, "duplicate chain")
            chains[d.partition_name] = d.rollback_index_location
            if d.partition_name == "boot":
                continue
        elif isinstance(d, avb.AvbHashDescriptor):
            require(d.partition_name not in parts, "duplicate boot component")
            parts[d.partition_name] = d.image_size
            if d.partition_name == "init_boot":
                continue
        elif isinstance(d, avb.AvbHashtreeDescriptor):
            trees.append(d.partition_name)
        elif isinstance(d, avb.AvbPropertyDescriptor):
            if lab and d.key == "org.unixnu.rothko.init":
                continue
            if d.key.startswith("com.android.build.init_boot."):
                continue
        else:
            raise ValueError("unknown descriptor")
        keep.append(d)
    require(chains == {"boot": 3, "vbmeta_system": 2, "vbmeta_vendor": 4}, "chains")
    require(parts == {"dtbo": 117008, "init_boot": 8192 if lab else 2797568,
                      "pvmfw": 806912, "vendor_boot": 56143872}, "reference sizes")
    require(sorted(trees) == ["mi_ext", "mi_product", "odm", "odm_dlkm", "product",
                              "system_dlkm", "system_ext", "vendor_dlkm"], "logical set")
    return keep


def assemble(body, init, keys, avbtool, out, reference, reuse_b17208=False):
    require(not out.resolve().is_relative_to(SOURCE)
            and not out.resolve().is_relative_to(keys.resolve()), "choose external output")
    spec = importlib.util.spec_from_file_location("avbtool", avbtool.resolve())
    avb = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(avb)
    common = unchanged(avb, reference, reuse_b17208)
    expected = [bytes(d.encode()) for d in common]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp) / "lab"
        if reuse_b17208:
            work.mkdir()
            boot = body.read_bytes()
            require(boot[44:68] == b"k70u.xnu=b17208:pending!" and
                    inspect(boot, reference) == (32018432, 32034816, 1408), "installed B carrier")
        else:
            build(body, keys, avbtool, work)
            boot = (work / "boot.lab.bin").read_bytes()
        token = boot[44:68]
        tag = token[9:15].decode("ascii")
        archive = ramdisk(init.read_bytes(), token)
        plain = init_body(archive)
        image = work / "init_boot.img"
        image.write_bytes(plain)
        key = str((keys / "root.pem").resolve())
        subprocess.run([sys.executable, avbtool, "add_hash_footer", "--image", image,
                        "--partition_size", str(8 << 20), "--partition_name", "init_boot",
                        "--algorithm", "SHA256_RSA4096", "--key", key,
                        "--hash_algorithm", "sha256", "--salt", secrets.token_hex(32),
                        "--prop", "org.unixnu.rothko.init:" + tag], check=True)
        signed = image.read_bytes()
        f = struct.unpack_from(">4sIIQQQ", signed, len(signed)-64)
        require(len(signed) == 8 << 20 and signed.startswith(plain)
                and f[:5] == (b"AVBf", 1, 0, len(plain), len(plain)), "init footer")
        init_meta = signed[f[4]:f[4]+f[5]]
        root, entries, used = metadata(init_meta)
        require(used == f[5] and covered(entries, b"init_boot") == [len(plain)], "init coverage")
        if reuse_b17208:
            require(root == metadata(reference)[0], "lab root changed")
            chains = [d for d in descriptors(avb, reference)
                      if isinstance(d, avb.AvbChainPartitionDescriptor) and d.partition_name == "boot"]
            require(len(chains) == 1, "preserve B boot chain")
        else:
            boot_parent = (work / "boot-parent.lab.bin").read_bytes()
            require(metadata(boot_parent)[0] == root and root != metadata(reference)[0],
                    "expected independent signing identities")
            require(boot_key(boot_parent) != boot_key(reference), "use a separate boot key")
            chains = descriptors(avb, boot_parent)
        # Preserve every unrelated partition descriptor, including all eight
        # hashtrees. Rebuild with the new lab boot and init_boot descriptors.
        items = common + chains + descriptors(avb, init_meta)
        expected += [bytes(d.encode()) for d in items[len(common):]]
        parent = avb.Avb()._generate_vbmeta_blob(
            algorithm_name="SHA256_RSA4096", key_path=key, public_key_metadata_path=None,
            descriptors=items, chain_partitions_use_ab=None, chain_partitions_do_not_use_ab=None,
            rollback_index=0, flags=0, rollback_index_location=0, props=None, props_from_file=None,
            kernel_cmdlines=None, setup_rootfs_from_kernel=None, ht_desc_to_setup=None,
            include_descriptors_from_image=None, signing_helper=None, signing_helper_with_files=None,
            release_string=None, append_to_release_string=None, required_libavb_version_minor=0)
        pub, entries, used = metadata(parent)
        require(pub == root and used == len(parent) and used <= 8 << 20, "lab parent")
        require(Counter(expected) == Counter(bytes(d.encode()) for d in descriptors(avb, parent)),
                "output descriptor set changed")
        require(covered(entries, b"init_boot") == [len(plain)], "parent coverage")
        inspect(boot, parent)
        out.mkdir(parents=True, exist_ok=False)
        for name, data in (("boot", boot), ("init_boot", signed), ("vbmeta", parent)):
            if reuse_b17208 and name == "boot":
                continue
            (out / (name + ".img")).write_bytes(data)
            print(name, len(data))
        print(f"{tag}, {len(common)} retained descriptors. Layout only. No trust decision.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--reuse-b17208", action="store_true",
                     help="use installed b17208 boot and b17201 lab parent, emit init_boot/vbmeta only")
    for name in ("body", "init", "keys", "avbtool", "out"):
        cli.add_argument(name, type=Path)
    args = cli.parse_args()
    assemble(**vars(args), reference=sys.stdin.buffer.read(65536))
