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
inline uint64_t steadyMillis() noexcept {
    return GetTickCount64();
}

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

using KernelHandle = UniqueHandle<HANDLE, CloseHandle, true>;
using RegKeyHandle = UniqueHandle<HKEY, RegCloseKey>;
using IconHandle = UniqueHandle<HICON, DestroyIcon>;
using FindHandle = UniqueHandle<HANDLE, FindClose, true>;

class CancelSource;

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

class SrwLock {
    friend class SrwLockGuard;
    SRWLOCK lock = SRWLOCK_INIT;
};
#elif defined(__APPLE__)
uint64_t steadyMillis() noexcept;

class CancelToken {
public:
    CancelToken() = default;

    bool stop_requested() const noexcept { return flag && flag->load(std::memory_order_acquire); }

    int event() const noexcept { return reader; }

    bool wait(unsigned milliseconds) const noexcept;

private:
    friend class CancelSource;

    CancelToken(const std::atomic<bool>* flag, int reader) : flag(flag), reader(reader) {}

    const std::atomic<bool>* flag{};
    int reader = -1;
};

class CancelSource {
public:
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

class SrwLock {
    friend class SrwLockGuard;
    std::mutex lock;
};
#endif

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
