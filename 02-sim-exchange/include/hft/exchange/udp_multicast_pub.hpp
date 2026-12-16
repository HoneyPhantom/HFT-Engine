#pragma once

#include <cstdint>
#include <netinet/in.h>
#include <string>

#include "hft/common/protocol.hpp"

namespace hft::exchange {

struct FeedEndpoint {
    std::string ip{"239.255.0.1"};
    std::uint16_t port{10001};
    std::string iface_ip{"127.0.0.1"};
    std::uint8_t ttl{1};
};

class UdpMulticastPublisher {
public:
    UdpMulticastPublisher() noexcept = default;
    ~UdpMulticastPublisher();

    UdpMulticastPublisher(const UdpMulticastPublisher&) = delete;
    UdpMulticastPublisher& operator=(const UdpMulticastPublisher&) = delete;

    [[nodiscard]] bool init(const FeedEndpoint& feed_a, const FeedEndpoint& feed_b) noexcept;
    void close() noexcept;

    void publish(const common::MdMessage& msg) noexcept;
    bool publish_single(int feed_index, const common::MdMessage& msg) noexcept;

    void set_drop_flags(bool drop_a, bool drop_b) noexcept {
        drop_a_ = drop_a;
        drop_b_ = drop_b;
    }

    [[nodiscard]] std::uint64_t sent_a() const noexcept { return sent_a_; }
    [[nodiscard]] std::uint64_t sent_b() const noexcept { return sent_b_; }
    [[nodiscard]] std::uint64_t errors_a() const noexcept { return errors_a_; }
    [[nodiscard]] std::uint64_t errors_b() const noexcept { return errors_b_; }

private:
    bool init_socket(const FeedEndpoint& ep, int& sock_out, sockaddr_in& addr_out) noexcept;

    int sock_a_{-1};
    int sock_b_{-1};
    sockaddr_in addr_a_{};
    sockaddr_in addr_b_{};
    bool drop_a_{false};
    bool drop_b_{false};
    std::uint64_t sent_a_{0};
    std::uint64_t sent_b_{0};
    std::uint64_t errors_a_{0};
    std::uint64_t errors_b_{0};
};

}  // namespace hft::exchange
