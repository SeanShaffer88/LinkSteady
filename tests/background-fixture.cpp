#include "../src/background_work.h"
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <thread>

struct Request {
    HANDLE started, release, cleaned;
    std::atomic<unsigned>* runs;
    std::atomic<unsigned>* cleanupCount;
    CompletionGate* gate;
    std::atomic<bool>* delivered;
};
void Cleanup(void* value) noexcept {
    auto* request = static_cast<Request*>(value);
    request->cleanupCount->fetch_add(1);
    if (request->cleaned) SetEvent(request->cleaned);
    delete request;
}
DWORD WINAPI Work(void* value) {
    const auto request = static_cast<Request*>(value);
    request->runs->fetch_add(1);
    if (request->started) SetEvent(request->started);
    if (request->release) WaitForSingleObject(request->release, 10000);
    if (request->gate) request->delivered->store(request->gate->Post(WM_APP + 1));
    return 0;
}
DWORD WINAPI Throw(void*) { throw std::runtime_error("fixture boundary"); }

int main() {
    RefreshState refresh;
    if (!refresh.Request() || refresh.Request() || refresh.Request() || !refresh.Complete() ||
        !refresh.Request() || refresh.Complete() || refresh.pending || refresh.dirty) return 1;
    // A rejected submission receives an unavailable completion through the same
    // UI state transition; the next request must still be accepted.
    if (!refresh.Request() || refresh.Complete() || !refresh.Request() || refresh.Complete()) return 2;
    const HWND window = CreateWindowExW(0, L"STATIC", L"LinkSteady fixture", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return 3;
    CompletionGate gate;
    gate.Open(window);
    if (!gate.Post(WM_APP + 1)) return 4;
    MSG message{};
    PeekMessageW(&message, window, WM_APP + 1, WM_APP + 1, PM_REMOVE);
    const HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE canceled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!started || !release || !canceled) return 5;
    std::atomic<unsigned> runs{}, cleaned{};
    std::atomic<bool> delivered{};
    BackgroundWork work(1);
    if (!work.Submit(Work, new Request{started, release, nullptr, &runs, &cleaned, &gate, &delivered}, Cleanup)) return 6;
    if (WaitForSingleObject(started, 5000) != WAIT_OBJECT_0) return 7;
    if (!work.Submit(Work, new Request{nullptr, nullptr, canceled, &runs, &cleaned, nullptr, nullptr}, Cleanup)) return 8;
    for (unsigned index = 0; index < 14; ++index)
        if (!work.Submit(Work, new Request{nullptr, nullptr, nullptr, &runs, &cleaned, nullptr, nullptr}, Cleanup)) return 15;
    auto* full = new Request{nullptr, nullptr, nullptr, &runs, &cleaned, nullptr, nullptr};
    if (work.Submit(Work, full, Cleanup)) return 16;
    Cleanup(full); // queue capacity also retains caller ownership on rejection
    gate.Close();
    work.Stop();
    auto* rejected = new Request{nullptr, nullptr, nullptr, &runs, &cleaned, nullptr, nullptr};
    if (work.Submit(Work, rejected, Cleanup)) return 9;
    Cleanup(rejected); // failed submission retains caller ownership
    const HANDLE drainStarted = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE drainFinished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!drainStarted || !drainFinished) return 14;
    std::thread drain([&] { SetEvent(drainStarted); work.Drain(); SetEvent(drainFinished); });
    const bool drainRunning = WaitForSingleObject(drainStarted, 5000) == WAIT_OBJECT_0;
    const bool waitedForRunningWork = drainRunning && WaitForSingleObject(drainFinished, 50) == WAIT_TIMEOUT;
    SetEvent(release);
    drain.join();
    const bool canceledCleaned = WaitForSingleObject(canceled, 0) == WAIT_OBJECT_0;
    CloseHandle(drainStarted); CloseHandle(drainFinished);
    const bool lateMessage = PeekMessageW(&message, window, WM_APP + 1, WM_APP + 1, PM_REMOVE) != FALSE;
    if (!canceledCleaned || !waitedForRunningWork || runs.load() != 1 || cleaned.load() != 18 || delivered.load() || lateMessage) {
        std::printf("FAIL: canceledCleaned=%d waitedForRunningWork=%d runs=%u cleanup=%u delivered=%d lateMessage=%d\n",
            canceledCleaned, waitedForRunningWork, runs.load(), cleaned.load(), delivered.load(), lateMessage);
        return 10;
    }
    {
        BackgroundWork exceptions(1);
        std::atomic<unsigned> exceptionCleanup{};
        auto* request = new Request{nullptr, nullptr, nullptr, &runs, &exceptionCleanup, nullptr, nullptr};
        // Wait for cleanup before draining, otherwise cancellation could bypass Throw.
        const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        request->cleaned = done;
        if (!exceptions.Submit(Throw, request, Cleanup)) return 11;
        if (WaitForSingleObject(done, 5000) != WAIT_OBJECT_0) return 12;
        exceptions.Drain();
        CloseHandle(done);
        if (exceptionCleanup.load() != 1) return 13;
    }
    {
        BackgroundWork reuse(1);
        const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!done) return 17;
        std::atomic<unsigned> reuseRuns{}, reuseCleanup{};
        for (unsigned index = 0; index < 32; ++index) {
            ResetEvent(done);
            if (!reuse.Submit(Work, new Request{nullptr, nullptr, done, &reuseRuns, &reuseCleanup, nullptr, nullptr}, Cleanup)) return 18;
            if (WaitForSingleObject(done, 5000) != WAIT_OBJECT_0) return 19;
        }
        reuse.Drain();
        CloseHandle(done);
        if (reuseRuns.load() != 32 || reuseCleanup.load() != 32) return 20;
    }
    CloseHandle(started); CloseHandle(release); CloseHandle(canceled);
    DestroyWindow(window);
    std::puts("PASS: coalesced refresh, canceled queue, drained running work, exact-once cleanup, exception boundary, bounded capacity/reuse, no late delivery.");
    return 0;
}
