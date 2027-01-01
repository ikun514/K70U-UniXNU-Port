# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build a private, opt-in UniXNU owner addon for the lab's USB interface."""
import argparse
import base64
from hashlib import sha256
from pathlib import Path
import plistlib
import socket
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
CACHE_SHA256 = "9a9e20cdec169c208f323b705e4af8487199de924f158ce5dba6530de7494328"
LABEL = "org.unixnu.rothko.dropbear"
BASE = "/private/var/ngpu"
STATE = "/private/var/db/rothko-ssh/keys"
PAGE = 4096


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def public_key(data):
    fields = data.split()
    check(len(data.splitlines()) == 1 and len(fields) >= 2 and fields[0] == b"ssh-ed25519",
          "supply the lab client Ed25519 public key only")
    key = base64.b64decode(fields[1], validate=True)
    check(len(key) == 51 and key[:19] == struct.pack(">I11sI", 11, fields[0], 32),
          "invalid public key")
    return b"ssh-ed25519 " + base64.b64encode(key) + b"\n"


def plist(obj):
    return plistlib.dumps(obj, fmt=plistlib.FMT_BINARY, sort_keys=False)


def service():
    sys.path.insert(0, str(ROOT / "scripts/entry"))
    from usb_debug import PEER
    key = "/System/Library/LaunchDaemons/" + LABEL + ".plist"
    exe = "/usr/libexec/dropbear"
    job = dict(Label=LABEL, Program=exe, UserName="mobile", GroupName="mobile",
               ProgramArguments=[exe, "-F", "-w", "-R", "-p", socket.inet_ntoa(PEER) + ":2222",
                                 "-D", BASE + "/auth", "-P", STATE + "/dropbear.pid"],
               StandardErrorPath=STATE + "/server.log", RunAtLoad=True,
               KeepAlive=True, ThrottleInterval=10)
    return key, job


def jobs(original):
    check(sha256(original).hexdigest() == CACHE_SHA256, "expected unmodified V54AP 24B156 job cache")
    key, job = service()
    obj = plistlib.loads(original)
    entries = obj["LaunchDaemons"]
    check(len(entries) == 733 and key not in entries and
          all(v.get("Label") != LABEL for v in entries.values()), "unexpected job set")
    entries[key] = job
    output = plist(obj)
    check_copy = plistlib.loads(output)
    check(check_copy["LaunchDaemons"].pop(key) == job and check_copy == plistlib.loads(original),
          "job merge changed OS jobs or other metadata")
    return plist(job), output


def sign_cache(data):
    # Ad-hoc data signature for this owner's new job cache only. Apple's dyld
    # common/CodeSigningTypes.h, CS_CodeDirectory v0x20400, no executable range.
    ident = b"org.unixnu.rothko.launchd-cache\0"
    requirements = struct.pack(">III", 0xfade0c01, 12, 0)
    special = sha256(requirements).digest() + bytes(32)
    start = 88 + len(ident) + len(special)
    hashes = b"".join(sha256(data[i:i+PAGE]).digest() for i in range(0, len(data), PAGE))
    directory = (struct.pack(">9I4B", 0xfade0c02, start + len(hashes), 0x20400, 2, start, 88,
                             2, len(hashes)//32, len(data), 32, 2, 0, 12)
                 + bytes(48) + ident + special + hashes)
    cms = struct.pack(">II", 0xfade0b01, 8)
    end = 36 + len(directory)
    return (struct.pack(">9I", 0xfade0cc0, end + len(requirements) + len(cms), 3,
                        0, 36, 2, end, 0x10000, end + len(requirements))
            + directory + requirements + cms)


def verify(data, detached=None, *, compute=False):
    if compute:
        check(detached is None and sha256(data).hexdigest() in COMPUTE_DIGESTS, "expected pinned compute executable")
    if detached is None:
        magic, cpu, subtype, kind, count, span, flags = struct.unpack_from("<7I", data)
        check((magic, cpu, subtype, kind) == (0xfeedfacf, 0x100000c, 0x80000002 if compute else 0, 2) and flags & 0x200000,
              "expected arm64 PIE")
        at, sig = 32, None
        for _ in range(count):
            cmd, size = struct.unpack_from("<II", data, at)
            check(size >= 8 and at + size <= span + 32, "load command extent")
            if cmd == 0x1d:
                pos, length = struct.unpack_from("<II", data, at+8)
                check(sig is None and pos + length == len(data), "signature range")
                sig = data[pos:]
                body = data[:pos]
            at += size
        check(at == span + 32 and sig, "missing code signature")
    else:
        sig, body = detached, data
    magic, size, n = struct.unpack_from(">III", sig)
    check(magic == 0xfade0cc0 and size <= len(sig) and not any(sig[size:]), "signature size")
    blobs = {}
    for i in range(n):
        typ, start = struct.unpack_from(">II", sig, 12 + 8*i)
        length, = struct.unpack_from(">I", sig, start+4)
        check(typ not in blobs and start >= 12+8*n and length >= 8 and start+length <= size,
              "invalid signature slot")
        blobs[typ] = sig[start:start+length]
    if compute:
        check(set(blobs)=={0, 2, 0x10000} and blobs[0x10000]==struct.pack(">II",0xfade0b01,8),
              "expected ad-hoc compute signature without entitlements")
    cd = blobs[0]
    magic, _, version, flags, offset, _, special, pages, limit, width, alg, _, shift = (
        struct.unpack_from(">9I4B", cd))
    check(magic == 0xfade0c02 and version >= 0x20000 and flags & 2 and
          (width, alg, shift) == (32, 2, 12) and limit == len(body) and
          pages == (limit+PAGE-1)//PAGE and offset+pages*32 == len(cd)
          and offset >= 40+special*32, "expected an owner SHA-256/4K CodeDirectory")
    for i in range(-special, pages):
        chunk = body[i*PAGE:(i+1)*PAGE] if i >= 0 else blobs.get(-i)
        expected = sha256(chunk).digest() if chunk is not None else bytes(32)
        check(cd[offset+i*32:offset+(i+1)*32] == expected, f"bad code slot {i}")
    return sha256(cd).hexdigest()[:40]


def contents(server, shell, key, cache):
    job, merged = jobs(cache)
    signature = sign_cache(merged)
    check(b"/private/var/db/rothko-ssh/keys/ed25519\0" in server and
          b"authorized_keys\0" in server, "unexpected server profile")
    return [("bin/dropbear", 0o755, server), ("shbin/sh", 0o755, shell),
            ("auth/authorized_keys", 0o644, public_key(key)),
            ("daemons/" + LABEL + ".plist", 0o644, job),
            ("xpc/launchd.plist", 0o644, merged),
            ("xpc/launchd.plist.sig", 0o644, signature)]


def encode(files):
    def pad(raw):
        return raw + bytes(-len(raw) % 8)
    body = bytearray()
    for path, mode, raw in files:
        name, compressed = path.encode("ascii")+b"\0", zlib.compress(raw, 9)
        body += struct.pack("<IIQQ", len(name), mode, len(raw), len(compressed))
        body += pad(name) + pad(compressed)
    return struct.pack("<8sIIQ", b"NGPUADD2", len(files), 0, 24+len(body)) + body


# Exact 5e0a3d9 standalone client from metal/build_icon.py --program over.
# This optional seventh file is outside every union view and has no job.
OVER_SHA256 = "5e8c2a33a89f83af3eba68084e98f4a60dec32a2ac1d4a59a1d57b21e3cd3b6e"
# Exact M3 standalone Phase-1/live-submit client from metal/mali_csf_smoke.c.
MALI_SMOKE_SHA256 = "8752c51a1ff1574312c42438617660e5b7924645fd1e5b43c2647a45f7173ab3"


# NativeMaliMetal compute probe built from 2dff935 with the 24B156 link stubs.
COMPUTE_SHA256 = "0db3330125fc4f8489d26495e23b0d145c0d09b95390744bbe5a2975cbb17512"


# Same signed owner probe with the explicit NC/WB data-plane comparison.
COMPUTE_CACHE_SHA256 = "d404b1598acde215a57d339a110fad9d9d97ae73bdc5114dc353352887a1bb1b"
# Independent foreground and scoped readback, same ad-hoc arm64e identity.
COMPUTE_LAYER_SHA256 = "f0e1059353fdd429924dab73c01d40580a1185591d288638f76d6868cdadd042"
# Independent v12 vertex, tiler and fragment probe. No additional privileges.
TRIANGLE_SHA256 = "61948e40e6799710e773844eb6aec2731fa0e5aee12f4eaa627286cc8a80fdb2"
# F46em typed open diagnostics and a read-only 24B156 LS query. No entitlements.
APP_STATE_SHA256 = "3265546c91ce50739ab4c380d898f30208a1399792d17575d8bbbb43ab082dd4"
COMPUTE_DIGESTS = (COMPUTE_SHA256, COMPUTE_CACHE_SHA256, COMPUTE_LAYER_SHA256, TRIANGLE_SHA256,
                   APP_STATE_SHA256)


def verify_mali(binary):
    digest = sha256(binary).hexdigest()
    check(digest in (MALI_SMOKE_SHA256, *COMPUTE_DIGESTS), "unexpected Mali client")
    return verify(binary, compute=digest in COMPUTE_DIGESTS)


def add_over(blob, binary):
    validate(blob)
    check(sha256(binary).hexdigest() == OVER_SHA256, "unexpected GPU diagnostic")
    entry = encode([("rothko-over", 0o755, binary)])[24:]
    full = struct.pack("<8sIIQ", b"NGPUADD2", 7, 0, len(blob)+len(entry)) + blob[24:] + entry
    validate(full, with_over=True)
    return full


def add_mali(blob, binary):
    validate(blob)
    verify_mali(binary)
    entry = encode([("bin/rothko-mali-smoke", 0o755, binary)])[24:]
    full = struct.pack("<8sIIQ", b"NGPUADD2", 7, 0, len(blob)+len(entry)) + blob[24:] + entry
    validate(full, with_mali=True)
    return full


def validate(blob, *, with_over=False, with_mali=False):
    check(not (with_over and with_mali), "mutually exclusive seventh owner file")
    count = 7 if (with_over or with_mali) else 6
    check(24 <= len(blob) <= 1 << 20 and
          struct.unpack_from("<8sIIQ", blob) == (b"NGPUADD2", count, 0, len(blob)), "addon header")
    files, cursor = [], 24
    for _ in range(count):
        n, mode, size, packed = struct.unpack_from("<IIQQ", blob, cursor)
        cursor += 24
        check(1 < n <= 160 and blob[cursor+n-1] == 0 and 0 < size <= 4 << 20, "addon entry")
        path = blob[cursor:cursor+n-1].decode("ascii")
        cursor += (n+7) & ~7
        stream = zlib.decompressobj()
        raw = stream.decompress(blob[cursor:cursor+packed], size+1)
        check(len(raw) == size and stream.eof and not stream.unused_data, "short addon file")
        files.append((path, mode, raw))
        cursor += (packed+7) & ~7
    extra = []
    if with_over:
        path, mode, binary = files.pop()
        check((path, mode) == ("rothko-over", 0o755) and sha256(binary).hexdigest() == OVER_SHA256,
              "unexpected GPU diagnostic")
        extra.append(verify(binary))
    elif with_mali:
        path, mode, binary = files.pop()
        check((path, mode) == ("bin/rothko-mali-smoke", 0o755), "unexpected Mali smoke path")
        extra.append(verify_mali(binary))
    server, shell, key, job, cache, sig = [f[2] for f in files]
    check(cursor == len(blob) and public_key(key) == key, "addon layout")
    paths = ["bin/dropbear", "shbin/sh", "auth/authorized_keys", "daemons/"+LABEL+".plist",
             "xpc/launchd.plist", "xpc/launchd.plist.sig"]
    check([(p, m) for p, m, _ in files] == [(p, 0o755 if i < 2 else 0o644)
                                            for i, p in enumerate(paths)], "unexpected addon paths")
    key_name, expected = service()
    restored = plistlib.loads(cache)
    check(restored["LaunchDaemons"].pop(key_name) == plistlib.loads(job) == expected, "job mismatch")
    normalized = plistlib.dumps(restored, fmt=plistlib.FMT_BINARY, sort_keys=True)
    check(sha256(normalized).hexdigest() ==
          "4612645c301ebcd2ea013f9306e024a446bdbc76237d14e20252f835ff0802c7", "OS job set changed")
    return [verify(server), verify(shell), verify(cache, sig)] + extra


def extend_trust(core, original, blob, *, with_over=False, with_mali=False):
    hashes = validate(blob, with_over=with_over, with_mali=with_mali)
    with tempfile.TemporaryDirectory() as folder:
        source, out = Path(folder)/"apple", Path(folder)/"lab"
        source.write_bytes(original)
        subprocess.run([sys.executable, core / "scripts/trust-append-module.py",
                        source, out, *hashes], check=True)
        merged = out.read_bytes()
    count, a, b, c, d = struct.unpack_from("<5I", merged)
    check(count == 4 and struct.unpack_from("<4I", original) == (3, a-4, b-4, c-4)
          and merged[a:d] == original[16:] and len(merged)-d == 24+len(hashes)*24,
          "expected three original modules and one owner module")
    return merged


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for opt in ("server", "shell", "public-key", "cache", "output"):
        parser.add_argument("--"+opt, type=Path, required=True)
    extra = parser.add_mutually_exclusive_group()
    extra.add_argument("--over-client", type=Path, help="include the pinned mobile GPU diagnostic")
    extra.add_argument("--mali-client", type=Path, help="include the pinned M3 RothkoMaliCsf smoke client")
    args = parser.parse_args()
    check(not args.output.resolve().is_relative_to(ROOT), "keep owner files outside the checkout")
    files = contents(args.server.read_bytes(), args.shell.read_bytes(), args.public_key.read_bytes(),
                     args.cache.read_bytes())
    blob = encode(files)
    if args.over_client:
        blob = add_over(blob, args.over_client.read_bytes())
    elif args.mali_client:
        blob = add_mali(blob, args.mali_client.read_bytes())
    validate(blob, with_over=bool(args.over_client), with_mali=bool(args.mali_client))
    with args.output.open("xb") as output:
        output.write(blob)
    has_extra = bool(args.over_client or args.mali_client)
    print(f"{len(files)+int(has_extra)} owner files, {len(blob)} compressed bytes, 733 preserved jobs, 1 mobile job")
