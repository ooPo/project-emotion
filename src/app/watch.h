#pragma once

#include "app/input_script.h"
#include "app/options.h"
#include "common/types.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>

struct Ps2;

// With --watch-picture, the picture as each field ends: when it settles, starts to move and
// changes sharply, as a step waiting on it would see, for scripts/recipe-steps.
struct PictureLog {
    PictureWatch watch;
    bool still = false;

    void look(const GsFrame& frame, Tick now);
};

// Tells of each read of a file on a disc, with its guest time, whether it's the file's first and
// which of the file's sectors it is: milestones a game reaches, such as a film or a level
// loading, where it prints nothing. A read of a sector in no file comes with no name and the
// sector of the disc.
using FileRead = std::function<void(std::string_view path, Tick time, bool first, u32 sector)>;

// What a run listens for in what the guest does: lines of the EE's and IOP's consoles, reads of
// the disc's files and steps of the --step script, any of which may be the milestone that
// --milestone-frame waits for, or the line --stop-on does. They come from any domain's thread.
struct Watch {
    static constexpr Tick no_milestone = ~Tick{0};

    explicit Watch(const Options& asked) : options{asked} {}

    const Options& options;
    InputScript* script = nullptr; // The --step script, if any
    std::optional<PictureLog> picture;
    // Set once a console line holds --stop-on's text.
    std::atomic<bool> stop_seen = false;
    // The guest time of the first milestone holding --milestone-frame's text, once it comes.
    std::atomic<Tick> milestone_seen = no_milestone;

    // A milestone: a console line, the first read of a file on the disc, or a step. `time` gives
    // its guest time.
    void milestone(std::string_view text, const std::function<Tick()>& time);

    // A line logged with a tag, which counts if it's from the EE's console or the IOP's.
    void console(std::string_view tag, std::string_view message, const std::function<Tick()>& time);

    // Hears reads of the disc's files, printed with --stats and watched for --milestone-frame
    // and the script; nothing, if none of those wants them.
    FileRead disc_reads();
};

// Puts a disc in the drive: an .iso, a raw .bin or a .cue sheet. Images of plain sectors too big
// for a CD are DVDs. `file_read`, if any, hears of each read of a file.
bool insert_disc(Ps2& ps2, const std::filesystem::path& path, FileRead file_read);

// The IOP has no console device. Its print routines are in RAM, and ps2tek lists where they land,
// so this catches their arguments and logs each line as "iop console". The addresses suit the
// BIOSes ps2tek's authors tested.
// Logs what the IOP's software writes to its console. With `takes_writes`, a write is also
// answered as taken whole, in place of the BIOS's own routine: see --console-takes-writes.
void capture_iop_console(Ps2& ps2, bool takes_writes = false);

// Puts a console port on the IOP's bus, which a PS2 doesn't have: a byte written to 0x1F802023
// is logged with its line as "iop console". The address is where a PlayStation development
// board's serial port took a byte. It's for a BIOS whose print routines aren't where Sony's
// are. The device lives as long as what's returned.
std::unique_ptr<IoDevice> add_iop_console_port(Ps2& ps2);
