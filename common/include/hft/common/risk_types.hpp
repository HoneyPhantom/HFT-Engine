#pragma once

#include <cstdint>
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

}  // namespace hft::common
