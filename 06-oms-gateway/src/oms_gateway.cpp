#include "hft/oms/oms_gateway.hpp"

#include "hft/oms/wire_encoder.hpp"
#include "hft/telemetry/tsc_clock.hpp"

namespace hft::oms {

OmsGateway::OmsGateway(OmsGatewayConfig cfg) noexcept
    : cfg_(std::move(cfg)),
      sm_(cfg_.max_orders, cfg_.symbol_id),
      reconciler_(cfg_.max_orders),
      clock_(&telemetry::TscClock::instance()) {}

bool OmsGateway::connect(int timeout_ms) noexcept {
    if (!order_client_.connect(cfg_.host, cfg_.order_port, timeout_ms)) {
        return false;
    }
    if (cfg_.enable_drop_copy &&
        !dc_client_.connect(cfg_.host, cfg_.drop_copy_port, timeout_ms)) {
        order_client_.disconnect();
        return false;
    }
    return true;
}

void OmsGateway::disconnect() noexcept {
    order_client_.disconnect();
    dc_client_.disconnect();
}

bool OmsGateway::reconnect_order(int timeout_ms) noexcept {
    return order_client_.connect(cfg_.host, cfg_.order_port, timeout_ms);
}

bool OmsGateway::reconnect_drop_copy(int timeout_ms) noexcept {
    if (!cfg_.enable_drop_copy) {
        return true;
    }
    return dc_client_.connect(cfg_.host, cfg_.drop_copy_port, timeout_ms);
}

bool OmsGateway::submit_order(const common::OrderIntent& intent,
                              common::OrderId& cl_order_id_out,
                              common::TimestampNs client_ts_ns) noexcept {
    if (!order_client_.is_connected()) [[unlikely]] {
        return false;
    }
    const common::OrderId cl_id = next_cl_order_id_++;
    if (!sm_.submit_new(cl_id, intent)) [[unlikely]] {
        return false;
    }

    common::ClientOrderMsg msg;
    const common::TimestampNs ts = client_ts_ns > 0 ? client_ts_ns : clock_->now_ns();
    WireEncoder::encode_new_order(intent, cfg_.client_id, cl_id, ts, msg);
    if (!order_client_.queue_send(&msg, sizeof(msg))) [[unlikely]] {
        return false;
    }
    cl_order_id_out = cl_id;
    return true;
}

bool OmsGateway::cancel_order(common::OrderId orig_cl_order_id) noexcept {
    if (!order_client_.is_connected()) [[unlikely]] {
        return false;
    }
    if (!sm_.request_cancel(orig_cl_order_id)) [[unlikely]] {
        return false;
    }
    const common::OrderId cancel_id = next_cl_order_id_++;
    common::ClientOrderMsg msg;
    const common::TimestampNs ts = clock_->now_ns();
    WireEncoder::encode_cancel(cfg_.client_id, cfg_.symbol_id, cancel_id,
                               orig_cl_order_id, ts, msg);
    return order_client_.queue_send(&msg, sizeof(msg));
}

bool OmsGateway::replace_order(common::OrderId orig_cl_order_id,
                               common::Price new_price,
                               common::Qty new_qty,
                               common::OrderId& new_cl_order_id_out) noexcept {
    if (!order_client_.is_connected()) [[unlikely]] {
        return false;
    }
    const common::OrderId new_id = next_cl_order_id_++;
    if (!sm_.request_replace(orig_cl_order_id, new_id, new_price, new_qty)) [[unlikely]] {
        return false;
    }
    common::ClientOrderMsg msg;
    const common::TimestampNs ts = clock_->now_ns();
    WireEncoder::encode_replace(cfg_.client_id, cfg_.symbol_id, new_id,
                                orig_cl_order_id, new_price, new_qty, ts, msg);
    if (!order_client_.queue_send(&msg, sizeof(msg))) [[unlikely]] {
        return false;
    }
    new_cl_order_id_out = new_id;
    return true;
}

std::size_t OmsGateway::poll_once(int timeout_ms, OmsCallbacks* callbacks) noexcept {
    DiscrepancySink dsink{};
    if (callbacks != nullptr && callbacks->on_discrepancy != nullptr) {
        dsink.ctx = callbacks->ctx;
        dsink.on_discrepancy = callbacks->on_discrepancy;
    }
    DiscrepancySink* dsink_ptr = (dsink.on_discrepancy != nullptr) ? &dsink : nullptr;

    std::size_t events = 0;
    common::TimestampNs now_ns = 0;
    auto lazy_now_ns = [&]() noexcept -> common::TimestampNs {
        if (now_ns == 0) {
            now_ns = clock_->now_ns();
        }
        return now_ns;
    };

    if (order_client_.is_connected()) {
        events += order_client_.poll_frames(
            timeout_ms, sizeof(common::ExecReport),
            [&](const std::uint8_t* data, std::size_t len) noexcept {
                common::ExecReport rep;
                if (WireEncoder::deserialize_exec(std::span<const std::uint8_t>(data, len), rep)) {
                    (void)sm_.on_exec_report(rep);
                    if (cfg_.enable_drop_copy) {
                        (void)reconciler_.on_primary_exec(rep, lazy_now_ns(), dsink_ptr);
                    }
                    if (callbacks != nullptr && callbacks->on_exec != nullptr) {
                        callbacks->on_exec(callbacks->ctx, rep);
                    }
                }
            });
    }

    if (cfg_.enable_drop_copy && dc_client_.is_connected()) {
        events += dc_client_.poll_frames(
            0, sizeof(common::ExecReport),
            [&](const std::uint8_t* data, std::size_t len) noexcept {
                common::ExecReport rep;
                if (WireEncoder::deserialize_exec(std::span<const std::uint8_t>(data, len), rep)) {
                    if (rep.client_id == cfg_.client_id) {
                        (void)reconciler_.on_drop_copy_exec(rep, lazy_now_ns(), dsink_ptr);
                    }
                }
            });
    }

    if (cfg_.enable_drop_copy && cfg_.reconcile_timeout_ns > 0) {
        (void)reconciler_.audit_timeouts(lazy_now_ns(), cfg_.reconcile_timeout_ns, dsink_ptr);
    }

    return events;
}

}  // namespace hft::oms
