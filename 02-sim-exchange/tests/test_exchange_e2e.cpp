#include "hft/exchange/sim_exchange.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::exchange;

namespace {

int connect_tcp(std::uint16_t port) noexcept {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    int one = 1;
    (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    return fd;
}

int bind_udp_loopback(std::uint16_t& port_out) noexcept {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return -1;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    sockaddr_in actual{};
    socklen_t len = sizeof(actual);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&actual), &len) == 0) {
        port_out = ntohs(actual.sin_port);
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    return fd;
}

bool send_all(int fd, const void* data, std::size_t len) noexcept {
    const auto* p = static_cast<const std::uint8_t*>(data);
    std::size_t sent = 0;
    while (sent < len) {
        const ssize_t n = ::send(fd, p + sent, len - sent, 0);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
        } else {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    }
    return true;
}

template <typename T>
void drain_tcp(int fd, std::vector<T>& out, std::size_t target_count, int timeout_ms) noexcept {
    std::vector<std::uint8_t> buf;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (out.size() < target_count && std::chrono::steady_clock::now() < deadline) {
        std::uint8_t tmp[4096];
        const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf.insert(buf.end(), tmp, tmp + n);
            while (buf.size() >= sizeof(T)) {
                T item;
                std::memcpy(&item, buf.data(), sizeof(T));
                out.push_back(item);
                buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(sizeof(T)));
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

void drain_udp(int fd, std::vector<MdMessage>& out, std::size_t target_count, int timeout_ms) noexcept {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (out.size() < target_count && std::chrono::steady_clock::now() < deadline) {
        MdMessage msg;
        const ssize_t n = ::recv(fd, &msg, sizeof(msg), 0);
        if (n == static_cast<ssize_t>(sizeof(msg))) {
            out.push_back(msg);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

}  // namespace

HFT_TEST("sim_exchange_tcp_gateway_drop_copy_and_ab_udp_parity") {
    std::uint16_t port_a = 0;
    std::uint16_t port_b = 0;
    const int udp_a = bind_udp_loopback(port_a);
    const int udp_b = bind_udp_loopback(port_b);
    HFT_REQUIRE(udp_a >= 0 && udp_b >= 0);

    SimExchangeConfig cfg;
    cfg.order_port = 0;
    cfg.drop_copy_port = 0;
    cfg.feed_a = FeedEndpoint{"127.0.0.1", port_a, "127.0.0.1", 1};
    cfg.feed_b = FeedEndpoint{"127.0.0.1", port_b, "127.0.0.1", 1};

    SimExchange exch(cfg);
    HFT_REQUIRE(exch.init());
    exch.start();

    const int maker_fd = connect_tcp(exch.order_port());
    const int taker_fd = connect_tcp(exch.order_port());
    const int dc_fd = connect_tcp(exch.drop_copy_port());
    HFT_REQUIRE(maker_fd >= 0 && taker_fd >= 0 && dc_fd >= 0);

    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    ClientOrderMsg m1{};
    m1.symbol_id = 1;
    m1.client_id = 101;
    m1.msg_type = ClientMsgType::kNewOrder;
    m1.side = Side::kSell;
    m1.order_type = OrderType::kLimit;
    m1.tif = TimeInForce::kDay;
    m1.cl_order_id = 1;
    m1.price_ticks = Price::from_double(100.50).raw;
    m1.qty = 100;
    HFT_CHECK(send_all(maker_fd, &m1, sizeof(m1)));

    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    ClientOrderMsg t1{};
    t1.symbol_id = 1;
    t1.client_id = 202;
    t1.msg_type = ClientMsgType::kNewOrder;
    t1.side = Side::kBuy;
    t1.order_type = OrderType::kLimit;
    t1.tif = TimeInForce::kDay;
    t1.cl_order_id = 50;
    t1.price_ticks = Price::from_double(100.50).raw;
    t1.qty = 40;
    HFT_CHECK(send_all(taker_fd, &t1, sizeof(t1)));

    ClientOrderMsg bad_rej{};
    bad_rej.symbol_id = 1;
    bad_rej.client_id = 202;
    bad_rej.msg_type = ClientMsgType::kNewOrder;
    bad_rej.side = Side::kBuy;
    bad_rej.order_type = OrderType::kLimit;
    bad_rej.tif = TimeInForce::kDay;
    bad_rej.cl_order_id = 51;
    bad_rej.price_ticks = Price::from_double(100.50).raw;
    bad_rej.qty = -5;
    HFT_CHECK(send_all(taker_fd, &bad_rej, sizeof(bad_rej)));

    std::vector<ExecReport> maker_reps;
    std::vector<ExecReport> taker_reps;
    std::vector<ExecReport> dc_reps;
    std::vector<MdMessage> md_a;
    std::vector<MdMessage> md_b;

    drain_tcp(maker_fd, maker_reps, 2, 1000);
    drain_tcp(taker_fd, taker_reps, 3, 1000);
    drain_tcp(dc_fd, dc_reps, 5, 1000);
    drain_udp(udp_a, md_a, 3, 1000);
    drain_udp(udp_b, md_b, 3, 1000);

    HFT_REQUIRE(maker_reps.size() == 2);
    HFT_CHECK(maker_reps[0].exec_type == ExecType::kAck);
    HFT_CHECK(maker_reps[1].exec_type == ExecType::kPartialFill && maker_reps[1].last_qty == 40 &&
              maker_reps[1].leaves_qty == 60);

    HFT_REQUIRE(taker_reps.size() == 3);
    HFT_CHECK(taker_reps[0].exec_type == ExecType::kAck);
    HFT_CHECK(taker_reps[1].exec_type == ExecType::kFill && taker_reps[1].last_qty == 40);
    HFT_CHECK(taker_reps[2].exec_type == ExecType::kRejected &&
              taker_reps[2].reject_reason == RejectReason::kInvalidQty);

    HFT_REQUIRE(dc_reps.size() == 5);
    std::vector<ExecReport> all_gw;
    all_gw.insert(all_gw.end(), maker_reps.begin(), maker_reps.end());
    all_gw.insert(all_gw.end(), taker_reps.begin(), taker_reps.end());
    for (const auto& dc : dc_reps) {
        HFT_CHECK(dc.is_drop_copy == 1);
        bool matched = false;
        for (const auto& gw : all_gw) {
            if (gw.exec_id == dc.exec_id) {
                matched = (gw.seq_num == dc.seq_num && gw.client_id == dc.client_id &&
                           gw.cl_order_id == dc.cl_order_id && gw.exch_order_id == dc.exch_order_id &&
                           gw.exec_type == dc.exec_type && gw.reject_reason == dc.reject_reason &&
                           gw.last_price_ticks == dc.last_price_ticks && gw.last_qty == dc.last_qty &&
                           gw.leaves_qty == dc.leaves_qty);
                break;
            }
        }
        HFT_CHECK(matched);
    }

    HFT_REQUIRE(md_a.size() == 3 && md_b.size() == 3);
    for (std::size_t i = 0; i < 3; ++i) {
        HFT_CHECK(std::memcmp(&md_a[i], &md_b[i], sizeof(MdMessage)) == 0);
        HFT_CHECK(md_a[i].seq_num == i + 1);
    }
    HFT_CHECK(md_a[0].msg_type == MdMsgType::kAddOrder);
    HFT_CHECK(md_a[1].msg_type == MdMsgType::kTrade && md_a[1].qty == 40);
    HFT_CHECK(md_a[2].msg_type == MdMsgType::kModifyOrder && md_a[2].qty == 60);

    ::close(maker_fd);
    ::close(taker_fd);
    ::close(dc_fd);
    ::close(udp_a);
    ::close(udp_b);
    exch.stop();
}

HFT_TEST_MAIN()
