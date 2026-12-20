#include "hft/oms/drop_copy_reconciler.hpp"
#include "hft/oms/order_state_machine.hpp"
#include "hft/oms/wire_encoder.hpp"

#include <vector>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::oms;

namespace {

OrderIntent make_intent(Side side, double px, std::int64_t qty) noexcept {
    OrderIntent i{};
    i.price = Price::from_double(px);
    i.qty = Qty{qty};
    i.symbol_id = 1;
    i.side = side;
    i.order_type = OrderType::kLimit;
    i.tif = TimeInForce::kDay;
    i.valid = true;
    return i;
}

ExecReport make_exec(OrderId cl_id, OrderId exch_id, std::uint64_t exec_id,
                     ExecType type, Side side, double px,
                     std::int64_t last_qty, std::int64_t leaves_qty) noexcept {
    ExecReport r{};
    r.symbol_id = 1;
    r.client_id = 1;
    r.exec_type = type;
    r.side = side;
    r.seq_num = exec_id;
    r.exec_id = exec_id;
    r.cl_order_id = cl_id;
    r.exch_order_id = exch_id;
    r.last_price_ticks = Price::from_double(px).raw;
    r.last_qty = last_qty;
    r.leaves_qty = leaves_qty;
    return r;
}

}  // namespace

HFT_TEST("oms_state_machine_normal_and_out_of_order_fills") {
    OrderStateMachine sm(1024, 1);

    // 1. Normal lifecycle: PendingNew -> Open -> PartiallyFilled -> Filled
    HFT_REQUIRE(sm.submit_new(1, make_intent(Side::kBuy, 100.00, 100)));
    HFT_CHECK(sm.exposure().open_buy_qty == 100);
    HFT_CHECK(sm.exposure().active_order_count == 1);

    OrderRecord rec{};
    HFT_REQUIRE(sm.find_order(1, rec));
    HFT_CHECK(rec.state == OrderState::kPendingNew);

    HFT_CHECK(sm.on_exec_report(make_exec(1, 5001, 1, ExecType::kAck, Side::kBuy, 0.0, 0, 100)));
    HFT_REQUIRE(sm.find_order(1, rec));
    HFT_CHECK(rec.state == OrderState::kOpen && rec.exch_order_id == 5001);

    HFT_CHECK(sm.on_exec_report(make_exec(1, 5001, 2, ExecType::kPartialFill, Side::kBuy, 100.00, 40, 60)));
    HFT_REQUIRE(sm.find_order(1, rec));
    HFT_CHECK(rec.state == OrderState::kPartiallyFilled && rec.filled_qty == Qty{40} &&
              rec.leaves_qty == Qty{60});
    HFT_CHECK(sm.exposure().open_buy_qty == 60);

    HFT_CHECK(sm.on_exec_report(make_exec(1, 5001, 3, ExecType::kFill, Side::kBuy, 100.00, 60, 0)));
    HFT_REQUIRE(sm.find_order(1, rec));
    HFT_CHECK(rec.state == OrderState::kFilled && rec.filled_qty == Qty{100} &&
              rec.leaves_qty == Qty{0});
    HFT_CHECK(sm.exposure().open_buy_qty == 0);
    HFT_CHECK(sm.exposure().active_order_count == 0);

    // 2. Out-of-order fill arriving in PendingNew before late Ack
    HFT_REQUIRE(sm.submit_new(2, make_intent(Side::kSell, 100.50, 50)));
    HFT_CHECK(sm.exposure().open_sell_qty == 50);
    HFT_CHECK(sm.on_exec_report(make_exec(2, 5002, 4, ExecType::kFill, Side::kSell, 100.50, 50, 0)));
    HFT_CHECK(sm.out_of_order_fills() == 1);
    HFT_CHECK(sm.exposure().open_sell_qty == 0);

    // Late Ack must not regress Filled -> Open or resurrect exposure
    HFT_CHECK(sm.on_exec_report(make_exec(2, 5002, 5, ExecType::kAck, Side::kSell, 0.0, 0, 50)));
    HFT_REQUIRE(sm.find_order(2, rec));
    HFT_CHECK(rec.state == OrderState::kFilled);
    HFT_CHECK(sm.exposure().open_sell_qty == 0);
    HFT_CHECK(sm.exposure().active_order_count == 0);
}

HFT_TEST("oms_replace_cancel_reject_and_history_eviction") {
    OrderStateMachine sm(16384, 1);

    HFT_REQUIRE(sm.submit_new(10, make_intent(Side::kBuy, 100.00, 80)));
    HFT_CHECK(sm.on_exec_report(make_exec(10, 6001, 1, ExecType::kAck, Side::kBuy, 0.0, 0, 80)));

    // Replace 10 -> 11 for qty 120
    HFT_REQUIRE(sm.request_replace(10, 11, Price::from_double(100.10), Qty{120}));
    HFT_CHECK(sm.on_exec_report(make_exec(11, 6002, 2, ExecType::kReplaced, Side::kBuy, 100.10, 0, 120)));
    HFT_CHECK(sm.exposure().open_buy_qty == 120);

    OrderRecord rec{};
    HFT_CHECK(!sm.find_order(10, rec));
    HFT_REQUIRE(sm.find_order(11, rec));
    HFT_CHECK(rec.state == OrderState::kOpen && rec.price == Price::from_double(100.10));

    // PendingCancel rejected (e.g. race) -> reverts to Open
    HFT_REQUIRE(sm.request_cancel(11));
    auto rej = make_exec(11, 6002, 3, ExecType::kRejected, Side::kBuy, 0.0, 0, 0);
    rej.reject_reason = RejectReason::kUnknownOrder;
    HFT_CHECK(sm.on_exec_report(rej));
    HFT_REQUIRE(sm.find_order(11, rec));
    HFT_CHECK(rec.state == OrderState::kOpen);
    HFT_CHECK(sm.exposure().open_buy_qty == 120);

    // Valid cancel clears exposure
    HFT_CHECK(sm.request_cancel(11));
    HFT_CHECK(sm.on_exec_report(make_exec(11, 6002, 4, ExecType::kCanceled, Side::kBuy, 0.0, 0, 0)));
    HFT_CHECK(sm.exposure().open_buy_qty == 0);

    // Terminal history ring eviction over 6000 orders (> kTerminalHistory 4096)
    for (OrderId id = 1000; id < 7000; ++id) {
        HFT_REQUIRE(sm.submit_new(id, make_intent(Side::kBuy, 100.0, 10)));
        HFT_REQUIRE(sm.on_exec_report(make_exec(id, id, id, ExecType::kFill, Side::kBuy, 100.0, 10, 0)));
    }
    HFT_CHECK(sm.exposure().open_buy_qty == 0);
    HFT_CHECK(sm.exposure().active_order_count == 0);
}

HFT_TEST("oms_wire_encoder_and_drop_copy_reconciler_discrepancies") {
    ClientOrderMsg wire{};
    WireEncoder::encode_new_order(make_intent(Side::kBuy, 101.25, 25), 7, 99, 12345, wire);
    std::uint8_t buf[sizeof(ClientOrderMsg)]{};
    HFT_CHECK(WireEncoder::serialize(wire, buf));

    std::vector<Discrepancy> discrepancies;
    DiscrepancySink sink{
        &discrepancies,
        [](void* ctx, const Discrepancy& d) noexcept {
            static_cast<std::vector<Discrepancy>*>(ctx)->push_back(d);
        }};

    DropCopyReconciler rec(1024);

    // 1. Exact match (primary then drop-copy, then reversed order)
    const auto r1 = make_exec(1, 10, 1, ExecType::kFill, Side::kBuy, 100.00, 10, 0);
    auto r1_dc = r1;
    r1_dc.is_drop_copy = 1;
    HFT_CHECK(rec.on_primary_exec(r1, 1000, &sink));
    HFT_CHECK(rec.on_drop_copy_exec(r1_dc, 1050, &sink));

    const auto r2 = make_exec(2, 11, 2, ExecType::kFill, Side::kSell, 100.20, 20, 0);
    auto r2_dc = r2;
    r2_dc.is_drop_copy = 1;
    HFT_CHECK(rec.on_drop_copy_exec(r2_dc, 2000, &sink));
    HFT_CHECK(rec.on_primary_exec(r2, 2010, &sink));
    HFT_CHECK(rec.matched_count() == 2 && rec.total_discrepancies() == 0);

    // 2. Forced field mismatch (drop-copy qty differs from primary)
    const auto r3 = make_exec(3, 12, 3, ExecType::kFill, Side::kBuy, 100.00, 30, 0);
    auto r3_bad = r3;
    r3_bad.is_drop_copy = 1;
    r3_bad.last_qty = 29;
    HFT_CHECK(rec.on_primary_exec(r3, 3000, &sink));
    HFT_CHECK(!rec.on_drop_copy_exec(r3_bad, 3010, &sink));
    HFT_CHECK(rec.mismatch_count() == 1);

    // 3. Missing drop-copy & missing primary timeouts
    const auto r4 = make_exec(4, 13, 4, ExecType::kAck, Side::kBuy, 0.0, 0, 50);
    auto r5 = make_exec(5, 14, 5, ExecType::kAck, Side::kSell, 0.0, 0, 50);
    r5.is_drop_copy = 1;
    HFT_CHECK(rec.on_primary_exec(r4, 4000, &sink));
    HFT_CHECK(rec.on_drop_copy_exec(r5, 4500, &sink));
    HFT_CHECK(rec.audit_timeouts(10'000, 1'000, &sink) == 2);
    HFT_CHECK(rec.missing_drop_copy_count() == 1);
    HFT_CHECK(rec.missing_primary_count() == 1);
    HFT_CHECK(rec.unreconciled_count() == 0);
    HFT_REQUIRE(discrepancies.size() == 3);
    HFT_CHECK(discrepancies[0].type == DiscrepancyType::kFieldMismatch);
    HFT_CHECK(discrepancies[1].type == DiscrepancyType::kMissingDropCopy);
    HFT_CHECK(discrepancies[2].type == DiscrepancyType::kMissingPrimary);
}

HFT_TEST_MAIN()
