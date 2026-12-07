#include "network.h"
#include "background_work.h"
#include "maintenance.h"
#include "version.h"
#include <shellapi.h>
#include <iphlpapi.h>
#include <array>
#include <atomic>
#include <cstring>
#include <iterator>
#include <new>
#include <utility>

namespace {
constexpr wchar_t kTitle[] = L"LinkSteady";
constexpr wchar_t kVersionTitle[] = L"LinkSteady " LINKSTEADY_VERSION_W;
constexpr wchar_t kClass[] = L"LinkSteady.TrayWindow";
constexpr UINT kIconId = 1;
constexpr UINT kTray = WM_APP + 1, kNetwork = WM_APP + 2, kChecked = WM_APP + 3, kOptimizerDone = WM_APP + 4,
               kConnectionReady = WM_APP + 5, kTrayProbeReady = WM_APP + 6, kOptimizerReady = WM_APP + 7,
               kLadderDone = WM_APP + 8;
constexpr UINT_PTR kWatchdogTimer = 1;
constexpr UINT kWatchdogIntervalMs = 120000;
enum Menu : UINT { Check = 1, CheckConnection, ShowWifi, CheckLatency, CopyDiagnostics,
                   OptimizerToggle, Startup, Exit };
enum class TrayProbe { None, Wifi, Latency };

struct State {
    NOTIFYICONDATAW icon{};
    UINT taskbarCreated = 0;
    HANDLE routes = nullptr, interfaces = nullptr;
    HANDLE optimizerProcess = nullptr, optimizerWait = nullptr;
    OptimizerOperation optimizerOperation = OptimizerOperation::Install;
    TcpStatus status;
    RefreshState tcpRefresh, optimizerRefresh;
    bool showResult = false, menuOpen = false, optimizerReady = false;
    TaskObservation optimizer;
    bool checkedOnce = false;
    bool iconAdded = false, iconV4 = false;
    std::atomic_bool networkQueued{};
    std::atomic<ULONG64> networkGeneration{};
    ULONG64 connectionGeneration = 0;
    ULONG64 pendingConnectionGeneration = 0;
    ConnectionCheck connectionCheck;
    bool hasConnectionCheck = false;
    unsigned failures = 0;
    std::wstring lastAction;
} state;

BackgroundWork background;
CompletionGate delivery;
struct OptimizerLookup {
    SRWLOCK lock = SRWLOCK_INIT;
    TaskObservation result;
} optimizerLookup;

struct ConnectionLookup {
    std::atomic_bool pending{};
    SRWLOCK lock = SRWLOCK_INIT;
    HWND recipient = nullptr;
    bool watchdog = false;
    ConnectionCheck result;
} connectionLookup;

struct TrayProbeLookup {
    std::atomic<TrayProbe> pending{TrayProbe::None};
    SRWLOCK lock = SRWLOCK_INIT;
    HWND recipient = nullptr;
    ULONG64 generation = 0;
    WifiDetails wifi;
    LatencyCheck latency;
} trayProbe;

struct LadderLookup {
    std::atomic_bool pending{};
    SRWLOCK lock = SRWLOCK_INIT;
    int step = 0;
    bool success = false;
} ladder;

bool OperationPending() {
    return state.optimizerProcess != nullptr;
}

DWORD WINAPI QueryTcp(void*) {
    const auto generation = state.networkGeneration.load();
    TcpStatus status;
    try { status = ReadTcpStatus(); } catch (...) {}
    const auto packed = status.available()
        ? static_cast<WPARAM>(status.local + 1) | (static_cast<WPARAM>(status.policy) << 8) |
          (static_cast<WPARAM>(status.effective) << 16)
        : 0;
    delivery.Post(kChecked, packed, static_cast<LPARAM>(generation));
    return 0;
}

std::wstring OptimizerStatusText() {
    if (!state.optimizerReady) return L"Optimizer: Checking...";
    switch (state.optimizer.state) {
    case SettingState::On: return L"Optimizer: On — tweaks checked every 5 minutes";
    case SettingState::Off: return OptimizerPaused() ? L"Optimizer: Paused" : L"Optimizer: Off";
    case SettingState::Disabled: return L"Optimizer: Needs attention";
    case SettingState::Foreign: return L"Optimizer: Task name already in use";
    default: return L"Optimizer: Status unavailable";
    }
}

void UpdateTip() {
    if (!state.iconAdded) return;
    const auto tip = !state.optimizerReady ? L"LinkSteady: Checking..."
        : state.optimizer.state == SettingState::On ? L"LinkSteady: Optimizer on"
        : state.optimizer.state == SettingState::Off ? L"LinkSteady: Optimizer paused"
        : L"LinkSteady: Optimizer needs attention";
    wcsncpy_s(state.icon.szTip, tip, _TRUNCATE);
    const UINT previousFlags = state.icon.uFlags;
    state.icon.uFlags = NIF_TIP | NIF_SHOWTIP;
    Shell_NotifyIconW(NIM_MODIFY, &state.icon);
    state.icon.uFlags = previousFlags;
}

void CheckTcp(HWND window, bool display) {
    state.showResult = state.showResult || display;
    if (!state.tcpRefresh.Request()) return;
    if (!background.Submit(QueryTcp)) PostMessageW(window, kChecked, 0, static_cast<LPARAM>(state.networkGeneration.load()));
}

void AddIcon(HWND window) {
    state.icon = {};
    state.icon.cbSize = sizeof(state.icon);
    state.icon.hWnd = window;
    state.icon.uID = kIconId;
    state.icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    state.icon.uCallbackMessage = kTray;
    state.icon.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    if (!state.icon.hIcon) state.icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(state.icon.szTip, L"LinkSteady");
    state.iconAdded = Shell_NotifyIconW(NIM_ADD, &state.icon) != FALSE;
    state.icon.uVersion = NOTIFYICON_VERSION_4;
    state.iconV4 = state.iconAdded && Shell_NotifyIconW(NIM_SETVERSION, &state.icon) != FALSE;
    UpdateTip();
}

void Inform(HWND window, const wchar_t* message, UINT icon = MB_ICONINFORMATION, const wchar_t* title = kTitle) {
    MessageBoxW(window, message, title, MB_OK | icon);
}

bool CopyClipboardText(HWND window, const wchar_t* text, DWORD expectedSequence) {
    const auto bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    const auto memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    auto* destination = GlobalLock(memory);
    if (!destination) {
        GlobalFree(memory);
        return false;
    }
    memcpy(destination, text, bytes);
    GlobalUnlock(memory);

    bool copied = false;
    if (OpenClipboard(window)) {
        if (!expectedSequence || GetClipboardSequenceNumber() == expectedSequence)
            copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        CloseClipboard();
    }
    if (!copied) GlobalFree(memory);
    return copied;
}

ConnectionCheckAge LastConnectionAge(ULONG64 generation) {
    if (!state.hasConnectionCheck)
        return connectionLookup.pending.load() ? ConnectionCheckAge::Pending : ConnectionCheckAge::None;
    if (state.connectionGeneration != generation) return ConnectionCheckAge::Stale;
    if (!state.routes || !state.interfaces) return ConnectionCheckAge::Unverified;
    return ConnectionCheckAge::Current;
}

DWORD WINAPI QueryConnection(void*) {
    ConnectionCheck result;
    try { result = ReadConnectionCheck(); } catch (...) {
        result.nameError = WSASYSCALLFAILURE;
        result.httpsError = ERROR_GEN_FAILURE;
    }
    AcquireSRWLockExclusive(&connectionLookup.lock);
    connectionLookup.result = result;
    if (!connectionLookup.recipient || !delivery.Post(kConnectionReady))
        connectionLookup.pending.store(false);
    ReleaseSRWLockExclusive(&connectionLookup.lock);
    return 0;
}

void StartConnectionCheck(HWND window, bool silent) {
    if (connectionLookup.pending.load()) return;
    const auto generation = state.networkGeneration.load();
    AcquireSRWLockExclusive(&connectionLookup.lock);
    connectionLookup.recipient = window;
    connectionLookup.watchdog = silent;
    connectionLookup.pending.store(true);
    ReleaseSRWLockExclusive(&connectionLookup.lock);
    if (!background.Submit(QueryConnection)) {
        connectionLookup.pending.store(false);
        if (!silent) Inform(window, L"Could not start the connection check.", MB_ICONWARNING, L"Check Connection");
        return;
    }
    state.pendingConnectionGeneration = generation;
}

bool FlushDnsStep() {
    wchar_t system[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(system, static_cast<UINT>(std::size(system)));
    if (!length || length >= std::size(system)) return false;
    const auto executable = std::wstring(system) + L"\\ipconfig.exe";
    auto command = std::wstring(L"\"") + executable + L"\" /flushdns";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, system, &startup, &process)) return false;
    const auto waited = WaitForSingleObject(process.hProcess, 15000);
    DWORD code = 1;
    if (waited == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return waited == WAIT_OBJECT_0 && code == 0;
}

bool RenewDhcpStep() {
    const auto target = ReadDhcpTarget();
    if (!target.luid) return false;
    const auto result = RenewDhcpLease(target.luid);
    return result.requested && result.error == NO_ERROR;
}

struct LadderRequest {
    int step;
};

DWORD WINAPI RunLadderStep(void* context) {
    const auto request = static_cast<LadderRequest*>(context);
    bool success = false;
    try {
        if (request->step == 1) success = FlushDnsStep();
        else if (request->step == 2) success = RenewDhcpStep();
        else success = RunOptimizerTaskNow();
    } catch (...) { success = false; }
    AcquireSRWLockExclusive(&ladder.lock);
    ladder.step = request->step;
    ladder.success = success;
    if (!delivery.Post(kLadderDone)) ladder.pending.store(false);
    ReleaseSRWLockExclusive(&ladder.lock);
    return 0;
}

void StartLadderStep(HWND window, int step) {
    if (ladder.pending.load()) return;
    auto* request = new (std::nothrow) LadderRequest{step};
    ladder.pending.store(request != nullptr);
    if (!request || !background.Submit(RunLadderStep, request,
            [](void* value) noexcept { delete static_cast<LadderRequest*>(value); })) {
        delete request;
        ladder.pending.store(false);
        return;
    }
    (void)window;
}

void ReportLadderStep(HWND) {
    AcquireSRWLockExclusive(&ladder.lock);
    const int step = ladder.step;
    const bool success = ladder.success;
    ladder.pending.store(false);
    ReleaseSRWLockExclusive(&ladder.lock);
    if (step == 1)
        state.lastAction = success ? L"Automatic repair: cleared the DNS cache."
                                   : L"Automatic repair: could not clear the DNS cache.";
    else if (step == 2)
        state.lastAction = success ? L"Automatic repair: renewed the DHCP lease."
                                   : L"Automatic repair: could not renew the DHCP lease.";
    else if (step == 3)
        state.lastAction = success ? L"Automatic repair: re-ran the optimizer to re-apply the tweaks."
                                   : L"Automatic repair: could not re-run the optimizer task.";
}

// The watchdog's silent connection check: repeated failures climb a repair
// ladder (flush DNS, renew DHCP, re-apply the tweaks) with no prompts. The
// results only change the status text shown in the menu and diagnostics.
void EvaluateWatchdog(HWND window) {
    if (state.connectionGeneration != state.networkGeneration.load()) return;
    const auto& check = state.connectionCheck;
    const bool healthy = check.nameError == 0 && check.httpStatus != 0;
    if (healthy) {
        state.failures = 0;
        return;
    }
    ++state.failures;
    const int step = state.failures > 3 ? 3 : static_cast<int>(state.failures);
    StartLadderStep(window, step);
}

void ReportConnectionCheck(HWND window) {
    AcquireSRWLockExclusive(&connectionLookup.lock);
    state.connectionCheck = connectionLookup.result;
    const bool watchdog = connectionLookup.watchdog;
    connectionLookup.pending.store(false);
    ReleaseSRWLockExclusive(&connectionLookup.lock);
    state.hasConnectionCheck = true;
    state.connectionGeneration = state.pendingConnectionGeneration;
    if (watchdog) {
        EvaluateWatchdog(window);
        return;
    }
    const auto age = LastConnectionAge(state.networkGeneration.load());
    if (age == ConnectionCheckAge::Stale) {
        Inform(window, L"The network changed during the connection check. Run it again for the active connection.",
            MB_ICONWARNING, L"Connection Check");
        return;
    }
    auto report = DescribeConnectionCheck(state.connectionCheck);
    if (age == ConnectionCheckAge::Unverified)
        report += L"\r\n\r\nWindows network change tracking was unavailable during this check.";
    Inform(window, report.c_str(), MB_ICONINFORMATION, L"Connection Check");
}

DWORD WINAPI ReadTrayProbe(void*) {
    const auto operation = trayProbe.pending.load();
    WifiDetails wifi;
    LatencyCheck latency;
    try {
        if (operation == TrayProbe::Wifi) wifi = ReadWifiDetails();
        if (operation == TrayProbe::Latency) latency = ReadLatency();
    } catch (...) {}

    AcquireSRWLockExclusive(&trayProbe.lock);
    trayProbe.wifi = wifi;
    trayProbe.latency = latency;
    if (!trayProbe.recipient || !delivery.Post(kTrayProbeReady))
        trayProbe.pending.store(TrayProbe::None);
    ReleaseSRWLockExclusive(&trayProbe.lock);
    return 0;
}

const wchar_t* TrayProbeTitle(TrayProbe operation) {
    return operation == TrayProbe::Wifi ? L"Wi-Fi Details" : L"Check Latency";
}

void StartTrayProbe(HWND window, TrayProbe operation) {
    if (trayProbe.pending.load() != TrayProbe::None) return;
    AcquireSRWLockExclusive(&trayProbe.lock);
    trayProbe.recipient = window;
    trayProbe.generation = state.networkGeneration.load();
    trayProbe.pending.store(operation);
    ReleaseSRWLockExclusive(&trayProbe.lock);
    if (!background.Submit(ReadTrayProbe)) {
        trayProbe.pending.store(TrayProbe::None);
        Inform(window, L"Could not start the request.", MB_ICONWARNING, TrayProbeTitle(operation));
    }
}

void ReportTrayProbe(HWND window) {
    AcquireSRWLockExclusive(&trayProbe.lock);
    const auto operation = trayProbe.pending.exchange(TrayProbe::None);
    const auto generation = trayProbe.generation;
    const auto wifi = trayProbe.wifi;
    const auto latency = trayProbe.latency;
    ReleaseSRWLockExclusive(&trayProbe.lock);
    if (operation == TrayProbe::None) return;

    const auto title = TrayProbeTitle(operation);
    if (generation != state.networkGeneration.load()) {
        Inform(window, L"The network changed during the request. Try again.", MB_ICONWARNING, title);
        return;
    }
    auto report = operation == TrayProbe::Wifi ? DescribeWifiDetails(wifi) : DescribeLatency(latency);
    if (!state.routes || !state.interfaces)
        report += L"\r\n\r\nWindows network change tracking was unavailable.";
    Inform(window, report.c_str(), MB_ICONINFORMATION, title);
}

void CopyConnectionDiagnostics(HWND window) {
    const auto generation = state.networkGeneration.load();
    const auto sequence = GetClipboardSequenceNumber();
    const auto details = ReadConnectionDetails(true);
    if (generation != state.networkGeneration.load()) {
        Inform(window, L"The network changed while gathering diagnostics. Try again.",
            MB_ICONWARNING, L"Copy Diagnostics");
        return;
    }
    auto report = std::wstring(kVersionTitle) + L"\r\n" +
        DescribeDiagnostics(details, state.status, LastConnectionAge(generation), state.connectionCheck, true);
    report += L"\r\n" + OptimizerStatusText();
    if (!state.lastAction.empty()) report += L"\r\n" + state.lastAction;
    if (state.hasConnectionCheck && connectionLookup.pending.load())
        report += L"\r\n\r\nConnection Check: In Progress";
    if (sequence && CopyClipboardText(window, report.c_str(), sequence))
        Inform(window, L"Diagnostics copied.", MB_ICONINFORMATION, L"Copy Diagnostics");
    else Inform(window, L"Could not copy diagnostics. The clipboard may have changed or be busy. Try again.",
        MB_ICONWARNING, L"Copy Diagnostics");
}

void CALLBACK RepairComplete(void*, BOOLEAN) {
    delivery.Post(kOptimizerDone);
}

DWORD WINAPI QueryOptimizer(void*) {
    TaskObservation result;
    try { result = ObserveOptimizer(); } catch (...) {}
    AcquireSRWLockExclusive(&optimizerLookup.lock);
    optimizerLookup.result = result;
    delivery.Post(kOptimizerReady);
    ReleaseSRWLockExclusive(&optimizerLookup.lock);
    return 0;
}

void RefreshOptimizer(HWND window) {
    if (!state.optimizerRefresh.Request()) return;
    if (!background.Submit(QueryOptimizer)) PostMessageW(window, kOptimizerReady, 1, 0);
}

void ReceiveOptimizer(HWND window, bool failed) {
    if (state.optimizerRefresh.Complete()) { RefreshOptimizer(window); return; }
    AcquireSRWLockExclusive(&optimizerLookup.lock);
    state.optimizer = failed ? TaskObservation{} : optimizerLookup.result;
    ReleaseSRWLockExclusive(&optimizerLookup.lock);
    state.optimizerReady = true;
    UpdateTip();
}

void StartOptimizerOperation(HWND window, OptimizerOperation operation) {
    if (OperationPending()) return;
    const DWORD error = LaunchOptimizerOperation(window, operation, state.optimizerProcess);
    if (error != ERROR_SUCCESS) {
        state.lastAction = error == ERROR_CANCELLED
            ? L"Optimizer change was canceled at the Windows approval prompt."
            : L"Optimizer change could not be started.";
        return;
    }
    state.optimizerOperation = operation;
    if (!RegisterWaitForSingleObject(&state.optimizerWait, state.optimizerProcess, RepairComplete, window,
                                     INFINITE, WT_EXECUTEONLYONCE)) {
        CloseHandle(state.optimizerProcess);
        state.optimizerProcess = nullptr;
        state.lastAction = L"Optimizer change started, but its result could not be tracked. Reopen the menu to check.";
        RefreshOptimizer(window);
    }
}

void FinishOptimizerOperation(HWND window) {
    if (!state.optimizerProcess || WaitForSingleObject(state.optimizerProcess, 0) != WAIT_OBJECT_0) return;
    DWORD code = MAXDWORD;
    GetExitCodeProcess(state.optimizerProcess, &code);
    if (state.optimizerWait) UnregisterWaitEx(state.optimizerWait, INVALID_HANDLE_VALUE);
    CloseHandle(state.optimizerProcess);
    state.optimizerWait = state.optimizerProcess = nullptr;
    state.optimizer = ObserveOptimizer();
    state.optimizerReady = true;
    if (VerifiedOptimizerChange(state.optimizerOperation, code, state.optimizer.state)) {
        state.lastAction = state.optimizerOperation == OptimizerOperation::Install
            ? L"Optimizer is on. Windows re-checks the tweaks every 5 minutes."
            : L"Optimizer is paused. Its task was removed and the recorded DNS servers were restored.";
    } else if (code == 30) {
        state.lastAction = L"Optimizer change stopped: a task with the same name already exists.";
    } else {
        state.lastAction = L"Optimizer change could not be verified. Open the menu and try again.";
    }
    UpdateTip();
    CheckTcp(window, false);
}

void ToggleOptimizer(HWND window) {
    if (OperationPending() || !state.optimizerReady) return;
    switch (state.optimizer.state) {
    case SettingState::On:
        SetOptimizerPaused(true);
        StartOptimizerOperation(window, OptimizerOperation::Remove);
        break;
    case SettingState::Off:
        SetOptimizerPaused(false);
        StartOptimizerOperation(window, OptimizerOperation::Install);
        break;
    case SettingState::Disabled:
        // An owned task with an altered or disabled schedule: remove it so it
        // can be installed cleanly from the same toggle afterwards.
        SetOptimizerPaused(true);
        StartOptimizerOperation(window, OptimizerOperation::Remove);
        break;
    default: break;
    }
}

void ToggleStartup(HWND window) {
    const auto current = ReadStartup();
    if ((current != SettingState::On && current != SettingState::Off) || !SetStartup(current == SettingState::Off))
        Inform(window, L"The Windows startup setting could not be updated.", MB_ICONWARNING);
}

void AppendSetting(HMENU menu, UINT command, SettingState status, const wchar_t* name, bool busy = false) {
    const auto text = std::wstring(name) +
        (status == SettingState::Foreign ? L" (name already in use)" :
         status == SettingState::Unavailable ? L" (unavailable)" :
         status == SettingState::Disabled ? L" (disabled or needs attention, remove...)" : L"");
    const UINT checked = status == SettingState::On ? MF_CHECKED : MF_UNCHECKED;
    const UINT availability = busy || status == SettingState::Foreign || status == SettingState::Unavailable
        ? MF_GRAYED : MF_ENABLED;
    AppendMenuW(menu, MF_STRING | checked | availability, command, text.c_str());
}

void ShowMenu(HWND window, POINT at) {
    if (state.menuOpen) return;
    state.menuOpen = true;
    CheckTcp(window, false);
    RefreshOptimizer(window);
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        state.menuOpen = false;
        return;
    }
    const auto title = !state.checkedOnce ? L"TCP auto-tuning: Checking..."
        : std::wstring(L"TCP auto-tuning (last check): ") + DescribeTcp(state.status);
    constexpr UINT label = MF_STRING | MF_GRAYED;
    AppendMenuW(menu, label, 0, title.c_str());
    AppendMenuW(menu, label, 0, DescribeLink(AF_INET).c_str());
    AppendMenuW(menu, label, 0, DescribeLink(AF_INET6).c_str());
    AppendMenuW(menu, label, 0, L"Local link rates are not internet speed");
    AppendMenuW(menu, label, 0, OptimizerStatusText().c_str());
    if (!state.lastAction.empty()) AppendMenuW(menu, label, 0, state.lastAction.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Check, L"&Check now");
    AppendMenuW(menu, MF_STRING | (connectionLookup.pending.load() ? MF_GRAYED : MF_ENABLED),
        CheckConnection, connectionLookup.pending.load() ? L"Checking Connection..." : L"Check C&onnection");
    const auto probe = trayProbe.pending.load();
    const auto probeFlags = MF_STRING | (probe == TrayProbe::None ? MF_ENABLED : MF_GRAYED);
    AppendMenuW(menu, probeFlags, ShowWifi, probe == TrayProbe::Wifi ? L"Reading Wi-Fi Details..." : L"&Wi-Fi Details");
    AppendMenuW(menu, probeFlags, CheckLatency, probe == TrayProbe::Latency ? L"Checking Latency..." : L"Check La&tency");
    AppendMenuW(menu, MF_STRING, CopyDiagnostics, L"Copy &Diagnostics");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    {
        std::wstring optimizerText = L"&Optimizer";
        UINT optimizerFlags = MF_STRING;
        if (!state.optimizerReady || OperationPending()) optimizerFlags |= MF_GRAYED;
        if (state.optimizerReady) {
            switch (state.optimizer.state) {
            case SettingState::On: optimizerText += L": On"; optimizerFlags |= MF_CHECKED; break;
            case SettingState::Off: optimizerText += OptimizerPaused() ? L": Paused" : L": Off"; break;
            case SettingState::Disabled: optimizerText += L": Needs attention (remove...)"; break;
            case SettingState::Foreign: optimizerText += L": Name already in use"; optimizerFlags |= MF_GRAYED; break;
            default: optimizerText += L": Unavailable"; optimizerFlags |= MF_GRAYED; break;
            }
        }
        AppendMenuW(menu, optimizerFlags, OptimizerToggle, optimizerText.c_str());
    }
    AppendSetting(menu, Startup, ReadStartup(), L"&Start with Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Exit, L"E&xit LinkSteady");

    SetForegroundWindow(window);
    const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                          at.x, at.y, window, nullptr);
    PostMessageW(window, WM_NULL, 0, 0);
    Shell_NotifyIconW(NIM_SETFOCUS, &state.icon);
    DestroyMenu(menu);
    switch (command) {
    case Check: CheckTcp(window, true); break;
    case CheckConnection: StartConnectionCheck(window, false); break;
    case ShowWifi: StartTrayProbe(window, TrayProbe::Wifi); break;
    case CheckLatency: StartTrayProbe(window, TrayProbe::Latency); break;
    case CopyDiagnostics: CopyConnectionDiagnostics(window); break;
    case OptimizerToggle: ToggleOptimizer(window); break;
    case Startup: ToggleStartup(window); break;
    case Exit: DestroyWindow(window); break;
    default: break;
    }
    state.menuOpen = false;
}

void NotifyNetwork(void*) {
    state.networkGeneration.fetch_add(1);
    if (!state.networkQueued.exchange(true) && !delivery.Post(kNetwork))
        state.networkQueued.store(false);
}
void CALLBACK RouteChanged(void* context, PMIB_IPFORWARD_ROW2, MIB_NOTIFICATION_TYPE) { NotifyNetwork(context); }
void CALLBACK InterfaceChanged(void* context, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) { NotifyNetwork(context); }

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (state.taskbarCreated && message == state.taskbarCreated) {
        AddIcon(window);
        return 0;
    }
    switch (message) {
    case kTray:
        if (state.iconV4 ? HIWORD(lp) == kIconId : wp == kIconId) {
            const auto event = state.iconV4 ? LOWORD(lp) : lp;
            if (event == WM_CONTEXTMENU || event == NIN_SELECT || event == NIN_KEYSELECT ||
                (!state.iconV4 && (event == WM_RBUTTONUP || event == WM_LBUTTONUP))) {
                POINT at{};
                // Use the tray icon bounds even for keyboard activation.
                NOTIFYICONIDENTIFIER id{};
                id.cbSize = sizeof(id);
                id.hWnd = window;
                id.uID = kIconId;
                RECT bounds{};
                if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &bounds))) {
                    at = {bounds.left + (bounds.right - bounds.left) / 2, bounds.top};
                } else if (!GetCursorPos(&at)) {
                    at = {0, 0};
                }
                ShowMenu(window, at);
            }
        }
        return 0;
    case kNetwork:
        state.networkQueued.store(false);
        CheckTcp(window, false);
        return 0;
    case kChecked: {
        if (static_cast<ULONG64>(lp) != state.networkGeneration.load()) state.tcpRefresh.dirty = true;
        if (state.tcpRefresh.Complete()) {
            CheckTcp(window, false);
            return 0;
        }
        state.checkedOnce = true;
        const int local = static_cast<int>(wp & 255) - 1;
        const int policy = static_cast<int>((wp >> 8) & 255);
        const int effective = static_cast<int>((wp >> 16) & 255);
        state.status = local >= 0 && local <= 4 && (policy <= 4 || policy >= 254) && effective <= 1
            ? TcpStatus{local, policy, effective} : TcpStatus{};
        UpdateTip();
        if (state.showResult) {
            state.showResult = false;
            auto result = std::wstring(L"TCP auto-tuning: ") + DescribeTcp(state.status) +
                L"\n\n" + DescribeLink(AF_INET) + L"\n" + DescribeLink(AF_INET6) +
                L"\n\nLocal link rates are not internet speed.";
            Inform(window, result.c_str());
        }
        return 0;
    }
    case kOptimizerDone: FinishOptimizerOperation(window); return 0;
    case kOptimizerReady: ReceiveOptimizer(window, wp != 0); return 0;
    case kConnectionReady: ReportConnectionCheck(window); return 0;
    case kTrayProbeReady: ReportTrayProbe(window); return 0;
    case kLadderDone: ReportLadderStep(window); return 0;
    case WM_TIMER:
        if (wp == kWatchdogTimer) StartConnectionCheck(window, true);
        return 0;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        delivery.Close();
        background.Stop();
        KillTimer(window, kWatchdogTimer);
        AcquireSRWLockExclusive(&connectionLookup.lock);
        connectionLookup.recipient = nullptr;
        ReleaseSRWLockExclusive(&connectionLookup.lock);
        AcquireSRWLockExclusive(&trayProbe.lock);
        trayProbe.recipient = nullptr;
        ReleaseSRWLockExclusive(&trayProbe.lock);
        if (state.routes) CancelMibChangeNotify2(state.routes);
        if (state.interfaces) CancelMibChangeNotify2(state.interfaces);
        if (state.optimizerWait) UnregisterWaitEx(state.optimizerWait, INVALID_HANDLE_VALUE);
        if (state.optimizerProcess) CloseHandle(state.optimizerProcess);
        if (state.iconAdded) Shell_NotifyIconW(NIM_DELETE, &state.icon);
        PostQuitMessage(0);
        return 0;
    default: return DefWindowProcW(window, message, wp, lp);
    }
}

void WriteDiagnostic(const char* report, int length) {
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    if (output && output != INVALID_HANDLE_VALUE && length > 0) {
        WriteFile(output, report, static_cast<DWORD>(length), &written, nullptr);
    }
}

int CheckCommand() {
    const auto status = ReadTcpStatus();
    char report[96]{};
    const int length = sprintf_s(report, "local=%d policy=%d effective=%d\r\n",
                                  status.local, status.policy, status.effective);
    WriteDiagnostic(report, length);
    return status.available() ? 0 : 2;
}

const char* SettingName(SettingState setting) {
    switch (setting) {
    case SettingState::Off: return "off";
    case SettingState::On: return "on";
    case SettingState::Disabled: return "disabled";
    case SettingState::Foreign: return "foreign";
    default: return "unavailable";
    }
}

int StatusCommand() {
    const auto tcp = ReadTcpStatus();
    const auto task = ObserveOptimizer();
    const auto startup = ReadStartup();
    char report[640]{};
    const int length = sprintf_s(report,
        "version=" LINKSTEADY_VERSION "\r\npid=%lu\r\n"
        "optimizerTask=\\LinkSteady-AutoOptimize\r\n"
        "optimizerState=%s\r\nexactLookup=0x%08lX\r\nrootEnumeration=0x%08lX\r\n"
        "optimizerPaused=%s\r\nstartup=%s\r\nlocal=%d policy=%d effective=%d\r\n",
        GetCurrentProcessId(), task.state == SettingState::Off ? "absent" : SettingName(task.state),
        static_cast<unsigned long>(task.exactLookup), static_cast<unsigned long>(task.rootEnumeration),
        OptimizerPaused() ? "yes" : "no", SettingName(startup), tcp.local, tcp.policy, tcp.effective);
    WriteDiagnostic(report, length);
    return tcp.available() && task.state != SettingState::Unavailable && startup != SettingState::Unavailable ? 0 : 2;
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    if (wcscmp(commandLine, L"--check") == 0) return CheckCommand();
    if (wcscmp(commandLine, L"--status") == 0) return StatusCommand();
    if (wcscmp(commandLine, L"--run-optimizer") == 0) return RunOptimizerPayload();
    if (*commandLine) return 64;
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\LinkSteady.Portable.Tray");
    if (!mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }
    state.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = instance;
    type.lpfnWndProc = WindowProc;
    type.lpszClassName = kClass;
    if (!RegisterClassExW(&type)) {
        CloseHandle(mutex);
        return 1;
    }
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, kTitle, WS_POPUP, 0, 0, 0, 0,
                                        nullptr, nullptr, instance, nullptr);
    if (!window) {
        CloseHandle(mutex);
        return 1;
    }
    delivery.Open(window);
    AddIcon(window);
    if (!state.iconAdded) {
        Inform(window, L"The Windows notification area could not start LinkSteady.", MB_ICONWARNING);
        DestroyWindow(window);
        CloseHandle(mutex);
        return 1;
    }
    if (NotifyRouteChange2(AF_UNSPEC, RouteChanged, window, FALSE, &state.routes) != NO_ERROR)
        state.routes = nullptr;
    if (NotifyIpInterfaceChange(AF_UNSPEC, InterfaceChanged, window, FALSE, &state.interfaces) != NO_ERROR)
        state.interfaces = nullptr;
    CheckTcp(window, false);
    SetTimer(window, kWatchdogTimer, kWatchdogIntervalMs, nullptr);

    // Zero configuration: on the first run only, start with Windows turns on
    // (unless the installer recorded the user's finish-screen choice), and
    // the one optimizer task installs with a single Windows approval prompt,
    // unless the user paused the optimizer earlier. Later runs never override
    // the tray's Start with Windows choice.
    bool installerChoice = true;
    const bool hasInstallerChoice = ConsumeInstallerStartupChoice(installerChoice);
    if (FirstRunPending()) {
        if (hasInstallerChoice) SetStartup(installerChoice);
        else if (ReadStartup() == SettingState::Off) SetStartup(true);
        MarkFirstRunSeen();
    }
    state.optimizer = ObserveOptimizer();
    state.optimizerReady = true;
    UpdateTip();
    if (state.optimizer.state == SettingState::Off && !OptimizerPaused())
        StartOptimizerOperation(window, OptimizerOperation::Install);

    MSG msg{};
    BOOL result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (result < 0 && IsWindow(window)) DestroyWindow(window);
    background.Drain();
    CloseHandle(mutex);
    return result < 0 ? 1 : static_cast<int>(msg.wParam);
}
