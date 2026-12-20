#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hft::oms {

class TcpClient {
public:
    static constexpr std::size_t kRxCapacity = 64 * 1024;
    static constexpr std::size_t kTxCapacity = 256 * 1024;

    TcpClient() noexcept = default;
    ~TcpClient();

    TcpClient(const TcpClient&) = delete;
    TcpClient& operator=(const TcpClient&) = delete;

    [[nodiscard]] bool connect(const std::string& host, std::uint16_t port,
                               int timeout_ms = 1000) noexcept;
    void disconnect() noexcept;

    [[nodiscard]] bool queue_send(const void* data, std::size_t len) noexcept;

    template <typename Callback>
    std::size_t poll_frames(int timeout_ms, std::size_t frame_size, Callback&& on_frame) noexcept {
        if (!poll_io_raw(timeout_ms)) {
            return 0;
        }
        std::size_t frames = 0;
        std::size_t consumed = 0;
        while (rx_len_ - consumed >= frame_size) {
            on_frame(rx_buf_.data() + consumed, frame_size);
            consumed += frame_size;
            ++frames;
        }
        consume_rx(consumed);
        return frames;
    }

    [[nodiscard]] bool is_connected() const noexcept { return fd_ >= 0; }
    [[nodiscard]] std::size_t tx_pending_bytes() const noexcept {
        return tx_buf_.size() - tx_offset_;
    }
    [[nodiscard]] std::uint64_t reconnect_count() const noexcept { return reconnect_count_; }

private:
    bool poll_io_raw(int timeout_ms) noexcept;
    void consume_rx(std::size_t bytes) noexcept;
    bool flush_tx() noexcept;

    std::vector<std::uint8_t> rx_buf_;
    std::vector<std::uint8_t> tx_buf_;
    std::size_t rx_len_{0};
    std::size_t tx_offset_{0};
    std::uint64_t reconnect_count_{0};
    std::uint16_t last_port_{0};
    int fd_{-1};
};

}  // namespace hft::oms
