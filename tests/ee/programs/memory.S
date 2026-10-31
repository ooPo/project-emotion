# Loads and stores at each width, unaligned pairs, quadwords and memory segments.

#include "harness.inc"

#define DATA 0x00210000

    .text
    .globl _start
_start:
    li      $2, DATA
    dli     $8, 0x8877665544332211
    sd      $8, 0($2)

    lb      $9, 7($2)
    EXPECT($9, 0xFFFFFFFFFFFFFF88)
    lbu     $9, 7($2)
    EXPECT($9, 0x88)
    lh      $9, 6($2)
    EXPECT($9, 0xFFFFFFFFFFFF8877)
    lhu     $9, 6($2)
    EXPECT($9, 0x8877)
    lw      $9, 4($2)
    EXPECT($9, 0xFFFFFFFF88776655)
    lwu     $9, 4($2)
    EXPECT($9, 0x88776655)
    ld      $9, 0($2)
    EXPECT($9, 0x8877665544332211)

    sb      $0, 1($2)
    lw      $9, 0($2)
    EXPECT($9, 0x44330011)
    sh      $0, 2($2)
    lw      $9, 0($2)
    EXPECT($9, 0x00000011)

    # Unaligned words and doublewords.
    sd      $8, 0($2)
    lwl     $9, 4($2)
    lwr     $9, 1($2)
    EXPECT($9, 0x55443322)

    dli     $10, 0xFFEEDDCCBBAA9900
    sd      $10, 8($2)
    ldl     $9, 10($2)
    ldr     $9, 3($2)
    EXPECT($9, 0xAA99008877665544)

    li      $10, 0x0A0B0C0D
    sd      $0, 16($2)
    swl     $10, 20($2)
    swr     $10, 17($2)
    ld      $9, 16($2)
    EXPECT($9, 0x00000A0B0C0D00)

    dli     $10, 0x0102030405060708
    sd      $0, 24($2)
    sd      $0, 32($2)
    sdl     $10, 32($2)
    sdr     $10, 25($2)
    ld      $9, 24($2)
    EXPECT($9, 0x0203040506070800)
    ld      $9, 32($2)
    EXPECT($9, 0x0000000000000001)

    # Quadword accesses ignore the low address bits.
    dli     $10, 0xAAAAAAAAAAAAAAAA
    dli     $11, 0x5555555555555555
    pcpyld  $12, $10, $11
    sq      $12, 0x4F($2)
    lq      $13, 0x43($2)
    ld      $9, 0x40($2)
    EXPECT($9, 0x5555555555555555)
    ld      $9, 0x48($2)
    EXPECT($9, 0xAAAAAAAAAAAAAAAA)
    pcpyud  $9, $13, $0
    EXPECT($9, 0xAAAAAAAAAAAAAAAA)

    # kseg0 and kseg1 reach the same physical memory.
    lui     $3, 0x8021
    lui     $4, 0xA021
    li      $10, 0x1234
    sw      $10, 0x80($3)
    lw      $9, 0x80($4)
    EXPECT($9, 0x1234)
    lw      $9, 0x80($2)
    EXPECT($9, 0x1234)

    b       test_passed
    nop

    harness_end
