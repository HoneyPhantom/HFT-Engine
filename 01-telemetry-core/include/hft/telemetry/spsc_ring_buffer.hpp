#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>
#include <utility>

#include "hft/common/platform.hpp"

namespace hft::telemetry {

template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of 2 >= 2");
    static_assert(std::is_nothrow_default_constructible_v<T> &&
                  std::is_nothrow_move_assignable_v<T>);

public:
    static constexpr std::size_t kMask = Capacity - 1;

    SpscRingBuffer() noexcept = default;
    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    [[nodiscard]] HFT_FORCEINLINE bool try_push(const T& item) noexcept {
        return try_emplace(item);
    }

    [[nodiscard]] HFT_FORCEINLINE bool try_push(T&& item) noexcept {
        return try_emplace(std::move(item));
    }

    template <typename... Args>
    [[nodiscard]] HFT_FORCEINLINE bool try_emplace(Args&&... args) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - cached_head_ == Capacity) [[unlikely]] {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (tail - cached_head_ == Capacity) {
                return false;
            }
        }
        buffer_[tail & kMask] = T(std::forward<Args>(args)...);
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] HFT_FORCEINLINE bool try_pop(T& out) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (cached_tail_ == head) [[unlikely]] {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (cached_tail_ == head) {
                return false;
            }
        }
        out = std::move(buffer_[head & kMask]);
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return tail >= head ? (tail - head) : 0;
    }

    [[nodiscard]] bool empty() const noexcept {
        return head_.load(std::memory_order_acquire) ==
               tail_.load(std::memory_order_acquire);
    }

    [[nodiscard]] static constexpr std::size_t capacity() noexcept {
        return Capacity;
    }

private:
    HFT_ALIGN_CACHELINE std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};

    HFT_ALIGN_CACHELINE std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    HFT_ALIGN_CACHELINE std::array<T, Capacity> buffer_{};
};

}  // namespace hft::telemetry
