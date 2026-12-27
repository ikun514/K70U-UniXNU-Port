"""F03 to F25 early-boot diagnostics for the local K70U development kernel only."""
from pathlib import Path
import struct
import subprocess
import tempfile

from f02_trace import ENTRY, NATIVE, PAD, branch, validate
from strict_fileset import require

# The first three tail branches replay the displaced operation in assembly.
# The remaining markers precede existing calls, retaining the exact LR.
SITES = (
    (0x3de1294, 0x14000001, "MAPPED"),
    (0x3de1448, 0x8b160280, "MMU-ON"),
    (0x44b462c, 0xaa0003f3, "HIGHVA"),
    (0x44b4bec, 0x97fe45b9, "HEADER"),
    (0x44b4c2c, 0x97f8d8d5, "SIGNIN"),
    (0x44b4c40, 0x97dd3ffd, "KCDONE"),
    (0x44b4c8c, 0x97fe4a4e, "PEINIT"),
    (0x44b4c90, 0x97e4cc05, "PEDONE"),
    (0x44b4d60, 0x97e4bd30, "TOPOIN"),
    (0x44b4dfc, 0x97e46c5a, "CPUSET"),
    (0x44b4e0c, 0x97f09c96, "CLOCKD"),
    (0x44b4e18, 0x97e46daa, "CPUINI"),
    (0x44b4e1c, 0x97dcc478, "CPUDON"),
    (0x44b4f98, 0x97e47fd3, "VMINIT"),
)


VM_SITES = (
    (0x3de1294, 0x14000001, "MAPPED"),
    (0x44b4f98, 0x97e47fd3, "VMINIT"),
    (0x3dd4fcc, 0x97ff6b7d, "VMENTR"),
    (0x3dd5044, 0x97ffa50f, "VMPHYS"),
    (0x3dd5220, 0x9414c302, "VMSEGS"),
    (0x3dd54cc, 0x9419c412, "VMFILE"),
    (0x3dd5720, 0x97fd4c71, "VMPAGE"),
    (0x3dd5804, 0x97fffb63, "VMPROT"),
    (0x3dd594c, 0x940f9c81, "VMSORT"),
    (0x3dd5998, 0x940044b6, "SWITCH"),
    (0x44b4fb0, 0x97fe464b, "VMDONE"),
    (0x44b4fb4, 0x97fe4d32, "SERIAL"),
    (0x44b4fc0, 0x97ffdc6d, "SEREND"),
    (0x44b4fcc, 0x97fe4ce0, "KPRINT"),
    (0x44b50ec, 0x97fe4a45, "CONSOL"),
    (0x44b50f4, 0x97fe4433, "CONEND"),
    (0x44b5110, 0x97fe492d, "PEPOST"),
    (0x44b512c, 0x97e4bfc3, "CPUPIO"),
    (0x44b5134, 0x97e46df3, "TIMER!"),
    (0x44b514c, 0x97e4c531, "FIQINI"),
    (0x44b5150, 0x97e3eb1c, "FIQEND"),
    (0x44b516c, 0x97e4ba7d, "MACHIN"),
    (0x3de3b6c, 0x97fffee9, "CONFIG"),
    (0x3de3b84, 0x17f87f88, "KSTART"),
)
BOOT_SITES = (
    (0x3c039cc, 0x97ff8049, "KBEGIN"),
    (0x3c039d8, 0x940001d7, "SCALE!"),
    (0x3c03a1c, 0x9422b149, "MEMINI"),
    (0x44aff68, 0x940008d4, "VMPAGE"),
    (0x44aff78, 0x97fff6c0, "ZONEIN"),
    (0x44aff88, 0x94000774, "OBJECT"),
    (0x44aff8c, 0x97e22605, "RETIRE"),
    (0x44aff9c, 0x9400053c, "MAPINI"),
    (0x44affb0, 0x94000425, "KMEMIN"),
    (0x44affb8, 0x97fff06f, "KMSUB!"),
    (0x44affc8, 0x97ffff73, "FAULT!"),
    (0x44affd0, 0x97fff069, "VMSUB!"),
    (0x3c03a9c, 0x94023edd, "MEMEND"),
    (0x3c03aa4, 0x9422a1b4, "OSLOG!"),
    (0x3c03bb8, 0x9406755a, "CONSIN"),
    (0x3c03bf4, 0x97fd7d3e, "SHOTIN"),
    (0x3c03c30, 0x942115de, "MACINI"),
    (0x3c03c38, 0x9422a14f, "IPCINI"),
    (0x3c03cac, 0x940721be, "MAPPRM"),
    (0x3c03ce8, 0x94077e9d, "MCHINI"),
    (0x3c03d24, 0x9400627d, "THRTPL"),
    (0x3c03d60, 0x97fe9642, "CLOCK!"),
    (0x3c03d9c, 0x94008db9, "GROUP!"),
    (0x3c03e14, 0x9415811c, "CSINIT"),
    (0x3c03e5c, 0x94001296, "TASKIN"),
    (0x3c03e98, 0x94006223, "THRINI"),
    (0x3c03f10, 0x94134c4a, "WORKQ!"),
    (0x3c03f88, 0x94042032, "PAGEWK"),
    (0x3c04004, 0x97fec86e, "EXCEPT"),
    (0x3c0409c, 0x94006914, "CREATE"),
    (0x3c040b0, 0x94079ffa, "THROK!"),
    (0x3c04110, 0x940001c0, "CONTXT"),
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x3c04338, 0x97ffcaae, "IDLETH"),
    (0x3c04374, 0x97ffcaec, "SCHED!"),
    (0x3c043b0, 0x940064ee, "DAEMON"),
    (0x3c043b8, 0x94229f6f, "THRCAL"),
    (0x3c04438, 0x940719f8, "ADJUST"),
    (0x3c04474, 0x97fe9e1e, "CLKSVC"),
    (0x3c044d0, 0x94229f29, "SYSCTL"),
    (0x3c04554, 0x94210b02, "IOKIT!"),
    (0x3c04560, 0x94229f05, "IONEXT"),
    (0x3c04578, 0x940680e7, "SCREEN"),
    (0x3c0457c, 0x9404ec34, "COMMPG"),
    (0x3c04674, 0x9415786b, "TRUST!"),
    (0x3c04680, 0x94229ebd, "LOADTC"),
    (0x3c046bc, 0x941bd8d0, "KEXTS!"),
    (0x3c046fc, 0x94077d35, "LOCKDN"),
    (0x3c047ac, 0x97ffb55e, "UNBIND"),
    (0x3c047b4, 0x94049779, "VMFIN!"),
)
IO_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x3c04554, 0x94210b02, "IOKIT!"),
    (0x4447188, 0x97fffc0e, "PEIOTR"),
    (0x44471a0, 0x97de7254, "PRINTF"),
    (0x44471cc, 0x97fff5a7, "DTLOOK"),
    (0x44472a0, 0x97fff7af, "BOOTAR"),
    (0x4447510, 0x97fb905b, "INITIO"),
    (0x432b6bc, 0x97fff38d, "IOLIB!"),
    (0x4328534, 0x9402acf1, "IOTRCK"),
    (0x432861c, 0x97e29182, "MUTEX!"),
    (0x432b6c0, 0x97fefc5d, "OSLIB!"),
    (0x42ea844, 0x97ff2625, "METAIN"),
    (0x42ea860, 0x9400000f, "CPPINI"),
    (0x42ea92c, 0x97ff28dc, "PREMOD"),
    (0x42ea940, 0x94006db6, "SEGONE"),
    (0x42ea990, 0x97ff290e, "POSTMD"),
    (0x42ea9a0, 0x94000057, "CPPFIN"),
    (0x42ea9fc, 0x94006d87, "ALTSEG"),
    (0x42ea898, 0x9406f1a5, "OSPAN!"),
    (0x432b6c4, 0x94025978, "IOPORT"),
    (0x432b6d0, 0x97ff135d, "KEYSYM"),
    (0x432b6ec, 0x97ff0604, "KEYSET"),
    (0x432b6f8, 0x94030f7e, "IRQACC"),
    (0x432b700, 0x9401f5ad, "NUBNEW"),
    (0x432b704, 0x9401f5b0, "NUBCTR"),
    (0x43a8e8c, 0x97fe0b13, "DTINIT"),
    (0x432bb38, 0x94001492, "PLANE!"),
    (0x432bc2c, 0x97fe3f0b, "DTDATA"),
    (0x432b7e8, 0x9405edd1, "NUBPAN"),
    (0x4447514, 0x97fb90b6, "CONFIG"),
    (0x43a9174, 0x97fff8a0, "NVRAMI"),
    (0x43a742c, 0x97fe3d0a, "NVRAMP"),
    (0x43a7440, 0x940016d3, "NVRAMA"),
    (0x43a91f0, 0x97fd15de, "STRNEW"),
    (0x43a6ed4, 0x97fe3e60, "UUIDIN"),
    (0x43a7164, 0x97fd5a4f, "UUIDOK"),
    (0x3c047fc, 0x94077cc1, "RETURN"),
    (0x3c04560, 0x94229f05, "IONEXT"),
    (0x3c04578, 0x940680e7, "SCREEN"),
    (0x3c0457c, 0x9404ec34, "COMMPG"),
)
PARENT = {**dict.fromkeys(("PREMOD", "SEGONE", "POSTMD", "CPPFIN", "ALTSEG"), "cpp"),
          "PLANE!": "tree", "DTDATA": "tree", "UUIDIN": "uuid", "UUIDOK": "uuid"}
DT_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x432b704, 0x9401f5b0, "NUBCTR"),
    (0x43a8e8c, 0x97fe0b13, "DTINIT"),
    (0x432bc2c, 0x97fe3f0b, "DTDATA"),
    (0x432bca4, 0x97fe300a, "ARRAYS"),
    (0x432bccc, 0x97e45016, "RESOLV"),
    (0x432bcf8, 0x97fffab6, "DTLOCK"),
    (0x432bd48, 0x940462c8, "DTMAPS"),
    (0x432bd94, 0x94000321, "DTROOT"),
    (0x432bda8, 0x97fe2fff, "STACK!"),
    (0x432bdb8, 0x9404633b, "DTITER"),
    (0x432bf50, 0x940002b2, "CHILD!"),
    (0x432c240, 0x94046227, "ENTER!"),
    (0x432c408, 0x94001255, "ATTACH"),
    (0x432c580, 0x97fe4382, "INTRS!"),
    (0x432c5a0, 0x94003350, "ITERAT"),
    (0x432c6a0, 0x94000238, "IRQMAP"),
    (0x432b7e8, 0x9405edd1, "NUBPAN"),
    (0x44c02b0, 0x97f80615, "KLDIN!"),
    (0x44c02bc, 0x97fe191f, "FORMAT"),
    (0x44c0310, 0x94000012, "PRELNK"),
    (0x44c0318, 0x940000fc, "BOOTER"),
    (0x44c03ac, 0x97f9165a, "SECTIN"),
    (0x44c03b8, 0x97f8d973, "XMLIN!"),
    (0x44c0410, 0x97f7ceb0, "XMLOUT"),
    (0x44c042c, 0x97f88cfd, "KCUUID"),
    (0x44c05c0, 0x97f86ef5, "ADDKXT"),
    (0x42dc1b8, 0x97fffdc1, "ADDALL"),
    (0x42dba54, 0x97ffbba0, "LISTIN"),
    (0x42dbc28, 0x9400a8a8, "GETSEG"),
    (0x42dbe94, 0x97ffa439, "VMATTR"),
    (0x42dbe98, 0x940153b1, "VMAPOK"),
    (0x44c0320, 0x97fe187d, "AUXKCH"),
    (0x44c0334, 0x94000246, "KCOMP!"),
    (0x44c0c94, 0x97f81e34, "LOOKUP"),
    (0x44c0d00, 0x97f82fc5, "LOADCP"),
    (0x44c0338, 0x94000292, "EXTINI"),
    (0x44c0db8, 0x97f8259b, "EXTCOP"),
    (0x44c1028, 0x97f82efb, "LOADXT"),
    (0x44c033c, 0x9400036d, "BUILTN"),
    (0x44c113c, 0x97f91408, "GETSEC"),
    (0x44c114c, 0x97f8d60e, "PLSXML"),
    (0x44c11ac, 0x97f7dac8, "PLSARR"),
    (0x44c1654, 0x97face46, "ADDDRV"),
    (0x44c0344, 0x97f88cba, "CATLOG"),
    (0x4447514, 0x97fb90b6, "CONFIG"),
    (0x3c047fc, 0x94077cc1, "RETURN"),
    (0x3c04560, 0x94229f05, "IONEXT"),
    (0x3c04578, 0x940680e7, "SCREEN"),
    (0x3c0457c, 0x9404ec34, "COMMPG"),
)
PARENT.update(dict.fromkeys((s[2] for s in DT_SITES if 0x432bc2c <= s[0] <= 0x432c6a0), "tree"))
PARENT.update(dict.fromkeys(("LISTIN", "GETSEG", "VMATTR", "VMAPOK"), "kext"))
PARENT.update(dict.fromkeys(("EXTCOP", "LOADXT"), "ext"))
PARENT.update(dict.fromkeys(("GETSEC", "PLSXML", "PLSARR", "ADDDRV"), "builtin"))
BSD_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x4447514, 0x97fb90b6, "CONFIG"),
    (0x3c047fc, 0x94077cc1, "RETURN"),
    (0x3c0456c, 0x94077822, "INTENA"),
    (0x3c04578, 0x940680e7, "SCREEN"),
    (0x3c0457c, 0x9404ec34, "COMMPG"),
    (0x3c04580, 0x9404ec18, "COMTXT"),
    (0x3c045bc, 0x94211389, "MACINI"),
    (0x3c045f8, 0x9413dac4, "VNGUAR"),
    (0x3c04634, 0x9407fa39, "DTRACE"),
    (0x3c04674, 0x9415786b, "TCRUN!"),
    (0x3c04678, 0x94157ade, "TCLOAD"),
    (0x3c04680, 0x94229ebd, "KSTART"),
    (0x3c046bc, 0x941bd8d0, "KLDEND"),
    (0x3c046c0, 0x9416439d, "MBUTAG"),
    (0x3c046fc, 0x94077d35, "LOCKIN"),
    (0x3c04700, 0x94017894, "LOCKOK"),
    (0x3c04704, 0x94017898, "POSTIN"),
    (0x3c0477c, 0x94210b7a, "PELOCK"),
    (0x432b83c, 0x97e493f3, "START!"),
    (0x432b84c, 0x9401f5ae, "MATCH!"),
    (0x43a8f18, 0x97ff560a, "WKLOOP"),
    (0x432b854, 0x97fe5a66, "MATCHD"),
    (0x3c0478c, 0x9404447a, "VMLIM!"),
    (0x3c04790, 0x9406572a, "KPERF!"),
    (0x3c04794, 0x9413549b, "BSDINI"),
    (0x40d9a50, 0x97f6da8d, "THROTT"),
    (0x40d9b78, 0x94005705, "FDTINI"),
    (0x40d9be4, 0x940dbe0d, "MACBSD"),
    (0x40d9e84, 0x97f52332, "BUFFER"),
    (0x40d9e88, 0x94094587, "IOTIME"),
    (0x40d9e8c, 0x97f5b2fc, "VFSINI"),
    (0x40d9ea4, 0x940dacae, "VFSOUT"),
    (0x40d9fcc, 0x940406b9, "POLICY"),
    (0x40d9fe8, 0x97ffdba2, "PTHINI"),
    (0x40d9ffc, 0x9402f7f8, "SOCKET"),
    (0x40da00c, 0x94045338, "SKYWAL"),
    (0x40da040, 0x94021098, "SYSCTL"),
    (0x40da050, 0x94074b30, "KMINIT"),
    (0x40da088, 0x940cd82d, "IOBSD!"),
    (0x40da08c, 0x97f4a4c1, "BSDOUT"),
    (0x40da0c8, 0x94021cca, "INITOD"),
    (0x40da11c, 0x940cdd9f, "ROOTIN"),
    (0x40da16c, 0x97f5c9b9, "MOUNT!"),
    (0x40da198, 0x97ec2656, "MNTERR"),
    (0x40da1a8, 0x940ce283, "SECURE"),
    (0x40da418, 0x97f6f21e, "DEVFS!"),
    (0x40da424, 0x94000041, "UTASK!"),
    (0x3c04798, 0x9413637c, "BSDEND"),
)
PARENT.update(dict.fromkeys((s[2] for s in BSD_SITES if 0x40d9a50 <= s[0] <= 0x40da424), "bsd"))
FINAL_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x3c0457c, 0x9404ec34, "COMMPG"),
    (0x3c046bc, 0x941bd8d0, "KLDEND"),
    (0x3c046fc, 0x94077d35, "LOCKIN"),
    (0x3de3bec, 0x97ffc46a, "VMFNL!"),
    (0x3dd4db4, 0x97fffc66, "PHYSKV"),
    (0x3dd4dcc, 0x940043c9, "LOWMEM"),
    (0x3dd4e10, 0x940043b8, "GAPMEM"),
    (0x3dd4e30, 0x94000618, "PLKTXT"),
    (0x3dd4e54, 0x9400060f, "PLKDAT"),
    (0x3dd4e64, 0x97ffedd7, "STKALL"),
    (0x3dd060c, 0x97fbd0b3, "ALLOC1"),
    (0x3dd0660, 0x97fbd09e, "ALLOC2"),
    (0x3dd4e6c, 0x9400490a, "SWSTK!"),
    (0x3dd4e88, 0x97fffc31, "NEWSTK"),
    (0x3dd4e94, 0x94004397, "FREEDT"),
    (0x3dd4ebc, 0x940005f5, "RODATA"),
    (0x3de3bfc, 0x97fd2e7e, "DEFER!"),
    (0x3de5f20, 0x941b0403, "MFPAN!"),
    (0x3dd6934, 0x941b8fff, "VMPAN!"),
    (0x3c04700, 0x94017894, "LOCKOK"),
    (0x3c04704, 0x94017898, "POSTIN"),
    (0x3c0477c, 0x94210b7a, "PELOCK"),
    (0x432b83c, 0x97e493f3, "START!"),
    (0x432b84c, 0x9401f5ae, "MATCH!"),
    (0x43a8f18, 0x97ff560a, "WKLOOP"),
    (0x432b854, 0x97fe5a66, "MATCHD"),
    (0x3c0478c, 0x9404447a, "VMLIM!"),
    (0x3c04794, 0x9413549b, "BSDINI"),
    (0x40d9a50, 0x97f6da8d, "THROTT"),
    (0x40d9e88, 0x94094587, "IOTIME"),
    (0x40d9e8c, 0x97f5b2fc, "VFSINI"),
    (0x40d9ea4, 0x940dacae, "VFSOUT"),
    (0x40da088, 0x940cd82d, "IOBSD!"),
    (0x40da08c, 0x97f4a4c1, "BSDOUT"),
    (0x40da11c, 0x940cdd9f, "ROOTIN"),
    (0x40da16c, 0x97f5c9b9, "MOUNT!"),
    (0x40da424, 0x94000041, "UTASK!"),
)
PARENT.update({"MFPAN!": "mfree", "VMPAN!": "builtin"})
CPU_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x3c04700, 0x94017894, "LOCKOK"),
    (0x3c0477c, 0x94210b7a, "PELOCK"),
    (0x432b84c, 0x9401f5ae, "MATCH!"),
    (0x432b854, 0x97fe5a66, "MATCHD"),
    (0x3c0478c, 0x9404447a, "VMLIM!"),
    (0x3d159a0, 0x941cbdef, "LIMITS"),
    (0x3c04790, 0x9406572a, "KPERF!"),
    (0x3d9a458, 0x940123ca, "MAXCPU"),
    (0x3de33a0, 0x97f7a6a9, "CPULCK"),
    (0x3de33dc, 0x97f7d287, "CPUSLP"),
    (0x3de33f4, 0x97f7a755, "CPUGOT"),
    (0x3d9a478, 0x941aac4f, "PERFOK"),
    (0x3de3324, 0x97f7a6c8, "CPUSET"),
    (0x3de3350, 0x97f839da, "CPUWAK"),
    (0x43a98e4, 0x9403f592, "NOPLAT"),
    (0x449c370, 0x97fffe22, "DTNVRM"),
    (0x449c390, 0x97fea373, "NVRMOK"),
    (0x449c400, 0x97fa3721, "DTFAIL"),
    (0x449c4e4, 0x97fac783, "DTPUBL"),
    (0x449c824, 0x97fffd72, "DTNUBS"),
    (0x449c86c, 0x97fea23c, "PLATOK"),
    (0x449d0bc, 0x97e3f11f, "CPUNAM"),
    (0x449d160, 0x97e52019, "CPUCHK"),
    (0x449df54, 0x97fe9c82, "CPUINI"),
    (0x449e0a0, 0x97e51c49, "LOGIC!"),
    (0x449e234, 0x97fffbeb, "GICMAP"),
    (0x449e240, 0x97fffe28, "GICDIS"),
    (0x449e254, 0x97fffe64, "GICRED"),
    (0x449e32c, 0x97fc3448, "INTCNW"),
    (0x449e330, 0x97fc344b, "INTCOK"),
    (0x449e4d0, 0x97e51c02, "CPUREG"),
    (0x449e570, 0x94000028, "CPUDRN"),
    (0x449e5b0, 0x9400225f, "CPUPN1"),
    (0x449e5cc, 0x94002258, "CPUPN2"),
    (0x449e5e8, 0x94002251, "CPUPN3"),
    (0x449e60c, 0x94002248, "CPUPN4"),
    (0x3c04794, 0x9413549b, "BSDINI"),
    (0x40d9e88, 0x94094587, "IOTIME"),
    (0x40d9e8c, 0x97f5b2fc, "VFSINI"),
    (0x40d9ea4, 0x940dacae, "VFSOUT"),
    (0x40da088, 0x940cd82d, "IOBSD!"),
    (0x40da08c, 0x97f4a4c1, "BSDOUT"),
    (0x40da11c, 0x940cdd9f, "ROOTIN"),
    (0x40da16c, 0x97f5c9b9, "MOUNT!"),
    (0x40da424, 0x94000041, "UTASK!"),
)
SYNC_SITES = CPU_SITES[:4] + (
    (0x433eaf0, 0x940000e0, "SYNCH!"),
    (0x433eee0, 0x9400d54c, "SEARCH"),
    (0x433f48c, 0x940026fa, "PROBES"),
    (0x434a8c0, 0x9400042a, "STARTD"),
    (0x433eba0, 0x97e2cb8a, "SYWAIT"),
) + CPU_SITES[4:]
DRIVER_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x432b84c, 0x9401f5ae, "MATCH!"),
    (0x433eaf0, 0x940000e0, "SYNCH!"),
    (0x433eee0, 0x9400d54c, "SEARCH"),
    (0x433f48c, 0x940026fa, "PROBES"),
    (0x434a8c0, 0x9400042a, "STARTD"),
    (0x434ba50, 0x940009c3, "NUBRES"),
    (0x434ba58, 0x940009c1, "DRVRES"),
    (0x434ba70, 0x97fda118, "RESOK!"),
    (0x434bbf4, 0x97e17df6, "CLOCK!"),
    (0x434bc3c, 0x97e17de4, "CALLED"),
    (0x43a390c, 0x94028614, "PLATIN"),
    (0x43a3a14, 0x97ffaa16, "MAPPER"),
    (0x43a3a40, 0x97fc5f86, "BUSCLK"),
    (0x43a3ae0, 0x97fff7eb, "RANGES"),
    (0x43a3b60, 0x97fe76b6, "PLATPM"),
    (0x43a4c18, 0x9401facd, "PMROOT"),
    (0x4425668, 0x97fb2bb4, "PMINIT"),
    (0x44259d8, 0x97fb2a9b, "PMSYMS"),
    (0x43a3ba4, 0x9400001e, "PMDONE"),
    (0x43a3bbc, 0x94028568, "SERIAL"),
    (0x449c370, 0x97fffe22, "DTNVRM"),
    (0x449c390, 0x97fea373, "NVRMOK"),
    (0x449c400, 0x97fa3721, "DTFAIL"),
    (0x449c824, 0x97fffd72, "DTNUBS"),
    (0x449c86c, 0x97fea23c, "PLATOK"),
    (0x43a98e4, 0x9403f592, "NOPLAT"),
    (0x449d160, 0x97e52019, "CPUCHK"),
    (0x449df54, 0x97fe9c82, "CPUINI"),
    (0x449e234, 0x97fffbeb, "GICMAP"),
    (0x449e32c, 0x97fc3448, "INTCNW"),
    (0x3de3324, 0x97f7a6c8, "CPUSET"),
    (0x449e4d0, 0x97e51c02, "CPUREG"),
    (0x449e570, 0x94000028, "CPUDRN"),
    (0x432b854, 0x97fe5a66, "MATCHD"),
    (0x3de33dc, 0x97f7d287, "CPUSLP"),
    (0x3de33f4, 0x97f7a755, "CPUGOT"),
    (0x3c04794, 0x9413549b, "BSDINI"),
    (0x40da11c, 0x940cdd9f, "ROOTIN"),
    (0x44a6f64, 0x97dc2e91, "PANICK"),
    (0x3ddc030, 0x94001f23, "SYNCEX"),
)
# 283db29, arm64e iPhone build. Each BL was matched by caller, offset
# in that function and callee symbol except INVOKE, the new typed call.
NOTIFY_REGISTER = 0x43a8f34
NOTIFY_SITES = (
    (0x3c042d0, 0x94073332, "THREAD"),
    (0x432b834, 0x9401f5ae, "MATCH!"),
    (0x434a8a8, 0x9400042a, "STARTD"),
    (0x43a38f4, 0x94028614, "PLATIN"),
    (0x43a3b48, 0x97fe76b6, "PLATPM"),
    (0x43a4c00, 0x9401facd, "PMROOT"),
    (0x4425650, 0x97fb2bba, "PMINIT"),
    (0x44259c0, 0x97fb2aa1, "PMSYMS"),
    (0x43a3b8c, 0x9400001e, "PMDONE"),
    (0x43a3ba4, 0x94028568, "SERIAL"),
    (0x449c358, 0x97fffe22, "DTNVRM"),
    (0x449c378, 0x97fea373, "NVRMOK"),
    (0x449c3e8, 0x97fa3721, "DTFAIL"),
    (0x449c80c, 0x97fffd72, "DTNUBS"),
    (0x449c854, 0x97fea23c, "PLATOK"),
    (0x43a98cc, 0x9403f592, "NOPLAT"),
    (0x449d148, 0x97e5201f, "CPUCHK"),
    (0x449df3c, 0x97fe9c82, "CPUINI"),
    (0x449e21c, 0x97fffbeb, "GICMAP"),
    (0x449e314, 0x97fc3448, "INTCNW"),
    (0x3de3324, 0x97f7a6c8, "CPUSET"),
    (0x449e4b8, 0x97e51c08, "CPUREG"),
    (0x449e558, 0x94000028, "CPUDRN"),
    (0x432b83c, 0x97fe5a6c, "MATCHD"),
    (0x3de33dc, 0x97f7d287, "CPUSLP"),
    (0x3de33f4, 0x97f7a755, "CPUGOT"),
    (0x3c04794, 0x9413549b, "BSDINI"),
    (0x40da11c, 0x940cdd99, "ROOTIN"),
    (0x44a6f4c, 0x97dc2e97, "PANICK"),
    (0x3ddc030, 0x94001f23, "SYNCEX"),
    (0x4341950, 0x94033220, "NOTIFY"),
    (0x440e2d0, 0x97fc3452, "ITEM01"),
    (0x440ebb8, 0x97ffff80, "INIMPL"),
    (0x440e2e0, 0x97fb8859, "ITEMOK"),
    (0x440e46c, 0x97fc33eb, "ITEM04"),
    (0x43419fc, 0x97fdd8ea, "NTDONE"),
    (0x4316ef8, 0x9403df2d, "INVOKE"),
)
PUBLISH_SITES = tuple(site for site in NOTIFY_SITES if site[2] in (
    "THREAD", "STARTD", "CPUDRN", "DTNUBS", "PLATOK", "NOPLAT",
    "MATCHD", "BSDINI", "ROOTIN", "PANICK", "SYNCEX",
)) + (
    (0x43a79b4, 0x97fff1a2, "DTCFG!"),
    (0x43a7fe0, 0x97fe1b5b, "DTLIST"),
    (0x43a80c0, 0x97fffc64, "NVPUBL"),
    (0x43a813c, 0x97fe1b04, "CPULST"),
    (0x43a81f0, 0x97fe1ad7, "TOPLST"),
    (0x43a7a38, 0x97fc3dda, "NEWNUB"),
    (0x43a7d44, 0x97e7c607, "NUBTYP"),
    (0x449c4cc, 0x97fac783, "RTCNOW"),
    (0x449ba54, 0x97f8629b, "PMJOIN"),
    (0x434ba38, 0x940009c3, "NUBRES"),
    (0x434ba40, 0x940009c1, "DRVRES"),
    (0x434ba58, 0x97fda11e, "RESOK!"),
    (0x434bd30, 0x9401825b, "DRVYES"),
    (0x434e9b4, 0x94000fec, "RESWAI"),
    (0x434ea30, 0x97ea54a3, "RESRET"),
    (0x434ec2c, 0x94000f4e, "SVCWAI"),
    (0x43529d4, 0x97ea44ba, "MATCHW"),
    (0x4352c40, 0x97ffb4fb, "SVCGET"),
    (0x4352c84, 0x97fffd00, "SUBSCR"),
    (0x4352cc4, 0x97ff5fc0, "TIMED!"),
    (0x4352cd8, 0x97ff5f8a, "SLEEP!"),
    (0x4352ce0, 0x97ff5f61, "UNLOCK"),
    (0x4350130, 0x97e28626, "BLOCK!"),
    (0x4350248, 0x97ffff6d, "QUIET!"),
    (0x43ad2d0, 0x97fcee39, "NVNOTE"),
    (0x43adb44, 0x97fc18e3, "NVDIAG"),
    (0x43ae93c, 0x97fc1565, "NVVARS"),
    (0x43bb04c, 0x97fbf055, "NVBOOT"),
    (0x4416218, 0x940035a3, "WATCH!"),
)
WAIT_SITES = tuple(site for site in PUBLISH_SITES if site[2] in (
    "THREAD", "STARTD", "CPUDRN", "DTNUBS", "PLATOK", "MATCHD", "BSDINI",
    "ROOTIN", "PANICK", "SYNCEX", "TOPLST", "RTCNOW", "RESOK!", "DRVYES",
    "MATCHW", "SVCGET", "SUBSCR", "TIMED!", "SLEEP!", "UNLOCK",
)) + (
    (0x4352ff4, 0x97fe7551, "CLASS!"),
    (0x435330c, 0x97fe748b, "NAMES!"),
    (0x43536a0, 0x97fe73a6, "RESRC!"),
    (0x4352bf4, 0x97e338bb, "WNAME!"),
)
# The F15 typed notification fix has never run with the default asynchronous
# registerService option. Observe the worker pool and bootstrap independently.
WORKER_SITES = tuple(site for site in NOTIFY_SITES if site[2] in (
    "THREAD", "MATCH!", "STARTD", "PLATIN", "NTDONE", "DTNVRM", "DTFAIL",
    "DTNUBS", "PLATOK", "CPUINI", "CPUSET", "CPUREG", "CPUDRN", "MATCHD",
    "CPUSLP", "CPUGOT", "BSDINI", "ROOTIN", "PANICK", "SYNCEX",
)) + tuple(site for site in PUBLISH_SITES if site[2] in (
    "TOPLST", "MATCHW", "SUBSCR", "TIMED!", "SLEEP!", "UNLOCK",
)) + (
    (0x433ead8, 0x940000e0, "SYNCH!"),
    (0x433ee00, 0x940005b9, "PINGCF"),
    (0x43406b8, 0x9400397e, "CONFIG"),
    (0x434ed78, 0x97e34028, "NEWTHR"),
    (0x434ee0c, 0x97e34835, "THRNAM"),
    (0x434ee50, 0x97ea539b, "WKRUN!"),
    (0x434eeec, 0x97e2d9fd, "JOBSLP"),
    (0x434eef4, 0x97e1f7d4, "JOBAWK"),
    (0x434f0bc, 0x97ffbf67, "DOJOB!"),
    (0x3de3350, 0x97f839da, "CPUWAK"),
    (0x3d9a458, 0x940123ca, "MAXCPU"),
    (0x3d9a478, 0x941aac49, "PERFOK"),
    (0x40d9e88, 0x94094581, "IOTIME"),
    (0x40d9e8c, 0x97f5b2fc, "VFSINI"),
    (0x40da088, 0x940cd827, "IOBSD!"),
)
# Keep default scheduling. Drop exception and per-worker records so that
# the 4 KiB trace page extends beyond the first vfsinit call.
ROOT_SITES = tuple(site for site in WORKER_SITES if site[2] in (
    "THREAD", "TOPLST", "PLATOK", "CPUGOT", "BSDINI", "IOTIME", "VFSINI",
    "IOBSD!", "ROOTIN", "PANICK", "SLEEP!", "TIMED!", "UNLOCK",
)) + (
    (0x3e46b58, 0x97ffff0a, "VFSOPV"),
    (0x3e46d74, 0x94004251, "VNODE!"),
    (0x3e46e7c, 0x94009e4e, "NSPACE"),
    (0x40d9ea4, 0x940daca8, "VFSOUT"),
    (0x40d9fe8, 0x97ffdba2, "PTHINI"),
    (0x40da000, 0x9402c5a5, "DOMAIN"),
    (0x40da050, 0x94074b30, "KMINIT"),
    (0x441013c, 0x97fcf867, "IOBPUB"),
    (0x40da08c, 0x97f4a4c1, "BSDOUT"),
    (0x40da0c8, 0x94021cca, "TIMEDR"),
    (0x4411848, 0x97fd0561, "IOBWAI"),
    (0x44118fc, 0x97fc5b88, "RDARGS"),
    (0x4411eb4, 0x97fcf34f, "RDWAIT"),
    (0x44129b8, 0x9400d486, "NOROOT"),
    (0x44127f8, 0x97fcf470, "ROOTOK"),
    (0x40da16c, 0x97f5c9b9, "MOUNT!"),
) + WAIT_SITES[-4:]
# F20 uses a candidate OS volume selector. Observe the XML path and both
# calls in the compiled default HFS branch without changing matching itself.
SELECTOR_SITES = tuple(site for site in ROOT_SITES if site[2] in (
    "THREAD", "PLATOK", "BSDINI", "VFSOUT", "IOBPUB", "BSDOUT", "ROOTIN",
    "IOBWAI", "RDARGS", "RDWAIT", "NOROOT", "ROOTOK", "MOUNT!", "PANICK",
    "TIMED!", "UNLOCK",
)) + (
    (0x44119b0, 0x97fc93a3, "CHOSEN"),
    (0x4411a54, 0x97fb8774, "RDXML!"),
    (0x4411a68, 0x97fa891a, "RDCAST"),
    (0x44128fc, 0x97fd01b8, "RDFALL"),
    (0x4412910, 0x97fb704c, "HFSTYP"),
)
# F24 records the actual mdevadd() call and its two final printf paths.
MEMORY_SITES = tuple(x for x in SELECTOR_SITES if x[2] not in (
    "RDFALL", "HFSTYP", "IOBWAI", "TIMED!", "UNLOCK",
)) + (
    (0x4411c30, 0x97fc9303, "MDPATH"),
    (0x4411ccc, 0x97e74f23, "MDADDR"),
    (0x4411ce4, 0x97e83cd3, "MDADD!"),
    (0x3e21238, 0x97f70a2e, "MDGOOD"),
    (0x3e21278, 0x97f70a1e, "MDFAIL"),
)
# Both sites are the C-string arguments of OSSymbol::withCStringNoCopy
# in this development XNU's OSMetaClass::postModLoad. No arbitrary logging.
STORAGE_NAMES = {
    "MODNAM": (
        ("com.apple.iokit.IOStorageFamily", "STORAG"),
        ("com.apple.filesystems.apfs", "APFSLD"),
        ("com.apple.iokit.IOHIDFamily", "HIDMOD"),
        ("com.apple.iokit.IOReportFamily", "REPORT"),
    ),
    "CLSNAM": (
        ("IOBlockStorageDevice", "BLOCKD"),
        ("IOBlockStorageDriver", "BLOCKR"),
        ("IOMedia", "IMEDIA"),
        ("IOMediaBSDClient", "MEDBSD"),
        ("AppleAPFSContainerScheme", "SCHEME"),
        ("AppleAPFSContainer", "APCONT"),
        ("AppleAPFSVolume", "APVOLM"),
        ("AppleAPFSVolumeBSDClient", "VOLBSD"),
        ("IOReportHub", "RPHUB!"),
        ("IOHIDEventDriver", "HIDEVT"),
    ),
}
STORAGE_SITES = tuple(x for x in MEMORY_SITES if x[2] not in (
    "MDPATH", "MDADDR", "MDADD!", "RDARGS", "CHOSEN", "RDXML!", "RDCAST",
)) + (
    (0x42b5028, 0x9400ed07, "MODNAM"),
    (0x42b5250, 0x9400ec7d, "CLSNAM"),
)
DT_MODES = {
    "F25": STORAGE_SITES,
    "F24": MEMORY_SITES,
    "F07": DT_SITES, "F08": DT_SITES, "F09": BSD_SITES,
    "F10": FINAL_SITES, "F11": FINAL_SITES, "F12": CPU_SITES,
    "F13": SYNC_SITES, "F14": DRIVER_SITES, "F15": NOTIFY_SITES,
    "F16": PUBLISH_SITES, "F17": WAIT_SITES, "F18": WORKER_SITES, "F19": ROOT_SITES, "F20": SELECTOR_SITES,
}
ALIAS_CELL = 0x474d380


def check_alias_cell(kernel, native):
    # Use only the page containing the end of __lock_grp, before __percpu.
    require(ALIAS_CELL == PAD + 0x96de80, "mapping slot delta")
    for buf, header, base, cell in ((kernel, 0x184000, 0xfffffff007004000, ALIAS_CELL),
                                     (native, 0, 0xfffffff007004000, 0xc79380)):
        pos = header + 32
        sections = []
        for _ in range(struct.unpack_from("<I", buf, header+16)[0]):
            cmd, size = struct.unpack_from("<II", buf, pos)
            if cmd == 0x19 and buf[pos+8:pos+24].rstrip(b"\0") == b"__DATA":
                require(struct.unpack_from("<I", buf, pos+60)[0] & 2, "expected writable data")
                for j in range(pos+72, pos+size, 80):
                    name, _, addr, length = struct.unpack_from("<16s16sQQ", buf, j)
                    sections.append((name.rstrip(b"\0"), addr-base, addr-base+length))
            pos += size
        require(any(a[0] == b"__lock_grp" and b[0] == b"__percpu" and
                    a[2] == cell-24 and cell+8 <= b[1] and a[2] >> 12 == cell >> 12
                    for a, b in zip(sections, sections[1:])) and
                buf[cell:cell+8] == bytes(8), "unexpected mapping cell")


STACK_OFFSETS = {"mfree": 0x20, "bsd": 0x90, "cpp": 0, "tree": 0xc0, "uuid": 0xb0, "kext": 0x130, "ext": 0x10, "builtin": 0x40}
IO_MAP = 0x3de517c
MAP_CALL = PAD + 0x8b0


def validate_vm(kernel, native, boot, io, dt, bsd, final, notify):
    import capstone
    import re

    def matched(at, n):
        src = NATIVE + at - ENTRY
        require(kernel[at:at+n] == native[src:src+n], "unmatched kernel helper")
    matched(IO_MAP, 16)
    require(kernel[IO_MAP:IO_MAP+16] == bytes.fromhex("e20080526300805204008052b9c7ff17"),
            "expected ml_io_map")
    # x28 is not referenced after arm_vm_init through the machine_startup
    # tail branch. C callees must preserve it under the arm64 kernel ABI.
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, 0)
    ranges = ((0x44b4f9c, 0x44b5170), (0x3de3b60, 0x3de3b88))
    if boot:
        ranges = ((0x3c039a4, 0x3c04114), (0x44aff40, 0x44b0004), (0x3c042b8, 0x3c04810))
    if io:
        ranges = ((0x3c042b8, 0x3c04810), (0x444715c, 0x444752c),
                  (0x432b67c, 0x432b808), (0x43284f0, 0x432864c),
                  (0x42ea834, 0x42ea89c), (0x43a8e70, 0x43a8f04),
                  (0x43a9160, 0x43a9290), (0x43a73f4, 0x43a7578))
        # F15 shortened the IOService dispatch block by 24 bytes. Only
        # the later functions in this list moved in the development link.
        def relocate(pc):
            return pc - 24 if notify and pc > 0x4316ef8 else pc
        ranges = tuple((relocate(a), relocate(b)) for a, b in ranges)
        for pc, word in ((0x42ea8a0, 0xa9ba6ffc), (0x432bae0, 0xa90c6ffc), (0x43a6e84, 0xa90b6ffc)):
            pc = relocate(pc)
            matched(pc, 4)
            require(struct.unpack_from("<I", kernel, pc)[0] == word, "x28 save slot")
    if bsd:
        ranges += ((0x4447564, 0x444758c), (0x432b814, 0x432b8dc), (0x43a8f04, 0x43a8f7c))
        matched(0x40d9a08, 4)
        require(struct.unpack_from("<I", kernel, 0x40d9a08)[0] == 0xa9096ffc, "BSD frame")
    elif dt:
        ranges += ((0x44c0288, 0x44c0708), (0x42dc194, 0x42dc220), (0x44c0c4c, 0x44c0d80))
        for pc, word in ((0x42db8c4, 0xa9136ffc), (0x44c0d88, 0xa9016ffc), (0x44c10f8, 0xa9046ffc)):
            matched(pc, 4)
            require(struct.unpack_from("<I", kernel, pc)[0] == word, "extension frame")
    if final:
        ranges += ((0x3de3bd0, 0x3de3c38), (0x3dd4d94, 0x3dd4ee4), (0x3dd05c0, 0x3dd06a0))
        for pc, word in ((0x3de5cf8, 0xa9026ffc), (0x3dd6698, 0xa9046ffc)):
            matched(pc, 4)
            require(struct.unpack_from("<I", kernel, pc)[0] == word, "VM frame")
    for start, end in ranges:
        seen = 0
        for ins in cs.disasm(kernel[start:end], start):
            require(not re.search(r"\b[wx]28\b", ins.op_str), "x28 is live")
            seen += ins.size
        require(seen == end-start, "undecoded startup code")


def trace(kernel, native, zig, *, vm=False, boot=False, io=False, dt=False, dt_tag="F07"):
    validate(kernel, native, notify=dt_tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"))
    require(sum((boot, vm, io, dt)) <= 1, "choose one diagnostic mode")
    require(dt_tag in DT_MODES and (dt or dt_tag == "F07"), "unexpected DT marker")
    final = dt_tag in ("F10", "F11")
    bsd = final or dt_tag == "F09"
    io = io or dt
    cpu = dt_tag in ("F12", "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25")
    sites = DT_MODES[dt_tag] if dt else IO_SITES if io else BOOT_SITES if boot else VM_SITES if vm else SITES
    flags = ["-DK70U_F07"] if dt else ["-DK70U_F06"] if io else ["-DK70U_F05"] if boot else ["-DK70U_F04"] if vm else []
    if cpu:
        check_alias_cell(kernel, native)
        flags.append("-DK70U_F12")
        if dt_tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"):
            flags.extend(["-DK70U_F14", "-DK70U_F15"])
            if dt_tag in ("F17", "F19"):
                if dt_tag == "F19":
                    flags.append("-DK70U_F19")
                flags.append("-DK70U_F17")
                require(kernel[0x2be75d:0x2be76a] == b"Waiting_'%s'\0" and
                        kernel[0x4352bec:0x4352bf4] == bytes.fromhex("e1c30191e00314aa"),
                        "expected development wait name on stack")
            if dt_tag in ("F20", "F24", "F25"):
                flags.append("-DK70U_F20")
                if dt_tag == "F25":
                    flags.append("-DK70U_F25")
                    for pc, expected in ((0x42b5020, "c81a43f9000140f907ed0094f30300aa"),
                                         (0x42b5248, "157978f8a00e40f97dec0094e10300aa")):
                        require(kernel[pc:pc+16] == bytes.fromhex(expected), "postModLoad inputs")
                if dt_tag == "F24":
                    flags.append("-DK70U_F24")
                    require(kernel[0x229b23:].startswith(b"Added memory device md") and
                            kernel[0x3e21218:0x3e21220] == bytes.fromhex("a8ce74d3897e74d3"),
                            "mdevadd success arguments")
                for off, text in ((0x2cce82, b"root-matching"), (0x2bd3f7, b"IOMedia"),
                                  (0x2ccfe5, b"Apple_HFS")):
                    require(kernel[off:off + len(text) + 1] == text + b"\0",
                            "unexpected IOFindBSDRoot strings")
            if dt_tag == "F18":
                flags.append("-DK70U_F18")
            if dt_tag == "F16":
                flags.append("-DK70U_F16")
            require(kernel[0x3ddc010:0x3ddc030] == bytes.fromhex(
                        "e30302aae28f05a9f40301aaf30300aaa85100b008c10a91080140f9a8031af8")
                    and kernel[0x44a6f30:0x44a6f4c] == bytes.fromhex(
                        "e643c1dae123009102008052030080d2040080d2050080d2070080d2"), "F15 exception call inputs")
        elif dt_tag == "F14":
            flags.append("-DK70U_F14")
            require(kernel[0x3ddc01c:0x3ddc030] == bytes.fromhex("f30300aaa85100b008c10a91080140f9a8031af8")
                    and kernel[0x44a6f48:0x44a6f64] == bytes.fromhex(
                        "e643c1dae123009102008052030080d2040080d2050080d2070080d2"), "exception call inputs")
    if bsd:
        flags.append("-DK70U_F09")
    if final:
        flags.append("-DK70U_F10")
    if vm or boot or io:
        validate_vm(kernel, native, boot, io, dt, bsd, final, dt_tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"))
    with tempfile.TemporaryDirectory() as tmp:
        obj, raw = Path(tmp)/"f03.o", Path(tmp)/"f03.bin"
        if io or boot:
            slots = []
            for _, _, name in sites:
                target = "map_kernel" if name in ("KBEGIN", "THREAD") else "mapped_kernel"
                if io and not cpu and name in PARENT:
                    target = "parent_" + PARENT[name]
                if dt_tag == "F24" and name == "MDGOOD":
                    target = "memory_header"
                if dt_tag == "F25" and name in STORAGE_NAMES:
                    target = "watch_" + name
                slots.append(f"boot_point {name},{target}\n")
            (Path(tmp)/"post_slots.inc").write_bytes("".join(slots).encode("ascii"))
            if dt_tag == "F25":
                table = []
                for kind, names in STORAGE_NAMES.items():
                    table.append(f"table_{kind}:")
                    for text, marker in names:
                        require(len(marker) == 6 and len(text) < 200, "bad observer table")
                        table.extend([f".byte {17+len(text)+1}", f'.ascii "K70U-F25:{marker}\\n"',
                                      f'.asciz "{text}"'])
                    table.append(".byte 0")
                (Path(tmp)/"storage.inc").write_bytes(("\n".join(table)+"\n").encode("ascii"))
            flags.extend(["-I", tmp])
        subprocess.run([zig, "cc", "-target", "aarch64-freestanding-none", "-c", *flags,
                        Path(__file__).with_suffix(".S"), "-o", obj], check=True)
        subprocess.run([zig, "objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True)
        code = raw.read_bytes()
    if dt and dt_tag != "F07":
        require(code.count(b"K70U-F07:") == len(sites), "DT trace labels")
        code = code.replace(b"K70U-F07:", f"K70U-{dt_tag}:".encode())
    require(len(code) == 0xa00 and not any(kernel[PAD:PAD+len(code)]) and
            not any(native[NATIVE+PAD-ENTRY:NATIVE+PAD-ENTRY+len(code)]), "startup padding")
    out = bytearray(kernel)
    if dt_tag in ("F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25"):
        # IOPlatformExpertDevice::startIOServiceMatching in the locally
        # compiled kernel. Only F13-F17 force kIOServiceSynchronous.
        start = NOTIFY_REGISTER if dt_tag in ("F15", "F16", "F17", "F18", "F19", "F20", "F24", "F25") else 0x43a8f4c
        orig = bytes.fromhex("08820a91095241f9e00314aa01008052f10308aa31abeff231093fd7")
        ref = NATIVE + start - ENTRY
        require(kernel[start:start+len(orig)] == native[ref:ref+len(orig)] == orig,
                "platform registerService call")
        if dt_tag not in ("F18", "F19", "F20", "F24", "F25"):
            struct.pack_into("<I", out, start+12, 0x52800041)  # mov w1, #2
    out[PAD:PAD+len(code)] = code
    if vm or boot or io:
        require(struct.unpack_from("<I", out, MAP_CALL)[0] == 0x94000000, "map call")
        struct.pack_into("<I", out, MAP_CALL, branch(MAP_CALL, IO_MAP) | (1 << 31))
    tag = dt_tag if dt else "F06" if io else "F05" if boot else "F04" if vm else "F03"
    boot = boot or io
    for i, (site, old, name) in enumerate(sites):
        dest = PAD + (40 if boot else 64 if vm else 128)*i
        tail = dest + (36 if boot else 44 if vm else 68)
        require(struct.unpack_from("<I", kernel, site)[0] == old and
                struct.unpack_from("<I", native, NATIVE+site-ENTRY)[0] == old and
                out[dest+16:dest+32] == f"K70U-{tag}:{name}\n".encode() and
                struct.unpack_from("<I", out, tail)[0] == 0x14000000, "site mismatch " + name)
        link = old >> 26 == 0x25
        require(not boot or link, "F05 requires a call")
        resume = site + 4
        if link or (vm and i > 0):
            require(link or old >> 26 == 5, "expected B or BL")
            resume = site + (((old & 0x3ffffff) ^ 0x2000000) - 0x2000000) * 4
        struct.pack_into("<I", out, site, branch(site, dest) | (int(link) << 31))
        struct.pack_into("<I", out, tail, branch(tail, resume))
    return bytes(out)
