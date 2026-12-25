#include "hft/feed/order_book.hpp"

#include <algorithm>
#include <bit>

namespace hft::feed {

namespace {

std::size_t next_pow2_at_least_8(std::size_t n) noexcept {
    return n <= 8 ? 8 : std::bit_ceil(n);
}

constexpr std::uint64_t kMaxFastTick = 1ULL << 26;

constexpr bool can_use_fast_tick_div(std::int64_t tick_size) noexcept {
    return tick_size > 0 && static_cast<std::uint64_t>(tick_size) < kMaxFastTick;
}

constexpr std::uint64_t compute_tick_inv_mul(std::int64_t tick_size) noexcept {
    if (!can_use_fast_tick_div(tick_size) || tick_size == 1) {
        return 0;
    }
    const auto d = static_cast<std::uint64_t>(tick_size);
    return static_cast<std::uint64_t>(((static_cast<unsigned __int128>(1) << 64) + d - 1) / d);
}

constexpr std::uint64_t compute_max_level_diff(std::int64_t tick_size) noexcept {
    if (!can_use_fast_tick_div(tick_size)) {
        return 0;
    }
    return static_cast<std::uint64_t>(kMaxBookLevels) * static_cast<std::uint64_t>(tick_size);
}

}  // namespace

MboOrderBook::MboOrderBook(const BookConfig& cfg) noexcept
    : pool_(cfg.max_orders),
      order_map_(next_pow2_at_least_8(cfg.max_orders * 2)),
      cfg_(cfg),
      tick_inv_mul_(compute_tick_inv_mul(cfg.tick_size.raw)),
      max_level_diff_(compute_max_level_diff(cfg.tick_size.raw)),
      use_fast_div_(can_use_fast_tick_div(cfg.tick_size.raw)) {}

void MboOrderBook::reset() noexcept {
    bid_mask_.clear_all();
    ask_mask_.clear_all();
    bids_.fill(BookPriceLevel{});
    asks_.fill(BookPriceLevel{});
    pool_.reset();
    order_map_.clear();
    last_exchange_ts_ns_ = 0;
    last_local_ts_ns_ = 0;
    last_seq_num_ = 0;
    last_trade_price_ticks_ = 0;
    last_trade_qty_ = 0;
    total_volume_ = 0;
    update_count_ = 0;
    cumulative_ofi_ = 0;
    last_ofi_delta_ = 0;
    best_bid_idx_ = -1;
    best_ask_idx_ = -1;
    last_top_changed_ = false;
}

int MboOrderBook::price_to_level(std::int64_t price_ticks) const noexcept {
    if (price_ticks < cfg_.base_price.raw || cfg_.tick_size.raw <= 0) {
        return -1;
    }
    const auto udiff = static_cast<std::uint64_t>(price_ticks - cfg_.base_price.raw);
    const auto tick = static_cast<std::uint64_t>(cfg_.tick_size.raw);
    if (use_fast_div_) [[likely]] {
        if (udiff >= max_level_diff_) [[unlikely]] {
            return -1;
        }
        if (tick == 1) {
            return static_cast<int>(udiff);
        }
        const auto q = static_cast<std::uint64_t>(
            (static_cast<unsigned __int128>(udiff) * tick_inv_mul_) >> 64);
        if (q * tick != udiff) [[unlikely]] {
            return -1;
        }
        return static_cast<int>(q);
    }
    if ((udiff % tick) != 0) {
        return -1;
    }
    const std::uint64_t lvl = udiff / tick;
    return lvl < static_cast<std::uint64_t>(kMaxBookLevels) ? static_cast<int>(lvl) : -1;
}

std::int64_t MboOrderBook::level_to_price(int level_idx) const noexcept {
    HFT_INVARIANT(level_idx >= 0 && level_idx < kMaxBookLevels);
    return cfg_.base_price.raw + static_cast<std::int64_t>(level_idx) * cfg_.tick_size.raw;
}

void MboOrderBook::push_back_to_level(BookPriceLevel& level, std::uint32_t node_idx) noexcept {
    MboOrder& ord = pool_[node_idx];
    ord.next_idx = common::kNullIdx;
    ord.prev_idx = level.tail;
    if (level.tail == common::kNullIdx) {
        level.head = level.tail = node_idx;
    } else {
        pool_[level.tail].next_idx = node_idx;
        level.tail = node_idx;
    }
    level.total_qty += ord.qty;
}

void MboOrderBook::erase_from_level(BookPriceLevel& level, std::uint32_t node_idx) noexcept {
    MboOrder& ord = pool_[node_idx];
    if (ord.prev_idx != common::kNullIdx) {
        pool_[ord.prev_idx].next_idx = ord.next_idx;
    } else {
        level.head = ord.next_idx;
    }
    if (ord.next_idx != common::kNullIdx) {
        pool_[ord.next_idx].prev_idx = ord.prev_idx;
    } else {
        level.tail = ord.prev_idx;
    }
    level.total_qty -= ord.qty;
    ord.prev_idx = common::kNullIdx;
    ord.next_idx = common::kNullIdx;
}

void MboOrderBook::remove_order_node(std::uint32_t node_idx) noexcept {
    const MboOrder ord = pool_[node_idx];
    if (ord.side == common::Side::kBuy) {
        BookPriceLevel& lvl = bids_[static_cast<std::size_t>(ord.level_idx)];
        erase_from_level(lvl, node_idx);
        if (lvl.empty()) {
            bid_mask_.clear(ord.level_idx);
            if (ord.level_idx == best_bid_idx_) {
                best_bid_idx_ = bid_mask_.find_max();
            }
        }
    } else {
        BookPriceLevel& lvl = asks_[static_cast<std::size_t>(ord.level_idx)];
        erase_from_level(lvl, node_idx);
        if (lvl.empty()) {
            ask_mask_.clear(ord.level_idx);
            if (ord.level_idx == best_ask_idx_) {
                best_ask_idx_ = ask_mask_.find_min();
            }
        }
    }
    order_map_.erase(ord.order_id);
    pool_.deallocate(node_idx);
}

MboOrderBook::BboState MboOrderBook::capture_bbo() const noexcept {
    BboState s;
    if (best_bid_idx_ >= 0) {
        s.has_bid = true;
        s.bid_px = level_to_price(best_bid_idx_);
        s.bid_qty = bids_[static_cast<std::size_t>(best_bid_idx_)].total_qty;
    }
    if (best_ask_idx_ >= 0) {
        s.has_ask = true;
        s.ask_px = level_to_price(best_ask_idx_);
        s.ask_qty = asks_[static_cast<std::size_t>(best_ask_idx_)].total_qty;
    }
    return s;
}

void MboOrderBook::update_ofi(const BboState& before, const BboState& after) noexcept {
    std::int64_t delta_bid = 0;
    if (!before.has_bid && after.has_bid) {
        delta_bid = after.bid_qty;
    } else if (before.has_bid && !after.has_bid) {
        delta_bid = -before.bid_qty;
    } else if (before.has_bid && after.has_bid) {
        if (after.bid_px > before.bid_px) {
            delta_bid = after.bid_qty;
        } else if (after.bid_px == before.bid_px) {
            delta_bid = after.bid_qty - before.bid_qty;
        } else {
            delta_bid = -before.bid_qty;
        }
    }

    std::int64_t delta_ask = 0;
    if (!before.has_ask && after.has_ask) {
        delta_ask = after.ask_qty;
    } else if (before.has_ask && !after.has_ask) {
        delta_ask = -before.ask_qty;
    } else if (before.has_ask && after.has_ask) {
        if (after.ask_px < before.ask_px) {
            delta_ask = after.ask_qty;
        } else if (after.ask_px == before.ask_px) {
            delta_ask = after.ask_qty - before.ask_qty;
        } else {
            delta_ask = -before.ask_qty;
        }
    }

    last_ofi_delta_ = delta_bid - delta_ask;
    cumulative_ofi_ += last_ofi_delta_;
}

bool MboOrderBook::is_within_top_levels(common::Side side, int lvl_idx) const noexcept {
    if (lvl_idx < 0) {
        return false;
    }
    if (side == common::Side::kBuy) {
        if (best_bid_idx_ == -1 || lvl_idx >= best_bid_idx_) {
            return true;
        }
        int cur = best_bid_idx_;
        for (int rank = 1; rank < 5; ++rank) {
            cur = bid_mask_.find_prev(cur);
            if (cur == -1 || lvl_idx >= cur) {
                return true;
            }
        }
        return false;
    }
    if (best_ask_idx_ == -1 || lvl_idx <= best_ask_idx_) {
        return true;
    }
    int cur = best_ask_idx_;
    for (int rank = 1; rank < 5; ++rank) {
        cur = ask_mask_.find_next(cur);
        if (cur == -1 || lvl_idx <= cur) {
            return true;
        }
    }
    return false;
}

template <bool CheckMagic>
bool MboOrderBook::apply_impl(const common::MdMessage& msg,
                              common::TimestampNs local_ts_ns) noexcept {
    if constexpr (CheckMagic) {
        if (msg.magic != common::kMdMagic) [[unlikely]] {
            last_top_changed_ = false;
            return false;
        }
    }
    if (msg.msg_type == common::MdMsgType::kBookClear) {
        reset();
        last_exchange_ts_ns_ = msg.timestamp_ns;
        last_local_ts_ns_ = local_ts_ns;
        last_seq_num_ = msg.seq_num;
        last_top_changed_ = true;
        return true;
    }
    if (msg.msg_type == common::MdMsgType::kHeartbeat) {
        last_exchange_ts_ns_ = msg.timestamp_ns;
        last_local_ts_ns_ = local_ts_ns;
        last_seq_num_ = msg.seq_num;
        last_top_changed_ = false;
        return true;
    }
    if (msg.symbol_id != cfg_.symbol_id) [[unlikely]] {
        last_top_changed_ = false;
        return false;
    }
    if (msg.msg_type == common::MdMsgType::kTrade) {
        last_trade_price_ticks_ = msg.price_ticks;
        last_trade_qty_ = msg.qty;
        if (msg.qty > 0) {
            total_volume_ += static_cast<std::uint64_t>(msg.qty);
        }
        last_exchange_ts_ns_ = msg.timestamp_ns;
        last_local_ts_ns_ = local_ts_ns;
        last_seq_num_ = msg.seq_num;
        last_ofi_delta_ = 0;
        last_top_changed_ = false;
        ++update_count_;
        return true;
    }

    const BboState before = capture_bbo();
    last_top_changed_ = false;
    bool ok = false;
    switch (msg.msg_type) {
        case common::MdMsgType::kAddOrder:
            ok = handle_add(msg);
            break;
        case common::MdMsgType::kModifyOrder:
            ok = handle_modify(msg);
            break;
        case common::MdMsgType::kCancelOrder:
            ok = handle_cancel(msg);
            break;
        case common::MdMsgType::kTrade:
        case common::MdMsgType::kBookClear:
        case common::MdMsgType::kHeartbeat:
            HFT_UNREACHABLE();
    }

    if (ok) {
        const BboState after = capture_bbo();
        update_ofi(before, after);
        last_exchange_ts_ns_ = msg.timestamp_ns;
        last_local_ts_ns_ = local_ts_ns;
        last_seq_num_ = msg.seq_num;
        ++update_count_;
    } else {
        last_top_changed_ = false;
    }
    return ok;
}

bool MboOrderBook::apply(const common::MdMessage& msg,
                         common::TimestampNs local_ts_ns) noexcept {
    return apply_impl<true>(msg, local_ts_ns);
}

bool MboOrderBook::apply_validated(const common::MdMessage& msg,
                                   common::TimestampNs local_ts_ns) noexcept {
    return apply_impl<false>(msg, local_ts_ns);
}

bool MboOrderBook::handle_add(const common::MdMessage& msg) noexcept {
    if (msg.qty <= 0) [[unlikely]] {
        return false;
    }
    const int lvl_idx = price_to_level(msg.price_ticks);
    if (lvl_idx < 0) [[unlikely]] {
        return false;
    }
    if (order_map_.find(msg.order_id) != common::kNullIdx) [[unlikely]] {
        return false;
    }
    const std::uint32_t node_idx = pool_.allocate();
    if (node_idx == common::kNullIdx) [[unlikely]] {
        return false;
    }

    MboOrder& ord = pool_[node_idx];
    ord.order_id = msg.order_id;
    ord.price_ticks = msg.price_ticks;
    ord.qty = msg.qty;
    ord.timestamp_ns = msg.timestamp_ns;
    ord.prev_idx = common::kNullIdx;
    ord.next_idx = common::kNullIdx;
    ord.level_idx = lvl_idx;
    ord.side = msg.side;

    if (!order_map_.insert(msg.order_id, node_idx)) [[unlikely]] {
        pool_.deallocate(node_idx);
        return false;
    }

    if (msg.side == common::Side::kBuy) {
        push_back_to_level(bids_[static_cast<std::size_t>(lvl_idx)], node_idx);
        bid_mask_.set(lvl_idx);
        best_bid_idx_ = std::max(best_bid_idx_, lvl_idx);
    } else {
        push_back_to_level(asks_[static_cast<std::size_t>(lvl_idx)], node_idx);
        ask_mask_.set(lvl_idx);
        if (best_ask_idx_ == -1 || lvl_idx < best_ask_idx_) {
            best_ask_idx_ = lvl_idx;
        }
    }
    last_top_changed_ = is_within_top_levels(msg.side, lvl_idx);
    return true;
}

bool MboOrderBook::handle_modify(const common::MdMessage& msg) noexcept {
    if (msg.qty <= 0) {
        return handle_cancel(msg);
    }
    const std::uint32_t node_idx = order_map_.find(msg.order_id);
    if (node_idx == common::kNullIdx) [[unlikely]] {
        return false;
    }
    MboOrder& ord = pool_[node_idx];
    if (msg.price_ticks == ord.price_ticks) {
        const std::int64_t diff = msg.qty - ord.qty;
        ord.qty = msg.qty;
        ord.timestamp_ns = msg.timestamp_ns;
        if (ord.side == common::Side::kBuy) {
            bids_[static_cast<std::size_t>(ord.level_idx)].total_qty += diff;
        } else {
            asks_[static_cast<std::size_t>(ord.level_idx)].total_qty += diff;
        }
        last_top_changed_ = is_within_top_levels(ord.side, ord.level_idx);
        return true;
    }

    const int new_lvl = price_to_level(msg.price_ticks);
    if (new_lvl < 0) [[unlikely]] {
        return false;
    }
    const common::Side side = ord.side;
    const bool old_top = is_within_top_levels(side, ord.level_idx);
    remove_order_node(node_idx);

    common::MdMessage add_msg = msg;
    add_msg.side = side;
    const bool added = handle_add(add_msg);
    last_top_changed_ = old_top || (added && last_top_changed_);
    return added;
}

bool MboOrderBook::handle_cancel(const common::MdMessage& msg) noexcept {
    const std::uint32_t node_idx = order_map_.find(msg.order_id);
    if (node_idx == common::kNullIdx) [[unlikely]] {
        return false;
    }
    const MboOrder& ord = pool_[node_idx];
    last_top_changed_ = is_within_top_levels(ord.side, ord.level_idx);
    remove_order_node(node_idx);
    return true;
}

bool MboOrderBook::best_bid(common::Price& price, common::Qty& qty) const noexcept {
    if (best_bid_idx_ < 0) {
        return false;
    }
    price = common::Price::from_ticks(level_to_price(best_bid_idx_));
    qty = common::Qty{bids_[static_cast<std::size_t>(best_bid_idx_)].total_qty};
    return true;
}

bool MboOrderBook::best_ask(common::Price& price, common::Qty& qty) const noexcept {
    if (best_ask_idx_ < 0) {
        return false;
    }
    price = common::Price::from_ticks(level_to_price(best_ask_idx_));
    qty = common::Qty{asks_[static_cast<std::size_t>(best_ask_idx_)].total_qty};
    return true;
}

std::int64_t MboOrderBook::spread_ticks() const noexcept {
    if (!has_bbo()) {
        return -1;
    }
    return level_to_price(best_ask_idx_) - level_to_price(best_bid_idx_);
}

double MboOrderBook::mid_price() const noexcept {
    if (!has_bbo()) {
        return 0.0;
    }
    return static_cast<double>(level_to_price(best_bid_idx_) + level_to_price(best_ask_idx_)) *
           (0.5 / static_cast<double>(common::kPriceScale));
}

double MboOrderBook::micro_price() const noexcept {
    if (!has_bbo()) {
        return 0.0;
    }
    const std::int64_t bq = bids_[static_cast<std::size_t>(best_bid_idx_)].total_qty;
    const std::int64_t aq = asks_[static_cast<std::size_t>(best_ask_idx_)].total_qty;
    const std::int64_t denom = bq + aq;
    if (denom <= 0) {
        return mid_price();
    }
    const double num =
        static_cast<double>(bq) * static_cast<double>(level_to_price(best_ask_idx_)) +
        static_cast<double>(aq) * static_cast<double>(level_to_price(best_bid_idx_));
    return (num / static_cast<double>(denom)) / static_cast<double>(common::kPriceScale);
}

double MboOrderBook::book_imbalance(std::size_t depth) const noexcept {
    if (depth == 0) {
        return 0.0;
    }
    std::int64_t bid_vol = 0;
    int b_idx = best_bid_idx_;
    for (std::size_t i = 0; i < depth && b_idx != -1; ++i) {
        bid_vol += bids_[static_cast<std::size_t>(b_idx)].total_qty;
        b_idx = bid_mask_.find_prev(b_idx);
    }

    std::int64_t ask_vol = 0;
    int a_idx = best_ask_idx_;
    for (std::size_t i = 0; i < depth && a_idx != -1; ++i) {
        ask_vol += asks_[static_cast<std::size_t>(a_idx)].total_qty;
        a_idx = ask_mask_.find_next(a_idx);
    }

    const std::int64_t denom = bid_vol + ask_vol;
    if (denom <= 0) {
        return 0.0;
    }
    return static_cast<double>(bid_vol - ask_vol) / static_cast<double>(denom);
}

bool MboOrderBook::find_order(common::OrderId id, MboOrder& out) const noexcept {
    const std::uint32_t idx = order_map_.find(id);
    if (idx == common::kNullIdx) {
        return false;
    }
    out = pool_[idx];
    return true;
}

}  // namespace hft::feed
