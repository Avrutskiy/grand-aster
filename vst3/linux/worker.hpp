#pragma once
#include <linux/sched.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <cstdint>
#include <cstdlib>

namespace aster_x86 {
// Only called on newly created private DSP threads. Short, periodic work
// otherwise looks like a low-frequency workload to schedutil. Request full
// capacity while runnable, without changing priority, affinity or policy.
// The hint disappears when the thread exits. Failure is harmless.
inline void prepareWorker() {
#if defined(SYS_sched_setattr) && defined(SYS_sched_getattr) && defined(SCHED_FLAG_UTIL_CLAMP_MIN) && defined(SCHED_FLAG_KEEP_ALL)
    if (std::getenv("ASTER_NO_CPU_HINT"))
        return;
    // Linux sched_attr v1. Including linux/sched/types.h alongside pthread.h
    // would define sched_param twice on glibc.
    struct Attr {
        uint32_t size, policy;
        uint64_t flags;
        int32_t nice;
        uint32_t priority;
        uint64_t runtime, deadline, period;
        uint32_t minUtil, maxUtil;
    } attr{};
    static_assert(sizeof(Attr) == 56);
    if (syscall(SYS_sched_getattr, 0, &attr, sizeof(attr), 0) != 0 ||
        attr.size < sizeof(attr) || attr.policy != SCHED_NORMAL ||
        attr.minUtil != 0 || attr.maxUtil != 1024 || (attr.flags & SCHED_FLAG_RESET_ON_FORK))
        return;
    attr.size = sizeof(attr);
    attr.flags = SCHED_FLAG_KEEP_ALL | SCHED_FLAG_UTIL_CLAMP_MIN;
    attr.minUtil = 1024;
    syscall(SYS_sched_setattr, 0, &attr, 0);
#endif
}
} // namespace aster_x86
