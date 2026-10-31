# Depth, alpha blending, a CLUT texture and fog, drawn through a real DMA chain.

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
#define XYZF(x, y, z, f) (((x) * 16) | (((y) * 16) << 16) | ((z) << 32) | ((f) << 56))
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
#define ALPHA_1 0x42
#define COLCLAMP 0x46
#define FOGCOL 0x3D
#define XYZF2 0x04
#define FRAME_1 0x4C
#define ZBUF_1 0x4E
#define BITBLTBUF 0x50
#define TRXPOS 0x51
#define TRXREG 0x52
#define TRXDIR 0x53
#define FINISH 0x61

#define TEXTURE_BLOCK 0x1000
#define CLUT_BLOCK 0x1100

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
    .dword  1, COLCLAMP
    .dword  0x00030000, TEST_1                      # Clear with depth always passing

    .dword  6, PRIM
    .dword  0x80202020, RGBAQ
    .dword  XYZ(0, 0, 0), XYZ2
    .dword  XYZ(256, 256, 0), XYZ2

    .dword  0x00050000, TEST_1                      # Depth GEQUAL from here on

    .dword  0x800000C0, RGBAQ                       # Near red square
    .dword  XYZ(40, 40, 200), XYZ2
    .dword  XYZ(140, 140, 200), XYZ2

    .dword  0x8000C000, RGBAQ                       # Far green square, partly hidden
    .dword  XYZ(90, 90, 100), XYZ2
    .dword  XYZ(190, 190, 100), XYZ2

    .dword  (0 << 0) | (1 << 2) | (0 << 4) | (1 << 6), ALPHA_1  # Source over destination
    .dword  6 | 0x40, PRIM
    .dword  0x40FF0000, RGBAQ                       # Half-transparent blue
    .dword  XYZ(120, 20, 300), XYZ2
    .dword  XYZ(220, 120, 300), XYZ2

    .dword  (CLUT_BLOCK << 32) | (1 << 48), BITBLTBUF       # Upload a 16-entry CLUT
    .dword  0, TRXPOS
    .dword  0x0000000200000008, TRXREG
    .dword  0, TRXDIR
scene_end:
setup_end:
    .dword  0x10000000 | 9, 0
    .dword  0x0800000000000008, 0                   # GIFtag: IMAGE, 8 quadwords
    .dword  0x8000FFFF800000FF, 0x80FFFF0080FF0000
    .dword  0x80FFFFFF80FF00FF, 0x8000008080000000
    .dword  0x8000808000800080, 0x8080808080800000
    .dword  0x8000FFFF800000FF, 0x80FFFF0080FF0000
    .dword  0, 0
    .dword  0, 0
    .dword  0, 0
    .dword  0, 0

    .dword  0x10000000 | 6, 0
    .dword  0x1000000000000005, 0xE
    .dword  (TEXTURE_BLOCK << 32) | (1 << 48) | (0x14 << 56), BITBLTBUF  # 4-bit texture
    .dword  0, TRXPOS
    .dword  0x0000000400000004, TRXREG
    .dword  0, TRXDIR
    .dword  0, 0x3F                                 # TEXFLUSH

    .dword  0x10000000 | 2, 0
    .dword  0x0800000000000001, 0
    .dword  0x3210321076547654, 0xFEDCFEDCBA98BA98

    .dword  0x70000000 | ((finish_end - finish) / 16), 0
finish:
    .dword  0x1000000000008000 | ((draw_end - draw) / 16), 0xE
draw:
    .dword  0x00030000, TEST_1                      # Depth always again
    .dword  TEXTURE_BLOCK | (1 << 14) | (0x14 << 20) | (2 << 26) | (2 << 30) | (1 << 34) | (1 << 35) | (CLUT_BLOCK << 37) | (1 << 61), TEX0_1
    .dword  0, TEX1_1                               # Nearest
    .dword  0, CLAMP_1

    .dword  6 | 0x10 | 0x100, PRIM
    .dword  UV(0, 0), UV_REG
    .dword  XYZ(16, 170, 400), XYZ2
    .dword  UV(4, 4), UV_REG
    .dword  XYZ(80, 234, 400), XYZ2

    .dword  3 | 8 | 0x20, PRIM                      # Fogged Gouraud triangle
    .dword  0x008080, FOGCOL
    .dword  0x80FFFFFF, RGBAQ
    .dword  XYZF(160, 170, 0, 255), XYZF2
    .dword  XYZF(240, 170, 0, 255), XYZF2
    .dword  0x80FFFFFF, RGBAQ
    .dword  XYZF(200, 240, 0, 0), XYZF2

    .dword  0, FINISH
draw_end:
finish_end:
