#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hft/common/oms_types.hpp"
#include "hft/common/order_pool.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/protocol.hpp"
#include "hft/common/strategy_types.hpp"

namespace hft::oms {

struct OrderIdHasher {
    [[nodiscard]] HFT_FORCEINLINE std::size_t operator()(common::OrderId id) const noexcept {
        std::uint64_t x = id;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<std::size_t>(x ^ (x >> 31));
    }
};

class OrderStateMachine {
public:
    static constexpr std::size_t kDefaultMaxOrders = 65536;
    static constexpr std::size_t kTerminalHistory = 4096;

    explicit OrderStateMachine(std::size_t max_orders = kDefaultMaxOrders,
                               common::SymbolId symbol_id = 1) noexcept;

    void reset() noexcept;

    [[nodiscard]] bool submit_new(common::OrderId cl_order_id,
                                  const common::OrderIntent& intent) noexcept;

    [[nodiscard]] bool request_cancel(common::OrderId orig_cl_order_id) noexcept;

    [[nodiscard]] bool request_replace(common::OrderId orig_cl_order_id,
                                       common::OrderId new_cl_order_id,
                                       common::Price new_price,
                                       common::Qty new_qty) noexcept;

    bool on_exec_report(const common::ExecReport& rep) noexcept;

    [[nodiscard]] bool find_order(common::OrderId cl_order_id,
                                  common::OrderRecord& out) const noexcept;

    [[nodiscard]] const common::OpenExposure& exposure() const noexcept { return exposure_; }
    [[nodiscard]] std::uint64_t orders_submitted() const noexcept { return orders_submitted_; }
    [[nodiscard]] std::uint64_t reports_applied() const noexcept { return reports_applied_; }
    [[nodiscard]] std::uint64_t out_of_order_fills() const noexcept { return out_of_order_fills_; }
    [[nodiscard]] std::uint64_t unknown_reports() const noexcept { return unknown_reports_; }

private:
    struct alignas(64) InternalOrder {
        common::OrderRecord rec{};
        common::Price pending_price{};
        common::Qty pending_qty{};
        common::OrderId pending_cl_order_id{0};
        common::OrderState pre_pending_state{common::OrderState::kOpen};
        bool has_pending_replace{false};
    };

    [[nodiscard]] static constexpr bool is_exposure_active(common::OrderState s) noexcept {
        return !common::is_terminal_order_state(s);
    }

    void adjust_exposure(common::Side side, std::int64_t delta_qty) noexcept;
    void record_terminal(common::OrderId cl_order_id) noexcept;

    common::OrderPool<InternalOrder> pool_;
    common::FlatIndexMap<common::OrderId, OrderIdHasher> order_map_;
    std::array<common::OrderId, kTerminalHistory> terminal_ring_{};
    common::OpenExposure exposure_{};
    std::uint64_t orders_submitted_{0};
    std::uint64_t reports_applied_{0};
    std::uint64_t out_of_order_fills_{0};
    std::uint64_t unknown_reports_{0};
    std::size_t terminal_cursor_{0};
    std::size_t terminal_count_{0};
};

}  // namespace hft::oms
