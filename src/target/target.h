#pragma once

#include "iop/host_files.h"
#include "machine/ps2.h"
#include "target/frames.h"

#include <array>
#include <atomic>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace target {

// The emulator as a target of ps2mcp's (docs/ps2mcp-target.md): it answers the host's requests
// against a machine it owns. The machine's time moves only while a program runs.
class Target {
public:
    // Makes the machine, new each time, with whatever the program running the target puts in
    // it: a state is loaded into a machine that hasn't run, so stopping a program takes another.
    using Make = std::function<Ps2()>;
    // Puts in a machine just made whatever goes with it, where it stands.
    using Prepare = std::function<void(Ps2&)>;

    // `machine` is which one `make` makes, for the identity: reference, playable or realtime.
    Target(Make make, std::string machine, Prepare prepare = {});

    // Boots the machine's BIOS to where the kernel is about to start OSDSYS, and keeps that as
    // the state every program starts from. False if it isn't reached within `limit`. Without
    // this the machine is as `make` made it, which is what a test of one request wants.
    bool boot(Tick limit);

    // Where replies and events go. None while no host is connected.
    void attach(Link* link) { link_ = link; }

    // Takes a frame from the host: a request is answered through the link.
    void receive(const Frame& frame);

    // Whether a program is running and someone has asked after it lately, so that time
    // should move.
    bool running() const { return running_ && !held_ && unasked_ < park_after; }
    // Runs a hundredth of a second of the machine's time, and sends what came of it: what was
    // printed, and the program's end.
    void run_slice();

    // A line the machine's console printed: `source` 0 for the EE's, 1 for the IOP's. From
    // whichever thread printed it.
    void tty(u8 source, std::string_view line);

    // How long a program runs with nothing asked of the target before it's left standing
    // until something is: one that never ends would keep a processor busy for ever.
    Tick park_after = Tick{60} * 294'912'000 * ticks_per_ee_cycle;

    // Whether the last request was one after which the link closes, as RESET is.
    bool closing() const { return closing_; }

    Ps2& ps2() { return *ps2_; }

    // The identity HELLO gives: a line of key=value for each thing known.
    std::string identity();
    u64 capabilities() const;

private:
    void renew(); // A new machine, at idle if there's a state for that

    Frame hello(const Frame& request);
    Frame memory(const Frame& request, bool write);
    Frame sequence(const Frame& request);
    // What of the EE is kept while it's lent to the target, and put back after.
    struct Kept {
        std::array<u128, 32> gpr;
        u128 hi, lo;
        u64 sa;
        u32 pc, next_pc;
        bool in_delay_slot;
        u32 status, cause, epc, error_epc, bad_vaddr;
    };
    Kept keep(const EeState& state) const;
    void give_back(EeState& state, const Kept& kept);
    // Sends the EE to wait in the target's own memory, in kernel mode, keeping what it was at.
    void park(EeState& state);
    // Sets Status, counting what the performance counters count by it.
    void set_status(EeState& state, u32 status);
    Frame screenshot(const Frame& request);
    Frame display(const Frame& request);
    Frame pad(const Frame& request);
    void apply_pad();
    Frame debug(const Frame& request);
    // Holds the program where the EE is, about to run an instruction, or at the exception it
    // has just taken. `code` is the exception code the host is told, for a hold that isn't
    // an exception's.
    void hold(EeState& state, u32 code, bool at_exception);
    std::vector<u8> debug_frame() const;
    Frame run(const Frame& request);
    Frame stop(const Frame& request);
    // A file of the host's, whole; the status says why not.
    std::expected<std::vector<u8>, Status> fetch(std::string_view path);
    void launch(EeState& state);
    void watch_exception(EeState& state, u32 exception);
    // Where an address is, as the processor's kernel sees it: on a bus, or in the EE's
    // scratchpad. Nothing for an address that leads nowhere.
    struct Place {
        Bus* bus = nullptr; // Or none, for the scratchpad
        u32 address = 0;    // Physical, or the scratchpad's offset
    };
    std::optional<Place> place(u8 space, u32 address, bool write);

    Make make_;
    Prepare prepare_;
    std::string machine_;
    std::unique_ptr<Ps2> ps2_;
    std::vector<u8> idle_; // The state programs start from; empty before boot()
    // The first port's controller as PAD last set it, which stays through every new machine.
    bool pad_set_ = false;
    u16 pad_buttons_ = 0;
    std::array<u8, 4> pad_sticks_{};
    std::unique_ptr<Memory> own_; // The target's own memory in the machine (sequence.h)
    bool parked_ = false;         // The EE is waiting there, and `kept_` is what it was at
    Kept kept_{};
    Kept idle_kept_{}; // What the EE was at where the idle state was saved
    bool in_sequence_ = false;
    bool sequence_fault_ = false;
    u32 fault_steps_ = 0;
    u32 fault_results_end_ = 0;
    bool entry_seen_ = false;
    Link* link_ = nullptr;
    bool closing_ = false;

    // The program: what it is, and how it stands.
    std::vector<u8> program_;
    std::vector<std::string> arguments_;
    bool fresh_ = true;    // The machine is as it was made or loaded: no program has run in it
    bool running_ = false; // A program has been started and hasn't ended
    Tick unasked_ = 0;     // How long it has run since the host last asked anything
    enum class Ended { No, Exit, Exception } ended_ = Ended::No;
    s32 exit_code_ = 0;
    std::vector<u8> exception_; // EXCEPTION's payload
    // The exceptions the program has asked the kernel to send it, by code: those don't end it.
    u32 refill_taken_ = 0;
    u32 common_taken_ = 0;

    // The debugger. Held, the EE waits in the target's memory as it does at idle, with
    // interrupts off, and `kept_` is the program.
    EeHostDebug debug_;
    bool held_ = false;
    bool held_unsaid_ = false; // HELD hasn't been sent for it
    bool held_at_exception_ = false;
    u32 holds_ = 0;
    u32 flags_ = 0;
    u32 caught_ = 0;    // What the watch last caught: 1 a load, 2 a store
    u32 hold_code_ = 0; // The code for the next hold a HALT or a STEP asked for
    u32 frame_cause_ = 0;
    u32 frame_bad_address_ = 0;

    std::mutex printing_;
    std::string printed_[2]; // What each console has printed since the last TTY event
    std::optional<HostFiles> host_files_;
};

// The BIOS's version as rom0:ROMVER has it, read from the ROM's directory; empty if there's
// none to read.
std::string rom_version(std::span<const u8> rom);

} // namespace target
