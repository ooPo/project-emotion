# Support for bare-metal EE test programs. A program reports through the console and a mailbox in
# RAM, which tests/ee/programs_test.cpp reads. $26 and $27 belong to these macros.
#
# Programs start in the reset state, with ERL and BEV set, so kuseg is unmapped.

    .set noreorder
    .set noat

#define RESULT 0xA0200000
#define RESULT_PASSED 0x600D
#define RESULT_FAILED 0x0BAD

#define EXPECT(reg, value) expect reg, value, __LINE__

    .macro expect reg, value, line
    dli     $26, \value
    beq     \reg, $26, 9f
    nop
    li      $27, \line
    j       test_failed
    nop
9:
    .endm

    # Continues in kseg1, which works once ERL is cleared.
    .macro enter_kseg1
    la      $8, 8f
    lui     $9, 0xA000
    or      $8, $8, $9
    jr      $8
    nop
8:
    .endm

    # Writes a jump to `target` at an exception vector, given as an offset from 0x80000000.
    .macro install_vector offset, target
    la      $8, \target
    lui     $9, 0xA000
    or      $8, $8, $9
    srl     $10, $8, 16
    lui     $11, 0x3C1A             # LUI $26, target >> 16
    or      $11, $11, $10
    andi    $10, $8, 0xFFFF
    lui     $12, 0x375A             # ORI $26, $26, target & 0xFFFF
    or      $12, $12, $10
    lui     $13, 0xA000
    ori     $13, $13, \offset
    sw      $11, 0($13)
    sw      $12, 4($13)
    lui     $11, 0x0340
    ori     $11, $11, 0x0008        # JR $26
    sw      $11, 8($13)
    sw      $0, 12($13)
    .endm

    .macro harness_end
test_passed:
    la      $26, passed_text
    jal     print
    nop
    lui     $26, 0xA020
    li      $27, RESULT_PASSED
    sw      $27, 0($26)
    b       .
    nop

test_failed:
    lui     $26, 0xA020
    sw      $27, 4($26)             # The source line of the failed check
    li      $27, RESULT_FAILED
    sw      $27, 0($26)
    la      $26, failed_text
    jal     print
    nop
    b       .
    nop

print:
    lui     $27, 0xA000             # Text stays reachable once ERL is cleared
    or      $26, $26, $27
    lui     $27, 0xB001
    lbu     $1, 0($26)
1:
    sb      $1, -0x0E80($27)        # KPUTCHAR at 0x1000F180
    addiu   $26, $26, 1
    lbu     $1, 0($26)
    bnez    $1, 1b
    nop
    jr      $31
    nop

    .data
passed_text:
    .asciiz "PASS\n"
failed_text:
    .asciiz "FAIL\n"
    .text
    .endm
