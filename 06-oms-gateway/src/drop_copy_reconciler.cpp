#include "hft/oms/drop_copy_reconciler.hpp"

#include <bit>

namespace hft::oms {

namespace {

std::size_t next_pow2_at_least_8(std::size_t n) noexcept {
    return n <= 8 ? 8 : std::bit_ceil(n);
}

}  // namespace

DropCopyReconciler::DropCopyReconciler(std::size_t capacity) noexcept
    : pool_(capacity),
      map_(next_pow2_at_least_8(capacity * 2)) {}

void DropCopyReconciler::reset() noexcept {
    pool_.reset();
    map_.clear();
    pending_head_ = common::kNullIdx;
    pending_tail_ = common::kNullIdx;
    matched_count_ = 0;
    mismatch_count_ = 0;
    missing_drop_copy_count_ = 0;
    missing_primary_count_ = 0;
    duplicate_count_ = 0;
}

bool DropCopyReconciler::reports_match(const common::ExecReport& a,
                                       const common::ExecReport& b) noexcept {
    return a.symbol_id == b.symbol_id &&
           a.client_id == b.client_id &&
           a.exec_type == b.exec_type &&
           a.reject_reason == b.reject_reason &&
           a.side == b.side &&
           a.seq_num == b.seq_num &&
           a.exec_id == b.exec_id &&
           a.cl_order_id == b.cl_order_id &&
           a.exch_order_id == b.exch_order_id &&
           a.last_price_ticks == b.last_price_ticks &&
           a.last_qty == b.last_qty &&
           a.leaves_qty == b.leaves_qty;
}

void DropCopyReconciler::link_slot(std::uint32_t idx) noexcept {
    PendingSlot& slot = pool_[idx];
    slot.next_idx = common::kNullIdx;
    slot.prev_idx = pending_tail_;
    if (pending_tail_ == common::kNullIdx) {
        pending_head_ = pending_tail_ = idx;
    } else {
        pool_[pending_tail_].next_idx = idx;
        pending_tail_ = idx;
    }
}

void DropCopyReconciler::unlink_and_free(std::uint64_t exec_id, std::uint32_t idx) noexcept {
    PendingSlot& slot = pool_[idx];
    if (slot.prev_idx != common::kNullIdx) {
        pool_[slot.prev_idx].next_idx = slot.next_idx;
    } else {
        pending_head_ = slot.next_idx;
    }
    if (slot.next_idx != common::kNullIdx) {
        pool_[slot.next_idx].prev_idx = slot.prev_idx;
    } else {
        pending_tail_ = slot.prev_idx;
    }
    (void)map_.erase(exec_id);
    pool_.deallocate(idx);
}

void DropCopyReconciler::emit_discrepancy(DiscrepancySink* sink,
                                          const common::ExecReport& rep,
                                          DiscrepancyType type) noexcept {
    if (sink != nullptr && sink->on_discrepancy != nullptr) {
        Discrepancy d;
        d.exec_id = rep.exec_id;
        d.cl_order_id = rep.cl_order_id;
        d.exch_order_id = rep.exch_order_id;
        d.type = type;
        sink->on_discrepancy(sink->ctx, d);
    }
}

bool DropCopyReconciler::on_primary_exec(const common::ExecReport& rep,
                                         common::TimestampNs local_ts_ns,
                                         DiscrepancySink* sink) noexcept {
    const std::uint32_t idx = map_.find(rep.exec_id);
    if (idx == common::kNullIdx) {
        const std::uint32_t new_idx = pool_.allocate();
        if (new_idx == common::kNullIdx) [[unlikely]] {
            return false;
        }
        PendingSlot& slot = pool_[new_idx];
        slot = PendingSlot{};
        slot.report = rep;
        slot.first_seen_ns = local_ts_ns;
        slot.seen_primary = true;
        if (!map_.insert(rep.exec_id, new_idx)) [[unlikely]] {
            pool_.deallocate(new_idx);
            return false;
        }
        link_slot(new_idx);
        return true;
    }

    PendingSlot& slot = pool_[idx];
    if (slot.seen_primary) {
        ++duplicate_count_;
        emit_discrepancy(sink, rep, DiscrepancyType::kDuplicatePrimary);
        return false;
    }

    const bool ok = reports_match(slot.report, rep);
    unlink_and_free(rep.exec_id, idx);
    if (ok) [[likely]] {
        ++matched_count_;
        return true;
    }
    ++mismatch_count_;
    emit_discrepancy(sink, rep, DiscrepancyType::kFieldMismatch);
    return false;
}

bool DropCopyReconciler::on_drop_copy_exec(const common::ExecReport& rep,
                                           common::TimestampNs local_ts_ns,
                                           DiscrepancySink* sink) noexcept {
    const std::uint32_t idx = map_.find(rep.exec_id);
    if (idx == common::kNullIdx) {
        const std::uint32_t new_idx = pool_.allocate();
        if (new_idx == common::kNullIdx) [[unlikely]] {
            return false;
        }
        PendingSlot& slot = pool_[new_idx];
        slot = PendingSlot{};
        slot.report = rep;
        slot.first_seen_ns = local_ts_ns;
        slot.seen_drop_copy = true;
        if (!map_.insert(rep.exec_id, new_idx)) [[unlikely]] {
            pool_.deallocate(new_idx);
            return false;
        }
        link_slot(new_idx);
        return true;
    }

    PendingSlot& slot = pool_[idx];
    if (slot.seen_drop_copy) {
        ++duplicate_count_;
        emit_discrepancy(sink, rep, DiscrepancyType::kDuplicateDropCopy);
        return false;
    }

    const bool ok = reports_match(slot.report, rep);
    unlink_and_free(rep.exec_id, idx);
    if (ok) [[likely]] {
        ++matched_count_;
        return true;
    }
    ++mismatch_count_;
    emit_discrepancy(sink, rep, DiscrepancyType::kFieldMismatch);
    return false;
}

std::size_t DropCopyReconciler::audit_timeouts(common::TimestampNs now_ns,
                                               std::uint64_t max_skew_ns,
                                               DiscrepancySink* sink) noexcept {
    std::size_t expired = 0;
    std::uint32_t curr = pending_head_;
    while (curr != common::kNullIdx) {
        const PendingSlot slot = pool_[curr];
        const std::uint32_t next = slot.next_idx;
        if (now_ns > slot.first_seen_ns && (now_ns - slot.first_seen_ns) > max_skew_ns) {
            const DiscrepancyType dtype = slot.seen_primary
                                              ? DiscrepancyType::kMissingDropCopy
                                              : DiscrepancyType::kMissingPrimary;
            if (slot.seen_primary) {
                ++missing_drop_copy_count_;
            } else {
                ++missing_primary_count_;
            }
            unlink_and_free(slot.report.exec_id, curr);
            emit_discrepancy(sink, slot.report, dtype);
            ++expired;
        }
        curr = next;
    }
    return expired;
}

}  // namespace hft::oms
