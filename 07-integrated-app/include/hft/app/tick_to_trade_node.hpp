#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>

#include "hft/app/engine_config.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/protocol.hpp"
#include "hft/feed/order_book.hpp"
#include "hft/feed/udp_feed_listener.hpp"
#include "hft/oms/oms_gateway.hpp"
#include "hft/risk/risk_engine.hpp"
#include "hft/strategy/microprice_strategy.hpp"
#include "hft/telemetry/async_logger.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/zero_copy_spsc.hpp"

namespace hft::app {

struct alignas(64) IngressMdEvent {
    common::MdMessage md{};
    std::uint64_t rx_cycles{0};
    std::uint8_t feed_src{0};
    std::uint8_t reserved[55]{};
};

static_assert(sizeof(IngressMdEvent) == 128 && alignof(IngressMdEvent) == 64);
static_assert(std::is_trivially_copyable_v<IngressMdEvent>);

class TickToTradeNode {
public:
    static constexpr std::size_t kMdRingCapacity = 4096;

    explicit TickToTradeNode(const AppConfig& cfg = {},
                             telemetry::AsyncLogger* logger = nullptr) noexcept;
    ~TickToTradeNode();

    TickToTradeNode(const TickToTradeNode&) = delete;
    TickToTradeNode& operator=(const TickToTradeNode&) = delete;

    [[nodiscard]] bool init(int connect_timeout_ms = 1000) noexcept;
    void shutdown() noexcept;

    void start() noexcept;
    void stop() noexcept;

    std::size_t step_feed(int timeout_ms = 0) noexcept;
    std::size_t step_hot() noexcept;

    [[nodiscard]] const feed::UdpFeedListener& listener() const noexcept { return listener_; }
    [[nodiscard]] const feed::MboOrderBook& book() const noexcept { return book_; }
    [[nodiscard]] const strategy::MicropriceImbalanceStrategy& strategy() const noexcept {
        return strategy_;
    }
    [[nodiscard]] const risk::RiskEngine& risk() const noexcept { return risk_; }
    [[nodiscard]] const oms::OmsGateway& oms() const noexcept { return oms_; }
    [[nodiscard]] const telemetry::HdrHistogram& tick_to_trade_hist() const noexcept {
        return t2t_hist_;
    }
    [[nodiscard]] std::uint64_t orders_sent() const noexcept {
        return orders_sent_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::uint64_t feed_drops() const noexcept {
        return feed_drops_.load(std::memory_order_relaxed);
    }

private:
    void feed_loop() noexcept;
    void hot_loop() noexcept;
    void single_thread_loop() noexcept;
    void process_md_event(const common::MdMessage& md, std::uint64_t rx_cycles) noexcept;

    static void on_oms_exec(void* ctx, const common::ExecReport& rep) noexcept;
    static void on_oms_discrepancy(void* ctx, const oms::Discrepancy& d) noexcept;

    AppConfig cfg_;
    telemetry::AsyncLogger* logger_{nullptr};
    const telemetry::TscClock* clock_;
    feed::UdpFeedListener listener_;
    feed::MboOrderBook book_;
    strategy::MicropriceImbalanceStrategy strategy_;
    risk::RiskEngine risk_;
    oms::OmsGateway oms_;
    std::unique_ptr<telemetry::ZeroCopySPSC<IngressMdEvent, kMdRingCapacity>> md_ring_;
    telemetry::HdrHistogram t2t_hist_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> orders_sent_{0};
    std::atomic<std::uint64_t> feed_drops_{0};
    std::thread feed_thread_;
    std::thread hot_thread_;
};

}  // namespace hft::app
