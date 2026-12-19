#pragma once

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "hft/common/types.hpp"

namespace hft::common {

enum class RiskStatus : std::uint8_t {
    kApproved = 0,
    kClamped = 1,
    kRejected = 2,
};

enum class RiskRejectReason : std::uint16_t {
    kNone = 0,
    kKillSwitchActive,
    kCircuitBreakerTripped,
    kInvalidQty,
    kInvalidPrice,
    kMissingMarketRef,
    kStaleMarketData,
    kPriceCollarBreach,
    kMaxOrderQty,
    kMaxOrderNotional,
    kMaxPositionBreach,
    kMaxGrossExposure,
    kRateLimitExceeded,
    kDailyLossBreach,
    kMaxDrawdownBreach,
};

struct alignas(32) RiskDecision {
    Qty approved_qty{};
    Price approved_price{};
    RiskRejectReason reason{RiskRejectReason::kNone};
    RiskStatus status{RiskStatus::kRejected};
    std::uint8_t reserved[13]{};

    [[nodiscard]] constexpr bool is_approved() const noexcept {
        return status == RiskStatus::kApproved || status == RiskStatus::kClamped;
    }
    [[nodiscard]] constexpr bool is_clamped() const noexcept {
        return status == RiskStatus::kClamped;
    }
    [[nodiscard]] constexpr bool is_rejected() const noexcept {
        return status == RiskStatus::kRejected;
    }
};

static_assert(sizeof(RiskDecision) == 32 && alignof(RiskDecision) == 32);
static_assert(std::is_trivially_copyable_v<RiskDecision>);

struct alignas(64) PortfolioState {
    double avg_entry_price{0.0};
    double realized_pnl{0.0};
    double unrealized_pnl{0.0};
    double daily_pnl{0.0};
    double peak_equity{0.0};
    double drawdown{0.0};
    double last_mark_price{0.0};
    std::int64_t net_position{0};
};

static_assert(sizeof(PortfolioState) == 64 && alignof(PortfolioState) == 64);
static_assert(std::is_trivially_copyable_v<PortfolioState>);

[[nodiscard]] constexpr std::string_view to_string(RiskStatus status) noexcept {
    switch (status) {
        case RiskStatus::kApproved: return "Approved";
        case RiskStatus::kClamped:  return "Clamped";
        case RiskStatus::kRejected: return "Rejected";
    }
    return "Unknown";
}

[[nodiscard]] constexpr std::string_view to_string(RiskRejectReason reason) noexcept {
    switch (reason) {
        case RiskRejectReason::kNone:                 return "None";
        case RiskRejectReason::kKillSwitchActive:     return "KillSwitchActive";
        case RiskRejectReason::kCircuitBreakerTripped: return "CircuitBreakerTripped";
        case RiskRejectReason::kInvalidQty:           return "InvalidQty";
        case RiskRejectReason::kInvalidPrice:         return "InvalidPrice";
        case RiskRejectReason::kMissingMarketRef:     return "MissingMarketRef";
        case RiskRejectReason::kStaleMarketData:      return "StaleMarketData";
        case RiskRejectReason::kPriceCollarBreach:    return "PriceCollarBreach";
        case RiskRejectReason::kMaxOrderQty:          return "MaxOrderQty";
        case RiskRejectReason::kMaxOrderNotional:     return "MaxOrderNotional";
        case RiskRejectReason::kMaxPositionBreach:    return "MaxPositionBreach";
        case RiskRejectReason::kMaxGrossExposure:     return "MaxGrossExposure";
        case RiskRejectReason::kRateLimitExceeded:    return "RateLimitExceeded";
        case RiskRejectReason::kDailyLossBreach:      return "DailyLossBreach";
        case RiskRejectReason::kMaxDrawdownBreach:    return "MaxDrawdownBreach";
    }
    return "Unknown";
}

}  // namespace hft::common
