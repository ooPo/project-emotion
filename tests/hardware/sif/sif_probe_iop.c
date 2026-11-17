// The IOP's half of the SIF probe: answers the EE three ways, so that sif_probe.c can time each
// round trip with Count. Loaded by sif_probe.c from host:; scripts/sif-probe runs the pair.
//
// - Mailbox: a thread polls MSFLG for a spare bit (0x100), clears it, and sets the same bit in
//   SMFLG. It stops after MAILBOX_ROUNDS answers, or once it has polled for long enough without
//   one, so it never outlives the probe.
// - Command: user SIF command 0, sent from the EE over SIF1, answered from its handler with user
//   command 1 over SIF0.
// - RPC: a server that returns at once, as the RPC calls a game's loader makes go.

#include "irx_imports.h"

#define MAILBOX_BIT 0x100
#define MAILBOX_ROUNDS 64
#define MAILBOX_PATIENCE 50000000 // Polls without an answer before giving up (seconds of them)
#define RPC_SERVER 0x51F0BE00

#define MSFLG (*(volatile u32*)0xBD000020)
#define SMFLG (*(volatile u32*)0xBD000030)

static SifCmdHandlerData_t handlers[4];
static u32 reply[4] __attribute__((aligned(16)));

static void ping(void* data, void* harg) {
    (void)data;
    (void)harg;
    isceSifSendCmd(1, reply, sizeof(reply), NULL, NULL, 0);
}

static void mailbox(void* arg) {
    (void)arg;
    for (int round = 0; round < MAILBOX_ROUNDS; ++round) {
        u32 polls = 0;
        while (!(MSFLG & MAILBOX_BIT)) {
            if (++polls == MAILBOX_PATIENCE) {
                printf("sif_probe: the IOP's mailbox thread gave up at round %d\n", round);
                return;
            }
        }
        MSFLG = MAILBOX_BIT; // The IOP's write clears
        SMFLG = MAILBOX_BIT; // and sets
    }
}

static SifRpcDataQueue_t queue;
static SifRpcServerData_t server;
static u32 rpc_buffer[16] __attribute__((aligned(16)));

static void* answer(int function, void* buffer, int length) {
    (void)function;
    (void)length;
    return buffer;
}

static void rpc(void* arg) {
    (void)arg;
    sceSifSetRpcQueue(&queue, GetThreadId());
    sceSifRegisterRpc(&server, RPC_SERVER, answer, rpc_buffer, NULL, NULL, &queue);
    sceSifRpcLoop(&queue);
}

static void start(void (*function)(void*), u32 priority) {
    iop_thread_t thread = {TH_C, 0, function, 0x800, priority};
    StartThread(CreateThread(&thread), NULL);
}

int _start(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    sceSifSetCmdBuffer(handlers, 4);
    sceSifAddCmdHandler(0, ping, NULL);
    // The mailbox thread polls without sleeping, so it goes below everything else, which leaves
    // the IOP's own threads (loading this module, the RPC server, host: through the network) free
    // to run; it only gets the IOP while they wait.
    start(mailbox, USER_LOWEST_PRIORITY);
    start(rpc, 40);
    printf("sif_probe: the IOP is ready\n");
    return MODULE_RESIDENT_END;
}
