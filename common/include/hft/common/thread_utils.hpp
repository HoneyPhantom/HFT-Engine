#pragma once

#include <cstdint>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif

namespace hft::common {

enum class ThreadPath : std::uint8_t {
    kHotRealtime = 0,
    kHotInteractive = 1,
    kColdBackground = 2,
};

struct CoreTopology {
    int hot_feed_core{0};
    int hot_strategy_core{1};
    int hot_exchange_core{2};
    int hot_maker_core{3};
    int cold_logger_core{4};
    int cold_control_core{5};
};

struct ThreadPinConfig {
    int core_id{-1};
    ThreadPath path{ThreadPath::kHotInteractive};
    std::uint32_t rt_comp_cycles{0};
    std::uint32_t rt_constraint_cycles{0};
};

[[nodiscard]] inline int hardware_core_count() noexcept {
#if defined(__APPLE__)
    int count = 0;
    std::size_t len = sizeof(count);
    if (::sysctlbyname("hw.ncpu", &count, &len, nullptr, 0) == 0 && count > 0) {
        return count;
    }
    return 1;
#elif defined(__linux__)
    const long count = ::sysconf(_SC_NPROCESSORS_ONLN);
    return count > 0 ? static_cast<int>(count) : 1;
#else
    return 1;
#endif
}

[[nodiscard]] inline const char* thread_path_name(ThreadPath path) noexcept {
    switch (path) {
        case ThreadPath::kHotRealtime:    return "hot_realtime";
        case ThreadPath::kHotInteractive: return "hot_interactive";
        case ThreadPath::kColdBackground: return "cold_background";
    }
    return "unknown";
}

inline bool pin_thread(const ThreadPinConfig& cfg) noexcept {
    bool ok = true;
    const int ncpu = hardware_core_count();
    const int target_core = (cfg.core_id >= 0 && ncpu > 0) ? (cfg.core_id % ncpu) : -1;

#if defined(__APPLE__)
    const qos_class_t qos = (cfg.path == ThreadPath::kColdBackground)
                                ? QOS_CLASS_UTILITY
                                : (cfg.path == ThreadPath::kHotInteractive
                                       ? QOS_CLASS_USER_INITIATED
                                       : QOS_CLASS_USER_INTERACTIVE);
    if (::pthread_set_qos_class_self_np(qos, 0) != 0) {
        ok = false;
    }

    const thread_port_t mach_thread = ::pthread_mach_thread_np(::pthread_self());
    if (target_core >= 0) {
        // Mach tag 0 means THREAD_AFFINITY_TAG_NULL (unpinned); shift by +1.
        // Note: Apple Silicon returns KERN_NOT_SUPPORTED for THREAD_AFFINITY_POLICY;
        // P-core vs E-core routing is enforced via QoS + TIME_CONSTRAINT above.
        thread_affinity_policy_data_t aff{target_core + 1};
        (void)::thread_policy_set(mach_thread, THREAD_AFFINITY_POLICY,
                                  reinterpret_cast<thread_policy_t>(&aff),
                                  THREAD_AFFINITY_POLICY_COUNT);
    }

    if (cfg.path == ThreadPath::kHotRealtime &&
        cfg.rt_comp_cycles > 0 && cfg.rt_constraint_cycles >= cfg.rt_comp_cycles) {
        thread_time_constraint_policy_data_t rt{};
        rt.period = 0;
        rt.computation = cfg.rt_comp_cycles;
        rt.constraint = cfg.rt_constraint_cycles;
        rt.preemptible = 0;
        (void)::thread_policy_set(mach_thread, THREAD_TIME_CONSTRAINT_POLICY,
                                  reinterpret_cast<thread_policy_t>(&rt),
                                  THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    }
#elif defined(__linux__)
    if (target_core >= 0) {
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(static_cast<std::size_t>(target_core), &cpuset);
        if (::pthread_setaffinity_np(::pthread_self(), sizeof(cpu_set_t), &cpuset) != 0) {
            ok = false;
        }
    }
    if (cfg.path == ThreadPath::kHotRealtime) {
        sched_param sp{};
        sp.sched_priority = 50;
        (void)::pthread_setschedparam(::pthread_self(), SCHED_FIFO, &sp);
    } else if (cfg.path == ThreadPath::kColdBackground) {
        sched_param sp{};
        sp.sched_priority = 0;
        (void)::pthread_setschedparam(::pthread_self(), SCHED_BATCH, &sp);
    }
#else
    (void)target_core;
#endif
    return ok;
}

inline void configure_hot_thread(int core_id = -1,
                                 std::uint32_t comp_cycles = 0,
                                 std::uint32_t constraint_cycles = 0) noexcept {
    ThreadPinConfig cfg;
    cfg.core_id = core_id;
    cfg.path = (constraint_cycles > 0 && comp_cycles > 0)
                   ? ThreadPath::kHotRealtime
                   : ThreadPath::kHotInteractive;
    cfg.rt_comp_cycles = comp_cycles;
    cfg.rt_constraint_cycles = constraint_cycles;
    (void)pin_thread(cfg);
}

}  // namespace hft::common
