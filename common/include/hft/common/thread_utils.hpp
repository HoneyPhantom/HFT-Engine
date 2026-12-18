#pragma once

#include <cstdint>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <pthread/qos.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace hft::common {

inline void configure_hot_thread(int core_id = -1,
                                 std::uint32_t comp_cycles = 0,
                                 std::uint32_t constraint_cycles = 0) noexcept {
#if defined(__APPLE__)
    (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    const thread_port_t mach_thread = pthread_mach_thread_np(pthread_self());
    if (core_id >= 0) {
        thread_affinity_policy_data_t aff{core_id};
        (void)thread_policy_set(mach_thread, THREAD_AFFINITY_POLICY,
                                reinterpret_cast<thread_policy_t>(&aff),
                                THREAD_AFFINITY_POLICY_COUNT);
    }
    if (comp_cycles > 0 && constraint_cycles >= comp_cycles) {
        thread_time_constraint_policy_data_t rt{};
        rt.period = 0;
        rt.computation = comp_cycles;
        rt.constraint = constraint_cycles;
        rt.preemptible = 0;
        (void)thread_policy_set(mach_thread, THREAD_TIME_CONSTRAINT_POLICY,
                                reinterpret_cast<thread_policy_t>(&rt),
                                THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    }
#elif defined(__linux__)
    if (core_id >= 0) {
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(core_id, &cpuset);
        (void)pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
    }
    if (constraint_cycles > 0) {
        sched_param sp{};
        sp.sched_priority = 50;
        (void)pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }
#else
    (void)core_id;
    (void)comp_cycles;
    (void)constraint_cycles;
#endif
}

}  // namespace hft::common
