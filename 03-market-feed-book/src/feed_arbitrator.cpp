#include "hft/feed/feed_arbitrator.hpp"

namespace hft::feed {

FeedArbitrator::FeedArbitrator(common::SeqNum initial_expected_seq) noexcept
    : seen_bits_{},
      stats_{
          .highest_seq = (initial_expected_seq > 0 ? initial_expected_seq : 1) - 1,
          .expected_seq = initial_expected_seq > 0 ? initial_expected_seq : 1,
      } {}

void FeedArbitrator::reset(common::SeqNum initial_expected_seq) noexcept {
    seen_bits_.fill(0);
    stats_ = ArbitratorStats{};
    stats_.expected_seq = initial_expected_seq > 0 ? initial_expected_seq : 1;
    stats_.highest_seq = stats_.expected_seq - 1;
}

void FeedArbitrator::advance_window(common::SeqNum new_highest) noexcept {
    const common::SeqNum old = stats_.highest_seq;
    if (new_highest <= old) {
        return;
    }
    const common::SeqNum delta = new_highest - old;
    if (delta >= kWindowSize) {
        seen_bits_.fill(0);
        return;
    }
    for (common::SeqNum s = old + 1; s <= new_highest; ++s) {
        clear_bit(s);
    }
}

ArbitrateOutcome FeedArbitrator::on_packet(FeedSource src, common::SeqNum seq) noexcept {
    if (seq == 0) [[unlikely]] {
        ++stats_.out_of_window;
        return ArbitrateOutcome::kOutOfWindowDrop;
    }

    if (seq > stats_.highest_seq) {
        const bool in_order = (seq == stats_.expected_seq);
        if (!in_order) [[unlikely]] {
            ++stats_.gaps;
            stats_.last_gap_start = stats_.expected_seq;
            stats_.last_gap_end = seq - 1;
            stats_.missing_msgs += (seq - stats_.expected_seq);
        }

        advance_window(seq);
        set_bit(seq);
        stats_.highest_seq = seq;
        stats_.expected_seq = seq + 1;
        ++stats_.accepted;
        if (src == FeedSource::kFeedA) {
            ++stats_.a_wins;
        } else {
            ++stats_.b_wins;
        }
        return in_order ? ArbitrateOutcome::kAccepted : ArbitrateOutcome::kGapDetected;
    }

    if (stats_.highest_seq - seq >= kWindowSize) [[unlikely]] {
        ++stats_.out_of_window;
        return ArbitrateOutcome::kOutOfWindowDrop;
    }

    if (test_bit(seq)) [[likely]] {
        ++stats_.duplicates;
        return ArbitrateOutcome::kDuplicate;
    }

    set_bit(seq);
    ++stats_.recovered_late;
    ++stats_.accepted;
    if (src == FeedSource::kFeedA) {
        ++stats_.a_wins;
    } else {
        ++stats_.b_wins;
    }
    return ArbitrateOutcome::kRecoveredLate;
}

}  // namespace hft::feed
