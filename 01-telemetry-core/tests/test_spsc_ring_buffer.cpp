#include "hft/telemetry/spsc_ring_buffer.hpp"

#include <cstdint>
#include <memory>
#include <thread>

#include "hft/common/testing.hpp"

using hft::telemetry::SpscRingBuffer;

HFT_TEST("spsc_empty_full_and_wraparound") {
    SpscRingBuffer<std::uint64_t, 8> ring;
    HFT_CHECK(ring.empty());
    HFT_CHECK(ring.size_approx() == 0);
    HFT_CHECK(ring.capacity() == 8);

    std::uint64_t val = 0;
    HFT_CHECK(!ring.try_pop(val));

    for (std::uint64_t i = 0; i < 8; ++i) {
        HFT_CHECK(ring.try_push(i + 100));
    }
    HFT_CHECK(!ring.try_push(999));
    HFT_CHECK(ring.size_approx() == 8);

    for (std::uint64_t i = 0; i < 4; ++i) {
        HFT_CHECK(ring.try_pop(val));
        HFT_CHECK(val == i + 100);
    }

    for (std::uint64_t i = 8; i < 12; ++i) {
        HFT_CHECK(ring.try_push(i + 100));
    }
    HFT_CHECK(!ring.try_push(999));

    for (std::uint64_t i = 4; i < 12; ++i) {
        HFT_CHECK(ring.try_pop(val));
        HFT_CHECK(val == i + 100);
    }
    HFT_CHECK(ring.empty());
    HFT_CHECK(!ring.try_pop(val));
}

HFT_TEST("spsc_concurrent_fifo_integrity") {
    constexpr std::uint64_t kCount = 2'000'000;
    auto ring = std::make_unique<SpscRingBuffer<std::uint64_t, 4096>>();

    std::thread producer([&]() {
        for (std::uint64_t i = 1; i <= kCount; ++i) {
            while (!ring->try_push(i)) {
                hft::common::cpu_relax();
            }
        }
    });

    std::uint64_t expected = 1;
    bool order_ok = true;
    while (expected <= kCount) {
        std::uint64_t v = 0;
        if (ring->try_pop(v)) {
            if (v != expected) {
                order_ok = false;
                break;
            }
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

HFT_TEST_MAIN()
