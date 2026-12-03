#include "gif/gif.h"

#include "common/bits.h"
#include "common/usage.h"

#include <array>
#include <format>
#include <string>

namespace {

constexpr u32 gif_ctrl = 0x10003000;
constexpr u32 gif_mode = 0x10003010;
constexpr u32 gif_stat = 0x10003020;
constexpr u32 gif_tag0 = 0x10003040;
constexpr u32 gif_tag3 = 0x10003070;
constexpr u32 gif_cnt = 0x10003080;
constexpr u32 gif_p3cnt = 0x10003090;
constexpr u32 path3_count_ahead = 1u << 31;
constexpr u32 gif_p3tag = 0x100030A0;

constexpr u32 stat_path3_masked = 1u << 0;
constexpr u32 stat_path3_masked_by_vif = 1u << 1; // M3P: VIF1's MSKPATH3 (the edges suite)
constexpr u32 stat_intermittent = 1u << 2;
constexpr u32 stat_paused = 1u << 3;
constexpr u32 stat_path3_queued = 1u << 6;
constexpr u32 stat_transferring = 1u << 9;

constexpr u32 one_float = 0x3F800000;

constexpr u32 descriptor_prim = 0x0;
constexpr u32 descriptor_rgba = 0x1;
constexpr u32 descriptor_stq = 0x2;
constexpr u32 descriptor_uv = 0x3;
constexpr u32 descriptor_xyzf2 = 0x4;
constexpr u32 descriptor_xyz2 = 0x5;
constexpr u32 descriptor_fog = 0xA;
constexpr u32 descriptor_address_data = 0xE;
constexpr u32 descriptor_nop = 0xF;

constexpr u8 reg_prim = 0x00;
constexpr u8 reg_rgbaq = 0x01;
constexpr u8 reg_st = 0x02;
constexpr u8 reg_uv = 0x03;
constexpr u8 reg_xyzf2 = 0x04;
constexpr u8 reg_xyz2 = 0x05;
constexpr u8 reg_fog = 0x0A;
constexpr u8 reg_xyzf3 = 0x0C;
constexpr u8 reg_xyz3 = 0x0D;
constexpr u8 reg_hwreg = 0x54;

constexpr std::array<const char*, 16> descriptor_names = {
    "PRIM",    "RGBAQ",   "ST",  "UV",  "XYZF2", "XYZ2", "TEX0_1", "TEX0_2",
    "CLAMP_1", "CLAMP_2", "FOG", "0xB", "XYZF3", "XYZ3", "A+D",    "NOP",
};

// For the census: a GIFtag, on its path, and the registers it gives.
void note_tag(std::optional<u32> path, u64 low, u64 descriptors, u32 count) {
    const u32 format = static_cast<u32>(bits(low, 59, 58));
    const bool loops = bits(low, 14, 0) != 0;
    const u32 which = path ? *path + 1 : 0;
    usage::note("gif.tag",
                u64{which} << 8 | format | u64{bit(low, 46)} << 2 | u64{bit(low, 15)} << 3 |
                    u64{loops} << 4 | u64{count == 16} << 5,
                [&] {
                    constexpr std::array<const char*, 4> formats = {"PACKED", "REGLIST", "IMAGE",
                                                                    "IMAGE-3"};
                    std::string text =
                        which == 0 ? std::string{"no-path"} : std::format("PATH{}", which);
                    text += ' ';
                    text += formats[format];
                    if (bit(low, 46) && format == 0) {
                        text += " PRE";
                    }
                    if (bit(low, 15)) {
                        text += " EOP";
                    }
                    if (!loops) {
                        text += " NLOOP-0";
                    }
                    if (count == 16 && format < 2) {
                        text += " NREG-16";
                    }
                    return text;
                });
    if (format >= 2 || !loops) {
        return;
    }
    for (u32 i = 0; i < count; ++i) {
        const auto descriptor = static_cast<u32>((descriptors >> (i * 4)) & 0xF);
        usage::note("gif.register", u64{format} << 8 | descriptor, [&] {
            return std::format("{} {}", format == 0 ? "PACKED" : "REGLIST",
                               descriptor_names[descriptor]);
        });
    }
}

} // namespace

void Gif::attach() {
    for (Input<u128>& path : paths) {
        if (path.connected()) {
            path.set_on_data([this] { schedule_pump(); });
        }
    }
}

Gif::Gif(Scheduler& scheduler)
    : scheduler_{scheduler},
      pump_event_{scheduler.register_event("gif.pump", [this](u32) { pump(); })} {}

void Gif::schedule_pump() {
    if (!pump_scheduled_) {
        pump_scheduled_ = true;
        scheduler_.schedule(scheduler_.now() + ticks_per_bus_cycle, pump_event_);
    }
}

void Gif::set_vif_path3_mask(bool masked) {
    vif_path3_masked_ = masked;
    schedule_pump();
}

std::optional<u32> Gif::choose_path() const {
    if (active_path_) {
        return active_path_;
    }

    for (u32 i = 0; i < path_count; ++i) {
        const bool masked = i == path3 && (path3_masked_ || vif_path3_masked_);
        if (paths[i].connected() && !paths[i].empty() && !masked) {
            return i;
        }
    }
    return std::nullopt;
}

// Moves a burst of quadwords, at one per bus cycle.
void Gif::pump() {
    pump_scheduled_ = false;
    know_last_write();

    if (paused_) {
        return;
    }

    u32 moved = 0;

    while (moved < burst_quadwords_) {
        const std::optional<u32> path = choose_path();
        if (!path || paths[*path].empty()) {
            break;
        }

        // An IMAGE packet's data goes on as a run: a quadword of it is two writes of HWREG
        // and nothing else.
        if (on_gs_image && active_path_ == path && format_ == Format::Image && items_left_ > 1) {
            std::array<u128, 128> run;
            const std::size_t most =
                std::min<std::size_t>({run.size(), items_left_, burst_quadwords_ - moved});
            const std::size_t taken = paths[*path].pop_run(run.data(), most);
            send_writes(); // What was written before it goes first
            on_gs_image(std::span<const u128>{run.data(), taken});
            items_left_ -= static_cast<u32>(taken);
            if (*path == path3) {
                // Data inside an IMAGE packet, with more to come: counted and nothing else
                path3_count_ = (path3_count_ & path3_count_ahead) |
                               ((path3_count_ + static_cast<u32>(taken)) & ~path3_count_ahead);
            }
            if (items_left_ == 0 && end_of_packet_) {
                active_path_.reset();
            }
            moved += static_cast<u32>(taken);
            continue;
        }

        active_path_ = path;
        transfer(*paths[*path].try_pop());
        ++moved;
    }

    send_writes();
    if (moved > 0) {
        pump_scheduled_ = true;
        scheduler_.schedule(scheduler_.now() + moved * ticks_per_bus_cycle, pump_event_);
    }
}

// After a state is loaded, a write that interrupts may be on its way to the GS from before, and
// when it was sent isn't kept. It was no later than now, the first time anything runs here.
void Gif::know_last_write() {
    if (interrupting_write != nullptr && !last_write_known_) {
        interrupting_write->store(scheduler_.now(), std::memory_order_release);
        last_write_known_ = true;
    }
}

bool Gif::can_take_directly(u32 path) const {
    if (paused_ || (active_path_ && *active_path_ != path) || !paths[path].empty()) {
        return false;
    }
    // Idle, a path with anything waiting comes before those after it, as choose_path() would
    // have it, and PATH3 isn't taken so.
    if (!active_path_) {
        if (path == path3) {
            return false;
        }
        for (u32 before = 0; before < path; ++before) {
            if (paths[before].connected() && !paths[before].empty()) {
                return false;
            }
        }
    }
    return true;
}

bool Gif::take_directly(u32 path, const u128& quadword) {
    know_last_write();
    if (!can_take_directly(path)) {
        return false;
    }
    active_path_ = path;
    transfer(quadword);
    return true;
}

// A run of quadwords taken as take_directly() would take each, which it must be able to
// (can_take_directly()): nothing that decides so changes within a call. An IMAGE packet's
// data among them goes on as a run, as the pump sends it.
void Gif::take_run_directly(u32 path, std::span<const u128> quadwords) {
    know_last_write();
    std::size_t at = 0;
    while (at < quadwords.size()) {
        if (on_gs_image && active_path_ == path && format_ == Format::Image && items_left_ > 1) {
            const std::size_t run = std::min<std::size_t>(items_left_, quadwords.size() - at);
            send_writes();
            on_gs_image(quadwords.subspan(at, run));
            items_left_ -= static_cast<u32>(run);
            if (items_left_ == 0 && end_of_packet_) {
                active_path_.reset();
            }
            at += run;
            continue;
        }
        [[maybe_unused]] const bool taken = take_directly(path, quadwords[at]);
        assert(taken);
        ++at;
    }
}

void Gif::transfer(const u128& quadword) {
    // GIF_CNT's count of PATH3's quadwords. A packet whose data is done and that hasn't
    // ended leaves the GIF waiting for its next tag, and the count a step on already, which
    // the tag when it comes doesn't add again.
    const bool counted = active_path_ == path3;
    if (counted) {
        if ((path3_count_ & path3_count_ahead) != 0) {
            path3_count_ &= ~path3_count_ahead;
        } else {
            ++path3_count_;
        }
    }
    transfer_uncounted(quadword);
    if (counted && items_left_ == 0 && !end_of_packet_) {
        path3_count_ = (path3_count_ + 1) | path3_count_ahead;
    }
}

void Gif::transfer_uncounted(const u128& quadword) {
    if (items_left_ == 0) {
        read_tag(quadword);
        return;
    }

    switch (format_) {
    case Format::Packed:
        write_packed(next_descriptor(), quadword);
        finish_item();
        break;

    case Format::Reglist:
        for (const u64 doubleword : quadword.dwords) {
            if (items_left_ == 0) {
                break; // An odd count discards the last doubleword
            }
            const u32 descriptor = next_descriptor();
            if (descriptor < descriptor_address_data) {
                write_gs(static_cast<u8>(descriptor), doubleword);
            }
            finish_item();
        }
        break;

    case Format::Image:
        write_gs(reg_hwreg, quadword.dwords[0]);
        write_gs(reg_hwreg, quadword.dwords[1]);
        finish_item();
        break;
    }
}

void Gif::read_tag(const u128& quadword) {
    const u64 low = quadword.dwords[0];

    tag_ = quadword;
    if (active_path_ == path3) {
        path3_tag_ = static_cast<u32>(bits(low, 15, 0));
    }
    q_ = one_float;
    end_of_packet_ = bit(low, 15);
    descriptors_ = quadword.dwords[1];
    register_index_ = 0;

    const auto loops = static_cast<u32>(bits(low, 14, 0));
    const auto registers = static_cast<u32>(bits(low, 63, 60));

    register_count_ = registers == 0 ? 16 : registers;
    note_tag(active_path_, low, descriptors_, register_count_);

    switch (bits(low, 59, 58)) {
    case 0:
        format_ = Format::Packed;
        items_left_ = loops * register_count_;
        break;
    case 1:
        format_ = Format::Reglist;
        items_left_ = loops * register_count_;
        break;
    default:
        format_ = Format::Image;
        items_left_ = loops;
        break;
    }

    // PRE sets PRIM from the tag in PACKED mode only: a PS2 ignores it in REGLIST, as measured.
    if (bit(low, 46) && loops != 0 && format_ == Format::Packed) {
        write_gs(reg_prim, bits(low, 57, 47));
    }

    if (items_left_ == 0 && end_of_packet_) {
        active_path_.reset();
    }
}

u32 Gif::next_descriptor() {
    const auto descriptor = static_cast<u32>((descriptors_ >> (register_index_ * 4)) & 0xF);
    register_index_ = (register_index_ + 1) % register_count_;
    return descriptor;
}

void Gif::finish_item() {
    if (--items_left_ == 0 && end_of_packet_) {
        active_path_.reset();
    }
}

void Gif::write_packed(u32 descriptor, const u128& quadword) {
    const auto [low, high] = quadword.dwords;

    switch (descriptor) {
    case descriptor_prim: write_gs(reg_prim, bits(low, 10, 0)); break;
    case descriptor_rgba:
        write_gs(reg_rgbaq, bits(low, 7, 0) | (bits(low, 39, 32) << 8) | (bits(high, 7, 0) << 16) |
                                (bits(high, 39, 32) << 24) | (u64{q_} << 32));
        break;
    case descriptor_stq:
        write_gs(reg_st, low);
        q_ = quadword.words[2];
        break;
    case descriptor_uv: write_gs(reg_uv, bits(low, 13, 0) | (bits(low, 45, 32) << 16)); break;
    case descriptor_xyzf2:
        write_gs(bit(high, 47) ? reg_xyzf3 : reg_xyzf2,
                 bits(low, 15, 0) | (bits(low, 47, 32) << 16) | (bits(high, 27, 4) << 32) |
                     (bits(high, 43, 36) << 56));
        break;
    case descriptor_xyz2:
        write_gs(bit(high, 47) ? reg_xyz3 : reg_xyz2,
                 bits(low, 15, 0) | (bits(low, 47, 32) << 16) | (bits(high, 31, 0) << 32));
        break;
    case descriptor_fog: write_gs(reg_fog, bits(high, 43, 36) << 56); break;
    case descriptor_address_data: write_gs(static_cast<u8>(bits(high, 7, 0)), low); break;
    case descriptor_nop: break;
    default: write_gs(static_cast<u8>(descriptor), low); break;
    }
}

void Gif::write_gs(u8 address, u64 value) {
    // SIGNAL and FINISH, the two registers the GS may interrupt for being written.
    if (interrupting_write != nullptr && (address == 0x60 || address == 0x61)) {
        interrupting_write->store(scheduler_.now(), std::memory_order_release);
        last_write_known_ = true;
    }
    if (on_gs_writes) {
        held_writes_.push_back(
            {address, static_cast<u32>(value), static_cast<u32>(value >> 32), 0});
    } else if (on_gs_write) {
        on_gs_write(address, value);
    }
}

void Gif::send_writes() {
    if (!held_writes_.empty()) {
        on_gs_writes(held_writes_);
        held_writes_.clear();
    }
}

void Gif::reset() {
    active_path_.reset();
    items_left_ = 0;
    path3_masked_ = false;
    paused_ = false;
    path3_count_ &= ~path3_count_ahead; // The count itself stands

    while (paths[path3].connected() && paths[path3].try_pop()) {
    }
}

u128 Gif::read(u32 address, unsigned) {
    u128 value{};

    if (address >= fifo_address) {
        if (on_gs_read) {
            value.dwords = {on_gs_read(), on_gs_read()};
        }
        return value;
    }

    switch (address) {
    case gif_stat: {
        const bool connected = paths[path3].connected();
        const u32 queued = connected ? static_cast<u32>(paths[path3].size()) : 0;
        value.words[0] =
            (path3_masked_ ? stat_path3_masked : 0) |
            (vif_path3_masked_ ? stat_path3_masked_by_vif : 0) | (paused_ ? stat_paused : 0) |
            (intermittent_ ? stat_intermittent : 0) | (queued != 0 ? stat_path3_queued : 0) |
            (active_path_ ? stat_transferring | ((*active_path_ + 1) << 10) : 0) | (queued << 24);
        break;
    }
    case gif_cnt: {
        // After a packet of one register a loop a PS2 shows no loops left and one register
        // (scripts/gif-dma-probe); inside a packet neither is measured, and these are the
        // manual's. The upper field is the count of PATH3's quadwords.
        const u32 loops = format_ == Format::Image || register_count_ == 0
                              ? items_left_
                              : (items_left_ + register_count_ - 1) / register_count_;
        value.words[0] = (loops & 0x7FFF) | (((register_count_ - register_index_) & 0xF) << 16) |
                         ((path3_count_ & 0x3FF) << 20);
        break;
    }
    case gif_p3cnt:
        // 0x200 on a PS2 after every DMA to PATH3 asked about (scripts/gif-dma-probe: closed
        // and open packets, normal and chain mode), where the manual has the loop count at
        // which PATH3 was interrupted and nothing interrupted it. Before any, it isn't
        // measured.
        value.words[0] = 0x200;
        break;
    case gif_p3tag:
        // PATH3's last tag's NLOOP and EOP, as a PS2 shows them after DMA to PATH3
        // (scripts/gif-dma-probe), though the manual says only in IMAGE mode.
        value.words[0] = path3_tag_;
        break;
    default:
        if (address >= gif_tag0 && address <= gif_tag3) {
            value.words[0] = tag_.words[(address - gif_tag0) / 0x10];
        } else if (warned_(address)) {
            logging::warn("gif", "unknown register read at {:#010x}", address);
        }
        break;
    }
    return value;
}

void Gif::write(u32 address, unsigned, u128 value) {
    if (address >= fifo_address) {
        if (fifo_output.connected()) {
            fifo_output.try_push(value);
        }
        return;
    }

    switch (address) {
    case gif_ctrl:
        if (bit(value.words[0], 0)) {
            reset();
        }
        paused_ = bit(value.words[0], 3);
        if (!paused_) {
            schedule_pump();
        }
        break;
    case gif_mode:
        usage::note("gif.mode", value.words[0] & 5, [&] {
            return std::format("GIF_MODE{}{}", bit(value.words[0], 0) ? " M3R" : "",
                               bit(value.words[0], 2) ? " IMT" : "");
        });
        path3_masked_ = bit(value.words[0], 0);
        intermittent_ = bit(value.words[0], 2);
        schedule_pump();
        break;
    default:
        if (warned_(address)) {
            logging::warn("gif", "unknown register write at {:#010x}", address);
        }
        break;
    }
}
