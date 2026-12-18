#include "hft/strategy/microprice_strategy.hpp"

#include <vector>

#include "hft/common/testing.hpp"
#include "hft/feed/order_book.hpp"

using namespace hft::common;
using namespace hft::feed;
using namespace hft::strategy;

namespace {

MdMessage make_md(SeqNum seq, MdMsgType type, Side side, OrderId id,
                  double px, std::int64_t qty) noexcept {
    MdMessage m{};
    m.symbol_id = 1;
    m.seq_num = seq;
    m.timestamp_ns = seq * 1000;
    m.order_id = id;
    m.price_ticks = Price::from_double(px).raw;
    m.qty = qty;
    m.msg_type = type;
    m.side = side;
    return m;
}

}  // namespace

HFT_TEST("strategy_triggers_buy_sell_and_respects_filters") {
    StrategyConfig cfg;
    cfg.imbalance_threshold = 0.25;
    cfg.microprice_edge_ticks = 0.20;
    cfg.tick_size_ticks = 100;
    cfg.max_spread_ticks = 500;  // max 5 cents
    cfg.order_qty = 15;
    cfg.cooldown_ns = 1000;

    MicropriceImbalanceStrategy strat(cfg);
    OrderIntent intent;

    // 1. Balanced book -> no trigger
    BookSnapshot<5> balanced{};
    balanced.symbol_id = 1;
    balanced.valid = true;
    balanced.bid_depth = 1;
    balanced.ask_depth = 1;
    balanced.bids[0] = {Price::from_double(100.00).raw, 100};
    balanced.asks[0] = {Price::from_double(100.02).raw, 100};
    balanced.local_ts_ns = 1000;
    HFT_CHECK(!strat.evaluate(balanced, intent));
    HFT_CHECK(!intent.valid);

    // 2. Strong bid imbalance (300 vs 50) + spread 2 ticks -> Buy at best ask
    BookSnapshot<5> bid_skew = balanced;
    bid_skew.seq_num = 2;
    bid_skew.bids[0].qty = 300;
    bid_skew.asks[0].qty = 50;
    bid_skew.local_ts_ns = 2000;
    HFT_REQUIRE(strat.evaluate(bid_skew, intent));
    HFT_CHECK(intent.valid);
    HFT_CHECK(intent.side == Side::kBuy);
    HFT_CHECK(intent.price == Price::from_double(100.02));
    HFT_CHECK(intent.qty == Qty{15});

    // 3. Cooldown suppresses immediate next tick
    bid_skew.seq_num = 3;
    bid_skew.local_ts_ns = 2500;
    HFT_CHECK(!strat.evaluate(bid_skew, intent));

    // 4. Strong ask imbalance after cooldown -> Sell at best bid
    BookSnapshot<5> ask_skew = balanced;
    ask_skew.seq_num = 4;
    ask_skew.bids[0].qty = 40;
    ask_skew.asks[0].qty = 300;
    ask_skew.local_ts_ns = 4000;
    HFT_REQUIRE(strat.evaluate(ask_skew, intent));
    HFT_CHECK(intent.side == Side::kSell);
    HFT_CHECK(intent.price == Price::from_double(100.00));

    // 5. Spread exceeding max_spread_ticks -> suppressed
    BookSnapshot<5> wide = ask_skew;
    wide.asks[0].price_ticks = Price::from_double(100.10).raw;
    wide.local_ts_ns = 6000;
    HFT_CHECK(!strat.evaluate(wide, intent));
}

HFT_TEST("strategy_book_tick_replay") {
    MboOrderBook book;
    StrategyConfig cfg;
    cfg.imbalance_threshold = 0.30;
    cfg.microprice_edge_ticks = 0.25;
    cfg.tick_size_ticks = 100;
    cfg.max_spread_ticks = 1000;
    cfg.order_qty = 20;
    MicropriceImbalanceStrategy strat(cfg);

    const std::vector<MdMessage> stream{
        make_md(1, MdMsgType::kAddOrder, Side::kBuy, 1, 100.00, 100),
        make_md(2, MdMsgType::kAddOrder, Side::kSell, 2, 100.02, 100),   // balanced
        make_md(3, MdMsgType::kAddOrder, Side::kBuy, 3, 100.00, 300),    // bid heavy -> Buy
        make_md(4, MdMsgType::kCancelOrder, Side::kBuy, 3, 100.00, 0),   // back to balanced
        make_md(5, MdMsgType::kAddOrder, Side::kSell, 4, 100.02, 300),   // ask heavy -> Sell
    };

    std::vector<OrderIntent> emitted;
    for (const auto& md : stream) {
        HFT_REQUIRE(book.apply(md, md.timestamp_ns));
        OrderIntent intent;
        if (strat.evaluate(book.snapshot<5>(), intent)) {
            emitted.push_back(intent);
        }
    }

    HFT_REQUIRE(emitted.size() == 2);
    HFT_CHECK(emitted[0].side == Side::kBuy && emitted[0].source_seq == 3);
    HFT_CHECK(emitted[1].side == Side::kSell && emitted[1].source_seq == 5);
    HFT_CHECK(strat.ticks_evaluated() == 5);
    HFT_CHECK(strat.signals_emitted() == 2);
}

HFT_TEST_MAIN()
