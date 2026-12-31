# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Create private linker text stubs for the 24B156 Mali bundle from local dyld caches."""
import argparse
from pathlib import Path
import struct

MAIN = "dyld_shared_cache_arm64e"
UUID = bytes.fromhex("78b55cff20f43a3981afb6530b7e9789")
FRAMEWORKS = ("CoreFoundation", "Foundation", "Metal", "IOSurface", "IOKit")
LIBS = {"System": "libSystem.B", "objc": "libobjc.A", "c++": "libc++.1", "z": "libz.1"}


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def pair(data, at):
    return struct.unpack_from("<II", data, at)


def string(data, at):
    require(0 <= at < len(data), "string outside record")
    return data[at:data.index(0,at)].decode("ascii")


class Cache:
    # Offsets for dyld_cache_header from Apple's dyld_cache_format.h.
    def __init__(self, folder):
        main = (folder/MAIN).read_bytes()
        require(main[:16]==b"dyld_v1  arm64e\0" and main[88:104]==UUID, "wrong main cache")
        off, count = pair(main, 0x188)
        require(count==81 and off+56*count <= len(main), "invalid subcache list")
        self.maps = []
        for i in range(off,off+count*56,56):
            suffix = string(main[i:i+56],24)
            require(suffix.startswith(".") and not set(suffix)-set(".0123456789abcdefghijklmnopqrstuvwxyz"),
                    "bad subcache suffix")
            path = folder/(MAIN+suffix)
            with path.open("rb") as f:
                head = f.read(16384)
            require(head[:16]==main[:16] and head[88:104]==main[i:i+16], f"wrong cache {suffix}")
            start,n = pair(head,16)
            require(start+32*n<=len(head), "truncated mapping list")
            for j in range(start,start+32*n,32):
                addr, size, pos = struct.unpack_from("<QQQ",head,j)
                require(pos+size<=path.stat().st_size, "truncated mapped file")
                self.maps.append((addr,addr+size,pos,path))
        self.images = {}
        off,count = pair(main,0x1c0)
        require(count==4770 and off+count*32<=len(main), "invalid image list")
        for i in range(off,off+count*32,32):
            addr,_,_,at,_ = struct.unpack_from("<QQQII",main,i)
            self.images[string(main,at)] = addr

    def read(self, address, size):
        for lo,hi,pos,path in self.maps:
            if lo<=address and address+size<=hi:
                with path.open("rb") as f:
                    f.seek(pos+address-lo)
                    data = f.read(size)
                require(len(data)==size,"short cache read")
                return data
        raise ValueError("unmapped cache range")

    def image(self, path):
        addr = self.images[path]
        head = self.read(addr,32)
        require(struct.unpack_from("<4I",head)==(0xfeedfacf,0x100000c,0x80000002,6),
                "not an arm64e dylib")
        count, size = pair(head,16)
        require(count*8<=size<=1<<20, "bad command size")
        data = self.read(addr+32,size)
        at = 0
        link = trie = identity = None
        deps = []
        for _ in range(count):
            kind,n = pair(data,at)
            require(n>=8 and n%8==0 and n<=size-at, "bad load command")
            cmd = data[at:at+n]
            at += n
            if kind==0x19 and cmd[8:24].rstrip(b"\0")==b"__LINKEDIT":
                link = struct.unpack_from("<QQQQ",cmd,24)
            elif kind in (0x80000033,0x80000022):
                trie = pair(cmd,8 if kind==0x80000033 else 40)
            elif kind in (0xd,0x8000001f):
                name = string(cmd,pair(cmd,8)[0])
                if kind==0xd:
                    identity = name
                else:
                    deps.append(name)
        require(at==size and identity==path and link and trie, f"incomplete dylib {path}")
        vm,span,fo,length = link
        offset, length_trie = trie
        if not length_trie:
            return {},deps
        require(fo<=offset and offset-fo+length_trie<=min(span,length), "trie outside LINKEDIT")
        return symbols(self.read(vm+offset-fo,length_trie)),deps


def symbols(data):
    def leb(at):
        result = 0
        for shift in range(0,64,7):
            require(at<len(data),"truncated ULEB")
            b = data[at]
            at += 1
            require(shift!=63 or b<=1,"ULEB overflow")
            result |= (b&127)<<shift
            if b<128:
                return result,at
        raise ValueError("bad ULEB")

    out,seen = {},set()
    todo = [(0,"")]
    while todo:
        at,name = todo.pop()
        require(at not in seen and len(name)<=8192,"cyclic or oversized export")
        seen.add(at)
        size,at = leb(at)
        end = at+size
        require(end<len(data),"truncated trie node")
        if size:
            flags,next_at = leb(at)
            require(name and name not in out and next_at<=end and name.isprintable(),
                    "invalid export")
            out[name] = flags
        count = data[end]
        at = end+1
        for _ in range(count):
            edge = string(data,at)
            require(edge,"empty trie edge")
            child,at = leb(at+len(edge)+1)
            todo.append((child,name+edge))
    return out


def libraries():
    fw = "/System/Library/Frameworks/"
    for name in FRAMEWORKS:
        version = "Versions/A/" if name=="IOKit" else ""
        rel = f"{name}.framework/"
        yield fw+rel+version+name, Path(fw[1:]+rel+name+".tbd")
    for short, lib in LIBS.items():
        yield "/usr/lib/"+lib+".dylib",Path("usr/lib/lib"+short+".tbd")


def combined(cache, root):
    todo,seen = [root],set()
    result = {}
    while todo:
        image = todo.pop()
        if image not in seen:
            seen.add(image)
            symbols_here,deps = cache.image(image)
            for sym,flags in symbols_here.items():
                result.setdefault(sym,flags)
            todo.extend(deps)
    return result


def render(path, exports):
    # TAPI v4. Keep raw ObjC class and metaclass symbols separate. Do not
    # turn absolute constants into regular symbols or synthesize exports.
    fields = {"symbols": [], "weak-symbols": [], "thread-local-symbols": []}
    for name,flags in sorted(exports.items()):
        kind = flags & 3
        if kind == 2:
            continue
        require(kind in (0,1), "unknown export kind")
        key = "thread-local-symbols" if kind==1 else "weak-symbols" if flags & 4 else "symbols"
        fields[key].append(name)
    lines = ["--- !tapi-tbd","tbd-version: 4","targets: [ arm64e-ios ]",
             f"install-name: '{path}'","exports:","  - targets: [ arm64e-ios ]"]
    for key, values in fields.items():
        if values:
            lines.append(f"    {key}:")
            lines.extend("      - '"+v.replace("'","''")+"'" for v in values)
    return "\n".join(lines+["...",""])


def generate(cache, out, classic=False):
    require(not out.exists() and not out.resolve().is_relative_to(Path(__file__).resolve().parents[3]),
            "choose a new directory outside the checkout")
    files = {rel:render(name,combined(cache,name)) for name,rel in libraries()}
    if classic:
        kernel = "/usr/lib/system/libsystem_kernel.dylib"
        files[Path("usr/lib/system/libsystem_kernel.tbd")] = render(kernel,combined(cache,kernel))
    for rel,content in files.items():
        file = out/rel
        file.parent.mkdir(parents=True,exist_ok=True)
        with file.open("x",encoding="ascii",newline="\n") as f:
            f.write(content)
        print(rel,content.count("      - "), "exports")


if __name__=="__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cache", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--classic",action="store_true",help="also prepare libSystem's kernel dependency")
    args = parser.parse_args()
    generate(Cache(args.cache),args.out,args.classic)
