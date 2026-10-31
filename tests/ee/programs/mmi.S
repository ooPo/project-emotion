# A sample of the multimedia instructions, used the way real code combines them.

#include "harness.inc"

    .text
    .globl _start
_start:
    dli     $8, 0x0000000200000001
    dli     $9, 0x0000000400000003
    pcpyld  $10, $9, $8             # Words 4, 3, 2, 1
    paddw   $11, $10, $10
    EXPECT($11, 0x0000000400000002)
    pcpyud  $12, $11, $0
    EXPECT($12, 0x0000000800000006)

    # Saturation clamps instead of wrapping.
    li      $8, 0x7F7F
    li      $9, 0x0101
    paddsb  $10, $8, $9
    EXPECT($10, 0x7F7F)
    paddb   $10, $8, $9
    EXPECT($10, 0x8080)

    # Interleaving and packing undo each other.
    dli     $8, 0x0807060504030201
    pextlb  $10, $0, $8
    EXPECT($10, 0x0004000300020001)
    ppacb   $11, $0, $10
    EXPECT($11, 0x0807060504030201)

    # Comparisons make masks that select with logic.
    dli     $8, 0x0000000500000001
    dli     $9, 0x0000000300000003
    pcgtw   $10, $8, $9
    EXPECT($10, 0xFFFFFFFF00000000)
    pand    $11, $8, $10
    EXPECT($11, 0x0000000500000000)
    pnor    $12, $10, $10
    EXPECT($12, 0x00000000FFFFFFFF)

    # A funnel shift by whole bytes joins two registers.
    dli     $8, 0x1122334455667788
    dli     $9, 0x99AABBCCDDEEFF00
    li      $10, 0
    mtsab   $10, 2
    qfsrv   $11, $8, $9
    EXPECT($11, 0x000099AABBCCDDEE)

    # Pipeline 1 keeps its results apart from pipeline 0.
    li      $8, 6
    li      $9, 7
    mult    $0, $8, $8
    mult1   $0, $9, $9
    mflo    $10
    mflo1   $11
    EXPECT($10, 36)
    EXPECT($11, 49)

    li      $8, 1000
    li      $9, 30
    div1    $0, $8, $9
    mflo1   $10
    mfhi1   $11
    EXPECT($10, 33)
    EXPECT($11, 10)

    # Multiply-add accumulates.
    mtlo    $0
    mthi    $0
    li      $8, 3
    li      $9, 4
    madd    $10, $8, $9
    madd    $10, $8, $9
    EXPECT($10, 24)

    plzcw   $10, $0
    EXPECT($10, 0x0000001F0000001F)

    b       test_passed
    nop

    harness_end
