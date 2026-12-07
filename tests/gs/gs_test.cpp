#include "gs/gs.h"
#include "gs/gs_drawing.h"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

namespace {

constexpr u32 csr = 0x12001000;
constexpr u32 imr = 0x12001010;
constexpr u32 siglblid = 0x12001080;
constexpr u32 dispfb1 = 0x12000070;

constexpr u64 csr_signal = 1;
constexpr u64 csr_finish = 2;
constexpr u64 csr_hsync = 4;
constexpr u64 csr_vsync = 8;
constexpr u64 csr_field = 1u << 13;

constexpr u64 buffer(Psm source, u32 source_base, u32 source_width, Psm destination,
                     u32 destination_base, u32 destination_width) {
    return u64{source_base} | (u64{source_width} << 16) | (u64{static_cast<u8>(source)} << 24) |
           (u64{destination_base} << 32) | (u64{destination_width} << 48) |
           (u64{static_cast<u8>(destination)} << 56);
}

constexpr u64 position(u32 source_x, u32 source_y, u32 x, u32 y, u32 order = 0) {
    return u64{source_x} | (u64{source_y} << 16) | (u64{x} << 32) | (u64{y} << 48) |
           (u64{order} << 59);
}

constexpr u64 size(u32 width, u32 height) {
    return u64{width} | (u64{height} << 32);
}

u128 quad(u64 value) {
    u128 result{};
    result.dwords[0] = value;
    return result;
}

class Rig {
public:
    Rig() {
        gs.on_interrupt = [this] { ++interrupts; };
        blanks.on_hblank = [this](bool high) { hblanks += high ? 1 : 0; };
        blanks.on_vblank = [this](bool high) { (high ? vblank_starts : vblank_ends)++; };
    }

    void begin_upload(Psm psm, u32 width, u32 height, u32 x = 0, u32 y = 0) {
        gs.write_register(Gs::reg_bitbltbuf, buffer(Psm::Ct32, 0, 0, psm, 0, 1));
        gs.write_register(Gs::reg_trxpos, position(0, 0, x, y));
        gs.write_register(Gs::reg_trxreg, size(width, height));
        gs.write_register(Gs::reg_trxdir, 0);
    }

    void begin_download(Psm psm, u32 width, u32 height) {
        gs.write_register(Gs::reg_bitbltbuf, buffer(psm, 0, 1, Psm::Ct32, 0, 0));
        gs.write_register(Gs::reg_trxpos, position(0, 0, 0, 0));
        gs.write_register(Gs::reg_trxreg, size(width, height));
        gs.write_register(Gs::reg_trxdir, 1);
    }

    void run_lines(u64 lines) { scheduler.run_until(Gs::ticks_per_line * lines + 1); }

    u64 read(u32 address) { return gs.read(address, 8).dwords[0]; }

    Scheduler scheduler;
    Gs gs{scheduler};
    GsBlanks blanks{scheduler, gs}; // The blanks as the EE sees them, with the GS behind
    int interrupts = 0;
    int hblanks = 0;
    int vblank_starts = 0;
    int vblank_ends = 0;
};

} // namespace

TEST_CASE("a host transfer writes rectangles of 32-bit pixels") {
    Rig rig;

    rig.begin_upload(Psm::Ct32, 2, 2, 3, 4);
    rig.gs.write_register(Gs::reg_hwreg, 0x2222222211111111);
    rig.gs.write_register(Gs::reg_hwreg, 0x4444444433333333);

    Vram& vram = rig.gs.vram();
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 3, 4) == 0x11111111);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 4, 4) == 0x22222222);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 3, 5) == 0x33333333);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 4, 5) == 0x44444444);
}

TEST_CASE("24-bit transfers pack across doublewords") {
    Rig rig;

    rig.begin_upload(Psm::Ct24, 3, 1);
    rig.gs.write_register(Gs::reg_hwreg, 0x2233445566778899);
    rig.gs.write_register(Gs::reg_hwreg, 0x0000000000000011);

    Vram& vram = rig.gs.vram();
    CHECK(vram.read_pixel(Psm::Ct24, 0, 1, 0, 0) == 0x778899);
    CHECK(vram.read_pixel(Psm::Ct24, 0, 1, 1, 0) == 0x445566);
    CHECK(vram.read_pixel(Psm::Ct24, 0, 1, 2, 0) == 0x112233);
}

TEST_CASE("4-bit transfers start with the low nibble") {
    Rig rig;

    rig.begin_upload(Psm::T4, 4, 1);
    rig.gs.write_register(Gs::reg_hwreg, 0x4321);

    Vram& vram = rig.gs.vram();
    CHECK(vram.read_pixel(Psm::T4, 0, 1, 0, 0) == 1);
    CHECK(vram.read_pixel(Psm::T4, 0, 1, 1, 0) == 2);
    CHECK(vram.read_pixel(Psm::T4, 0, 1, 2, 0) == 3);
    CHECK(vram.read_pixel(Psm::T4, 0, 1, 3, 0) == 4);
}

TEST_CASE("data past the end of a transfer is ignored") {
    Rig rig;

    rig.begin_upload(Psm::Ct32, 1, 1);
    rig.gs.write_register(Gs::reg_hwreg, 0x2222222211111111);
    rig.gs.write_register(Gs::reg_hwreg, 0x4444444433333333);

    CHECK(rig.gs.vram().read_pixel(Psm::Ct32, 0, 1, 1, 0) == 0);
}

namespace {

// Drawing that's never done until it's finished, so that uploads queue behind it.
class BusyDrawing : public GsDrawing {
public:
    explicit BusyDrawing(Vram& vram) : vram_{vram} {}

    void submit(const GsPrimitive&, std::shared_ptr<const GsClut>) override { busy_ = true; }
    void submit(std::shared_ptr<const GsUpload> upload) override {
        uploads_.push_back(std::move(upload));
    }
    void submit(std::shared_ptr<const GsClutLoad>) override {}
    void submit(Task task, const VramPages&) override {
        finish();
        task(vram_);
    }
    void settle() override { finish(); }
    void finish() override {
        for (const auto& upload : uploads_) {
            upload->apply(vram_);
        }
        uploads_.clear();
        busy_ = false;
    }
    bool idle() const override { return !busy_ && uploads_.empty(); }
    HostTime host_time() const override { return {}; }

private:
    Vram& vram_;
    bool busy_ = true;
    std::vector<std::shared_ptr<const GsUpload>> uploads_;
};

} // namespace

TEST_CASE("an upload behind queued draws lands as one written directly does") {
    Rig rig;
    rig.gs.use_drawing([](Vram& vram) { return std::make_unique<BusyDrawing>(vram); });

    // Three by three, from the second column: the last doubleword's second pixel is past the
    // end, and so is all of the one after it.
    rig.begin_upload(Psm::Ct32, 3, 3, 1, 2);
    for (u32 pair = 0; pair < 6; ++pair) {
        rig.gs.write_register(Gs::reg_hwreg, (u64{pair * 2 + 2} << 32) | (pair * 2 + 1));
    }

    Vram& vram = rig.gs.vram();
    for (u32 y = 0; y < 3; ++y) {
        for (u32 x = 0; x < 3; ++x) {
            CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 1 + x, 2 + y) == y * 3 + x + 1);
        }
    }
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 4, 4) == 0);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 1, 5) == 0);
}

TEST_CASE("a download returns what an upload wrote") {
    Rig rig;

    rig.begin_upload(Psm::Ct32, 2, 1);
    rig.gs.write_register(Gs::reg_hwreg, 0x2222222211111111);

    rig.begin_download(Psm::Ct32, 2, 1);

    CHECK(rig.gs.read_hwreg() == 0x2222222211111111);
}

TEST_CASE("a 24-bit download packs across doublewords") {
    Rig rig;

    rig.begin_upload(Psm::Ct24, 3, 1);
    rig.gs.write_register(Gs::reg_hwreg, 0x2233445566778899);
    rig.gs.write_register(Gs::reg_hwreg, 0x0000000000000011);

    rig.begin_download(Psm::Ct24, 3, 1);

    CHECK(rig.gs.read_hwreg() == 0x2233445566778899);
    CHECK(rig.gs.read_hwreg() == 0x11);
}

TEST_CASE("a local copy moves a rectangle") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 1, 1, 0xABCD);

    rig.gs.write_register(Gs::reg_bitbltbuf, buffer(Psm::Ct32, 0, 1, Psm::Ct32, 0, 1));
    rig.gs.write_register(Gs::reg_trxpos, position(1, 1, 10, 12));
    rig.gs.write_register(Gs::reg_trxreg, size(2, 2));
    rig.gs.write_register(Gs::reg_trxdir, 2);

    CHECK(rig.gs.vram().read_pixel(Psm::Ct32, 0, 1, 10, 12) == 0xABCD);
}

TEST_CASE("a local copy's order decides overlapping results") {
    Rig rig;
    Vram& vram = rig.gs.vram();

    vram.write_pixel(Psm::Ct32, 0, 1, 0, 0, 1);
    vram.write_pixel(Psm::Ct32, 0, 1, 1, 0, 2);

    SECTION("left to right smears") {
        rig.gs.write_register(Gs::reg_bitbltbuf, buffer(Psm::Ct32, 0, 1, Psm::Ct32, 0, 1));
        rig.gs.write_register(Gs::reg_trxpos, position(0, 0, 1, 0, 0));
        rig.gs.write_register(Gs::reg_trxreg, size(2, 1));
        rig.gs.write_register(Gs::reg_trxdir, 2);
        CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 2, 0) == 1);
    }
    SECTION("right to left preserves") {
        rig.gs.write_register(Gs::reg_bitbltbuf, buffer(Psm::Ct32, 0, 1, Psm::Ct32, 0, 1));
        rig.gs.write_register(Gs::reg_trxpos, position(0, 0, 1, 0, 2));
        rig.gs.write_register(Gs::reg_trxreg, size(2, 1));
        rig.gs.write_register(Gs::reg_trxdir, 2);
        CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 2, 0) == 2);
    }
}

TEST_CASE("SIGNAL merges its ID through a mask and sets a flag") {
    Rig rig;

    rig.gs.write_register(Gs::reg_signal, 0x000000FF'00001234);

    CHECK((rig.read(csr) & csr_signal) != 0);
    CHECK(rig.read(siglblid) == 0x34);
}

TEST_CASE("LABEL keeps a separate ID") {
    Rig rig;

    rig.gs.write_register(Gs::reg_label, 0xFFFFFFFF'0000ABCD);

    CHECK(rig.read(siglblid) >> 32 == 0xABCD);
    CHECK((rig.read(csr) & csr_signal) == 0);
}

TEST_CASE("masked events set their flag without interrupting") {
    Rig rig;

    rig.gs.write_register(Gs::reg_finish, 0);

    CHECK((rig.read(csr) & csr_finish) != 0);
    CHECK(rig.interrupts == 0);
}

TEST_CASE("an unmasked event interrupts once until acknowledged") {
    Rig rig;
    rig.gs.write(imr, 8, quad(0x7F00 & ~(u64{1} << 9)));

    rig.gs.write_register(Gs::reg_finish, 0);
    rig.gs.write_register(Gs::reg_finish, 0);
    CHECK(rig.interrupts == 1);

    rig.gs.write(csr, 8, quad(csr_finish));
    CHECK((rig.read(csr) & csr_finish) == 0);

    rig.gs.write_register(Gs::reg_finish, 0);
    CHECK(rig.interrupts == 2);
}

TEST_CASE("the GS says it's quiet while IMR masks every interrupt, before it interrupts") {
    Rig rig;
    std::vector<std::string> heard;
    rig.gs.on_quiet = [&](bool quiet) { heard.push_back(quiet ? "quiet" : "speaking"); };
    rig.gs.on_interrupt = [&] { heard.push_back("interrupt"); };
    rig.gs.leave_beam_interrupts();
    rig.gs.write_register(Gs::reg_finish, 0);

    // Unmasking only the beam's interrupts, which the GS leaves to the EE's side, keeps it quiet.
    rig.gs.write(imr, 8, quad(0x7F00 & ~(u64{3} << 10)));
    // Unmasking FINISH, which is already up, interrupts at once, but after saying so.
    rig.gs.write(imr, 8, quad(0x7F00 & ~(u64{1} << 9)));
    rig.gs.write(imr, 8, quad(0xFF00));

    const std::vector<std::string> expected = {"quiet", "speaking", "interrupt", "quiet"};
    CHECK(heard == expected);
}

TEST_CASE("privileged registers hold their values") {
    Rig rig;

    rig.gs.write(dispfb1, 8, quad(0x1234));

    CHECK(rig.read(dispfb1) == 0x1234);
}

TEST_CASE("H-blank runs every line") {
    Rig rig;

    rig.run_lines(100);

    CHECK(rig.hblanks == 100);
    CHECK((rig.read(csr) & csr_hsync) != 0);
}

TEST_CASE("V-blank starts and ends once per field") {
    Rig rig;

    rig.run_lines(Gs::display_lines - 1);
    CHECK(rig.vblank_starts == 0);

    rig.run_lines(Gs::display_lines);
    CHECK(rig.vblank_starts == 1);
    CHECK((rig.read(csr) & csr_vsync) != 0);
    CHECK(rig.vblank_ends == 0);

    rig.run_lines(262);
    CHECK(rig.vblank_ends == 1);

    rig.run_lines(525);
    CHECK(rig.vblank_ends == 2);
    CHECK(rig.vblank_starts == 2);
}

TEST_CASE("two fields make about 30 frames a second") {
    constexpr Tick ee_ticks_per_second = 294'912'000 * ticks_per_ee_cycle;

    const Tick frame = Gs::ticks_per_line * 525;

    CHECK(ee_ticks_per_second / frame == 29);
}

TEST_CASE("the field flag alternates") {
    Rig rig;

    rig.run_lines(262);
    CHECK((rig.read(csr) & csr_field) != 0);

    rig.run_lines(525);
    CHECK((rig.read(csr) & csr_field) == 0);
}

TEST_CASE("the field flag stays at 1 for a display that isn't interlaced") {
    constexpr u32 smode2_address = 0x12000020;
    constexpr u32 syncv_address = 0x12000060;
    // 526 lines in all: what the sum of SYNCV's fields is, not which field has what, matters here
    constexpr u64 lines_526 = (u64{480} << 42) | 46;

    Rig rig;
    u128 value{};
    rig.gs.write(smode2_address, 8, value);
    value.dwords[0] = lines_526;
    rig.gs.write(syncv_address, 8, value);
    rig.run_lines(525); // The mode is taken at the end of a field

    for (int field = 0; field < 4; ++field) {
        rig.run_lines(263);
        CHECK((rig.read(csr) & csr_field) != 0);
    }
}

TEST_CASE("unmasking a flag that is already up interrupts at once") {
    constexpr u32 imr_address = 0x12001010;
    constexpr u64 unmask_hsync = 0x7B00;

    Rig rig;
    rig.run_lines(1);
    REQUIRE((rig.read(csr) & csr_hsync) != 0);
    REQUIRE(rig.interrupts == 0);

    u128 mask{};
    mask.dwords[0] = unmask_hsync;
    rig.gs.write(imr_address, 8, mask);

    CHECK(rig.interrupts == 1);
}

TEST_CASE("CSR's field flag can be read as a byte") {
    Rig rig;

    rig.run_lines(262);

    CHECK((rig.gs.read(csr + 1, 1).dwords[0] & 0x20) != 0);
}

TEST_CASE("a new video mode takes effect at the next field") {
    constexpr u32 smode2 = 0x12000020;
    constexpr u32 syncv = 0x12000060;

    Rig rig;
    u128 interlaced{};
    interlaced.dwords[0] = 1;
    u128 hd1080{};
    hd1080.dwords[0] = 0x0150E00201C00005;
    rig.blanks.write(smode2, 8, interlaced);
    rig.blanks.write(syncv, 8, hd1080);

    rig.run_lines(262);
    CHECK(rig.vblank_ends == 1);

    rig.scheduler.run_until(Gs::ticks_per_line * 262 + 500 * (Gs::ticks_per_line / 2));
    CHECK(rig.vblank_starts == 1);

    rig.scheduler.run_until(Gs::ticks_per_line * 262 + 562 * (Gs::ticks_per_line / 2));
    CHECK(rig.vblank_starts == 2);
}

TEST_CASE("CSR identifies the chip") {
    Rig rig;

    CHECK(((rig.read(csr) >> 24) & 0xFF) == 0x55);
}

TEST_CASE("FINISH waits for drawing to end") {
    Rig rig;
    rig.gs.write_register(Gs::reg_frame_1, u64{1} << 16);
    rig.gs.write_register(Gs::reg_scissor_1, (u64{63} << 16) | (u64{63} << 48));
    rig.gs.write_register(Gs::reg_zbuf_1, u64{1} << 32);
    rig.gs.write_register(Gs::reg_prim, 6);
    rig.gs.write_register(Gs::reg_xyz2, 0);
    rig.gs.write_register(Gs::reg_xyz2, (u64{64 * 16} << 16) | (64 * 16));

    rig.gs.write_register(Gs::reg_finish, 0);
    CHECK((rig.read(csr) & csr_finish) == 0);

    rig.scheduler.run_until(1000 * ticks_per_bus_cycle);
    CHECK((rig.read(csr) & csr_finish) != 0);
}

TEST_CASE("SIGNAL doesn't wait for drawing") {
    Rig rig;
    rig.gs.write_register(Gs::reg_frame_1, u64{1} << 16);
    rig.gs.write_register(Gs::reg_scissor_1, (u64{63} << 16) | (u64{63} << 48));
    rig.gs.write_register(Gs::reg_zbuf_1, u64{1} << 32);
    rig.gs.write_register(Gs::reg_prim, 6);
    rig.gs.write_register(Gs::reg_xyz2, 0);
    rig.gs.write_register(Gs::reg_xyz2, (u64{64 * 16} << 16) | (64 * 16));

    rig.gs.write_register(Gs::reg_signal, 0);

    CHECK((rig.read(csr) & csr_signal) != 0);
}
