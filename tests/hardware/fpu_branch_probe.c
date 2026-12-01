// How soon a branch on the FPU's condition sees a compare's result, on a real PS2. A compare
// sets the condition one way and has time to settle; then a second compare sets it the other
// way, or the same, and BC1T, BC1F or a likely form of either follows 0 to 3 instructions
// later, with the compare on an 8-byte boundary or a word past one, since the EE issues
// instructions in pairs. Loaded through ps2link; scripts/fpu-probe --set branch runs it on the
// console and in the emulator and compares. It prints, for each case,
//   fpub: <old> <new> <branch> <between> <offset> <what happened>
// where old and new are the condition before and after (0 or 1), between is the count of NOPs
// between the compare and the branch, offset is 0 or 1 words past the boundary, and what
// happened is 1 if the branch was taken plus 2 if its delay slot ran.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define COMPARE_0 "c.f.s $f0, $f0\n"
#define COMPARE_1 "c.eq.s $f0, $f0\n"

#define CASE(old, new, branch, between, offset)                                                    \
    do {                                                                                           \
        u32 r = 0;                                                                                 \
        __asm__ volatile(".set push\n.set noreorder\n" COMPARE_##old                               \
                         "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n.align 3\n.rept " #offset        \
                         "\nnop\n.endr\n" COMPARE_##new ".rept " #between "\nnop\n.endr\n" #branch \
                         " 1f\naddiu %0, %0, 2\nb 2f\nnop\n1:\naddiu %0, %0, 1\n2:\n.set pop\n"    \
                         : "+r"(r));                                                               \
        printf("fpub: %d %d %s %d %d %x\n", old, new, #branch, between, offset, (unsigned)r);      \
    } while (0)

#define EACH_PLACE(old, new, branch)                                                               \
    CASE(old, new, branch, 0, 0);                                                                  \
    CASE(old, new, branch, 0, 1);                                                                  \
    CASE(old, new, branch, 1, 0);                                                                  \
    CASE(old, new, branch, 1, 1);                                                                  \
    CASE(old, new, branch, 2, 0);                                                                  \
    CASE(old, new, branch, 2, 1);                                                                  \
    CASE(old, new, branch, 3, 0);                                                                  \
    CASE(old, new, branch, 3, 1)

#define EACH_BRANCH(old, new)                                                                      \
    EACH_PLACE(old, new, bc1t);                                                                    \
    EACH_PLACE(old, new, bc1f);                                                                    \
    EACH_PLACE(old, new, bc1tl);                                                                   \
    EACH_PLACE(old, new, bc1fl)

// A taken branch in a taken branch's delay slot: which instructions run. The first branch is at
// an 8-byte boundary or a word past one; the second is its delay slot. What ran is marked in
// bits: 1 and 2 for the first two instructions at the first branch's target, 4 and 8 for the
// second's, 16 and 32 for the two that follow the second branch in memory. Printed as
//   fpub: chain <first> <second> <offset> <bits>
#define CHAIN(first, first_name, second, second_name, offset)                                      \
    do {                                                                                           \
        u32 r = 0;                                                                                 \
        __asm__ volatile(".set push\n.set noreorder\nc.eq.s $f0, $f0\n"                           \
                         "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n.align 3\n.rept " #offset        \
                         "\nnop\n.endr\n" first " 1f\n" second " 2f\n"                             \
                         "addiu %0, %0, 16\naddiu %0, %0, 32\nb 3f\nnop\n"                         \
                         "1:\naddiu %0, %0, 1\naddiu %0, %0, 2\nb 3f\nnop\n"                       \
                         "2:\naddiu %0, %0, 4\naddiu %0, %0, 8\nb 3f\nnop\n3:\n.set pop\n"        \
                         : "+r"(r));                                                               \
        printf("fpub: chain %s %s %d %x\n", first_name, second_name, offset, (unsigned)r);         \
    } while (0)

#define CHAIN_AFTER(first, first_name)                                                             \
    CHAIN(first, first_name, "beq $0, $0,", "beq", 0);                                             \
    CHAIN(first, first_name, "beq $0, $0,", "beq", 1);                                             \
    CHAIN(first, first_name, "beql $0, $0,", "beql", 0);                                           \
    CHAIN(first, first_name, "beql $0, $0,", "beql", 1);                                           \
    CHAIN(first, first_name, "bc1t", "bc1t", 0);                                                   \
    CHAIN(first, first_name, "bc1t", "bc1t", 1);                                                   \
    CHAIN(first, first_name, "bc1tl", "bc1tl", 0);                                                 \
    CHAIN(first, first_name, "bc1tl", "bc1tl", 1);                                                 \
    CHAIN(first, first_name, "j", "j", 0);                                                         \
    CHAIN(first, first_name, "j", "j", 1)

int main(void) {
    printf("fpub: starting\n");
    CHAIN_AFTER("beq $0, $0,", "beq");
    CHAIN_AFTER("beql $0, $0,", "beql");
    CHAIN_AFTER("bc1t", "bc1t");
    CHAIN_AFTER("bc1tl", "bc1tl");
    // Not J first: with a branch in J's delay slot the console never came back (2026-12-02).
    EACH_BRANCH(0, 1);
    EACH_BRANCH(1, 0);
    EACH_BRANCH(0, 0);
    EACH_BRANCH(1, 1);
    printf("fpu_branch_probe finished: ok\n");
    SleepThread();
    return 0;
}
