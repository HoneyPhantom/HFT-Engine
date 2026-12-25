#include "hft/risk/risk_engine.hpp"

#include <algorithm>
#include <cmath>

namespace hft::risk {

RiskEngine::RiskEngine(const RiskConfig& cfg, double starting_equity) noexcept
    : portfolio_{.peak_equity = starting_equity},
      config_(cfg),
      starting_equity_(starting_equity),
      fallback_limiter_(cfg.max_orders_per_sec) {}

common::RiskDecision RiskEngine::evaluate(const common::OrderIntent& intent,
                                          const MarketView& market,
                                          std::int64_t open_buy_qty,
                                          std::int64_t open_sell_qty) noexcept {
    ++counters_.evaluated;

    auto finalize = [&](common::RiskDecision decision) noexcept -> common::RiskDecision {
        if (decision.status == common::RiskStatus::kApproved) {
            ++counters_.approved;
        } else if (decision.status == common::RiskStatus::kClamped) {
            ++counters_.clamped;
        } else {
            ++counters_.rejected;
        }
        return decision;
    };

    if (breaker_.kill_switch_active) [[unlikely]] {
        return finalize(rules::make_reject(common::RiskRejectReason::kKillSwitchActive));
    }
    if (breaker_.circuit_breaker_tripped) [[unlikely]] {
        return finalize(rules::make_reject(common::RiskRejectReason::kCircuitBreakerTripped));
    }

    if (const auto rc = rules::check_input_bounds(intent); rc != common::RiskRejectReason::kNone) [[unlikely]] {
        return finalize(rules::make_reject(rc));
    }
    if (const auto rc = rules::check_market_ref(intent, market, config_);
        rc != common::RiskRejectReason::kNone) [[unlikely]] {
        return finalize(rules::make_reject(rc));
    }
    if (const auto rc = rules::check_price_collar(intent, market, config_);
        rc != common::RiskRejectReason::kNone) [[unlikely]] {
        return finalize(rules::make_reject(rc));
    }

    if (!acquire_rate_limit_slot(intent.strategy_id).allow(intent.signal_ts_ns)) [[unlikely]] {
        ++counters_.rate_limited;
        return finalize(rules::make_reject(common::RiskRejectReason::kRateLimitExceeded));
    }

    return finalize(rules::evaluate_qty_and_exposure(
        intent, market, portfolio_, config_, open_buy_qty, open_sell_qty));
}

common::RiskDecision RiskEngine::evaluate_cancel(common::TimestampNs /*ts_ns*/) noexcept {
    ++counters_.evaluated;
    if (breaker_.kill_switch_active && !config_.allow_cancels_during_halt) {
        ++counters_.rejected;
        return rules::make_reject(common::RiskRejectReason::kKillSwitchActive);
    }
    if (breaker_.circuit_breaker_tripped && !config_.allow_cancels_during_halt) {
        ++counters_.rejected;
        return rules::make_reject(common::RiskRejectReason::kCircuitBreakerTripped);
    }
    ++counters_.approved;
    return rules::make_approve(common::Qty{0}, common::Price{0});
}

void RiskEngine::on_fill(common::Side side,
                         common::Price fill_price,
                         common::Qty fill_qty,
                         common::TimestampNs ts_ns) noexcept {
    if (fill_qty.raw <= 0) {
        return;
    }
    ++counters_.fills_processed;

    const double fill_dollars = fill_price.to_double();
    apply_fill_accounting(side, fill_dollars, fill_qty.raw);
    portfolio_.last_mark_price = fill_dollars;
    recompute_mark_and_check_breakers(fill_dollars, ts_ns);
}

void RiskEngine::on_exec_report(const common::ExecReport& rep) noexcept {
    switch (rep.exec_type) {
        case common::ExecType::kPartialFill:
        case common::ExecType::kFill:
            on_fill(rep.side,
                    common::Price::from_ticks(rep.last_price_ticks),
                    common::Qty{rep.last_qty},
                    rep.transact_ts_ns);
            break;
        case common::ExecType::kCanceled:
            ++counters_.cancels_acked;
            break;
        case common::ExecType::kRejected:
            ++counters_.rejects_acked;
            break;
        case common::ExecType::kAck:
        case common::ExecType::kReplaced:
            break;
    }
}

void RiskEngine::on_market_update(const MarketView& market, common::TimestampNs ts_ns) noexcept {
    if (!market.has_market_ref()) {
        return;
    }
    const double ref_ticks = market.reference_ticks(0);
    if (ref_ticks <= 0.0) {
        return;
    }
    static constexpr double kInvPriceScale = 1.0 / static_cast<double>(common::kPriceScale);
    const double mark_dollars = ref_ticks * kInvPriceScale;
    portfolio_.last_mark_price = mark_dollars;
    if (portfolio_.net_position == 0) {
        return;
    }
    recompute_mark_and_check_breakers(mark_dollars, ts_ns);
}

void RiskEngine::activate_kill_switch(common::TimestampNs ts_ns) noexcept {
    breaker_.kill_switch_active = true;
    if (breaker_.tripped_at_ns == 0) {
        breaker_.tripped_at_ns = ts_ns;
    }
}

void RiskEngine::reset_kill_switch() noexcept {
    breaker_.kill_switch_active = false;
}

void RiskEngine::trip_circuit_breaker(common::RiskRejectReason reason,
                                      common::TimestampNs ts_ns) noexcept {
    if (!breaker_.circuit_breaker_tripped) {
        ++counters_.breaker_trips;
        breaker_.trip_reason = reason;
        breaker_.tripped_at_ns = ts_ns;
    }
    breaker_.circuit_breaker_tripped = true;
}

void RiskEngine::reset_circuit_breaker() noexcept {
    breaker_.circuit_breaker_tripped = false;
    breaker_.trip_reason = common::RiskRejectReason::kNone;
    breaker_.tripped_at_ns = 0;
}

void RiskEngine::update_config(const RiskConfig& new_config) noexcept {
    config_ = new_config;
    fallback_limiter_.reconfigure(config_.max_orders_per_sec);
    for (auto& slot : strategy_limiters_) {
        if (slot.occupied) {
            slot.limiter.reconfigure(config_.max_orders_per_sec);
        }
    }
}

void RiskEngine::reset_daily_session(double starting_equity) noexcept {
    starting_equity_ = starting_equity;
    portfolio_.realized_pnl = 0.0;
    portfolio_.unrealized_pnl = 0.0;
    portfolio_.daily_pnl = 0.0;
    portfolio_.peak_equity = starting_equity_;
    portfolio_.drawdown = 0.0;
    if (portfolio_.net_position != 0 && portfolio_.last_mark_price > 0.0) {
        portfolio_.avg_entry_price = portfolio_.last_mark_price;
    }
    fallback_limiter_.reset();
    for (auto& slot : strategy_limiters_) {
        if (slot.occupied) {
            slot.limiter.reset();
        }
    }
    if (portfolio_.last_mark_price > 0.0) {
        recompute_mark_and_check_breakers(portfolio_.last_mark_price, 0);
    }
}

DeterministicTokenBucket& RiskEngine::acquire_rate_limit_slot(
    std::uint32_t strategy_id) noexcept {
    if (last_limiter_ != nullptr && last_strategy_id_ == strategy_id) [[likely]] {
        return *last_limiter_;
    }
    constexpr std::size_t kMask = kMaxStrategySlots - 1;
    std::size_t idx = (static_cast<std::size_t>(strategy_id) * 2654435761ULL) & kMask;
    for (std::size_t probe = 0; probe < kMaxStrategySlots; ++probe) {
        StrategyLimiterSlot& slot = strategy_limiters_[idx];
        if (!slot.occupied) {
            slot.strategy_id = strategy_id;
            slot.occupied = true;
            slot.limiter.reconfigure(config_.max_orders_per_sec);
            last_strategy_id_ = strategy_id;
            last_limiter_ = &slot.limiter;
            return slot.limiter;
        }
        if (slot.strategy_id == strategy_id) {
            last_strategy_id_ = strategy_id;
            last_limiter_ = &slot.limiter;
            return slot.limiter;
        }
        idx = (idx + 1) & kMask;
    }
    return fallback_limiter_;
}

void RiskEngine::apply_fill_accounting(common::Side side,
                                       double fill_price_dollars,
                                       std::int64_t fill_qty) noexcept {
    const std::int64_t signed_fill = (side == common::Side::kBuy) ? fill_qty : -fill_qty;

    if (portfolio_.net_position == 0) {
        portfolio_.net_position = signed_fill;
        portfolio_.avg_entry_price = fill_price_dollars;
        return;
    }

    const bool same_dir =
        (portfolio_.net_position > 0 && signed_fill > 0) ||
        (portfolio_.net_position < 0 && signed_fill < 0);

    if (same_dir) {
        const double abs_old = static_cast<double>(std::abs(portfolio_.net_position));
        const double abs_add = static_cast<double>(fill_qty);
        portfolio_.avg_entry_price =
            (abs_old * portfolio_.avg_entry_price + abs_add * fill_price_dollars) /
            (abs_old + abs_add);
        portfolio_.net_position += signed_fill;
        return;
    }

    const std::int64_t abs_pos = std::abs(portfolio_.net_position);
    const std::int64_t closed = std::min(abs_pos, fill_qty);

    if (portfolio_.net_position > 0) {
        portfolio_.realized_pnl +=
            static_cast<double>(closed) * (fill_price_dollars - portfolio_.avg_entry_price);
    } else {
        portfolio_.realized_pnl +=
            static_cast<double>(closed) * (portfolio_.avg_entry_price - fill_price_dollars);
    }

    if (fill_qty < abs_pos) {
        portfolio_.net_position += signed_fill;
    } else if (fill_qty == abs_pos) {
        portfolio_.net_position = 0;
        portfolio_.avg_entry_price = 0.0;
    } else {
        const std::int64_t rem = fill_qty - abs_pos;
        portfolio_.net_position = (side == common::Side::kBuy) ? rem : -rem;
        portfolio_.avg_entry_price = fill_price_dollars;
    }
}

void RiskEngine::recompute_mark_and_check_breakers(double mark_price_dollars,
                                                   common::TimestampNs ts_ns) noexcept {
    if (portfolio_.net_position != 0 && mark_price_dollars > 0.0) {
        portfolio_.unrealized_pnl =
            static_cast<double>(portfolio_.net_position) *
            (mark_price_dollars - portfolio_.avg_entry_price);
    } else {
        portfolio_.unrealized_pnl = 0.0;
    }

    portfolio_.daily_pnl = portfolio_.realized_pnl + portfolio_.unrealized_pnl;

    const double equity = starting_equity_ + portfolio_.daily_pnl;
    if (equity > portfolio_.peak_equity) {
        portfolio_.peak_equity = equity;
    }
    portfolio_.drawdown = portfolio_.peak_equity - equity;

    if (config_.max_daily_loss > 0.0 && portfolio_.daily_pnl <= -config_.max_daily_loss) {
        trip_circuit_breaker(common::RiskRejectReason::kDailyLossBreach, ts_ns);
    }
    if (config_.max_drawdown > 0.0 && portfolio_.drawdown >= config_.max_drawdown) {
        trip_circuit_breaker(common::RiskRejectReason::kMaxDrawdownBreach, ts_ns);
    }
}

}  // namespace hft::risk
