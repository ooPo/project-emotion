# TLB mapping, misses, protection and the scratchpad.

#include "harness.inc"

#define MAPPED 0x00400000
#define FRAME 0x00300000
#define GLOBAL_VALID_DIRTY 7
#define GLOBAL_VALID 3
#define UNCACHED (2 << 3)

    .macro write_tlb index, entry_hi, entry_lo0, entry_lo1
    li      $8, \index
    mtc0    $8, $0
    li      $8, \entry_hi
    mtc0    $8, $10
    li      $8, \entry_lo0
    mtc0    $8, $2
    li      $8, \entry_lo1
    mtc0    $8, $3
    mtc0    $0, $5
    sync.p
    tlbwi
    sync.p
    .endm

    .text
    .globl _start
_start:
    enter_kseg1
    install_vector 0x000, refill_handler
    install_vector 0x180, common_handler

    mtc0    $0, $12
    sync.p

    # Even page writable, odd page read-only.
    write_tlb 1, MAPPED, ((FRAME >> 12) << 6) | UNCACHED | GLOBAL_VALID_DIRTY, (((FRAME + 0x1000) >> 12) << 6) | UNCACHED | GLOBAL_VALID

    li      $2, MAPPED
    li      $3, 0x11112222
    sw      $3, 0x10($2)
    lui     $4, 0xA030
    lw      $9, 0x10($4)
    EXPECT($9, 0x11112222)

    # A read-only page takes a TLB Modified exception.
    li      $20, 0
    li      $3, 0x3333
    sw      $3, 0x1000($2)
    EXPECT($20, 1)
    EXPECT($21, 0x04)               # ExcCode 1

    lw      $9, 0x1000($2)
    EXPECT($9, 0)

    # A miss goes to the refill vector, which can fix the mapping.
    li      $19, 0
    li      $2, 0x00500000
    li      $3, 0x4444
    sw      $3, 0($2)
    EXPECT($19, 1)
    lui     $4, 0xA020
    lw      $9, 0x7000($4)
    EXPECT($9, 0x4444)

    # TLBP finds the entry, and reports a miss in the high bit.
    li      $8, MAPPED
    mtc0    $8, $10
    sync.p
    tlbp
    sync.p
    mfc0    $9, $0
    EXPECT($9, 1)

    li      $8, 0x00800000
    mtc0    $8, $10
    sync.p
    tlbp
    sync.p
    mfc0    $9, $0
    EXPECT($9, 0xFFFFFFFF80000000)

    # The scratchpad maps 16 KB, the way the BIOS sets it up.
    write_tlb 0, 0x70000000, 0x80000007, 0x00000007
    lui     $2, 0x7000
    li      $3, 0x5555
    sw      $3, 0x3FF0($2)
    lw      $9, 0x3FF0($2)
    EXPECT($9, 0x5555)

    b       test_passed
    nop

refill_handler:
    addiu   $19, $19, 1
    mfc0    $25, $10                # EntryHi already holds the faulting VPN2
    li      $26, ((0x00207000 >> 12) << 6) | UNCACHED | GLOBAL_VALID_DIRTY
    mtc0    $26, $2
    mtc0    $26, $3
    li      $26, 2
    mtc0    $26, $0
    mtc0    $0, $5
    sync.p
    tlbwi
    sync.p
    eret
    nop

common_handler:
    addiu   $20, $20, 1
    mfc0    $21, $13
    li      $25, 0x7C
    and     $21, $21, $25
    mfc0    $22, $14
    addiu   $22, $22, 4
    mtc0    $22, $14
    sync.p
    eret
    nop

    harness_end
