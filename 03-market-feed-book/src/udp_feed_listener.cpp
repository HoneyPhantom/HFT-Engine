#include "hft/feed/udp_feed_listener.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hft::feed {

namespace {

bool is_multicast_ipv4(std::uint32_t addr_host_order) noexcept {
    return (addr_host_order & 0xF0000000U) == 0xE0000000U;
}

}  // namespace

UdpFeedListener::~UdpFeedListener() {
    close();
}

bool UdpFeedListener::init(const FeedListenerConfig& cfg) noexcept {
    close();
    arbitrator_.reset(cfg.initial_expected_seq);
    bad_packets_ = 0;
    ring_dropped_ = 0;

    if (!open_socket(cfg.feed_a_ip, cfg.feed_a_port, cfg.iface_ip,
                     cfg.rcvbuf_bytes, sock_a_, bound_port_a_)) {
        close();
        return false;
    }
    if (!open_socket(cfg.feed_b_ip, cfg.feed_b_port, cfg.iface_ip,
                     cfg.rcvbuf_bytes, sock_b_, bound_port_b_)) {
        close();
        return false;
    }
    return true;
}

bool UdpFeedListener::open_socket(const std::string& ip, std::uint16_t port,
                                  const std::string& iface_ip, int rcvbuf_bytes,
                                  int& fd_out, std::uint16_t& bound_port_out) noexcept {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return false;
    }

    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    int one = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
    (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf_bytes, sizeof(rcvbuf_bytes));

    in_addr parsed{};
    if (::inet_pton(AF_INET, ip.c_str(), &parsed) != 1) {
        ::close(fd);
        return false;
    }

    const bool is_mc = is_multicast_ipv4(ntohl(parsed.s_addr));
    sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(port);
    bind_addr.sin_addr.s_addr = is_mc ? htonl(INADDR_ANY) : parsed.s_addr;

    if (::bind(fd, reinterpret_cast<const sockaddr*>(&bind_addr), sizeof(bind_addr)) < 0) {
        ::close(fd);
        return false;
    }

    if (is_mc) {
        ip_mreq mreq{};
        mreq.imr_multiaddr = parsed;
        if (!iface_ip.empty() && ::inet_pton(AF_INET, iface_ip.c_str(), &mreq.imr_interface) == 1) {
        } else {
            mreq.imr_interface.s_addr = htonl(INADDR_ANY);
        }
        if (::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
            ::close(fd);
            return false;
        }
    }

    sockaddr_in actual{};
    socklen_t actual_len = sizeof(actual);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&actual), &actual_len) == 0) {
        bound_port_out = ntohs(actual.sin_port);
    } else {
        bound_port_out = port;
    }

    fd_out = fd;
    return true;
}

void UdpFeedListener::close() noexcept {
    if (sock_a_ >= 0) {
        ::close(sock_a_);
        sock_a_ = -1;
    }
    if (sock_b_ >= 0) {
        ::close(sock_b_);
        sock_b_ = -1;
    }
    bound_port_a_ = 0;
    bound_port_b_ = 0;
}

std::size_t UdpFeedListener::poll_once(int timeout_ms, PacketSink& sink) noexcept {
    if (sock_a_ < 0 || sock_b_ < 0) {
        return 0;
    }

    if (timeout_ms == 0) {
        std::size_t accepted = drain_socket(sock_a_, FeedSource::kFeedA, sink);
        accepted += drain_socket(sock_b_, FeedSource::kFeedB, sink);
        return accepted;
    }

    pollfd pfds[2]{
        {sock_a_, POLLIN, 0},
        {sock_b_, POLLIN, 0},
    };
    const int rc = ::poll(pfds, 2, timeout_ms);
    if (rc <= 0) {
        return 0;
    }

    std::size_t accepted = 0;
    if ((pfds[0].revents & POLLIN) != 0) {
        accepted += drain_socket(sock_a_, FeedSource::kFeedA, sink);
    }
    if ((pfds[1].revents & POLLIN) != 0) {
        accepted += drain_socket(sock_b_, FeedSource::kFeedB, sink);
    }
    return accepted;
}

std::size_t UdpFeedListener::drain_socket(int fd, FeedSource src, PacketSink& sink) noexcept {
    alignas(64) std::uint8_t buf[4096];
    std::size_t accepted = 0;

    while (true) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                break;
            }
            break;
        }

        const auto bytes = std::span<const std::uint8_t>(buf, static_cast<std::size_t>(n));
        ZeroCopyDecoder::decode_batch(
            bytes,
            [&](const common::MdMessage& msg) noexcept {
                const ArbitrateOutcome outcome = arbitrator_.on_packet(src, msg.seq_num);
                if (FeedArbitrator::is_accepted_outcome(outcome)) {
                    ++accepted;
                    if (sink.on_message != nullptr) {
                        sink.on_message(sink.ctx, msg, src, outcome);
                    }
                }
            },
            &bad_packets_);
    }

    return accepted;
}

}  // namespace hft::feed
