#pragma once

#include <cstdint>
#include <cstring>
#include <span>

#include "hft/common/platform.hpp"
#include "hft/common/protocol.hpp"

namespace hft::feed {

enum class DecodeStatus : std::uint8_t {
    kOk = 0,
    kTruncated,
    kBadMagic,
    kInvalidMsgType,
    kInvalidSide,
    kInvalidSymbol,
};

struct ZeroCopyDecoder {
    [[nodiscard]] static HFT_FORCEINLINE DecodeStatus validate(
        const common::MdMessage& msg) noexcept {
        if (msg.magic != common::kMdMagic) [[unlikely]] {
            return DecodeStatus::kBadMagic;
        }
        const auto type_val = static_cast<std::uint8_t>(msg.msg_type);
        if (type_val < static_cast<std::uint8_t>(common::MdMsgType::kAddOrder) ||
            type_val > static_cast<std::uint8_t>(common::MdMsgType::kHeartbeat)) [[unlikely]] {
            return DecodeStatus::kInvalidMsgType;
        }
        if (msg.side != common::Side::kBuy && msg.side != common::Side::kSell) [[unlikely]] {
            return DecodeStatus::kInvalidSide;
        }
        if (msg.symbol_id == 0 && msg.msg_type != common::MdMsgType::kHeartbeat &&
            msg.msg_type != common::MdMsgType::kBookClear) [[unlikely]] {
            return DecodeStatus::kInvalidSymbol;
        }
        return DecodeStatus::kOk;
    }

    [[nodiscard]] static HFT_FORCEINLINE DecodeStatus decode(
        std::span<const std::uint8_t> bytes, common::MdMessage& out) noexcept {
        if (bytes.size() < sizeof(common::MdMessage)) [[unlikely]] {
            return DecodeStatus::kTruncated;
        }
        std::memcpy(&out, bytes.data(), sizeof(common::MdMessage));
        return validate(out);
    }

    template <typename Callback>
    static std::size_t decode_batch(std::span<const std::uint8_t> datagram,
                                    Callback&& on_msg,
                                    std::uint64_t* bad_frames = nullptr) noexcept {
        std::size_t decoded = 0;
        std::size_t offset = 0;
        while (datagram.size() - offset >= sizeof(common::MdMessage)) {
            common::MdMessage msg;
            if (decode(datagram.subspan(offset, sizeof(common::MdMessage)), msg) ==
                DecodeStatus::kOk) [[likely]] {
                on_msg(msg);
                ++decoded;
            } else if (bad_frames != nullptr) {
                ++(*bad_frames);
            }
            offset += sizeof(common::MdMessage);
        }
        if (offset < datagram.size() && bad_frames != nullptr) {
            ++(*bad_frames);
        }
        return decoded;
    }
};

}  // namespace hft::feed
