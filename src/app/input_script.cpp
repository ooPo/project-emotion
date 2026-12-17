#include "app/input_script.h"

#include "machine/ps2.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <print>
#include <utility>

namespace {

constexpr double ee_cycles_per_second = 294'912'000.0;
// How long a press holds its button, as the fixed-time presses do.
constexpr Tick press_held = 300'000'000 * ticks_per_ee_cycle;

// The picture is looked at in squares of this many pixels, as scripts/outcome.py does, and a
// change in a square's colour up to `shading` is grain or a fade, not a change in what it shows.
constexpr u32 picture_block = 16;
constexpr float shading = 8.0F;
// Between two looks a field apart, a picture is still while it scores up to this, as a blinking
// cursor does, and has changed sharply past this, as at a cut; see unlikeness().
constexpr float still_unlikeness = 0.05F;
constexpr float change_unlikeness = 0.35F;
// A new screen, for new:, shows something over at least this share of the picture, so that a
// black or loading screen on the way to it doesn't count.
constexpr float full_screen = 0.2F;

std::optional<Tick> parse_seconds(std::string_view text) {
    double seconds = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seconds);
    if (error != std::errc{} || end != text.data() + text.size() || seconds < 0) {
        return std::nullopt;
    }
    return static_cast<Tick>(std::llround(seconds * ee_cycles_per_second)) * ticks_per_ee_cycle;
}

std::optional<u32> parse_number(std::string_view text) {
    int base = 10;
    if (text.starts_with("0x")) {
        text.remove_prefix(2);
        base = 16;
    }
    u32 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (error != std::errc{} || end != text.data() + text.size() || text.empty()) {
        return std::nullopt;
    }
    return value;
}

std::vector<std::string_view> words_of(std::string_view text) {
    std::vector<std::string_view> words;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t start = text.find_first_not_of(' ', at);
        if (start == std::string_view::npos) {
            break;
        }
        const std::size_t end = std::min(text.find(' ', start), text.size());
        words.push_back(text.substr(start, end - start));
        at = end;
    }
    return words;
}

// A picture's average colour in each block, as scripts/outcome.py takes it.
std::vector<float> blocks_of(const GsFrame& frame) {
    const u32 across = frame.width / picture_block;
    const u32 down = frame.height / picture_block;
    std::vector<float> blocks(static_cast<std::size_t>(across) * down * 3, 0.0F);
    for (u32 y = 0; y < down * picture_block; ++y) {
        for (u32 x = 0; x < across * picture_block; ++x) {
            const u32 pixel = frame.pixels[static_cast<std::size_t>(y) * frame.width + x];
            float* block =
                &blocks[(static_cast<std::size_t>(y / picture_block) * across + x / picture_block) *
                        3];
            block[0] += static_cast<float>(pixel & 0xFF);
            block[1] += static_cast<float>((pixel >> 8) & 0xFF);
            block[2] += static_cast<float>((pixel >> 16) & 0xFF);
        }
    }
    for (float& value : blocks) {
        value /= static_cast<float>(picture_block * picture_block);
    }
    return blocks;
}

// scripts/outcome.py's unlikeness: the blocks' difference over how far each picture strays from
// its background, the colour most of its blocks have, each less shading.
// The colour most of a picture's blocks have.
std::array<int, 3> background_of(const std::vector<float>& blocks) {
    std::vector<std::array<int, 3>> colours;
    for (std::size_t i = 0; i + 2 < blocks.size(); i += 3) {
        colours.push_back({static_cast<int>(std::lround(blocks[i])),
                           static_cast<int>(std::lround(blocks[i + 1])),
                           static_cast<int>(std::lround(blocks[i + 2]))});
    }
    std::ranges::sort(colours);
    std::array<int, 3> best{};
    std::size_t most = 0;
    for (std::size_t i = 0; i < colours.size();) {
        std::size_t j = i;
        while (j < colours.size() && colours[j] == colours[i]) {
            ++j;
        }
        if (j - i > most) {
            most = j - i;
            best = colours[i];
        }
        i = j;
    }
    return best;
}

// How much of a picture shows something: the share of its blocks unlike its background, past
// shading. A black or loading screen shows little.
float fullness(const std::vector<float>& blocks) {
    const auto back = background_of(blocks);
    std::size_t full = 0;
    for (std::size_t i = 0; i + 2 < blocks.size(); i += 3) {
        for (std::size_t k = 0; k < 3; ++k) {
            if (std::abs(blocks[i + k] - static_cast<float>(back[k])) > shading) {
                ++full;
                break;
            }
        }
    }
    return blocks.empty() ? 0.0F : static_cast<float>(full) / static_cast<float>(blocks.size() / 3);
}

float unlikeness(const std::vector<float>& a, const std::vector<float>& b) {
    const auto beyond = [](float amount) { return std::max(0.0F, std::abs(amount) - shading); };

    const auto back_a = background_of(a);
    const auto back_b = background_of(b);
    float difference = 0;
    float content = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        difference += beyond(a[i] - b[i]);
        content += beyond(a[i] - static_cast<float>(back_a[i % 3])) +
                   beyond(b[i] - static_cast<float>(back_b[i % 3]));
    }
    return difference / std::max(content, 1.0F);
}

// How long a step's action holds its button or stick, if it has one.
Tick held_for(const ScriptStep& step) {
    if (step.action == ScriptStep::Action::Wait) {
        return 0;
    }
    return step.held != 0 ? step.held : press_held;
}

} // namespace

std::optional<Pad::Button> button_named(std::string_view name) {
    constexpr std::array<std::pair<std::string_view, Pad::Button>, 16> names = {{
        {"select", Pad::Button::Select},
        {"l3", Pad::Button::L3},
        {"r3", Pad::Button::R3},
        {"start", Pad::Button::Start},
        {"up", Pad::Button::Up},
        {"right", Pad::Button::Right},
        {"down", Pad::Button::Down},
        {"left", Pad::Button::Left},
        {"l2", Pad::Button::L2},
        {"r2", Pad::Button::R2},
        {"l1", Pad::Button::L1},
        {"r1", Pad::Button::R1},
        {"triangle", Pad::Button::Triangle},
        {"circle", Pad::Button::Circle},
        {"cross", Pad::Button::Cross},
        {"square", Pad::Button::Square},
    }};

    for (const auto& [text, button] : names) {
        if (text == name) {
            return button;
        }
    }
    return std::nullopt;
}

std::expected<ScriptStep, std::string> parse_step(std::string_view text) {
    ScriptStep step;
    step.text = std::string{text};
    std::vector<std::string_view> words = words_of(text);
    const auto fail = [&](std::string_view why) {
        return std::unexpected{std::format("step \"{}\": {}", text, why)};
    };
    if (!words.empty() && words[0] == "pad2") {
        step.second_pad = true;
        words.erase(words.begin());
    }
    if (words.empty()) {
        return fail("it's empty");
    }

    // The action.
    std::size_t at = 1;
    const std::string_view action = words[0];
    if (action == "wait") {
        step.action = ScriptStep::Action::Wait;
    } else if (const std::size_t colon = action.find(':'); colon != std::string_view::npos) {
        const std::string_view name = action.substr(0, colon);
        const std::string_view position = action.substr(colon + 1);
        const std::size_t comma = position.find(',');
        const auto x = parse_number(position.substr(0, comma));
        // No comma leaves y empty, which isn't a number.
        const auto y = parse_number(comma == std::string_view::npos ? std::string_view{}
                                                                    : position.substr(comma + 1));
        if ((name != "left" && name != "right") || !x || !y || *x > 255 || *y > 255) {
            return fail("a stick is left:<x>,<y> or right:<x>,<y>, each from 0 to 255");
        }
        if (words.size() < 3 || words[1] != "for") {
            return fail("a stick needs \"for <seconds>\"");
        }
        const auto held = parse_seconds(words[2]);
        if (!held) {
            return fail("a stick's time is in seconds");
        }
        step.action = ScriptStep::Action::Stick;
        step.stick = name == "left" ? Pad::Stick::Left : Pad::Stick::Right;
        step.x = static_cast<u8>(*x);
        step.y = static_cast<u8>(*y);
        step.held = *held;
        at = 3;
    } else if (const auto button = button_named(action)) {
        step.action = ScriptStep::Action::Press;
        step.button = *button;
        if (words.size() > 1 && words[1] == "for") {
            const auto held = words.size() > 2 ? parse_seconds(words[2]) : std::nullopt;
            if (!held || *held == 0) {
                return fail("a button's time is in seconds");
            }
            step.held = *held;
            at = 3;
        }
    } else {
        return fail("it starts with a button, a stick or \"wait\"");
    }

    // The trigger, if any, and a delay after it.
    if (at == words.size()) {
        return step;
    }
    if (words[at] != "after" || at + 1 == words.size()) {
        return fail("the action is followed by \"after <trigger>\"");
    }
    const std::string_view trigger = words[at + 1];
    std::size_t next = at + 2;
    if (trigger.starts_with("file:")) {
        step.trigger = ScriptStep::Trigger::File;
        step.subject = std::string{trigger.substr(5)};
    } else if (trigger.starts_with("line:")) {
        // The text runs to a "+<seconds>" or the end, and may hold spaces.
        step.trigger = ScriptStep::Trigger::Line;
        const std::size_t start = text.find("line:") + 5;
        const std::size_t plus = text.rfind(" +");
        const std::size_t end = plus != std::string_view::npos && plus > start ? plus : text.size();
        step.subject = std::string{text.substr(start, end - start)};
        next = words.size();
        if (end != text.size()) {
            next = words.size() - 1;
        }
    } else if (trigger.starts_with("memory:")) {
        const std::string_view rest = trigger.substr(7);
        const std::size_t equals = rest.find('=');
        const auto address = parse_number(rest.substr(0, equals));
        const auto value =
            equals == std::string_view::npos ? std::nullopt : parse_number(rest.substr(equals + 1));
        if (!address || !value || *address % 4 != 0) {
            return fail("memory is memory:<word's address>=<value>");
        }
        step.trigger = ScriptStep::Trigger::Memory;
        step.address = *address;
        step.value = *value;
    } else if (trigger.starts_with("still:")) {
        const auto span = parse_seconds(trigger.substr(6));
        if (!span) {
            return fail("still is still:<seconds>");
        }
        step.trigger = ScriptStep::Trigger::Still;
        step.span = *span;
    } else if (trigger.starts_with("new:")) {
        const auto span = parse_seconds(trigger.substr(4));
        if (!span) {
            return fail("new is new:<seconds>");
        }
        step.trigger = ScriptStep::Trigger::New;
        step.span = *span;
    } else if (trigger == "change") {
        step.trigger = ScriptStep::Trigger::Change;
    } else if (const auto span = parse_seconds(trigger)) {
        step.trigger = ScriptStep::Trigger::After;
        step.span = *span;
    } else {
        return fail("the trigger is seconds, file:, line:, memory:, still:, new: or change");
    }

    if (next < words.size()) {
        const std::string_view delay = words[next];
        const auto seconds = delay.starts_with('+') ? parse_seconds(delay.substr(1)) : std::nullopt;
        if (!seconds || next + 1 != words.size()) {
            return fail("only \"+<seconds>\" may follow the trigger");
        }
        step.delay = *seconds;
    }
    return step;
}

void PictureWatch::look(const GsFrame& frame, Tick now) {
    std::vector<float> blocks = frame.width != 0 ? blocks_of(frame) : std::vector<float>{};
    const bool same_size = frame.width == width_ && frame.height == height_ && !blocks_.empty();
    // A change is from the field before; stillness from the picture as it was when it settled,
    // so that a slow fade or scroll, little different from field to field, isn't still.
    const float change = same_size ? unlikeness(blocks_, blocks) : 1.0F;
    const float drift = same_size ? unlikeness(settled_, blocks) : 1.0F;
    if (drift > still_unlikeness) {
        still_since_ = now;
        settled_ = blocks;
    }
    changed_ = !blocks_.empty() && change > change_unlikeness;
    blocks_ = std::move(blocks);
    width_ = frame.width;
    height_ = frame.height;
}

void PictureWatch::forget(Tick now) {
    blocks_.clear();
    settled_.clear();
    start_.clear();
    still_since_ = now;
    changed_ = false;
}

void PictureWatch::restart(Tick from) {
    still_since_ = std::max(still_since_, from);
    changed_ = false;
    start_.clear();
}

bool PictureWatch::settled_elsewhere() const {
    if (start_.empty() || settled_.empty()) {
        return false;
    }
    return fullness(settled_) >= full_screen &&
           (start_.size() != settled_.size() || unlikeness(start_, settled_) > change_unlikeness);
}

void InputScript::heard_line(std::string_view text, Tick time) {
    const std::lock_guard lock{heard_lock_};
    heard_.push_back({ScriptStep::Trigger::Line, std::string{text}, time});
}

void InputScript::heard_read(std::string_view path, Tick time) {
    const std::lock_guard lock{heard_lock_};
    if (!heard_.empty() && heard_.back().kind == ScriptStep::Trigger::File &&
        heard_.back().text == path) {
        return; // The rest of a file read in pieces
    }
    heard_.push_back({ScriptStep::Trigger::File, std::string{path}, time});
}

bool InputScript::wants_picture() const {
    return !finished() && (steps_[done_].trigger == ScriptStep::Trigger::Still ||
                           steps_[done_].trigger == ScriptStep::Trigger::Change ||
                           steps_[done_].trigger == ScriptStep::Trigger::New);
}

// When `step` happens, if its trigger has come by `now`: a time, maybe still to come.
std::optional<Tick> InputScript::fires_at(Ps2& ps2, const ScriptStep& step, Tick now) {
    using Trigger = ScriptStep::Trigger;
    switch (step.trigger) {
    case Trigger::After:
        // A step only looks at the end of a field, so one due earlier happens then.
        return std::max(since_ + step.span, now);
    case Trigger::File:
    case Trigger::Line: {
        const std::lock_guard lock{heard_lock_};
        for (const Heard& heard : heard_) {
            const bool matches = step.trigger == Trigger::File
                                     ? heard.text == step.subject
                                     : heard.text.find(step.subject) != std::string::npos;
            if (heard.kind == step.trigger && heard.time >= since_ && heard.time <= now &&
                matches) {
                return std::max(heard.time + step.delay, now);
            }
        }
        return std::nullopt;
    }
    case Trigger::Memory: {
        if (now < since_) {
            return std::nullopt;
        }
        const auto ram = ps2.ram.bytes();
        const std::size_t offset = step.address % ram.size();
        u32 word = 0;
        std::memcpy(&word, ram.data() + offset, sizeof(word));
        return word == step.value ? std::optional{now + step.delay} : std::nullopt;
    }
    case Trigger::Still:
        // Counted from when the step before has let go too: a screen that's still while a
        // button is held may yet move once it's let go, and a press then would land on both.
        if (now >= released_ &&
            now - std::max({picture_.still_since(), since_, released_}) >= step.span) {
            return now + step.delay;
        }
        return std::nullopt;
    case Trigger::New:
        // The picture to be unlike is the one when the step before happened.
        if (now < since_) {
            return std::nullopt;
        }
        if (!picture_.has_start()) {
            picture_.mark_start();
            return std::nullopt;
        }
        if (now >= released_ &&
            now - std::max({picture_.still_since(), since_, released_}) >= step.span &&
            picture_.settled_elsewhere()) {
            return now + step.delay;
        }
        return std::nullopt;
    case Trigger::Change:
        if (now > since_ && picture_.changed()) {
            return now + step.delay;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

void InputScript::act(Ps2& ps2, const ScriptStep& step, Tick time, Tick now) const {
    Scheduler& scheduler = ps2.iop_scheduler;
    Pad& pad = step.second_pad ? ps2.sio2.second_pad() : ps2.sio2.pad();
    const auto at = [now](Tick when) { return std::max(when, now); };
    switch (step.action) {
    case ScriptStep::Action::Press: {
        const Pad::Button button = step.button;
        if (time >= now) {
            scheduler.schedule(time, [&pad, button] { pad.set_button(button, true); });
        }
        const Tick held = step.held != 0 ? step.held : press_held;
        scheduler.schedule(at(time + held), [&pad, button] { pad.set_button(button, false); });
        break;
    }
    case ScriptStep::Action::Stick: {
        const auto stick = step.stick;
        const u8 x = step.x;
        const u8 y = step.y;
        if (time >= now) {
            scheduler.schedule(time, [&pad, stick, x, y] { pad.set_stick(stick, x, y); });
        }
        scheduler.schedule(at(time + step.held), [&pad, stick] {
            pad.set_stick(stick, Pad::stick_centre, Pad::stick_centre);
        });
        break;
    }
    case ScriptStep::Action::Wait: break;
    }
}

void InputScript::advance(Ps2& ps2, Tick now) {
    if (wants_picture()) {
        picture_.look(ps2.gs.current_frame(), now);
    } else {
        picture_.forget(now);
    }

    while (!finished()) {
        const ScriptStep& step = steps_[done_];
        const std::optional<Tick> time = fires_at(ps2, step, now);
        if (!time) {
            break;
        }
        act(ps2, step, *time, now);
        released_ = std::max(released_, *time + held_for(step));
        std::println("step {} at {} cycles: {}", done_ + 1, *time / ticks_per_ee_cycle, step.text);
        if (on_step) {
            on_step(std::format("step {}: {}", done_ + 1, step.text), *time);
        }
        std::fflush(stdout);
        fired_.push_back({done_, *time});
        since_ = *time;
        ++done_;
        // A step that waits on the picture looks from the next field.
        picture_.restart(since_);
    }

    // What came before the step now waiting can't trigger it.
    const std::lock_guard lock{heard_lock_};
    std::erase_if(heard_, [this](const Heard& heard) { return heard.time < since_; });
}

void InputScript::save_progress(const std::filesystem::path& path) const {
    std::ofstream file{path};
    for (const Fired& fired : fired_) {
        file << fired.step << ' ' << fired.time << '\n';
    }
}

bool InputScript::load_progress(const std::filesystem::path& path, Ps2& ps2) {
    std::ifstream file{path};
    if (!file) {
        return false;
    }
    const Tick now = ps2.machine.latest_time();
    std::size_t step = 0;
    Tick time = 0;
    while (file >> step >> time) {
        if (step != done_ || step >= steps_.size()) {
            return false;
        }
        // An action that was still under way, or still to come, goes on as it would have.
        const ScriptStep& done = steps_[step];
        const Tick ends = time + held_for(done);
        released_ = std::max(released_, ends);
        if (held_for(done) != 0 && ends > now) {
            act(ps2, done, time, now);
        }
        fired_.push_back({step, time});
        since_ = time;
        ++done_;
    }
    picture_.forget(now);
    return true;
}
