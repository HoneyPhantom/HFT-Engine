#pragma once

#include <compare>
#include <cstdint>
#include <type_traits>

namespace hft::common {

enum class Status : std::uint8_t {
    kOk = 0,
    kFull,
    kEmpty,
    kInvalidArg,
    kNotReady,
    kBusy,
    kDisconnected,
    kRiskRejected,
    kHalted,
};

enum class Side : std::uint8_t {
    kBuy = 0,
    kSell = 1,
};

using OrderId = std::uint64_t;
using SymbolId = std::uint32_t;
using SeqNum = std::uint64_t;
using TimestampNs = std::uint64_t;

inline constexpr std::int64_t kPriceScale = 10'000;

struct Price {
    std::int64_t raw{0};

    constexpr Price() noexcept = default;
    constexpr explicit Price(std::int64_t raw_ticks) noexcept : raw(raw_ticks) {}

    [[nodiscard]] static constexpr Price from_ticks(std::int64_t ticks) noexcept {
        return Price{ticks};
    }

    [[nodiscard]] static constexpr Price from_double(double val) noexcept {
        return Price{static_cast<std::int64_t>(
            val >= 0.0 ? (val * static_cast<double>(kPriceScale) + 0.5)
                       : (val * static_cast<double>(kPriceScale) - 0.5))};
    }

    [[nodiscard]] constexpr double to_double() const noexcept {
        return static_cast<double>(raw) / static_cast<double>(kPriceScale);
    }

    [[nodiscard]] constexpr Price operator+(Price rhs) const noexcept { return Price{raw + rhs.raw}; }
    [[nodiscard]] constexpr Price operator-(Price rhs) const noexcept { return Price{raw - rhs.raw}; }
    [[nodiscard]] constexpr bool operator==(const Price& rhs) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const Price& rhs) const noexcept = default;
};

struct Qty {
    std::int64_t raw{0};

    constexpr Qty() noexcept = default;
    constexpr explicit Qty(std::int64_t amount) noexcept : raw(amount) {}

    [[nodiscard]] constexpr Qty operator+(Qty rhs) const noexcept { return Qty{raw + rhs.raw}; }
    [[nodiscard]] constexpr Qty operator-(Qty rhs) const noexcept { return Qty{raw - rhs.raw}; }
    constexpr Qty& operator+=(Qty rhs) noexcept { raw += rhs.raw; return *this; }
    constexpr Qty& operator-=(Qty rhs) noexcept { raw -= rhs.raw; return *this; }
    [[nodiscard]] constexpr bool operator==(const Qty& rhs) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const Qty& rhs) const noexcept = default;
};

static_assert(std::is_trivially_copyable_v<Price>);
static_assert(std::is_trivially_copyable_v<Qty>);
static_assert(sizeof(Price) == 8 && alignof(Price) == 8);
static_assert(sizeof(Qty) == 8 && alignof(Qty) == 8);

}  // namespace hft::common
