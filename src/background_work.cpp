#include "background_work.h"

BackgroundWork::BackgroundWork(DWORD maximumThreads) noexcept {
    InitializeThreadpoolEnvironment(&environment_);
    pool_ = CreateThreadpool(nullptr);
    if (pool_) {
        SetThreadpoolThreadMaximum(pool_, maximumThreads ? maximumThreads : 1);
        SetThreadpoolCallbackPool(&environment_, pool_);
    }
}
BackgroundWork::~BackgroundWork() {
    Drain();
    if (pool_) CloseThreadpool(pool_);
    DestroyThreadpoolEnvironment(&environment_);
}
void CALLBACK BackgroundWork::Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) {
    auto& slot = *static_cast<Slot*>(context);
    // A callback dispatched concurrently with Stop still releases its context,
    // but must not begin a user operation after shutdown was observed.
    if (!slot.owner->stopped_.load()) {
        try { slot.callback(slot.context); } catch (...) {}
    }
    if (slot.cleanup) slot.cleanup(slot.context);
    slot.finished.store(true);
}
void BackgroundWork::Release(Slot& slot) noexcept {
    if (!slot.work) return;
    WaitForThreadpoolWorkCallbacks(slot.work, TRUE);
    if (!slot.finished.load() && slot.cleanup) slot.cleanup(slot.context);
    CloseThreadpoolWork(slot.work);
    slot.work = nullptr;
    slot.callback = nullptr;
    slot.context = nullptr;
    slot.cleanup = nullptr;
}
bool BackgroundWork::Submit(Callback callback, void* context, Cleanup cleanup) noexcept {
    if (!callback) return false;
    AcquireSRWLockExclusive(&lock_);
    Slot* available = nullptr;
    if (!stopped_.load() && pool_) {
        for (auto& slot : slots_) {
            if (slot.work && slot.finished.load()) Release(slot);
            if (!slot.work && !available) available = &slot;
        }
    }
    bool submitted = false;
    if (available) {
        available->owner = this;
        available->callback = callback;
        available->context = context;
        available->cleanup = cleanup;
        available->finished.store(false);
        available->work = CreateThreadpoolWork(Run, available, &environment_);
        if (available->work) {
            SubmitThreadpoolWork(available->work);
            submitted = true;
        }
    }
    ReleaseSRWLockExclusive(&lock_);
    return submitted;
}
void BackgroundWork::Stop() noexcept {
    AcquireSRWLockExclusive(&lock_);
    stopped_.store(true);
    ReleaseSRWLockExclusive(&lock_);
}
void BackgroundWork::Drain() noexcept {
    Stop();
    // The UI is gone and submissions are closed. Wait outside its message loop;
    // Windows cannot safely terminate an in-progress COM/network operation.
    for (auto it = slots_.rbegin(); it != slots_.rend(); ++it) Release(*it);
}
void CompletionGate::Open(HWND recipient) noexcept {
    AcquireSRWLockExclusive(&lock_);
    recipient_ = recipient;
    ReleaseSRWLockExclusive(&lock_);
}
void CompletionGate::Close() noexcept { Open(nullptr); }
bool CompletionGate::Post(UINT message, WPARAM wp, LPARAM lp) noexcept {
    AcquireSRWLockShared(&lock_);
    const bool posted = recipient_ && PostMessageW(recipient_, message, wp, lp);
    ReleaseSRWLockShared(&lock_);
    return posted;
}
