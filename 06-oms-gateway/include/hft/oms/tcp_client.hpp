#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace hft::oms {

class TcpClient {
public:
    static constexpr std::size_t kRxCapacity = 64 * 1024;
    static constexpr std::size_t kTxCapacity = 256 * 1024;

    TcpClient() noexcept;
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
            on_frame(buffers_->rx.data() + consumed, frame_size);
            consumed += frame_size;
            ++frames;
        }
        consume_rx(consumed);
        return frames;
    }

    [[nodiscard]] bool is_connected() const noexcept { return fd_ >= 0; }

private:
    struct Buffers {
        std::array<std::uint8_t, kRxCapacity> rx{};
        std::array<std::uint8_t, kTxCapacity> tx{};
    };

    bool append_tx(const std::uint8_t* data, std::size_t len) noexcept;
    bool poll_io_raw(int timeout_ms) noexcept;
    void consume_rx(std::size_t bytes) noexcept;
    bool flush_tx() noexcept;

    std::unique_ptr<Buffers> buffers_;
    std::size_t rx_len_{0};
    std::size_t tx_len_{0};
    std::size_t tx_offset_{0};
    int fd_{-1};
};

}  // namespace hft::oms
