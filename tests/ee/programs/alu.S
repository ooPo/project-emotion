# Core integer arithmetic, shifts, comparisons, branches and calls.

#include "harness.inc"

    .text
    .globl _start
_start:
    li      $8, 0x7FFFFFFF
    addiu   $9, $8, 1
    EXPECT($9, 0xFFFFFFFF80000000)

    addu    $9, $8, $8
    EXPECT($9, 0xFFFFFFFFFFFFFFFE)

    dli     $8, 0x123456789ABCDEF0
    dsrl32  $9, $8, 4
    EXPECT($9, 0x0000000001234567)
    dsll    $9, $8, 4
    EXPECT($9, 0x23456789ABCDEF00)
    dsra32  $9, $8, 0
    EXPECT($9, 0x0000000012345678)

    li      $8, -16
    sra     $9, $8, 2
    EXPECT($9, 0xFFFFFFFFFFFFFFFC)
    srl     $9, $8, 28
    EXPECT($9, 0x000000000000000F)

    li      $8, -2
    li      $9, 0x40000000
    mult    $10, $8, $9
    EXPECT($10, 0xFFFFFFFF80000000)
    mfhi    $11
    EXPECT($11, 0xFFFFFFFFFFFFFFFF)
    mflo    $11
    EXPECT($11, 0xFFFFFFFF80000000)

    li      $8, -7
    li      $9, 2
    div     $0, $8, $9
    mflo    $10
    mfhi    $11
    EXPECT($10, 0xFFFFFFFFFFFFFFFD)
    EXPECT($11, 0xFFFFFFFFFFFFFFFF)

    li      $8, -1
    li      $9, 1
    slt     $10, $8, $9
    sltu    $11, $8, $9
    EXPECT($10, 1)
    EXPECT($11, 0)

    movz    $12, $9, $0
    EXPECT($12, 1)
    li      $13, 5
    movn    $13, $9, $0
    EXPECT($13, 5)

    # A taken branch runs its delay slot, then skips to the target.
    li      $10, 0
    beq     $0, $0, 1f
    addiu   $10, $10, 1
    addiu   $10, $10, 10
1:
    EXPECT($10, 1)

    # A branch-likely that isn't taken skips its delay slot.
    li      $10, 0
    bnel    $0, $0, 2f
    addiu   $10, $10, 1
    addiu   $10, $10, 10
2:
    EXPECT($10, 10)

    # A loop counts through a branch and its delay slot.
    li      $10, 0
    li      $11, 10
3:
    addiu   $11, $11, -1
    bnez    $11, 3b
    addiu   $10, $10, 2
    EXPECT($10, 20)

    # Calls link past the delay slot.
    li      $10, 0
    jal     add_three
    addiu   $10, $10, 1
    EXPECT($10, 4)

    la      $8, add_three
    jalr    $31, $8
    nop
    EXPECT($10, 7)

    b       test_passed
    nop

add_three:
    jr      $31
    addiu   $10, $10, 3

    harness_end
