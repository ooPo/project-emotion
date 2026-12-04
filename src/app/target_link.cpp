#include "app/target_link.h"

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstring>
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

    // Reads what has come, waiting for something if `wait`. False once the host has gone.
    bool receive(target::FrameReader& reader, bool wait) {
        pollfd waiting{descriptor_, POLLIN, 0};
        if (::poll(&waiting, 1, wait ? -1 : 0) <= 0) {
            return !down_;
        }
        std::array<u8, 65536> bytes;
        const ssize_t got = ::recv(descriptor_, bytes.data(), bytes.size(), 0);
        if (got == 0 || (got < 0 && errno != EINTR)) {
            down_ = true;
        } else if (got > 0) {
            reader.feed(std::span<const u8>{bytes}.first(static_cast<std::size_t>(got)));
        }
        return !down_;
    }

private:
    int descriptor_;
    bool down_ = false;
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
        target::FrameReader reader;
        target.attach(&link);
        std::println(stderr, "target: a host connected");
        // One host at a time, as a console's stub has it. With a program running, a slice of
        // its time and then whatever has been asked; with none, wait to be asked.
        bool up = true;
        while (up) {
            up = link.receive(reader, !target.running());
            while (const auto frame = reader.next()) {
                target.receive(*frame);
                if (target.closing()) {
                    up = false;
                    break;
                }
            }
            up = up && !reader.broken();
            if (up && target.running()) {
                target.run_slice();
            }
        }
        target.attach(nullptr);
        std::println(stderr, "target: the host has gone");
    }
}
