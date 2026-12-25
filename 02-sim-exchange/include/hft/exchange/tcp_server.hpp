#pragma once

#include <cstddef>
#include <cstdint>
#include <poll.h>
#include <vector>

namespace hft::exchange {

class BinaryTcpServer {
public:
    static constexpr std::size_t kRxCapacity = 64 * 1024;
    static constexpr std::size_t kTxCapacity = 256 * 1024;

    struct MessageHandler {
        void* ctx{nullptr};
        void (*on_message)(void* ctx, int conn_fd, const std::uint8_t* data, std::size_t len) noexcept{nullptr};
        void (*on_disconnect)(void* ctx, int conn_fd) noexcept{nullptr};
    };

    BinaryTcpServer() noexcept = default;
    ~BinaryTcpServer();

    BinaryTcpServer(const BinaryTcpServer&) = delete;
    BinaryTcpServer& operator=(const BinaryTcpServer&) = delete;

    [[nodiscard]] bool listen(const char* bind_ip, std::uint16_t port) noexcept;
    void close() noexcept;

    void poll_io(int timeout_ms, std::size_t frame_size, MessageHandler& handler) noexcept;
    void poll_output_only(MessageHandler& handler) noexcept;
    bool queue_send(int conn_fd, const void* data, std::size_t len) noexcept;
    void broadcast(const void* data, std::size_t len) noexcept;

    [[nodiscard]] std::uint16_t bound_port() const noexcept { return bound_port_; }

private:
    struct Connection {
        int fd{-1};
        std::vector<std::uint8_t> rx_buf;
        std::size_t rx_len{0};
        std::vector<std::uint8_t> tx_buf;
        std::size_t tx_offset{0};
    };

    void accept_pending() noexcept;
    bool flush_tx(Connection& conn) noexcept;
    void close_connection(std::size_t idx, MessageHandler& handler) noexcept;

    int listen_fd_{-1};
    std::uint16_t bound_port_{0};
    std::vector<Connection> conns_;
    std::vector<pollfd> pfds_;
};

}  // namespace hft::exchange
