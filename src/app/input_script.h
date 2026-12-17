#pragma once

#include "common/types.h"
#include "gs/display.h"
#include "iop/pad.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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
//     cross after still:0.5           when the picture hasn't changed for 0.5 s, counted from when
//                                     the step before let go of its button
//     cross after change              when the picture changes sharply, as at a cut
//     cross after new:0.5             when the picture has been still for 0.5 s on something
//                                     unlike what it showed when the step before happened, and
//                                     not mostly blank: the next screen, past any black or loading
//                                     screen, however it fades in and however long it takes
//     wait after file:MOVIE.PSS +3    any of them 3 s later; "wait" does nothing
//     left:128,0 for 4 after 1        a stick held at a position for 4 s
//     right for 37 after 2            a button held for 37 s, rather than about one
//     pad2 cross after 2              a button or a stick of the controller in port 2, which is
//                                     plugged in if any step names it
//
// A step with no trigger comes straight after the one before. Triggers are looked at as each
// field ends, in guest time, so a run with the same script does the same however it's run.
struct ScriptStep {
    enum class Action { Press, Stick, Wait };
    enum class Trigger { After, File, Line, Memory, Still, Change, New };

    std::string text; // As written
    Action action = Action::Wait;
    bool second_pad = false; // The controller in port 2, not port 1
    Pad::Button button{};
    Pad::Stick stick{};
    u8 x = 0;
    u8 y = 0;
    Tick held = 0; // How long a stick, or a button, is held: a button's own time if none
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

// Watches the picture field by field: since when it has been still, and whether it has just
// changed sharply. A blinking cursor leaves a picture still, and a cut or a new screen changes it;
// the measure is scripts/outcome.py's unlikeness, between one field's picture and the last.
class PictureWatch {
public:
    void look(const GsFrame& frame, Tick now);
    // Stops looking, and starts again from nothing.
    void forget(Tick now);
    // Counts stillness from no earlier than `from`, and forgets a change before it.
    void restart(Tick from);

    Tick still_since() const { return still_since_; }
    bool changed() const { return changed_; }

    // Keeps the picture now, to tell later whether it has settled on something else.
    void mark_start() { start_ = blocks_; }
    bool has_start() const { return !start_.empty(); }
    // Whether the picture as it settled is unlike the one kept, as a cut would be, and shows
    // something over a fifth of the screen or more.
    bool settled_elsewhere() const;

private:
    std::vector<float> start_;   // The picture when the waiting step began
    std::vector<float> blocks_;  // The picture as the last field ended, in blocks
    std::vector<float> settled_; // The picture since when it has been still
    u32 width_ = 0;
    u32 height_ = 0;
    Tick still_since_ = 0;
    bool changed_ = false;
};

class InputScript {
public:
    explicit InputScript(std::vector<ScriptStep> steps) : steps_{std::move(steps)} {}

    bool empty() const { return steps_.empty(); }
    bool finished() const { return done_ == steps_.size(); }
    // The step waiting for its trigger, numbered from 1, if any: one that never comes is where a
    // recipe broke.
    std::optional<std::pair<std::size_t, std::string>> waiting() const {
        if (finished()) {
            return std::nullopt;
        }
        return std::pair{done_ + 1, steps_[done_].text};
    }

    // What the guest did, from whichever domain's thread, with its guest time.
    void heard_line(std::string_view text, Tick time);
    void heard_read(std::string_view path, Tick time);

    // At the end of a field, at `now`: carries out every step whose trigger has come, each at
    // its own time, and prints each as "step <n> at <cycle> cycles: <text>".
    void advance(Ps2& ps2, Tick now);

    // Hears of each step as it's carried out, as "step <n>: <text>" with its time: a milestone.
    std::function<void(std::string_view step, Tick time)> on_step;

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
    Tick since_ = 0;    // When the last step happened
    Tick released_ = 0; // When the buttons and sticks steps hold are let go
    std::vector<Fired> fired_;

    std::mutex heard_lock_;
    std::vector<Heard> heard_;

    PictureWatch picture_;
};
