// K70U development kernels only. No storage controller or firmware calls.
// Trace calls take scratch x9-x17. x0-x8, x18-x30, SP and NZCV survive except F04-F11 x28 as noted.
// 128-byte slots, with the original branch destination filled by f03_trace.py.
.text
#if defined(K70U_F05) || defined(K70U_F06) || defined(K70U_F07)
// New mapping at entry to each non-returning context. Neither can
// assume that the prior context's x28 persists across load_context.
.macro boot_point label, target=mapped_kernel
  mrs x17, nzcv
  adr x15, 1f
  adr x16, 2f
  b \target
1:
#ifdef K70U_F14
#ifdef K70U_F17
  .ifc \label,CLASS!
class_record:
  .endif
  .ifc \label,NAMES!
name_record:
  .endif
  .ifc \label,RESRC!
resource_record:
  .endif
  .ifc \label,WNAME!
wait_record:
  .endif
  .ifc \label,TOPLST
top_record:
  .endif
#endif
  .ifc \label,PANICK
panic_record:
  .endif
  .ifc \label,SYNCEX
sync_record:
  .endif
#endif
#ifdef K70U_F07
  .ascii "K70U-F07:\label\n"
#elif defined(K70U_F06)
  .ascii "K70U-F06:\label\n"
#else
  .ascii "K70U-F05:\label\n"
#endif
2:
  msr nzcv, x17
  .long 0x14000000
.endm
#ifdef K70U_F12
// Use a single aligned cell in this development kernel's verified
// __DATA alignment gap. Worker threads do not inherit the caller's x28.
.macro alias_cell
  adr x13, start_slots
  add x13, x13, #0x96d, lsl #12
  add x13, x13, #0xe80
.endm
start_slots:
#endif
#include "post_slots.inc"
#ifdef K70U_F14
// Only emit a relative location in the local development kernel's
// __TEXT_EXEC. Leave the original fault and panic paths intact.
panic_pc:
  sub x12, x6, #4
  adr x13, panic_label
  b emit_pc
sync_pc:
  ldr w12, [x19]
  cmp w12, #0x14
  b.eq skip
  ldr w12, [x19, #0x110]
  tst w12, #0xc
  b.eq skip
  ldr x12, [x19, #0x108]
  adr x13, sync_label
emit_pc:
  adr x14, start_slots
  sub x12, x12, x14
  movz x14, #0xf500
  movk x14, #0x3dd, lsl #16
  add x12, x12, x14
  movz x14, #0x3b6, lsl #16
  cmp x12, x14
  b.lo plain_record
  movz x14, #0x44c, lsl #16
  cmp x12, x14
  b.hs plain_record
  mov w15, #8
1:
  ldrb w14, [x13], #1
  strb w14, [x11], #1
  subs w15, w15, #1
  b.ne 1b
#ifdef K70U_F15
  // x1 is sleh_synchronous's ESR argument. Only retain EC (bits 31:26).
  adr x14, sync_label
  add x14, x14, #8
  cmp x13, x14
  b.ne 2f
  adr x13, digits
  ubfx x14, x1, #30, #2
  ldrb w14, [x13, x14]
  sturb w14, [x11, #-3]
  ubfx x14, x1, #26, #4
  ldrb w14, [x13, x14]
  sturb w14, [x11, #-2]
2:
#endif
  adr x13, digits
  mov x15, #24
1:
  lsr x14, x12, x15
  and x14, x14, #15
  ldrb w14, [x13, x14]
  strb w14, [x11], #1
  subs x15, x15, #4
  b.ge 1b
  mov w14, #10
  strb w14, [x11]
  b record_done
#ifdef K70U_F15
#ifdef K70U_F25
panic_label: .ascii "K70U25P:"
sync_label: .ascii "F25:S00:"
#elif defined(K70U_F24)
panic_label: .ascii "K70U24P:"
sync_label: .ascii "F24:S00:"
#elif defined(K70U_F20)
panic_label: .ascii "K70U20P:"
sync_label: .ascii "F20:S00:"
#elif defined(K70U_F19)
panic_label: .ascii "K70U19P:"
sync_label: .ascii "F19:S00:"
#elif defined(K70U_F18)
panic_label: .ascii "K70U18P:"
sync_label: .ascii "F18:S00:"
#elif defined(K70U_F17)
panic_label: .ascii "K70U17P:"
sync_label: .ascii "F17:S00:"
#elif defined(K70U_F16)
panic_label: .ascii "K70U16P:"
sync_label: .ascii "F16:S00:"
#else
panic_label: .ascii "K70U15P:"
sync_label: .ascii "F15:S00:"
#endif
#else
panic_label: .ascii "K70U14P:"
sync_label: .ascii "K70U14S:"
#endif
digits: .ascii "0123456789abcdef"
#endif
#ifndef K70U_F12
#ifdef K70U_F07
#ifdef K70U_F09
#ifdef K70U_F10
parent_mfree:
  ldr x14, [sp, #0x20]
  b checked_alias
#endif
parent_bsd:
  ldr x14, [sp, #0x90]
  b checked_alias
#endif
parent_kext:
  ldr x14, [sp, #0x130]
  b checked_alias
parent_ext:
  ldr x14, [sp, #0x10]
  b checked_alias
parent_builtin:
  ldr x14, [sp, #0x40]
  b checked_alias
#endif
#if defined(K70U_F06) || defined(K70U_F07)
// Nested routines use x28. Recover the parent's mapping from the
// saved register slot and check its physical translation before use.
parent_cpp:
  ldr x14, [sp]
  b checked_alias
parent_tree:
  ldr x14, [sp, #0xc0]
  b checked_alias
parent_uuid:
  ldr x14, [sp, #0xb0]
  b checked_alias
#endif
#endif
#else
#ifdef K70U_F04
// 64-byte slots for the VM transition. Only x28 (dead in the remaining
// non-returning arm_init path) holds the post-VM mapping across calls.
.macro vm_point label, target=translated, mode=call
  mrs x17, nzcv
  adr x15, 1f
  adr x16, 2f
  b \target
1:
  .ascii "K70U-F04:\label\n"
  .if (. - 1b) != 16
    .error "marker length"
  .endif
2:
  .ifc \mode,drop
  b remove_page
  .else
  nop
  .endif
  nop
  msr nzcv, x17
  .long 0x14000000
  .balign 64
.endm

start_slots:
vm_point MAPPED,install
vm_point VMINIT
vm_point VMENTR
vm_point VMPHYS
vm_point VMSEGS
vm_point VMFILE
vm_point VMPAGE
vm_point VMPROT
vm_point VMSORT
vm_point SWITCH,translated,drop
vm_point VMDONE,map_kernel
vm_point SERIAL,mapped_kernel
vm_point SEREND,mapped_kernel
vm_point KPRINT,mapped_kernel
vm_point CONSOL,mapped_kernel
vm_point CONEND,mapped_kernel
vm_point PEPOST,mapped_kernel
vm_point CPUPIO,mapped_kernel
vm_point TIMER!,mapped_kernel
vm_point FIQINI,mapped_kernel
vm_point FIQEND,mapped_kernel
vm_point MACHIN,mapped_kernel
vm_point CONFIG,mapped_kernel
vm_point KSTART,mapped_kernel
#else
.macro point label, mode=call
  mrs x17, nzcv
  adr x15, 1f
  adr x16, 2f
  .ifc \mode,map
  b install
  .else
  b translated
  .endif
1:
  .ascii "K70U-F03:\label\n"
  .if (. - 1b) != 16
    .error "marker length"
  .endif
2:
  .ifc \mode,drop
  b remove_page
  .endif
  .ifc \mode,low
  add x0, x20, x22
  .endif
  .ifc \mode,high
  mov x19, x0
  .endif
  b 3f
  .balign 64
3:
  msr nzcv, x17
  .long 0x14000000
  .balign 64
.endm

start_slots:
point MAPPED,map
point MMU-ON,low
point HIGHVA,high
point HEADER
point SIGNIN
point KCDONE
point PEINIT
point PEDONE
point TOPOIN
point CPUSET
point CLOCKD
point CPUINI
point CPUDON
point VMINIT,drop
#endif

// F02 established x25 as the first of 34 cleared pages. Require exactly
// two L2s, the cold path and an empty spare L3. Publish the L2 entry last.
install:
  mrs x9, CurrentEL
  cmp x9, #4
  b.ne skip
  mrs x9, sctlr_el1
  tst x9, #1
  b.ne skip
  tbnz x9, #2, skip
  cbnz x21, skip
  add x10, x25, #3, lsl #12
  cmp x2, x10
  b.ne skip
  add x10, x25, #2, lsl #12
  ldr x11, [x25, #8]
  orr x12, x10, #3
  cmp x11, x12
  b.ne skip
  ldr x11, [x10, #512]
  cbnz x11, skip
  add x11, x25, #4, lsl #12
  mov x12, #512
  mov x13, x11
1:
  ldr x14, [x13], #8
  cbnz x14, skip
  subs x12, x12, #1
  b.ne 1b
  // EL1 RW, UXN+PXN, nG, inner-shareable, MAIR[1] = normal non-cacheable.
  ldr x12, leaf
  str x12, [x11, #1920]
  dsb ishst
  orr x11, x11, #3
  str x11, [x10, #512]
  dsb sy
  adr x12, owner
  str x25, [x12]
  dsb sy
  b append
.balign 8
leaf:  .quad 0x00600000480f0f07
owner: .quad 0

// Never dereference an unverified alias. Preserve the old translation result.
translated:
  mrs x9, sctlr_el1
  tbz x9, #0, skip
  ldr x10, owner
  cbz x10, skip
  mrs x9, ttbr0_el1
  ubfx x9, x9, #0, #48
  cmp x9, x10
  b.ne skip
  mrs x12, par_el1
  mov x9, #0x480f0000
  at s1e1w, x9
  isb
  mrs x10, par_el1
  msr par_el1, x12
  tbnz x10, #0, skip
  ubfx x10, x10, #12, #36
  cmp x9, x10, lsl #12
  b.ne skip
append:
  mov x9, #0x480f0000
#endif
checked_address:
  ldr w10, [x9]
  movz w11, #0x4244
  movk w11, #0x4347, lsl #16
  cmp w10, w11
  b.ne skip
  ldr w10, [x9,#4]
  ldr w11, [x9,#8]
  cmp w10, w11
  b.ne skip
  cmp w10, #4068
  b.hi skip
  add x11, x9, x10
  add x11, x11, #12
#ifdef K70U_F14
#ifdef K70U_F17
  // Observe the framework's public match inputs only during top-level
  // publication. No object fields, register dumps or persistent storage.
  adr x12, class_record
  cmp x15, x12
  b.eq match_input
  adr x12, name_record
  cmp x15, x12
  b.eq match_input
  adr x12, resource_record
  cmp x15, x12
  b.eq match_input
  adr x12, wait_record
  cmp x15, x12
  b.eq match_input
#endif
  adr x12, panic_record
  cmp x15, x12
  b.eq panic_pc
#if !defined(K70U_F19) && !defined(K70U_F20)
  adr x12, sync_record
  cmp x15, x12
  b.eq sync_pc
#endif
plain_record:
#endif
  mov w12, #16
1:
  ldrb w13, [x15], #1
  strb w13, [x11], #1
  subs w12, w12, #1
  b.ne 1b
record_done:
  dsb sy
  add w10, w10, #16
  str w10, [x9,#4]
  str w10, [x9,#8]
  dsb sy
skip:
  br x16
#ifdef K70U_F17
match_input:
  cmp w10, #4052
  b.hi skip
  // Walk only complete records, backwards from the checked append point.
  mov x12, x11
  ldrb w11, [x15, #9]
1:
  add x14, x9, #28
  cmp x12, x14
  b.lo skip
  sub x12, x12, #16
  // The pmsg body starts at +12 and need not be 64-bit aligned.
  adr x13, top_record
  .irp offset,9,10,11,12,13,14,7,6,5,4,3,2,1,0,8,15
    ldrb w14, [x12, #\offset]
    ldrb w15, [x13, #\offset]
    cmp w14, w15
    b.ne 1b
  .endr
  mov w12, w11 // C, N, R or W
  add x11, x9, x10
  add x11, x11, #12
  mov x13, x0
  cmp w12, #'W'
  b.ne 2f
  add x14, sp, #0x70
  cmp x1, x14
  b.ne skip
  add x13, x1, #9 // after Waiting_'
2:
  cbz x13, skip
  strb w12, [x11], #1
  mov w14, #'1'
  strb w14, [x11], #1
#ifdef K70U_F19
  mov w14, #'9'
#else
  mov w14, #'7'
#endif
  strb w14, [x11], #1
  mov w14, #':'
  strb w14, [x11], #1
  mov w15, #27
3:
  ldrb w12, [x13], #1
  sub w14, w12, #'0'
  cmp w14, #9
  b.ls 4f
  orr w14, w12, #32
  sub w14, w14, #'a'
  cmp w14, #25
  b.ls 4f
  cmp w12, #'_'
  b.eq 4f
  cmp w12, #'-'
  b.eq 4f
  cmp w12, #'.'
  b.ne 5f
4:
  strb w12, [x11], #1
  subs w15, w15, #1
  b.ne 3b
  b 6f
5:
  mov w12, #32
  strb w12, [x11], #1
  subs w15, w15, #1
  b.ne 5b
6:
  mov w12, #10
  strb w12, [x11]
  add w10, w10, #16
  b record_done
#endif

#if !defined(K70U_F05) && !defined(K70U_F06) && !defined(K70U_F07)
// Before arm_vm_init (F03) or its TTBR switch (F04), remove our temporary
// entry from the same bootstrap root. Access the tables via their high VA.
remove_page:
  ldr x10, owner
  cbz x10, finish
  mrs x9, ttbr0_el1
  ubfx x9, x9, #0, #48
  cmp x9, x10
  b.ne finish
  adr x9, start_slots
  ldr x11, root_delta
  sub x9, x9, x11
  add x11, x9, #2, lsl #12
  add x12, x9, #4, lsl #12
  add x13, x10, #4, lsl #12
  orr x13, x13, #3
  ldr x14, [x11, #512]
  cmp x13, x14
  b.ne finish
  ldr x13, [x12, #1920]
  ldr x14, leaf
  cmp x13, x14
  b.ne finish
  str xzr, [x11, #512]
  dsb ishst
  mov x13, #0x480f0000
  lsr x13, x13, #12
  tlbi vaae1is, x13
  dsb ish
  isb
  str xzr, [x12, #1920]
  dsb ishst
finish:
  add x16, x16, #4
  br x16
.balign 8
root_delta: .quad (0x3ddf500 - 0xdf7000)
#endif
#if defined(K70U_F04) || defined(K70U_F05) || defined(K70U_F06) || defined(K70U_F07)
// XNU ml_io_map runs only after arm_vm_init. Keep its one-page IO
// mapping for the rest of this diagnostic boot, as io_map requires.
#ifdef K70U_F24
// At the successful mdevadd printf only. Check the page count and both
// translations against DarwinBoot's reserved RAMDisk before a header read.
memory_header:
  cmp w20, #1, lsl #12
  b.ne mapped_kernel
  lsl x10, x21, #12
  adr x13, start_slots
  mrs x12, par_el1
  at s1e1r, x13
  isb
  mrs x9, par_el1
  at s1e1r, x10
  isb
  mrs x11, par_el1
  msr par_el1, x12
  tbnz x9, #0, mapped_kernel
  tbnz x11, #0, mapped_kernel
  ubfx x9, x9, #12, #40
  ubfx x11, x11, #12, #40
  sub x11, x11, x9
  mov x9, #0x1b55
  cmp x11, x9
  b.ne mapped_kernel
  ldr w9, [x10, #32]
  movz w11, #0x584e
  movk w11, #0x4253, lsl #16
  cmp w9, w11
  b.ne mapped_kernel
  ldr w9, [x10, #36]
  cmp w9, #1, lsl #12
  b.ne mapped_kernel
  ldr x9, [x10, #40]
  cmp x9, #1, lsl #12
  b.ne mapped_kernel
  adr x15, memory_label
  b mapped_kernel
memory_label: .ascii "K70U-F24:MDNXSB\n"
#endif
#ifdef K70U_F25
// Compare only until the first mismatch or terminator. x0 is the same
// input string that the original call consumes. Unlisted names emit nothing.
watch_MODNAM:
  adr x9, table_MODNAM
  b watch_row
watch_CLSNAM:
  adr x9, table_CLSNAM
watch_row:
  cbz x0, skip
  ldrb w10, [x9]
  cbz w10, skip
  add x15, x9, #1
  add x11, x9, #17
  add x9, x9, x10
  mov x12, x0
watch_compare:
  ldrb w13, [x11], #1
  ldrb w14, [x12], #1
  cmp w13, w14
  b.ne watch_row
  cbnz w13, watch_compare
  b mapped_kernel
#include "storage.inc"
.balign 4
#endif
.org 0x880, 0
map_kernel:
  hint #27                     // pacibsp
  sub sp, sp, #112
  stp x0, x1, [sp]
  stp x2, x3, [sp,#16]
  stp x4, x5, [sp,#32]
  stp x6, x7, [sp,#48]
  stp x8, x15, [sp,#64]
  stp x16, x17, [sp,#80]
  stp x29, x30, [sp,#96]
  add x29, sp, #96
  mov x0, #0x480f0000
  mov x1, #4096
  .long 0x94000000            // packer resolves BL ml_io_map
#ifdef K70U_F12
  alias_cell
  stlr x0, [x13]
#else
  mov x28, x0
#endif
  ldp x0, x1, [sp]
  ldp x2, x3, [sp,#16]
  ldp x4, x5, [sp,#32]
  ldp x6, x7, [sp,#48]
  ldp x8, x15, [sp,#64]
  ldp x16, x17, [sp,#80]
  ldp x29, x30, [sp,#96]
  add sp, sp, #112
  hint #31                     // autibsp
mapped_kernel:
#ifdef K70U_F12
  alias_cell
  ldar x14, [x13]
#else
  mov x14, x28
#endif
checked_alias:
  cbz x14, skip
  tst x14, #4095
  b.ne skip
  mrs x12, par_el1
  at s1e1w, x14
  isb
  mrs x10, par_el1
  msr par_el1, x12
  tbnz x10, #0, skip
  ubfx x10, x10, #12, #36
  mov x9, #0x480f0000
  cmp x9, x10, lsl #12
  b.ne skip
  mov x9, x14
  b checked_address
#endif
.org 0xa00, 0
