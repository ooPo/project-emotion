# The smallest useful bare-metal EE program. It makes no BIOS calls, stores a known value at a
# known address, then spins. PCPYLD proves the toolchain accepts R5900-only instructions.

    .set noreorder
    .text
    .globl _start
_start:
    li      $t0, 0x12345678
    pcpyld  $t1, $t0, $t0
    lui     $t2, 0x0020
    sw      $t0, 0($t2)
spin:
    b       spin
    nop
