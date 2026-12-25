#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>
#include <utility>

#include "hft/common/platform.hpp"

namespace hft::telemetry {

template <typename T, std::size_t Capacity>
class ZeroCopySPSC {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of 2 >= 2");
    static_assert(std::is_nothrow_default_constructible_v<T> &&
                  std::is_nothrow_move_assignable_v<T>);
    static_assert(std::atomic<std::size_t>::is_always_lock_free,
                  "std::atomic<std::size_t> must be lock-free");

public:
    static constexpr std::size_t kMask = Capacity - 1;

    ZeroCopySPSC() noexcept = default;
    ZeroCopySPSC(const ZeroCopySPSC&) = delete;
    ZeroCopySPSC& operator=(const ZeroCopySPSC&) = delete;

    [[nodiscard]] HFT_FORCEINLINE T* get_write_slot() noexcept {
        const std::size_t write = write_idx_.load(std::memory_order_relaxed);
        if (write - cached_read_idx_ == Capacity) [[unlikely]] {
            cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
            if (write - cached_read_idx_ == Capacity) {
                return nullptr;
            }
        }
        return &buffer_[write & kMask];
    }

    HFT_FORCEINLINE void commit_write() noexcept {
        const std::size_t write = write_idx_.load(std::memory_order_relaxed);
        HFT_INVARIANT(write - cached_read_idx_ < Capacity);
        write_idx_.store(write + 1, std::memory_order_release);
    }

    [[nodiscard]] HFT_FORCEINLINE T* peek_read_slot() noexcept {
        const std::size_t read = read_idx_.load(std::memory_order_relaxed);
        if (read == cached_write_idx_) [[unlikely]] {
            cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
            if (read == cached_write_idx_) {
                return nullptr;
            }
        }
        return &buffer_[read & kMask];
    }

    HFT_FORCEINLINE void commit_read() noexcept {
        const std::size_t read = read_idx_.load(std::memory_order_relaxed);
        HFT_INVARIANT(read < cached_write_idx_);
        read_idx_.store(read + 1, std::memory_order_release);
    }

    template <typename Fn>
    HFT_FORCEINLINE std::size_t consume_batch(Fn&& fn, std::size_t max_batch = Capacity) noexcept {
        HFT_INVARIANT(max_batch >= 1);
        const std::size_t read = read_idx_.load(std::memory_order_relaxed);
        std::size_t avail = cached_write_idx_ - read;
        if (avail == 0) {
            cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
            avail = cached_write_idx_ - read;
            if (avail == 0) {
                return 0;
            }
        }
        const std::size_t count = avail < max_batch ? avail : max_batch;
        for (std::size_t i = 0; i < count; ++i) {
            fn(buffer_[(read + i) & kMask], i);
        }
        read_idx_.store(read + count, std::memory_order_release);
        return count;
    }

    [[nodiscard]] HFT_FORCEINLINE bool try_push(const T& item) noexcept {
        return try_emplace(item);
    }

    [[nodiscard]] HFT_FORCEINLINE bool try_push(T&& item) noexcept {
        return try_emplace(std::move(item));
    }

    template <typename... Args>
    [[nodiscard]] HFT_FORCEINLINE bool try_emplace(Args&&... args) noexcept {
        T* slot = get_write_slot();
        if (slot == nullptr) [[unlikely]] {
            return false;
        }
        *slot = T(std::forward<Args>(args)...);
        commit_write();
        return true;
    }

    [[nodiscard]] HFT_FORCEINLINE bool try_pop(T& out) noexcept {
        T* slot = peek_read_slot();
        if (slot == nullptr) [[unlikely]] {
            return false;
        }
        out = std::move(*slot);
        commit_read();
        return true;
    }

    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t write = write_idx_.load(std::memory_order_acquire);
        const std::size_t read = read_idx_.load(std::memory_order_acquire);
        return write - read;
    }

    [[nodiscard]] bool empty() const noexcept {
        return read_idx_.load(std::memory_order_acquire) ==
               write_idx_.load(std::memory_order_acquire);
    }

    [[nodiscard]] static constexpr std::size_t capacity() noexcept {
        return Capacity;
    }

private:
    HFT_ALIGN_CACHELINE std::atomic<std::size_t> write_idx_{0};
    std::size_t cached_read_idx_{0};

    HFT_ALIGN_CACHELINE std::atomic<std::size_t> read_idx_{0};
    mutable std::size_t cached_write_idx_{0};

    HFT_ALIGN_CACHELINE std::array<T, Capacity> buffer_{};
};

static_assert(alignof(ZeroCopySPSC<std::uint64_t, 8>) == common::kCacheLineSize);

}  // namespace hft::telemetry
