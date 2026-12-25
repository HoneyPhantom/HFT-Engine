#pragma once

#include <cstdint>

#include "hft/common/thread_utils.hpp"
#include "hft/feed/order_book.hpp"
#include "hft/feed/udp_feed_listener.hpp"
#include "hft/oms/oms_gateway.hpp"
#include "hft/risk/risk_rules.hpp"
#include "hft/strategy/microprice_strategy.hpp"

namespace hft::app {

struct AppConfig {
    feed::FeedListenerConfig feed_cfg{};
    feed::BookConfig book_cfg{};
    strategy::StrategyConfig strategy_cfg{};
    risk::RiskConfig risk_cfg{};
    oms::OmsGatewayConfig oms_cfg{};
    common::CoreTopology cores{};
    double starting_equity{100'000.0};
    bool pin_threads{true};
    bool single_thread{false};
};

}  // namespace hft::app
