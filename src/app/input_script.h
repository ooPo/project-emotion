#pragma once

#include "common/types.h"
#include "iop/pad.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct Ps2;

// A recipe of input as steps, each waiting for something the game does, counted from when the
// step before it happened, so that a run that loads faster or slower still presses at the same
// point in what the game does. A step is an action and a trigger:
//
//     cross after 2.5                 2.5 s after the step before
//     start after file:SZ/SONIC.ELF   when the game reads a file on the disc
//     cross after line:Loaded         when a line of the EE's or IOP's console holds the text
//     cross after memory:0x3A1F20=5   when a word of RAM holds a value
//     cross after still:0.5           when the picture hasn't changed for 0.5 s
//     cross after change              when the picture changes sharply, as at a cut
//     wait after file:MOVIE.PSS +3    any of them 3 s later; "wait" does nothing
//     left:128,0 for 4 after 1        a stick held at a position for 4 s
//
// A step with no trigger comes straight after the one before. Triggers are looked at as each
// field ends, in guest time, so a run with the same script does the same however it's run.
struct ScriptStep {
    enum class Action { Press, Stick, Wait };
    enum class Trigger { After, File, Line, Memory, Still, Change };

    std::string text; // As written
    Action action = Action::Wait;
    Pad::Button button{};
    Pad::Stick stick{};
    u8 x = 0;
    u8 y = 0;
    Tick held = 0; // How long a stick is held
    Trigger trigger = Trigger::After;
    std::string subject; // A file's path or a line's text
    u32 address = 0;
    u32 value = 0;
    Tick span = 0;  // After's wait, or how long the picture must be still
    Tick delay = 0; // Added once the trigger comes
};

std::expected<ScriptStep, std::string> parse_step(std::string_view text);

// A button by its name: "cross", "start", "left" for the D-pad, and so on.
std::optional<Pad::Button> button_named(std::string_view name);

class InputScript {
public:
    explicit InputScript(std::vector<ScriptStep> steps) : steps_{std::move(steps)} {}

    bool empty() const { return steps_.empty(); }
    bool finished() const { return done_ == steps_.size(); }

    // What the guest did, from whichever domain's thread, with its guest time.
    void heard_line(std::string_view text, Tick time);
    void heard_read(std::string_view path, Tick time);

    // At the end of a field, at `now`: carries out every step whose trigger has come, each at
    // its own time, and prints each as "step <n> at <cycle> cycles: <text>".
    void advance(Ps2& ps2, Tick now);

    // What has been done, beside a saved state, so that a run resumed from it carries on: a
    // step whose action was still under way, or still to come, is scheduled again.
    void save_progress(const std::filesystem::path& path) const;
    bool load_progress(const std::filesystem::path& path, Ps2& ps2);

private:
    struct Heard {
        ScriptStep::Trigger kind;
        std::string text;
        Tick time;
    };
    struct Fired {
        std::size_t step;
        Tick time;
    };

    std::optional<Tick> fires_at(Ps2& ps2, const ScriptStep& step, Tick now);
    void act(Ps2& ps2, const ScriptStep& step, Tick time, Tick now) const;
    bool wants_picture() const;

    std::vector<ScriptStep> steps_;
    std::size_t done_ = 0;
    Tick since_ = 0; // When the last step happened
    std::vector<Fired> fired_;

    std::mutex heard_lock_;
    std::vector<Heard> heard_;

    // The picture as it was last seen, in blocks, and since when it has been still.
    std::vector<float> picture_;
    u32 picture_width_ = 0;
    u32 picture_height_ = 0;
    Tick still_since_ = 0;
    bool changed_ = false;
};
