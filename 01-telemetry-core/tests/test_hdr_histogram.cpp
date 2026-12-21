#include "hft/telemetry/hdr_histogram.hpp"

#include "hft/common/testing.hpp"

using hft::telemetry::HdrHistogram;

HFT_TEST("hdr_empty_and_single_value") {
    HdrHistogram h(1, 1'000'000, 3);
    HFT_CHECK(h.total_count() == 0);
    HFT_CHECK(h.min() == 0);
    HFT_CHECK(h.max() == 0);
    HFT_CHECK(h.value_at_percentile(99.0) == 0);

    h.record(42);
    HFT_CHECK(h.total_count() == 1);
    HFT_CHECK(h.min() == 42);
    HFT_CHECK(h.max() == 42);
    HFT_CHECK(h.value_at_percentile(50.0) == 42);
    HFT_CHECK(h.value_at_percentile(99.999) == 42);

    h.reset();
    HFT_CHECK(h.total_count() == 0);
}

HFT_TEST("hdr_percentiles_and_clamping") {
    HdrHistogram h(1, 100'000, 3);
    for (std::uint64_t i = 1; i <= 10'000; ++i) {
        if (i <= 9'900) {
            h.record(100);
        } else if (i <= 9'990) {
            h.record(5'000);
        } else {
            h.record(50'000);
        }
    }
    h.record(500'000);

    HFT_CHECK(h.total_count() == 10'001);
    HFT_CHECK(h.min() == 100);
    HFT_CHECK(h.max() == 100'000);

    const auto s = h.summary();
    HFT_CHECK(s.p50 == 100);
    HFT_CHECK(s.p90 == 100);
    HFT_CHECK(s.p99 >= 100 && s.p99 <= 5'100);
    HFT_CHECK(s.p99_9 >= 4'900 && s.p99_9 <= 51'000);
    HFT_CHECK(s.p99_99 >= 49'000);
    HFT_CHECK(s.min <= s.p50 && s.p50 <= s.p90 && s.p90 <= s.p99 && s.p99 <= s.p99_9 &&
              s.p99_9 <= s.p99_99 && s.p99_99 <= s.p99_999 && s.p99_999 <= s.max);

    HdrHistogram tail(1, 10'000'000, 3);
    for (int i = 0; i < 2499; ++i) {
        tail.record(3'333);
    }
    tail.record(91'875);
    const auto ts = tail.summary();
    HFT_CHECK(ts.min == 3'333);
    HFT_CHECK(ts.max == 91'875);
    HFT_CHECK(ts.min <= ts.p50 && ts.p99_99 <= ts.max && ts.p99_999 <= ts.max);
}

HFT_TEST("hdr_merge") {
    HdrHistogram a(1, 1'000'000, 3);
    HdrHistogram b(1, 1'000'000, 3);
    a.record(10, 50);
    b.record(1'000, 50);
    HFT_REQUIRE(a.merge(b));
    HFT_CHECK(a.total_count() == 100);
    HFT_CHECK(a.min() == 10);
    HFT_CHECK(a.max() == 1'000);
    HFT_CHECK(a.value_at_percentile(50.0) == 10);
    HFT_CHECK(a.value_at_percentile(99.0) >= 1'000);
}

HFT_TEST_MAIN()
