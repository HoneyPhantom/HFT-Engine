#pragma once

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <utility>

#if defined(__x86_64__) || defined(_M_X64)
#define HFT_ARCH_X86_64 1
#define HFT_ARCH_ARM64 0
#elif defined(__aarch64__) || defined(_M_ARM64)
#define HFT_ARCH_X86_64 0
#define HFT_ARCH_ARM64 1
#else
#error "Unsupported target architecture"
#endif

namespace hft::common {

#if HFT_ARCH_ARM64
inline constexpr std::size_t kCacheLineSize = 128;
#else
inline constexpr std::size_t kCacheLineSize = 64;
#endif

inline void cpu_relax() noexcept {
#if HFT_ARCH_X86_64
    __builtin_ia32_pause();
#elif HFT_ARCH_ARM64
    asm volatile("yield" ::: "memory");
#endif
}

inline void compiler_barrier() noexcept {
    asm volatile("" ::: "memory");
}

}  // namespace hft::common

#define HFT_ALIGN_CACHELINE alignas(::hft::common::kCacheLineSize)
#define HFT_FORCEINLINE __attribute__((always_inline)) inline
#define HFT_UNREACHABLE() ::std::unreachable()

#if defined(NDEBUG)
#define HFT_ASSUME(expr) [[assume(expr)]]
#define HFT_INVARIANT(expr) [[assume(expr)]]
#else
#define HFT_ASSUME(expr) [[assume(expr)]]
#define HFT_INVARIANT(expr)                                                      \
    do {                                                                         \
        if (!(expr)) [[unlikely]] {                                              \
            std::fprintf(stderr, "HFT_INVARIANT failed at %s:%d: %s\n",          \
                         __FILE__, __LINE__, #expr);                             \
            std::abort();                                                        \
        }                                                                        \
    } while (false)
#endif
