SECTIONS {
  . = 0x2000000; .text : { *(.text*) }
  . = NAT_LOTS; .nat2 : { *(.nat.lots) }
  . = NAT_OWNED; .nat1 : { *(.nat.owned) }
  . = 0x9800000; .rodata : { *(.rodata*) }
  . = 0xC000000; .data : { *(.data.other) . = ALIGN(0x1000); . += 0x450; *(.data.table) }
  /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}
