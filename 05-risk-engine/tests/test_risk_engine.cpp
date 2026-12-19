#include "hft/risk/risk_engine.hpp"

#include <cmath>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::risk;

namespace {

OrderIntent make_intent(Side side, double px, std::int64_t qty,
                        TimestampNs ts_ns, std::uint32_t strat_id = 1,
                        OrderType ot = OrderType::kLimit) noexcept {
    OrderIntent i{};
    i.signal_ts_ns = ts_ns;
    i.price = Price::from_double(px);
    i.qty = Qty{qty};
    i.symbol_id = 1;
    i.strategy_id = strat_id;
    i.side = side;
    i.order_type = ot;
    i.tif = TimeInForce::kIoc;
    i.valid = true;
    return i;
}

MarketView make_market(double bid, double ask, TimestampNs ts_ns) noexcept {
    MarketView m;
    m.best_bid_ticks = Price::from_double(bid).raw;
    m.best_ask_ticks = Price::from_double(ask).raw;
    m.last_trade_ticks = Price::from_double(0.5 * (bid + ask)).raw;
    m.timestamp_ns = ts_ns;
    m.book_valid = true;
    return m;
}

}  // namespace

HFT_TEST("risk_kill_switch_stale_price_and_collar") {
    RiskConfig cfg;
    cfg.max_market_age_ns = 1'000'000ULL;  // 1 ms
    cfg.max_price_collar_pct = 0.05;
    cfg.max_orders_per_sec = 1000;

    RiskEngine risk(cfg, 100'000.0);
    const auto mkt = make_market(99.95, 100.05, 10'000'000ULL);

    // 1. Valid order
    auto d = risk.evaluate(make_intent(Side::kBuy, 100.05, 10, 10'500'000ULL), mkt);
    HFT_CHECK(d.status == RiskStatus::kApproved && d.approved_qty == Qty{10});

    // 2. Stale market data (> 1ms old)
    d = risk.evaluate(make_intent(Side::kBuy, 100.05, 10, 12'000'000ULL), mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kStaleMarketData);

    // 3. Missing market reference
    MarketView empty_mkt{};
    d = risk.evaluate(make_intent(Side::kBuy, 100.00, 10, 10'500'000ULL), empty_mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kMissingMarketRef);

    // 4. Fat-finger / price collar breach (> 5% from 100.00)
    d = risk.evaluate(make_intent(Side::kBuy, 106.00, 10, 10'500'000ULL), mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kPriceCollarBreach);

    // 5. Invalid qty & price
    d = risk.evaluate(make_intent(Side::kBuy, 100.00, 0, 10'500'000ULL), mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kInvalidQty);
    d = risk.evaluate(make_intent(Side::kBuy, 0.0, 10, 10'500'000ULL), mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kInvalidPrice);

    // 6. Kill switch active blocks orders, allows cancel by default
    risk.activate_kill_switch(10'500'000ULL);
    d = risk.evaluate(make_intent(Side::kBuy, 100.00, 10, 10'500'000ULL), mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kKillSwitchActive);
    HFT_CHECK(risk.evaluate_cancel(10'500'000ULL).is_approved());

    risk.reset_kill_switch();
    d = risk.evaluate(make_intent(Side::kBuy, 100.00, 10, 10'600'000ULL), mkt);
    HFT_CHECK(d.is_approved());
}

HFT_TEST("risk_token_bucket_burst_rate_limit") {
    RiskConfig cfg;
    cfg.max_orders_per_sec = 5;
    cfg.max_price_collar_pct = 0.0;
    cfg.require_market_ref = false;

    RiskEngine risk(cfg);
    const auto mkt = make_market(100.0, 100.0, 1'000'000'000ULL);

    // 5 burst orders at same timestamp succeed; 6th rejects
    for (int i = 0; i < 5; ++i) {
        const auto d = risk.evaluate(make_intent(Side::kBuy, 100.0, 1, 1'000'000'000ULL), mkt);
        HFT_CHECK(d.is_approved());
    }
    auto d6 = risk.evaluate(make_intent(Side::kBuy, 100.0, 1, 1'000'000'000ULL), mkt);
    HFT_CHECK(d6.is_rejected() && d6.reason == RiskRejectReason::kRateLimitExceeded);

    // Different strategy_id has independent bucket
    auto d_other = risk.evaluate(make_intent(Side::kBuy, 100.0, 1, 1'000'000'000ULL, 2), mkt);
    HFT_CHECK(d_other.is_approved());

    // After 200ms (= 1 token at 5/sec), 1 order allowed again
    auto d_refill = risk.evaluate(make_intent(Side::kBuy, 100.0, 1, 1'200'000'000ULL), mkt);
    HFT_CHECK(d_refill.is_approved());
}

HFT_TEST("risk_clamping_notional_position_and_reducing_bypass") {
    RiskConfig cfg;
    cfg.max_order_qty = 100;
    cfg.max_order_notional = 8'000.0;  // @ $100 -> max 80 shares
    cfg.max_abs_position = 120;
    cfg.max_gross_notional = 15'000.0;
    cfg.max_orders_per_sec = 0;
    cfg.allow_qty_clamping = true;

    RiskEngine risk(cfg);
    const auto mkt = make_market(99.90, 100.10, 1000);

    // 1. Clamped by max_order_notional (80 shares @ $100)
    auto d = risk.evaluate(make_intent(Side::kBuy, 100.00, 150, 1000), mkt);
    HFT_CHECK(d.is_clamped() && d.reason == RiskRejectReason::kMaxOrderNotional &&
              d.approved_qty == Qty{80});

    // 2. Fill 80 long -> position is +80, plus 20 open buy -> working base 100 -> headroom 20
    risk.on_fill(Side::kBuy, Price::from_double(100.00), Qty{80}, 1100);
    d = risk.evaluate(make_intent(Side::kBuy, 100.00, 50, 1200), mkt, /*open_buy=*/20, 0);
    HFT_CHECK(d.is_clamped() && d.reason == RiskRejectReason::kMaxPositionBreach &&
              d.approved_qty == Qty{20});

    // 3. Risk-reducing Sell 80 bypasses position/gross breach even if clamp enabled
    d = risk.evaluate(make_intent(Side::kSell, 100.00, 80, 1300), mkt);
    HFT_CHECK(d.status == RiskStatus::kApproved && d.approved_qty == Qty{80});

    // 4. Reject mode (allow_qty_clamping = false)
    cfg.allow_qty_clamping = false;
    risk.update_config(cfg);
    d = risk.evaluate(make_intent(Side::kBuy, 100.00, 60, 1400), mkt);
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kMaxPositionBreach);
}

HFT_TEST("risk_portfolio_pnl_flip_and_drawdown_breaker") {
    RiskConfig cfg;
    cfg.max_daily_loss = 2'000.0;
    cfg.max_drawdown = 1'500.0;
    cfg.max_orders_per_sec = 0;

    RiskEngine risk(cfg, 100'000.0);

    // Buy 100 @ 100.00
    risk.on_fill(Side::kBuy, Price::from_double(100.00), Qty{100}, 1000);
    // Mark rises to 110.00 -> unrealized = +1000, peak_equity = 101,000
    risk.on_market_update(make_market(110.00, 110.00, 2000), 2000);
    HFT_CHECK(std::abs(risk.portfolio().unrealized_pnl - 1000.0) < 1e-6);
    HFT_CHECK(std::abs(risk.portfolio().peak_equity - 101'000.0) < 1e-6);
    HFT_CHECK(!risk.is_circuit_breaker_tripped());

    // Sell 150 @ 105.00 -> closes 100 (+500 realized), flips to -50 short @ 105.00
    ExecReport rep{};
    rep.exec_type = ExecType::kFill;
    rep.side = Side::kSell;
    rep.last_price_ticks = Price::from_double(105.00).raw;
    rep.last_qty = 150;
    rep.transact_ts_ns = 3000;
    risk.on_exec_report(rep);

    HFT_CHECK(risk.portfolio().net_position == -50);
    HFT_CHECK(std::abs(risk.portfolio().avg_entry_price - 105.00) < 1e-6);
    HFT_CHECK(std::abs(risk.portfolio().realized_pnl - 500.0) < 1e-6);

    // Price spikes to 130.00 against -50 short -> unrealized = -1250, daily_pnl = -750,
    // equity = 99,250, drawdown = 101,000 - 99,250 = 1,750 >= 1,500 -> breaker trips!
    risk.on_market_update(make_market(130.00, 130.00, 4000), 4000);
    HFT_CHECK(risk.is_circuit_breaker_tripped());
    HFT_CHECK(risk.breaker().trip_reason == RiskRejectReason::kMaxDrawdownBreach);

    auto d = risk.evaluate(make_intent(Side::kBuy, 130.00, 10, 5000),
                           make_market(130.00, 130.00, 5000));
    HFT_CHECK(d.is_rejected() && d.reason == RiskRejectReason::kCircuitBreakerTripped);
}

HFT_TEST_MAIN()
