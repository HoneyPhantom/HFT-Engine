#include "hft/feed/feed_arbitrator.hpp"
#include "hft/feed/order_book.hpp"
#include "hft/feed/pcap_replay.hpp"
#include "hft/feed/zero_copy_decoder.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

#include "hft/common/testing.hpp"

using namespace hft::common;
using namespace hft::feed;

HFT_TEST("zero_copy_decoder_single_batch_and_errors") {
    MdMessage src{};
    src.symbol_id = 1;
    src.seq_num = 7;
    src.order_id = 42;
    src.price_ticks = Price::from_double(100.25).raw;
    src.qty = 50;
    src.msg_type = MdMsgType::kAddOrder;
    src.side = Side::kBuy;

    std::uint8_t buf[sizeof(MdMessage) * 2]{};
    std::memcpy(buf, &src, sizeof(src));
    src.seq_num = 8;
    std::memcpy(buf + sizeof(MdMessage), &src, sizeof(src));

    MdMessage decoded{};
    HFT_CHECK(ZeroCopyDecoder::decode(std::span<const std::uint8_t>(buf, 10), decoded) ==
              DecodeStatus::kTruncated);
    HFT_CHECK(ZeroCopyDecoder::decode(std::span<const std::uint8_t>(buf, sizeof(MdMessage)), decoded) ==
              DecodeStatus::kOk);
    HFT_CHECK(decoded.seq_num == 7 && decoded.order_id == 42);

    std::vector<MdMessage> batch;
    std::uint64_t bad = 0;
    const std::size_t n = ZeroCopyDecoder::decode_batch(
        std::span<const std::uint8_t>(buf, sizeof(buf)),
        [&](const MdMessage& m) { batch.push_back(m); }, &bad);
    HFT_CHECK(n == 2 && bad == 0 && batch.size() == 2 && batch[1].seq_num == 8);

    buf[0] ^= 0xFF;
    HFT_CHECK(ZeroCopyDecoder::decode(std::span<const std::uint8_t>(buf, sizeof(MdMessage)), decoded) ==
              DecodeStatus::kBadMagic);
}

HFT_TEST("feed_arbitrator_dedup_recovery_and_gaps") {
    FeedArbitrator arb(1);

    HFT_CHECK(arb.on_packet(FeedSource::kFeedA, 1) == ArbitrateOutcome::kAccepted);
    HFT_CHECK(arb.on_packet(FeedSource::kFeedB, 1) == ArbitrateOutcome::kDuplicate);

    // Feed A drops seq 2, delivers seq 3 -> gap detected; Feed B delivers seq 2 late -> recovered
    HFT_CHECK(arb.on_packet(FeedSource::kFeedA, 3) == ArbitrateOutcome::kGapDetected);
    HFT_CHECK(arb.stats().gaps == 1);
    HFT_CHECK(arb.stats().last_gap_start == 2 && arb.stats().last_gap_end == 2);

    HFT_CHECK(arb.on_packet(FeedSource::kFeedB, 2) == ArbitrateOutcome::kRecoveredLate);
    HFT_CHECK(arb.on_packet(FeedSource::kFeedB, 2) == ArbitrateOutcome::kDuplicate);
    HFT_CHECK(arb.on_packet(FeedSource::kFeedB, 3) == ArbitrateOutcome::kDuplicate);
    HFT_CHECK(arb.stats().recovered_late == 1);
    HFT_CHECK(arb.stats().duplicates == 3);

    // Advance past 256-seq window and verify out-of-window drops
    for (SeqNum s = 4; s <= 400; ++s) {
        HFT_CHECK(arb.on_packet(FeedSource::kFeedB, s) == ArbitrateOutcome::kAccepted);
        HFT_CHECK(arb.on_packet(FeedSource::kFeedA, s) == ArbitrateOutcome::kDuplicate);
    }
    HFT_CHECK(arb.on_packet(FeedSource::kFeedA, 50) == ArbitrateOutcome::kOutOfWindowDrop);
    HFT_CHECK(arb.stats().accepted == 400);
}

HFT_TEST("pcap_record_and_replay_into_order_book") {
    const char* path = "/tmp/hft_phase3_test.pcap";
    {
        PcapWriter writer;
        HFT_REQUIRE(writer.open(path, true));

        MdMessage m1{};
        m1.symbol_id = 1;
        m1.seq_num = 1;
        m1.order_id = 1;
        m1.price_ticks = Price::from_double(100.00).raw;
        m1.qty = 100;
        m1.msg_type = MdMsgType::kAddOrder;
        m1.side = Side::kBuy;
        HFT_CHECK(writer.write_packet(m1, 1'000'000ULL));

        MdMessage m2 = m1;
        m2.seq_num = 2;
        m2.order_id = 2;
        m2.price_ticks = Price::from_double(100.10).raw;
        m2.qty = 50;
        m2.side = Side::kSell;
        HFT_CHECK(writer.write_packet(m2, 2'000'000ULL));
    }

    PcapReader reader;
    HFT_REQUIRE(reader.open(path));
    MboOrderBook book;
    const std::size_t count = reader.replay_all(
        [&](const MdMessage& msg, std::uint64_t ts) { (void)book.apply(msg, ts); });
    reader.close();
    std::remove(path);

    HFT_CHECK(count == 2);
    const auto snap = book.snapshot<5>();
    HFT_REQUIRE(snap.has_bbo());
    HFT_CHECK(snap.bids[0].price_ticks == Price::from_double(100.00).raw);
    HFT_CHECK(snap.bids[0].qty == 100);
    HFT_CHECK(snap.asks[0].price_ticks == Price::from_double(100.10).raw);
    HFT_CHECK(snap.asks[0].qty == 50);
}

HFT_TEST_MAIN()
