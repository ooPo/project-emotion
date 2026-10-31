# Draws a scene through a real DMA chain: a clear, a Gouraud triangle and a filtered texture.

#include "harness.inc"

#define D_CTRL 0xB000E000
#define D2_CHCR 0xB000A000
#define D2_QWC 0xB000A020
#define D2_TADR 0xB000A030
#define GS_CSR 0xB2001000
#define GS_PMODE 0xB2000000
#define GS_DISPFB1 0xB2000070
#define GS_DISPLAY1 0xB2000080

#define CHCR_START_CHAIN ((1 << 8) | (1 << 2))
#define CSR_FINISH 2

#define XYZ(x, y, z) (((x) * 16) | (((y) * 16) << 16) | ((z) << 32))
#define UV(u, v) (((u) * 16) | (((v) * 16) << 16))

#define PRIM 0x00
#define RGBAQ 0x01
#define UV_REG 0x03
#define XYZ2 0x05
#define TEX0_1 0x06
#define CLAMP_1 0x08
#define TEX1_1 0x14
#define XYOFFSET_1 0x18
#define SCISSOR_1 0x40
#define TEST_1 0x47
#define FRAME_1 0x4C
#define ZBUF_1 0x4E
#define BITBLTBUF 0x50
#define TRXPOS 0x51
#define TRXREG 0x52
#define TRXDIR 0x53
#define FINISH 0x61

#define TEXTURE_BLOCK 0x1000

    .text
    .globl _start
_start:
    # Show a 256x256 frame from page 0 through read circuit 1, with full fixed alpha.
    li      $3, GS_PMODE
    li      $2, 0xFF21
    sd      $2, 0($3)
    li      $3, GS_DISPFB1
    li      $2, 4 << 9
    sd      $2, 0($3)
    li      $3, GS_DISPLAY1
    dli     $2, (255 << 32) | (255 << 44)
    sd      $2, 0($3)

    li      $2, 1
    li      $3, D_CTRL
    sw      $2, 0($3)

    li      $3, D2_TADR
    la      $4, chain
    sw      $4, 0($3)
    li      $3, D2_QWC
    sw      $0, 0($3)
    li      $3, D2_CHCR
    li      $4, CHCR_START_CHAIN
    sw      $4, 0($3)

    li      $3, GS_CSR
    li      $5, 1000000
wait_finish:
    addiu   $5, $5, -1
    beqz    $5, timed_out
    nop
    lw      $6, 0($3)
    andi    $6, $6, CSR_FINISH
    beqz    $6, wait_finish
    nop

    b       test_passed
    nop

timed_out:
    li      $27, __LINE__
    j       test_failed
    nop

    harness_end

    .data
    .balign 16
chain:
    .dword  0x10000000 | ((setup_end - setup) / 16), 0
setup:
    .dword  0x1000000000000000 | ((scene_end - scene) / 16), 0xE    # GIFtag: A+D
scene:
    .dword  0x00040000, FRAME_1                     # 256 wide, PSMCT32
    .dword  0x00000040, ZBUF_1
    .dword  0x00FF000000FF0000, SCISSOR_1
    .dword  0, XYOFFSET_1
    .dword  0x00030000, TEST_1                      # Depth test always passes

    .dword  6, PRIM                                 # Sprite: the clear
    .dword  0x80301000, RGBAQ
    .dword  XYZ(0, 0, 0), XYZ2
    .dword  XYZ(256, 256, 0), XYZ2

    .dword  3 | 8, PRIM                             # Gouraud triangle
    .dword  0x800000FF, RGBAQ
    .dword  XYZ(128, 20, 100), XYZ2
    .dword  0x8000FF00, RGBAQ
    .dword  XYZ(30, 220, 100), XYZ2
    .dword  0x80FF0000, RGBAQ
    .dword  XYZ(226, 220, 100), XYZ2

    .dword  (TEXTURE_BLOCK << 32) | (1 << 48), BITBLTBUF    # Upload a 2x2 texture
    .dword  0, TRXPOS
    .dword  0x0000000200000002, TRXREG
    .dword  0, TRXDIR
scene_end:
setup_end:
    .dword  0x10000000 | 2, 0
    .dword  0x0800000000000001, 0                   # GIFtag: IMAGE, 1 quadword
    .dword  0x8000FF00800000FF, 0x80FFFFFF80FF0000  # Red, green, blue, white

    .dword  0x70000000 | ((finish_end - finish) / 16), 0
finish:
    .dword  0x1000000000008000 | ((draw_end - draw) / 16), 0xE
draw:
    .dword  TEXTURE_BLOCK | (1 << 14) | (1 << 26) | (1 << 30) | (1 << 34) | (1 << 35), TEX0_1
    .dword  1 | (1 << 5), TEX1_1                    # Fixed LOD of 0, bilinear
    .dword  1 | (1 << 2), CLAMP_1                   # Clamp, so edges don't wrap

    .dword  6 | 0x10 | 0x100, PRIM                  # Textured sprite with UV
    .dword  UV(0, 0), UV_REG
    .dword  XYZ(8, 8, 200), XYZ2
    .dword  UV(2, 2), UV_REG
    .dword  XYZ(88, 88, 200), XYZ2

    .dword  0, FINISH
draw_end:
finish_end:
