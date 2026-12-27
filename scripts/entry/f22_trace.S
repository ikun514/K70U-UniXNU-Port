// F22. MT6989 clock, power and UFS handoff, sampled before the MMU.
// No stack, SMC, queue access via DMA or MMIO stores. Preserve original LR.
// Scratch x0-x2, x9-x12 as in F21. x1 and x2 are replaced on resume.
.text
.macro sample name, address
  movz x12, #((\address >> 16) & 0xffff), lsl #16
  movk x12, #(\address & 0xffff)
  ldr w1, [x12]
  adr x2, 1f
  b emit
1:
#ifdef K70U_F23
  .ascii "F23:\name"
#else
  .ascii "F22:\name"
#endif
  .if (. - 1b) != 7
    .error "bad clock marker"
  .endif
  .byte 0
.endm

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
  mov w10, #0x7ff00       // leave 256 bytes for header and <= 15 lines
  cmp w1, w10
  b.hs done
  add x10, x0, x1
  add x10, x10, #12

  sample TOP, 0x100000c0
  tbnz w1, #31, done
  tbnz w1, #23, done
  sample AO_, 0x112b8004
  mov w12, #0x30f
  tst w1, w12
  b.ne done
  sample PWR, 0x1c001e14
  tbz w1, #31, done
  tbz w1, #30, done
  sample PHY, 0x1c001e18
  tbz w1, #31, done
  tbz w1, #30, done
  sample PDN, 0x112bb004
  mov w12, #0x2b
  tst w1, w12
  b.ne done

  sample CAP, 0x112b0000
  movz w12, #0x051f
  movk w12, #0x55c7, lsl #16
  cmp w1, w12             // require exact Android CAP before mode-specific reads
  b.ne done
  sample VER, 0x112b0008
#ifdef K70U_F23
  cmp w1, #0x400
  b.ne done
  sample HCE, 0x112b0034
  cbnz w1, done            // only the disabled F22 controller
  sample REF, 0x112b0144   // MTK reference clock request and acknowledge
  sample XOU, 0x112b0140   // MTK bit 7 used before HCE
  sample IPV, 0x112b2240   // MTK IP version, inside 0x2a00 DT aperture
#else
  sample HCE, 0x112b0034
  tbz w1, #0, done
  sample HCS, 0x112b0030
  sample MEM, 0x112b0300
  tbnz w1, #0, done       // do not inspect legacy lists in MCQ mode
  sample TRL, 0x112b0060
  sample TDB, 0x112b0058
  sample TMR, 0x112b0080
  sample MDB, 0x112b0078
#endif
  b done

emit:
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
  add x2, x2, #1
  br x2

done:
  msr nzcv, x9
  mov x0, #0
  b resume
.org 0x37c, 0
resume:
  .long 0x14000000
