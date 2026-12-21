#include "hft/oms/tcp_client.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hft::oms {

namespace {

ssize_t send_no_sigpipe(int fd, const void* buf, std::size_t len) noexcept {
#ifdef MSG_NOSIGNAL
    return ::send(fd, buf, len, MSG_NOSIGNAL);
#else
    return ::send(fd, buf, len, 0);
#endif
}

}  // namespace

TcpClient::~TcpClient() {
    disconnect();
}

bool TcpClient::connect(const std::string& host, std::uint16_t port, int timeout_ms) noexcept {
    const bool was_connected_before = (last_port_ != 0);
    disconnect();

    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }

    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    int one = 1;
    (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return false;
    }

    const int rc = ::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    if (rc < 0) {
        if (errno != EINPROGRESS) {
            ::close(fd);
            return false;
        }
        pollfd pfd{fd, POLLOUT, 0};
        const int prc = ::poll(&pfd, 1, timeout_ms);
        if (prc <= 0) {
            ::close(fd);
            return false;
        }
        int err = 0;
        socklen_t err_len = sizeof(err);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) < 0 || err != 0) {
            ::close(fd);
            return false;
        }
    }

    if (rx_buf_.size() < kRxCapacity) {
        rx_buf_.resize(kRxCapacity);
    }
    tx_buf_.reserve(kTxCapacity);
    rx_len_ = 0;
    tx_offset_ = 0;
    fd_ = fd;
    if (was_connected_before) {
        ++reconnect_count_;
    }
    last_port_ = port;
    return true;
}

void TcpClient::disconnect() noexcept {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    rx_len_ = 0;
    tx_buf_.clear();
    tx_offset_ = 0;
}

bool TcpClient::queue_send(const void* data, std::size_t len) noexcept {
    if (fd_ < 0) [[unlikely]] {
        return false;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    if (tx_offset_ == tx_buf_.size()) {
        const ssize_t n = send_no_sigpipe(fd_, bytes, len);
        if (n == static_cast<ssize_t>(len)) {
            return true;
        }
        if (n > 0) {
            tx_buf_.insert(tx_buf_.end(), bytes + n, bytes + len);
            return true;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            disconnect();
            return false;
        }
    }
    tx_buf_.insert(tx_buf_.end(), bytes, bytes + len);
    return true;
}

bool TcpClient::flush_tx() noexcept {
    while (tx_offset_ < tx_buf_.size()) {
        const std::size_t rem = tx_buf_.size() - tx_offset_;
        const ssize_t n = send_no_sigpipe(fd_, tx_buf_.data() + tx_offset_, rem);
        if (n > 0) {
            tx_offset_ += static_cast<std::size_t>(n);
        } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return true;
        } else {
            return false;
        }
    }
    tx_buf_.clear();
    tx_offset_ = 0;
    return true;
}

bool TcpClient::poll_io_raw(int timeout_ms) noexcept {
    if (fd_ < 0) {
        return false;
    }

    const bool has_tx = (tx_offset_ < tx_buf_.size());
    if (timeout_ms == 0 && !has_tx) {
        bool peer_closed = false;
        while (true) {
            const std::size_t space = rx_buf_.size() - rx_len_;
            if (space == 0) {
                break;
            }
            const ssize_t n = ::recv(fd_, rx_buf_.data() + rx_len_, space, 0);
            if (n > 0) {
                rx_len_ += static_cast<std::size_t>(n);
            } else if (n == 0) {
                peer_closed = true;
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    break;
                }
                disconnect();
                return false;
            }
        }
        if (peer_closed && rx_len_ == 0) {
            disconnect();
            return false;
        }
        return rx_len_ > 0;
    }

    short events = POLLIN;
    if (has_tx) {
        events = static_cast<short>(events | POLLOUT);
    }

    pollfd pfd{fd_, events, 0};
    const int rc = ::poll(&pfd, 1, timeout_ms);
    if (rc < 0) {
        return false;
    }
    if (rc == 0) {
        return rx_len_ > 0;
    }

    if ((pfd.revents & POLLOUT) != 0) {
        if (!flush_tx()) {
            disconnect();
            return false;
        }
    }

    bool peer_closed = false;
    if ((pfd.revents & POLLIN) != 0) {
        while (true) {
            const std::size_t space = rx_buf_.size() - rx_len_;
            if (space == 0) {
                break;
            }
            const ssize_t n = ::recv(fd_, rx_buf_.data() + rx_len_, space, 0);
            if (n > 0) {
                rx_len_ += static_cast<std::size_t>(n);
            } else if (n == 0) {
                peer_closed = true;
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    break;
                }
                disconnect();
                return false;
            }
        }
    }

    if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        peer_closed = true;
    }
    if (peer_closed && rx_len_ == 0) {
        disconnect();
        return false;
    }
    return rx_len_ > 0;
}

void TcpClient::consume_rx(std::size_t bytes) noexcept {
    if (bytes == 0) {
        return;
    }
    const std::size_t rem = rx_len_ - bytes;
    if (rem > 0) {
        std::memmove(rx_buf_.data(), rx_buf_.data() + bytes, rem);
    }
    rx_len_ = rem;
}

}  // namespace hft::oms
