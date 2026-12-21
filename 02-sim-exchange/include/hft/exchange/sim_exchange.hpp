#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hft/common/protocol.hpp"
#include "hft/common/thread_utils.hpp"
#include "hft/exchange/matching_engine.hpp"
#include "hft/exchange/tcp_server.hpp"
#include "hft/exchange/udp_multicast_pub.hpp"
#include "hft/telemetry/async_logger.hpp"

namespace hft::exchange {

struct SimExchangeConfig {
    ExchangeConfig engine_cfg{};
    std::string bind_ip{"127.0.0.1"};
    FeedEndpoint feed_a{"239.255.0.1", 10001, "127.0.0.1", 1};
    FeedEndpoint feed_b{"239.255.0.2", 10002, "127.0.0.1", 1};
    telemetry::AsyncLogger* logger{nullptr};
    int worker_core{common::CoreTopology{}.hot_exchange_core};
    std::uint16_t order_port{9001};
    std::uint16_t drop_copy_port{9002};
    bool pin_worker{true};
};

class SimExchange {
public:
    explicit SimExchange(SimExchangeConfig cfg = {}) noexcept;
    ~SimExchange();

    SimExchange(const SimExchange&) = delete;
    SimExchange& operator=(const SimExchange&) = delete;

    [[nodiscard]] bool init() noexcept;
    void close() noexcept;

    void start() noexcept;
    void stop() noexcept;
    void poll_once(int timeout_ms = 1) noexcept;

    [[nodiscard]] std::uint16_t order_port() const noexcept { return order_server_.bound_port(); }
    [[nodiscard]] std::uint16_t drop_copy_port() const noexcept { return drop_copy_server_.bound_port(); }
    [[nodiscard]] MatchingEngine& engine() noexcept { return engine_; }
    [[nodiscard]] const MatchingEngine& engine() const noexcept { return engine_; }
    [[nodiscard]] UdpMulticastPublisher& publisher() noexcept { return md_pub_; }
    [[nodiscard]] std::uint64_t messages_processed() const noexcept {
        return messages_processed_.load(std::memory_order_relaxed);
    }

private:
    static void handle_order_bytes(void* ctx, int conn_fd,
                                   const std::uint8_t* data, std::size_t len) noexcept;
    static void handle_order_disconnect(void* ctx, int conn_fd) noexcept;
    static void handle_drop_copy_bytes(void* ctx, int conn_fd,
                                       const std::uint8_t* data, std::size_t len) noexcept;
    static void handle_exec_report(void* ctx, const common::ExecReport& report) noexcept;
    static void handle_md_message(void* ctx, const common::MdMessage& msg) noexcept;

    void bind_client_fd(std::uint32_t client_id, int fd) noexcept;
    [[nodiscard]] int find_client_fd(std::uint32_t client_id) const noexcept;
    void unbind_fd(int fd) noexcept;

    SimExchangeConfig cfg_;
    MatchingEngine engine_;
    UdpMulticastPublisher md_pub_;
    BinaryTcpServer order_server_;
    BinaryTcpServer drop_copy_server_;

    std::vector<std::pair<std::uint32_t, int>> client_fds_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> messages_processed_{0};
    std::thread worker_;
};

}  // namespace hft::exchange
