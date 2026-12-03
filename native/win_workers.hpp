#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <exception>
#include <semaphore>
#include <stdexcept>
#include <thread>

using dispatch_semaphore_t = HANDLE;
constexpr DWORD DISPATCH_TIME_FOREVER = INFINITE;
inline HANDLE dispatch_semaphore_create(long n) {
    return CreateSemaphoreW(nullptr, n, 1024, nullptr);
}
inline void dispatch_semaphore_signal(HANDLE h) { ReleaseSemaphore(h, 1, nullptr); }
inline void dispatch_semaphore_wait(HANDLE h, DWORD timeout) { WaitForSingleObject(h, timeout); }
inline void dispatch_release(HANDLE h) { CloseHandle(h); }

struct AudioPolicy {
    explicit AudioPolicy(bool live) {
        if (live)
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    }
};

// Run two pieces of the same block concurrently. Borrow the job storage
// until both pieces finish.
class BlockWorker {
    std::binary_semaphore ready{0}, finished{0};
    void *job = nullptr;
    void (*runJob)(void *) = nullptr;
    std::exception_ptr failure;
    std::thread worker;

  public:
    explicit BlockWorker(bool live) : worker([this, live] {
        AudioPolicy policy(live);
        for (;;) {
            ready.acquire();
            if (!runJob)
                return;
            try {
                runJob(job);
            } catch (...) {
                failure = std::current_exception();
            }
            finished.release();
        }
    }) {}

    ~BlockWorker() {
        runJob = nullptr;
        ready.release();
        worker.join();
    }

    template <class Job, class Local> void run(Job remote, Local local) {
        job = &remote;
        failure = nullptr;
        runJob = [](void *ptr) { (*static_cast<Job *>(ptr))(); };
        ready.release();
        try {
            local();
        } catch (...) {
            finished.acquire();
            throw;
        }
        finished.acquire();
        if (failure)
            std::rethrow_exception(failure);
    }
};
inline void hashTable(void *data, size_t size, unsigned char *hash) {
    if (size > MAXDWORD || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                                      static_cast<PUCHAR>(data), ULONG(size), hash, 32) < 0)
        throw std::runtime_error("Could not verify model table");
}
