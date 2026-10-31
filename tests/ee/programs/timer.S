# An EE timer interrupt, through INTC, into a real handler and back.

#include "harness.inc"

#define T0_COUNT 0xB0000000
#define T0_MODE_OFFSET 0x10
#define T0_COMP_OFFSET 0x20
#define I_STAT_OFFSET -0x1000
#define I_MASK_OFFSET -0x0FF0

#define TIMER0_REQUEST (1 << 9)

    .text
    .globl _start
_start:
    enter_kseg1
    install_vector 0x200, interrupt_handler

    mtc0    $0, $12
    sync.p

    # A timer counts by itself.
    lui     $2, 0xB000
    li      $8, 0x80                # Enabled, at the bus clock
    sw      $8, T0_MODE_OFFSET($2)
    lw      $9, 0($2)
    nop
    nop
    nop
    nop
    lw      $10, 0($2)
    sltu    $11, $9, $10
    EXPECT($11, 1)

    # Unmask the timer in INTC, then allow INT0 in the core.
    lui     $3, 0xB001
    li      $8, TIMER0_REQUEST
    sw      $8, I_MASK_OFFSET($3)

    li      $8, 200
    sw      $8, T0_COMP_OFFSET($2)
    sw      $0, 0($2)
    li      $8, 0x80 | 0x40 | 0x100 # Enabled, zero return, compare interrupt
    sw      $8, T0_MODE_OFFSET($2)

    li      $20, 0
    li      $8, 0x10401             # EIE, IM[2], IE
    mtc0    $8, $12
    sync.p

    # Interrupts arrive while this loop runs.
    li      $9, 3
wait:
    bne     $20, $9, wait
    nop

    mtc0    $0, $12
    sync.p
    EXPECT($20, 3)
    li      $8, 0x400
    and     $21, $21, $8
    EXPECT($21, 0x400)

    b       test_passed
    nop

interrupt_handler:
    addiu   $20, $20, 1
    mfc0    $21, $13
    lui     $25, 0xB000
    lw      $26, T0_MODE_OFFSET($25)
    sw      $26, T0_MODE_OFFSET($25) # Writing the flag back clears it
    lui     $25, 0xB001
    li      $26, TIMER0_REQUEST
    sw      $26, I_STAT_OFFSET($25)
    sync.p
    eret
    nop

    harness_end
