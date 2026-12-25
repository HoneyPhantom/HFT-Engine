#include "hft/strategy/microprice_strategy.hpp"

#include <cmath>

namespace hft::strategy {

MicropriceImbalanceStrategy::MicropriceImbalanceStrategy(const StrategyConfig& cfg) noexcept
    : cfg_(cfg),
      imb_num_(static_cast<std::int64_t>(
          std::llround(cfg.imbalance_threshold * static_cast<double>(kFracScale)))),
      two_edge_num_(static_cast<std::int64_t>(
          std::llround(2.0 * cfg.microprice_edge_ticks * static_cast<double>(kFracScale)))),
      ofi_weight_num_(static_cast<std::int64_t>(
          std::llround(cfg.ofi_weight * static_cast<double>(kFracScale)))) {}

void MicropriceImbalanceStrategy::reset() noexcept {
    ticks_evaluated_ = 0;
    signals_emitted_ = 0;
    last_signal_ts_ns_ = 0;
    prev_ofi_ = 0;
}

}  // namespace hft::strategy
