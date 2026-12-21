#include "hft/exchange/sim_exchange.hpp"
#include "hft/oms/oms_gateway.hpp"
#include "hft/risk/risk_engine.hpp"

#include <chrono>
#include <thread>
#include <vector>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::exchange;
using namespace hft::oms;
using namespace hft::risk;

namespace {

OrderIntent make_intent(Side side, double px, std::int64_t qty,
                        TimeInForce tif = TimeInForce::kDay) noexcept {
    OrderIntent i{};
    i.signal_ts_ns = 1'000'000ULL;
    i.price = Price::from_double(px);
    i.qty = Qty{qty};
    i.symbol_id = 1;
    i.strategy_id = 1;
    i.side = side;
    i.order_type = OrderType::kLimit;
    i.tif = tif;
    i.valid = true;
    return i;
}

template <typename Pred>
bool wait_until(Pred&& pred, int timeout_ms, OmsGateway& a, OmsGateway& b,
                OmsCallbacks* cb_a = nullptr, OmsCallbacks* cb_b = nullptr) noexcept {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        (void)a.poll_once(1, cb_a);
        (void)b.poll_once(1, cb_b);
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pred();
}

}  // namespace

HFT_TEST("oms_gateway_live_sim_exchange_disconnect_rejects_and_discrepancy") {
    SimExchangeConfig ecfg;
    ecfg.order_port = 0;
    ecfg.drop_copy_port = 0;
    ecfg.feed_a = FeedEndpoint{"127.0.0.1", 0, "127.0.0.1", 1};
    ecfg.feed_b = FeedEndpoint{"127.0.0.1", 0, "127.0.0.1", 1};

    SimExchange exch(ecfg);
    HFT_REQUIRE(exch.init());
    exch.start();

    OmsGatewayConfig maker_cfg;
    maker_cfg.order_port = exch.order_port();
    maker_cfg.drop_copy_port = exch.drop_copy_port();
    maker_cfg.client_id = 1;
    maker_cfg.reconcile_timeout_ns = 0;

    OmsGatewayConfig taker_cfg = maker_cfg;
    taker_cfg.client_id = 2;

    OmsGateway maker(maker_cfg);
    OmsGateway taker(taker_cfg);
    HFT_REQUIRE(maker.connect(1000));
    HFT_REQUIRE(taker.connect(1000));

    RiskConfig rcfg;
    rcfg.max_orders_per_sec = 0;
    rcfg.require_market_ref = false;
    RiskEngine taker_risk(rcfg, 100'000.0);

    struct TakerCtx {
        RiskEngine* risk;
        std::vector<ExecReport> execs;
        std::vector<Discrepancy> discrepancies;
    } tctx{&taker_risk, {}, {}};

    OmsCallbacks taker_cb{
        &tctx,
        [](void* ctx, const ExecReport& rep) noexcept {
            auto* c = static_cast<TakerCtx*>(ctx);
            c->execs.push_back(rep);
            c->risk->on_exec_report(rep);
        },
        [](void* ctx, const Discrepancy& d) noexcept {
            static_cast<TakerCtx*>(ctx)->discrepancies.push_back(d);
        }};

    // 1. Maker rests 100 @ 100.50; Taker partially fills 40, then cancels/rejects
    OrderId m_id = 0;
    HFT_REQUIRE(maker.submit_order(make_intent(Side::kSell, 100.50, 100), m_id));
    HFT_CHECK(maker.exposure().open_sell_qty == 100);
    HFT_REQUIRE(wait_until([&]() {
        OrderRecord rec{};
        return maker.state_machine().find_order(m_id, rec) && rec.state == OrderState::kOpen;
    }, 1000, maker, taker, nullptr, &taker_cb));

    OrderId t_id = 0;
    HFT_REQUIRE(taker.submit_order(make_intent(Side::kBuy, 100.50, 40), t_id));
    HFT_REQUIRE(wait_until([&]() {
        return taker.reconciler().matched_count() >= 2 &&
               maker.reconciler().matched_count() >= 2;
    }, 1000, maker, taker, nullptr, &taker_cb));

    OrderRecord m_rec{};
    OrderRecord t_rec{};
    HFT_REQUIRE(maker.state_machine().find_order(m_id, m_rec));
    HFT_REQUIRE(taker.state_machine().find_order(t_id, t_rec));
    HFT_CHECK(m_rec.state == OrderState::kPartiallyFilled && m_rec.leaves_qty == Qty{60});
    HFT_CHECK(t_rec.state == OrderState::kFilled && t_rec.leaves_qty == Qty{0});
    HFT_CHECK(maker.exposure().open_sell_qty == 60);
    HFT_CHECK(taker.exposure().open_buy_qty == 0);
    HFT_CHECK(taker_risk.portfolio().net_position == 40);

    // 2. Submit exchange-rejected order (off-tick price 100.005)
    OrderId bad_id = 0;
    HFT_REQUIRE(taker.submit_order(make_intent(Side::kBuy, 100.005, 10), bad_id));
    HFT_REQUIRE(wait_until([&]() {
        return taker.reconciler().matched_count() >= 3;
    }, 1000, maker, taker, nullptr, &taker_cb));
    HFT_REQUIRE(taker.state_machine().find_order(bad_id, t_rec));
    HFT_CHECK(t_rec.state == OrderState::kRejected);
    HFT_CHECK(taker.exposure().open_buy_qty == 0);

    // 3. Simulate TCP disconnect and reconnect on Taker gateway
    taker.disconnect();
    HFT_CHECK(!taker.is_order_connected());
    HFT_REQUIRE(taker.connect(1000));
    HFT_CHECK(taker.is_order_connected());
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

    OrderId t_id2 = 0;
    HFT_REQUIRE(taker.submit_order(make_intent(Side::kBuy, 100.50, 60), t_id2));
    HFT_REQUIRE(wait_until([&]() {
        return taker.reconciler().matched_count() >= 5 &&
               maker.reconciler().matched_count() >= 3;
    }, 1000, maker, taker, nullptr, &taker_cb));

    HFT_CHECK(maker.exposure().open_sell_qty == 0);
    HFT_CHECK(taker_risk.portfolio().net_position == 100);
    HFT_CHECK(maker.reconciler().total_discrepancies() == 0);
    HFT_CHECK(taker.reconciler().total_discrepancies() == 0);

    // 4. Forced drop-copy discrepancy injection
    ExecReport fake_primary = tctx.execs.back();
    fake_primary.exec_id = 999'999ULL;
    ExecReport fake_dc = fake_primary;
    fake_dc.is_drop_copy = 1;
    fake_dc.last_qty += 5;

    DiscrepancySink dsink{
        &tctx,
        [](void* ctx, const Discrepancy& d) noexcept {
            static_cast<TakerCtx*>(ctx)->discrepancies.push_back(d);
        }};
    HFT_CHECK(taker.reconciler().on_primary_exec(fake_primary, 1000, &dsink));
    HFT_CHECK(!taker.reconciler().on_drop_copy_exec(fake_dc, 1001, &dsink));
    HFT_CHECK(taker.reconciler().mismatch_count() == 1);
    HFT_REQUIRE(tctx.discrepancies.size() == 1);
    HFT_CHECK(tctx.discrepancies[0].type == DiscrepancyType::kFieldMismatch);

    maker.disconnect();
    taker.disconnect();
    exch.stop();
}

HFT_TEST_MAIN()
