// SPDX-License-Identifier: BSD-2-Clause-Patent
// Diagnostic return path for the K70U 4 KiB native-only arm64e kernel.
// Runs in the decompressed Image. No stack, disk access, MMIO or reset.
.section .text,"ax",%progbits
start:
  mov   x27, x0
  adr   x19, start
  mov   x8, #0x42400000
  cmp   x19, x8
  b.ne  linux_return
  // The probe only runs when a Linux command-line placeholder was supplied.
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
  // Scan the FDT structure block only, byte by byte. The marker is 24 bytes.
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
  tbnz  x9, #0, linux_return
  // x0 now points at boot_args. The native entry uses x20-x26.
  mrs   x17, daif
  mrs   x16, vbar_el1
  add   x0, x19, #0x1000
  b     xnu_entry_branch

.org 0x200
after_args:
  // Reached only via the diagnostic branch in the loaded XNU startup code.
  msr   vbar_el1, x16
  isb
  msr   daif, x17
  add   x8, x19, #0x1000
  cmp   x20, x8
  b.ne  linux_return
  cbnz  x21, linux_return
  ldp   x9, x10, [x8, #8]
  cmp   x22, x9
  b.ne  linux_return
  cmp   x23, x10
  b.ne  linux_return
  ldr   x9, [x8, #24]
  cmp   x24, x9
  b.ne  linux_return
  ldr   x9, [x8, #0x470]
  cmp   x26, x9
  b.ne  linux_return
  // Export the actual XNU ADRP result with CurrentEL in the low nibble.
  mrs   x9, CurrentEL
  orr   x9, x25, x9, lsr #2
  adr   x10, digits
  mov   x11, #8
hex_loop:
  and   x12, x9, #15
  ldrb  w12, [x10, x12]
  sub   x11, x11, #1
  strb  w12, [x28, x11]
  lsr   x9, x9, #4
  cbnz  x11, hex_loop
  dc    cvac, x28
  add   x9, x28, #7
  dc    cvac, x9
  dsb   sy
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
  .ascii "k70u.xnu=000000:pending!"
.org 0x320
xnu_entry_branch:
  .long 0
linux_entry_branch:
  .long 0
.org 4096,0
