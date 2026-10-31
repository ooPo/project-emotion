# Exception entry and return, including delay slots, from a real handler.

#include "harness.inc"

    .text
    .globl _start
_start:
    enter_kseg1
    install_vector 0x180, common_handler

    mtc0    $0, $12                 # Clears ERL and BEV
    sync.p

    # The handler counts in $20, and records Cause and EPC.
    li      $20, 0

    syscall
    EXPECT($20, 1)
    EXPECT($21, 0x20)               # ExcCode 8

    # An exception in a delay slot restarts at the branch, with BD set.
    li      $24, 0
    bne     $24, $0, not_reached
    syscall
    EXPECT($20, 2)
    srl     $8, $21, 31
    EXPECT($8, 1)

    # Overflow leaves its destination alone.
    li      $8, 0x7FFFFFFF
    li      $9, 99
    add     $9, $8, $8
    EXPECT($20, 3)
    EXPECT($9, 99)
    EXPECT($21, 0x30)               # ExcCode 12

    # A misaligned load records BadVAddr.
    lui     $2, 0xA021
    lw      $9, 1($2)
    EXPECT($20, 4)
    EXPECT($21, 0x10)               # ExcCode 4
    mfc0    $8, $8
    EXPECT($8, 0xFFFFFFFFA0210001)

    # So do traps and reserved instructions.
    teq     $0, $0
    EXPECT($21, 0x34)               # ExcCode 13
    .word   0xEC000000
    EXPECT($21, 0x28)               # ExcCode 10
    EXPECT($20, 6)

    b       test_passed
    nop

not_reached:
    li      $27, __LINE__
    j       test_failed
    nop

common_handler:
    addiu   $20, $20, 1
    mfc0    $21, $13
    mfc0    $22, $14
    li      $25, 0x7C
    and     $21, $21, $25
    mfc0    $25, $13
    bltz    $25, in_delay_slot
    nop
    # Skips the faulting instruction.
    addiu   $22, $22, 4
    b       return
    nop
in_delay_slot:
    # Resumes after the branch's delay slot.
    addiu   $22, $22, 8
    lui     $25, 0x8000
    or      $21, $21, $25           # Lets the test see BD
return:
    mtc0    $22, $14
    sync.p
    eret
    nop

    harness_end
