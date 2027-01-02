#!/usr/bin/env python3
"""Decode F35 through F44 pmsg records without printing unrelated console or userspace data."""
import argparse
from pathlib import Path
import re

SERVICES = (
    "IOAESAccelerator", "AppleKeyStore", "AppleSEPManager", "AppleEffaceableStorage",
    "IOFramebuffer", "IOMobileFramebuffer", "IOGPU", "IOSurfaceRoot",
    "IOHIDSystem", "IOHIDEventService", "IOHIDDevice", "AppleMultitouchDevice",
    "AppleARMWatchdogTimer", "IOCPU", "IOMedia", "IOTimeSyncClockManager",
    "AGXAccelerator", "AGXDevice", "IOAccelerator", "IOGPUDevice",
    "AppleMobileFramebuffer", "IODisplay", "IOHIDEventSystem", "IOHIDUserDevice",
    "AppleMultitouchSPI", "IOHIDInterface", "AppleCredentialManager", "IOCryptoAccelerator",
    "AppleSEPKeyStore", "AppleBiometricSensor", "AppleKeyStoreUserClient", "AppleDisplay",
)
ROLES = ("unknown", "SpringBoard", "backboardd", "WindowServer", "mobileactivationd",
         "securityd", "keybagd", "runningboardd", "watchdogd", "trustd", "notifyd",
         "logd", "coreauthd", "usermanagerd", "configd", "launchservicesd", "mediaserverd", "xpcproxy", "applekeystored", "lsd", "Setup", "liveactivitiesd", "chronod", "Preferences")
APP_PATHS = ("unknown", "migrators", "system-app-info", "system-app-plugin", "ls-plugin",
             "trigger", "staged", "calculator", "calculator-info", "applications",
             "migration-pref", "data-migration-pref", "app-root", "view-calculator",
             "view-calculator-info", "view-calculator-exec", "view-preferences-info",
             "ls-user-lookup", "ls-user-create", "ls-user-delete", "ls-user-rename",
             "ls-system-lookup", "ls-system-create", "ls-system-delete", "ls-system-rename",
             "view-contacts-info", "view-contacts-exec", "view-files-info", "view-files-exec",
             "view-mobilecal-info", "view-mobilecal-exec", "view-mobiletimer-info", "view-mobiletimer-exec")
APP_IMAGES = ("unknown", "SpringBoard", "datamigrator", "migrationpluginwrapper",
              "datamigratorhelper", "installcoordinationd", "installd",
              "MobileInstallationHelperService", "Preferences", "Calculator", "Contacts",
              "Files", "MobileCal", "MobileTimer", "lsd", "rothko-over")
IO_CLASSES = (
        "other", "IOService", "IOFramebuffer", "IOMobileFramebuffer",
        "IOMobileFramebufferService", "IOMobileFramebufferAP", "IOMobileFramebufferLegacy",
        "IOMobileFramebufferShim", "IOMobileFramebufferUserClient", "AppleMobileFramebuffer",
        "IODisplay", "AppleDisplay", "IOSurfaceRoot", "IOSurfaceRootUserClient",
        "IOSurfaceUserClient", "IOGPU", "IOGPUDevice", "IOAccelerator", "AGXAccelerator",
        "AGXDevice", "IOHIDSystem", "IOHIDEventSystem", "IOHIDEventService", "IOHIDDevice",
        "IOHIDInterface", "AppleMultitouchDevice", "AppleKeyStore", "AppleSEPManager",
        "IOAESAccelerator", "IOCryptoAccelerator", "AppleARMWatchdogTimer",
        "IOHIDEventSystemUserClient", "IOHIDUserDevice", "IOResources", "AppleCLCD",
        "AppleM2ScalerCSCDriver", "AppleDCP", "IOMFB", "AppleBacklightDisplay",
        "IOPlatformExpertDevice", "IOHIDEventDriver", "IOHIDEventServiceUserClient",
        "AppleMCCSControl", "AppleEmbeddedOSSupportHost", "AppleHIDTransportDevice",
        "AppleMultitouchSPI", "IOGPUDeviceUserClient", "AppleDisplayCrossbar",
        "IODeviceTree:/arm-io", "IODeviceTree:/arm-io/disp0", "IODeviceTree:/arm-io/clcd",
        "IODeviceTree:/arm-io/displaypipe", "IODeviceTree:/arm-io/dispext0",
        "IODeviceTree:/arm-io/exdisplaypipe", "IODeviceTree:/chosen", "arm-io", "disp0", "clcd",
        "displaypipe", "exdisplaypipe", "dispext0", "device_type", "display-subsystem",
        "dot-pitch", "dot-pitch-float", "display-timing-info", "IOMFBDisplayRefresh",
        "IOMFBNumLayers", "IOFBDependentID", "IOFBDependentIndex", "IOFBOnline",
        "IOFBMainDisplay", "IOFBDisplayType", "DisplayVendorID", "DisplayProductID",
        "DisplayAttributes", "display-size", "display-id", "display-count", "display-pipes",
        "panel-id", "IOHIDEventServiceProperties", "NativeLegacyDisplay", "AppleKeyStoreUserClient",
        "IOAcceleratorES", "RothkoCPUDisplay", "IOSurfaceAccelerator",
        "TimingElements", "ColorElements",
)
IO_REQUESTS = {
    "IOPATH": "role target reserved found", "IOCHILD": "role target reserved iterator",
    "IOPROP": "role target reserved direct",
    "IOFIND": "role target reserved result", "IOITER": "role target reserved iterator",
    "IONOTIFY": "role target notification registered", "IOOPEN": "role target type result",
    "IOMETHOD": "role target selector result",
}
FIELDS = {
    "UFSERR": "", "VRERR": "", "BIOERR": "", "VMERR": "",
    "UTPEND": "us32 doorbell ocs late_us", "UTPREG": "us32 is hcs run",
    **IO_REQUESTS,
    "MPOWER": "sample waiting s0 s1 s2 s3 s4 s5 mode2c3 saved75e0 flags140",
    "MWAIT": "selector options result",
    "SPAWNLIM": "pid bytes crashes throttle soft hard",
    "LSWORK": "pid calls syscall frames error",
    "LSWPC": "pid calls index pc",
    "LSLOOK": "pid group found noleaf failed last_error",
    "LSFOOT": "pid seconds footprint limit_mb priority",
    "LSHIWAT": "pid footprint limit_bytes",
    "LSBAND": "pid priority active_mb inactive_mb available_pages",
    "LSPRESS": "pid soft_pages critical_pages",
    "LSAPPS": "pid calls distinct skipped paths info",
    "LSLIVE": "pid seconds calls",
    "LSKERN": "pid index offset",
    "LSEXIT": "pid namespace code",
    "LSFLAGS": "pid csflags valid validated killed sender",
    "LSMEM": "pid state jetsam_flags",
    "LSLAST": "pid calls syscall error",
    "LSSEND": "pid delivery flavor kill_caller",
    "LSFAIL": "pid seq syscall operation error",
    "LSPATH": "pid seq group key error",
    "LSSTACK": "pid frames error",
    "LSFRAME": "pid index pc",
    "LSTRAP": "pid pc esr",
    "BLKCALL": "lr shape sample", "BLKDONE": "sample copied reserved",
    "SETWAIT": "pid seconds receive trap options frames error",
    "ACTWAIT": "pid seconds receive trap options frames error",
    "ACTFRAME": "receive index pc",
    "VARPAGES": "call resident blocks",
    "NOSPACE": "pid syscall count us",
    "SETFRAME": "receive index pc",
    "LSWAIT": "pid seconds receive trap options frames error",
    "LSRECV": "receive index pc",
    "MSBWAIT": "pid seconds receive trap options frames error",
    "MSBFRAME": "receive index pc",
    "MARM": "query stage detail",
    "MCTX": "query hit offset context owner source root",
    "MWORDS": "query hit sp170 spf0",
    "MSEED": "query hit commit changed byte761d flags5f2",
    "MGATE": "query hit flags140 byte761d flags5f2",
    "MLIST": "sample contexts byte761d flags5f2 prepared layer0",
    "MUPDATE": "sample bit1 bit3",
    "MBLOCK": "selector request result",
    "MRENDER": "sample status entries updated", "MSLIMIT": "width height row_bytes",
    "MSABI": "actor bytes version_ok",
    "MFBOP": "selector calls result", "MSURFOP": "selector calls result",
    "MLAYER": "updated disabled options", "MDIMS": "width height background",
    "CPUDISP": "stage status detail",
    "MOBILE": "stage status detail", "MCLIENT": "pid type result",
    "MSTACK": "pid sample site frames error", "MFRAME": "sample index pc",
    "MREFRESH": "event value detail", "MKICK": "subscribed pending powered",
    "MSEND": "pid seconds receiver depth limit msgid", "AKSPID": "pid event result",
    "AKSSTATE": "event selector result", "MSWAP": "pid check format",
    "FTPINS": "mux mode levels", "FTBUS": "step select gated",
    "GCLIENT": "step value detail",
    "GLOSS": "tag reason observed_us",
    "GCORES": "limit ready_union ready_peak",
    "GWORK": "sequence submit_to_sync_us flush_check_us",
    "GOVER": "sequence alpha changed",
    "GSTEP": "sequence extract count", "GSTREAM": "completed reason elapsed_us",
    "GWAIT": "sequence elapsed_us flags",
    "GSOURCE": "sequence visible bound", "GBLEND": "sequence rows guards",
    "GFENCE": "extract sync polls", "GAPPEND": "offset written target", "GFIRST": "extract marker sync",
    "GQUEUE": "extract terminated phase", "GRESULT": "marker sync guards",
    "GPIXEL": "pair first second",
    "GPRE": "prior after dvfs",
    "GDVM": "stage mfg37 request_ack", "GCLK": "stage ao_clock footprint",
    "FDVOTE": "cpu vote request_khz",
    "FDAPPLY": "cpu vote request_khz",
    "FDRESET": "cpu vote request_khz",
    "GTILE": "sequence primary packed", "GSCAN": "sequence mask complete",
    "DSIPATH": "stage start_status dbg6", "DSIGATE": "stage mutex_cg dis1",
    "DSIDRAIN": "level armed dbg6",
    "DSIPULSE": "level state ticks",
    "DSILIGHT": "level result intsta", "DSIWAIT": "level result ticks",
    "GRESET": "gpu_raw gpu_status mmu_raw", "GASEND": "as_config as_status mcu_status",
    "GQUIET": "steps as_phase pinned", "GREF": "step power active",
    "MALISVC": "ok hw_flags abi_version",
    "MSYNCMAP": "kept hits dropped",
    "MENTRY": "fence entry_us locked_us",
    "MSURFIO": "provider operation argument result",
    "MFENCE": "fence queue same_group",
    "MPOST": "fence posted_us picked_us",
    "MRUN": "fence start_us end_us",
    "MRETURN": "fence completed_us observed_us",
    "MLIVE": "step arg0 arg1",
    "MLIVECMP": "error fence fault_flags",
    "MALICLOSE": "error submissions completions",
    "VOTERAW": "min_count max_count grace_samples",
    "VOTELVT": "worker_ms retries fault",
    "CPUVOTE": "phase mode vote4",
    "CORECHECK": "cpu flags counters",
    "KEYHID": "step result detail", "KEYSCAN": "polls mux volume_state",
    "KEYSEND": "mask error polls",
    "FTHID": "step result detail", "FTRX": "sample status header",
    "FTHEAD": "sample first second", "FTGRID": "sample peak index",
    "FTSEND": "event result presented", "FTSCAN": "polls reads reports",
    "FTVOLT": "status vio va", "FTSTART": "step a b",
    "FTPOWER": "io analog directions", "FTID": "status high low",
    "MCPY": "sequence legacy primary_us second_us ink_us submit_us",
    "MTAIL": "sequence legacy gap_us check_us tail_us",
    "MBOX": "sequence left top right bottom last128",
    "MQUEUE": "layers validated full", "MREAD": "sequence nonblack different",
    "MAIR": "mair reserved0 reserved1", "APPMAP": "pid mair policy",
    "MTOUCH": "sequence sample pulse down_us entry_delta_us end_delta_us",
    "MBLIT": "sequence copies_and_readback_us history_us",
    "MBAND": "sequence pixels nonblack",
    "MDIRTY": "sequence bytes_per_layer copy_us",
    "MMAPIO": "sequence mapping timing",
    "MDCOMP": "sequence quick eligible",
    "MCOMMIT": "sequence nonblack pulse",
    "APPFAULT": "pid code far", "APPATTR": "pid attr fsc",
    "APPTRAP": "pid pc lr", "APPESR": "pid role esr",
    "APPSTACK": "pid frames error", "APPFRAME": "pid index pc",
    "FRAMEPATH": "phase firmware intsta",
    "DSIEN": "step con intsta",
    "DSISNAP": "stage valid reserved",
    "DSISYNC": "enable sof modules",
    "DISPPWRB": "ovl0",
    "DISPPWR": "vcore dis0 dis1",
    "OVLCG": "cg0",
    "DSICG": "cg0 cg1",
    "DISPCG": "cg0 cg1",
    "OVLDMAB": "rdma1",
    "OVLDMA": "enable sources rdma0",
    "DSIFSM": "dbg6 dbg7 intsta",
    "DSICMD": "psctrl cmdq_size cmd_type",
    "DSICON": "con mode_ctrl txrx",
    "DSISTART": "start inten intsta",
    "DISPLAY": "phase reserved1 reserved2", "DSIEND": "phase busy ticks",
    "MIRROR": "mapped copied readback",
    "CHECKFB": "mapped busy_polls ready", "DSIMODE": "mode busy reserved",
    "MUTEX": "bank mode modules", "OVERLAY": "unit enabled layers",
    "EXTENT": "unit width height", "LAYER": "index buffer pitch",
    "FORMAT": "index format offset_and_size",
    "FBATTR": "console primary packed",
    "FBMAP": "width pitch aligned", "FBPAGE": "mismatch reserved1 reserved2",
    "GOP": "width height pitch", "SCANOUT": "boot_base_ok depth console_base_ok",
    "PANEL": "ink readback pulse",
    "CENSUS": "seconds processes proxies", "WINDOW": "seconds call state",
    "APPSTART": "role pid syscall", "APPERROR": "pid syscall error",
    "LIVE": "seconds role pid threads waiting first_state first_hint",
    "APPCALL": "pid calls syscall error",
    "SPRING": "pid sample syscall", "BACKBOARD": "pid sample syscall",
    "REGISTRY": "call providers loaded",
    "SLOT": "remaining priority_a priority_b",
    "SIGNAL": "call syscall error", "FRAME": "call index pc",
    "SMPTICK": "meta tick reserved", "SMPCORE": "meta timer sgi", "SMPHAND": "state ids result",
    "SMPRESET": "call phase affinity",
    "SMPSTEP": "step failure psci_u32", "SMPIRQ": "mpidr timer sgi",
    "SMPBOOT": "conduit timer sgi",
    "RAMDIR2": "dirs layout_bytes capacity_mib",
    "EFIRUN": "base bytes aligned_bytes", "EFISPAN": "base bytes measured",
    "EFIHOLE": "index base bytes",
    "MEMORY": "call max_bytes available_pages",
    "RAMBEGIN": "target free_pages start_us", "RAMCHECK": "acquired written checked",
    "RAMBANK": "first second min_free", "RAMEND": "fault free_pages elapsed_us",
    "SERVICES": "call checked present", "CPUS": "requested secondaries timers",
    "BIND": "owner readonly mount_device", "POLICY": "selected_device trust apple_autherr",
    "ROOT": "rootdev", "AUTH": "apfs_errno owner_authorized rootdev", "ACCEPT": "rootdev",
    "ENTRY": "entry stack header", "SWITCH": "new_pid old_shadow new_shadow",
    "INIT": "index errno", "REASON": "status namespace reason",
    "CLEAN": "status shadow current_init", "CALL": "syscall", "RETURN": "call syscall error",
    "RESUME": "syscall error", "FAULT": "pc esr far", "RESULT": "fault result",
    "FCNTL": "call command us", "SIGREAD": "call bytes us", "SIGADD": "call bytes us",
    "SIGDONE": "call error us", "WDT": "mode length us", "RELOAD": "part mode us",
    "EXEC": "pid job error", "SPAWN": "pid job error", "CHILD": "pid status cause",
    "TURUA": "ua_count first_asc_ascq second_asc_ascq",
    "IOFEED": "reload requests us",
    "KEVENT": "call count us", "ACTIVE": "reload call us",
    "KLOCK": "cpu owner_cpu current_ticket", "KVNODE": "cpu tag type",
    "KFRAME": "cpu index pc",
    "KSTATE": "pc lr esr", "VMSTART": "user_bits kernel_bits tg0",
    "VARVOL": "attempt observed matches", "VARMNT": "error flags reserved",
    "APPSTEP": "files bytes failed",
    "APPSEED": "stage error bytes", "APPFILES": "dirs files failed",
    "APPVIEW": "stage error reserved", "APPLIVE": "mask error reserved",
    "APPLS": "phase error reserved",
    "LSRENAME": "leaf pid packed",
    "APPLOOK": "path pid result",
    "APPMIG": "phase error rollback", "APPEXEC": "service error pid",
    "CPUPAGE": "cpu tgran16 tg1_tg0",
    "VARPATH": "mountpoint device store", "VMABI": "user_bits kernel_bits tg0",
    "SSHPOL": "pid mac_error csflags",
    "SSHLCOK": "pid slot reserved",
    "SSHLOAD": "step error detail", "SSHLOOK": "file call us32",
    "SSHSTART": "step error pid", "SSHIMAGE": "step error pid", "SSHEXIT": "pid status cause",
    "SLIDE": "slide maximum files", "CONTEXT": "esr lr sp", "RAMVAR": "stage error dirs",
    "RAWIO": "requests hits allocated",
    "SYSIO": "requests blocks busy_us",
    "SMALLIO": "requests hits blocks",
    "PIDSLOW": "meta begin_us elapsed_us", "PIDRET": "call error count",
    "CACHE": "part error bytes", "REGION": "files mappings result",
    "PROGRESS": "requests calls us", "LOOKUP": "group calls us",
    "SYSVAL": "flags selected actual", "SYSFLG": "flags",
    "FAIL": "pc result far", "BREAK": "pc esr",
}
START = re.compile(rb"K70U-(F35|F36|F37|F38|F39|F40|F41|F42|F43|F44):UFSIN!\n")
EVENT = re.compile(rb"\[S\]([A-Z]+|RAMDIR2): ((?:0x[0-9a-f]{1,16} ){3}0x[0-9a-f]{1,16})\r?\n")


def decode(log):
    starts = list(START.finditer(log))
    if not starts:
        raise ValueError("no F35 through F44 UFS start marker")
    if trailer := re.search(rb"F44:R([45]):([0-9a-f]{8})\n", log):
        import zlib
        if zlib.crc32(log[:trailer.start()]) != int(trailer[2], 16):
            raise ValueError("F44 pre-reset trace failed CRC")
        extra = len(log) - trailer.end()
        yield f"RESET remaining={int(trailer[1])} crc=ok trailing={extra}"
    latest = starts[-1]
    tag = latest[1]
    log = log[latest.start():]
    if any(t != tag for t in re.findall(rb"K70U-(F\d\d):", log)):
        raise ValueError("mixed image markers after last start")
    pattern = rb"K70U-" + tag + rb":([A-Z0-9!]{6})\n"
    yield tag.decode() + " media " + " ".join(m.decode() for m in re.findall(pattern, log))
    if tag in (b"F37", b"F38", b"F39", b"F40", b"F41", b"F42", b"F43", b"F44"):
        for key, raw in re.findall(tag + rb":(PRE|REJ|BAD|GOT|PMC|ERR|TMO|HSG|PSG|LRX|LTX|CRX|CTX|UCL|SCB)([0-9a-f]{8})\n", log):
            yield f"link {key.decode()}={int(raw, 16):#x}"
        usb = rb":(UPW|UCK|UXC|UFC|UID|USI|UC0|UC2|US1|US2|UP2|UDC|UPM|UCT|UCF|UTX|URX|UEP|UMC|UD0|UD1|UA1|UA2|UAP|UCS|URS|USQ|UST|UAC|USN|EAL|ERQ|ETX|EBD|EFB|NIP|NIN|NOU|NDR|URQ|UEN|UET)([0-9a-f]{8})\n"
        for key, raw in re.findall(tag + usb, log):
            yield f"MTU3 {key.decode()}={int(raw, 16):#010x}"
        for key, raw in re.findall(tag + rb":(VST|VWR|VRD|VFL)([0-9a-f]{8})\n", log):
            yield f"VARSTORE {key.decode()}={int(raw, 16)}"
        timings = tag + rb":BLK([0-9a-f]{8})\n" + tag + rb":USE([0-9a-f]{8})\n"
        end = None
        for blocks, usecs in re.findall(timings, log):
            count, us = int(blocks, 16), int(usecs, 16)
            if count == 32241:
                if end is not None:
                    if tag in (b"F38", b"F39", b"F40", b"F41", b"F42", b"F43", b"F44") and us >= end:
                        yield f"policy authentication us={us-end}"
                    continue
                end = us
            if 0 < count <= 32241 and us:
                yield f"policy blocks={count} us={us} cumulative={count * 1e6 / 256 / us:.2f} MiB/s"
    if tag in (b"F39", b"F40", b"F41"):
        for key, raw in re.findall(tag + rb":(STA|BSY|TUS|CST|CBS)([0-9a-f]{8})\n", log):
            value = int(raw, 16)
            who = "client" if key in (b"CST", b"CBS") else "OS"
            if key == b"TUS":
                yield f"sample us={value}"
            elif key in (b"BSY", b"CBS"):
                yield f"{who} busy={value}"
            else:
                flags = ("inactive", "registered", "matched", "first-publish", "first-match")
                names = [f for i, f in enumerate(flags) if value & (1 << i)]
                yield f"{who} state={value:#x} " + " ".join(names)
    if tag in (b"F41", b"F43", b"F44"):
        for device in re.findall(rb"\[S\]SYS_MOUNT_OK: (/dev/disk\d+s\d+)\r?\n", log):
            yield "SYS_MOUNT_OK: " + device.decode()
        if b"[S]DYLD_FLAGS_8\n" in log:
            yield "DYLD_FLAGS_8"
        if tag == b"F44":
            for stage in re.findall(rb"\[S\](K70ROOT: balanced|K70VFS: final pass returned|"
                                    rb"K70GPU: (?:submit|timer)|"
                                    rb"K70BUF: (?:idle|busy)|"
                                    rb"K70DOWN: (?:swap|processes|sync|notify|volumes|dexts|final)|"
                                    rb"K70SITE: s=0[0-9a-f]{7}(?:,0[0-9a-f]{7}){2} "
                                    rb"e=0[0-9a-f]{7}(?:,0[0-9a-f]{7}){7}|"
                                    rb"K70TIME: type=[1-4] gross_us=\d{1,20} net_us=\d{1,20} "
                                    rb"limit_us=\d{1,20})\r?\n", log):
                yield stage.decode()
        for lock in re.finditer(rb"\[S\]K70LOCK: cpu=([0-7]|255) owner=([0-7]|255) "
                                rb"ticket8=([0-9]{1,3})\r?\n", log):
            cpu, owner, ticket = map(int, lock.groups())
            if ticket <= 255:
                yield f"K70LOCK cpu={cpu} owner={owner} ticket8={ticket}"
        for sites in re.findall(rb"\[S\]K70WAIT: e=(0[0-9a-f]{6}[048c]"
                                rb"(?:,0[0-9a-f]{6}[048c]){7})\r?\n", log):
            yield "K70WAIT e=" + sites.decode()
        for source, fmt in re.findall(rb"\[S\](K70PAN|K70DAT): ([ -~]{1,176})", log):
            # Only the format string is recorded. Never expand panic arguments.
            yield f"{source.decode()} format={fmt.decode()!r}"
    parts = set()
    groups = {1: "launchd-db", 2: "var-log", 3: "var-run", 4: "var-other",
              5: "LaunchDaemons", 6: "LaunchAgents", 7: "libexec"}
    pending = {"CALL": {}, "FAULT": {}}
    responses = {"RETURN": "CALL", "RESULT": "FAULT"}
    # Preserve ordering with the older transport hex markers. In particular,
    # the F46p terminal OCS was a sentinel, not a SCSI response.
    legacy = iter(re.finditer(rb"F44:(UFT|UOC|UDB|SEL|OEL|TUC|TUF|TUA|TUR)([0-9a-f]{8})\n", log))
    marker = next(legacy, None)
    def media_hex(m):
        field = {b"UFT": "fatal", b"UOC": "ocs", b"UDB": "doorbell",
                 b"SEL": "SystemOS_block", b"OEL": "OS_block",
                 b"TUC": "tur_ocs", b"TUF": "tur_status", b"TUA": "tur_ua",
                 b"TUR": "tur_legacy_ambiguous"}[m[1]]
        return f"UFSHEX {field}={int(m[2],16):#x}"
    for record in EVENT.finditer(log):
        while marker and marker.start() < record.start():
            yield media_hex(marker)
            marker = next(legacy, None)
        kind = record[1].decode()
        if kind == "LAST" and tag == b"F44":
            n, code, error, us = [int(x, 16) for x in record[2].split()]
            result = "entry" if error == 0xffffffff else f"return error={error}"
            yield f"LAST #{n} syscall={code} {result} us32={us}"
            continue
        if kind not in FIELDS:
            continue
        ticket, *words = [int(x, 16) for x in record[2].split()]
        label = kind
        if kind in pending:
            if not ticket or ticket in pending[kind]:
                raise ValueError("invalid request ticket")
            pending[kind][ticket] = words[0]
            label += f" #{ticket}"
        elif kind in responses:
            first = pending[responses[kind]].pop(words[0], None)
            if first is None or (kind == "RETURN" and first != words[1]):
                label += " [unmatched]"
        fields = []
        names = "syscall faults us" if kind == "CALL" and tag == b"F44" else FIELDS[kind]
        if kind == "LSRENAME":
            leaf, pid, packed = words
            if leaf not in (1, 2) or not 1 < pid <= 0x7fffffff:
                raise ValueError("invalid LaunchServices rename record")
            target = "user" if leaf == 1 else "system"
            yield (f"LSRENAME leaf={target} pid={pid} attempts={packed >> 32} "
                   f"error={packed & 0xffffffff} us32={ticket}")
            continue
        if kind == "PIDSLOW":
            meta, start, elapsed = words
            yield (f"PIDSLOW call={meta >> 32} syscall={meta & 0xffffffff} "
                   f"begin_us={start} elapsed_us={elapsed} end_us={start+elapsed}")
            continue
        if kind == "CORECHECK":
            cpu, flags, counters = words
            hz, version = flags >> 32, (flags >> 8) & 15
            ticks, cycles = counters >> 32, counters & 0xffffffff
            valid = (flags & 0xbc) == 0x8c and 0 < version < 15
            rate = "unknown"
            if valid and hz and ticks and cycles:
                rate = f"{cycles * hz / ticks / 1000000:.2f}"
            yield (f"CORECHECK cpu={cpu} signed_changed={flags & 1} authenticated={flags >> 1 & 1} "
                   f"pmuver={version} enabled={flags >> 2 & 1} cc_enabled={flags >> 3 & 1} "
                   f"divider={flags >> 4 & 1} exclude_el1={flags >> 5 & 1} long={flags >> 6 & 1} "
                   f"hz={hz} ticks={ticks} cycles={cycles} sample_mhz={rate}")
            continue
        if kind == "SMPTICK":
            meta, tick, _ = words
            ctl = (tick >> 32) & 7
            tval = (tick & 0x7fffffff) - (tick & 0x80000000)
            remaining = str(tval) if ctl & 1 else "unknown"
            yield (f"SMPTICK call={meta >> 32} cpu={meta >> 16 & 255} sgi={tick >> 35} "
                   f"ctl={ctl} remaining_ticks={remaining}")
            continue
        if kind == "SMPCORE":
            meta, timer, sgi = words
            yield (f"SMPCORE call={meta >> 32} cpus={meta >> 24 & 255} cpu={meta >> 16 & 255} "
                   f"step={meta >> 8 & 255} failure={meta & 255} timer={timer} sgi={sgi}")
            continue
        if kind == "SMPHAND":
            state, ids, result = words
            yield (f"SMPHAND cpu={state >> 16} call={state >> 8 & 255} phase={state & 255} "
                   f"affinity={ids & 0xffffffff:#x} mpidr={ids >> 32:#x} "
                   f"conduit={result >> 32} psci_u32={result & 0xffffffff}")
            continue
        if kind == "MAIR":
            yield f"MAIR mair={words[0]:#018x}"
            continue
        if kind == "APPMAP":
            pid, mair, policy = words
            yield (f"APPMAP pid={pid} mair={mair:#018x} dram={policy >> 8 & 1} "
                   f"managed={policy >> 9 & 1} page_wimg={policy & 255:#x}")
            continue
        if kind in ("UTPEND", "UTPREG"):
            words.insert(0, ticket)
        if kind in ("UFSERR", "VRERR", "BIOERR", "VMERR"):
            task, block, detail = words
            volume, stage, error = detail >> 56, (detail >> 32) & 0xffffff, detail & 0xffffffff
            label = f"{kind} us32={ticket} pid={task >> 32} available_pages={task & 0xffffffff}"
            if kind == "VMERR":
                yield f"{label} vpage={block:#x} prot={stage & 255} type={stage >> 8} error={error}"
            else:
                vol = {0: "OS", 1: "SystemOS", 2: "policy", 3: "AppOS", 4: "Data"}.get(volume, "unknown")
                where = "none" if block == (1 << 64) - 1 else hex(block)
                yield f"{label} volume={vol} block={where} stage={stage} error={error:#x}"
            continue
        if kind == "CACHE" and 1 <= words[0] <= 81 and not words[1] and words[2]:
            parts.add(words[0])
        if kind == "LOOKUP":
            label += " " + groups.get(words[0], "unknown")
        if kind in ("MCTX", "MWORDS", "MSEED", "MGATE"):
            packed, a, b = words
            words = [packed >> 8, packed & 255]
            if kind == "MCTX":
                words.extend((b >> 8, a & 0xffffffff, a >> 32, (b >> 1) & 3, b & 1))
            elif kind == "MWORDS":
                words.extend((a, b))
            elif kind == "MSEED":
                words.extend((a >> 32, a & 0xffffffff, b >> 8, b & 255))
            else:
                words.extend((a, b >> 8, b & 255))
        if kind == "MLIST":
            sample, a, b = words
            words = [sample, a >> 16, (a >> 8) & 255, a & 255, b >> 32, b & 0xffffffff]
        if kind == "MPOWER":
            sample, packed, flags = words
            words = [sample >> 1, sample & 1, *(packed >> n & 255 for n in range(0, 64, 8)), flags]
        if kind in ("MCPY", "MTAIL"):
            key, a, b = words
            words = [key >> 1, key & 1, a >> 32, a & 0xffffffff]
            words.extend([b >> 32, b & 0xffffffff] if kind == "MCPY" else [b])
        if kind == "MBOX":
            seq, box, bottom = words
            words = [seq, *(box >> n & 65535 for n in (48, 32, 16, 0)), bottom]
        if kind == "MRENDER":
            sample, status, packed = words
            words = [sample, status, packed >> 1, packed & 1]
        if kind == "MTOUCH":
            key, down, times = words
            words = [key >> 16, (key >> 8) & 255, key & 255, down, times >> 32, times & 0xffffffff]
        if kind == "MSTACK":
            key, site, status = words
            words = [key >> 32, key & 0xffffffff, site, status >> 32, status & 0xffffffff]
        if kind == "LSWORK":
            key, code, info = words
            words = [key >> 32, key & 0xffffffff, code, info >> 32, info & 0xffffffff]
        if kind == "LSWPC":
            key, index, pc = words
            words = [key >> 32, key & 0xffffffff, index, pc]
        if kind == "SPAWNLIM":
            words = [v for pair in words for v in (pair >> 32, pair & 0xffffffff)]
        if kind == "LSFLAGS":
            pid, cs, sender = words
            words = [pid, cs, cs & 1, (cs >> 14) & 1, (cs >> 24) & 1, sender]
        if kind == "LSSEND":
            pid, delivery, kill = words
            words = [pid, delivery >> 32 if delivery else -1,
                     (delivery >> 1) & 0x7fffffff, kill >> 32 if kill else -1]
        if kind == "LSFOOT":
            stamp, size, limits = words
            words = [stamp >> 32, stamp & 0xffffffff, size, limits >> 32, limits & 0xffffffff]
        if kind == "LSBAND":
            stamp, limits, pages = words
            words = [stamp >> 32, stamp & 0xffffffff, limits >> 32, limits & 0xffffffff, pages]
        if kind in ("LSFOOT", "LSBAND"):
            for i in ((3, 4) if kind == "LSFOOT" else (1, 2, 3)):
                if words[i] >= 1 << 31:
                    words[i] -= 1 << 32
        if kind in ("LSLOOK", "LSAPPS"):
            words = [v for pair in words for v in (pair >> 32, pair & 0xffffffff)]
        if kind in ("LSFAIL", "LSPATH"):
            pid, seq, packed = words
            words = [pid, seq, packed >> 32, (packed >> 16) & 65535, packed & 65535]
        if kind in ("LSPATH", "LSLOOK"):
            group = words[2 if kind == "LSPATH" else 1]
            roots = ("unknown", "mobile-caches", "mobile-prefs", "mobile-library",
                     "mobile-containers", "mobile", "var-db", "var-folders", "var-containers",
                     "var-tmp", "var-run", "var", "system-library", "applications",
                     "usr", "library", "other", "relative", "system-catalog", "lsd-dir", "csstore")
            if group < len(roots):
                label += " " + roots[group]
        if kind == "NOSPACE":
            words = [words[0] >> 32, words[0] & 0xffffffff, words[1], words[2]]
        if kind in ("MSBWAIT", "LSWAIT", "SETWAIT", "ACTWAIT"):
            stamp, seq, meta = words
            words = [stamp >> 32, stamp & 0xffffffff, seq, (meta >> 16) & 65535,
                     (meta >> 8) & 255, meta & 255, meta >> 32]
        if kind == "MSEND":
            pid, stamp, packed = words
            words = [pid, stamp, packed >> 48, (packed >> 40) & 255, (packed >> 32) & 255, packed & 0xffffffff]
        if kind == "LIVE":
            stamp, pid, packed = words
            words = [stamp >> 8, stamp & 255, pid, *(packed >> i & 65535 for i in (48, 32, 16, 0))]
        if kind in ("APPCALL", "LSLAST", "MSURFIO") or kind in IO_REQUESTS:
            words = [words[0], words[1], words[2] >> 32, words[2] & 0xffffffff]
        if kind in ("CHILD", "SSHEXIT"):
            names = "pid status namespace reason32"
            words = [words[0], words[1], words[2] >> 32, words[2] & 0xffffffff]
        for name, value in zip(names.split(), words):
            radix = "#x" if name in ("mount_device", "selected_device", "rootdev", "entry", "stack", "header", "esr", "far", "pc", "slide", "maximum", "lr", "sp") else "d"
            if (kind == "LSKERN" and name == "offset") or name in ("csflags", "jetsam_flags") or (kind == "LSMEM" and name == "state"):
                radix = "#x"
            if kind == "LSFLAGS" and name == "sender" and value == 0xffffffff:
                value = -1
            if (kind == "FRAMEPATH" and name == "intsta") or (kind == "DSIEN" and name != "step") or kind in ("DSISTART", "DSICON", "DSICMD", "DSIFSM", "OVLDMA", "OVLDMAB",
                        "DISPCG", "DSICG", "OVLCG", "DISPPWR", "DISPPWRB", "DSISYNC"):
                radix = "#010x"
            if (kind in IO_REQUESTS or kind in ("MFBOP", "MSURFOP", "MBLOCK", "MSURFIO")) and name == "result":
                radix = "#010x"
            if (kind == "MWAIT" and name != "selector") or (kind == "MPOWER" and name in ("mode2c3", "saved75e0", "flags140")):
                radix = "#x"
            if kind in ("MCTX", "MWORDS", "MSEED", "MGATE", "MLIST") and name in (
                    "offset", "sp170", "spf0", "flags140", "byte761d", "flags5f2"):
                radix = "#x"
            if kind == "FTHEAD" and name != "sample":
                radix = "#018x"
            if kind == "MSURFIO" and name in ("provider", "operation"):
                labels = (("unknown", "IOSurfaceRoot", "IOSurfaceRootUserClient",
                           "IOSurfaceUserClient", "RothkoMaliCsfService") if name=="provider" else
                          ("unknown", "IOFIND", "IOITER", "IOOPEN", "IOMETHOD"))
                fields.append(name+"="+(labels[value] if value < len(labels) else "unknown"))
            elif name == "target" and kind in IO_REQUESTS:
                fields.append("target=" + (IO_CLASSES[value] if value < len(IO_CLASSES) else "unknown"))
            elif kind == "APPLOOK" and name == "path":
                if not 0 < value < len(APP_PATHS):
                    raise ValueError("invalid migration path index")
                fields.append("path=" + APP_PATHS[value])
            elif kind == "APPEXEC" and name == "service":
                if not 0 < value < len(APP_IMAGES):
                    raise ValueError("invalid application image index")
                fields.append("service=" + APP_IMAGES[value])
            elif name == "role" and value < len(ROLES):
                fields.append("role=" + ROLES[value])
            elif kind == "APPCALL" and name == "error" and value == 0xffffffff:
                fields.append("error=pending")
            elif kind == "LIVE" and name == "threads" and value == 65535:
                fields.append("threads=unknown")
                break
            else:
                fields.append(f"{name}={value:{radix}}")
        if kind == "REGISTRY":
            registered = [n for i, n in enumerate(SERVICES) if words[2] & (1 << i)]
            fields.append("classes=" + (",".join(registered) or "-"))
        if kind == "SERVICES":
            for field, bits in (("active", words[2] & words[1]), ("unknown", ~words[1]),
                                ("no_match", words[1] & ~words[2])):
                found = [name for i, name in enumerate(SERVICES) if bits & (1 << i)]
                fields.append(field + "=" + (",".join(found) or "-"))
        if ticket and kind in ("WINDOW", "FTSEND", "MCOMMIT", "APPSTART", "CHILD", "APPEXEC", "APPLOOK", "GCLIENT"):
            fields.append(f"us32={ticket}")
        yield label + " " + " ".join(fields)
    while marker:
        yield media_hex(marker)
        marker = next(legacy, None)
    if tag == b"F44":
        missing = sorted(set(range(1, 82)) - parts)
        yield f"Cache parts with positive reads: {len(parts)}/81. Unobserved: {missing}"
    for name, tickets in pending.items():
        if tickets:
            yield f"{name} without logged reply: " + ", ".join(map(str, tickets))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmsg", type=Path)
    args = parser.parse_args()
    try:
        for line in decode(args.pmsg.read_bytes()):
            print(line)
    except ValueError as exc:
        parser.error(str(exc))
