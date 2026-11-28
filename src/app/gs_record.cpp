#include "app/gs_record.h"

#include "machine/ps2.h"

#include <array>
#include <fstream>
#include <memory>
#include <string>

void record_gs(Ps2& ps2, std::string_view path, u64 frames) {
    if (path.empty()) {
        return;
    }
    auto file =
        std::make_shared<std::ofstream>(std::string{path}, std::ios::binary);
    file->write("GSPROBE1", 8);
    const auto write = [&file](u8 address, u64 value) {
        const std::array<u64, 3> command{1, address, value};
        file->write(reinterpret_cast<const char*>(command.data()), sizeof(command));
    };

    // What the GS already holds, for a recording that starts partway, as from a saved state:
    // every page of VRAM that isn't all zero, since the playback clears VRAM first, then the
    // drawing registers. TEX0 goes without its CLUT load; the CLUT buffer itself isn't restored.
    constexpr u32 pages = 512;
    constexpr u32 vram_width_units = 32; // 2048 32-bit pixels across, 512 down
    Vram& vram = ps2.gs.vram();
    for (u32 page = 0; page < pages; ++page) {
        const u32 left = page % vram_width_units * 64;
        const u32 top = page / vram_width_units * 32;
        bool used = false;
        for (u32 y = top; y < top + 32 && !used; ++y) {
            for (u32 x = left; x < left + 64 && !used; ++x) {
                used = vram.read_pixel(Psm::Ct32, 0, vram_width_units, x, y) != 0;
            }
        }
        if (!used) {
            continue;
        }
        write(Gs::reg_bitbltbuf, u64{vram_width_units} << 48);
        write(Gs::reg_trxpos, (u64{left} << 32) | (u64{top} << 48));
        write(Gs::reg_trxreg, 64 | (u64{32} << 32));
        write(Gs::reg_trxdir, 0);
        for (u32 y = top; y < top + 32; ++y) {
            for (u32 x = left; x < left + 64; x += 2) {
                write(Gs::reg_hwreg,
                      vram.read_pixel(Psm::Ct32, 0, vram_width_units, x, y) |
                          (u64{vram.read_pixel(Psm::Ct32, 0, vram_width_units, x + 1, y)} << 32));
            }
        }
    }
    constexpr u64 without_clut_load = ~(u64{7} << 61);
    // Both contexts' drawing registers, then the shared ones, PRIM last.
    constexpr std::array<u8, 39> restored = {
        0x01, 0x02, 0x03, 0x0A, 0x06, 0x07, 0x08, 0x09, 0x14, 0x15, 0x18, 0x19, 0x1A,
        0x1B, 0x1C, 0x22, 0x34, 0x35, 0x36, 0x37, 0x3B, 0x3D, 0x40, 0x41, 0x42, 0x43,
        0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x00};
    for (const u8 address : restored) {
        const u64 value = ps2.gs.general_register(address);
        write(address, address == 0x06 || address == 0x07 ? value & without_clut_load : value);
    }

    constexpr u8 reg_finish = 0x61;
    ps2.gs.on_register_write = [file, frames](u8 address, u64 value) mutable {
        if (frames == 0) {
            return;
        }
        const std::array<u64, 3> command{1, address, value};
        file->write(reinterpret_cast<const char*>(command.data()), sizeof(command));
        if (address == reg_finish && --frames == 0) {
            file->flush();
        }
    };
}
