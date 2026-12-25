#include <atomic>
#include <chrono>
#include <cmath>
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

const char* format_u64(char* buf, std::size_t size, std::uint64_t value) noexcept {
    char raw[32];
    const int n = std::snprintf(raw, sizeof(raw), "%llu",
                                static_cast<unsigned long long>(value));
    if (n <= 0 || size == 0) {
        if (size > 0) {
            buf[0] = '\0';
        }
        return buf;
    }
    const auto len = static_cast<std::size_t>(n);
    const std::size_t commas = (len > 1) ? (len - 1) / 3 : 0;
    const std::size_t out_len = len + commas;
    if (out_len + 1 > size) {
        std::snprintf(buf, size, "%s", raw);
        return buf;
    }
    buf[out_len] = '\0';
    std::size_t dst = out_len;
    std::size_t group = 0;
    for (std::size_t i = len; i > 0; --i) {
        if (group == 3) {
            buf[--dst] = ',';
            group = 0;
        }
        buf[--dst] = raw[i - 1];
        ++group;
    }
    return buf;
}

const char* format_i64(char* buf, std::size_t size, std::int64_t value) noexcept {
    if (size == 0) {
        return buf;
    }
    if (value < 0) {
        buf[0] = '-';
        const std::uint64_t mag = static_cast<std::uint64_t>(-(value + 1)) + 1ULL;
        format_u64(buf + 1, size - 1, mag);
        return buf;
    }
    return format_u64(buf, size, static_cast<std::uint64_t>(value));
}

const char* format_fixed2(char* buf, std::size_t size, double value) noexcept {
    const bool neg = value < 0.0;
    const double abs_val = neg ? -value : value;
    const std::uint64_t scaled = static_cast<std::uint64_t>(std::llround(abs_val * 100.0));
    char whole[32];
    format_u64(whole, sizeof(whole), scaled / 100ULL);
    std::snprintf(buf, size, "%s%s.%02llu",
                  neg ? "-" : "",
                  whole,
                  static_cast<unsigned long long>(scaled % 100ULL));
    return buf;
}

void print_latency_summary(const hft::telemetry::LatencySummary& s) noexcept {
    char n_buf[32], min_buf[32], p50_buf[32], mean_buf[32], p90_buf[32];
    char p99_buf[32], p999_buf[32], p9999_buf[32], p99999_buf[32], max_buf[32];
    format_u64(n_buf, sizeof(n_buf), s.count);
    format_u64(min_buf, sizeof(min_buf), s.min);
    format_u64(p50_buf, sizeof(p50_buf), s.p50);
    format_fixed2(mean_buf, sizeof(mean_buf), s.mean);
    format_u64(p90_buf, sizeof(p90_buf), s.p90);
    format_u64(p99_buf, sizeof(p99_buf), s.p99);
    format_u64(p999_buf, sizeof(p999_buf), s.p99_9);
    format_u64(p9999_buf, sizeof(p9999_buf), s.p99_99);
    format_u64(p99999_buf, sizeof(p99999_buf), s.p99_999);
    format_u64(max_buf, sizeof(max_buf), s.max);

    std::printf(
        "\n"
        "  Tick-to-Trade Latency (n = %s)\n"
        "    min     : %10s ns      p99     : %10s ns\n"
        "    p50     : %10s ns      p99.9   : %10s ns\n"
        "    mean    : %10s ns      p99.99  : %10s ns\n"
        "    p90     : %10s ns      p99.999 : %10s ns\n"
        "                                 max     : %10s ns\n",
        n_buf,
        min_buf, p99_buf,
        p50_buf, p999_buf,
        mean_buf, p9999_buf,
        p90_buf, p99999_buf,
        max_buf);
}

void print_demo_summary(const hft::app::TickToTradeNode& trader,
                        const hft::common::CoreTopology& cores,
                        bool pin,
                        bool single_thread) noexcept {
    char acc[32], dup[32], upd[32], sig[32], ord[32];
    char app[32], rej[32], pos[32], pnl[32], mat[32], disc[32];
    const auto& arb = trader.listener().arbitrator().stats();
    const auto& risk_cnt = trader.risk().counters();
    const auto& port = trader.risk().portfolio();
    const auto& rec = trader.oms().reconciler();

    format_u64(acc, sizeof(acc), arb.accepted);
    format_u64(dup, sizeof(dup), arb.duplicates);
    format_u64(upd, sizeof(upd), trader.book().update_count());
    format_u64(sig, sizeof(sig), trader.strategy().signals_emitted());
    format_u64(ord, sizeof(ord), trader.orders_sent());
    format_u64(app, sizeof(app), risk_cnt.approved);
    format_u64(rej, sizeof(rej), risk_cnt.rejected);
    format_i64(pos, sizeof(pos), port.net_position);
    format_fixed2(pnl, sizeof(pnl), port.daily_pnl);
    format_u64(mat, sizeof(mat), rec.matched_count());
    format_u64(disc, sizeof(disc), rec.total_discrepancies());

    std::printf("=== HFT Integrated Demo Summary (%s %s) ===\n",
                pin ? "--pin" : "--no-pin",
                single_thread ? "--single-thread" : "--dual-thread");
    if (!pin) {
        std::printf("  Cores     : unpinned (OS scheduler)\n");
    } else if (single_thread) {
        std::printf("  Cores     : hot=%d  exch=%d  maker=%d  cold_logger=%d\n",
                    cores.hot_strategy_core, cores.hot_exchange_core,
                    cores.hot_maker_core, cores.cold_logger_core);
    } else {
        std::printf("  Cores     : feed=%d  hot=%d  exch=%d  maker=%d  cold_logger=%d\n",
                    cores.hot_feed_core, cores.hot_strategy_core,
                    cores.hot_exchange_core, cores.hot_maker_core,
                    cores.cold_logger_core);
    }
    std::printf(
        "  Feed / MD : accepted=%-10s  dupes=%-10s  book_updates=%s\n"
        "  Strategy  : signals=%-11s  orders_sent=%s\n"
        "  Risk      : approved=%-10s  rejected=%-7s  net_pos=%-7s  daily_pnl=%s\n"
        "  OMS       : matched=%-11s  discrepancies=%s\n",
        acc, dup, upd,
        sig, ord,
        app, rej, pos, pnl,
        mat, disc);
    print_latency_summary(trader.tick_to_trade_hist().summary());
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

    print_demo_summary(trader, cores, pin, single_thread);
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

    print_latency_summary(node.tick_to_trade_hist().summary());
    return 0;
}
