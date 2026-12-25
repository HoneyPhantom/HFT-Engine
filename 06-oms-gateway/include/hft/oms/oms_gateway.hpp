#pragma once

#include <cstdint>
#include <string>

#include "hft/common/oms_types.hpp"
#include "hft/common/protocol.hpp"
#include "hft/common/strategy_types.hpp"
#include "hft/oms/drop_copy_reconciler.hpp"
#include "hft/oms/order_state_machine.hpp"
#include "hft/oms/tcp_client.hpp"

namespace hft::telemetry {
class TscClock;
}

namespace hft::oms {

struct OmsGatewayConfig {
    std::string host{"127.0.0.1"};
    std::uint64_t reconcile_timeout_ns{100'000'000ULL};
    std::size_t max_orders{65536};
    std::uint32_t client_id{1};
    common::SymbolId symbol_id{1};
    std::uint16_t order_port{9001};
    std::uint16_t drop_copy_port{9002};
    bool enable_drop_copy{true};
};

struct OmsCallbacks {
    void* ctx{nullptr};
    void (*on_exec)(void* ctx, const common::ExecReport& rep) noexcept{nullptr};
    void (*on_discrepancy)(void* ctx, const Discrepancy& d) noexcept{nullptr};
};

class OmsGateway {
public:
    explicit OmsGateway(OmsGatewayConfig cfg = {}) noexcept;

    [[nodiscard]] bool connect(int timeout_ms = 1000) noexcept;
    void disconnect() noexcept;

    [[nodiscard]] bool reconnect_order(int timeout_ms = 1000) noexcept;
    [[nodiscard]] bool reconnect_drop_copy(int timeout_ms = 1000) noexcept;

    [[nodiscard]] bool submit_order(const common::OrderIntent& intent,
                                    common::OrderId& cl_order_id_out,
                                    common::TimestampNs client_ts_ns = 0) noexcept;
    [[nodiscard]] bool cancel_order(common::OrderId orig_cl_order_id) noexcept;
    [[nodiscard]] bool replace_order(common::OrderId orig_cl_order_id,
                                     common::Price new_price,
                                     common::Qty new_qty,
                                     common::OrderId& new_cl_order_id_out) noexcept;

    std::size_t poll_once(int timeout_ms = 0, OmsCallbacks* callbacks = nullptr) noexcept;

    [[nodiscard]] bool is_order_connected() const noexcept { return order_client_.is_connected(); }

    [[nodiscard]] const OrderStateMachine& state_machine() const noexcept { return sm_; }
    [[nodiscard]] OrderStateMachine& state_machine() noexcept { return sm_; }
    [[nodiscard]] const DropCopyReconciler& reconciler() const noexcept { return reconciler_; }
    [[nodiscard]] DropCopyReconciler& reconciler() noexcept { return reconciler_; }
    [[nodiscard]] const common::OpenExposure& exposure() const noexcept { return sm_.exposure(); }

private:
    OmsGatewayConfig cfg_;
    OrderStateMachine sm_;
    DropCopyReconciler reconciler_;
    TcpClient order_client_;
    TcpClient dc_client_;
    const telemetry::TscClock* clock_;
    common::OrderId next_cl_order_id_{1};
};

}  // namespace hft::oms
