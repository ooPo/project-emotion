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

// The guest's addresses are the IOP's own, which reach the same memory through kuseg, kseg0
// and kseg1: Sony's modules pass the first, and code that runs in the others may pass those.
constexpr u32 physical(u32 address) {
    return address & 0x1FFFFFFF;
}

} // namespace

std::string HostFiles::read_guest_string(u32 address) {
    std::string text;
    while (text.size() < longest_name) {
        const char c =
            static_cast<char>(bus_.read<u8>(physical(address + static_cast<u32>(text.size()))));
        if (c == '\0') {
            break;
        }
        text.push_back(c);
    }
    return text;
}

s32 HostFolder::open(const std::string& name, u32 flags) {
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

    const s32 handle = next_handle_++;
    files_.emplace(handle, std::move(file));
    return handle;
}

std::vector<u8> HostFolder::read(s32 handle, u32 size) {
    std::vector<u8> data(size);
    std::fstream& file = files_.at(handle);

    file.read(reinterpret_cast<char*>(data.data()), size);
    data.resize(static_cast<std::size_t>(file.gcount()));
    file.clear();
    return data;
}

s32 HostFolder::write(s32 handle, std::span<const u8> data) {
    std::fstream& file = files_.at(handle);
    file.write(reinterpret_cast<const char*>(data.data()),
               static_cast<std::streamsize>(data.size()));
    return file ? static_cast<s32>(data.size()) : -1;
}

s32 HostFolder::seek(s32 handle, s32 offset, s32 origin) {
    constexpr std::ios::seekdir origins[] = {std::ios::beg, std::ios::cur, std::ios::end};

    std::fstream& file = files_.at(handle);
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
        result = store_->open(name.substr(prefix.size()), state.gpr[reg_a1]);
        if (result >= 0) {
            open_.emplace(next_descriptor_, result);
            result = next_descriptor_++;
        }
        break;
    }
    case ioman_close:
        if (!is_ours(descriptor)) {
            return false;
        }
        store_->close(open_.at(descriptor));
        open_.erase(descriptor);
        break;
    case ioman_read: {
        if (!is_ours(descriptor)) {
            return false;
        }
        const std::vector<u8> data = store_->read(open_.at(descriptor), state.gpr[reg_a2]);
        for (u32 i = 0; i < data.size(); ++i) {
            bus_.write<u8>(physical(state.gpr[reg_a1] + i), data[i]);
        }
        result = static_cast<s32>(data.size());
        break;
    }
    case ioman_write: {
        if (!is_ours(descriptor)) {
            return false;
        }
        std::vector<u8> data(state.gpr[reg_a2]);
        for (u32 i = 0; i < data.size(); ++i) {
            data[i] = bus_.read<u8>(physical(state.gpr[reg_a1] + i));
        }
        result = store_->write(open_.at(descriptor), data);
        break;
    }
    case ioman_lseek:
        if (!is_ours(descriptor)) {
            return false;
        }
        result = store_->seek(open_.at(descriptor), static_cast<s32>(state.gpr[reg_a1]),
                              static_cast<s32>(state.gpr[reg_a2]));
        break;
    default: return false;
    }

    state.gpr[reg_v0] = static_cast<u32>(result);
    return true;
}
