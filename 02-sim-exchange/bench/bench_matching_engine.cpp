#include <chrono>
#include <cstdint>
#include <cstdio>

#include "hft/common/thread_utils.hpp"
#include "hft/exchange/matching_engine.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/tsc_clock.hpp"

using namespace hft::common;
using namespace hft::exchange;
using hft::telemetry::HdrHistogram;
using hft::telemetry::TscClock;

namespace {

void noop_exec(void*, const ExecReport&) noexcept {}
void noop_md(void*, const MdMessage&) noexcept {}

}  // namespace

int main() {
    auto& clock = TscClock::instance();
    configure_hot_thread(CoreTopology{}.hot_exchange_core,
                         static_cast<std::uint32_t>(clock.ns_to_cycles(50'000)),
                         static_cast<std::uint32_t>(clock.ns_to_cycles(100'000)));
    MatchingEngine engine;
    EventSink sink{nullptr, &noop_exec, &noop_md};

    constexpr std::size_t kIters = 1'000'000;
    HdrHistogram hist(1, 10'000'000, 3);

    ClientOrderMsg seed{};
    seed.symbol_id = 1;
    seed.client_id = 1;
    seed.msg_type = ClientMsgType::kNewOrder;
    seed.side = Side::kSell;
    seed.order_type = OrderType::kLimit;
    seed.tif = TimeInForce::kDay;
    seed.price_ticks = Price::from_double(100.00).raw;
    seed.qty = 10;

    ClientOrderMsg taker = seed;
    taker.client_id = 2;
    taker.side = Side::kBuy;

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 1; i <= kIters; ++i) {
        seed.cl_order_id = i;
        taker.cl_order_id = i;
        const std::uint64_t c0 = TscClock::start_cycles();
        engine.process_message(seed, i, sink);
        engine.process_message(taker, i, sink);
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double orders_per_sec = static_cast<double>(kIters * 2) / secs / 1e6;

    std::printf("[MatchingEngine Add+Match Throughput] %.2f M orders/sec (%.3f s)\n",
                orders_per_sec, secs);
    hist.print_summary(stdout, "MatchingEngine Add+Match Pair", "ns");
    return 0;
}
