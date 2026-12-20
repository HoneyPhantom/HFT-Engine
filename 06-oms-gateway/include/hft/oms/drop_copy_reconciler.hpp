#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "hft/common/order_pool.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/protocol.hpp"

namespace hft::oms {

enum class DiscrepancyType : std::uint8_t {
    kFieldMismatch = 1,
    kMissingDropCopy = 2,
    kMissingPrimary = 3,
    kDuplicatePrimary = 4,
    kDuplicateDropCopy = 5,
};

[[nodiscard]] constexpr std::string_view to_string(DiscrepancyType t) noexcept {
    switch (t) {
        case DiscrepancyType::kFieldMismatch:     return "FieldMismatch";
        case DiscrepancyType::kMissingDropCopy:   return "MissingDropCopy";
        case DiscrepancyType::kMissingPrimary:    return "MissingPrimary";
        case DiscrepancyType::kDuplicatePrimary:  return "DuplicatePrimary";
        case DiscrepancyType::kDuplicateDropCopy: return "DuplicateDropCopy";
    }
    return "Unknown";
}

struct alignas(32) Discrepancy {
    std::uint64_t exec_id{0};
    common::OrderId cl_order_id{0};
    common::OrderId exch_order_id{0};
    DiscrepancyType type{DiscrepancyType::kFieldMismatch};
    std::uint8_t reserved[7]{};
};

static_assert(sizeof(Discrepancy) == 32 && alignof(Discrepancy) == 32);

struct DiscrepancySink {
    void* ctx{nullptr};
    void (*on_discrepancy)(void* ctx, const Discrepancy& d) noexcept{nullptr};
};

class DropCopyReconciler {
public:
    static constexpr std::size_t kDefaultCapacity = 65536;

    explicit DropCopyReconciler(std::size_t capacity = kDefaultCapacity) noexcept;

    void reset() noexcept;

    bool on_primary_exec(const common::ExecReport& rep,
                         common::TimestampNs local_ts_ns,
                         DiscrepancySink* sink = nullptr) noexcept;

    bool on_drop_copy_exec(const common::ExecReport& rep,
                           common::TimestampNs local_ts_ns,
                           DiscrepancySink* sink = nullptr) noexcept;

    std::size_t audit_timeouts(common::TimestampNs now_ns,
                               std::uint64_t max_skew_ns,
                               DiscrepancySink* sink = nullptr) noexcept;

    [[nodiscard]] std::uint64_t matched_count() const noexcept { return matched_count_; }
    [[nodiscard]] std::uint64_t mismatch_count() const noexcept { return mismatch_count_; }
    [[nodiscard]] std::uint64_t missing_drop_copy_count() const noexcept {
        return missing_drop_copy_count_;
    }
    [[nodiscard]] std::uint64_t missing_primary_count() const noexcept {
        return missing_primary_count_;
    }
    [[nodiscard]] std::uint64_t total_discrepancies() const noexcept {
        return mismatch_count_ + missing_drop_copy_count_ + missing_primary_count_ +
               duplicate_count_;
    }
    [[nodiscard]] std::size_t unreconciled_count() const noexcept { return pool_.active_count(); }

private:
    struct ExecIdHasher {
        [[nodiscard]] HFT_FORCEINLINE std::size_t operator()(std::uint64_t id) const noexcept {
            std::uint64_t x = id;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
            return static_cast<std::size_t>(x ^ (x >> 31));
        }
    };

    struct alignas(64) PendingSlot {
        common::ExecReport report{};
        common::TimestampNs first_seen_ns{0};
        std::uint32_t prev_idx{common::kNullIdx};
        std::uint32_t next_idx{common::kNullIdx};
        bool seen_primary{false};
        bool seen_drop_copy{false};
    };

    static bool reports_match(const common::ExecReport& a,
                              const common::ExecReport& b) noexcept;
    void link_slot(std::uint32_t idx) noexcept;
    void unlink_and_free(std::uint64_t exec_id, std::uint32_t idx) noexcept;
    void emit_discrepancy(DiscrepancySink* sink,
                          const common::ExecReport& rep,
                          DiscrepancyType type) noexcept;

    common::OrderPool<PendingSlot> pool_;
    common::FlatIndexMap<std::uint64_t, ExecIdHasher> map_;
    std::uint32_t pending_head_{common::kNullIdx};
    std::uint32_t pending_tail_{common::kNullIdx};
    std::uint64_t matched_count_{0};
    std::uint64_t mismatch_count_{0};
    std::uint64_t missing_drop_copy_count_{0};
    std::uint64_t missing_primary_count_{0};
    std::uint64_t duplicate_count_{0};
};

}  // namespace hft::oms
