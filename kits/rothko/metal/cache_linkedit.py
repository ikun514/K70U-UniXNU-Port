# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Recover 24B156's .81 dyld subcache from its local APFS resource fork."""
import argparse
import ctypes as c
from pathlib import Path
import struct
import subprocess
import tempfile

from cache_stubs import MAIN, UUID, pair, require

PART = MAIN+".81.dyldlinkedit"
SIZE = 698630144


def chunks(data, size):
    count = (size+65535)//65536
    require(4*(count+1)<=len(data),"short ZBM table")
    offsets = struct.unpack_from(f"<{count+1}I",data)
    require(offsets[0]==4*(count+1) and offsets[-1]==len(data),"bad fork bounds")
    for i,(lo,hi) in enumerate(zip(offsets,offsets[1:])):
        require(lo<hi<=len(data),"invalid ZBM offset")
        yield data[lo:hi],min(65536,size-65536*i)


def recover(volume, folder, seven, library):
    def attr(name):
        member = "System/Library/Caches/com.apple.dyld/"+PART+":com.apple."+name
        return subprocess.check_output([seven,"e","-so","-tAPFS","-sns",volume,member])

    main = (folder/MAIN).read_bytes()
    require(main[88:104]==UUID,"wrong cache build")
    at,count = pair(main,0x188)
    entry = main[at+80*56:at+81*56]
    require(count==81 and entry[24:].rstrip(b"\0")==b".81.dyldlinkedit","missing .81 entry")
    part = folder/PART
    require(not folder.resolve().is_relative_to(Path(__file__).resolve().parents[3]),
            "use a private cache outside this repository")
    require(not part.exists(),"output already exists")
    require(attr("decmpfs")==struct.pack("<4sIQ",b"fpmc",14,SIZE),"wrong decmpfs metadata")
    lib = c.CDLL(str(library.resolve()))
    decode = getattr(lib,"zbm_decompress",None) or lib.unpack
    decode.argtypes = [c.c_void_p,c.c_size_t,c.c_char_p,c.c_size_t,c.POINTER(c.c_size_t)]
    decode.restype = c.c_int
    buf = c.create_string_buffer(65536)
    got = c.c_size_t()
    with tempfile.NamedTemporaryFile(dir=folder, delete=False) as out:
        tmp = Path(out.name)
    try:
        with tmp.open("wb") as f:
            for block,n in chunks(attr("ResourceFork"),SIZE):
                if block.startswith(b"ZBM\t"):
                    require(decode(buf,n,block,len(block),c.byref(got))==0 and got.value==n,
                            "ZBM decompression failed")
                    payload = buf.raw[:n]
                else:
                    require(block[0]==255 and len(block)==n+1,"bad raw ZBM block")
                    payload = block[1:]
                if not f.tell():
                    require(payload[:16]==main[:16] and payload[88:104]==entry[:16],"wrong .81 UUID")
                f.write(payload)
            require(f.tell()==SIZE,"short .81 payload")
        part.hardlink_to(tmp)
    finally:
        tmp.unlink(missing_ok=True)


if __name__=="__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("volume",type=Path)
    p.add_argument("cache",type=Path)
    p.add_argument("library",type=Path)
    p.add_argument("--seven",default="7z")
    args = p.parse_args()
    recover(args.volume,args.cache,args.seven,args.library)
