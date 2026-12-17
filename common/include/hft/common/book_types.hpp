#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "hft/common/types.hpp"

namespace hft::common {

struct alignas(16) BookLevel {
    std::int64_t price_ticks{0};
    std::int64_t qty{0};
};

static_assert(sizeof(BookLevel) == 16 && alignof(BookLevel) == 16);
static_assert(std::is_trivially_copyable_v<BookLevel>);

template <std::size_t Depth = 5>
struct alignas(64) BookSnapshot {
    static_assert(Depth >= 1 && Depth <= 16);

    std::array<BookLevel, Depth> bids{};
    std::array<BookLevel, Depth> asks{};
    TimestampNs exchange_ts_ns{0};
    TimestampNs local_ts_ns{0};
    SeqNum seq_num{0};
    std::int64_t last_trade_price_ticks{0};
    std::int64_t last_trade_qty{0};
    std::int64_t ofi{0};
    SymbolId symbol_id{0};
    std::uint8_t bid_depth{0};
    std::uint8_t ask_depth{0};
    bool valid{false};
    std::uint8_t reserved{0};

    [[nodiscard]] bool has_bbo() const noexcept {
        return valid && bid_depth > 0 && ask_depth > 0 &&
               asks[0].price_ticks >= bids[0].price_ticks;
    }

    [[nodiscard]] std::int64_t spread_ticks() const noexcept {
        return has_bbo() ? (asks[0].price_ticks - bids[0].price_ticks) : -1;
    }

    [[nodiscard]] double mid_price() const noexcept {
        if (!has_bbo()) {
            return 0.0;
        }
        return static_cast<double>(bids[0].price_ticks + asks[0].price_ticks) *
               (0.5 / static_cast<double>(kPriceScale));
    }

    [[nodiscard]] double micro_price() const noexcept {
        if (!has_bbo()) {
            return 0.0;
        }
        const std::int64_t bq = bids[0].qty;
        const std::int64_t aq = asks[0].qty;
        const std::int64_t denom = bq + aq;
        if (denom <= 0) {
            return mid_price();
        }
        const double num = static_cast<double>(bq) * static_cast<double>(asks[0].price_ticks) +
                           static_cast<double>(aq) * static_cast<double>(bids[0].price_ticks);
        return (num / static_cast<double>(denom)) / static_cast<double>(kPriceScale);
    }

    [[nodiscard]] double top_imbalance() const noexcept {
        if (!has_bbo()) {
            return 0.0;
        }
        const std::int64_t bq = bids[0].qty;
        const std::int64_t aq = asks[0].qty;
        const std::int64_t denom = bq + aq;
        if (denom <= 0) {
            return 0.0;
        }
        return static_cast<double>(bq - aq) / static_cast<double>(denom);
    }
};

static_assert(std::is_trivially_copyable_v<BookSnapshot<5>>);

}  // namespace hft::common
