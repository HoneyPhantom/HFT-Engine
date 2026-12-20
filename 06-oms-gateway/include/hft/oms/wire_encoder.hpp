#pragma once

#include <cstdint>
#include <cstring>
#include <span>

#include "hft/common/platform.hpp"
#include "hft/common/protocol.hpp"
#include "hft/common/strategy_types.hpp"

namespace hft::oms {

struct WireEncoder {
    static HFT_FORCEINLINE void encode_new_order(const common::OrderIntent& intent,
                                                 std::uint32_t client_id,
                                                 common::OrderId cl_order_id,
                                                 common::TimestampNs client_ts_ns,
                                                 common::ClientOrderMsg& out) noexcept {
        out.magic = common::kOrderMagic;
        out.symbol_id = intent.symbol_id;
        out.client_id = client_id;
        out.msg_type = common::ClientMsgType::kNewOrder;
        out.side = intent.side;
        out.order_type = intent.order_type;
        out.tif = intent.tif;
        out.cl_order_id = cl_order_id;
        out.orig_cl_order_id = 0;
        out.price_ticks = intent.price.raw;
        out.qty = intent.qty.raw;
        out.client_ts_ns = client_ts_ns;
    }

    static HFT_FORCEINLINE void encode_cancel(std::uint32_t client_id,
                                              common::SymbolId symbol_id,
                                              common::OrderId cl_order_id,
                                              common::OrderId orig_cl_order_id,
                                              common::TimestampNs client_ts_ns,
                                              common::ClientOrderMsg& out) noexcept {
        out.magic = common::kOrderMagic;
        out.symbol_id = symbol_id;
        out.client_id = client_id;
        out.msg_type = common::ClientMsgType::kCancelOrder;
        out.side = common::Side::kBuy;
        out.order_type = common::OrderType::kLimit;
        out.tif = common::TimeInForce::kDay;
        out.cl_order_id = cl_order_id;
        out.orig_cl_order_id = orig_cl_order_id;
        out.price_ticks = 0;
        out.qty = 0;
        out.client_ts_ns = client_ts_ns;
    }

    static HFT_FORCEINLINE void encode_replace(std::uint32_t client_id,
                                               common::SymbolId symbol_id,
                                               common::OrderId cl_order_id,
                                               common::OrderId orig_cl_order_id,
                                               common::Price new_price,
                                               common::Qty new_qty,
                                               common::TimestampNs client_ts_ns,
                                               common::ClientOrderMsg& out) noexcept {
        out.magic = common::kOrderMagic;
        out.symbol_id = symbol_id;
        out.client_id = client_id;
        out.msg_type = common::ClientMsgType::kReplaceOrder;
        out.side = common::Side::kBuy;
        out.order_type = common::OrderType::kLimit;
        out.tif = common::TimeInForce::kDay;
        out.cl_order_id = cl_order_id;
        out.orig_cl_order_id = orig_cl_order_id;
        out.price_ticks = new_price.raw;
        out.qty = new_qty.raw;
        out.client_ts_ns = client_ts_ns;
    }

    [[nodiscard]] static HFT_FORCEINLINE bool serialize(const common::ClientOrderMsg& msg,
                                                        std::span<std::uint8_t> dst) noexcept {
        if (dst.size() < sizeof(common::ClientOrderMsg)) [[unlikely]] {
            return false;
        }
        std::memcpy(dst.data(), &msg, sizeof(common::ClientOrderMsg));
        return true;
    }

    [[nodiscard]] static HFT_FORCEINLINE bool deserialize_exec(std::span<const std::uint8_t> src,
                                                               common::ExecReport& out) noexcept {
        if (src.size() < sizeof(common::ExecReport)) [[unlikely]] {
            return false;
        }
        std::memcpy(&out, src.data(), sizeof(common::ExecReport));
        if (out.magic != common::kExecMagic) [[unlikely]] {
            return false;
        }
        const auto et = static_cast<std::uint8_t>(out.exec_type);
        if (et < static_cast<std::uint8_t>(common::ExecType::kAck) ||
            et > static_cast<std::uint8_t>(common::ExecType::kRejected)) [[unlikely]] {
            return false;
        }
        return true;
    }
};

}  // namespace hft::oms
