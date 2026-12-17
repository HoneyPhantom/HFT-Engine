#pragma once

#include <cstdint>
#include <string>

#include "hft/common/protocol.hpp"
#include "hft/feed/feed_arbitrator.hpp"
#include "hft/feed/zero_copy_decoder.hpp"
#include "hft/telemetry/zero_copy_spsc.hpp"

namespace hft::feed {

struct FeedListenerConfig {
    std::string feed_a_ip{"239.255.0.1"};
    std::string feed_b_ip{"239.255.0.2"};
    std::string iface_ip{"127.0.0.1"};
    int rcvbuf_bytes{4 * 1024 * 1024};
    std::uint16_t feed_a_port{10001};
    std::uint16_t feed_b_port{10002};
    common::SeqNum initial_expected_seq{1};
};

struct PacketSink {
    void* ctx{nullptr};
    void (*on_message)(void* ctx,
                       const common::MdMessage& msg,
                       FeedSource src,
                       ArbitrateOutcome outcome) noexcept{nullptr};
};

class UdpFeedListener {
public:
    UdpFeedListener() noexcept = default;
    ~UdpFeedListener();

    UdpFeedListener(const UdpFeedListener&) = delete;
    UdpFeedListener& operator=(const UdpFeedListener&) = delete;

    [[nodiscard]] bool init(const FeedListenerConfig& cfg) noexcept;
    void close() noexcept;

    std::size_t poll_once(int timeout_ms, PacketSink& sink) noexcept;

    template <std::size_t Capacity>
    std::size_t poll_to_ring(int timeout_ms,
                             telemetry::ZeroCopySPSC<common::MdMessage, Capacity>& ring) noexcept {
        struct RingCtx {
            telemetry::ZeroCopySPSC<common::MdMessage, Capacity>* r;
            std::uint64_t* dropped;
        } rctx{&ring, &ring_dropped_};

        PacketSink sink{
            &rctx,
            [](void* ctx, const common::MdMessage& msg, FeedSource, ArbitrateOutcome) noexcept {
                auto* rc = static_cast<RingCtx*>(ctx);
                common::MdMessage* slot = rc->r->get_write_slot();
                if (slot == nullptr) [[unlikely]] {
                    ++(*rc->dropped);
                    return;
                }
                *slot = msg;
                rc->r->commit_write();
            }};
        return poll_once(timeout_ms, sink);
    }

    [[nodiscard]] std::uint16_t bound_port_a() const noexcept { return bound_port_a_; }
    [[nodiscard]] std::uint16_t bound_port_b() const noexcept { return bound_port_b_; }
    [[nodiscard]] const FeedArbitrator& arbitrator() const noexcept { return arbitrator_; }
    [[nodiscard]] std::uint64_t bad_packets() const noexcept { return bad_packets_; }
    [[nodiscard]] std::uint64_t ring_dropped() const noexcept { return ring_dropped_; }

private:
    bool open_socket(const std::string& ip, std::uint16_t port,
                     const std::string& iface_ip, int rcvbuf_bytes,
                     int& fd_out, std::uint16_t& bound_port_out) noexcept;
    std::size_t drain_socket(int fd, FeedSource src, PacketSink& sink) noexcept;

    FeedArbitrator arbitrator_;
    std::uint64_t bad_packets_{0};
    std::uint64_t ring_dropped_{0};
    int sock_a_{-1};
    int sock_b_{-1};
    std::uint16_t bound_port_a_{0};
    std::uint16_t bound_port_b_{0};
};

}  // namespace hft::feed
