#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "hft/common/thread_utils.hpp"
#include "hft/feed/feed_arbitrator.hpp"
#include "hft/feed/order_book.hpp"
#include "hft/feed/zero_copy_decoder.hpp"
#include "hft/telemetry/hdr_histogram.hpp"
#include "hft/telemetry/tsc_clock.hpp"

using namespace hft::common;
using namespace hft::feed;
using hft::telemetry::HdrHistogram;
using hft::telemetry::TscClock;

int main() {
    auto& clock = TscClock::instance();
    configure_hot_thread(CoreTopology{}.hot_feed_core,
                         static_cast<std::uint32_t>(clock.ns_to_cycles(50'000)),
                         static_cast<std::uint32_t>(clock.ns_to_cycles(100'000)));
    constexpr std::size_t kUpdates = 1'000'000;

    std::vector<MdMessage> msgs;
    msgs.reserve(kUpdates);
    for (std::size_t i = 0; i < kUpdates; ++i) {
        const std::size_t pair_idx = i / 2;
        MdMessage m{};
        m.symbol_id = 1;
        m.seq_num = i + 1;
        m.timestamp_ns = i * 100;
        m.order_id = (pair_idx % 8192) + 1;
        m.price_ticks = Price::from_double(100.00).raw + static_cast<std::int64_t>((pair_idx % 100) * 100);
        m.qty = 100;
        m.side = ((pair_idx & 1U) == 0) ? Side::kBuy : Side::kSell;
        m.msg_type = ((i & 1U) == 0) ? MdMsgType::kAddOrder : MdMsgType::kCancelOrder;
        msgs.push_back(m);
    }

    FeedArbitrator arb(1);
    MboOrderBook book;
    HdrHistogram hist(1, 10'000'000, 3);

    std::uint8_t raw[sizeof(MdMessage)]{};
    MdMessage decoded{};
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < kUpdates; ++i) {
        std::memcpy(raw, &msgs[i], sizeof(MdMessage));
        const std::uint64_t c0 = TscClock::start_cycles();
        if (ZeroCopyDecoder::decode(raw, decoded) == DecodeStatus::kOk) [[likely]] {
            if (FeedArbitrator::is_accepted_outcome(
                    arb.on_packet(FeedSource::kFeedA, decoded.seq_num))) [[likely]] {
                (void)book.apply(decoded, c0);
            }
        }
        const std::uint64_t c1 = TscClock::stop_cycles();
        hist.record(clock.cycles_to_ns(c1 - c0));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double mops = static_cast<double>(kUpdates) / secs / 1e6;

    std::printf("[Feed Decode+Arbitrate+BookUpdate Throughput] %.2f M msgs/sec (%.3f s)\n",
                mops, secs);
    hist.print_summary(stdout, "Feed Decode+Arbitrate+MboBook", "ns");
    return 0;
}
