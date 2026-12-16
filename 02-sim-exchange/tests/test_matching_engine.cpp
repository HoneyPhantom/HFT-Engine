#include "hft/exchange/matching_engine.hpp"

#include <vector>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::exchange;

namespace {

struct Capture {
    std::vector<ExecReport> execs;
    std::vector<MdMessage> mds;

    static void on_exec(void* ctx, const ExecReport& r) noexcept {
        static_cast<Capture*>(ctx)->execs.push_back(r);
    }
    static void on_md(void* ctx, const MdMessage& m) noexcept {
        static_cast<Capture*>(ctx)->mds.push_back(m);
    }

    EventSink sink() noexcept { return EventSink{this, &Capture::on_exec, &Capture::on_md}; }
};

ClientOrderMsg make_new(std::uint32_t client_id, OrderId cl_id, Side side,
                        double px, std::int64_t qty,
                        OrderType ot = OrderType::kLimit,
                        TimeInForce tif = TimeInForce::kDay) noexcept {
    ClientOrderMsg m{};
    m.symbol_id = 1;
    m.client_id = client_id;
    m.msg_type = ClientMsgType::kNewOrder;
    m.side = side;
    m.order_type = ot;
    m.tif = tif;
    m.cl_order_id = cl_id;
    m.price_ticks = Price::from_double(px).raw;
    m.qty = qty;
    return m;
}

ClientOrderMsg make_cancel(std::uint32_t client_id, OrderId cl_id, OrderId orig_id) noexcept {
    ClientOrderMsg m{};
    m.symbol_id = 1;
    m.client_id = client_id;
    m.msg_type = ClientMsgType::kCancelOrder;
    m.cl_order_id = cl_id;
    m.orig_cl_order_id = orig_id;
    return m;
}

ClientOrderMsg make_replace(std::uint32_t client_id, OrderId cl_id, OrderId orig_id,
                            double px, std::int64_t qty) noexcept {
    ClientOrderMsg m{};
    m.symbol_id = 1;
    m.client_id = client_id;
    m.msg_type = ClientMsgType::kReplaceOrder;
    m.cl_order_id = cl_id;
    m.orig_cl_order_id = orig_id;
    m.price_ticks = Price::from_double(px).raw;
    m.qty = qty;
    return m;
}

}  // namespace

HFT_TEST("matching_price_time_priority_and_partial_fills") {
    MatchingEngine eng;
    Capture cap;
    auto sink = cap.sink();

    eng.process_message(make_new(1, 10, Side::kSell, 100.00, 50), 1000, sink);
    eng.process_message(make_new(2, 11, Side::kSell, 100.00, 100), 1001, sink);
    eng.process_message(make_new(1, 12, Side::kSell, 100.05, 80), 1002, sink);

    Price ask_px;
    Qty ask_qty;
    HFT_REQUIRE(eng.best_ask(ask_px, ask_qty));
    HFT_CHECK(ask_px == Price::from_double(100.00));
    HFT_CHECK(ask_qty == Qty{150});

    cap.execs.clear();
    cap.mds.clear();

    eng.process_message(make_new(3, 100, Side::kBuy, 100.00, 90), 1003, sink);
    HFT_REQUIRE(cap.execs.size() == 5);
    HFT_CHECK(cap.execs[0].exec_type == ExecType::kAck);
    HFT_CHECK(cap.execs[1].cl_order_id == 100 && cap.execs[1].exec_type == ExecType::kPartialFill &&
              cap.execs[1].last_qty == 50 && cap.execs[1].leaves_qty == 40);
    HFT_CHECK(cap.execs[2].cl_order_id == 10 && cap.execs[2].client_id == 1 &&
              cap.execs[2].exec_type == ExecType::kFill && cap.execs[2].leaves_qty == 0);
    HFT_CHECK(cap.execs[3].cl_order_id == 100 && cap.execs[3].exec_type == ExecType::kFill &&
              cap.execs[3].last_qty == 40 && cap.execs[3].leaves_qty == 0);
    HFT_CHECK(cap.execs[4].cl_order_id == 11 && cap.execs[4].client_id == 2 &&
              cap.execs[4].exec_type == ExecType::kPartialFill && cap.execs[4].leaves_qty == 60);

    HFT_REQUIRE(eng.best_ask(ask_px, ask_qty));
    HFT_CHECK(ask_px == Price::from_double(100.00));
    HFT_CHECK(ask_qty == Qty{60});
    HFT_CHECK(eng.active_order_count() == 2);
}

HFT_TEST("matching_ioc_fok_market_and_rejects") {
    MatchingEngine eng;
    Capture cap;
    auto sink = cap.sink();

    eng.process_message(make_new(1, 1, Side::kBuy, 100.00, 0), 1, sink);
    HFT_CHECK(cap.execs.back().exec_type == ExecType::kRejected &&
              cap.execs.back().reject_reason == RejectReason::kInvalidQty);

    eng.process_message(make_new(1, 2, Side::kBuy, 100.005, 10), 2, sink);
    HFT_CHECK(cap.execs.back().exec_type == ExecType::kRejected &&
              cap.execs.back().reject_reason == RejectReason::kPriceOutOfRange);

    auto bad_sym = make_new(1, 3, Side::kBuy, 100.00, 10);
    bad_sym.symbol_id = 99;
    eng.process_message(bad_sym, 3, sink);
    HFT_CHECK(cap.execs.back().reject_reason == RejectReason::kUnknownSymbol);

    eng.process_message(make_new(1, 4, Side::kBuy, 0.0, 10, OrderType::kMarket, TimeInForce::kIoc), 4, sink);
    HFT_CHECK(cap.execs.back().reject_reason == RejectReason::kMarketEmpty);

    eng.process_message(make_new(1, 10, Side::kSell, 101.00, 40), 5, sink);
    eng.process_message(make_new(1, 10, Side::kSell, 101.00, 10), 6, sink);
    HFT_CHECK(cap.execs.back().reject_reason == RejectReason::kDuplicateOrderId);

    eng.process_message(make_new(2, 20, Side::kBuy, 101.00, 50, OrderType::kLimit, TimeInForce::kFok), 7, sink);
    HFT_CHECK(cap.execs.back().exec_type == ExecType::kRejected &&
              cap.execs.back().reject_reason == RejectReason::kFokCannotFill);
    HFT_CHECK(eng.active_order_count() == 1);

    cap.execs.clear();
    eng.process_message(make_new(2, 21, Side::kBuy, 101.00, 60, OrderType::kLimit, TimeInForce::kIoc), 8, sink);
    HFT_REQUIRE(cap.execs.size() == 4);
    HFT_CHECK(cap.execs[1].exec_type == ExecType::kPartialFill && cap.execs[1].last_qty == 40);
    HFT_CHECK(cap.execs[3].exec_type == ExecType::kCanceled && cap.execs[3].cl_order_id == 21);
    HFT_CHECK(eng.active_order_count() == 0);
}

HFT_TEST("matching_cancel_and_replace_priority") {
    MatchingEngine eng;
    Capture cap;
    auto sink = cap.sink();

    eng.process_message(make_new(1, 1, Side::kBuy, 99.50, 100), 1, sink);
    eng.process_message(make_new(2, 2, Side::kBuy, 99.50, 50), 2, sink);

    cap.execs.clear();
    eng.process_message(make_replace(1, 3, 1, 99.50, 60), 3, sink);
    HFT_REQUIRE(cap.execs.size() == 1);
    HFT_CHECK(cap.execs[0].exec_type == ExecType::kReplaced && cap.execs[0].leaves_qty == 60);

    cap.execs.clear();
    eng.process_message(make_new(3, 10, Side::kSell, 99.50, 60), 4, sink);
    HFT_CHECK(cap.execs[2].cl_order_id == 3 && cap.execs[2].exec_type == ExecType::kFill);

    eng.process_message(make_cancel(2, 99, 2), 5, sink);
    HFT_CHECK(cap.execs.back().exec_type == ExecType::kCanceled);
    HFT_CHECK(eng.active_order_count() == 0);

    eng.process_message(make_cancel(2, 100, 999), 6, sink);
    HFT_CHECK(cap.execs.back().exec_type == ExecType::kRejected &&
              cap.execs.back().reject_reason == RejectReason::kUnknownOrder);

    for (std::size_t i = 1; i < cap.mds.size(); ++i) {
        HFT_CHECK(cap.mds[i].seq_num == cap.mds[i - 1].seq_num + 1);
    }
}

HFT_TEST("flat_index_map_anti_clustering_and_churn") {
    struct ConstHash {
        std::size_t operator()(std::uint64_t) const noexcept { return 0x12345ULL; }
    };

    FlatIndexMap<std::uint64_t, ConstHash> map(32);
    for (std::uint64_t i = 1; i <= 24; ++i) {
        HFT_CHECK(map.insert(i, static_cast<std::uint32_t>(i * 10)));
    }
    HFT_CHECK(map.size() == 24);
    for (std::uint64_t i = 1; i <= 16; ++i) {
        HFT_CHECK(map.erase(i));
    }
    HFT_CHECK(map.size() == 8);
    for (std::uint64_t i = 25; i <= 40; ++i) {
        HFT_CHECK(map.insert(i, static_cast<std::uint32_t>(i * 10)));
    }
    for (std::uint64_t i = 17; i <= 40; ++i) {
        HFT_CHECK(map.find(i) == static_cast<std::uint32_t>(i * 10));
    }
    for (std::uint64_t i = 1; i <= 16; ++i) {
        HFT_CHECK(map.find(i) == kNullIdx);
    }

    FlatIndexMap<ClientOrderKey, ClientOrderKeyHasher> churn(64);
    for (std::uint64_t round = 0; round < 500; ++round) {
        for (std::uint64_t k = 1; k <= 40; ++k) {
            const ClientOrderKey key{round * 100 + k, static_cast<std::uint32_t>(k & 3U)};
            HFT_REQUIRE(churn.insert(key, static_cast<std::uint32_t>(k)));
            HFT_CHECK(churn.find(key) == static_cast<std::uint32_t>(k));
        }
        for (std::uint64_t k = 1; k <= 40; ++k) {
            const ClientOrderKey key{round * 100 + k, static_cast<std::uint32_t>(k & 3U)};
            HFT_REQUIRE(churn.erase(key));
            HFT_CHECK(churn.find(key) == kNullIdx);
        }
    }
    HFT_CHECK(churn.size() == 0);
}

HFT_TEST_MAIN()
