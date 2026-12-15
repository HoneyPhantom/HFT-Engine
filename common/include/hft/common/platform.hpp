#pragma once

#include <cstddef>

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
