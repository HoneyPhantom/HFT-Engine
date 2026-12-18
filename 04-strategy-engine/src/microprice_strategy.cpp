#include "hft/strategy/microprice_strategy.hpp"

namespace hft::strategy {

MicropriceImbalanceStrategy::MicropriceImbalanceStrategy(const StrategyConfig& cfg) noexcept
    : cfg_(cfg),
      inv_tick_size_(cfg.tick_size_ticks > 0 ? (1.0 / static_cast<double>(cfg.tick_size_ticks))
                                             : 0.0),
      two_edge_thresh_(2.0 * cfg.microprice_edge_ticks) {}

void MicropriceImbalanceStrategy::reset() noexcept {
    ticks_evaluated_ = 0;
    signals_emitted_ = 0;
    last_signal_ts_ns_ = 0;
    prev_ofi_ = 0;
}

}  // namespace hft::strategy
