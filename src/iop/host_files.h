#pragma once

#include "bus/bus.h"
#include "common/types.h"
#include "iop/iop.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Where the host: device's files are. The flags, the origins and the results are the guest's:
// IOMAN's, with a negative result an error.
class HostFileStore {
public:
    virtual ~HostFileStore() = default;
    // A handle of the store's own, zero or more, or an error. `name` has no "host:" on it.
    virtual s32 open(const std::string& name, u32 flags) = 0;
    virtual void close(s32 handle) = 0;
    // Up to `size` bytes, fewer at the file's end.
    virtual std::vector<u8> read(s32 handle, u32 size) = 0;
    virtual s32 write(s32 handle, std::span<const u8> data) = 0;
    virtual s32 seek(s32 handle, s32 offset, s32 origin) = 0;
};

// A folder on this computer. Files open for reading, or for writing when the guest asks, which
// makes or empties them.
class HostFolder : public HostFileStore {
public:
    explicit HostFolder(std::filesystem::path root) : root_{std::move(root)} {}
    s32 open(const std::string& name, u32 flags) override;
    void close(s32 handle) override { files_.erase(handle); }
    std::vector<u8> read(s32 handle, u32 size) override;
    s32 write(s32 handle, std::span<const u8> data) override;
    s32 seek(s32 handle, s32 offset, s32 origin) override;

private:
    std::filesystem::path root_;
    std::map<s32, std::fstream> files_;
    s32 next_handle_ = 0;
};

// Answers file calls for the "host:" device from a store, as a development kit's debug station
// would. A retail BIOS has no such device, so this stands in for IOMAN's calls.
class HostFiles {
public:
    HostFiles(Bus& bus, std::filesystem::path root)
        : bus_{bus}, store_{std::make_unique<HostFolder>(std::move(root))} {}
    HostFiles(Bus& bus, std::unique_ptr<HostFileStore> store)
        : bus_{bus}, store_{std::move(store)} {}

    // For an import hook. Returns true if the call was answered here, with the result in $v0.
    bool handle(IopState& state, std::string_view module, u32 index);

private:
    std::string read_guest_string(u32 address);
    bool is_ours(s32 descriptor) const { return open_.contains(descriptor); }

    Bus& bus_;
    std::unique_ptr<HostFileStore> store_;
    std::map<s32, s32> open_; // The guest's descriptors, and the store's handle for each
    s32 next_descriptor_ = 64;
};
