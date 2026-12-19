#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

#include "hft/common/book_types.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/risk_types.hpp"
#include "hft/common/strategy_types.hpp"

namespace hft::risk {

struct alignas(8) MarketView {
    std::int64_t best_bid_ticks{0};
    std::int64_t best_ask_ticks{0};
    std::int64_t last_trade_ticks{0};
    common::TimestampNs timestamp_ns{0};
    bool book_valid{false};

    [[nodiscard]] HFT_FORCEINLINE bool has_valid_bbo() const noexcept {
        return book_valid && best_bid_ticks > 0 && best_ask_ticks > 0 &&
               best_ask_ticks >= best_bid_ticks;
    }

    [[nodiscard]] HFT_FORCEINLINE bool has_market_ref() const noexcept {
        return has_valid_bbo() || last_trade_ticks > 0;
    }

    [[nodiscard]] HFT_FORCEINLINE double reference_ticks(std::int64_t fallback_ticks) const noexcept {
        if (has_valid_bbo()) {
            return 0.5 * (static_cast<double>(best_bid_ticks) + static_cast<double>(best_ask_ticks));
        }
        if (last_trade_ticks > 0) {
            return static_cast<double>(last_trade_ticks);
        }
        return static_cast<double>(fallback_ticks);
    }

    template <std::size_t Depth>
    [[nodiscard]] static HFT_FORCEINLINE MarketView from_snapshot(
        const common::BookSnapshot<Depth>& snap) noexcept {
        MarketView v;
        v.best_bid_ticks = snap.bid_depth > 0 ? snap.bids[0].price_ticks : 0;
        v.best_ask_ticks = snap.ask_depth > 0 ? snap.asks[0].price_ticks : 0;
        v.last_trade_ticks = snap.last_trade_price_ticks > 0 ? snap.last_trade_price_ticks : 0;
        v.timestamp_ns = snap.local_ts_ns > 0 ? snap.local_ts_ns : snap.exchange_ts_ns;
        v.book_valid = snap.has_bbo();
        return v;
    }
};

struct RiskConfig {
    double max_price_collar_pct{0.05};
    double max_daily_loss{250'000.0};
    double max_drawdown{500'000.0};
    double max_order_notional{2'000'000.0};
    double max_gross_notional{10'000'000.0};
    std::int64_t max_order_qty{500};
    std::int64_t max_abs_position{2'000};
    std::uint64_t max_market_age_ns{0};
    std::uint32_t max_orders_per_sec{10'000};
    bool allow_qty_clamping{false};
    bool require_market_ref{true};
    bool allow_cancels_during_halt{true};
};

namespace rules {

[[nodiscard]] constexpr __int128 i128(std::int64_t v) noexcept {
    return static_cast<__int128>(v);
}

[[nodiscard]] constexpr __int128 abs_i128(__int128 v) noexcept {
    return v < 0 ? -v : v;
}

[[nodiscard]] constexpr common::RiskDecision make_reject(
    common::RiskRejectReason reason,
    common::Price price = {}) noexcept {
    common::RiskDecision d;
    d.approved_qty = common::Qty{0};
    d.approved_price = price;
    d.reason = reason;
    d.status = common::RiskStatus::kRejected;
    return d;
}

[[nodiscard]] constexpr common::RiskDecision make_approve(
    common::Qty qty,
    common::Price price) noexcept {
    common::RiskDecision d;
    d.approved_qty = qty;
    d.approved_price = price;
    d.reason = common::RiskRejectReason::kNone;
    d.status = common::RiskStatus::kApproved;
    return d;
}

[[nodiscard]] constexpr common::RiskDecision make_clamp(
    common::RiskRejectReason reason,
    common::Qty clamped_qty,
    common::Price price) noexcept {
    common::RiskDecision d;
    d.approved_qty = clamped_qty;
    d.approved_price = price;
    d.reason = reason;
    d.status = common::RiskStatus::kClamped;
    return d;
}

[[nodiscard]] HFT_FORCEINLINE common::RiskRejectReason check_input_bounds(
    const common::OrderIntent& intent) noexcept {
    if (intent.qty.raw <= 0) [[unlikely]] {
        return common::RiskRejectReason::kInvalidQty;
    }
    if (intent.order_type == common::OrderType::kLimit && intent.price.raw <= 0) [[unlikely]] {
        return common::RiskRejectReason::kInvalidPrice;
    }
    return common::RiskRejectReason::kNone;
}

[[nodiscard]] HFT_FORCEINLINE common::RiskRejectReason check_market_ref(
    const common::OrderIntent& intent,
    const MarketView& market,
    const RiskConfig& cfg) noexcept {
    const bool needs_ref = cfg.require_market_ref || intent.order_type == common::OrderType::kMarket;
    if (needs_ref && !market.has_market_ref()) [[unlikely]] {
        return common::RiskRejectReason::kMissingMarketRef;
    }
    if (cfg.max_market_age_ns > 0 && market.timestamp_ns > 0 &&
        intent.signal_ts_ns > market.timestamp_ns &&
        (intent.signal_ts_ns - market.timestamp_ns) > cfg.max_market_age_ns) [[unlikely]] {
        return common::RiskRejectReason::kStaleMarketData;
    }
    return common::RiskRejectReason::kNone;
}

[[nodiscard]] HFT_FORCEINLINE std::int64_t effective_eval_price_ticks(
    const common::OrderIntent& intent,
    const MarketView& market) noexcept {
    if (intent.order_type == common::OrderType::kLimit) {
        return intent.price.raw;
    }
    if (intent.side == common::Side::kBuy) {
        return market.best_ask_ticks > 0 ? market.best_ask_ticks : market.last_trade_ticks;
    }
    return market.best_bid_ticks > 0 ? market.best_bid_ticks : market.last_trade_ticks;
}

[[nodiscard]] HFT_FORCEINLINE common::RiskRejectReason check_price_collar(
    const common::OrderIntent& intent,
    const MarketView& market,
    const RiskConfig& cfg) noexcept {
    if (intent.order_type == common::OrderType::kMarket ||
        cfg.max_price_collar_pct <= 0.0 ||
        !market.has_market_ref()) {
        return common::RiskRejectReason::kNone;
    }
    const double ref = market.reference_ticks(intent.price.raw);
    if (ref <= 0.0) [[unlikely]] {
        return common::RiskRejectReason::kMissingMarketRef;
    }
    const double diff = std::abs(static_cast<double>(intent.price.raw) - ref);
    if (diff > ref * cfg.max_price_collar_pct + 1e-9) [[unlikely]] {
        return common::RiskRejectReason::kPriceCollarBreach;
    }
    return common::RiskRejectReason::kNone;
}

[[nodiscard]] inline common::RiskDecision evaluate_qty_and_exposure(
    const common::OrderIntent& intent,
    const MarketView& market,
    const common::PortfolioState& portfolio,
    const RiskConfig& cfg,
    std::int64_t open_buy_qty = 0,
    std::int64_t open_sell_qty = 0) noexcept {
    const std::int64_t eval_px_ticks = effective_eval_price_ticks(intent, market);
    if (eval_px_ticks <= 0) [[unlikely]] {
        return make_reject(common::RiskRejectReason::kInvalidPrice);
    }

    std::int64_t allowed_qty = intent.qty.raw;
    auto limiting_reason = common::RiskRejectReason::kNone;

    auto clamp_or_reject = [&](std::int64_t cap, common::RiskRejectReason reason) noexcept -> bool {
        if (allowed_qty <= cap) {
            return true;
        }
        if (!cfg.allow_qty_clamping) {
            limiting_reason = reason;
            return false;
        }
        allowed_qty = cap;
        limiting_reason = reason;
        return allowed_qty > 0;
    };

    if (cfg.max_order_qty > 0) {
        if (!clamp_or_reject(cfg.max_order_qty, common::RiskRejectReason::kMaxOrderQty)) {
            return make_reject(limiting_reason);
        }
    }

    const __int128 max_i64 = i128(std::numeric_limits<std::int64_t>::max());
    if (i128(allowed_qty) * i128(eval_px_ticks) > max_i64) [[unlikely]] {
        const auto safe_cap = static_cast<std::int64_t>(max_i64 / i128(eval_px_ticks));
        if (!clamp_or_reject(safe_cap, common::RiskRejectReason::kMaxOrderNotional)) {
            return make_reject(limiting_reason);
        }
    }

    if (cfg.max_order_notional > 0.0) {
        const __int128 max_scaled =
            static_cast<__int128>(cfg.max_order_notional * static_cast<double>(common::kPriceScale));
        if (i128(allowed_qty) * i128(eval_px_ticks) > max_scaled) {
            const auto cap = static_cast<std::int64_t>(max_scaled / i128(eval_px_ticks));
            if (!clamp_or_reject(cap, common::RiskRejectReason::kMaxOrderNotional)) {
                return make_reject(limiting_reason);
            }
        }
    }

    const std::int64_t working_base =
        (intent.side == common::Side::kBuy)
            ? (portfolio.net_position + open_buy_qty)
            : (portfolio.net_position - open_sell_qty);

    auto projected_for = [&](std::int64_t q) noexcept -> __int128 {
        return (intent.side == common::Side::kBuy) ? (i128(working_base) + i128(q))
                                                   : (i128(working_base) - i128(q));
    };

    auto is_reducing = [&](__int128 projected) noexcept -> bool {
        return (working_base < 0 && intent.side == common::Side::kBuy && projected <= 0) ||
               (working_base > 0 && intent.side == common::Side::kSell && projected >= 0);
    };

    if (cfg.max_abs_position > 0) {
        const __int128 projected = projected_for(allowed_qty);
        const __int128 max_pos = i128(cfg.max_abs_position);
        if (!is_reducing(projected) && abs_i128(projected) > max_pos) {
            const __int128 headroom = (intent.side == common::Side::kBuy)
                                          ? (max_pos - i128(working_base))
                                          : (max_pos + i128(working_base));
            const std::int64_t cap = headroom > 0 ? static_cast<std::int64_t>(headroom) : 0;
            if (!clamp_or_reject(cap, common::RiskRejectReason::kMaxPositionBreach)) {
                return make_reject(limiting_reason);
            }
        }
    }

    if (cfg.max_gross_notional > 0.0) {
        const __int128 projected = projected_for(allowed_qty);
        const __int128 max_gross_scaled =
            static_cast<__int128>(cfg.max_gross_notional * static_cast<double>(common::kPriceScale));
        const __int128 eval_px = i128(eval_px_ticks);
        if (!is_reducing(projected) && abs_i128(projected) * eval_px > max_gross_scaled) {
            const __int128 max_units = max_gross_scaled / eval_px;
            const __int128 headroom = (intent.side == common::Side::kBuy)
                                          ? (max_units - i128(working_base))
                                          : (max_units + i128(working_base));
            const std::int64_t cap = headroom > 0 ? static_cast<std::int64_t>(headroom) : 0;
            if (!clamp_or_reject(cap, common::RiskRejectReason::kMaxGrossExposure)) {
                return make_reject(limiting_reason);
            }
        }
    }

    const common::Price out_price =
        (intent.order_type == common::OrderType::kLimit) ? intent.price : common::Price{0};
    if (allowed_qty < intent.qty.raw) {
        return make_clamp(limiting_reason, common::Qty{allowed_qty}, out_price);
    }
    return make_approve(common::Qty{allowed_qty}, out_price);
}

}  // namespace rules
}  // namespace hft::risk
