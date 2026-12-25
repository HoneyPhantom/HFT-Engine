#include "hft/exchange/tcp_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hft::exchange {

namespace {

void configure_socket(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    int one = 1;
    (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

ssize_t send_no_sigpipe(int fd, const void* buf, std::size_t len) noexcept {
#ifdef MSG_NOSIGNAL
    return ::send(fd, buf, len, MSG_NOSIGNAL);
#else
    return ::send(fd, buf, len, 0);
#endif
}

}  // namespace

BinaryTcpServer::~BinaryTcpServer() {
    close();
}

bool BinaryTcpServer::listen(const char* bind_ip, std::uint16_t port) noexcept {
    close();
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }

    int one = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    configure_socket(fd);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (bind_ip == nullptr || std::strcmp(bind_ip, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (::inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
        ::close(fd);
        return false;
    }

    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return false;
    }
    if (::listen(fd, 64) < 0) {
        ::close(fd);
        return false;
    }

    sockaddr_in actual{};
    socklen_t actual_len = sizeof(actual);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&actual), &actual_len) == 0) {
        bound_port_ = ntohs(actual.sin_port);
    } else {
        bound_port_ = port;
    }

    listen_fd_ = fd;
    return true;
}

void BinaryTcpServer::close() noexcept {
    for (auto& conn : conns_) {
        if (conn.fd >= 0) {
            ::close(conn.fd);
        }
    }
    conns_.clear();
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    bound_port_ = 0;
}

void BinaryTcpServer::accept_pending() noexcept {
    while (listen_fd_ >= 0) {
        sockaddr_in peer{};
        socklen_t peer_len = sizeof(peer);
        const int client_fd =
            ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (client_fd < 0) {
            break;
        }
        configure_socket(client_fd);
        Connection conn;
        conn.fd = client_fd;
        conn.rx_buf.resize(kRxCapacity);
        conn.tx_buf.reserve(kTxCapacity);
        conns_.push_back(std::move(conn));
    }
}

bool BinaryTcpServer::flush_tx(Connection& conn) noexcept {
    while (conn.tx_offset < conn.tx_buf.size()) {
        const std::size_t rem = conn.tx_buf.size() - conn.tx_offset;
        const ssize_t n = send_no_sigpipe(conn.fd, conn.tx_buf.data() + conn.tx_offset, rem);
        if (n > 0) {
            conn.tx_offset += static_cast<std::size_t>(n);
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                return true;
            }
            return false;
        }
    }
    conn.tx_buf.clear();
    conn.tx_offset = 0;
    return true;
}

void BinaryTcpServer::close_connection(std::size_t idx, MessageHandler& handler) noexcept {
    const int fd = conns_[idx].fd;
    if (handler.on_disconnect != nullptr) {
        handler.on_disconnect(handler.ctx, fd);
    }
    ::close(fd);
    conns_[idx] = std::move(conns_.back());
    conns_.pop_back();
}

void BinaryTcpServer::poll_output_only(MessageHandler& handler) noexcept {
    if (listen_fd_ < 0) {
        return;
    }
    accept_pending();
    for (std::size_t i = conns_.size(); i-- > 0;) {
        if (conns_[i].tx_offset < conns_[i].tx_buf.size()) {
            if (!flush_tx(conns_[i])) {
                close_connection(i, handler);
            }
        }
    }
}

void BinaryTcpServer::poll_io(int timeout_ms,
                              std::size_t frame_size,
                              MessageHandler& handler) noexcept {
    if (listen_fd_ < 0) {
        return;
    }

    pfds_.clear();
    pfds_.reserve(1 + conns_.size());
    pfds_.push_back(pollfd{listen_fd_, POLLIN, 0});
    for (const auto& c : conns_) {
        short events = POLLIN;
        if (c.tx_offset < c.tx_buf.size()) {
            events = static_cast<short>(events | POLLOUT);
        }
        pfds_.push_back(pollfd{c.fd, events, 0});
    }

    const int rc = ::poll(pfds_.data(), static_cast<nfds_t>(pfds_.size()), timeout_ms);
    if (rc < 0) {
        return;
    }

    if ((pfds_[0].revents & POLLIN) != 0) {
        accept_pending();
    }

    for (std::size_t i = pfds_.size() - 1; i >= 1; --i) {
        const std::size_t conn_idx = i - 1;
        if (conn_idx >= conns_.size()) {
            continue;
        }
        const short rev = pfds_[i].revents;
        if ((rev & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            close_connection(conn_idx, handler);
            continue;
        }
        if ((rev & POLLOUT) != 0) {
            if (!flush_tx(conns_[conn_idx])) {
                close_connection(conn_idx, handler);
                continue;
            }
        }
        if ((rev & POLLIN) != 0) {
            auto& conn = conns_[conn_idx];
            bool dead = false;
            while (true) {
                const std::size_t space = conn.rx_buf.size() - conn.rx_len;
                if (space == 0) {
                    break;
                }
                const ssize_t n = ::recv(conn.fd, conn.rx_buf.data() + conn.rx_len, space, 0);
                if (n > 0) {
                    conn.rx_len += static_cast<std::size_t>(n);
                } else if (n == 0) {
                    dead = true;
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                        break;
                    }
                    dead = true;
                    break;
                }
            }

            if (frame_size > 0 && handler.on_message != nullptr) {
                std::size_t consumed = 0;
                while (conn.rx_len - consumed >= frame_size) {
                    handler.on_message(handler.ctx, conn.fd, conn.rx_buf.data() + consumed, frame_size);
                    consumed += frame_size;
                }
                if (consumed > 0) {
                    const std::size_t rem = conn.rx_len - consumed;
                    if (rem > 0) {
                        std::memmove(conn.rx_buf.data(), conn.rx_buf.data() + consumed, rem);
                    }
                    conn.rx_len = rem;
                }
            }

            if (dead) {
                close_connection(conn_idx, handler);
            }
        }
    }
}

bool BinaryTcpServer::queue_send(int conn_fd, const void* data, std::size_t len) noexcept {
    for (auto& conn : conns_) {
        if (conn.fd != conn_fd) {
            continue;
        }
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        if (conn.tx_offset == conn.tx_buf.size()) {
            const ssize_t n = send_no_sigpipe(conn.fd, bytes, len);
            if (n == static_cast<ssize_t>(len)) {
                return true;
            }
            if (n > 0) {
                conn.tx_buf.insert(conn.tx_buf.end(), bytes + n, bytes + len);
                return true;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                return false;
            }
        }
        conn.tx_buf.insert(conn.tx_buf.end(), bytes, bytes + len);
        return true;
    }
    return false;
}

void BinaryTcpServer::broadcast(const void* data, std::size_t len) noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (auto& conn : conns_) {
        if (conn.tx_offset == conn.tx_buf.size()) {
            const ssize_t n = send_no_sigpipe(conn.fd, bytes, len);
            if (n == static_cast<ssize_t>(len)) {
                continue;
            }
            if (n > 0) {
                conn.tx_buf.insert(conn.tx_buf.end(), bytes + n, bytes + len);
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                continue;
            }
        }
        conn.tx_buf.insert(conn.tx_buf.end(), bytes, bytes + len);
    }
}

}  // namespace hft::exchange
