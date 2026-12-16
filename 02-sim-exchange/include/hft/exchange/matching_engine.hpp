#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hft/common/protocol.hpp"
#include "hft/exchange/order_pool.hpp"
#include "hft/exchange/pricemap.hpp"

namespace hft::exchange {

inline constexpr int kMaxPriceLevels = 4096;
inline constexpr std::uint8_t kMdFlagFillUpdate = 0x01;

struct alignas(64) RestingOrder {
    std::int64_t qty{0};
    std::int64_t price_ticks{0};
    common::OrderId exch_order_id{0};
    common::OrderId cl_order_id{0};
    common::TimestampNs timestamp_ns{0};
    std::uint32_t client_id{0};
    std::uint32_t prev_idx{kNullIdx};
    std::uint32_t next_idx{kNullIdx};
    int level_idx{0};
    common::Side side{common::Side::kBuy};
    std::uint8_t reserved[7]{};
};

static_assert(sizeof(RestingOrder) == 64 && alignof(RestingOrder) == 64);
static_assert(std::is_trivially_copyable_v<RestingOrder>);

struct alignas(16) PriceLevel {
    std::int64_t total_qty{0};
    std::uint32_t head{kNullIdx};
    std::uint32_t tail{kNullIdx};

    [[nodiscard]] bool empty() const noexcept { return head == kNullIdx; }
};

static_assert(sizeof(PriceLevel) == 16 && alignof(PriceLevel) == 16);

#pragma pack(push, 4)
struct ClientOrderKey {
    common::OrderId cl_order_id{0};
    std::uint32_t client_id{0};

    constexpr bool operator==(const ClientOrderKey&) const noexcept = default;
};
#pragma pack(pop)

static_assert(sizeof(ClientOrderKey) == 12 && alignof(ClientOrderKey) == 4);

struct ClientOrderKeyHasher {
    [[nodiscard]] HFT_FORCEINLINE std::size_t operator()(const ClientOrderKey& k) const noexcept {
        std::uint64_t x = k.cl_order_id ^ (static_cast<std::uint64_t>(k.client_id) * 0x9E3779B97F4A7C15ULL);
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<std::size_t>(x ^ (x >> 31));
    }
};

struct ExchangeConfig {
    common::Price base_price{common::Price::from_double(90.00)};
    common::Price tick_size{common::Price::from_ticks(100)};
    std::size_t max_orders{65536};
    common::SymbolId symbol_id{1};
};

struct EventSink {
    void* ctx{nullptr};
    void (*on_exec)(void* ctx, const common::ExecReport& report) noexcept{nullptr};
    void (*on_md)(void* ctx, const common::MdMessage& msg) noexcept{nullptr};
};

class MatchingEngine {
public:
    explicit MatchingEngine(const ExchangeConfig& cfg = {}) noexcept;

    void reset() noexcept;

    void process_message(const common::ClientOrderMsg& msg,
                         common::TimestampNs ts_ns,
                         EventSink& sink) noexcept;

    [[nodiscard]] bool best_bid(common::Price& price, common::Qty& qty) const noexcept;
    [[nodiscard]] bool best_ask(common::Price& price, common::Qty& qty) const noexcept;
    [[nodiscard]] std::size_t active_order_count() const noexcept { return pool_.active_count(); }
    [[nodiscard]] const ExchangeConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint64_t exec_count() const noexcept { return next_exec_id_ - 1; }
    [[nodiscard]] std::uint64_t md_seq() const noexcept { return next_md_seq_ - 1; }

private:
    void handle_new_order(const common::ClientOrderMsg& msg,
                          common::TimestampNs ts_ns,
                          EventSink& sink) noexcept;
    void handle_cancel_order(const common::ClientOrderMsg& msg,
                             common::TimestampNs ts_ns,
                             EventSink& sink) noexcept;
    void handle_replace_order(const common::ClientOrderMsg& msg,
                              common::TimestampNs ts_ns,
                              EventSink& sink) noexcept;

    void execute_and_maybe_rest(std::uint32_t client_id,
                                common::OrderId cl_order_id,
                                common::OrderId exch_order_id,
                                common::Side side,
                                common::OrderType order_type,
                                common::TimeInForce tif,
                                int limit_level_idx,
                                std::int64_t limit_price_ticks,
                                std::int64_t qty,
                                common::TimestampNs ts_ns,
                                EventSink& sink) noexcept;

    [[nodiscard]] int price_to_level(std::int64_t price_ticks) const noexcept;
    [[nodiscard]] std::int64_t level_to_price(int level_idx) const noexcept;

    void push_back_to_level(PriceLevel& level, std::uint32_t node_idx) noexcept;
    void erase_from_level(PriceLevel& level, std::uint32_t node_idx) noexcept;
    void emit_exec(EventSink& sink, const common::ExecReport& report) noexcept;
    void emit_md(EventSink& sink, const common::MdMessage& msg) noexcept;
    void emit_reject(EventSink& sink,
                     const common::ClientOrderMsg& msg,
                     common::RejectReason reason,
                     common::TimestampNs ts_ns) noexcept;

    HFT_ALIGN_CACHELINE Pricemap<kMaxPriceLevels> bid_mask_;
    HFT_ALIGN_CACHELINE Pricemap<kMaxPriceLevels> ask_mask_;
    HFT_ALIGN_CACHELINE std::array<PriceLevel, kMaxPriceLevels> bids_{};
    HFT_ALIGN_CACHELINE std::array<PriceLevel, kMaxPriceLevels> asks_{};
    OrderPool<RestingOrder> pool_;
    FlatIndexMap<ClientOrderKey, ClientOrderKeyHasher> order_map_;
    ExchangeConfig cfg_;
    common::OrderId next_exch_order_id_{1};
    std::uint64_t next_exec_id_{1};
    common::SeqNum next_exec_seq_{1};
    common::SeqNum next_md_seq_{1};
    int best_bid_idx_{-1};
    int best_ask_idx_{-1};
};

}  // namespace hft::exchange
