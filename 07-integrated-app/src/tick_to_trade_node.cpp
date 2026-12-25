#include "hft/app/tick_to_trade_node.hpp"

#include "hft/common/thread_utils.hpp"
#include "hft/telemetry/tsc_clock.hpp"

namespace hft::app {

TickToTradeNode::TickToTradeNode(const AppConfig& cfg,
                                 telemetry::AsyncLogger* logger) noexcept
    : cfg_(cfg),
      logger_(logger),
      clock_(&telemetry::TscClock::instance()),
      book_(cfg.book_cfg),
      strategy_(cfg.strategy_cfg),
      risk_(cfg.risk_cfg, cfg.starting_equity),
      oms_(cfg.oms_cfg),
      md_ring_(cfg.single_thread
                   ? nullptr
                   : std::make_unique<telemetry::ZeroCopySPSC<IngressMdEvent, kMdRingCapacity>>()),
      t2t_hist_(1, 10'000'000, 3) {}

TickToTradeNode::~TickToTradeNode() {
    stop();
    shutdown();
}

bool TickToTradeNode::init(int connect_timeout_ms) noexcept {
    shutdown();
    if (!listener_.init(cfg_.feed_cfg)) {
        return false;
    }
    if (!oms_.connect(connect_timeout_ms)) {
        listener_.close();
        return false;
    }
    if (logger_ != nullptr) {
        (void)logger_->try_logf(telemetry::LogLevel::kInfo,
                                "TickToTradeNode initialized feedA=%u feedB=%u order=%u mode=%s",
                                listener_.bound_port_a(),
                                listener_.bound_port_b(),
                                cfg_.oms_cfg.order_port,
                                cfg_.single_thread ? "single" : "dual");
    }
    return true;
}

void TickToTradeNode::shutdown() noexcept {
    oms_.disconnect();
    listener_.close();
}

void TickToTradeNode::start() noexcept {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    if (cfg_.single_thread) {
        hot_thread_ = std::thread([this]() noexcept { single_thread_loop(); });
    } else {
        feed_thread_ = std::thread([this]() noexcept { feed_loop(); });
        hot_thread_ = std::thread([this]() noexcept { hot_loop(); });
    }
}

void TickToTradeNode::stop() noexcept {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (feed_thread_.joinable()) {
        feed_thread_.join();
    }
    if (hot_thread_.joinable()) {
        hot_thread_.join();
    }
}

std::size_t TickToTradeNode::step_feed(int timeout_ms) noexcept {
    if (cfg_.single_thread || md_ring_ == nullptr) {
        feed::PacketSink sink{
            this,
            [](void* ctx, const common::MdMessage& msg, feed::FeedSource,
               feed::ArbitrateOutcome) noexcept {
                auto* self = static_cast<TickToTradeNode*>(ctx);
                self->process_md_event(msg, telemetry::TscClock::start_cycles());
            }};
        return listener_.poll_once(timeout_ms, sink);
    }

    struct FeedCtx {
        telemetry::ZeroCopySPSC<IngressMdEvent, kMdRingCapacity>* ring;
        std::atomic<std::uint64_t>* drops;
    } fctx{md_ring_.get(), &feed_drops_};

    feed::PacketSink sink{
        &fctx,
        [](void* ctx, const common::MdMessage& msg, feed::FeedSource src,
           feed::ArbitrateOutcome) noexcept {
            auto* fc = static_cast<FeedCtx*>(ctx);
            IngressMdEvent* slot = fc->ring->get_write_slot();
            if (slot == nullptr) [[unlikely]] {
                fc->drops->fetch_add(1, std::memory_order_relaxed);
                return;
            }
            slot->md = msg;
            slot->rx_cycles = telemetry::TscClock::start_cycles();
            slot->feed_src = static_cast<std::uint8_t>(src);
            fc->ring->commit_write();
        }};

    return listener_.poll_once(timeout_ms, sink);
}

std::size_t TickToTradeNode::step_hot() noexcept {
    std::size_t work = 0;
    if (md_ring_ != nullptr) {
        const IngressMdEvent* ev = nullptr;
        while ((ev = md_ring_->peek_read_slot()) != nullptr) {
            process_md_event(ev->md, ev->rx_cycles);
            md_ring_->commit_read();
            ++work;
        }
    }

    oms::OmsCallbacks cb{this, &TickToTradeNode::on_oms_exec, &TickToTradeNode::on_oms_discrepancy};
    work += oms_.poll_once(0, &cb);
    return work;
}

void TickToTradeNode::feed_loop() noexcept {
    if (cfg_.pin_threads) {
        (void)common::pin_thread(
            {cfg_.cores.hot_feed_core, common::ThreadPath::kHotRealtime, 0, 0});
    }
    std::uint32_t idle_spins = 0;
    while (running_.load(std::memory_order_acquire)) {
        if (step_feed(0) > 0) {
            idle_spins = 0;
        } else if (++idle_spins >= 128) {
            (void)step_feed(1);
            idle_spins = 0;
        } else {
            common::cpu_relax();
        }
    }
}

void TickToTradeNode::hot_loop() noexcept {
    if (cfg_.pin_threads) {
        (void)common::pin_thread(
            {cfg_.cores.hot_strategy_core, common::ThreadPath::kHotRealtime, 0, 0});
    }
    oms::OmsCallbacks cb{this, &TickToTradeNode::on_oms_exec, &TickToTradeNode::on_oms_discrepancy};
    std::uint32_t idle_spins = 0;
    std::uint32_t md_batches = 0;
    while (running_.load(std::memory_order_acquire)) {
        std::size_t md_work = 0;
        const IngressMdEvent* ev = nullptr;
        while ((ev = md_ring_->peek_read_slot()) != nullptr) {
            process_md_event(ev->md, ev->rx_cycles);
            md_ring_->commit_read();
            ++md_work;
        }
        if (md_work > 0) {
            idle_spins = 0;
            if (++md_batches >= 16) {
                md_batches = 0;
                (void)oms_.poll_once(0, &cb);
            }
        } else if (++idle_spins >= 2048) {
            idle_spins = 0;
            md_batches = 0;
            (void)oms_.poll_once(0, &cb);
        } else {
            common::cpu_relax();
        }
    }
    while (step_hot() > 0) {
    }
}

void TickToTradeNode::single_thread_loop() noexcept {
    if (cfg_.pin_threads) {
        (void)common::pin_thread(
            {cfg_.cores.hot_strategy_core, common::ThreadPath::kHotRealtime, 0, 0});
    }
    oms::OmsCallbacks cb{this, &TickToTradeNode::on_oms_exec, &TickToTradeNode::on_oms_discrepancy};
    feed::PacketSink sink{
        this,
        [](void* ctx, const common::MdMessage& msg, feed::FeedSource,
           feed::ArbitrateOutcome) noexcept {
            auto* self = static_cast<TickToTradeNode*>(ctx);
            self->process_md_event(msg, telemetry::TscClock::start_cycles());
        }};

    std::uint32_t idle_spins = 0;
    std::uint32_t md_batches = 0;
    while (running_.load(std::memory_order_acquire)) {
        const std::size_t md_work = listener_.poll_once(0, sink);
        if (md_work > 0) {
            idle_spins = 0;
            if (++md_batches >= 16) {
                md_batches = 0;
                (void)oms_.poll_once(0, &cb);
            }
        } else if (++idle_spins >= 2048) {
            idle_spins = 0;
            md_batches = 0;
            (void)oms_.poll_once(0, &cb);
        } else {
            common::cpu_relax();
        }
    }
    while (listener_.poll_once(0, sink) > 0 || oms_.poll_once(0, &cb) > 0) {
    }
}

void TickToTradeNode::process_md_event(const common::MdMessage& md,
                                       std::uint64_t rx_cycles) noexcept {
    const common::TimestampNs rx_ns = clock_->cycles_to_ns(rx_cycles);

    if (!book_.apply_validated(md, rx_ns) || !book_.last_top_changed()) {
        return;
    }

    const auto snap = book_.snapshot<5>();
    risk_.on_market_update(snap);

    common::OrderIntent intent{};
    if (!strategy_.evaluate(snap, intent)) {
        return;
    }

    const auto& exp = oms_.exposure();
    const common::RiskDecision decision =
        risk_.evaluate(intent, snap, exp.open_buy_qty, exp.open_sell_qty);
    if (!decision.is_approved()) {
        if (logger_ != nullptr) {
            (void)logger_->try_log_event(
                telemetry::LogLevel::kWarn,
                telemetry::LogKind::kRiskReject,
                0, 0, intent.qty.raw,
                static_cast<std::uint32_t>(decision.reason),
                static_cast<std::uint8_t>(intent.side));
        }
        return;
    }

    intent.qty = decision.approved_qty;
    common::OrderId cl_id = 0;
    if (oms_.submit_order(intent, cl_id, rx_ns)) [[likely]] {
        const std::uint64_t tx_cycles = telemetry::TscClock::stop_cycles();
        const std::uint64_t delta =
            tx_cycles >= rx_cycles ? (tx_cycles - rx_cycles) : 0;
        t2t_hist_.record(clock_->cycles_to_ns(delta));
        orders_sent_.fetch_add(1, std::memory_order_relaxed);

        if (logger_ != nullptr) {
            (void)logger_->try_log_event(
                telemetry::LogLevel::kInfo,
                telemetry::LogKind::kOrderSent,
                cl_id,
                static_cast<std::uint64_t>(intent.price.raw),
                intent.qty.raw,
                0,
                static_cast<std::uint8_t>(intent.side));
        }
    }
}

void TickToTradeNode::on_oms_exec(void* ctx, const common::ExecReport& rep) noexcept {
    auto* self = static_cast<TickToTradeNode*>(ctx);
    self->risk_.on_exec_report(rep);
}

void TickToTradeNode::on_oms_discrepancy(void* ctx, const oms::Discrepancy& d) noexcept {
    auto* self = static_cast<TickToTradeNode*>(ctx);
    if (self->logger_ != nullptr) {
        (void)self->logger_->try_log_event(
            telemetry::LogLevel::kError,
            telemetry::LogKind::kDiscrepancy,
            d.exec_id,
            d.cl_order_id,
            0,
            static_cast<std::uint32_t>(d.type),
            0);
    }
}

}  // namespace hft::app
