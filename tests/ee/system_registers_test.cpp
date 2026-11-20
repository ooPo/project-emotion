#include "common/log.h"
#include "ee/ee_system_registers.h"
#include "iop/sif.h"

#include <catch2/catch_test_macros.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr u32 console_output = 0x1000F180;
constexpr u32 mch_ricm = 0x1000F430;
constexpr u32 mch_drd = 0x1000F440;

constexpr u32 sdevid_init = (0x21u << 16) | (1u << 6);
constexpr u32 sdevid_read = 0x21u << 16;

u128 word(u32 value) {
    u128 result{};
    result.words[0] = value;
    return result;
}

class Rig {
public:
    void set(u32 address, u32 value) { registers.write(address, 4, word(value)); }
    u32 get(u32 address) { return registers.read(address, 4).words[0]; }

    EeIntc intc;
    Sif sif;
    SifEePort sif_port{sif};
    EeSystemRegisters registers{intc, sif_port};
};

class CapturedConsole {
public:
    CapturedConsole() {
        logging::set_sink([this](logging::Level, std::string_view tag, std::string_view message) {
            if (tag == "console") {
                lines.emplace_back(message);
            }
        });
    }

    ~CapturedConsole() { logging::set_sink({}); }

    std::vector<std::string> lines;
};

} // namespace

TEST_CASE("INTC registers reach INTC") {
    Rig rig;

    rig.set(EeIntc::mask_address, 0b101);

    CHECK(rig.get(EeIntc::mask_address) == 0b101);
    CHECK(rig.intc.read(EeIntc::mask_address, 4).words[0] == 0b101);
}

TEST_CASE("the console collects whole lines") {
    CapturedConsole console;
    Rig rig;

    for (const char character : std::string_view{"hello\r\nworld\n"}) {
        rig.set(console_output, static_cast<u8>(character));
    }

    CHECK(console.lines == std::vector<std::string>{"hello", "world"});
}

TEST_CASE("D_ENABLER starts with the value the BIOS expects") {
    Rig rig;

    CHECK(rig.get(0x1000F520) == 0x1201);
}

TEST_CASE("D_ENABLEW sets what D_ENABLER reads") {
    Rig rig;

    rig.set(0x1000F590, 0x11201);

    CHECK(rig.get(0x1000F520) == 0x11201);
}

TEST_CASE("serial device IDs answer once per RDRAM chip") {
    Rig rig;
    rig.set(mch_ricm, sdevid_init);
    rig.set(mch_ricm, sdevid_read);

    CHECK(rig.get(mch_drd) == 0x1F);
    CHECK(rig.get(mch_drd) == 0x1F);
    CHECK(rig.get(mch_drd) == 0);
}

TEST_CASE("a device ID scan can restart") {
    Rig rig;
    rig.set(mch_ricm, sdevid_read);
    rig.get(mch_drd);
    rig.get(mch_drd);

    rig.set(mch_ricm, sdevid_init);
    rig.set(mch_ricm, sdevid_read);

    CHECK(rig.get(mch_drd) == 0x1F);
}

TEST_CASE("bit 7 of the data register blocks a restart") {
    Rig rig;
    rig.set(mch_ricm, sdevid_read);
    rig.get(mch_drd);
    rig.get(mch_drd);

    rig.set(mch_drd, 0x80);
    rig.set(mch_ricm, sdevid_init);
    rig.set(mch_ricm, sdevid_read);

    CHECK(rig.get(mch_drd) == 0);
}

TEST_CASE("RDRAM device registers return their fixed values") {
    Rig rig;

    rig.set(mch_ricm, 0x23u << 16);
    CHECK(rig.get(mch_drd) == 0x0D0D);

    rig.set(mch_ricm, 0x24u << 16);
    CHECK(rig.get(mch_drd) == 0x0090);

    rig.set(mch_ricm, (0x40u << 16) | 0x15);
    CHECK(rig.get(mch_drd) == 0x15);
}

TEST_CASE("a nonzero serial operation reads as zero") {
    Rig rig;

    rig.set(mch_ricm, (0x23u << 16) | (1u << 6));

    CHECK(rig.get(mch_drd) == 0);
}

TEST_CASE("MCH_RICM reads as zero") {
    Rig rig;
    rig.set(mch_ricm, 0x12345);

    CHECK(rig.get(mch_ricm) == 0);
}

TEST_CASE("the boot status block eventually reads nonzero") {
    EeBootStatusRegisters registers;

    CHECK(registers.read(0x1A000006, 2).words[0] != 0);
    CHECK(registers.read(0x1A000000, 2).words[0] == 0);
}
