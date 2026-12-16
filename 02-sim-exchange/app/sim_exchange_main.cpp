#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "hft/exchange/sim_exchange.hpp"
#include "hft/telemetry/async_logger.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) {
    g_stop.store(true, std::memory_order_release);
}

}  // namespace

int main(int argc, char** argv) {
    hft::exchange::SimExchangeConfig cfg;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--order-port") == 0) {
            cfg.order_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--dc-port") == 0) {
            cfg.drop_copy_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--feed-a-ip") == 0) {
            cfg.feed_a.ip = argv[++i];
        } else if (std::strcmp(argv[i], "--feed-a-port") == 0) {
            cfg.feed_a.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--feed-b-ip") == 0) {
            cfg.feed_b.ip = argv[++i];
        } else if (std::strcmp(argv[i], "--feed-b-port") == 0) {
            cfg.feed_b.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--bind-ip") == 0) {
            cfg.bind_ip = argv[++i];
        }
    }

    hft::telemetry::AsyncLogger logger(stdout, hft::telemetry::LogLevel::kInfo, false);
    logger.start();
    cfg.logger = &logger;

    hft::exchange::SimExchange exch(cfg);
    if (!exch.init()) {
        std::fprintf(stderr, "Failed to initialize SimExchange\n");
        logger.stop();
        return 1;
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::printf("SimExchange listening: order=%u drop_copy=%u feedA=%s:%u feedB=%s:%u\n",
                exch.order_port(), exch.drop_copy_port(),
                cfg.feed_a.ip.c_str(), cfg.feed_a.port,
                cfg.feed_b.ip.c_str(), cfg.feed_b.port);
    std::fflush(stdout);

    exch.start();
    while (!g_stop.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    exch.stop();
    logger.flush();
    logger.stop();
    return 0;
}
