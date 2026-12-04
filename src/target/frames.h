#pragma once

#include "common/types.h"

#include <concepts>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

// ps2mcp's wire protocol, version 1.0, as its docs/protocol.md describes it: what passes between
// the host, which is the computer running ps2mcp's server, and a target, which the emulator is
// here (docs/ps2mcp-target.md). Everything is little-endian.
namespace target {

inline constexpr u16 protocol_major = 1;
inline constexpr u16 protocol_minor = 0;
inline constexpr u16 default_port = 19779;
inline constexpr u32 kind_emulator = 2;

enum class Type : u16 {
    Hello = 0x0001,
    Ping = 0x0002,
    Reset = 0x0003,
    Read = 0x0101,
    Write = 0x0102,
    Run = 0x0201,
    Stop = 0x0202,
    Sequence = 0x0301,
    FileOpen = 0x0401,
    FileClose = 0x0402,
    FileRead = 0x0403,
    FileWrite = 0x0404,
    FileSeek = 0x0405,
    Tty = 0x0501,
    Exit = 0x0502,
    Exception = 0x0503,
    Screenshot = 0x0601,
    Display = 0x0602,
    Debug = 0x0701,
    Held = 0x0702,
    Pad = 0x0801,
};

enum class Status : s32 {
    Ok = 0,
    Unsupported = -1,
    BadRequest = -2,
    BadAddress = -3,
    Busy = -4,
    Timeout = -5,
    NotFound = -6,
    Io = -7,
    Fault = -8,
};

// A bit for each ability a target says it has, in HELLO.
namespace capability {
inline constexpr u64 memory_ee = 1u << 0;
inline constexpr u64 memory_iop = 1u << 1;
inline constexpr u64 run_ee = 1u << 2;
inline constexpr u64 run_iop = 1u << 3;
inline constexpr u64 sequence = 1u << 4;
inline constexpr u64 call = 1u << 5;
inline constexpr u64 screenshot = 1u << 6;
inline constexpr u64 live = 1u << 7;
inline constexpr u64 debug = 1u << 8;
inline constexpr u64 savestate = 1u << 9;
inline constexpr u64 deterministic = 1u << 10;
inline constexpr u64 host_files = 1u << 11;
inline constexpr u64 reset = 1u << 12;
inline constexpr u64 sequence_iop = 1u << 13;
inline constexpr u64 display = 1u << 14;
inline constexpr u64 pad = 1u << 15;
} // namespace capability

// READ's and WRITE's spaces: whose addresses.
inline constexpr u8 space_ee = 0;
inline constexpr u8 space_iop = 1;

// FILE_OPEN's flags.
inline constexpr u32 file_read = 1;
inline constexpr u32 file_write = 2;
inline constexpr u32 file_append = 4;
inline constexpr u32 file_create = 8;
inline constexpr u32 file_truncate = 16;

inline constexpr u16 flag_reply = 1;
inline constexpr u16 flag_event = 2;
inline constexpr std::size_t header_size = 16;
inline constexpr u32 largest_payload = 16 * 1024 * 1024;

struct Frame {
    Type type{};
    u16 flags = 0;
    u32 id = 0;
    std::vector<u8> payload;

    bool is_request() const { return (flags & (flag_reply | flag_event)) == 0; }
};

// A frame as the bytes sent: its header and its payload.
std::vector<u8> encode(const Frame& frame);

// Takes bytes as they arrive and gives the frames they make.
class FrameReader {
public:
    void feed(std::span<const u8> bytes) {
        pending_.insert(pending_.end(), bytes.begin(), bytes.end());
    }
    // The next whole frame, if all of one has come.
    std::optional<Frame> next();
    // Whether what came wasn't the protocol's: the link is of no more use.
    bool broken() const { return broken_; }

private:
    std::vector<u8> pending_;
    bool broken_ = false;
};

// Writes a payload, a field at a time.
class Writer {
public:
    // A number, as its bytes. Bytes themselves go by the overload below.
    template <class T>
        requires(!std::convertible_to<T, std::span<const u8>>)
    Writer& put(T value) {
        const std::size_t at = bytes_.size();
        bytes_.resize(at + sizeof(T));
        std::memcpy(bytes_.data() + at, &value, sizeof(T));
        return *this;
    }
    Writer& put(std::span<const u8> bytes) {
        bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
        return *this;
    }
    Writer& text(std::string_view text) {
        bytes_.insert(bytes_.end(), text.begin(), text.end());
        return *this;
    }
    std::vector<u8> take() { return std::move(bytes_); }

private:
    std::vector<u8> bytes_;
};

// Reads one. A field past the end reads as zero, and ok() says so afterwards.
class Reader {
public:
    explicit Reader(std::span<const u8> bytes) : bytes_{bytes} {}

    template <class T> T get() {
        T value{};
        if (bytes_.size() < sizeof(T)) {
            ok_ = false;
            bytes_ = {};
        } else {
            std::memcpy(&value, bytes_.data(), sizeof(T));
            bytes_ = bytes_.subspan(sizeof(T));
        }
        return value;
    }
    // Text up to a zero byte, which is passed over.
    std::string_view text();
    std::span<const u8> rest() { return std::exchange(bytes_, {}); }
    bool ok() const { return ok_; }

private:
    std::span<const u8> bytes_;
    bool ok_ = true;
};

// A reply to `request`: its status, and the body `body` holds.
Frame reply_to(const Frame& request, Status status, std::vector<u8> body = {});
// An event, which wants no answer.
Frame event(Type type, std::vector<u8> payload);

// Where a target sends its frames.
class Link {
public:
    virtual ~Link() = default;
    virtual void send(const Frame& frame) = 0;
    // Makes a request of the host and waits for its reply; nothing if the host has gone.
    // It may be called from inside a run, on whichever thread the machine has the caller on.
    virtual std::optional<Frame> ask(Type type, std::vector<u8> payload) = 0;
};

} // namespace target
