#include "app/target_link.h"

#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <deque>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <print>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// A connected host. Sends are whole or the link is down.
class SocketLink : public target::Link {
public:
    explicit SocketLink(int descriptor) : descriptor_{descriptor} {}
    ~SocketLink() override { ::close(descriptor_); }
    SocketLink(const SocketLink&) = delete;
    SocketLink& operator=(const SocketLink&) = delete;

    void send(const target::Frame& frame) override {
        const std::vector<u8> bytes = target::encode(frame);
        const std::scoped_lock lock{sending_};
        std::size_t sent = 0;
        while (sent < bytes.size() && !down_) {
            const ssize_t wrote =
                ::send(descriptor_, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
            if (wrote <= 0 && errno != EINTR) {
                down_ = true;
            } else if (wrote > 0) {
                sent += static_cast<std::size_t>(wrote);
            }
        }
    }

    // The target's own request. While the machine runs nothing else reads the socket, so the
    // reply is read here, and what the host asks meanwhile is kept for the loop.
    std::optional<target::Frame> ask(target::Type type, std::vector<u8> payload) override {
        const u32 id = ++asked_;
        send({type, 0, id, std::move(payload)});
        for (;;) {
            while (auto frame = reader_.next()) {
                if ((frame->flags & target::flag_reply) != 0 && frame->id == id) {
                    return frame;
                }
                waiting_.push_back(std::move(*frame));
            }
            if (reader_.broken() || !receive(true)) {
                return std::nullopt;
            }
        }
    }

    // Reads what has come, waiting for something if `wait`. False once the host has gone.
    bool receive(bool wait) {
        pollfd waiting{descriptor_, POLLIN, 0};
        if (::poll(&waiting, 1, wait ? -1 : 0) <= 0) {
            return !down_;
        }
        std::array<u8, 65536> bytes;
        const ssize_t got = ::recv(descriptor_, bytes.data(), bytes.size(), 0);
        if (got == 0 || (got < 0 && errno != EINTR)) {
            down_ = true;
        } else if (got > 0) {
            reader_.feed(std::span<const u8>{bytes}.first(static_cast<std::size_t>(got)));
        }
        return !down_;
    }

    // The next frame for the target to take, of those that have come.
    std::optional<target::Frame> next() {
        if (!waiting_.empty()) {
            target::Frame frame = std::move(waiting_.front());
            waiting_.pop_front();
            return frame;
        }
        return reader_.next();
    }
    bool broken() const { return reader_.broken(); }

private:
    int descriptor_;
    std::atomic<bool> down_ = false;
    std::mutex sending_;
    target::FrameReader reader_;
    std::deque<target::Frame> waiting_;
    u32 asked_ = 0;
};

} // namespace

int serve_target(target::Target& target, u16 port) {
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    const int on = 1;
    ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    // This computer only: the protocol reads and writes the machine's memory for whoever asks.
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (listener < 0 ||
        ::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        ::listen(listener, 1) < 0) {
        std::println(stderr, "can't listen on port {}: {}", port, std::strerror(errno));
        return 1;
    }
    std::println(stderr, "target: listening on 127.0.0.1:{}", port);

    for (;;) {
        const int descriptor = ::accept(listener, nullptr, nullptr);
        if (descriptor < 0) {
            if (errno == EINTR) {
                continue;
            }
            std::println(stderr, "can't accept a host: {}", std::strerror(errno));
            return 1;
        }
        ::setsockopt(descriptor, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
        SocketLink link{descriptor};
        target.attach(&link);
        std::println(stderr, "target: a host connected");
        // One host at a time, as a console's stub has it. With a program running, a slice of
        // its time and then whatever has been asked; with none, wait to be asked.
        bool up = true;
        while (up) {
            up = link.receive(!target.running());
            while (const auto frame = link.next()) {
                target.receive(*frame);
                if (target.closing()) {
                    up = false;
                    break;
                }
            }
            up = up && !link.broken();
            if (up && target.running()) {
                target.run_slice();
            }
        }
        target.attach(nullptr);
        std::println(stderr, "target: the host has gone");
    }
}
