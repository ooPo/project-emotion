// What a run of branches in each other's delay slots does on a real PS2 when something other
// than a NOP comes just before it. Four BC1T from an 8-byte boundary end at the fourth target
// when the compare that sets the condition is the word before, and at the second when it is
// long before (tests/hardware/fpu_branch_probe.c): this asked what it is about the word
// before that does it. Built and run as tests/hardware's probes are, through ps2link. It
// prints, for each case,
//   fpua: <what> <gap> <count> <branch> <offset> <bits>
// where what is the instruction before the run, gap the count of NOPs between it and the first
// branch, count the branches in the run, offset 0 for a first branch on an 8-byte boundary and
// 1 for a word past one, and bits mark what ran: 1 and 2 for the two instructions at the first
// branch's target, 4 and 8 at the second's, 16 and 32 at the third's, 64 and 128 at the
// fourth's, and 256 and 512 for the two that follow the last branch in memory.
//
// Not a kept suite: its answers change with where the compiler puts the code. See
// docs/discoveries.md, "Runs of branches go by more than their place in a pair".

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define TARGET(label, low, high)                                                                   \
    #label ":\naddiu %0, %0, " #low "\naddiu %0, %0, " #high "\nb 9f\nnop\n"

// The pad puts the first branch on the boundary or a word past it. Interrupts are off for
// each run, and nothing is kept in a register the kernel doesn't keep across it.
#define RUN(name, before, gap, pad, count, branch_name, branches, offset)                          \
    do {                                                                                           \
        u32 r = 0;                                                                                 \
        DI();                                                                                      \
        __asm__ volatile(".set push\n.set noreorder\nc.eq.s $f0, $f0\ncfc1 $8, $31\n"              \
                         "nop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\n.align 3\n.rept " #pad           \
                         "\nnop\n.endr\n" before "\n.rept " #gap "\nnop\n.endr\n" branches         \
                         "addiu %0, %0, 256\naddiu %0, %0, 512\nb 9f\nnop\n" TARGET(1, 1, 2)       \
                             TARGET(2, 4, 8) TARGET(3, 16, 32) TARGET(4, 64, 128) "9:\n.set pop\n" \
                         : "+r"(r)                                                                 \
                         :                                                                         \
                         : "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9", "$10", "$11", "$12",    \
                           "$13", "$14", "$15", "$24", "$25", "$f1", "$f2", "$f3", "hi", "lo");    \
        EI();                                                                                      \
        printf("fpua: %s %d %d %s %d %x\n", name, gap, count, branch_name, offset, (unsigned)r);   \
    } while (0)

#define COUNTS(name, before, gap, pad, branch, branch_name, offset)                                \
    RUN(name, before, gap, pad, 2, branch_name, branch " 1f\n" branch " 2f\n", offset);            \
    RUN(name, before, gap, pad, 3, branch_name, branch " 1f\n" branch " 2f\n" branch " 3f\n",      \
        offset);                                                                                   \
    RUN(name, before, gap, pad, 4, branch_name,                                                    \
        branch " 1f\n" branch " 2f\n" branch " 3f\n" branch " 4f\n", offset)

#define PLACES(name, before, branch, branch_name)                                                  \
    COUNTS(name, before, 0, 1, branch, branch_name, 0);                                            \
    COUNTS(name, before, 0, 0, branch, branch_name, 1);                                            \
    COUNTS(name, before, 1, 0, branch, branch_name, 0);                                            \
    COUNTS(name, before, 1, 1, branch, branch_name, 1);                                            \
    COUNTS(name, before, 2, 1, branch, branch_name, 0);                                            \
    COUNTS(name, before, 2, 0, branch, branch_name, 1);                                            \
    COUNTS(name, before, 3, 0, branch, branch_name, 0);                                            \
    COUNTS(name, before, 3, 1, branch, branch_name, 1)

#define BRANCHES(name, before)                                                                     \
    PLACES(name, before, "bc1t", "bc1t");                                                          \
    PLACES(name, before, "bc1tl", "bc1tl");                                                        \
    PLACES(name, before, "beq $0, $0,", "beq")

int main(void) {
    printf("fpua: starting\n");
    BRANCHES("nop", "nop");
    BRANCHES("compare", "c.eq.s $f0, $f0");
    BRANCHES("add.s", "add.s $f1, $f0, $f0");
    BRANCHES("mtc1", "mtc1 $0, $f2");
    BRANCHES("ctc1", "ctc1 $8, $31");
    BRANCHES("div.s", "div.s $f3, $f0, $f0");
    BRANCHES("mult", "mult $0, $0");
    BRANCHES("addiu", "addiu $8, $8, 1");
    printf("fpu_branch_after_probe finished: ok\n");
    SleepThread();
    return 0;
}
