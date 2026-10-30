/* Layout for bare-metal EE test programs, at the address PS2SDK programs load to. */
ENTRY(_start)

SECTIONS {
    . = 0x00100000;
    .text : { *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) *(COMMON) }

    /DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.gnu.attributes) *(.comment) }
}
