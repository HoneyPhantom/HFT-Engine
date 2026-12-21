#include "hft/app/tick_to_trade_node.hpp"
#include "hft/exchange/sim_exchange.hpp"
#include "hft/oms/oms_gateway.hpp"
#include "hft/telemetry/async_logger.hpp"

#include <chrono>
#include <cstdio>
#include <thread>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::exchange;
using namespace hft::app;

HFT_TEST("integrated_tick_to_trade_full_pipeline_e2e") {
    hft::feed::UdpFeedListener prebind;
    hft::feed::FeedListenerConfig lcfg;
    lcfg.feed_a_ip = "127.0.0.1";
    lcfg.feed_b_ip = "127.0.0.1";
    lcfg.feed_a_port = 0;
    lcfg.feed_b_port = 0;
    HFT_REQUIRE(prebind.init(lcfg));
    const std::uint16_t port_a = prebind.bound_port_a();
    const std::uint16_t port_b = prebind.bound_port_b();
    prebind.close();

    SimExchangeConfig ecfg;
    ecfg.order_port = 0;
    ecfg.drop_copy_port = 0;
    ecfg.feed_a = FeedEndpoint{"127.0.0.1", port_a, "127.0.0.1", 1};
    ecfg.feed_b = FeedEndpoint{"127.0.0.1", port_b, "127.0.0.1", 1};
    SimExchange exch(ecfg);
    HFT_REQUIRE(exch.init());
    exch.start();

    std::FILE* log_sink = std::fopen("/dev/null", "w");
    hft::telemetry::AsyncLogger logger(log_sink ? log_sink : stdout,
                                       hft::telemetry::LogLevel::kInfo,
                                       log_sink != nullptr);
    logger.start();

    AppConfig acfg;
    acfg.feed_cfg = lcfg;
    acfg.feed_cfg.feed_a_port = port_a;
    acfg.feed_cfg.feed_b_port = port_b;
    acfg.oms_cfg.order_port = exch.order_port();
    acfg.oms_cfg.drop_copy_port = exch.drop_copy_port();
    acfg.oms_cfg.client_id = 42;
    acfg.oms_cfg.reconcile_timeout_ns = 0;
    acfg.strategy_cfg.imbalance_threshold = 0.25;
    acfg.strategy_cfg.microprice_edge_ticks = 0.20;
    acfg.strategy_cfg.order_qty = 20;
    acfg.strategy_cfg.cooldown_ns = 0;
    acfg.risk_cfg.max_orders_per_sec = 10'000;
    acfg.risk_cfg.max_abs_position = 500;

    TickToTradeNode trader(acfg, &logger);
    HFT_REQUIRE(trader.init(1000));
    trader.start();

    hft::oms::OmsGatewayConfig mcfg;
    mcfg.order_port = exch.order_port();
    mcfg.drop_copy_port = exch.drop_copy_port();
    mcfg.client_id = 7;
    mcfg.enable_drop_copy = false;
    hft::oms::OmsGateway maker(mcfg);
    HFT_REQUIRE(maker.connect(1000));

    auto post_limit = [&](Side side, double px, std::int64_t qty) {
        OrderIntent i{};
        i.price = Price::from_double(px);
        i.qty = Qty{qty};
        i.symbol_id = 1;
        i.side = side;
        i.order_type = OrderType::kLimit;
        i.tif = TimeInForce::kDay;
        i.valid = true;
        OrderId id = 0;
        HFT_CHECK(maker.submit_order(i, id));
        return id;
    };

    // Balanced book -> Bid heavy skew -> trader buys Ask
    (void)post_limit(Side::kBuy, 100.00, 500);
    (void)post_limit(Side::kSell, 100.02, 500);
    const OrderId skew_bid = post_limit(Side::kBuy, 100.00, 600);

    const auto d1 = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while (trader.orders_sent() < 1 && std::chrono::steady_clock::now() < d1) {
        (void)maker.poll_once(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    HFT_CHECK(trader.orders_sent() >= 1);

    // Clear skew and trigger Ask-heavy skew -> trader sells Bid
    (void)maker.cancel_order(skew_bid);
    const OrderId skew_ask = post_limit(Side::kSell, 100.02, 600);

    const auto d2 = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while (trader.risk().counters().fills_processed < 2 &&
           std::chrono::steady_clock::now() < d2) {
        (void)maker.poll_once(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    (void)maker.cancel_order(skew_ask);

    const auto d3 = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while ((trader.oms().reconciler().matched_count() < trader.orders_sent() * 2 ||
            trader.oms().exposure().open_buy_qty != 0 ||
            trader.oms().exposure().open_sell_qty != 0 ||
            trader.listener().arbitrator().stats().duplicates <
                trader.listener().arbitrator().stats().accepted) &&
           std::chrono::steady_clock::now() < d3) {
        (void)maker.poll_once(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    trader.stop();
    maker.disconnect();
    exch.stop();
    logger.flush();
    logger.stop();

    HFT_CHECK(trader.listener().arbitrator().stats().accepted > 0);
    HFT_CHECK(trader.listener().arbitrator().stats().gaps == 0);
    HFT_CHECK(trader.listener().arbitrator().stats().duplicates ==
              trader.listener().arbitrator().stats().accepted);
    HFT_CHECK(trader.book().update_count() > 0);
    HFT_CHECK(trader.strategy().signals_emitted() >= 2);
    HFT_CHECK(trader.risk().counters().approved >= 2);
    HFT_CHECK(trader.risk().counters().fills_processed >= 2);
    HFT_CHECK(trader.oms().exposure().open_buy_qty == 0);
    HFT_CHECK(trader.oms().exposure().open_sell_qty == 0);
    HFT_CHECK(trader.oms().reconciler().matched_count() >= 4);
    HFT_CHECK(trader.oms().reconciler().total_discrepancies() == 0);
    HFT_CHECK(trader.tick_to_trade_hist().total_count() >= 2);
    HFT_CHECK(trader.feed_drops() == 0);
}

HFT_TEST_MAIN()
