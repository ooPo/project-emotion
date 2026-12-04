#pragma once

#include "machine/ps2.h"
#include "target/frames.h"

#include <atomic>
#include <functional>
#include <memory>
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

    // Whether a program is running, so that time should move.
    bool running() const { return false; }
    // Runs a little of the machine's time.
    void run_slice() {}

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
    std::atomic<bool> entry_seen_ = false;
    Link* link_ = nullptr;
    bool closing_ = false;
};

// The BIOS's version as rom0:ROMVER has it, read from the ROM's directory; empty if there's
// none to read.
std::string rom_version(std::span<const u8> rom);

} // namespace target
