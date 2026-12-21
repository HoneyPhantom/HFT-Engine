#include <chrono>
#include <cstdint>
#include <cstdio>

#include "hft/common/thread_utils.hpp"
#include "hft/oms/drop_copy_reconciler.hpp"
#include "hft/oms/order_state_machine.hpp"
#include "hft/oms/wire_encoder.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/tsc_clock.hpp"

using namespace hft::common;
using namespace hft::oms;
using hft::telemetry::HdrHistogram;
using hft::telemetry::TscClock;

int main() {
    auto& clock = TscClock::instance();
    configure_hot_thread(CoreTopology{}.hot_strategy_core,
                         static_cast<std::uint32_t>(clock.ns_to_cycles(50'000)),
                         static_cast<std::uint32_t>(clock.ns_to_cycles(100'000)));

    OrderStateMachine sm(65536, 1);
    DropCopyReconciler rec(65536);

    OrderIntent intent{};
    intent.price = Price::from_double(100.25);
    intent.qty = Qty{10};
    intent.symbol_id = 1;
    intent.side = Side::kBuy;
    intent.order_type = OrderType::kLimit;
    intent.tif = TimeInForce::kIoc;
    intent.valid = true;

    ClientOrderMsg wire{};
    std::uint8_t wire_buf[sizeof(ClientOrderMsg)]{};

    ExecReport rep{};
    rep.symbol_id = 1;
    rep.client_id = 1;
    rep.exec_type = ExecType::kFill;
    rep.side = Side::kBuy;
    rep.last_price_ticks = intent.price.raw;
    rep.last_qty = 10;
    rep.leaves_qty = 0;

    for (std::uint64_t i = 1; i <= 10'000; ++i) {
        WireEncoder::encode_new_order(intent, 1, i, i, wire);
        (void)WireEncoder::serialize(wire, wire_buf);
        (void)sm.submit_new(i, intent);
        rep.cl_order_id = i;
        rep.exch_order_id = i;
        rep.exec_id = i;
        rep.seq_num = i;
        (void)sm.on_exec_report(rep);
        (void)rec.on_primary_exec(rep, i);
        (void)rec.on_drop_copy_exec(rep, i);
    }

    constexpr std::uint64_t kIters = 1'000'000;
    HdrHistogram hist(1, 1'000'000, 3);
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint64_t i = 10'001; i <= 10'000 + kIters; ++i) {
        rep.cl_order_id = i;
        rep.exch_order_id = i;
        rep.exec_id = i;
        rep.seq_num = i;

        const std::uint64_t c0 = TscClock::start_cycles();
        WireEncoder::encode_new_order(intent, 1, i, i, wire);
        (void)WireEncoder::serialize(wire, wire_buf);
        (void)sm.submit_new(i, intent);
        (void)sm.on_exec_report(rep);
        (void)rec.on_primary_exec(rep, i);
        (void)rec.on_drop_copy_exec(rep, i);
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(kIters) / secs / 1e6;

    std::printf("[OMS Encode+Submit+Fill+Reconcile Throughput] %.2f M orders/sec (%.3f s)\n",
                mops, secs);
    hist.print_summary(stdout, "OMS Full Lifecycle+Reconcile", "ns");
    return 0;
}
