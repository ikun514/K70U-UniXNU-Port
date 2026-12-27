// K70U F02. Two checkpoints in the project-built 3af42b1 primary path.
// x0, x1 and x9-x12 are scratch here. The cold path redefines them.
// No stack or platform registers are written. Never initialize, wrap or
// discard a pmsg ring. Skip an unknown, full or inconsistent ring.
.text
.macro record label
  mrs x9, nzcv
  mrs x0, CurrentEL
  cmp x0, #4
  b.ne 3f
  mrs x0, sctlr_el1
  tbnz x0, #0, 3f
  tbnz x0, #2, 3f
  mov x0, #0x480f0000
  ldr w1, [x0]
  movz w10, #0x4244
  movk w10, #0x4347, lsl #16
  cmp w1, w10
  b.ne 3f
  ldr w1, [x0, #4]
  ldr w10, [x0, #8]
  cmp w1, w10
  b.ne 3f
  // 0x80000 - header(12) - record(16), leaving Start < Capacity.
  mov w10, #0x80000
  sub w10, w10, #28
  cmp w1, w10
  b.hs 3f
  add x10, x0, x1
  add x10, x10, #12
  adr x11, 1f
  add w1, w1, #16
  add x0, x10, #16
2:
  ldrb w12, [x11], #1
  strb w12, [x10], #1
  cmp x10, x0
  b.ne 2b
  dsb sy
  mov x0, #0x480f0000
  str w1, [x0, #4]
  str w1, [x0, #8]
  dsb sy
  b 3f
1:
  .ascii "K70U-F02:\label\n"
  .if (. - 1b) != 16
    .error "F02 marker length"
  .endif
3:
  msr nzcv, x9
.endm

record STACK!
mov x0, #0               // displaced first write before clearing tables
b 4f
.org 0xfc, 0
4:
.long 0x14000000         // packer fills resume offset
record TABLES
b 4f
.org 0x1fc, 0
4:
.long 0x14000000
