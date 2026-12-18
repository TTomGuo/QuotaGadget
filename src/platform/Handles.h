// platform — Native resource ownership and cooperative cancellation primitives.
// Handles have a single owner. Cancellation observers may cross threads but borrow their source.

#pragma once
#include "core/Core.h"

#ifdef _WIN32
#include <windows.h>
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

    void close() noexcept {
        if (*this) Close(value);
        value = T{};
    }
};

// Choose the deleter by provenance. A search handle needs FindClose even though its type is HANDLE.
using KernelHandle = UniqueHandle<HANDLE, CloseHandle, true>;
using RegKeyHandle = UniqueHandle<HKEY, RegCloseKey>;
using IconHandle = UniqueHandle<HICON, DestroyIcon>;
using FindHandle = UniqueHandle<HANDLE, FindClose, true>;
#else
uint64_t steadyMillis() noexcept;
#endif

class CancelSource;

// A default token cannot stop. Other copies borrow the source flag and its wakeup event.
// Never close the handle or drain the pipe. A stop must remain visible to all observers.
class CancelToken {
#ifdef _WIN32
    using Event = HANDLE;
    Event signal{};
#else
    using Event = int;
    Event signal = -1;
#endif
    const std::atomic<bool>* cancelled{};
    friend class CancelSource;

    CancelToken(const std::atomic<bool>& flag, Event handle) : signal(handle), cancelled(&flag) {}

public:
    CancelToken() = default;

    bool stop_requested() const noexcept { return cancelled && cancelled->load(std::memory_order_acquire); }

    Event event() const noexcept { return signal; }

    // True on stop, false on timeout or a wait failure.
#ifdef _WIN32
    bool wait(DWORD milliseconds) const noexcept {
        if (signal) return WaitForSingleObject(signal, milliseconds) == WAIT_OBJECT_0;
        Sleep(milliseconds);
        return false;
    }
#else
    bool wait(unsigned milliseconds) const noexcept;
#endif
};

// Owns one sticky cancellation request. Publish the flag before signaling all waiters.
// Join or otherwise quiesce every observer before destroying the source.
class CancelSource {
    std::atomic<bool> cancelled{};
#ifdef _WIN32
    KernelHandle signal{CreateEventW(nullptr, TRUE, FALSE, nullptr)};

public:
    CancelSource() {
        if (!signal) fail("Could not create the cancellation event");
    }

    CancelToken token() const noexcept { return {cancelled, signal.value}; }

    void requestStop() noexcept {
        cancelled.store(true, std::memory_order_release);
        SetEvent(signal.value);
    }
#else
    int signal[2]{-1, -1};

public:
    CancelSource();
    ~CancelSource();

    CancelToken token() const noexcept { return {cancelled, signal[0]}; }

    void requestStop() noexcept;
#endif
};

} // namespace qg
