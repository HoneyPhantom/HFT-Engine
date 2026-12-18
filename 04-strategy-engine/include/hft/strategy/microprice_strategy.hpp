#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "hft/common/book_types.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/strategy_types.hpp"

namespace hft::strategy {

struct StrategyConfig {
    double imbalance_threshold{0.25};
    double microprice_edge_ticks{0.20};
    double ofi_weight{0.0};
    std::int64_t tick_size_ticks{100};
    std::int64_t max_spread_ticks{5000};
    std::int64_t order_qty{10};
    std::uint64_t cooldown_ns{0};
    std::size_t depth_levels{3};
    common::SymbolId symbol_id{1};
    std::uint32_t strategy_id{1};
    common::OrderType order_type{common::OrderType::kLimit};
    common::TimeInForce tif{common::TimeInForce::kIoc};
};

class MicropriceImbalanceStrategy {
public:
    explicit MicropriceImbalanceStrategy(const StrategyConfig& cfg = {}) noexcept;

    void reset() noexcept;

    [[nodiscard]] HFT_FORCEINLINE bool evaluate(const common::BookSnapshot<5>& snap,
                                                common::OrderIntent& out) noexcept {
        out.valid = false;
        ++ticks_evaluated_;

        if (!snap.has_bbo() || snap.symbol_id != cfg_.symbol_id) [[unlikely]] {
            return false;
        }

        const std::int64_t spread = snap.spread_ticks();
        if (spread < 0 || spread > cfg_.max_spread_ticks || cfg_.tick_size_ticks <= 0 ||
            cfg_.order_qty <= 0) [[unlikely]] {
            return false;
        }

        if (cfg_.cooldown_ns > 0 && last_signal_ts_ns_ > 0 &&
            snap.local_ts_ns >= last_signal_ts_ns_ &&
            (snap.local_ts_ns - last_signal_ts_ns_) < cfg_.cooldown_ns) {
            prev_ofi_ = snap.ofi;
            return false;
        }

        const std::size_t levels = std::min<std::size_t>(
            cfg_.depth_levels,
            std::min<std::size_t>(snap.bid_depth, snap.ask_depth));
        if (levels == 0) [[unlikely]] {
            return false;
        }

        std::int64_t bid_vol = 0;
        std::int64_t ask_vol = 0;
        for (std::size_t i = 0; i < levels; ++i) {
            bid_vol += snap.bids[i].qty;
            ask_vol += snap.asks[i].qty;
        }
        const std::int64_t total_vol = bid_vol + ask_vol;
        if (total_vol <= 0) [[unlikely]] {
            return false;
        }

        const std::int64_t diff_vol = bid_vol - ask_vol;
        const double imb_rhs = cfg_.imbalance_threshold * static_cast<double>(total_vol);
        const std::int64_t ofi_delta = snap.ofi - prev_ofi_;
        prev_ofi_ = snap.ofi;

        if (static_cast<double>(diff_vol) < imb_rhs &&
            static_cast<double>(diff_vol) > -imb_rhs) {
            return false;
        }

        const std::int64_t bq0 = snap.bids[0].qty;
        const std::int64_t aq0 = snap.asks[0].qty;
        const std::int64_t top_denom = bq0 + aq0;
        if (top_denom <= 0) [[unlikely]] {
            return false;
        }

        const double scaled_edge =
            static_cast<double>(spread) * static_cast<double>(bq0 - aq0) * inv_tick_size_ +
            cfg_.ofi_weight * static_cast<double>(ofi_delta) *
                static_cast<double>(2 * top_denom);
        const double edge_rhs = two_edge_thresh_ * static_cast<double>(top_denom);

        if (static_cast<double>(diff_vol) >= imb_rhs && scaled_edge >= edge_rhs) {
            const double inv_total = 1.0 / static_cast<double>(total_vol);
            const double inv_top2 = 1.0 / static_cast<double>(2 * top_denom);
            out.signal_ts_ns = snap.local_ts_ns;
            out.source_seq = snap.seq_num;
            out.price = common::Price::from_ticks(snap.asks[0].price_ticks);
            out.qty = common::Qty{cfg_.order_qty};
            out.signal_score =
                static_cast<double>(diff_vol) * inv_total + scaled_edge * inv_top2;
            out.symbol_id = cfg_.symbol_id;
            out.strategy_id = cfg_.strategy_id;
            out.side = common::Side::kBuy;
            out.order_type = cfg_.order_type;
            out.tif = cfg_.tif;
            out.valid = true;
            last_signal_ts_ns_ = snap.local_ts_ns;
            ++signals_emitted_;
            return true;
        }

        if (static_cast<double>(diff_vol) <= -imb_rhs && scaled_edge <= -edge_rhs) {
            const double inv_total = 1.0 / static_cast<double>(total_vol);
            const double inv_top2 = 1.0 / static_cast<double>(2 * top_denom);
            out.signal_ts_ns = snap.local_ts_ns;
            out.source_seq = snap.seq_num;
            out.price = common::Price::from_ticks(snap.bids[0].price_ticks);
            out.qty = common::Qty{cfg_.order_qty};
            out.signal_score =
                static_cast<double>(diff_vol) * inv_total + scaled_edge * inv_top2;
            out.symbol_id = cfg_.symbol_id;
            out.strategy_id = cfg_.strategy_id;
            out.side = common::Side::kSell;
            out.order_type = cfg_.order_type;
            out.tif = cfg_.tif;
            out.valid = true;
            last_signal_ts_ns_ = snap.local_ts_ns;
            ++signals_emitted_;
            return true;
        }

        return false;
    }

    [[nodiscard]] const StrategyConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint64_t ticks_evaluated() const noexcept { return ticks_evaluated_; }
    [[nodiscard]] std::uint64_t signals_emitted() const noexcept { return signals_emitted_; }

private:
    StrategyConfig cfg_;
    double inv_tick_size_{0.01};
    double two_edge_thresh_{0.40};
    std::uint64_t ticks_evaluated_{0};
    std::uint64_t signals_emitted_{0};
    common::TimestampNs last_signal_ts_ns_{0};
    std::int64_t prev_ofi_{0};
};

}  // namespace hft::strategy
