#!/usr/bin/env python3
"""Download a closed Linux build artifact to Windows over WLAN using OpenSSH."""
import argparse
import concurrent.futures
import ipaddress
import os
from pathlib import Path
import re
import shlex
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time


def wlan_pipe(ip, index):
    # Windows IP_UNICAST_IF expects an IPv4 interface index in network byte order.
    import msvcrt
    for fd in (0, 1):
        msvcrt.setmode(fd, os.O_BINARY)
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.setsockopt(socket.IPPROTO_IP, 31, struct.pack("!I", index))
        sock.settimeout(15)
        sock.connect((str(ip), 22))
        sock.settimeout(None)

        def send():
            try:
                while data := os.read(0, 65536):
                    sock.sendall(data)
                sock.shutdown(socket.SHUT_WR)
            except OSError:
                return

        threading.Thread(target=send, daemon=True).start()
        while data := sock.recv(262144):
            pending = memoryview(data)
            while pending:
                pending = pending[os.write(1, pending):]


def extents(size, jobs):
    n = min(size, jobs)
    for i in range(n):
        start = size * i // n
        yield start, size * (i + 1) // n - start


def download(ssh, remote, dest, jobs):
    if dest.exists():
        raise FileExistsError(dest)
    source = shlex.quote(remote)
    stat = f"stat -Lc '%s %i %y' -- {source}"

    def metadata():
        return subprocess.check_output([*ssh, stat], timeout=60).strip()

    before = metadata()
    size = int(before.split()[0])
    if size <= 0:
        raise ValueError("empty artifact")
    start_time = time.monotonic()
    print(f"{size:,} bytes over {min(size, jobs)} streams", flush=True)
    # Each process writes at its final offset. No second full-size merge copy.
    with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False, suffix=".part") as f:
        partial = Path(f.name)

    def fetch(start, length):
        cmd = (f"dd if={source} iflag=skip_bytes,count_bytes bs=1M "
               f"skip={start} count={length} status=none")
        with partial.open("r+b", buffering=0) as out:
            out.seek(start)
            with subprocess.Popen([*ssh, cmd], stdout=subprocess.PIPE) as proc:
                try:
                    remaining = length
                    while remaining:
                        data = proc.stdout.read(min(1048576, remaining))
                        if not data or out.write(data) != len(data):
                            raise IOError(f"short range at {start + length - remaining}")
                        remaining -= len(data)
                    if proc.stdout.read(1) or proc.wait() != 0:
                        raise IOError(f"bad range starting at {start}")
                except BaseException:
                    proc.kill()
                    raise
        print(f"received [{start}, {start+length})", flush=True)

    try:
        with partial.open("r+b") as f:
            f.truncate(size)
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            tasks = [pool.submit(fetch, a, b) for a, b in extents(size, jobs)]
            for task in concurrent.futures.as_completed(tasks):
                task.result()
        if partial.stat().st_size != size or before != metadata():
            raise IOError("size mismatch or source changed during download")
        elapsed = time.monotonic() - start_time
        partial.rename(dest)  # Windows refuses to replace an existing file.
        print(f"saved {dest} at {size / 1048576 / elapsed:.2f} MiB/s")
    finally:
        partial.unlink(missing_ok=True)


def main():
    if sys.platform != "win32":
        raise SystemExit("Windows host required")
    if sys.argv[1:2] == ["--pipe"]:
        return wlan_pipe(ipaddress.IPv4Address(sys.argv[2]), int(sys.argv[3]))
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("ip", type=ipaddress.IPv4Address)
    p.add_argument("user")
    p.add_argument("remote")
    p.add_argument("dest", type=Path)
    p.add_argument("--key", required=True, type=Path)
    p.add_argument("--known-hosts", required=True, type=Path)
    p.add_argument("--jobs", type=int, choices=range(1, 17), default=8)
    p.add_argument("--interface", default="WLAN")
    args = p.parse_args()
    if not args.ip.is_global or args.ip.is_multicast or not re.fullmatch(r"[a-z_][a-z0-9_-]*", args.user):
        p.error("expected a public IPv4 address and Linux user")
    if not args.remote.startswith("/") or any(c in args.remote for c in "\r\n\0"):
        p.error("use an absolute remote file path")
    query = """$ErrorActionPreference='Stop'
$a = @(Get-NetAdapter -Physical | Where-Object {
  $_.Name -eq $env:ROM_INTERFACE -and $_.Status -eq 'Up' -and $_.MediaType -eq 'Native 802.11'
})
if ($a.Count -ne 1) {throw 'Expected one active WLAN adapter'}
Get-NetRoute -InterfaceIndex $a[0].ifIndex -AddressFamily IPv4 -DestinationPrefix '0.0.0.0/0' | Out-Null
$a[0].ifIndex"""
    index = int(subprocess.check_output(["powershell.exe", "-NoProfile", "-NonInteractive",
                "-Command", query], env=dict(os.environ, ROM_INTERFACE=args.interface)))
    print(f"{args.ip}:22 via {args.interface} (ifIndex {index})", flush=True)
    helper = subprocess.list2cmdline([sys.executable, str(Path(__file__).resolve()),
                                      "--pipe", str(args.ip), str(index)])
    ssh = ["ssh.exe", "-F", "none", "-T", "-n", "-i", str(args.key.resolve(strict=True)),
           "-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes", "-o", "Compression=no",
           "-o", "ConnectTimeout=20", "-o", "ServerAliveInterval=15",
           "-o", "ServerAliveCountMax=3", "-o", "StrictHostKeyChecking=yes",
           "-o", f'UserKnownHostsFile="{args.known_hosts.resolve(strict=True).as_posix()}"',
           "-o", "ProxyCommand=" + helper, f"{args.user}@{args.ip}"]
    download(ssh, args.remote, args.dest, args.jobs)


if __name__ == "__main__":
    main()
