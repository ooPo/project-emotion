// Whether a run of branches in each other's delay slots goes by more than where it sits in
// its pair, on a real PS2: by where it sits in its 64-byte line of the instruction cache, and
// by whether the cache and the branch predictor have seen it before. Loaded through ps2link;
// scripts/fpu-probe --set branch-after runs it on the console and in the emulator and
// compares. Each case is run four times: with the instruction cache flushed first, twice more
// as it is, and once more after another flush. It prints, for each,
//   fpua: <branch> <count> <place> <which> <bits>
// where count is the branches in the run, place the first branch's word in its line, 0 to 15,
// which is the time of the four, and bits mark what ran: 1 and 2 for the two instructions at
// the first branch's target, 4 and 8 at the second's, 16 and 32 at the third's, 64 and 128 at
// the fourth's, and 256 and 512 for the two that follow the last branch in memory.
//
// Interrupts are off for each run: one taken inside it returns to the wrong branch, and the
// answer is then anything. No J among the branches: with a branch in J's delay slot the
// console never came back.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define TARGET(label, low, high)                                                                   \
    #label ":\naddiu %0, %0, " #low "\naddiu %0, %0, " #high "\nb 9f\nnop\n"

static const char* const times[4] = {"flushed", "second", "third", "flushed-again"};

#define RUN(count, branch_name, branches, place)                                                   \
    do {                                                                                           \
        for (u32 time = 0; time < 4; ++time) {                                                     \
            u32 r = 0;                                                                             \
            if (time == 0 || time == 3) {                                                          \
                FlushCache(2);                                                                     \
            }                                                                                      \
            DI();                                                                                  \
            __asm__ volatile(".set push\n.set noreorder\nc.eq.s $f0, $f0\nb 8f\nnop\n"             \
                             ".align 6\n8:\n.rept " #place "\nnop\n.endr\n" branches               \
                             "addiu %0, %0, 256\naddiu %0, %0, 512\nb 9f\nnop\n" TARGET(1, 1, 2)   \
                                 TARGET(2, 4, 8) TARGET(3, 16, 32)                                 \
                                     TARGET(4, 64, 128) "9:\n.set pop\n"                           \
                             : "+r"(r)                                                             \
                             :                                                                     \
                             : "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9", "$10", "$11",       \
                               "$12", "$13", "$14", "$15", "$24", "$25");                          \
            EI();                                                                                  \
            printf("fpua: %s %d %d %s %x\n", branch_name, count, place, times[time], (unsigned)r); \
        }                                                                                          \
    } while (0)

#define COUNTS(branch, branch_name, place)                                                         \
    RUN(2, branch_name, branch " 1f\n" branch " 2f\n", place);                                     \
    RUN(3, branch_name, branch " 1f\n" branch " 2f\n" branch " 3f\n", place);                      \
    RUN(4, branch_name, branch " 1f\n" branch " 2f\n" branch " 3f\n" branch " 4f\n", place)

#define PLACES(branch, branch_name)                                                                \
    COUNTS(branch, branch_name, 0);                                                                \
    COUNTS(branch, branch_name, 1);                                                                \
    COUNTS(branch, branch_name, 2);                                                                \
    COUNTS(branch, branch_name, 3);                                                                \
    COUNTS(branch, branch_name, 4);                                                                \
    COUNTS(branch, branch_name, 5);                                                                \
    COUNTS(branch, branch_name, 6);                                                                \
    COUNTS(branch, branch_name, 7);                                                                \
    COUNTS(branch, branch_name, 8);                                                                \
    COUNTS(branch, branch_name, 9);                                                                \
    COUNTS(branch, branch_name, 10);                                                               \
    COUNTS(branch, branch_name, 11);                                                               \
    COUNTS(branch, branch_name, 12);                                                               \
    COUNTS(branch, branch_name, 13);                                                               \
    COUNTS(branch, branch_name, 14);                                                               \
    COUNTS(branch, branch_name, 15)

int main(void) {
    printf("fpua: starting\n");
    PLACES("bc1t", "bc1t");
    PLACES("bc1tl", "bc1tl");
    PLACES("beq $0, $0,", "beq");
    PLACES("beql $0, $0,", "beql");
    printf("fpu_branch_after_probe finished: ok\n");
    SleepThread();
    return 0;
}
