# FPU arithmetic, flags, comparisons and conversions.

#include "harness.inc"

#define ONE 0x3F800000
#define TWO 0x40000000
#define THREE 0x40400000
#define FOUR 0x40800000
#define SIX 0x40C00000
#define SEVEN 0x40E00000

    .macro load_float freg, value
    li      $8, \value
    mtc1    $8, \freg
    .endm

    .text
    .globl _start
_start:
    mfc0    $8, $12
    lui     $9, 0x2000
    or      $8, $8, $9              # CU1
    mtc0    $8, $12
    sync.p

    load_float $f1, ONE
    load_float $f2, TWO
    load_float $f3, THREE

    add.s   $f4, $f1, $f2
    mfc1    $9, $f4
    EXPECT($9, THREE)

    mul.s   $f4, $f2, $f3
    mfc1    $9, $f4
    EXPECT($9, SIX)

    div.s   $f5, $f4, $f2
    mfc1    $9, $f5
    EXPECT($9, THREE)

    load_float $f6, FOUR
    sqrt.s  $f5, $f6
    mfc1    $9, $f5
    EXPECT($9, TWO)

    # An accumulator sum, like a dot product.
    mula.s  $f1, $f1
    madda.s $f2, $f2
    madd.s  $f7, $f1, $f2
    mfc1    $9, $f7
    EXPECT($9, SEVEN)

    # Conversions round toward zero.
    li      $8, 3
    mtc1    $8, $f8
    cvt.s.w $f8, $f8
    mfc1    $9, $f8
    EXPECT($9, THREE)

    load_float $f8, 0xC0600000      # -3.5
    cvt.w.s $f8, $f8
    mfc1    $9, $f8
    EXPECT($9, 0xFFFFFFFFFFFFFFFD)

    # Division by zero clamps and sets flags instead of trapping.
    mtc1    $0, $f9
    div.s   $f10, $f1, $f9
    mfc1    $9, $f10
    EXPECT($9, 0x7FFFFFFF)
    cfc1    $9, $31
    li      $10, 0x00010020
    and     $9, $9, $10
    EXPECT($9, 0x00010020)

    # Exponent overflow clamps to Fmax.
    load_float $f11, 0x7F000000
    mul.s   $f12, $f11, $f11
    mfc1    $9, $f12
    EXPECT($9, 0x7FFFFFFF)

    # Comparisons drive branches.
    c.lt.s  $f1, $f2
    bc1f    fp_failed
    nop
    c.lt.s  $f2, $f1
    bc1t    fp_failed
    nop
    c.eq.s  $f1, $f1
    bc1t    fp_passed
    nop
fp_failed:
    li      $27, __LINE__
    j       test_failed
    nop
fp_passed:
    b       test_passed
    nop

    harness_end
