#include "hft/exchange/sim_exchange.hpp"
#include "hft/feed/order_book.hpp"
#include "hft/feed/udp_feed_listener.hpp"
#include "hft/telemetry/zero_copy_spsc.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::exchange;
using namespace hft::feed;
using hft::telemetry::ZeroCopySPSC;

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
    return fd;
}

ClientOrderMsg make_limit(std::uint32_t client_id, OrderId cl_id, Side side,
                          double px, std::int64_t qty) noexcept {
    ClientOrderMsg m{};
    m.symbol_id = 1;
    m.client_id = client_id;
    m.msg_type = ClientMsgType::kNewOrder;
    m.side = side;
    m.order_type = OrderType::kLimit;
    m.tif = TimeInForce::kDay;
    m.cl_order_id = cl_id;
    m.price_ticks = Price::from_double(px).raw;
    m.qty = qty;
    return m;
}

}  // namespace

HFT_TEST("live_sim_exchange_ab_udp_to_spsc_to_mbo_book_with_failover") {
    UdpFeedListener listener;
    FeedListenerConfig lcfg;
    lcfg.feed_a_ip = "127.0.0.1";
    lcfg.feed_b_ip = "127.0.0.1";
    lcfg.feed_a_port = 0;
    lcfg.feed_b_port = 0;
    HFT_REQUIRE(listener.init(lcfg));

    SimExchangeConfig ecfg;
    ecfg.order_port = 0;
    ecfg.drop_copy_port = 0;
    ecfg.feed_a = FeedEndpoint{"127.0.0.1", listener.bound_port_a(), "127.0.0.1", 1};
    ecfg.feed_b = FeedEndpoint{"127.0.0.1", listener.bound_port_b(), "127.0.0.1", 1};

    SimExchange exch(ecfg);
    HFT_REQUIRE(exch.init());
    exch.start();

    const int client_fd = connect_tcp(exch.order_port());
    HFT_REQUIRE(client_fd >= 0);

    ZeroCopySPSC<MdMessage, 1024> ring;
    MboOrderBook book;

    auto pump = [&](int ms) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < deadline) {
            (void)listener.poll_to_ring(1, ring);
            const MdMessage* slot = nullptr;
            while ((slot = ring.peek_read_slot()) != nullptr) {
                (void)book.apply(*slot, slot->timestamp_ns);
                ring.commit_read();
            }
        }
    };

    // Phase A: Both feeds healthy
    const auto o1 = make_limit(1, 1, Side::kBuy, 100.00, 100);
    const auto o2 = make_limit(1, 2, Side::kSell, 100.20, 80);
    HFT_CHECK(::send(client_fd, &o1, sizeof(o1), 0) == sizeof(o1));
    HFT_CHECK(::send(client_fd, &o2, sizeof(o2), 0) == sizeof(o2));
    pump(40);

    HFT_CHECK(listener.arbitrator().stats().accepted == 2);
    HFT_CHECK(listener.arbitrator().stats().duplicates == 2);

    // Phase B: Drop Feed A completely -> Feed B keeps book exact
    exch.publisher().set_drop_flags(true, false);
    const auto o3 = make_limit(1, 3, Side::kBuy, 100.20, 30);  // partial fill against ask 80 -> leaves 50
    HFT_CHECK(::send(client_fd, &o3, sizeof(o3), 0) == sizeof(o3));
    pump(40);

    // Phase C: Drop Feed B completely -> Feed A keeps book exact
    exch.publisher().set_drop_flags(false, true);
    const auto o4 = make_limit(1, 4, Side::kBuy, 100.10, 40);
    HFT_CHECK(::send(client_fd, &o4, sizeof(o4), 0) == sizeof(o4));
    pump(40);

    Price ex_bid_px, ex_ask_px, bk_bid_px, bk_ask_px;
    Qty ex_bid_qty, ex_ask_qty, bk_bid_qty, bk_ask_qty;
    HFT_REQUIRE(exch.engine().best_bid(ex_bid_px, ex_bid_qty));
    HFT_REQUIRE(exch.engine().best_ask(ex_ask_px, ex_ask_qty));
    HFT_REQUIRE(book.best_bid(bk_bid_px, bk_bid_qty));
    HFT_REQUIRE(book.best_ask(bk_ask_px, bk_ask_qty));

    HFT_CHECK(ex_bid_px == bk_bid_px && ex_bid_qty == bk_bid_qty);
    HFT_CHECK(ex_ask_px == bk_ask_px && ex_ask_qty == bk_ask_qty);
    HFT_CHECK(bk_bid_px == Price::from_double(100.10) && bk_bid_qty == Qty{40});
    HFT_CHECK(bk_ask_px == Price::from_double(100.20) && bk_ask_qty == Qty{50});

    // Phase D: Drop both feeds briefly -> gap detected when restored
    exch.publisher().set_drop_flags(true, true);
    const auto o5 = make_limit(1, 5, Side::kSell, 100.30, 20);
    HFT_CHECK(::send(client_fd, &o5, sizeof(o5), 0) == sizeof(o5));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    exch.publisher().set_drop_flags(false, false);
    const auto o6 = make_limit(1, 6, Side::kSell, 100.40, 20);
    HFT_CHECK(::send(client_fd, &o6, sizeof(o6), 0) == sizeof(o6));
    pump(40);

    HFT_CHECK(listener.arbitrator().stats().gaps >= 1);
    HFT_CHECK(listener.arbitrator().stats().missing_msgs >= 1);

    ::close(client_fd);
    exch.stop();
}

HFT_TEST_MAIN()
