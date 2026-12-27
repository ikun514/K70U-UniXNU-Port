ENTRY(render)
SECTIONS {
  . = 0x43bd0000;
  .text : { KEEP(*(.entry)) *(.text*) *(.rodata*) }
  /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
  ASSERT(SIZEOF(.text) < 0x10000, "logo helper overlaps artwork")
}
