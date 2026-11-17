// The EE's half of the SIF probe: loads sif_probe_iop.c's module from host:, then times round
// trips to the IOP with Count, which counts EE cycles. scripts/sif-probe runs it on the PS2
// through ps2link, and in the emulator, and compares what each prints.
//
// Each line it prints is "sif_probe: <kind> <cycles>...", one number for each round:
//   reads    64 back-to-back reads of SMFLG, each timed alone: what one look at a SIF register
//            costs the EE, which every round trip below pays while it waits
//   mailbox  setting a spare bit in MSFLG until the IOP's thread sets it in SMFLG
//   command  sending SIF command 0 until the IOP's answer, command 1, reaches its handler here
//   rpc      a call to an RPC server on the IOP that returns at once, as a loader's calls go
// Nothing prints while a kind runs, since printing goes through the IOP.

#include <kernel.h>
#include <loadfile.h>
#include <sifcmd.h>
#include <sifrpc.h>
#include <stdio.h>
#include <string.h>

#define ROUNDS 64
#define MAILBOX_BIT 0x100
#define RPC_SERVER 0x51F0BE00
#define PATIENCE 100000000 // Polls without an answer before a round gives up

// The program runs in user mode, where the kernel maps the registers at their physical addresses.
#define MSFLG (*(volatile u32*)0x1000F220)
#define SMFLG (*(volatile u32*)0x1000F230)

static inline u32 count(void) {
    u32 value;
    __asm__ volatile("mfc0 %0, $9\n\tsync.p" : "=r"(value));
    return value;
}

static u32 times[ROUNDS];

static void print(const char* kind, int rounds) {
    printf("sif_probe: %s", kind);
    for (int i = 0; i < rounds; ++i) {
        printf(" %u", (unsigned)times[i]);
    }
    printf("\n");
}

static void reads(void) {
    for (int i = 0; i < ROUNDS; ++i) {
        const u32 start = count();
        (void)SMFLG;
        times[i] = count() - start;
    }
    print("reads", ROUNDS);
}

static int mailbox(void) {
    int i = 0;
    for (; i < ROUNDS; ++i) {
        u32 polls = 0;
        const u32 start = count();
        MSFLG = MAILBOX_BIT; // The EE's write sets
        while (!(SMFLG & MAILBOX_BIT) && ++polls < PATIENCE) {
        }
        times[i] = count() - start;
        SMFLG = MAILBOX_BIT; // and clears
        if (polls == PATIENCE) {
            break;
        }
    }
    print("mailbox", i);
    return i == ROUNDS;
}

static SifCmdHandlerData_t handlers[4];
static volatile u32 answered_at;
static volatile int answered;
static u32 packet[4] __attribute__((aligned(64)));

static void pong(void* data, void* harg) {
    (void)data;
    (void)harg;
    answered_at = count();
    answered = 1;
}

static int command(void) {
    SifSetCmdBuffer(handlers, 4);
    SifAddCmdHandler(1, pong, NULL);
    int i = 0;
    for (; i < ROUNDS; ++i) {
        u32 polls = 0;
        answered = 0;
        const u32 start = count();
        SifSendCmd(0, packet, sizeof(packet), NULL, NULL, 0);
        while (!answered && ++polls < PATIENCE) {
        }
        times[i] = answered_at - start;
        if (!answered) {
            break;
        }
    }
    print("command", i);
    return i == ROUNDS;
}

static SifRpcClientData_t client __attribute__((aligned(64)));
static u32 rpc_buffer[16] __attribute__((aligned(64)));

static int rpc(void) {
    for (int tries = 0; client.server == NULL; ++tries) {
        if (SifBindRpc(&client, RPC_SERVER, 0) < 0 || tries == 1000) {
            printf("sif_probe: can't bind the IOP's RPC server\n");
            return 0;
        }
        if (client.server == NULL) {
            nopdelay();
        }
    }
    for (int i = 0; i < ROUNDS; ++i) {
        const u32 start = count();
        SifCallRpc(&client, 0, 0, rpc_buffer, 16, rpc_buffer, 16, NULL, NULL);
        times[i] = count() - start;
    }
    print("rpc", ROUNDS);
    return 1;
}

int main(void) {
    printf("sif_probe: starting\n");
    SifInitRpc(0);
    SifLoadFileInit();
    const int id = SifLoadModule("host:sif_probe_iop.irx", 0, NULL);
    if (id < 0) {
        printf("sif_probe finished: FAILED, module %d\n", id);
        SleepThread();
    }
    reads();
    const int ok = mailbox() && command() && rpc();
    printf("sif_probe finished: %s\n", ok ? "ok" : "FAILED");
    SleepThread();
    return 0;
}
