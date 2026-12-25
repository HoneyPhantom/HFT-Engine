#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hft/common/book_types.hpp"
#include "hft/common/order_pool.hpp"
#include "hft/common/platform.hpp"
#include "hft/common/pricemap.hpp"
#include "hft/common/protocol.hpp"

namespace hft::feed {

inline constexpr int kMaxBookLevels = 4096;

struct alignas(64) MboOrder {
    common::OrderId order_id{0};
    std::int64_t price_ticks{0};
    std::int64_t qty{0};
    common::TimestampNs timestamp_ns{0};
    std::uint32_t prev_idx{common::kNullIdx};
    std::uint32_t next_idx{common::kNullIdx};
    int level_idx{0};
    common::Side side{common::Side::kBuy};
    std::uint8_t reserved[19]{};
};

static_assert(sizeof(MboOrder) == 64 && alignof(MboOrder) == 64);
static_assert(std::is_trivially_copyable_v<MboOrder>);

struct alignas(16) BookPriceLevel {
    std::int64_t total_qty{0};
    std::uint32_t head{common::kNullIdx};
    std::uint32_t tail{common::kNullIdx};

    [[nodiscard]] bool empty() const noexcept { return head == common::kNullIdx; }
};

static_assert(sizeof(BookPriceLevel) == 16 && alignof(BookPriceLevel) == 16);

struct OrderIdHasher {
    [[nodiscard]] HFT_FORCEINLINE std::size_t operator()(common::OrderId id) const noexcept {
        std::uint64_t x = id;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<std::size_t>(x ^ (x >> 31));
    }
};

struct BookConfig {
    common::Price base_price{common::Price::from_double(90.00)};
    common::Price tick_size{common::Price::from_ticks(100)};
    std::size_t max_orders{65536};
    common::SymbolId symbol_id{1};
};

class MboOrderBook {
public:
    explicit MboOrderBook(const BookConfig& cfg = {}) noexcept;

    void reset() noexcept;

    bool apply(const common::MdMessage& msg, common::TimestampNs local_ts_ns = 0) noexcept;
    bool apply_validated(const common::MdMessage& msg, common::TimestampNs local_ts_ns = 0) noexcept;

    [[nodiscard]] bool last_top_changed() const noexcept { return last_top_changed_; }
    [[nodiscard]] bool best_bid(common::Price& price, common::Qty& qty) const noexcept;
    [[nodiscard]] bool best_ask(common::Price& price, common::Qty& qty) const noexcept;
    [[nodiscard]] bool has_bbo() const noexcept {
        return best_bid_idx_ >= 0 && best_ask_idx_ >= 0 && best_ask_idx_ >= best_bid_idx_;
    }

    [[nodiscard]] std::int64_t spread_ticks() const noexcept;
    [[nodiscard]] double mid_price() const noexcept;
    [[nodiscard]] double micro_price() const noexcept;
    [[nodiscard]] double book_imbalance(std::size_t depth = 1) const noexcept;
    [[nodiscard]] std::int64_t ofi() const noexcept { return cumulative_ofi_; }
    [[nodiscard]] std::int64_t last_ofi_delta() const noexcept { return last_ofi_delta_; }
    [[nodiscard]] bool find_order(common::OrderId id, MboOrder& out) const noexcept;

    [[nodiscard]] std::size_t active_order_count() const noexcept { return pool_.active_count(); }
    [[nodiscard]] std::uint64_t update_count() const noexcept { return update_count_; }
    [[nodiscard]] std::uint64_t total_volume() const noexcept { return total_volume_; }
    [[nodiscard]] std::int64_t last_trade_price_ticks() const noexcept { return last_trade_price_ticks_; }
    [[nodiscard]] std::int64_t last_trade_qty() const noexcept { return last_trade_qty_; }
    [[nodiscard]] const BookConfig& config() const noexcept { return cfg_; }

    template <std::size_t Depth = 5>
    [[nodiscard]] common::BookSnapshot<Depth> snapshot() const noexcept {
        common::BookSnapshot<Depth> snap;
        snap.symbol_id = cfg_.symbol_id;
        snap.exchange_ts_ns = last_exchange_ts_ns_;
        snap.local_ts_ns = last_local_ts_ns_;
        snap.seq_num = last_seq_num_;
        snap.last_trade_price_ticks = last_trade_price_ticks_;
        snap.last_trade_qty = last_trade_qty_;
        snap.ofi = cumulative_ofi_;

        int b_idx = best_bid_idx_;
        std::size_t b_cnt = 0;
        while (b_idx != -1 && b_cnt < Depth) {
            snap.bids[b_cnt] = common::BookLevel{
                level_to_price(b_idx),
                bids_[static_cast<std::size_t>(b_idx)].total_qty};
            ++b_cnt;
            b_idx = bid_mask_.find_prev(b_idx);
        }
        snap.bid_depth = static_cast<std::uint8_t>(b_cnt);

        int a_idx = best_ask_idx_;
        std::size_t a_cnt = 0;
        while (a_idx != -1 && a_cnt < Depth) {
            snap.asks[a_cnt] = common::BookLevel{
                level_to_price(a_idx),
                asks_[static_cast<std::size_t>(a_idx)].total_qty};
            ++a_cnt;
            a_idx = ask_mask_.find_next(a_idx);
        }
        snap.ask_depth = static_cast<std::uint8_t>(a_cnt);
        snap.valid = (b_cnt > 0 && a_cnt > 0 && snap.asks[0].price_ticks >= snap.bids[0].price_ticks);
        return snap;
    }

private:
    struct BboState {
        std::int64_t bid_px{0};
        std::int64_t bid_qty{0};
        std::int64_t ask_px{0};
        std::int64_t ask_qty{0};
        bool has_bid{false};
        bool has_ask{false};
    };

    [[nodiscard]] BboState capture_bbo() const noexcept;
    void update_ofi(const BboState& before, const BboState& after) noexcept;

    [[nodiscard]] int price_to_level(std::int64_t price_ticks) const noexcept;
    [[nodiscard]] std::int64_t level_to_price(int level_idx) const noexcept;

    void push_back_to_level(BookPriceLevel& level, std::uint32_t node_idx) noexcept;
    void erase_from_level(BookPriceLevel& level, std::uint32_t node_idx) noexcept;
    void remove_order_node(std::uint32_t node_idx) noexcept;

    [[nodiscard]] bool is_within_top_levels(common::Side side, int lvl_idx) const noexcept;
    template <bool CheckMagic>
    bool apply_impl(const common::MdMessage& msg, common::TimestampNs local_ts_ns) noexcept;

    bool handle_add(const common::MdMessage& msg) noexcept;
    bool handle_modify(const common::MdMessage& msg) noexcept;
    bool handle_cancel(const common::MdMessage& msg) noexcept;

    HFT_ALIGN_CACHELINE common::Pricemap<kMaxBookLevels> bid_mask_;
    HFT_ALIGN_CACHELINE common::Pricemap<kMaxBookLevels> ask_mask_;
    HFT_ALIGN_CACHELINE std::array<BookPriceLevel, kMaxBookLevels> bids_{};
    HFT_ALIGN_CACHELINE std::array<BookPriceLevel, kMaxBookLevels> asks_{};
    common::OrderPool<MboOrder> pool_;
    common::FlatIndexMap<common::OrderId, OrderIdHasher> order_map_;
    BookConfig cfg_;
    common::TimestampNs last_exchange_ts_ns_{0};
    common::TimestampNs last_local_ts_ns_{0};
    common::SeqNum last_seq_num_{0};
    std::int64_t last_trade_price_ticks_{0};
    std::int64_t last_trade_qty_{0};
    std::uint64_t total_volume_{0};
    std::uint64_t update_count_{0};
    std::int64_t cumulative_ofi_{0};
    std::int64_t last_ofi_delta_{0};
    int best_bid_idx_{-1};
    int best_ask_idx_{-1};
    std::uint64_t tick_inv_mul_{0};
    std::uint64_t max_level_diff_{0};
    bool use_fast_div_{false};
    bool last_top_changed_{false};
};

}  // namespace hft::feed
