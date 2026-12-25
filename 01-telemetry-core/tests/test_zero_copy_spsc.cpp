#include "hft/telemetry/zero_copy_spsc.hpp"

#include <cstdint>
#include <memory>
#include <thread>

#include "hft/common/testing.hpp"
#include "hft/common/thread_utils.hpp"
#include "hft/common/types.hpp"

using hft::common::Price;
using hft::common::Qty;
using hft::telemetry::ZeroCopySPSC;

HFT_TEST("common_types_runtime_and_compile_time") {
    static_assert(Price::from_double(42.5) == Price::from_ticks(425'000));
    constexpr Price p = Price::from_double(100.125);
    HFT_CHECK(p.raw == 1'001'250);
    HFT_CHECK(p.to_double() == 100.125);
    Qty q{25};
    q += Qty{15};
    HFT_CHECK(q == Qty{40});
}

HFT_TEST("zero_copy_spsc_slots_empty_full_wraparound") {
    ZeroCopySPSC<std::uint64_t, 8> ring;
    HFT_CHECK(ring.empty());
    HFT_CHECK(ring.size_approx() == 0);
    HFT_CHECK(ring.capacity() == 8);
    HFT_CHECK(ring.peek_read_slot() == nullptr);

    for (std::uint64_t i = 0; i < 8; ++i) {
        std::uint64_t* slot = ring.get_write_slot();
        HFT_REQUIRE(slot != nullptr);
        *slot = i + 100;
        ring.commit_write();
    }
    HFT_CHECK(ring.get_write_slot() == nullptr);
    HFT_CHECK(ring.size_approx() == 8);

    for (std::uint64_t i = 0; i < 4; ++i) {
        const std::uint64_t* slot = ring.peek_read_slot();
        HFT_REQUIRE(slot != nullptr);
        HFT_CHECK(*slot == i + 100);
        ring.commit_read();
    }

    for (std::uint64_t i = 8; i < 12; ++i) {
        HFT_CHECK(ring.try_push(i + 100));
    }
    HFT_CHECK(!ring.try_push(999));

    for (std::uint64_t i = 4; i < 12; ++i) {
        std::uint64_t val = 0;
        HFT_CHECK(ring.try_pop(val));
        HFT_CHECK(val == i + 100);
    }
    HFT_CHECK(ring.empty());
    HFT_CHECK(ring.peek_read_slot() == nullptr);
}

HFT_TEST("zero_copy_spsc_concurrent_fifo_integrity") {
    struct Payload {
        std::uint64_t seq{0};
        std::uint64_t check{0};
    };

    constexpr std::uint64_t kCount = 2'000'000;
    auto ring = std::make_unique<ZeroCopySPSC<Payload, 4096>>();

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kCount; ++i) {
            Payload* slot = nullptr;
            while ((slot = ring->get_write_slot()) == nullptr) {
                hft::common::cpu_relax();
            }
            slot->seq = i;
            slot->check = i ^ 0x9E3779B97F4A7C15ULL;
            ring->commit_write();
        }
    });

    std::uint64_t expected = 1;
    bool order_ok = true;
    while (expected <= kCount) {
        const Payload* slot = ring->peek_read_slot();
        if (slot != nullptr) {
            if (slot->seq != expected || slot->check != (expected ^ 0x9E3779B97F4A7C15ULL)) {
                order_ok = false;
                break;
            }
            ring->commit_read();
            ++expected;
        } else {
            hft::common::cpu_relax();
        }
    }

    producer.join();
    HFT_CHECK(order_ok);
    HFT_CHECK(expected == kCount + 1);
    HFT_CHECK(ring->empty());
}

HFT_TEST("zero_copy_spsc_consume_batch_wraparound") {
    ZeroCopySPSC<std::uint64_t, 8> ring;
    std::size_t calls = 0;
    HFT_CHECK(ring.consume_batch([&](std::uint64_t&, std::size_t) { ++calls; }) == 0);
    HFT_CHECK(calls == 0);

    for (std::uint64_t i = 1; i <= 6; ++i) {
        HFT_CHECK(ring.try_push(i));
    }

    std::uint64_t expected = 1;
    const std::size_t first = ring.consume_batch(
        [&](const std::uint64_t& v, std::size_t idx) {
            HFT_CHECK(idx == (expected - 1));
            HFT_CHECK(v == expected);
            ++expected;
        },
        4);
    HFT_CHECK(first == 4);
    HFT_CHECK(expected == 5);

    for (std::uint64_t i = 7; i <= 12; ++i) {
        HFT_CHECK(ring.try_push(i));
    }
    HFT_CHECK(!ring.try_push(999));

    std::size_t drained = 0;
    while (expected <= 12) {
        const std::size_t n = ring.consume_batch(
            [&](const std::uint64_t& v, std::size_t idx) {
                HFT_CHECK(idx < 8);
                HFT_CHECK(v == expected);
                ++expected;
            },
            8);
        HFT_REQUIRE(n > 0);
        drained += n;
    }
    HFT_CHECK(drained == 8);
    HFT_CHECK(ring.empty());
}

HFT_TEST("thread_pin_hot_and_cold_paths") {
    HFT_CHECK(hft::common::hardware_core_count() >= 1);
    const hft::common::CoreTopology topo{};
    bool hot_ok = false;
    bool cold_ok = false;
    std::thread hot([&]() {
        hot_ok = hft::common::pin_thread(
            {topo.hot_feed_core, hft::common::ThreadPath::kHotInteractive, 0, 0});
    });
    std::thread cold([&]() {
        cold_ok = hft::common::pin_thread(
            {topo.cold_logger_core, hft::common::ThreadPath::kColdBackground, 0, 0});
    });
    hot.join();
    cold.join();
    HFT_CHECK(hot_ok);
    HFT_CHECK(cold_ok);
}

HFT_TEST_MAIN()
