#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "hft/common/protocol.hpp"
#include "hft/feed/zero_copy_decoder.hpp"

namespace hft::feed {

class PcapWriter {
public:
    PcapWriter() noexcept = default;
    ~PcapWriter();

    PcapWriter(const PcapWriter&) = delete;
    PcapWriter& operator=(const PcapWriter&) = delete;

    [[nodiscard]] bool open(const char* path, bool wrap_eth_ip_udp = true) noexcept;
    void close() noexcept;

    bool write_packet(const common::MdMessage& msg, std::uint64_t ts_ns = 0) noexcept;

private:
    std::FILE* fp_{nullptr};
    bool wrap_eth_ip_udp_{true};
};

class PcapReader {
public:
    PcapReader() noexcept = default;
    ~PcapReader();

    PcapReader(const PcapReader&) = delete;
    PcapReader& operator=(const PcapReader&) = delete;

    [[nodiscard]] bool open(const char* path) noexcept;
    void close() noexcept;

    [[nodiscard]] bool next(common::MdMessage& out, std::uint64_t* capture_ts_ns = nullptr) noexcept;

    template <typename Callback>
    std::size_t replay_all(Callback&& on_msg) noexcept {
        std::size_t count = 0;
        common::MdMessage msg;
        std::uint64_t ts = 0;
        while (next(msg, &ts)) {
            on_msg(msg, ts);
            ++count;
        }
        return count;
    }

private:
    std::FILE* fp_{nullptr};
    std::uint32_t linktype_{0};
    bool ns_resolution_{false};
    std::vector<std::uint8_t> scratch_;
};

}  // namespace hft::feed
