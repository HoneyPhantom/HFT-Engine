#pragma once

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "hft/common/protocol.hpp"
#include "hft/common/types.hpp"

namespace hft::common {

enum class OrderState : std::uint8_t {
    kPendingNew = 0,
    kOpen,
    kPartiallyFilled,
    kPendingCancel,
    kPendingReplace,
    kFilled,
    kCanceled,
    kRejected,
};

[[nodiscard]] constexpr bool is_terminal_order_state(OrderState s) noexcept {
    return s == OrderState::kFilled || s == OrderState::kCanceled ||
           s == OrderState::kRejected;
}

[[nodiscard]] constexpr std::string_view to_string(OrderState s) noexcept {
    switch (s) {
        case OrderState::kPendingNew:      return "PendingNew";
        case OrderState::kOpen:            return "Open";
        case OrderState::kPartiallyFilled: return "PartiallyFilled";
        case OrderState::kPendingCancel:   return "PendingCancel";
        case OrderState::kPendingReplace:  return "PendingReplace";
        case OrderState::kFilled:          return "Filled";
        case OrderState::kCanceled:        return "Canceled";
        case OrderState::kRejected:        return "Rejected";
    }
    return "Unknown";
}

struct alignas(64) OrderRecord {
    OrderId cl_order_id{0};
    OrderId orig_cl_order_id{0};
    OrderId exch_order_id{0};
    Price price{};
    Qty orig_qty{};
    Qty filled_qty{};
    Qty leaves_qty{};
    SymbolId symbol_id{0};
    Side side{Side::kBuy};
    OrderType order_type{OrderType::kLimit};
    TimeInForce tif{TimeInForce::kDay};
    OrderState state{OrderState::kPendingNew};
};

static_assert(sizeof(OrderRecord) == 64 && alignof(OrderRecord) == 64);
static_assert(std::is_trivially_copyable_v<OrderRecord>);

struct alignas(32) OpenExposure {
    std::int64_t open_buy_qty{0};
    std::int64_t open_sell_qty{0};
    std::uint64_t active_order_count{0};
    SymbolId symbol_id{0};
    std::uint8_t reserved[4]{};
};

static_assert(sizeof(OpenExposure) == 32 && alignof(OpenExposure) == 32);
static_assert(std::is_trivially_copyable_v<OpenExposure>);

}  // namespace hft::common
