// SPDX-License-Identifier: BSD-2-Clause-Patent
// Diagnostic return path for the K70U 4 KiB native-only arm64e kernel.
// Runs in the decompressed Image. No stack, disk access, MMIO or reset.
// LAB_NATIVE executes the kernel's own stack-using prologue and vector.
.section .text,"ax",%progbits
#if defined(LAB_LOGO) || defined(LAB_CLOCK)
#define LAB_PLATFORM 1
#endif
#ifdef LAB_PLATFORM
#define LAB_NATIVE 1
#endif
#if defined(LAB_TABLES) && !defined(LAB_BANNER)
#error LAB_TABLES requires LAB_BANNER
#endif
#if defined(LAB_TRANSLATE) && !defined(LAB_TABLES)
#error LAB_TRANSLATE requires LAB_TABLES
#endif
#if defined(LAB_VECTOR) && !defined(LAB_TRANSLATE)
#error LAB_VECTOR requires LAB_TRANSLATE
#endif
#if defined(LAB_NATIVE) && (!defined(LAB_TRANSLATE) || defined(LAB_VECTOR))
#error LAB_NATIVE requires translation and the native vector
#endif
start:
  mov   x27, x0
  adr   x19, start
  mov   x8, #0x42400000
  cmp   x19, x8
  b.ne  linux_return
#ifdef LAB_BANNER
  // The lab packer reserves the last 28 bytes before the banner newline.
  // Confirm every byte before the first store. No firmware or initrd writes.
  movz  x28, #0xee81
  movk  x28, #0x412d, lsl #16
  adr   x13, token
  mov   x14, #0
banner_match:
  ldrb  w15, [x28, x14]
  ldrb  w16, [x13, x14]
  cmp   w15, w16
  b.ne  linux_return
  add   x14, x14, #1
  cmp   x14, #28
  b.lo  banner_match
  add   x28, x28, #18
  mov   w9, #'D'
  sturb w9, [x28, #-2]
  mov   x8, #0x47c80000
  cmp   x0, x8
  b.ne  linux_return
  mov   w9, #'E'
  sturb w9, [x28, #-2]
#else
  // The lab initrd includes a literal mailbox. Never write to storage.
  tst   x0, #7
  b.ne  linux_return
  mov   x8, #0x47c80000
  cmp   x0, x8
  b.ne  linux_return
  ldp   w8, w9, [x0]
  rev   w8, w8
  rev   w9, w9
  mov   w10, #0xfeed
  movk  w10, #0xd00d, lsl #16
  cmp   w8, w10
  b.ne  linux_return
  cmp   w9, #64
  b.lo  linux_return
  cmp   w9, #0x400000
  b.hi  linux_return
  // The FDT supplies the actual initrd bounds. Keep the structure bounds
  // in x10 and x12 for the bounded property lookup below.
  ldr   w10, [x0, #8]
  rev   w10, w10
  ldr   w11, [x0, #36]
  rev   w11, w11
  cmp   w10, #40
  b.lo  linux_return
  cmp   w11, #24
  b.lo  linux_return
  add   x12, x10, x11
  cmp   x12, x9
  b.hi  linux_return
  add   x10, x0, x10
  add   x12, x0, x12
  b     find_initrd
mailbox:
  sub   x12, x12, #24
  adr   x13, token
  mov   x28, xzr
scan:
  ldrb  w14, [x10]
  cmp   w14, #'k'
  b.ne  next_byte
  mov   x14, xzr
compare:
  ldrb  w15, [x10, x14]
  ldrb  w16, [x13, x14]
  cmp   w15, w16
  b.ne  next_byte
  add   x14, x14, #1
  cmp   x14, #24
  b.lo  compare
  cbnz  x28, linux_return
  add   x28, x10, #16
next_byte:
  add   x10, x10, #1
  cmp   x10, x12
  b.ls  scan
  cbz   x28, linux_return
#endif
  mrs   x8, CurrentEL
  cmp   x8, #4
  b.eq  ready
  cmp   x8, #8
  b.ne  linux_return
ready:
  mrs   x9, sctlr_el1
  cmp   x8, #8
  b.ne  check_mmu
  mrs   x9, sctlr_el2
check_mmu:
#ifdef LAB_BANNER
  mov   w10, #'M'
  sturb w10, [x28, #-2]
#endif
  tbnz  x9, #0, linux_return
  // x0 now points at boot_args. The native entry uses x20-x26.
  mrs   x17, daif
  mrs   x16, vbar_el1
#ifdef LAB_TABLES
  // Only the EL1h path uses these banked stack pointers.
  cmp   x8, #4
  b.ne  linux_return
#ifdef LAB_TRANSLATE
  // Enter from an uncached, identity-addressable context.
  tbnz  x9, #2, linux_return
  tbnz  x9, #19, linux_return
#endif
  mrs   x9, spsel
  cbz   x9, linux_return
  msr   daifset, #15
  mov   x7, sp
  mrs   x8, sp_el0
  mrs   x9, tpidrro_el0
  mrs   x10, tpidr_el0
  add   x29, x19, #0x3000
  stp   x9, x10, [x29]
#ifdef LAB_TRANSLATE
  mrs   x9, tcr_el1
  mrs   x10, mair_el1
  stp   x9, x10, [x29, #16]
  mrs   x9, ttbr0_el1
  mrs   x10, ttbr1_el1
  stp   x9, x10, [x29, #32]
#ifdef LAB_NATIVE
  stp   x7, x8, [x29, #48]
  stp   x16, x17, [x29, #64]
  stp   x27, x28, [x29, #80]
  mrs   x9, sctlr_el1
  mrs   x10, cpacr_el1
  stp   x9, x10, [x29, #96]
  mrs   x9, tpidr_el1
  str   x9, [x29, #112]
#ifdef LAB_CLOCK
  mrs   x9, contextidr_el1
  str   x9, [x29, #120]
#endif
#endif
#endif
#endif
  add   x0, x19, #0x1000
#ifdef LAB_BANNER
  mov   w10, #'J'
  sturb w10, [x28, #-2]
  dc    cvac, x28
  dsb   sy
#endif
  b     xnu_entry_branch

.org 0x200
#ifndef LAB_NATIVE
after_args:
  // Reached only via the diagnostic branch in the loaded XNU startup code.
#ifdef LAB_TRANSLATE
  adr   x19, start
#endif
#ifdef LAB_TABLES
  msr   spsel, #1
  mov   sp, x7
  msr   sp_el0, x8
  ldp   x9, x10, [x29]
  msr   tpidrro_el0, x9
  msr   tpidr_el0, x10
#endif
  msr   vbar_el1, x16
  isb
#ifndef LAB_TRANSLATE
  msr   daif, x17
#endif
#ifdef LAB_BANNER
  mov   w10, #'R'
  sturb w10, [x28, #-2]
#endif
  add   x8, x19, #0x1000
  cmp   x20, x8
  b.ne  failed_check
  cbnz  x21, failed_check
  ldp   x9, x10, [x8, #8]
  cmp   x22, x9
  b.ne  failed_check
  cmp   x23, x10
  b.ne  failed_check
  ldr   x9, [x8, #24]
  cmp   x24, x9
  b.ne  failed_check
  ldr   x9, [x8, #0x470]
  cmp   x26, x9
  b.ne  failed_check
#ifdef LAB_TABLES
  b     check_tables
#endif
#endif
#ifdef LAB_TABLES
table_done:
#else
  // Export the actual XNU ADRP result with CurrentEL in the low nibble.
  mrs   x9, CurrentEL
  orr   x9, x25, x9, lsr #2
#endif
  adr   x10, digits
  mov   x11, #8
hex_loop:
  and   x12, x9, #15
  ldrb  w12, [x10, x12]
  sub   x11, x11, #1
  strb  w12, [x28, x11]
  lsr   x9, x9, #4
  cbnz  x11, hex_loop
#ifdef LAB_BANNER
#ifdef LAB_TRANSLATE
  mov   w10, w6
#elif defined(LAB_TABLES)
  mov   w10, #'T'
#else
  mov   w10, #'X'
#endif
  sturb w10, [x28, #-2]
#endif
  dc    cvac, x28
  add   x9, x28, #7
  dc    cvac, x9
  dsb   sy
#ifdef LAB_TRANSLATE
  b     linux_return
#ifndef LAB_NATIVE
failed_check:
  b     restore_failed
#endif
#else
failed_check:
#endif
linux_return:
  mov   x0, x27
  mov   x1, xzr
  mov   x2, xzr
  mov   x3, xzr
  b     linux_entry_branch

.balign 8
digits:
  .ascii "0123456789abcdef"
.org 0x300
token:
#ifdef LAB_BANNER
  .ascii "K70U-XNU 000000:0:pending!  "
#else
  .ascii "k70u.xnu=000000:pending!"
#endif
.org 0x320
xnu_entry_branch:
  .long 0
linux_entry_branch:
  .long 0
#ifdef LAB_TABLES
  .ascii "PT12"
#ifdef LAB_TRANSLATE
  .ascii "MMU1"
#ifdef LAB_NATIVE
#ifdef LAB_PLATFORM
#ifdef LAB_LOGO
  .ascii "LOG1"
#elif defined(LAB_CLOCK)
  .ascii "CLK1"
#else
  .ascii "PE01"
#endif
#else
  .ascii "NAT1"
#endif
#endif
#ifdef LAB_VECTOR
  .ascii "SVC1"
#endif
#endif
.org 0x340
#ifndef LAB_NATIVE
check_tables:
  mov   w10, #'L'
  sturb w10, [x28, #-2]
  movz  x9, #0x7000
  movk  x9, #0x425b, lsl #16
  cmp   x25, x9
  b.ne  failed_check
  ldr   x10, [x25, #8]
  add   x11, x25, #0x2000
  add   x11, x11, #3
  cmp   x10, x11
  b.ne  failed_check
  ldr   x10, [x25, #0x1600]
  add   x11, x11, #0x1000
  cmp   x10, x11
  b.ne  failed_check
  mov   w10, #'B'
  sturb w10, [x28, #-2]
  add   x10, x25, #0x2000
  add   x10, x10, #0x90
  add   x11, x25, #0x3000
  add   x11, x11, #0x1c0
  movz  x12, #0x601
  movk  x12, #0x4240, lsl #16
  movk  x12, #0x40, lsl #48
  mov   x13, #12
block_pair:
  ldr   x14, [x10], #8
  ldr   x9, [x11], #8
  cmp   x14, x12
  b.ne  failed_check
  cmp   x9, x12
  b.ne  failed_check
  add   x12, x12, #0x200000
  subs  x13, x13, #1
  b.ne  block_pair
  ldr   x12, [x10]
  cbnz  x12, failed_check
  ldr   x12, [x11]
  cbnz  x12, failed_check
#ifdef LAB_TRANSLATE
  b     translate
#else
  // Return the low 32 bits of the final high-half descriptor.
  b     table_done
#endif
#ifdef LAB_TRANSLATE
.org 0x480
translate:
  mov   w10, #'C'
  sturb w10, [x28, #-2]
  dsb   sy
  isb
  mrs   x10, ttbr0_el1
  cmp   x10, x25
  b.ne  restore_failed
  mrs   x10, ttbr1_el1
  add   x11, x25, #0x1000
  cmp   x10, x11
  b.ne  restore_failed
  mrs   x10, tcr_el1
  movz  w11, #0x251a
  movk  w11, #0xa51a, lsl #16
  cmp   w10, w11
  b.ne  restore_failed
  mrs   x10, mair_el1
  and   x10, x10, #0xff
  cmp   x10, #0xff
  b.ne  restore_failed
  mov   w10, #'V'
  sturb w10, [x28, #-2]
  adr   x11, vectors
  msr   vbar_el1, x11
  isb
  mrs   x4, sctlr_el1
  adr   x5, low_pc
  adr   x14, high_pc
  sub   x14, x14, x23
  add   x14, x14, x22
  mov   x6, #0
  orr   x10, x4, #1
  dsb   sy
  msr   sctlr_el1, x10
  isb
  br    x14
low_pc:
#ifdef LAB_VECTOR
  adr   x11, vectors
  msr   vbar_el1, x11
  isb
#endif
  dsb   sy
  msr   sctlr_el1, x4
  isb
#ifdef LAB_VECTOR
  cmp   x6, #'S'
#else
  cmp   x6, #'H'
#endif
  b.ne  restore_result
  cmp   x9, x14
  b.ne  restore_failed
  tbz   x10, #0, restore_failed
  ldr   w11, [x23]
  cmp   w11, w12
  b.ne  restore_failed
#ifdef LAB_VECTOR
  mov   x9, x13
#else
  and   x10, x10, #1
  orr   x9, x9, x10
#endif
  b     restore_result
sync_fault:
  mrs   x9, esr_el1
  mov   w6, #'F'
#ifdef LAB_VECTOR
  br    x5
#else
  b     low_pc
#endif
restore_failed:
  mov   x6, #0
#endif
#endif
#ifdef LAB_TRANSLATE
restore_result:
  dsb   sy
  ldp   x10, x11, [x29, #32]
  msr   ttbr0_el1, x10
  msr   ttbr1_el1, x11
  ldp   x10, x11, [x29, #16]
  msr   tcr_el1, x10
  msr   mair_el1, x11
  msr   vbar_el1, x16
  isb
  tlbi  vmalle1
  dsb   sy
  isb
  msr   daif, x17
  cbz   x6, linux_return
  b     table_done
.org 0x680
#ifdef LAB_PLATFORM
#ifdef LAB_CLOCK
  // arm_init has installed the first thread and returned from rtclock_early_init.
  adr   x15, start
  mov   w6, #'T'
  add   x10, x15, #0x1d9, lsl #12
  add   x10, x10, #0xa60
  ldp   w8, w9, [x10]
  ldr   w11, [x10, #12]
  lsl   w9, w9, #24
  orr   w9, w9, w11, lsl #16
  cmp   w8, #2
  b.ne  platform_out
  ldr   x12, [x10, #40]
  sub   x13, x12, x15
  cmp   x13, #0x180, lsl #12
  b.lo  platform_out
  cmp   x13, #0x200, lsl #12
  b.hs  platform_out
  tst   x12, #7
  b.ne  platform_out
  ldr   w12, [x12]
  cmp   w12, #8
  b.hs  platform_out
  orr   w9, w9, w12, lsl #8
  mov   w6, #'B'
  add   x11, x15, #0xc7e, lsl #12
  add   x11, x11, #0xf60
  cmp   x19, x11
  b.ne  platform_out
  ldrh  w11, [x19]
  cmp   w11, w12
  b.ne  platform_out
  add   x11, x15, #0xcf3, lsl #12
  add   x11, x11, #0xbb8
  add   x11, x11, x12, lsl #4
  ldr   x11, [x11, #8]
  cmp   x11, x19
  b.ne  platform_out
  mrs   x11, tpidr_el1
  cmp   x11, x20
  b.ne  platform_out
  ldr   x11, [x19, #0x30]
  cmp   x11, x20
  b.ne  platform_out
  mov   w6, #'R'
  add   x11, x15, #0xd40, lsl #12
  ldr   w11, [x11, #0x310]
  movz  w12, #0x4240
  movk  w12, #0xf, lsl #16
  udiv  w13, w11, w12
  and   w13, w13, #255
  orr   w9, w9, w13
  movz  w12, #0x5d40
  movk  w12, #0xc6, lsl #16
  cmp   w11, w12
  b.ne  platform_out
  mov   w6, #'K'
#else
  // PE_init_platform(FALSE, BootArgs) just returned.
  mov   w6, #'A'
  mov   x9, x20
  adr   x15, start
  add   x10, x15, #0x1b5, lsl #12
  add   x11, x10, #0x338
  cmp   x20, x11
  b.ne  platform_out
  ldr   x11, [x10, #0x7b8]
  cmp   x11, x20
  b.ne  platform_out
  add   x11, x15, #0x1000
  mov   x12, x20
  mov   x13, #0x90
1:
  ldr   x7, [x11], #8
  ldr   x8, [x12], #8
  cmp   x7, x8
  b.ne  platform_out
  subs  x13, x13, #1
  b.ne  1b
  mov   w6, #'D'
  add   x10, x15, #0x264, lsl #12
  ldr   w11, [x10, #0xc58]
  cmp   w11, #1
  b.ne  platform_out
  ldr   x11, [x10, #0xcf8]
  cmp   x11, x20
  b.ne  platform_out
  ldr   x9, [x10, #0x878]
  ldr   x11, [x10, #0xcf0]
  cmp   x11, x9
  b.ne  platform_out
  ldr   x11, [x20, #96]
  cmp   x11, x9
  b.ne  platform_out
  ldr   x12, [x10, #0x880]
  ldr   w11, [x20, #104]
  cmp   x11, x12
  b.ne  platform_out
  ldr   w11, [x10, #0xd00]
  cmp   x11, x12
  b.ne  platform_out
  add   x12, x9, x12
  ldr   x11, [x10, #0x888]
  cmp   x11, x12
  b.ne  platform_out
  ldr   w11, [x10, #0x890]
  cmp   w11, #1
  b.ne  platform_out
  orr   x9, x9, x11
  mov   w6, #'P'
#endif
platform_out:
  // Native fixups and platform setup write many pages. Flush the entire
  // bounded kernel mapping before switching back to uncached Linux entry.
  add   x11, x15, #0x4000
  add   x10, x15, #0xc00, lsl #12
  add   x10, x10, #0xc00, lsl #12
  mrs   x12, ctr_el0
  ubfx  x12, x12, #16, #4
  mov   x13, #4
  lsl   x13, x13, x12
2:
  dc    civac, x11
  add   x11, x11, x13
  cmp   x11, x10
  b.lo  2b
#elif defined(LAB_NATIVE)
// Enter after arm_init loads _mh_execute_header.flags, with SP_EL0 active.
native_frame:
  mov   w6, #'C'
  mov   x9, x29
  adr   x11, start
  tbz   x11, #63, native_out
  add   x12, x11, #0x1000
  cmp   x19, x12
  b.ne  native_out
  ldr   x12, [x19, #16]
  movz  x14, #0x4000
  movk  x14, #0x4240, lsl #16
  cmp   x12, x14
  b.ne  native_out
  add   x12, x11, #0x4000
  cmp   x22, x12
  b.ne  native_out
  ldr   w12, [x22, #24]
  cmp   w8, w12
  b.ne  native_out
  add   x12, x11, #0xe54, lsl #12
  sub   x12, x12, #16
  cmp   x29, x12
  b.ne  native_out
  add   x12, sp, #0xc0
  cmp   x29, x12
  b.ne  native_out
  mrs   x12, spsel
  cbnz  x12, native_out
  mrs   x12, vbar_el1
  add   x14, x11, #0x549, lsl #12
  cmp   x12, x14
  b.ne  native_out
  mov   x13, #0
  svc   #0x7206
resume_native:
  movz  w11, #0x7206
  movk  w11, #0x5600, lsl #16
  cmp   w13, w11
  b.ne  native_fault
  mrs   x12, sctlr_el1
  and   x12, x12, #1
  orr   x9, x29, x12
  mov   w6, #'N'
  b     native_out
.org 0x800
// XNU has already restored x0/x1 on the EL1t synchronous vector path.
native_sync:
  mrs   x13, esr_el1
  mrs   x1, elr_el1
  adr   x2, resume_native
  cmp   x1, x2
  b.ne  native_fault
  mrs   x1, spsr_el1
  and   x1, x1, #15
  cmp   x1, #4
  b.ne  native_fault
  adr   x2, start
  add   x2, x2, #0xe5c, lsl #12
  cmp   sp, x2
  b.ne  native_fault
  eret
native_fault:
  mov   w6, #'F'
  mrs   x9, esr_el1
native_out:
  // Only the C frame and exception pair were written with caches enabled.
  adr   x15, start
  add   x10, x15, #0xe54, lsl #12
  sub   x11, x10, #0xd0
1:
  dc    civac, x11
  add   x11, x11, #16
  cmp   x11, x10
  b.lo  1b
  add   x10, x10, #0x8000
  sub   x10, x10, #16
  dc    civac, x10
#endif
#ifdef LAB_NATIVE
  dsb   sy
  add   x15, x15, #0x3000
  ldr   x4, [x15, #96]
  adr   x5, native_low
  sub   x5, x5, x15
  mov   x29, #0x42400000
  add   x29, x29, #0x3000
  add   x5, x5, x29
  br    x5
native_low:
  dsb   sy
  msr   sctlr_el1, x4
  isb
  msr   spsel, #1
#ifdef LAB_LOGO
  // Only a successful native platform return can enter the RAM renderer.
  cmp   w6, #'P'
  b.ne  skip_logo
  add   sp, x29, #0x1000
  ldr   x0, [x29, #80]
  movz  x1, #0x5338
  movk  x1, #0x425b, lsl #16
  mov   x2, #0x43be0000
  mov   x12, #0x43bd0000
  blr   x12
  mov   w9, w0
  cmp   w0, #3
  mov   w6, #'F'
  b.lo  skip_logo
  mov   w6, #'L'
skip_logo:
#endif
  ldp   x7, x8, [x29, #48]
  mov   sp, x7
  msr   sp_el0, x8
  ldp   x16, x17, [x29, #64]
  ldp   x27, x28, [x29, #80]
  ldp   x10, x11, [x29]
  msr   tpidrro_el0, x10
  msr   tpidr_el0, x11
  ldp   x10, x11, [x29, #104]
  msr   cpacr_el1, x10
  msr   tpidr_el1, x11
#ifdef LAB_CLOCK
  ldr   x10, [x29, #120]
  msr   contextidr_el1, x10
#endif
  b     restore_result
#else
high_pc:
  adr   x9, high_pc
  mrs   x10, sctlr_el1
  ldr   w12, [x22]
#ifdef LAB_VECTOR
  adr   x11, vectors
  msr   vbar_el1, x11
  isb
  mov   x13, #0
  svc   #0x7205
resume_svc:
  movz  w11, #0x7205
  movk  w11, #0x5600, lsl #16
  cmp   w13, w11
  b.ne  sync_fault
  mov   w6, #'S'
  br    x5
.org 0x700
check_svc:
  mrs   x13, esr_el1
  mrs   x1, elr_el1
  adr   x2, resume_svc
  cmp   x1, x2
  b.ne  sync_fault
  mrs   x1, spsr_el1
  and   x1, x1, #15
  cmp   x1, #5
  b.ne  sync_fault
  mrs   x1, vbar_el1
  adr   x2, vectors
  cmp   x1, x2
  b.ne  sync_fault
  tbnz  x1, #63, resume_high
  b     sync_fault
resume_high:
  eret
#else
  mov   w6, #'H'
  br    x5
#endif
.org 0x800
vectors:
#ifdef LAB_VECTOR
  .rept 4
  b     sync_fault
  .space 124
  .endr
  b     check_svc
  .space 124
  .rept 11
#else
  .rept 16
#endif
  b     sync_fault
  .space 124
  .endr
#endif
#endif
#endif

#ifndef LAB_BANNER
.org 0x340
find_initrd:
  // K70U passes 32-bit initrd cells. Accept only one of each, and only
  // within the independently reserved 113 MiB incoming initrd window.
  ldr   w1, [x0, #12]
  ldr   w2, [x0, #32]
  rev   w1, w1
  rev   w2, w2
  add   x3, x1, x2
  cmp   x3, x9
  b.hi  linux_return
  add   x1, x0, x1
  cmp   x1, x12
  b.lo  linux_return
  mov   x4, xzr
  mov   x5, xzr
  mov   x6, x10
  sub   x7, x12, #16
  tst   x6, #3
  b.ne  linux_return
prop:
  ldp   w8, w9, [x6]
  rev   w8, w8
  rev   w9, w9
  cmp   w8, #3
  b.ne  advance
  cmp   w9, #4
  b.ne  advance
  ldp   w8, w9, [x6, #8]
  rev   w8, w8
  rev   w9, w9
  add   x11, x8, #17
  cmp   x11, x2
  b.hi  advance
  add   x8, x1, x8
  adr   x13, start_name
  mov   x14, xzr
match_name:
  ldrb  w15, [x8, x14]
  ldrb  w16, [x13, x14]
  cmp   w15, w16
  b.ne  advance
  add   x14, x14, #1
  cmp   x14, #13
  b.lo  match_name
  ldrb  w15, [x8, #13]
  cmp   w15, #'e'
  b.eq  end_name_check
  add   x11, x11, #2
  cmp   x11, x2
  b.hi  advance
  ldrb  w15, [x8, x14]
  cmp   w15, #'s'
  b.ne  advance
  add   x14, x14, #1
  b     match_tail
end_name_check:
  adr   x13, end_name
match_tail:
  ldrb  w15, [x8, x14]
  ldrb  w16, [x13, x14]
  cmp   w15, w16
  b.ne  advance
  add   x14, x14, #1
  cbnz  w15, match_tail
  cbz   w9, linux_return
  cmp   x14, #19
  b.ne  got_end
  cbnz  x4, linux_return
  mov   x4, x9
  b     advance
got_end:
  cbnz  x5, linux_return
  mov   x5, x9
advance:
  add   x6, x6, #4
  cmp   x6, x7
  b.ls  prop
  mov   x6, #0x66f00000
  cmp   x4, x6
  b.ne  linux_return
  mov   x6, #0x6e000000
  cmp   x5, x6
  b.hi  linux_return
  add   x6, x4, #0x10, lsl #12
  cmp   x5, x6
  b.lo  linux_return
  sub   x10, x5, #0x10, lsl #12
  mov   x12, x5
  b     mailbox
start_name:
  .asciz "linux,initrd-start"
end_name:
  .asciz "linux,initrd-end"
#endif
.org 4096,0
