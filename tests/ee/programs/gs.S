# A DMA chain through the GIF into VRAM, read back through the FIFO, then a real V-blank.

#include "harness.inc"

#define D_CTRL 0xB000E000
#define D2_CHCR 0xB000A000
#define D2_QWC 0xB000A020
#define D2_TADR 0xB000A030
#define GS_CSR 0xB2001000
#define GIF_FIFO 0xB0006000
#define I_STAT 0xB000F000

#define CHCR_START_CHAIN ((1 << 8) | (1 << 2))
#define CSR_FINISH 2
#define VBLANK_START 4

    .text
    .globl _start
_start:
    li      $2, 1
    li      $3, D_CTRL
    sw      $2, 0($3)

    li      $3, D2_TADR
    la      $4, upload_chain
    sw      $4, 0($3)
    li      $3, D2_QWC
    sw      $0, 0($3)
    li      $3, D2_CHCR
    li      $4, CHCR_START_CHAIN
    sw      $4, 0($3)

    # The chain ends with FINISH, which sets a flag in CSR.
    li      $3, GS_CSR
    li      $5, 100000
wait_finish:
    addiu   $5, $5, -1
    beqz    $5, timed_out
    nop
    lw      $6, 0($3)
    andi    $6, $6, CSR_FINISH
    beqz    $6, wait_finish
    nop

    li      $3, D2_CHCR
    lw      $6, 0($3)
    andi    $6, $6, 0x100
    EXPECT($6, 0)

    # Writing 1 clears the flag.
    li      $3, GS_CSR
    li      $6, CSR_FINISH
    sw      $6, 0($3)
    lw      $6, 0($3)
    andi    $6, $6, CSR_FINISH
    EXPECT($6, 0)

    # A download, set up through registers rather than DMA.
    la      $7, download_packet
    li      $3, GIF_FIFO
    li      $8, 4
send_download:
    lq      $9, 0($7)
    sq      $9, 0($3)
    addiu   $7, $7, 16
    addiu   $8, $8, -1
    bnez    $8, send_download
    nop

    li      $8, 200
settle:
    addiu   $8, $8, -1
    bnez    $8, settle
    nop

    lq      $9, 0($3)
    EXPECT($9, 0x2222222211111111)

    # V-blank arrives through INTC, from guest time alone.
    li      $3, I_STAT
wait_vblank:
    lw      $6, 0($3)
    andi    $6, $6, VBLANK_START
    beqz    $6, wait_vblank
    nop

    li      $6, VBLANK_START
    sw      $6, 0($3)
    lw      $6, 0($3)
    andi    $6, $6, VBLANK_START
    EXPECT($6, 0)

    b       test_passed
    nop

timed_out:
    li      $27, __LINE__
    j       test_failed
    nop

    harness_end

    .data
    .balign 16
upload_chain:
    .dword  0x10000007, 0                   # cnt, 7 quadwords
    .dword  0x1000000000000004, 0xE         # GIFtag: 4 loops of A+D
    .dword  0x0001010000000000, 0x50        # BITBLTBUF: to block 0x100, PSMCT32
    .dword  0, 0x51                         # TRXPOS
    .dword  0x0000000100000002, 0x52        # TRXREG: 2 by 1
    .dword  0, 0x53                         # TRXDIR: host to local
    .dword  0x0800000000000001, 0           # GIFtag: IMAGE, 1 quadword
    .dword  0x2222222211111111, 0x4444444433333333
    .dword  0x70000002, 0                   # end, 2 quadwords
    .dword  0x1000000000008001, 0xE         # GIFtag: 1 loop of A+D, end of packet
    .dword  0, 0x61                         # FINISH

    .balign 16
download_packet:
    .dword  0x1000000000008003, 0xE         # GIFtag: 3 loops of A+D, end of packet
    .dword  0x0000000000010100, 0x50        # BITBLTBUF: from block 0x100, PSMCT32
    .dword  0x0000000100000002, 0x52        # TRXREG: 2 by 1
    .dword  1, 0x53                         # TRXDIR: local to host
