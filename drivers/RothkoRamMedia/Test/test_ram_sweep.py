"""Exercise the 0048 worker body with a small, deterministic XNU allocator mock."""
from pathlib import Path
import subprocess
import sys
import tempfile

PATCH = Path(__file__).resolve().parents[3] / "patches/xnu/ios27/0048-lab-ram-sweep.patch"
STUBS = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define DEVELOPMENT 1
#define ROTHKO_24B156 1
#define ROTHKO_BOOT_TRACE 1
#define VM_PAGE_NULL NULL
#define MIN(a,b) ((a)<(b)?(a):(b))
#define FALSE 0
#define KMA_NOPAGEWAIT 1
#define KERN_SUCCESS 0
#define VM_PAGE_GET_PHYS_PAGE(m) ((m)->pn)
#define PAGE_SIZE 4096
#define os_atomic_load(p,o) (*(p))
typedef unsigned ppnum_t;
typedef struct page { struct page *vmp_snext; ppnum_t pn; } *vm_page_t;
static struct page pool[4];
static uint64_t data[4][512], max_mem;
static unsigned mode, taken, freed, fault, vm_page_free_count, seen;
static uint64_t mach_absolute_time(void) { return mode==4 && taken==4 ? 27000000000ULL : 0; }
static void absolutetime_to_nanoseconds(uint64_t t, uint64_t *n) { *n=t; }
static int pmap_valid_page(unsigned pn) { return mode!=9 && pn!=0; }
static uintptr_t phystokv(uint64_t pa) {
    unsigned n=(pa>>12)&3;
    assert(pa<0x1be000000ULL || pa>=0x1c2000000ULL);
    return (uintptr_t)data[mode==6 ? 0 : n];
}
static int vm_page_alloc_list(unsigned count,int flags,vm_page_t *head) {
    assert(flags==KMA_NOPAGEWAIT && count==2 && taken<4);
    if(mode==3 && taken) return 1;
    for(unsigned i=0;i<count;i++) {
        unsigned k=taken++;
        pool[k].pn=(k<2?0x150000:0x300000)+k;
        if(mode==5 && k==0) pool[k].pn=0x1bf000;
        pool[k].vmp_snext=*head;
        *head=&pool[k];
        vm_page_free_count--;
    }
    return 0;
}
static void vm_page_free_list(vm_page_t m,int prepare) {
    assert(!prepare);
    for(;m;m=m->vmp_snext) {
        unsigned bit=1u<<(m-pool);
        assert(!(freed&bit));
        freed|=bit;
        vm_page_free_count++;
    }
}
unsigned rothkoTrace35(const char *tag,unsigned long long a,unsigned long long b,unsigned long long c) {
    if(!strcmp(tag,"RAMEND")) {
        assert(freed==(1u<<taken)-1);
        fault=(unsigned)a;
        seen++;
    }
    if(!mode && !strcmp(tag,"RAMCHECK")) assert(a==4 && b==4 && c==4);
    if(!mode && !strcmp(tag,"RAMBANK")) assert(a==2 && b==2);
    return 1;
}
"""
MAIN = r"""
int main(void) {
    unsigned cases[]={0,1,2,3,4,5,6,9};
    for(unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        mode=cases[i];
        max_mem=(mode==1?6144ULL:7680ULL)<<20;
        vm_page_free_count=mode==2?1:500000;
        taken=freed=seen=0;
        fault=99;
        rothkoRamSweep();
        assert(seen==1 && fault==(mode==9?5:mode));
        if(!mode) for(unsigned k=0;k<4;k++) for(unsigned j=0;j<512;j++) assert(!data[k][j]);
    }
    return 0;
}
"""
if __name__ == "__main__":
    code = "\n".join(line[1:] for line in PATCH.read_text().splitlines()
                     if line.startswith("+") and not line.startswith("+++"))
    sizes = "batch = 1024, target = 5 * 262144"
    assert code.count(sizes) == 1
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / "sweep.c"
        exe = c.with_suffix(".exe")
        c.write_text(STUBS + code.replace(sizes, "batch = 2, target = 4") + MAIN)
        subprocess.run([*sys.argv[1:], "-std=c11", "-Wall", "-Werror", str(c), "-o", str(exe)], check=True)
        subprocess.run([exe], check=True)
    print("RAM sweep success and seven early exits returned all pages")
