#include "target/frames.h"

#include <algorithm>
#include <array>

namespace target {

namespace {
constexpr std::array<u8, 4> magic{'P', '2', 'M', 'C'};
}

std::vector<u8> encode(const Frame& frame) {
    Writer writer;
    writer.put(std::span<const u8>{magic});
    writer.put(static_cast<u16>(frame.type));
    writer.put(frame.flags);
    writer.put(frame.id);
    writer.put(static_cast<u32>(frame.payload.size()));
    writer.put(std::span<const u8>{frame.payload});
    return writer.take();
}

std::optional<Frame> FrameReader::next() {
    if (broken_ || pending_.size() < header_size) {
        return std::nullopt;
    }
    Reader header{std::span<const u8>{pending_}.first(header_size)};
    const auto magic_read = header.get<std::array<u8, 4>>();
    Frame frame;
    frame.type = static_cast<Type>(header.get<u16>());
    frame.flags = header.get<u16>();
    frame.id = header.get<u32>();
    const u32 length = header.get<u32>();
    if (magic_read != magic || length > largest_payload) {
        broken_ = true;
        return std::nullopt;
    }
    if (pending_.size() < header_size + length) {
        return std::nullopt;
    }
    const auto start = pending_.begin() + header_size;
    frame.payload.assign(start, start + length);
    pending_.erase(pending_.begin(), start + length);
    return frame;
}

std::string_view Reader::text() {
    const auto end = std::ranges::find(bytes_, u8{0});
    if (end == bytes_.end()) {
        ok_ = false;
        bytes_ = {};
        return {};
    }
    const std::string_view text{reinterpret_cast<const char*>(bytes_.data()),
                                static_cast<std::size_t>(end - bytes_.begin())};
    bytes_ = bytes_.subspan(text.size() + 1);
    return text;
}

Frame reply_to(const Frame& request, Status status, std::vector<u8> body) {
    Writer writer;
    writer.put(static_cast<s32>(status));
    writer.put(std::span<const u8>{body});
    return {request.type, flag_reply, request.id, writer.take()};
}

Frame event(Type type, std::vector<u8> payload) {
    return {type, flag_event, 0, std::move(payload)};
}

} // namespace target
