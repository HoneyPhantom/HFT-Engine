#include "hft/exchange/sim_exchange.hpp"

#include <cstring>

#include "hft/telemetry/tsc_clock.hpp"

namespace hft::exchange {

SimExchange::SimExchange(SimExchangeConfig cfg) noexcept
    : cfg_(std::move(cfg)), engine_(cfg_.engine_cfg) {
    (void)telemetry::TscClock::instance();
}

SimExchange::~SimExchange() {
    stop();
    close();
}

bool SimExchange::init() noexcept {
    close();
    if (!md_pub_.init(cfg_.feed_a, cfg_.feed_b)) {
        return false;
    }
    if (!order_server_.listen(cfg_.bind_ip.c_str(), cfg_.order_port)) {
        close();
        return false;
    }
    if (!drop_copy_server_.listen(cfg_.bind_ip.c_str(), cfg_.drop_copy_port)) {
        close();
        return false;
    }
    if (cfg_.logger != nullptr) {
        (void)cfg_.logger->try_logf(telemetry::LogLevel::kInfo,
                                    "SimExchange initialized order=%u dc=%u",
                                    order_server_.bound_port(),
                                    drop_copy_server_.bound_port());
    }
    return true;
}

void SimExchange::close() noexcept {
    order_server_.close();
    drop_copy_server_.close();
    md_pub_.close();
    client_fds_.clear();
}

void SimExchange::start() noexcept {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    worker_ = std::thread([this]() noexcept {
        if (cfg_.pin_worker) {
            (void)common::pin_thread(
                {cfg_.worker_core, common::ThreadPath::kHotRealtime, 0, 0});
        }
        while (running_.load(std::memory_order_acquire)) {
            poll_once(1);
        }
    });
}

void SimExchange::stop() noexcept {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

void SimExchange::poll_once(int timeout_ms) noexcept {
    BinaryTcpServer::MessageHandler dc_handler{this, &SimExchange::handle_drop_copy_bytes, nullptr};
    drop_copy_server_.poll_io(0, 0, dc_handler);

    BinaryTcpServer::MessageHandler order_handler{
        this, &SimExchange::handle_order_bytes, &SimExchange::handle_order_disconnect};
    order_server_.poll_io(timeout_ms, sizeof(common::ClientOrderMsg), order_handler);
}

void SimExchange::handle_order_bytes(void* ctx, int conn_fd,
                                     const std::uint8_t* data, std::size_t len) noexcept {
    auto* self = static_cast<SimExchange*>(ctx);
    if (len != sizeof(common::ClientOrderMsg)) {
        return;
    }
    common::ClientOrderMsg msg;
    std::memcpy(&msg, data, sizeof(msg));
    if (msg.magic != common::kOrderMagic) [[unlikely]] {
        return;
    }

    self->bind_client_fd(msg.client_id, conn_fd);
    const common::TimestampNs ts_ns = telemetry::TscClock::instance().now_ns();
    EventSink sink{self, &SimExchange::handle_exec_report, &SimExchange::handle_md_message};
    self->engine_.process_message(msg, ts_ns, sink);
    self->messages_processed_.fetch_add(1, std::memory_order_relaxed);
}

void SimExchange::handle_order_disconnect(void* ctx, int conn_fd) noexcept {
    auto* self = static_cast<SimExchange*>(ctx);
    self->unbind_fd(conn_fd);
}

void SimExchange::handle_drop_copy_bytes(void* /*ctx*/, int /*conn_fd*/,
                                         const std::uint8_t* /*data*/, std::size_t /*len*/) noexcept {}

void SimExchange::handle_exec_report(void* ctx, const common::ExecReport& report) noexcept {
    auto* self = static_cast<SimExchange*>(ctx);
    const int fd = self->find_client_fd(report.client_id);
    if (fd >= 0) {
        (void)self->order_server_.queue_send(fd, &report, sizeof(report));
    }

    common::ExecReport dc = report;
    dc.is_drop_copy = 1;
    self->drop_copy_server_.broadcast(&dc, sizeof(dc));
}

void SimExchange::handle_md_message(void* ctx, const common::MdMessage& msg) noexcept {
    auto* self = static_cast<SimExchange*>(ctx);
    self->md_pub_.publish(msg);
}

void SimExchange::bind_client_fd(std::uint32_t client_id, int fd) noexcept {
    for (auto& kv : client_fds_) {
        if (kv.first == client_id) {
            kv.second = fd;
            return;
        }
    }
    client_fds_.emplace_back(client_id, fd);
}

int SimExchange::find_client_fd(std::uint32_t client_id) const noexcept {
    for (const auto& kv : client_fds_) {
        if (kv.first == client_id) {
            return kv.second;
        }
    }
    return -1;
}

void SimExchange::unbind_fd(int fd) noexcept {
    for (std::size_t i = 0; i < client_fds_.size();) {
        if (client_fds_[i].second == fd) {
            client_fds_[i] = client_fds_.back();
            client_fds_.pop_back();
        } else {
            ++i;
        }
    }
}

}  // namespace hft::exchange
