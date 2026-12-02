#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <semaphore>
#include <stdexcept>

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
inline void hashTable(void *data, size_t size, unsigned char *hash) {
    if (size > MAXDWORD || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                                      static_cast<PUCHAR>(data), ULONG(size), hash, 32) < 0)
        throw std::runtime_error("Could not verify model table");
}
