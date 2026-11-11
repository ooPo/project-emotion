#include "iop/host_files.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace {

constexpr std::string_view prefix = "host:";

constexpr u32 ioman_open = 4;
constexpr u32 ioman_close = 5;
constexpr u32 ioman_read = 6;
constexpr u32 ioman_write = 7;
constexpr u32 ioman_lseek = 8;

constexpr u32 open_for_writing = 0x0002; // O_WRONLY, which O_RDWR includes

constexpr u32 reg_v0 = 2;
constexpr u32 reg_a0 = 4;
constexpr u32 reg_a1 = 5;
constexpr u32 reg_a2 = 6;

constexpr s32 error_not_found = -2;
constexpr std::size_t longest_name = 1024;

} // namespace

std::string HostFiles::read_guest_string(u32 address) {
    std::string text;
    while (text.size() < longest_name) {
        const char c = static_cast<char>(bus_.read<u8>(address + static_cast<u32>(text.size())));
        if (c == '\0') {
            break;
        }
        text.push_back(c);
    }
    return text;
}

s32 HostFiles::open(const std::string& name, u32 flags) {
    // Guests may write host:/name as well as host:name, and both mean the served folder.
    const std::filesystem::path relative =
        std::filesystem::path{name}.relative_path().lexically_normal();

    // The guest chooses this path, so it mustn't reach outside the folder.
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
        return error_not_found;
    }

    const bool writes = (flags & open_for_writing) != 0;
    std::fstream file{root_ / relative, writes ? std::ios::binary | std::ios::out | std::ios::trunc
                                               : std::ios::binary | std::ios::in};
    if (!file) {
        return error_not_found;
    }

    const s32 descriptor = next_descriptor_++;
    files_.emplace(descriptor, std::move(file));
    return descriptor;
}

s32 HostFiles::read(s32 descriptor, u32 address, u32 size) {
    std::vector<char> data(size);
    std::fstream& file = files_.at(descriptor);

    file.read(data.data(), size);
    const auto count = static_cast<u32>(file.gcount());
    file.clear();

    for (u32 i = 0; i < count; ++i) {
        bus_.write<u8>(address + i, static_cast<u8>(data[i]));
    }
    return static_cast<s32>(count);
}

s32 HostFiles::write(s32 descriptor, u32 address, u32 size) {
    std::vector<char> data(size);
    for (u32 i = 0; i < size; ++i) {
        data[i] = static_cast<char>(bus_.read<u8>(address + i));
    }
    std::fstream& file = files_.at(descriptor);
    file.write(data.data(), size);
    return file ? static_cast<s32>(size) : -1;
}

s32 HostFiles::seek(s32 descriptor, s32 offset, s32 origin) {
    constexpr std::ios::seekdir origins[] = {std::ios::beg, std::ios::cur, std::ios::end};

    std::fstream& file = files_.at(descriptor);
    file.seekg(offset, origins[std::clamp(origin, 0, 2)]);
    file.seekp(file.tellg());
    return static_cast<s32>(file.tellg());
}

bool HostFiles::handle(IopState& state, std::string_view module, u32 index) {
    if (module != "ioman") {
        return false;
    }

    const auto descriptor = static_cast<s32>(state.gpr[reg_a0]);
    s32 result = 0;

    switch (index) {
    case ioman_open: {
        const std::string name = read_guest_string(state.gpr[reg_a0]);
        if (!name.starts_with(prefix)) {
            return false;
        }
        result = open(name.substr(prefix.size()), state.gpr[reg_a1]);
        break;
    }
    case ioman_close:
        if (!is_ours(descriptor)) {
            return false;
        }
        files_.erase(descriptor);
        break;
    case ioman_read:
        if (!is_ours(descriptor)) {
            return false;
        }
        result = read(descriptor, state.gpr[reg_a1], state.gpr[reg_a2]);
        break;
    case ioman_write:
        if (!is_ours(descriptor)) {
            return false;
        }
        result = write(descriptor, state.gpr[reg_a1], state.gpr[reg_a2]);
        break;
    case ioman_lseek:
        if (!is_ours(descriptor)) {
            return false;
        }
        result = seek(descriptor, static_cast<s32>(state.gpr[reg_a1]),
                      static_cast<s32>(state.gpr[reg_a2]));
        break;
    default: return false;
    }

    state.gpr[reg_v0] = static_cast<u32>(result);
    return true;
}
