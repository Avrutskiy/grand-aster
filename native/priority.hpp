// Request the same scheduling class used by periodic audio work. No device
// settings are changed. The host thread's policy is restored on exit.
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
struct AudioPolicy {
    thread_port_t id = pthread_mach_thread_np(pthread_self());
    thread_time_constraint_policy_data_t original{};
    boolean_t standard = TRUE;
    bool set = false;
    static uint64_t ticks(uint64_t ns) {
        mach_timebase_info_data_t t;
        mach_timebase_info(&t);
        return ns * t.denom / t.numer;
    }
    explicit AudioPolicy(bool live = true) {
        if (!live)
            return;
#ifdef PERIODIC
        mach_msg_type_number_t n = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
        if (thread_policy_get(id, THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&original, &n,
                              &standard) != KERN_SUCCESS)
            return;
        thread_time_constraint_policy_data_t policy{
            uint32_t(ticks(2666667)), uint32_t(ticks(400000)), uint32_t(ticks(2400000)), TRUE};
        set = thread_policy_set(id, THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&policy, n) ==
              KERN_SUCCESS;
#endif
    }
    ~AudioPolicy() {
        if (set) {
            if (standard)
                thread_policy_set(id, THREAD_STANDARD_POLICY, nullptr, 0);
            else
                thread_policy_set(id, THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&original,
                                  THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        }
    }
};
