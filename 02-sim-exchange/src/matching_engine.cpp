#include "hft/exchange/matching_engine.hpp"

#include <algorithm>
#include <bit>

namespace hft::exchange {

namespace {

std::size_t next_pow2_at_least(std::size_t n) noexcept {
    if (n <= 2) {
        return 2;
    }
    return std::bit_ceil(n);
}

}  // namespace

MatchingEngine::MatchingEngine(const ExchangeConfig& cfg) noexcept
    : cfg_(cfg),
      pool_(cfg.max_orders),
      order_map_(next_pow2_at_least(cfg.max_orders * 2)) {}

void MatchingEngine::reset() noexcept {
    bid_mask_.clear_all();
    ask_mask_.clear_all();
    bids_.fill(PriceLevel{});
    asks_.fill(PriceLevel{});
    best_bid_idx_ = -1;
    best_ask_idx_ = -1;
    pool_.reset();
    order_map_.clear();
    next_exch_order_id_ = 1;
    next_exec_id_ = 1;
    next_exec_seq_ = 1;
    next_md_seq_ = 1;
}

bool MatchingEngine::best_bid(common::Price& price, common::Qty& qty) const noexcept {
    if (best_bid_idx_ < 0) {
        return false;
    }
    price = common::Price::from_ticks(level_to_price(best_bid_idx_));
    qty = common::Qty{bids_[static_cast<std::size_t>(best_bid_idx_)].total_qty};
    return true;
}

bool MatchingEngine::best_ask(common::Price& price, common::Qty& qty) const noexcept {
    if (best_ask_idx_ < 0) {
        return false;
    }
    price = common::Price::from_ticks(level_to_price(best_ask_idx_));
    qty = common::Qty{asks_[static_cast<std::size_t>(best_ask_idx_)].total_qty};
    return true;
}

int MatchingEngine::price_to_level(std::int64_t price_ticks) const noexcept {
    if (price_ticks < cfg_.base_price.raw || cfg_.tick_size.raw <= 0) {
        return -1;
    }
    const std::int64_t diff = price_ticks - cfg_.base_price.raw;
    if ((diff % cfg_.tick_size.raw) != 0) {
        return -1;
    }
    const std::int64_t lvl = diff / cfg_.tick_size.raw;
    if (lvl < 0 || lvl >= kMaxPriceLevels) {
        return -1;
    }
    return static_cast<int>(lvl);
}

std::int64_t MatchingEngine::level_to_price(int level_idx) const noexcept {
    HFT_INVARIANT(level_idx >= 0 && level_idx < kMaxPriceLevels);
    return cfg_.base_price.raw + static_cast<std::int64_t>(level_idx) * cfg_.tick_size.raw;
}

void MatchingEngine::push_back_to_level(PriceLevel& level, std::uint32_t node_idx) noexcept {
    RestingOrder& ord = pool_[node_idx];
    ord.next_idx = kNullIdx;
    ord.prev_idx = level.tail;

    if (level.tail == kNullIdx) {
        level.head = level.tail = node_idx;
    } else {
        pool_[level.tail].next_idx = node_idx;
        level.tail = node_idx;
    }
    level.total_qty += ord.qty;
    ++level.order_count;
}

void MatchingEngine::erase_from_level(PriceLevel& level, std::uint32_t node_idx) noexcept {
    RestingOrder& ord = pool_[node_idx];
    if (ord.prev_idx != kNullIdx) {
        pool_[ord.prev_idx].next_idx = ord.next_idx;
    } else {
        level.head = ord.next_idx;
    }

    if (ord.next_idx != kNullIdx) {
        pool_[ord.next_idx].prev_idx = ord.prev_idx;
    } else {
        level.tail = ord.prev_idx;
    }

    level.total_qty -= ord.qty;
    --level.order_count;
    ord.prev_idx = kNullIdx;
    ord.next_idx = kNullIdx;
}

void MatchingEngine::emit_exec(EventSink& sink, const common::ExecReport& report) noexcept {
    if (sink.on_exec != nullptr) {
        sink.on_exec(sink.ctx, report);
    }
}

void MatchingEngine::emit_md(EventSink& sink, const common::MdMessage& msg) noexcept {
    if (sink.on_md != nullptr) {
        sink.on_md(sink.ctx, msg);
    }
}

void MatchingEngine::emit_reject(EventSink& sink,
                                  const common::ClientOrderMsg& msg,
                                  common::RejectReason reason,
                                  common::TimestampNs ts_ns) noexcept {
    common::ExecReport rep{};
    rep.symbol_id = msg.symbol_id;
    rep.client_id = msg.client_id;
    rep.exec_type = common::ExecType::kRejected;
    rep.reject_reason = reason;
    rep.side = msg.side;
    rep.seq_num = next_exec_seq_++;
    rep.exec_id = next_exec_id_++;
    rep.cl_order_id = msg.cl_order_id;
    rep.exch_order_id = 0;
    rep.last_price_ticks = 0;
    rep.last_qty = 0;
    rep.leaves_qty = 0;
    rep.transact_ts_ns = ts_ns;
    emit_exec(sink, rep);
}

void MatchingEngine::process_message(const common::ClientOrderMsg& msg,
                                     common::TimestampNs ts_ns,
                                     EventSink& sink) noexcept {
    if (msg.magic != common::kOrderMagic) [[unlikely]] {
        return;
    }
    switch (msg.msg_type) {
        case common::ClientMsgType::kNewOrder:
            handle_new_order(msg, ts_ns, sink);
            break;
        case common::ClientMsgType::kCancelOrder:
            handle_cancel_order(msg, ts_ns, sink);
            break;
        case common::ClientMsgType::kReplaceOrder:
            handle_replace_order(msg, ts_ns, sink);
            break;
        case common::ClientMsgType::kHeartbeat:
            break;
    }
}

void MatchingEngine::handle_new_order(const common::ClientOrderMsg& msg,
                                      common::TimestampNs ts_ns,
                                      EventSink& sink) noexcept {
    if (msg.symbol_id != cfg_.symbol_id) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kUnknownSymbol, ts_ns);
        return;
    }
    if (msg.qty <= 0) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kInvalidQty, ts_ns);
        return;
    }

    int limit_lvl = -1;
    std::int64_t limit_price_ticks = msg.price_ticks;
    if (msg.order_type == common::OrderType::kLimit) {
        if (msg.price_ticks <= 0) [[unlikely]] {
            emit_reject(sink, msg, common::RejectReason::kInvalidPrice, ts_ns);
            return;
        }
        limit_lvl = price_to_level(msg.price_ticks);
        if (limit_lvl < 0) [[unlikely]] {
            emit_reject(sink, msg, common::RejectReason::kPriceOutOfRange, ts_ns);
            return;
        }
    } else {
        limit_lvl = (msg.side == common::Side::kBuy) ? (kMaxPriceLevels - 1) : 0;
        limit_price_ticks = level_to_price(limit_lvl);
    }

    if (order_map_.find(ClientOrderKey{msg.client_id, msg.cl_order_id}) != kNullIdx) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kDuplicateOrderId, ts_ns);
        return;
    }

    if (msg.order_type == common::OrderType::kMarket) {
        const bool empty_opposite =
            (msg.side == common::Side::kBuy) ? (best_ask_idx_ < 0) : (best_bid_idx_ < 0);
        if (empty_opposite) [[unlikely]] {
            emit_reject(sink, msg, common::RejectReason::kMarketEmpty, ts_ns);
            return;
        }
    }

    if (msg.order_type == common::OrderType::kLimit && msg.tif == common::TimeInForce::kFok) {
        std::int64_t available = 0;
        if (msg.side == common::Side::kBuy) {
            int lvl = best_ask_idx_;
            while (lvl != -1 && lvl <= limit_lvl && available < msg.qty) {
                available += asks_[static_cast<std::size_t>(lvl)].total_qty;
                lvl = ask_mask_.find_next(lvl);
            }
        } else {
            int lvl = best_bid_idx_;
            while (lvl != -1 && lvl >= limit_lvl && available < msg.qty) {
                available += bids_[static_cast<std::size_t>(lvl)].total_qty;
                lvl = bid_mask_.find_prev(lvl);
            }
        }
        if (available < msg.qty) {
            emit_reject(sink, msg, common::RejectReason::kFokCannotFill, ts_ns);
            return;
        }
    }

    const common::OrderId exch_id = next_exch_order_id_++;

    common::ExecReport ack{};
    ack.symbol_id = cfg_.symbol_id;
    ack.client_id = msg.client_id;
    ack.exec_type = common::ExecType::kAck;
    ack.reject_reason = common::RejectReason::kNone;
    ack.side = msg.side;
    ack.seq_num = next_exec_seq_++;
    ack.exec_id = next_exec_id_++;
    ack.cl_order_id = msg.cl_order_id;
    ack.exch_order_id = exch_id;
    ack.last_price_ticks = 0;
    ack.last_qty = 0;
    ack.leaves_qty = msg.qty;
    ack.transact_ts_ns = ts_ns;
    emit_exec(sink, ack);

    execute_and_maybe_rest(msg.client_id, msg.cl_order_id, exch_id, msg.side,
                           msg.order_type, msg.tif, limit_lvl, limit_price_ticks,
                           msg.qty, ts_ns, sink);
}

void MatchingEngine::execute_and_maybe_rest(std::uint32_t client_id,
                                            common::OrderId cl_order_id,
                                            common::OrderId exch_order_id,
                                            common::Side side,
                                            common::OrderType order_type,
                                            common::TimeInForce tif,
                                            int limit_level_idx,
                                            std::int64_t limit_price_ticks,
                                            std::int64_t qty,
                                            common::TimestampNs ts_ns,
                                            EventSink& sink) noexcept {
    std::int64_t remaining = qty;

    if (side == common::Side::kBuy) {
        while (remaining > 0 && best_ask_idx_ != -1 && best_ask_idx_ <= limit_level_idx) {
            PriceLevel& level = asks_[static_cast<std::size_t>(best_ask_idx_)];
            const std::int64_t match_price = level_to_price(best_ask_idx_);

            while (remaining > 0 && !level.empty()) {
                const std::uint32_t maker_idx = level.head;
                RestingOrder& maker = pool_[maker_idx];
                const std::int64_t fill_qty = std::min(remaining, maker.qty);
                const std::int64_t maker_leaves = maker.qty - fill_qty;
                remaining -= fill_qty;

                common::ExecReport taker_fill{};
                taker_fill.symbol_id = cfg_.symbol_id;
                taker_fill.client_id = client_id;
                taker_fill.exec_type = (remaining == 0) ? common::ExecType::kFill
                                                        : common::ExecType::kPartialFill;
                taker_fill.side = common::Side::kBuy;
                taker_fill.seq_num = next_exec_seq_++;
                taker_fill.exec_id = next_exec_id_++;
                taker_fill.cl_order_id = cl_order_id;
                taker_fill.exch_order_id = exch_order_id;
                taker_fill.last_price_ticks = match_price;
                taker_fill.last_qty = fill_qty;
                taker_fill.leaves_qty = remaining;
                taker_fill.transact_ts_ns = ts_ns;
                emit_exec(sink, taker_fill);

                common::ExecReport maker_fill{};
                maker_fill.symbol_id = cfg_.symbol_id;
                maker_fill.client_id = maker.client_id;
                maker_fill.exec_type = (maker_leaves == 0) ? common::ExecType::kFill
                                                           : common::ExecType::kPartialFill;
                maker_fill.side = maker.side;
                maker_fill.seq_num = next_exec_seq_++;
                maker_fill.exec_id = next_exec_id_++;
                maker_fill.cl_order_id = maker.cl_order_id;
                maker_fill.exch_order_id = maker.exch_order_id;
                maker_fill.last_price_ticks = match_price;
                maker_fill.last_qty = fill_qty;
                maker_fill.leaves_qty = maker_leaves;
                maker_fill.transact_ts_ns = ts_ns;
                emit_exec(sink, maker_fill);

                common::MdMessage trade_md{};
                trade_md.symbol_id = cfg_.symbol_id;
                trade_md.seq_num = next_md_seq_++;
                trade_md.timestamp_ns = ts_ns;
                trade_md.order_id = maker.exch_order_id;
                trade_md.aux_id = exch_order_id;
                trade_md.price_ticks = match_price;
                trade_md.qty = fill_qty;
                trade_md.msg_type = common::MdMsgType::kTrade;
                trade_md.side = common::Side::kBuy;
                emit_md(sink, trade_md);

                if (maker_leaves == 0) {
                    const common::OrderId maker_exch_id = maker.exch_order_id;
                    order_map_.erase(ClientOrderKey{maker.client_id, maker.cl_order_id});
                    erase_from_level(level, maker_idx);
                    pool_.deallocate(maker_idx);

                    common::MdMessage del_md{};
                    del_md.symbol_id = cfg_.symbol_id;
                    del_md.seq_num = next_md_seq_++;
                    del_md.timestamp_ns = ts_ns;
                    del_md.order_id = maker_exch_id;
                    del_md.price_ticks = match_price;
                    del_md.qty = 0;
                    del_md.msg_type = common::MdMsgType::kCancelOrder;
                    del_md.side = common::Side::kSell;
                    del_md.flags = kMdFlagFillUpdate;
                    emit_md(sink, del_md);
                } else {
                    maker.qty = maker_leaves;
                    level.total_qty -= fill_qty;

                    common::MdMessage mod_md{};
                    mod_md.symbol_id = cfg_.symbol_id;
                    mod_md.seq_num = next_md_seq_++;
                    mod_md.timestamp_ns = ts_ns;
                    mod_md.order_id = maker.exch_order_id;
                    mod_md.price_ticks = match_price;
                    mod_md.qty = maker_leaves;
                    mod_md.msg_type = common::MdMsgType::kModifyOrder;
                    mod_md.side = common::Side::kSell;
                    mod_md.flags = kMdFlagFillUpdate;
                    emit_md(sink, mod_md);
                }
            }

            if (level.empty()) {
                ask_mask_.clear(best_ask_idx_);
                best_ask_idx_ = ask_mask_.find_min();
            }
        }
    } else {
        while (remaining > 0 && best_bid_idx_ != -1 && best_bid_idx_ >= limit_level_idx) {
            PriceLevel& level = bids_[static_cast<std::size_t>(best_bid_idx_)];
            const std::int64_t match_price = level_to_price(best_bid_idx_);

            while (remaining > 0 && !level.empty()) {
                const std::uint32_t maker_idx = level.head;
                RestingOrder& maker = pool_[maker_idx];
                const std::int64_t fill_qty = std::min(remaining, maker.qty);
                const std::int64_t maker_leaves = maker.qty - fill_qty;
                remaining -= fill_qty;

                common::ExecReport taker_fill{};
                taker_fill.symbol_id = cfg_.symbol_id;
                taker_fill.client_id = client_id;
                taker_fill.exec_type = (remaining == 0) ? common::ExecType::kFill
                                                        : common::ExecType::kPartialFill;
                taker_fill.side = common::Side::kSell;
                taker_fill.seq_num = next_exec_seq_++;
                taker_fill.exec_id = next_exec_id_++;
                taker_fill.cl_order_id = cl_order_id;
                taker_fill.exch_order_id = exch_order_id;
                taker_fill.last_price_ticks = match_price;
                taker_fill.last_qty = fill_qty;
                taker_fill.leaves_qty = remaining;
                taker_fill.transact_ts_ns = ts_ns;
                emit_exec(sink, taker_fill);

                common::ExecReport maker_fill{};
                maker_fill.symbol_id = cfg_.symbol_id;
                maker_fill.client_id = maker.client_id;
                maker_fill.exec_type = (maker_leaves == 0) ? common::ExecType::kFill
                                                           : common::ExecType::kPartialFill;
                maker_fill.side = maker.side;
                maker_fill.seq_num = next_exec_seq_++;
                maker_fill.exec_id = next_exec_id_++;
                maker_fill.cl_order_id = maker.cl_order_id;
                maker_fill.exch_order_id = maker.exch_order_id;
                maker_fill.last_price_ticks = match_price;
                maker_fill.last_qty = fill_qty;
                maker_fill.leaves_qty = maker_leaves;
                maker_fill.transact_ts_ns = ts_ns;
                emit_exec(sink, maker_fill);

                common::MdMessage trade_md{};
                trade_md.symbol_id = cfg_.symbol_id;
                trade_md.seq_num = next_md_seq_++;
                trade_md.timestamp_ns = ts_ns;
                trade_md.order_id = maker.exch_order_id;
                trade_md.aux_id = exch_order_id;
                trade_md.price_ticks = match_price;
                trade_md.qty = fill_qty;
                trade_md.msg_type = common::MdMsgType::kTrade;
                trade_md.side = common::Side::kSell;
                emit_md(sink, trade_md);

                if (maker_leaves == 0) {
                    const common::OrderId maker_exch_id = maker.exch_order_id;
                    order_map_.erase(ClientOrderKey{maker.client_id, maker.cl_order_id});
                    erase_from_level(level, maker_idx);
                    pool_.deallocate(maker_idx);

                    common::MdMessage del_md{};
                    del_md.symbol_id = cfg_.symbol_id;
                    del_md.seq_num = next_md_seq_++;
                    del_md.timestamp_ns = ts_ns;
                    del_md.order_id = maker_exch_id;
                    del_md.price_ticks = match_price;
                    del_md.qty = 0;
                    del_md.msg_type = common::MdMsgType::kCancelOrder;
                    del_md.side = common::Side::kBuy;
                    del_md.flags = kMdFlagFillUpdate;
                    emit_md(sink, del_md);
                } else {
                    maker.qty = maker_leaves;
                    level.total_qty -= fill_qty;

                    common::MdMessage mod_md{};
                    mod_md.symbol_id = cfg_.symbol_id;
                    mod_md.seq_num = next_md_seq_++;
                    mod_md.timestamp_ns = ts_ns;
                    mod_md.order_id = maker.exch_order_id;
                    mod_md.price_ticks = match_price;
                    mod_md.qty = maker_leaves;
                    mod_md.msg_type = common::MdMsgType::kModifyOrder;
                    mod_md.side = common::Side::kBuy;
                    mod_md.flags = kMdFlagFillUpdate;
                    emit_md(sink, mod_md);
                }
            }

            if (level.empty()) {
                bid_mask_.clear(best_bid_idx_);
                best_bid_idx_ = bid_mask_.find_max();
            }
        }
    }

    if (remaining == 0) {
        return;
    }

    if (order_type == common::OrderType::kMarket || tif != common::TimeInForce::kDay) {
        common::ExecReport cancel_rep{};
        cancel_rep.symbol_id = cfg_.symbol_id;
        cancel_rep.client_id = client_id;
        cancel_rep.exec_type = common::ExecType::kCanceled;
        cancel_rep.side = side;
        cancel_rep.seq_num = next_exec_seq_++;
        cancel_rep.exec_id = next_exec_id_++;
        cancel_rep.cl_order_id = cl_order_id;
        cancel_rep.exch_order_id = exch_order_id;
        cancel_rep.leaves_qty = 0;
        cancel_rep.transact_ts_ns = ts_ns;
        emit_exec(sink, cancel_rep);
        return;
    }

    const std::uint32_t node_idx = pool_.allocate();
    if (node_idx == kNullIdx) [[unlikely]] {
        common::ExecReport rej{};
        rej.symbol_id = cfg_.symbol_id;
        rej.client_id = client_id;
        rej.exec_type = common::ExecType::kRejected;
        rej.reject_reason = common::RejectReason::kPoolExhausted;
        rej.side = side;
        rej.seq_num = next_exec_seq_++;
        rej.exec_id = next_exec_id_++;
        rej.cl_order_id = cl_order_id;
        rej.exch_order_id = exch_order_id;
        rej.transact_ts_ns = ts_ns;
        emit_exec(sink, rej);
        return;
    }

    RestingOrder& resting = pool_[node_idx];
    resting.exch_order_id = exch_order_id;
    resting.cl_order_id = cl_order_id;
    resting.timestamp_ns = ts_ns;
    resting.price_ticks = limit_price_ticks;
    resting.qty = remaining;
    resting.client_id = client_id;
    resting.prev_idx = kNullIdx;
    resting.next_idx = kNullIdx;
    resting.level_idx = limit_level_idx;
    resting.side = side;

    if (!order_map_.insert(ClientOrderKey{client_id, cl_order_id}, node_idx)) [[unlikely]] {
        pool_.deallocate(node_idx);
        return;
    }

    if (side == common::Side::kBuy) {
        push_back_to_level(bids_[static_cast<std::size_t>(limit_level_idx)], node_idx);
        bid_mask_.set(limit_level_idx);
        best_bid_idx_ = std::max(best_bid_idx_, limit_level_idx);
    } else {
        push_back_to_level(asks_[static_cast<std::size_t>(limit_level_idx)], node_idx);
        ask_mask_.set(limit_level_idx);
        if (best_ask_idx_ == -1 || limit_level_idx < best_ask_idx_) {
            best_ask_idx_ = limit_level_idx;
        }
    }

    common::MdMessage add_md{};
    add_md.symbol_id = cfg_.symbol_id;
    add_md.seq_num = next_md_seq_++;
    add_md.timestamp_ns = ts_ns;
    add_md.order_id = exch_order_id;
    add_md.price_ticks = limit_price_ticks;
    add_md.qty = remaining;
    add_md.msg_type = common::MdMsgType::kAddOrder;
    add_md.side = side;
    emit_md(sink, add_md);
}

void MatchingEngine::handle_cancel_order(const common::ClientOrderMsg& msg,
                                         common::TimestampNs ts_ns,
                                         EventSink& sink) noexcept {
    const ClientOrderKey orig_key{msg.client_id, msg.orig_cl_order_id};
    const std::uint32_t node_idx = order_map_.find(orig_key);
    if (node_idx == kNullIdx) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kUnknownOrder, ts_ns);
        return;
    }

    const RestingOrder ord = pool_[node_idx];
    if (ord.side == common::Side::kBuy) {
        PriceLevel& level = bids_[static_cast<std::size_t>(ord.level_idx)];
        erase_from_level(level, node_idx);
        if (level.empty()) {
            bid_mask_.clear(ord.level_idx);
            if (ord.level_idx == best_bid_idx_) {
                best_bid_idx_ = bid_mask_.find_max();
            }
        }
    } else {
        PriceLevel& level = asks_[static_cast<std::size_t>(ord.level_idx)];
        erase_from_level(level, node_idx);
        if (level.empty()) {
            ask_mask_.clear(ord.level_idx);
            if (ord.level_idx == best_ask_idx_) {
                best_ask_idx_ = ask_mask_.find_min();
            }
        }
    }

    order_map_.erase(orig_key);
    pool_.deallocate(node_idx);

    common::ExecReport rep{};
    rep.symbol_id = cfg_.symbol_id;
    rep.client_id = msg.client_id;
    rep.exec_type = common::ExecType::kCanceled;
    rep.side = ord.side;
    rep.seq_num = next_exec_seq_++;
    rep.exec_id = next_exec_id_++;
    rep.cl_order_id = msg.orig_cl_order_id;
    rep.exch_order_id = ord.exch_order_id;
    rep.last_price_ticks = ord.price_ticks;
    rep.last_qty = ord.qty;
    rep.leaves_qty = 0;
    rep.transact_ts_ns = ts_ns;
    emit_exec(sink, rep);

    common::MdMessage del_md{};
    del_md.symbol_id = cfg_.symbol_id;
    del_md.seq_num = next_md_seq_++;
    del_md.timestamp_ns = ts_ns;
    del_md.order_id = ord.exch_order_id;
    del_md.price_ticks = ord.price_ticks;
    del_md.qty = 0;
    del_md.msg_type = common::MdMsgType::kCancelOrder;
    del_md.side = ord.side;
    emit_md(sink, del_md);
}

void MatchingEngine::handle_replace_order(const common::ClientOrderMsg& msg,
                                          common::TimestampNs ts_ns,
                                          EventSink& sink) noexcept {
    if (msg.symbol_id != cfg_.symbol_id) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kUnknownSymbol, ts_ns);
        return;
    }
    if (msg.qty <= 0) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kInvalidQty, ts_ns);
        return;
    }
    const int new_lvl = price_to_level(msg.price_ticks);
    if (new_lvl < 0) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kPriceOutOfRange, ts_ns);
        return;
    }

    const ClientOrderKey orig_key{msg.client_id, msg.orig_cl_order_id};
    const std::uint32_t node_idx = order_map_.find(orig_key);
    if (node_idx == kNullIdx) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kUnknownOrder, ts_ns);
        return;
    }

    const ClientOrderKey new_key{msg.client_id, msg.cl_order_id};
    if (msg.cl_order_id != msg.orig_cl_order_id && order_map_.find(new_key) != kNullIdx) [[unlikely]] {
        emit_reject(sink, msg, common::RejectReason::kDuplicateOrderId, ts_ns);
        return;
    }

    RestingOrder& ord = pool_[node_idx];
    if (msg.price_ticks == ord.price_ticks && msg.qty <= ord.qty) {
        const std::int64_t diff = ord.qty - msg.qty;
        ord.qty = msg.qty;
        ord.cl_order_id = msg.cl_order_id;
        if (ord.side == common::Side::kBuy) {
            bids_[static_cast<std::size_t>(ord.level_idx)].total_qty -= diff;
        } else {
            asks_[static_cast<std::size_t>(ord.level_idx)].total_qty -= diff;
        }
        if (msg.cl_order_id != msg.orig_cl_order_id) {
            order_map_.erase(orig_key);
            (void)order_map_.insert(new_key, node_idx);
        }

        common::ExecReport rep{};
        rep.symbol_id = cfg_.symbol_id;
        rep.client_id = msg.client_id;
        rep.exec_type = common::ExecType::kReplaced;
        rep.side = ord.side;
        rep.seq_num = next_exec_seq_++;
        rep.exec_id = next_exec_id_++;
        rep.cl_order_id = msg.cl_order_id;
        rep.exch_order_id = ord.exch_order_id;
        rep.last_price_ticks = ord.price_ticks;
        rep.last_qty = 0;
        rep.leaves_qty = ord.qty;
        rep.transact_ts_ns = ts_ns;
        emit_exec(sink, rep);

        common::MdMessage mod_md{};
        mod_md.symbol_id = cfg_.symbol_id;
        mod_md.seq_num = next_md_seq_++;
        mod_md.timestamp_ns = ts_ns;
        mod_md.order_id = ord.exch_order_id;
        mod_md.price_ticks = ord.price_ticks;
        mod_md.qty = ord.qty;
        mod_md.msg_type = common::MdMsgType::kModifyOrder;
        mod_md.side = ord.side;
        emit_md(sink, mod_md);
        return;
    }

    const RestingOrder old_ord = ord;
    if (old_ord.side == common::Side::kBuy) {
        PriceLevel& level = bids_[static_cast<std::size_t>(old_ord.level_idx)];
        erase_from_level(level, node_idx);
        if (level.empty()) {
            bid_mask_.clear(old_ord.level_idx);
            if (old_ord.level_idx == best_bid_idx_) {
                best_bid_idx_ = bid_mask_.find_max();
            }
        }
    } else {
        PriceLevel& level = asks_[static_cast<std::size_t>(old_ord.level_idx)];
        erase_from_level(level, node_idx);
        if (level.empty()) {
            ask_mask_.clear(old_ord.level_idx);
            if (old_ord.level_idx == best_ask_idx_) {
                best_ask_idx_ = ask_mask_.find_min();
            }
        }
    }
    order_map_.erase(orig_key);
    pool_.deallocate(node_idx);

    common::MdMessage del_md{};
    del_md.symbol_id = cfg_.symbol_id;
    del_md.seq_num = next_md_seq_++;
    del_md.timestamp_ns = ts_ns;
    del_md.order_id = old_ord.exch_order_id;
    del_md.price_ticks = old_ord.price_ticks;
    del_md.qty = 0;
    del_md.msg_type = common::MdMsgType::kCancelOrder;
    del_md.side = old_ord.side;
    emit_md(sink, del_md);

    const common::OrderId new_exch_id = next_exch_order_id_++;
    common::ExecReport rep{};
    rep.symbol_id = cfg_.symbol_id;
    rep.client_id = msg.client_id;
    rep.exec_type = common::ExecType::kReplaced;
    rep.side = old_ord.side;
    rep.seq_num = next_exec_seq_++;
    rep.exec_id = next_exec_id_++;
    rep.cl_order_id = msg.cl_order_id;
    rep.exch_order_id = new_exch_id;
    rep.last_price_ticks = msg.price_ticks;
    rep.last_qty = 0;
    rep.leaves_qty = msg.qty;
    rep.transact_ts_ns = ts_ns;
    emit_exec(sink, rep);

    execute_and_maybe_rest(msg.client_id, msg.cl_order_id, new_exch_id, old_ord.side,
                           common::OrderType::kLimit, common::TimeInForce::kDay,
                           new_lvl, msg.price_ticks, msg.qty, ts_ns, sink);
}

}  // namespace hft::exchange
