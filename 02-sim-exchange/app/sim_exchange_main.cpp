#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "hft/common/thread_utils.hpp"
#include "hft/exchange/sim_exchange.hpp"
#include "hft/telemetry/async_logger.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) {
    g_stop.store(true, std::memory_order_release);
}

}  // namespace

int main(int argc, char** argv) {
    const hft::common::CoreTopology topo{};
    hft::exchange::SimExchangeConfig cfg;
    int logger_core = topo.cold_logger_core;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--order-port") == 0 && i + 1 < argc) {
            cfg.order_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--dc-port") == 0 && i + 1 < argc) {
            cfg.drop_copy_port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--feed-a-ip") == 0 && i + 1 < argc) {
            cfg.feed_a.ip = argv[++i];
        } else if (std::strcmp(argv[i], "--feed-a-port") == 0 && i + 1 < argc) {
            cfg.feed_a.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--feed-b-ip") == 0 && i + 1 < argc) {
            cfg.feed_b.ip = argv[++i];
        } else if (std::strcmp(argv[i], "--feed-b-port") == 0 && i + 1 < argc) {
            cfg.feed_b.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--bind-ip") == 0 && i + 1 < argc) {
            cfg.bind_ip = argv[++i];
        } else if (std::strcmp(argv[i], "--core") == 0 && i + 1 < argc) {
            cfg.worker_core = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--logger-core") == 0 && i + 1 < argc) {
            logger_core = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--no-pin") == 0) {
            cfg.pin_worker = false;
        }
    }

    hft::telemetry::AsyncLogger logger(
        stdout, hft::telemetry::LogLevel::kInfo, false, logger_core, cfg.pin_worker);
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

    std::printf(
        "SimExchange listening: order=%u drop_copy=%u feedA=%s:%u feedB=%s:%u "
        "(hot_core=%d cold_logger_core=%d pin=%s)\n",
        exch.order_port(), exch.drop_copy_port(),
        cfg.feed_a.ip.c_str(), cfg.feed_a.port,
        cfg.feed_b.ip.c_str(), cfg.feed_b.port,
        cfg.worker_core, logger_core, cfg.pin_worker ? "on" : "off");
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
