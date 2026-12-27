#!/usr/bin/env python3
"""Build an Android userspace check with the upstream DarwinBoot parsers."""
import argparse
from pathlib import Path
import subprocess

PRELUDE = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "WindowSize.h"
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef char CHAR8;
typedef int BOOLEAN, EFI_STATUS;
#define STATIC static
#define CONST const
#define VOID void
#define MAX_UINT64 UINT64_MAX
#define MAX_UINTN SIZE_MAX
#define EFI_SUCCESS 0
#define EFI_UNSUPPORTED 1
#define EFI_LOAD_ERROR 2
#define EFI_ERROR(x) ((x)!=0)
#define EFI_PAGE_MASK 4095
#define TRUE 1
#define FALSE 0
#define SIZE_16KB 0x4000ULL
#define SIZE_2MB 0x200000ULL
#define SIZE_32MB 0x2000000ULL
#define SIZE_256MB 0x10000000ULL
#define DARWIN_INPUT_COUNT 2
#define DARWIN_INPUT_RECORD_SIZE 32
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
#define ALIGN_VALUE(a,b) (((a)+(b)-1)&~((b)-1))
#define ZeroMem(p,n) memset(p,0,n)
#define CompareMem memcmp
#define AsciiStrCmp strcmp
#define ScanMem8(p,n,v) memchr(p,v,n)
static int IsZeroBuffer(const UINT8 *p, size_t n) {
    while(n--) if (*p++) return 0;
    return 1;
}
static UINT32 U32(const void *p) { UINT32 v; memcpy(&v,p,4); return v; }
static UINT64 U64(const void *p) { UINT64 v; memcpy(&v,p,8); return v; }
"""

MAIN = r"""
// With --fileset the third size and last blob describe the original trust caches.
int main(int argc, char **argv) {
    int fileset=argc==2 && !strcmp(argv[1],"--fileset");
    if(argc!=1 && !fileset) return 1;
    UINT32 sizes[3]={0};
    if(fread(sizes, (fileset ? 3 : 2)*sizeof(UINT32), 1, stdin)!=1 ||
       sizes[0]<32 || sizes[0]>KERNEL_LIMIT ||
       !sizes[1] || sizes[1]>0x1000000) return 2;
    UINT8 *image=malloc(sizes[0]), *tree=malloc(sizes[1]);
    if(!image || !tree || fread(image,1,sizes[0],stdin)!=sizes[0] ||
       fread(tree,1,sizes[1],stdin)!=sizes[1]) return 3;
    KERNEL kernel;
    if(fileset && U32(image+12)!=12) return 11;
    if(ParseKernel(image,sizes[0],&kernel)!=EFI_SUCCESS) return 4;
    UINTN at=0, rd=MAX_UINTN, tc=MAX_UINTN, addon=MAX_UINTN, policy=MAX_UINTN;
    UINTN excluded=MAX_UINTN, capacity=0, inputs=MAX_UINTN;
    UINT64 window=0, floor=0;
    BOOLEAN packed=FALSE;
    if(!AdtNode(tree,sizes[1],&at,0,3,&rd,&tc,&addon,&policy,&window,&floor,
                &packed,&excluded,&capacity,&inputs) || at!=sizes[1] ||
       !AdtWindowConsistent(floor,excluded)) return 5;
    if(rd!=MAX_UINTN || (!fileset && tc!=MAX_UINTN) || addon!=MAX_UINTN || policy!=MAX_UINTN ||
       packed || inputs!=MAX_UINTN || excluded!=MAX_UINTN || floor) return 6;
    UINT8 *trust=NULL;
    if(fileset) {
        if(sizes[1]<16 || tc>sizes[1]-16 || !IsZeroBuffer(tree+tc,16) ||
           !sizes[2] || sizes[2]>0x1000000) return 12;
        trust=malloc(sizes[2]);
        if(!trust || fread(trust,1,sizes[2],stdin)!=sizes[2] ||
           !ValidTrustCaches(trust,sizes[2])) return 13;
    }
    if(!window) window=WINDOW_SIZE;
    if(kernel.Base>MAX_UINT64-window) return 7;
    // An offset in a fictitious aligned window, never a physical address.
    UINT64 bias=kernel.Base & (BLOCK_SIZE-1);
    LAYOUT layout;
    PlaceImage(bias,&kernel,sizes[1],0,sizes[2],0,0,&layout);
    if(layout.Used>window-BLOCK_SIZE) return 8;
    UINT8 *span=calloc(1,layout.Used);
    if(!span) return 9;
    for(UINTN i=0;i<kernel.Count;++i) {
        const SEGMENT *s=&kernel.Segments[i];
        UINT64 offset=s->Address-kernel.Base;
        if(offset+s->Size>layout.Args-bias) return 10;
        memcpy(span+offset,image+s->FileOffset,s->FileSize);
    }
    memcpy(span+(layout.Tree-bias),tree,sizes[1]);
    if(fileset) {
        if(layout.TrustCache<bias || sizes[2]>layout.Used ||
           layout.TrustCache-bias>layout.Used-sizes[2]) return 14;
        memcpy(span+layout.TrustCache-bias,trust,sizes[2]);
        printf("trust caches=%u bytes=%u\n",U32(trust),sizes[2]);
        free(trust);
    }
    printf("segments=%zu entry_offset=%#llx entry_word=%#x\n",kernel.Count,
           (unsigned long long)(kernel.Entry-kernel.Base),U32(span+(kernel.Entry-kernel.Base)));
    printf("args=%#llx tree=%#llx used=%#llx window=%#llx bias=%#llx\n",
           (unsigned long long)(layout.Args-bias),(unsigned long long)(layout.Tree-bias),
           (unsigned long long)layout.Used,(unsigned long long)window,(unsigned long long)bias);
    puts("Userspace only. No firmware allocation or kernel execution.");
    free(span); free(tree); free(image);
    return 0;
}
"""


def build(driver, zig, output):
    src = (driver / "DarwinBoot.c").read_text(encoding="utf-8")

    def part(start, stop):
        offset = src.index(start)
        return src[offset:src.index(stop, offset)]

    definitions = part("#define WINDOW_SIZE", "STATIC EFI_HANDLE")
    parsers = part("STATIC\nEFI_STATUS\nParseKernelHeader", "STATIC\nEFI_STATUS\nGetMap (")
    layout = part("STATIC\nVOID\nPlaceImage (", "// The table for free memory outside")
    source = "\n".join((PRELUDE, definitions, parsers, layout, MAIN))
    subprocess.run([zig, "cc", "-target", "aarch64-linux-musl", "-static", "-O2", "-s",
                    "-I", driver, "-x", "c", "-", "-o", output],
                   input=source.encode(), check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path, help="DarwinBootPkg/Driver from the pinned checkout")
    parser.add_argument("output", type=Path)
    parser.add_argument("--zig", default="zig")
    args = parser.parse_args()
    if args.output.exists() or args.output.resolve().is_relative_to(Path(__file__).resolve().parents[1]):
        parser.error("Choose a new output file outside the repository")
    build(args.driver, args.zig, args.output)
