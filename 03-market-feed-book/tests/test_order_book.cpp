#include "hft/feed/order_book.hpp"

#include <cmath>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::feed;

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

HFT_TEST("mbo_book_bbo_microprice_ofi_and_snapshot") {
    MboOrderBook book;

    // 1. Add Bid 100 @ 100.00 -> OFI += 100
    HFT_CHECK(book.apply(make_md(1, MdMsgType::kAddOrder, Side::kBuy, 1, 100.00, 100)));
    HFT_CHECK(book.ofi() == 100);

    // 2. Add Ask 300 @ 100.20 -> OFI -= 300 (total -200)
    HFT_CHECK(book.apply(make_md(2, MdMsgType::kAddOrder, Side::kSell, 2, 100.20, 300)));
    HFT_CHECK(book.ofi() == -200);
    HFT_CHECK(book.spread_ticks() == Price::from_ticks(2000).raw);
    HFT_CHECK(std::abs(book.mid_price() - 100.10) < 1e-6);

    // Microprice = (100 * 100.20 + 300 * 100.00) / 400 = 100.05
    HFT_CHECK(std::abs(book.micro_price() - 100.05) < 1e-6);
    HFT_CHECK(std::abs(book.book_imbalance(1) - (-0.5)) < 1e-6);

    // 3. Improve best bid to 100.05 qty 50 -> OFI += 50 (total -150)
    HFT_CHECK(book.apply(make_md(3, MdMsgType::kAddOrder, Side::kBuy, 3, 100.05, 50)));
    HFT_CHECK(book.last_ofi_delta() == 50);
    HFT_CHECK(book.ofi() == -150);

    // 4. Modify top bid qty 50 -> 80 -> OFI += 30 (total -120)
    HFT_CHECK(book.apply(make_md(4, MdMsgType::kModifyOrder, Side::kBuy, 3, 100.05, 80)));
    HFT_CHECK(book.last_ofi_delta() == 30);
    HFT_CHECK(book.ofi() == -120);

    // 5. Cancel top bid 100.05 -> best bid reverts to 100.00 -> OFI -= 80 (total -200)
    HFT_CHECK(book.apply(make_md(5, MdMsgType::kCancelOrder, Side::kBuy, 3, 100.05, 0)));
    HFT_CHECK(book.last_ofi_delta() == -80);
    HFT_CHECK(book.ofi() == -200);

    // 6. Add second ask level at 100.30 qty 200 -> BBO unchanged -> OFI delta = 0
    HFT_CHECK(book.apply(make_md(6, MdMsgType::kAddOrder, Side::kSell, 4, 100.30, 200)));
    HFT_CHECK(book.last_ofi_delta() == 0);

    // 7. Trade print updates last trade & volume without changing OFI
    HFT_CHECK(book.apply(make_md(7, MdMsgType::kTrade, Side::kBuy, 2, 100.20, 40)));
    HFT_CHECK(book.total_volume() == 40);
    HFT_CHECK(book.last_trade_qty() == 40);

    const auto snap = book.snapshot<5>();
    HFT_REQUIRE(snap.has_bbo());
    HFT_CHECK(snap.bid_depth == 1 && snap.ask_depth == 2);
    HFT_CHECK(snap.bids[0].price_ticks == Price::from_double(100.00).raw && snap.bids[0].qty == 100);
    HFT_CHECK(snap.asks[0].price_ticks == Price::from_double(100.20).raw && snap.asks[0].qty == 300);
    HFT_CHECK(snap.asks[1].price_ticks == Price::from_double(100.30).raw && snap.asks[1].qty == 200);
}

HFT_TEST("mbo_book_lookup_and_clear") {
    MboOrderBook book;
    HFT_CHECK(book.apply(make_md(1, MdMsgType::kAddOrder, Side::kBuy, 9001, 101.00, 25)));
    MboOrder found{};
    HFT_REQUIRE(book.find_order(9001, found));
    HFT_CHECK(found.qty == 25 && found.price_ticks == Price::from_double(101.00).raw);

    // Price change via modify
    HFT_CHECK(book.apply(make_md(2, MdMsgType::kModifyOrder, Side::kBuy, 9001, 101.10, 35)));
    HFT_REQUIRE(book.find_order(9001, found));
    HFT_CHECK(found.qty == 35 && found.price_ticks == Price::from_double(101.10).raw);

    Price bp;
    Qty bq;
    HFT_REQUIRE(book.best_bid(bp, bq));
    HFT_CHECK(bp == Price::from_double(101.10) && bq == Qty{35});

    HFT_CHECK(book.apply(make_md(3, MdMsgType::kBookClear, Side::kBuy, 0, 0.0, 0)));
    HFT_CHECK(book.active_order_count() == 0);
    HFT_CHECK(!book.best_bid(bp, bq));
}

HFT_TEST_MAIN()
