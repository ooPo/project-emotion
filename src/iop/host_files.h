#pragma once

#include "bus/bus.h"
#include "common/types.h"
#include "iop/iop.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>

// Answers file calls for the "host:" device from a folder on this computer, as a development kit's
// debug station would. A retail BIOS has no such device, so this stands in for IOMAN's calls.
// Files open for reading, or for writing when the guest asks, which makes or empties them.
class HostFiles {
public:
    HostFiles(Bus& bus, std::filesystem::path root) : bus_{bus}, root_{std::move(root)} {}

    // For an import hook. Returns true if the call was answered here, with the result in $v0.
    bool handle(IopState& state, std::string_view module, u32 index);

private:
    std::string read_guest_string(u32 address);
    s32 open(const std::string& name, u32 flags);
    s32 read(s32 descriptor, u32 address, u32 size);
    s32 write(s32 descriptor, u32 address, u32 size);
    s32 seek(s32 descriptor, s32 offset, s32 origin);
    bool is_ours(s32 descriptor) const { return files_.contains(descriptor); }

    Bus& bus_;
    std::filesystem::path root_;
    std::map<s32, std::fstream> files_;
    s32 next_descriptor_ = 64;
};
