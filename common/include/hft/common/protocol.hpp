#pragma once

#include <cstdint>
#include <type_traits>

#include "hft/common/types.hpp"

namespace hft::common {

inline constexpr std::uint32_t kMdMagic = 0x4846544DU;     // "HFTM"
inline constexpr std::uint32_t kOrderMagic = 0x4846544FU;  // "HFTO"
inline constexpr std::uint32_t kExecMagic = 0x48465445U;   // "HFTE"

enum class MdMsgType : std::uint8_t {
    kAddOrder = 1,
    kModifyOrder = 2,
    kCancelOrder = 3,
    kTrade = 4,
    kBookClear = 5,
    kHeartbeat = 6,
};

enum class OrderType : std::uint8_t {
    kLimit = 0,
    kMarket = 1,
};

enum class TimeInForce : std::uint8_t {
    kDay = 0,
    kIoc = 1,
    kFok = 2,
};

enum class ClientMsgType : std::uint8_t {
    kNewOrder = 1,
    kCancelOrder = 2,
    kReplaceOrder = 3,
    kHeartbeat = 4,
};

enum class ExecType : std::uint8_t {
    kAck = 1,
    kPartialFill = 2,
    kFill = 3,
    kCanceled = 4,
    kReplaced = 5,
    kRejected = 6,
};

enum class RejectReason : std::uint8_t {
    kNone = 0,
    kInvalidQty = 1,
    kInvalidPrice = 2,
    kUnknownSymbol = 3,
    kDuplicateOrderId = 4,
    kUnknownOrder = 5,
    kPriceOutOfRange = 6,
    kFokCannotFill = 7,
    kPoolExhausted = 8,
    kMarketEmpty = 9,
};

#pragma pack(push, 1)

struct alignas(64) MdMessage {
    std::uint32_t magic{kMdMagic};
    std::uint32_t symbol_id{0};
    SeqNum seq_num{0};
    TimestampNs timestamp_ns{0};
    OrderId order_id{0};
    OrderId aux_id{0};
    std::int64_t price_ticks{0};
    std::int64_t qty{0};
    MdMsgType msg_type{MdMsgType::kHeartbeat};
    Side side{Side::kBuy};
    std::uint8_t flags{0};
    std::uint8_t reserved[5]{};
};

struct alignas(8) ClientOrderMsg {
    std::uint32_t magic{kOrderMagic};
    SymbolId symbol_id{0};
    std::uint32_t client_id{0};
    ClientMsgType msg_type{ClientMsgType::kNewOrder};
    Side side{Side::kBuy};
    OrderType order_type{OrderType::kLimit};
    TimeInForce tif{TimeInForce::kDay};
    OrderId cl_order_id{0};
    OrderId orig_cl_order_id{0};
    std::int64_t price_ticks{0};
    std::int64_t qty{0};
    TimestampNs client_ts_ns{0};
};

struct alignas(8) ExecReport {
    std::uint32_t magic{kExecMagic};
    SymbolId symbol_id{0};
    std::uint32_t client_id{0};
    ExecType exec_type{ExecType::kRejected};
    RejectReason reject_reason{RejectReason::kNone};
    Side side{Side::kBuy};
    std::uint8_t is_drop_copy{0};
    SeqNum seq_num{0};
    std::uint64_t exec_id{0};
    OrderId cl_order_id{0};
    OrderId exch_order_id{0};
    std::int64_t last_price_ticks{0};
    std::int64_t last_qty{0};
    std::int64_t leaves_qty{0};
    TimestampNs transact_ts_ns{0};
};

#pragma pack(pop)

static_assert(sizeof(MdMessage) == 64 && alignof(MdMessage) == 64);
static_assert(sizeof(ClientOrderMsg) == 56 && alignof(ClientOrderMsg) == 8);
static_assert(sizeof(ExecReport) == 80 && alignof(ExecReport) == 8);
static_assert(std::is_trivially_copyable_v<MdMessage>);
static_assert(std::is_trivially_copyable_v<ClientOrderMsg>);
static_assert(std::is_trivially_copyable_v<ExecReport>);

}  // namespace hft::common
