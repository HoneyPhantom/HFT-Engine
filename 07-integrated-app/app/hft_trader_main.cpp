#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "hft/app/tick_to_trade_node.hpp"
#include "hft/common/thread_utils.hpp"
#include "hft/exchange/sim_exchange.hpp"
#include "hft/oms/oms_gateway.hpp"
#include "hft/telemetry/async_logger.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) {
    g_stop.store(true, std::memory_order_release);
}

int run_demo(int cycles, int sleep_us, const hft::common::CoreTopology& cores,
             bool pin, bool single_thread) {
    using namespace hft::common;
    using namespace hft::exchange;
    using namespace hft::app;

    hft::telemetry::AsyncLogger logger(
        stdout, hft::telemetry::LogLevel::kWarn, false, cores.cold_logger_core, pin);
    logger.start();

    hft::feed::UdpFeedListener prebind;
    hft::feed::FeedListenerConfig lcfg;
    lcfg.feed_a_ip = "127.0.0.1";
    lcfg.feed_b_ip = "127.0.0.1";
    lcfg.feed_a_port = 0;
    lcfg.feed_b_port = 0;
    if (!prebind.init(lcfg)) {
        return 1;
    }
    const std::uint16_t port_a = prebind.bound_port_a();
    const std::uint16_t port_b = prebind.bound_port_b();
    prebind.close();

    SimExchangeConfig ecfg;
    ecfg.order_port = 0;
    ecfg.drop_copy_port = 0;
    ecfg.feed_a = FeedEndpoint{"127.0.0.1", port_a, "127.0.0.1", 1};
    ecfg.feed_b = FeedEndpoint{"127.0.0.1", port_b, "127.0.0.1", 1};
    ecfg.worker_core = cores.hot_exchange_core;
    ecfg.pin_worker = pin;
    SimExchange exch(ecfg);
    if (!exch.init()) {
        return 1;
    }
    exch.start();

    AppConfig acfg;
    acfg.feed_cfg = lcfg;
    acfg.feed_cfg.feed_a_port = port_a;
    acfg.feed_cfg.feed_b_port = port_b;
    acfg.oms_cfg.order_port = exch.order_port();
    acfg.oms_cfg.drop_copy_port = exch.drop_copy_port();
    acfg.oms_cfg.client_id = 10;
    acfg.strategy_cfg.imbalance_threshold = 0.25;
    acfg.strategy_cfg.microprice_edge_ticks = 0.20;
    acfg.strategy_cfg.order_qty = 10;
    acfg.risk_cfg.max_orders_per_sec = 100'000;
    acfg.risk_cfg.max_abs_position = 10'000;
    acfg.cores = cores;
    acfg.pin_threads = pin;
    acfg.single_thread = single_thread;

    TickToTradeNode trader(acfg, &logger);
    if (!trader.init(1000)) {
        exch.stop();
        return 1;
    }
    trader.start();

    if (pin) {
        (void)pin_thread({cores.hot_maker_core, ThreadPath::kHotInteractive, 0, 0});
    }

    hft::oms::OmsGatewayConfig mcfg;
    mcfg.order_port = exch.order_port();
    mcfg.drop_copy_port = exch.drop_copy_port();
    mcfg.client_id = 1;
    mcfg.enable_drop_copy = false;
    hft::oms::OmsGateway maker(mcfg);
    if (!maker.connect(1000)) {
        trader.stop();
        exch.stop();
        return 1;
    }

    auto send_maker = [&](Side side, double px, std::int64_t qty) {
        OrderIntent i{};
        i.price = Price::from_double(px);
        i.qty = Qty{qty};
        i.symbol_id = 1;
        i.side = side;
        i.order_type = OrderType::kLimit;
        i.tif = TimeInForce::kDay;
        i.valid = true;
        OrderId id = 0;
        (void)maker.submit_order(i, id);
        return id;
    };

    for (int c = 0; c < cycles; ++c) {
        const auto b_id = send_maker(Side::kBuy, 100.00, 50);
        const auto a_id = send_maker(Side::kSell, 100.02, 50);
        const auto skew_id = send_maker((c & 1) == 0 ? Side::kBuy : Side::kSell,
                                        (c & 1) == 0 ? 100.00 : 100.02, 300);
        if (sleep_us > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
        }
        (void)maker.poll_once(0);
        (void)maker.cancel_order(skew_id);
        (void)maker.cancel_order(b_id);
        (void)maker.cancel_order(a_id);
        if (sleep_us > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
        }
        (void)maker.poll_once(0);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    trader.stop();
    maker.disconnect();
    exch.stop();
    logger.flush();
    logger.stop();

    std::printf(
        "=== HFT Integrated Demo Summary ===\n"
        "Cores (pin=%s mode=%s): feed=%d hot=%d exch=%d maker=%d cold_logger=%d\n"
        "MD accepted=%llu dupes=%llu | Book updates=%llu | Signals=%llu | Orders sent=%llu\n"
        "Risk approved=%llu rejected=%llu | Net pos=%lld daily_pnl=%.2f\n"
        "OMS matched=%llu discrepancies=%llu\n",
        pin ? "on" : "off",
        single_thread ? "single" : "dual",
        cores.hot_feed_core, cores.hot_strategy_core, cores.hot_exchange_core,
        cores.hot_maker_core, cores.cold_logger_core,
        static_cast<unsigned long long>(trader.listener().arbitrator().stats().accepted),
        static_cast<unsigned long long>(trader.listener().arbitrator().stats().duplicates),
        static_cast<unsigned long long>(trader.book().update_count()),
        static_cast<unsigned long long>(trader.strategy().signals_emitted()),
        static_cast<unsigned long long>(trader.orders_sent()),
        static_cast<unsigned long long>(trader.risk().counters().approved),
        static_cast<unsigned long long>(trader.risk().counters().rejected),
        static_cast<long long>(trader.risk().portfolio().net_position),
        trader.risk().portfolio().daily_pnl,
        static_cast<unsigned long long>(trader.oms().reconciler().matched_count()),
        static_cast<unsigned long long>(trader.oms().reconciler().total_discrepancies()));
    trader.tick_to_trade_hist().print_summary(stdout, "Tick-To-Trade", "ns");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    hft::app::AppConfig cfg;
    bool demo_mode = false;
    int demo_cycles = 200;
    int demo_sleep_us = 1000;
    int run_ms = 5000;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--demo") == 0) {
            demo_mode = true;
        } else if (std::strcmp(argv[i], "--cycles") == 0 && i + 1 < argc) {
            demo_cycles = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--sleep-us") == 0 && i + 1 < argc) {
            demo_sleep_us = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            cfg.oms_cfg.host = argv[++i];
        } else if (std::strcmp(argv[i], "--order-port") == 0 && i + 1 < argc) {
            cfg.oms_cfg.order_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--dc-port") == 0 && i + 1 < argc) {
            cfg.oms_cfg.drop_copy_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--feed-a-ip") == 0 && i + 1 < argc) {
            cfg.feed_cfg.feed_a_ip = argv[++i];
        } else if (std::strcmp(argv[i], "--feed-a-port") == 0 && i + 1 < argc) {
            cfg.feed_cfg.feed_a_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--feed-b-ip") == 0 && i + 1 < argc) {
            cfg.feed_cfg.feed_b_ip = argv[++i];
        } else if (std::strcmp(argv[i], "--feed-b-port") == 0 && i + 1 < argc) {
            cfg.feed_cfg.feed_b_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--duration-ms") == 0 && i + 1 < argc) {
            run_ms = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--feed-core") == 0 && i + 1 < argc) {
            cfg.cores.hot_feed_core = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--hot-core") == 0 && i + 1 < argc) {
            cfg.cores.hot_strategy_core = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--logger-core") == 0 && i + 1 < argc) {
            cfg.cores.cold_logger_core = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--pin") == 0) {
            cfg.pin_threads = true;
        } else if (std::strcmp(argv[i], "--no-pin") == 0) {
            cfg.pin_threads = false;
        } else if (std::strcmp(argv[i], "--single-thread") == 0) {
            cfg.single_thread = true;
        } else if (std::strcmp(argv[i], "--dual-thread") == 0) {
            cfg.single_thread = false;
        }
    }

    if (demo_mode) {
        return run_demo(demo_cycles, demo_sleep_us, cfg.cores, cfg.pin_threads, cfg.single_thread);
    }

    hft::telemetry::AsyncLogger logger(
        stdout, hft::telemetry::LogLevel::kInfo, false,
        cfg.cores.cold_logger_core, cfg.pin_threads);
    logger.start();

    if (cfg.pin_threads) {
        (void)hft::common::pin_thread(
            {cfg.cores.cold_control_core, hft::common::ThreadPath::kColdBackground, 0, 0});
    }

    hft::app::TickToTradeNode node(cfg, &logger);
    if (!node.init(2000)) {
        std::fprintf(stderr, "Failed to initialize TickToTradeNode\n");
        logger.stop();
        return 1;
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::printf("hft_trader started (pin=%s mode=%s feed_core=%d hot_core=%d cold_logger_core=%d)\n",
                cfg.pin_threads ? "on" : "off",
                cfg.single_thread ? "single" : "dual",
                cfg.cores.hot_feed_core,
                cfg.cores.hot_strategy_core,
                cfg.cores.cold_logger_core);

    node.start();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(run_ms);
    while (!g_stop.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    node.stop();
    logger.flush();
    logger.stop();

    node.tick_to_trade_hist().print_summary(stdout, "Tick-To-Trade", "ns");
    return 0;
}
