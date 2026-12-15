#pragma once

#include <cstdint>
#include <cstdio>
#include <vector>

namespace hft::telemetry {

struct LatencySummary {
    std::uint64_t count{0};
    std::uint64_t min{0};
    std::uint64_t p50{0};
    std::uint64_t p90{0};
    std::uint64_t p99{0};
    std::uint64_t p99_9{0};
    std::uint64_t p99_99{0};
    std::uint64_t p99_999{0};
    std::uint64_t max{0};
    double mean{0.0};
};

class HdrHistogram {
public:
    HdrHistogram(std::uint64_t lowest_discernible_value = 1,
                 std::uint64_t highest_trackable_value = 10'000'000,
                 int significant_digits = 3) noexcept;

    void record(std::uint64_t value, std::uint64_t count = 1) noexcept;
    void reset() noexcept;
    bool merge(const HdrHistogram& other) noexcept;

    [[nodiscard]] std::uint64_t value_at_percentile(double percentile) const noexcept;
    [[nodiscard]] std::uint64_t min() const noexcept { return total_count_ == 0 ? 0 : min_value_; }
    [[nodiscard]] std::uint64_t max() const noexcept { return total_count_ == 0 ? 0 : max_value_; }
    [[nodiscard]] double mean() const noexcept;
    [[nodiscard]] std::uint64_t total_count() const noexcept { return total_count_; }
    [[nodiscard]] LatencySummary summary() const noexcept;

    void print_summary(std::FILE* out, const char* label, const char* unit = "ns") const noexcept;

private:
    [[nodiscard]] std::size_t counts_index_for(std::uint64_t value) const noexcept;
    [[nodiscard]] std::uint64_t value_from_index(std::uint32_t bucket,
                                                 std::uint32_t sub_bucket) const noexcept;
    [[nodiscard]] std::uint64_t size_of_equivalent_range(std::uint64_t value) const noexcept;
    [[nodiscard]] std::uint64_t highest_equivalent_value(std::uint64_t value) const noexcept;
    [[nodiscard]] std::uint64_t median_equivalent_value(std::uint64_t value) const noexcept;

    std::uint64_t lowest_discernible_value_{1};
    std::uint64_t highest_trackable_value_{10'000'000};
    std::uint32_t unit_magnitude_{0};
    std::uint32_t sub_bucket_half_count_magnitude_{0};
    std::uint32_t sub_bucket_count_{0};
    std::uint32_t sub_bucket_half_count_{0};
    std::uint64_t sub_bucket_mask_{0};
    std::uint32_t bucket_count_{0};

    std::uint64_t total_count_{0};
    std::uint64_t min_value_{UINT64_MAX};
    std::uint64_t max_value_{0};
    std::vector<std::uint64_t> counts_;
};

}  // namespace hft::telemetry
