#include <chrono>
#include <cstdint>
#include <cstdio>

#include "hft/common/thread_utils.hpp"
#include "hft/risk/risk_engine.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/tsc_clock.hpp"

using namespace hft::common;
using namespace hft::risk;
using hft::telemetry::HdrHistogram;
using hft::telemetry::TscClock;

int main() {
    auto& clock = TscClock::instance();
    configure_hot_thread(CoreTopology{}.hot_strategy_core,
                         static_cast<std::uint32_t>(clock.ns_to_cycles(50'000)),
                         static_cast<std::uint32_t>(clock.ns_to_cycles(100'000)));

    RiskConfig cfg;
    cfg.max_orders_per_sec = 10'000'000;
    cfg.max_market_age_ns = 5'000'000ULL;
    RiskEngine risk(cfg, 1'000'000.0);

    OrderIntent intent{};
    intent.price = Price::from_double(100.05);
    intent.qty = Qty{10};
    intent.symbol_id = 1;
    intent.strategy_id = 1;
    intent.side = Side::kBuy;
    intent.order_type = OrderType::kLimit;
    intent.tif = TimeInForce::kIoc;
    intent.valid = true;

    BookSnapshot<5> snap{};
    snap.symbol_id = 1;
    snap.valid = true;
    snap.bid_depth = 1;
    snap.ask_depth = 1;
    snap.bids[0] = {Price::from_double(99.95).raw, 100};
    snap.asks[0] = {Price::from_double(100.05).raw, 100};

    for (std::size_t i = 0; i < 20'000; ++i) {
        intent.signal_ts_ns = (i + 1) * 1000;
        snap.local_ts_ns = intent.signal_ts_ns;
        (void)risk.evaluate(intent, snap);
    }

    constexpr std::size_t kIters = 2'000'000;
    HdrHistogram hist(1, 1'000'000, 3);
    std::uint64_t approved = 0;

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < kIters; ++i) {
        const std::uint64_t ts = (i + 20'001) * 1000;
        intent.signal_ts_ns = ts;
        snap.local_ts_ns = ts;
        const std::uint64_t c0 = TscClock::start_cycles();
        const RiskDecision d = risk.evaluate(intent, snap);
        const std::uint64_t c1 = TscClock::stop_cycles();
        if (d.is_approved()) {
            ++approved;
        }
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(kIters) / secs / 1e6;

    std::printf("[RiskEngine Evaluate Throughput] %.2f M checks/sec (approved=%llu, %.3f s)\n",
                mops, static_cast<unsigned long long>(approved), secs);
    hist.print_summary(stdout, "RiskEngine::evaluate", "ns");
    return 0;
}
