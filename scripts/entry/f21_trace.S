// F21, K70U 12 GiB development kernel only. No MMIO writes. Before the
// startup table clear, x0-x2 are overwritten and x9-x12 are scratch (F02).
.text
  mrs x9, nzcv
  mrs x0, CurrentEL
  cmp x0, #4
  b.ne done
  mrs x0, sctlr_el1
  tbnz x0, #0, done
  tbnz x0, #2, done
  mov x0, #0x480f0000
  ldr w1, [x0]
  movz w10, #0x4244
  movk w10, #0x4347, lsl #16
  cmp w1, w10
  b.ne done
  ldr w1, [x0, #4]
  ldr w10, [x0, #8]
  cmp w1, w10
  b.ne done
  mov w10, #0x7ffc0      // leave at least 64 bytes for header and two lines
  cmp w1, w10
  b.hs done
  add x10, x0, x1
  add x10, x10, #12
  adr x2, top
  mov x12, #0x10000000
  ldr w1, [x12, #0xc0]     // TOPCKGEN CLK_CFG_11
write_line:
  mov w11, #7
1:
  ldrb w12, [x2], #1
  strb w12, [x10], #1
  subs w11, w11, #1
  b.ne 1b
  mov w11, #8
2:
  ror w1, w1, #28
  and w12, w1, #15
  cmp w12, #10
  b.lo 3f
  add w12, w12, #39
3:
  add w12, w12, #48
  strb w12, [x10], #1
  subs w11, w11, #1
  b.ne 2b
  mov w12, #10
  strb w12, [x10], #1
  dsb sy
  sub x11, x10, x0
  sub w11, w11, #12
  str w11, [x0, #4]
  str w11, [x0, #8]
  dsb sy
  adr x12, ao
  cmp x2, x12
  b.ne done
  tbnz w1, #31, done
  tbnz w1, #23, done
  movz x12, #0x112b, lsl #16
  movk x12, #0x8000
  ldr w1, [x12, #4]       // UFSCFG_AO gate status only
  b write_line
top: .ascii "F21:TOP"
ao:  .ascii "F21:AO_"
.balign 4
done:
  msr nzcv, x9
  mov x0, #0
.org 0xfc, 0
  .long 0x14000000
