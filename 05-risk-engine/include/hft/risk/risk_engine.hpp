#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hft/common/book_types.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/protocol.hpp"
#include "hft/common/risk_types.hpp"
#include "hft/common/strategy_types.hpp"
#include "hft/risk/risk_rules.hpp"
#include "hft/risk/token_bucket.hpp"

namespace hft::risk {

struct BreakerState {
    common::TimestampNs tripped_at_ns{0};
    common::RiskRejectReason trip_reason{common::RiskRejectReason::kNone};
    bool kill_switch_active{false};
    bool circuit_breaker_tripped{false};
};

struct RiskCounters {
    std::uint64_t evaluated{0};
    std::uint64_t approved{0};
    std::uint64_t clamped{0};
    std::uint64_t rejected{0};
    std::uint64_t rate_limited{0};
    std::uint64_t breaker_trips{0};
    std::uint64_t fills_processed{0};
    std::uint64_t cancels_acked{0};
    std::uint64_t rejects_acked{0};
};

class RiskEngine {
public:
    static constexpr std::size_t kMaxStrategySlots = 256;

    explicit RiskEngine(const RiskConfig& cfg = {}, double starting_equity = 0.0) noexcept;

    [[nodiscard]] common::RiskDecision evaluate(const common::OrderIntent& intent,
                                                const MarketView& market,
                                                std::int64_t open_buy_qty = 0,
                                                std::int64_t open_sell_qty = 0) noexcept;

    template <std::size_t Depth>
    [[nodiscard]] common::RiskDecision evaluate(const common::OrderIntent& intent,
                                                const common::BookSnapshot<Depth>& snap,
                                                std::int64_t open_buy_qty = 0,
                                                std::int64_t open_sell_qty = 0) noexcept {
        return evaluate(intent, MarketView::from_snapshot(snap), open_buy_qty, open_sell_qty);
    }

    [[nodiscard]] common::RiskDecision evaluate_cancel(common::TimestampNs ts_ns = 0) noexcept;

    void on_fill(common::Side side,
                 common::Price fill_price,
                 common::Qty fill_qty,
                 common::TimestampNs ts_ns = 0) noexcept;

    void on_exec_report(const common::ExecReport& rep) noexcept;

    void on_market_update(const MarketView& market, common::TimestampNs ts_ns = 0) noexcept;

    template <std::size_t Depth>
    void on_market_update(const common::BookSnapshot<Depth>& snap) noexcept {
        on_market_update(MarketView::from_snapshot(snap),
                         snap.local_ts_ns > 0 ? snap.local_ts_ns : snap.exchange_ts_ns);
    }

    void activate_kill_switch(common::TimestampNs ts_ns = 0) noexcept;
    void reset_kill_switch() noexcept;
    void trip_circuit_breaker(common::RiskRejectReason reason,
                              common::TimestampNs ts_ns = 0) noexcept;
    void reset_circuit_breaker() noexcept;
    void update_config(const RiskConfig& new_config) noexcept;
    void reset_daily_session(double starting_equity = 0.0) noexcept;

    [[nodiscard]] const RiskConfig& config() const noexcept { return config_; }
    [[nodiscard]] const common::PortfolioState& portfolio() const noexcept { return portfolio_; }
    [[nodiscard]] const BreakerState& breaker() const noexcept { return breaker_; }
    [[nodiscard]] const RiskCounters& counters() const noexcept { return counters_; }
    [[nodiscard]] bool is_kill_switch_active() const noexcept { return breaker_.kill_switch_active; }
    [[nodiscard]] bool is_circuit_breaker_tripped() const noexcept {
        return breaker_.circuit_breaker_tripped;
    }

private:
    struct alignas(64) StrategyLimiterSlot {
        DeterministicTokenBucket limiter{};
        std::uint32_t strategy_id{0};
        bool occupied{false};
    };

    DeterministicTokenBucket& acquire_rate_limit_slot(std::uint32_t strategy_id) noexcept;
    void apply_fill_accounting(common::Side side, double fill_price_dollars,
                               std::int64_t fill_qty) noexcept;
    void recompute_mark_and_check_breakers(double mark_price_dollars,
                                           common::TimestampNs ts_ns) noexcept;

    common::PortfolioState portfolio_{};
    RiskConfig config_{};
    RiskCounters counters_{};
    BreakerState breaker_{};
    double starting_equity_{0.0};
    DeterministicTokenBucket fallback_limiter_{};
    std::array<StrategyLimiterSlot, kMaxStrategySlots> strategy_limiters_{};
};

}  // namespace hft::risk
