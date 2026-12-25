#include "hft/telemetry/hdr_histogram.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "hft/common/platform.hpp"

namespace hft::telemetry {

namespace {

constexpr std::uint32_t compute_sub_bucket_half_count_mag(int significant_digits) noexcept {
    const int clamped_digits = std::clamp(significant_digits, 1, 5);
    std::uint64_t largest_single_unit_res = 2;
    for (int i = 0; i < clamped_digits; ++i) {
        largest_single_unit_res *= 10;
    }
    const auto sub_bucket_mag = static_cast<std::uint32_t>(
        std::bit_width(largest_single_unit_res - 1));
    return sub_bucket_mag > 0 ? (sub_bucket_mag - 1) : 0;
}

constexpr std::uint32_t compute_bucket_count(std::uint32_t sub_bucket_count,
                                             std::uint32_t unit_magnitude,
                                             std::uint64_t highest_trackable_value) noexcept {
    std::uint64_t smallest_untrackable =
        static_cast<std::uint64_t>(sub_bucket_count) << unit_magnitude;
    std::uint32_t buckets = 1;
    while (smallest_untrackable <= highest_trackable_value) {
        if (smallest_untrackable > (UINT64_MAX >> 1)) {
            ++buckets;
            break;
        }
        smallest_untrackable <<= 1;
        ++buckets;
    }
    return buckets;
}

}  // namespace

HdrHistogram::HdrHistogram(std::uint64_t lowest_discernible_value,
                           std::uint64_t highest_trackable_value,
                           int significant_digits) noexcept
    : lowest_discernible_value_(std::max<std::uint64_t>(1, lowest_discernible_value)),
      highest_trackable_value_(
          std::max<std::uint64_t>(highest_trackable_value, lowest_discernible_value_ * 2)),
      unit_magnitude_(static_cast<std::uint32_t>(std::bit_width(lowest_discernible_value_) - 1)),
      sub_bucket_half_count_magnitude_(compute_sub_bucket_half_count_mag(significant_digits)),
      sub_bucket_count_(1U << (sub_bucket_half_count_magnitude_ + 1)),
      sub_bucket_half_count_(sub_bucket_count_ >> 1),
      sub_bucket_mask_((static_cast<std::uint64_t>(sub_bucket_count_) - 1ULL) << unit_magnitude_),
      bucket_count_(compute_bucket_count(sub_bucket_count_, unit_magnitude_,
                                         highest_trackable_value_)),
      counts_(static_cast<std::size_t>(bucket_count_ + 1) * sub_bucket_half_count_, 0) {
    for (std::size_t i = 0; i < counts_.size(); i += 512) {
        volatile std::uint64_t* p = &counts_[i];
        *p = 0;
    }
}

std::size_t HdrHistogram::counts_index_for(std::uint64_t value) const noexcept {
    HFT_INVARIANT(value <= highest_trackable_value_);
    const std::uint32_t pow2_ceiling =
        static_cast<std::uint32_t>(std::bit_width(value | sub_bucket_mask_));
    const std::uint32_t bucket =
        pow2_ceiling - unit_magnitude_ - (sub_bucket_half_count_magnitude_ + 1);
    const std::uint32_t sub_bucket =
        static_cast<std::uint32_t>(value >> (bucket + unit_magnitude_));
    const std::size_t bucket_base =
        static_cast<std::size_t>(bucket + 1) << sub_bucket_half_count_magnitude_;
    return bucket_base + sub_bucket - sub_bucket_half_count_;
}

std::uint64_t HdrHistogram::value_from_index(std::uint32_t bucket,
                                             std::uint32_t sub_bucket) const noexcept {
    return static_cast<std::uint64_t>(sub_bucket) << (bucket + unit_magnitude_);
}

std::uint64_t HdrHistogram::size_of_equivalent_range(std::uint64_t value) const noexcept {
    const std::uint32_t pow2_ceiling =
        static_cast<std::uint32_t>(std::bit_width(value | sub_bucket_mask_));
    const std::uint32_t bucket =
        pow2_ceiling - unit_magnitude_ - (sub_bucket_half_count_magnitude_ + 1);
    return 1ULL << (bucket + unit_magnitude_);
}

std::uint64_t HdrHistogram::highest_equivalent_value(std::uint64_t value) const noexcept {
    const std::uint64_t step = size_of_equivalent_range(value);
    const std::uint64_t lowest = value & ~(step - 1ULL);
    return lowest + (step - 1ULL);
}

std::uint64_t HdrHistogram::median_equivalent_value(std::uint64_t value) const noexcept {
    const std::uint64_t step = size_of_equivalent_range(value);
    const std::uint64_t lowest = value & ~(step - 1ULL);
    return lowest + (step >> 1);
}

void HdrHistogram::record(std::uint64_t value, std::uint64_t count) noexcept {
    if (count == 0) {
        return;
    }
    const std::uint64_t clamped = std::min(value, highest_trackable_value_);
    const std::size_t idx = counts_index_for(clamped);
    counts_[idx] += count;
    total_count_ += count;
    if (clamped < min_value_) {
        min_value_ = clamped;
    }
    if (clamped > max_value_) {
        max_value_ = clamped;
    }
}

void HdrHistogram::reset() noexcept {
    std::fill(counts_.begin(), counts_.end(), 0);
    total_count_ = 0;
    min_value_ = UINT64_MAX;
    max_value_ = 0;
}

bool HdrHistogram::merge(const HdrHistogram& other) noexcept {
    if (counts_.size() != other.counts_.size() ||
        unit_magnitude_ != other.unit_magnitude_ ||
        sub_bucket_half_count_magnitude_ != other.sub_bucket_half_count_magnitude_) {
        return false;
    }
    for (std::size_t i = 0; i < counts_.size(); ++i) {
        counts_[i] += other.counts_[i];
    }
    total_count_ += other.total_count_;
    if (other.total_count_ > 0) {
        min_value_ = std::min(min_value_, other.min_value_);
        max_value_ = std::max(max_value_, other.max_value_);
    }
    return true;
}

std::uint64_t HdrHistogram::value_at_percentile(double percentile) const noexcept {
    if (total_count_ == 0) {
        return 0;
    }
    const double clamped_pct = std::clamp(percentile, 0.0, 100.0);
    auto count_at_pct = static_cast<std::uint64_t>(
        std::ceil((clamped_pct / 100.0) * static_cast<double>(total_count_)));
    if (count_at_pct == 0) {
        count_at_pct = 1;
    }

    std::uint64_t running = 0;
    for (std::uint32_t bucket = 0; bucket < bucket_count_; ++bucket) {
        const std::uint32_t sub_start = (bucket == 0) ? 0 : sub_bucket_half_count_;
        const std::size_t bucket_base =
            static_cast<std::size_t>(bucket + 1) << sub_bucket_half_count_magnitude_;
        for (std::uint32_t sub = sub_start; sub < sub_bucket_count_; ++sub) {
            const std::size_t idx = bucket_base + sub - sub_bucket_half_count_;
            const std::uint64_t c = counts_[idx];
            if (c == 0) {
                continue;
            }
            running += c;
            if (running >= count_at_pct) {
                const std::uint64_t val = value_from_index(bucket, sub);
                const std::uint64_t eq = (clamped_pct == 0.0) ? val : highest_equivalent_value(val);
                return std::clamp(eq, min_value_, max_value_);
            }
        }
    }
    return max_value_;
}

double HdrHistogram::mean() const noexcept {
    if (total_count_ == 0) {
        return 0.0;
    }
    long double weighted_sum = 0.0L;
    for (std::uint32_t bucket = 0; bucket < bucket_count_; ++bucket) {
        const std::uint32_t sub_start = (bucket == 0) ? 0 : sub_bucket_half_count_;
        const std::size_t bucket_base =
            static_cast<std::size_t>(bucket + 1) << sub_bucket_half_count_magnitude_;
        for (std::uint32_t sub = sub_start; sub < sub_bucket_count_; ++sub) {
            const std::size_t idx = bucket_base + sub - sub_bucket_half_count_;
            const std::uint64_t c = counts_[idx];
            if (c != 0) {
                const std::uint64_t mid = median_equivalent_value(value_from_index(bucket, sub));
                weighted_sum += static_cast<long double>(mid) * static_cast<long double>(c);
            }
        }
    }
    return static_cast<double>(weighted_sum / static_cast<long double>(total_count_));
}

LatencySummary HdrHistogram::summary() const noexcept {
    return LatencySummary{
        .count = total_count_,
        .min = min(),
        .p50 = value_at_percentile(50.0),
        .p90 = value_at_percentile(90.0),
        .p99 = value_at_percentile(99.0),
        .p99_9 = value_at_percentile(99.9),
        .p99_99 = value_at_percentile(99.99),
        .p99_999 = value_at_percentile(99.999),
        .max = max(),
        .mean = mean(),
    };
}

void HdrHistogram::print_summary(std::FILE* out, const char* label,
                                 const char* unit) const noexcept {
    const LatencySummary s = summary();
    std::fprintf(out,
                 "[%s] n=%llu | min=%llu %s | mean=%.2f %s | p50=%llu | p90=%llu | "
                 "p99=%llu | p99.9=%llu | p99.99=%llu | p99.999=%llu | max=%llu %s\n",
                 label,
                 static_cast<unsigned long long>(s.count),
                 static_cast<unsigned long long>(s.min), unit,
                 s.mean, unit,
                 static_cast<unsigned long long>(s.p50),
                 static_cast<unsigned long long>(s.p90),
                 static_cast<unsigned long long>(s.p99),
                 static_cast<unsigned long long>(s.p99_9),
                 static_cast<unsigned long long>(s.p99_99),
                 static_cast<unsigned long long>(s.p99_999),
                 static_cast<unsigned long long>(s.max), unit);
}

}  // namespace hft::telemetry
