// platform — Native resource ownership and cooperative cancellation primitives.
// Handles have a single owner. Cancellation observers may cross threads but borrow their source.

#pragma once
#include "core/Core.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mutex>
#endif
#include <atomic>
#include <cstdint>
#include <utility>

namespace qg {

#ifdef _WIN32
// Monotonic milliseconds for elapsed time and deadlines. Never persist this clock across launches.
inline uint64_t steadyMillis() noexcept {
    return GetTickCount64();
}

// Takes exclusive ownership of a native handle. Empty and moved-from handles are null. Kernel and
// search handles also treat INVALID_HANDLE_VALUE as empty. close() is idempotent.
template <class T, auto Close, bool HasInvalidSentinel = false> class UniqueHandle {
public:
    T value{};

    UniqueHandle() noexcept = default;

    explicit UniqueHandle(T handle) noexcept : value(handle) {}

    ~UniqueHandle() { close(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : value(std::exchange(other.value, T{})) {}

    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            close();
            value = std::exchange(other.value, T{});
        }
        return *this;
    }

    explicit operator bool() const noexcept {
        if constexpr (HasInvalidSentinel)
            return value && value != INVALID_HANDLE_VALUE;
        else
            return value != T{};
    }

    void close() noexcept;
};

template <class T, auto Close, bool HasInvalidSentinel>
void UniqueHandle<T, Close, HasInvalidSentinel>::close() noexcept {
    if (*this) Close(value);
    value = T{};
}

// Choose the deleter by provenance. A search handle needs FindClose even though its type is HANDLE.
using KernelHandle = UniqueHandle<HANDLE, CloseHandle, true>;
using RegKeyHandle = UniqueHandle<HKEY, RegCloseKey>;
using IconHandle = UniqueHandle<HICON, DestroyIcon>;
using FindHandle = UniqueHandle<HANDLE, FindClose, true>;

class CancelSource;

// A default token cannot stop. Other copies borrow the source flag and manual-reset event.
// Wait returns true on stop and false on timeout or a wait failure. Never close event() from a token.
class CancelToken {
public:
    CancelToken() = default;

    bool stop_requested() const noexcept { return cancelled && cancelled->load(std::memory_order_acquire); }

    HANDLE event() const noexcept { return signal; }

    bool wait(DWORD milliseconds) const noexcept {
        if (signal) return WaitForSingleObject(signal, milliseconds) == WAIT_OBJECT_0;
        Sleep(milliseconds);
        return false;
    }

private:
    friend class CancelSource;

    CancelToken(const std::atomic<bool>* flag, HANDLE handle) : cancelled(flag), signal(handle) {}

    const std::atomic<bool>* cancelled{};
    HANDLE signal{};
};

// Owns one sticky cancellation request. Publish the flag before signaling all waiters.
// Join or otherwise quiesce every observer before destroying the source.
class CancelSource {
    std::atomic<bool> cancelled{};
    KernelHandle signal{CreateEventW(nullptr, TRUE, FALSE, nullptr)};

public:
    CancelSource() {
        if (!signal) fail("Could not create the cancellation event");
    }

    CancelToken token() const noexcept { return CancelToken(&cancelled, signal.value); }

    void requestStop() noexcept {
        cancelled.store(true, std::memory_order_release);
        SetEvent(signal.value);
    }
};

// Exclusive, non-recursive lock. Keep its address stable through the last guard.
class SrwLock {
    friend class SrwLockGuard;
    SRWLOCK lock = SRWLOCK_INIT;
};
#elif defined(__APPLE__)
// Monotonic milliseconds in the same clock domain as process deadlines.
uint64_t steadyMillis() noexcept;

// Copies borrow both the atomic flag and the read end of the source pipe. A default token never stops.
class CancelToken {
public:
    CancelToken() = default;

    bool stop_requested() const noexcept { return flag && flag->load(std::memory_order_acquire); }

    // Borrowed poll descriptor, or -1 for a default token. Reading or closing it would affect other observers.
    int event() const noexcept { return reader; }

    // A default token sleeps until timeout. A true return means cancellation was observed.
    bool wait(unsigned milliseconds) const noexcept;

private:
    friend class CancelSource;

    CancelToken(const std::atomic<bool>* flag, int reader) : flag(flag), reader(reader) {}

    const std::atomic<bool>* flag{};
    int reader = -1;
};

// Noncopyable owner of the flag and wakeup pipe for one operation.
class CancelSource {
public:
    // Own both pipe ends until the last token is quiescent. Repeated requests do not enqueue more bytes.
    CancelSource();
    ~CancelSource();
    CancelSource(const CancelSource&) = delete;
    CancelSource& operator=(const CancelSource&) = delete;

    CancelToken token() const noexcept { return CancelToken(&cancelled, signal[0]); }

    void requestStop() noexcept;

private:
    std::atomic<bool> cancelled{};
    int signal[2]{-1, -1};
};

// A stable mutex with the same exclusive, non-recursive contract as the Windows lock.
class SrwLock {
    friend class SrwLockGuard;
    std::mutex lock;
};
#endif

// A guard releases on its acquiring thread. The cancellable constructor may return without ownership.
// Check both the guard and the stop token before starting work after a contested acquisition.
class SrwLockGuard {
    SrwLock* owner{};

public:
    explicit SrwLockGuard(SrwLock&) noexcept;
    SrwLockGuard(SrwLock&, CancelToken) noexcept;
    ~SrwLockGuard();
    SrwLockGuard(const SrwLockGuard&) = delete;
    SrwLockGuard& operator=(const SrwLockGuard&) = delete;

    explicit operator bool() const noexcept { return owner != nullptr; }
};

} // namespace qg
