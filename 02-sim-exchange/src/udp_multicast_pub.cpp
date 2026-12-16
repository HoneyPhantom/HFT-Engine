#include "hft/exchange/udp_multicast_pub.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hft::exchange {

namespace {

bool is_multicast_ipv4(std::uint32_t addr_host_order) noexcept {
    return (addr_host_order & 0xF0000000U) == 0xE0000000U;
}

}  // namespace

UdpMulticastPublisher::~UdpMulticastPublisher() {
    close();
}

bool UdpMulticastPublisher::init(const FeedEndpoint& feed_a,
                                 const FeedEndpoint& feed_b) noexcept {
    close();
    if (!init_socket(feed_a, sock_a_, addr_a_)) {
        close();
        return false;
    }
    if (!init_socket(feed_b, sock_b_, addr_b_)) {
        close();
        return false;
    }
    return true;
}

bool UdpMulticastPublisher::init_socket(const FeedEndpoint& ep,
                                        int& sock_out,
                                        sockaddr_in& addr_out) noexcept {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return false;
    }

    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    int sndbuf = 4 * 1024 * 1024;
    (void)::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    addr_out = sockaddr_in{};
    addr_out.sin_family = AF_INET;
    addr_out.sin_port = htons(ep.port);
    if (::inet_pton(AF_INET, ep.ip.c_str(), &addr_out.sin_addr) != 1) {
        ::close(fd);
        return false;
    }

    const std::uint32_t host_ip = ntohl(addr_out.sin_addr.s_addr);
    if (is_multicast_ipv4(host_ip)) {
        const unsigned char ttl = ep.ttl;
        const unsigned char loop = 1;
        (void)::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
        (void)::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));

        if (!ep.iface_ip.empty()) {
            in_addr if_addr{};
            if (::inet_pton(AF_INET, ep.iface_ip.c_str(), &if_addr) == 1) {
                (void)::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &if_addr, sizeof(if_addr));
            }
        }
    }

    sock_out = fd;
    return true;
}

void UdpMulticastPublisher::close() noexcept {
    if (sock_a_ >= 0) {
        ::close(sock_a_);
        sock_a_ = -1;
    }
    if (sock_b_ >= 0) {
        ::close(sock_b_);
        sock_b_ = -1;
    }
}

void UdpMulticastPublisher::publish(const common::MdMessage& msg) noexcept {
    if (!drop_a_) {
        (void)publish_single(0, msg);
    }
    if (!drop_b_) {
        (void)publish_single(1, msg);
    }
}

bool UdpMulticastPublisher::publish_single(int feed_index, const common::MdMessage& msg) noexcept {
    const int fd = (feed_index == 0) ? sock_a_ : sock_b_;
    const sockaddr_in& addr = (feed_index == 0) ? addr_a_ : addr_b_;
    if (fd < 0) {
        return false;
    }

    const ssize_t sent = ::sendto(fd, &msg, sizeof(msg), 0,
                                  reinterpret_cast<const sockaddr*>(&addr),
                                  sizeof(addr));
    if (sent == static_cast<ssize_t>(sizeof(msg))) {
        if (feed_index == 0) {
            ++sent_a_;
        } else {
            ++sent_b_;
        }
        return true;
    }
    if (feed_index == 0) {
        ++errors_a_;
    } else {
        ++errors_b_;
    }
    return false;
}

}  // namespace hft::exchange
