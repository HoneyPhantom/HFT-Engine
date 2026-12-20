#include "hft/oms/order_state_machine.hpp"

#include <algorithm>
#include <bit>

namespace hft::oms {

namespace {

std::size_t next_pow2_at_least_8(std::size_t n) noexcept {
    return n <= 8 ? 8 : std::bit_ceil(n);
}

}  // namespace

OrderStateMachine::OrderStateMachine(std::size_t max_orders,
                                     common::SymbolId symbol_id) noexcept
    : pool_(max_orders),
      order_map_(next_pow2_at_least_8(max_orders * 2)) {
    exposure_.symbol_id = symbol_id;
}

void OrderStateMachine::reset() noexcept {
    pool_.reset();
    order_map_.clear();
    terminal_ring_.fill(0);
    const auto sym = exposure_.symbol_id;
    exposure_ = common::OpenExposure{};
    exposure_.symbol_id = sym;
    orders_submitted_ = 0;
    reports_applied_ = 0;
    out_of_order_fills_ = 0;
    unknown_reports_ = 0;
    terminal_cursor_ = 0;
    terminal_count_ = 0;
}

void OrderStateMachine::adjust_exposure(common::Side side, std::int64_t delta_qty) noexcept {
    if (delta_qty == 0) {
        return;
    }
    if (side == common::Side::kBuy) {
        exposure_.open_buy_qty += delta_qty;
        HFT_INVARIANT(exposure_.open_buy_qty >= 0);
    } else {
        exposure_.open_sell_qty += delta_qty;
        HFT_INVARIANT(exposure_.open_sell_qty >= 0);
    }
}

void OrderStateMachine::record_terminal(common::OrderId cl_order_id) noexcept {
    if (terminal_count_ == kTerminalHistory) {
        const common::OrderId evict_id = terminal_ring_[terminal_cursor_];
        const std::uint32_t evict_idx = order_map_.find(evict_id);
        if (evict_idx != common::kNullIdx) {
            (void)order_map_.erase(evict_id);
            pool_.deallocate(evict_idx);
        }
    } else {
        ++terminal_count_;
    }
    terminal_ring_[terminal_cursor_] = cl_order_id;
    terminal_cursor_ = (terminal_cursor_ + 1) % kTerminalHistory;
}

bool OrderStateMachine::submit_new(common::OrderId cl_order_id,
                                   const common::OrderIntent& intent) noexcept {
    if (cl_order_id == 0 || intent.qty.raw <= 0) [[unlikely]] {
        return false;
    }
    if (order_map_.find(cl_order_id) != common::kNullIdx) [[unlikely]] {
        return false;
    }
    const std::uint32_t node_idx = pool_.allocate();
    if (node_idx == common::kNullIdx) [[unlikely]] {
        return false;
    }

    InternalOrder& ord = pool_[node_idx];
    ord = InternalOrder{};
    ord.rec.cl_order_id = cl_order_id;
    ord.rec.orig_cl_order_id = cl_order_id;
    ord.rec.price = intent.price;
    ord.rec.orig_qty = intent.qty;
    ord.rec.filled_qty = common::Qty{0};
    ord.rec.leaves_qty = intent.qty;
    ord.rec.symbol_id = intent.symbol_id;
    ord.rec.side = intent.side;
    ord.rec.order_type = intent.order_type;
    ord.rec.tif = intent.tif;
    ord.rec.state = common::OrderState::kPendingNew;

    if (!order_map_.insert(cl_order_id, node_idx)) [[unlikely]] {
        pool_.deallocate(node_idx);
        return false;
    }

    adjust_exposure(intent.side, intent.qty.raw);
    ++exposure_.active_order_count;
    ++orders_submitted_;
    return true;
}

bool OrderStateMachine::request_cancel(common::OrderId orig_cl_order_id) noexcept {
    const std::uint32_t node_idx = order_map_.find(orig_cl_order_id);
    if (node_idx == common::kNullIdx) [[unlikely]] {
        return false;
    }
    InternalOrder& ord = pool_[node_idx];
    if (common::is_terminal_order_state(ord.rec.state) ||
        ord.rec.state == common::OrderState::kPendingCancel) [[unlikely]] {
        return false;
    }
    ord.pre_pending_state = ord.rec.state;
    ord.rec.state = common::OrderState::kPendingCancel;
    return true;
}

bool OrderStateMachine::request_replace(common::OrderId orig_cl_order_id,
                                        common::OrderId new_cl_order_id,
                                        common::Price new_price,
                                        common::Qty new_qty) noexcept {
    if (new_cl_order_id == 0 || new_qty.raw <= 0) [[unlikely]] {
        return false;
    }
    const std::uint32_t node_idx = order_map_.find(orig_cl_order_id);
    if (node_idx == common::kNullIdx) [[unlikely]] {
        return false;
    }
    InternalOrder& ord = pool_[node_idx];
    if (common::is_terminal_order_state(ord.rec.state) || ord.has_pending_replace) [[unlikely]] {
        return false;
    }
    if (new_cl_order_id != orig_cl_order_id &&
        order_map_.find(new_cl_order_id) != common::kNullIdx) [[unlikely]] {
        return false;
    }
    if (new_cl_order_id != orig_cl_order_id) {
        if (!order_map_.insert(new_cl_order_id, node_idx)) [[unlikely]] {
            return false;
        }
    }
    ord.pre_pending_state = ord.rec.state;
    ord.pending_cl_order_id = new_cl_order_id;
    ord.pending_price = new_price;
    ord.pending_qty = new_qty;
    ord.has_pending_replace = true;
    ord.rec.state = common::OrderState::kPendingReplace;
    return true;
}

bool OrderStateMachine::on_exec_report(const common::ExecReport& rep) noexcept {
    const std::uint32_t node_idx = order_map_.find(rep.cl_order_id);
    if (node_idx == common::kNullIdx) [[unlikely]] {
        ++unknown_reports_;
        return false;
    }

    InternalOrder& ord = pool_[node_idx];
    const bool old_active = is_exposure_active(ord.rec.state);
    const std::int64_t old_leaves = old_active ? ord.rec.leaves_qty.raw : 0;

    switch (rep.exec_type) {
        case common::ExecType::kAck: {
            if (ord.rec.state == common::OrderState::kPendingNew) {
                ord.rec.state = common::OrderState::kOpen;
                ord.rec.exch_order_id = rep.exch_order_id;
            }
            break;
        }
        case common::ExecType::kPartialFill: {
            if (common::is_terminal_order_state(ord.rec.state)) {
                return true;
            }
            if (ord.rec.state == common::OrderState::kPendingNew) {
                ++out_of_order_fills_;
            }
            if (rep.exch_order_id != 0) {
                ord.rec.exch_order_id = rep.exch_order_id;
            }
            ord.rec.filled_qty += common::Qty{rep.last_qty};
            const std::int64_t next_leaves =
                (rep.leaves_qty >= 0)
                    ? rep.leaves_qty
                    : std::max<std::int64_t>(0, ord.rec.leaves_qty.raw - rep.last_qty);
            ord.rec.leaves_qty = common::Qty{next_leaves};
            ord.rec.state = (next_leaves == 0) ? common::OrderState::kFilled
                                               : common::OrderState::kPartiallyFilled;
            if (next_leaves == 0) {
                if (ord.has_pending_replace &&
                    ord.pending_cl_order_id != ord.rec.cl_order_id) {
                    (void)order_map_.erase(ord.pending_cl_order_id);
                    ord.has_pending_replace = false;
                }
                record_terminal(ord.rec.cl_order_id);
            }
            break;
        }
        case common::ExecType::kFill: {
            if (common::is_terminal_order_state(ord.rec.state)) {
                return true;
            }
            if (ord.rec.state == common::OrderState::kPendingNew) {
                ++out_of_order_fills_;
            }
            if (rep.exch_order_id != 0) {
                ord.rec.exch_order_id = rep.exch_order_id;
            }
            ord.rec.filled_qty += common::Qty{rep.last_qty};
            ord.rec.leaves_qty = common::Qty{0};
            ord.rec.state = common::OrderState::kFilled;
            if (ord.has_pending_replace &&
                ord.pending_cl_order_id != ord.rec.cl_order_id) {
                (void)order_map_.erase(ord.pending_cl_order_id);
                ord.has_pending_replace = false;
            }
            record_terminal(ord.rec.cl_order_id);
            break;
        }
        case common::ExecType::kCanceled: {
            if (common::is_terminal_order_state(ord.rec.state)) {
                return true;
            }
            if (rep.exch_order_id != 0) {
                ord.rec.exch_order_id = rep.exch_order_id;
            }
            ord.rec.leaves_qty = common::Qty{0};
            ord.rec.state = common::OrderState::kCanceled;
            if (ord.has_pending_replace &&
                ord.pending_cl_order_id != ord.rec.cl_order_id) {
                (void)order_map_.erase(ord.pending_cl_order_id);
                ord.has_pending_replace = false;
            }
            record_terminal(ord.rec.cl_order_id);
            break;
        }
        case common::ExecType::kReplaced: {
            if (common::is_terminal_order_state(ord.rec.state)) {
                return true;
            }
            if (ord.has_pending_replace && rep.cl_order_id == ord.pending_cl_order_id) {
                if (ord.rec.cl_order_id != rep.cl_order_id) {
                    (void)order_map_.erase(ord.rec.cl_order_id);
                }
                ord.rec.orig_cl_order_id = ord.rec.cl_order_id;
                ord.rec.cl_order_id = rep.cl_order_id;
                ord.has_pending_replace = false;
                ord.pending_cl_order_id = 0;
            }
            if (rep.exch_order_id != 0) {
                ord.rec.exch_order_id = rep.exch_order_id;
            }
            if (rep.last_price_ticks > 0) {
                ord.rec.price = common::Price::from_ticks(rep.last_price_ticks);
            }
            ord.rec.leaves_qty = common::Qty{rep.leaves_qty};
            ord.rec.orig_qty = ord.rec.filled_qty + ord.rec.leaves_qty;
            ord.rec.state = (ord.rec.leaves_qty.raw == 0)
                                ? common::OrderState::kFilled
                                : (ord.rec.filled_qty.raw > 0
                                       ? common::OrderState::kPartiallyFilled
                                       : common::OrderState::kOpen);
            if (ord.rec.state == common::OrderState::kFilled) {
                record_terminal(ord.rec.cl_order_id);
            }
            break;
        }
        case common::ExecType::kRejected: {
            if (ord.rec.state == common::OrderState::kPendingNew) {
                ord.rec.leaves_qty = common::Qty{0};
                ord.rec.state = common::OrderState::kRejected;
                record_terminal(ord.rec.cl_order_id);
            } else if (ord.rec.state == common::OrderState::kPendingCancel) {
                ord.rec.state = ord.pre_pending_state;
            } else if (ord.rec.state == common::OrderState::kPendingReplace &&
                       ord.has_pending_replace &&
                       rep.cl_order_id == ord.pending_cl_order_id) {
                if (ord.pending_cl_order_id != ord.rec.cl_order_id) {
                    (void)order_map_.erase(ord.pending_cl_order_id);
                }
                ord.has_pending_replace = false;
                ord.pending_cl_order_id = 0;
                ord.rec.state = ord.pre_pending_state;
            }
            break;
        }
    }

    const bool new_active = is_exposure_active(ord.rec.state);
    const std::int64_t new_leaves = new_active ? ord.rec.leaves_qty.raw : 0;
    adjust_exposure(ord.rec.side, new_leaves - old_leaves);
    if (old_active && !new_active) {
        HFT_INVARIANT(exposure_.active_order_count > 0);
        --exposure_.active_order_count;
    }
    ++reports_applied_;
    return true;
}

bool OrderStateMachine::find_order(common::OrderId cl_order_id,
                                   common::OrderRecord& out) const noexcept {
    const std::uint32_t node_idx = order_map_.find(cl_order_id);
    if (node_idx == common::kNullIdx) {
        return false;
    }
    out = pool_[node_idx].rec;
    return true;
}

}  // namespace hft::oms
