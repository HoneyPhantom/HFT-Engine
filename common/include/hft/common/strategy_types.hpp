#pragma once

#include <cstdint>
#include <type_traits>

#include "hft/common/protocol.hpp"
#include "hft/common/types.hpp"

namespace hft::common {

struct alignas(64) OrderIntent {
    TimestampNs signal_ts_ns{0};
    SeqNum source_seq{0};
    Price price{};
    Qty qty{};
    double signal_score{0.0};
    SymbolId symbol_id{0};
    std::uint32_t strategy_id{1};
    Side side{Side::kBuy};
    OrderType order_type{OrderType::kLimit};
    TimeInForce tif{TimeInForce::kIoc};
    bool valid{false};
    std::uint8_t reserved[12]{};
};

static_assert(sizeof(OrderIntent) == 64 && alignof(OrderIntent) == 64);
static_assert(std::is_trivially_copyable_v<OrderIntent>);

}  // namespace hft::common
