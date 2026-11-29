#pragma once
#include <windows.h>
#include <array>
#include <atomic>

// Owns only this application's callbacks. Stop is nonblocking; Drain must run
// after closing delivery and the UI, before callback-visible state is destroyed.
class BackgroundWork {
public:
    using Callback = DWORD (WINAPI*)(void*);
    using Cleanup = void (*)(void*) noexcept;
    explicit BackgroundWork(DWORD maximumThreads = 4) noexcept;
    ~BackgroundWork();
    BackgroundWork(const BackgroundWork&) = delete;
    BackgroundWork& operator=(const BackgroundWork&) = delete;
    // At most 16 outstanding requests. False retains caller ownership; true
    // guarantees exactly one cleanup, including canceled work. Cleanup cannot throw.
    bool Submit(Callback callback, void* context = nullptr, Cleanup cleanup = nullptr) noexcept;
    void Stop() noexcept;
    // Owner thread only: never call Drain concurrently or from an owned callback.
    void Drain() noexcept;
private:
    struct Slot {
        BackgroundWork* owner = nullptr;
        Callback callback = nullptr;
        void* context = nullptr;
        Cleanup cleanup = nullptr;
        PTP_WORK work = nullptr;
        std::atomic_bool finished{};
    };
    static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK);
    void Release(Slot& slot) noexcept;
    SRWLOCK lock_ = SRWLOCK_INIT;
    TP_CALLBACK_ENVIRON environment_{};
    PTP_POOL pool_ = nullptr;
    std::array<Slot, 16> slots_{};
    std::atomic_bool stopped_{};
};

// Posts and invalidation share a lock so a reused HWND never receives a late result.
class CompletionGate {
public:
    void Open(HWND recipient) noexcept;
    void Close() noexcept;
    bool Post(UINT message, WPARAM wp = 0, LPARAM lp = 0) noexcept;
private:
    SRWLOCK lock_ = SRWLOCK_INIT;
    HWND recipient_ = nullptr;
};

// UI-thread state: coalesce requests without accepting the obsolete result.
struct RefreshState {
    bool pending = false, dirty = false;
    bool Request() noexcept {
        if (pending) { dirty = true; return false; }
        pending = true;
        return true;
    }
    bool Complete() noexcept {
        pending = false;
        const bool retry = dirty;
        dirty = false;
        return retry;
    }
};
