#include "network.h"
#include "background_work.h"
#include "dns_compare.h"
#include "maintenance.h"
#include "adapter_tuning.h"
#include "tcp_tuning.h"
#include "vpn_advice.h"
#include "version.h"
#include <shellapi.h>
#include <iphlpapi.h>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

namespace {
constexpr wchar_t kTitle[] = L"LinkSteady";
constexpr wchar_t kEnrollmentTitle[] = L"LinkSteady " LINKSTEADY_VERSION_W;
constexpr wchar_t kClass[] = L"LinkSteady.TrayWindow";
constexpr UINT kIconId = 1;
constexpr UINT kTray = WM_APP + 1, kNetwork = WM_APP + 2, kChecked = WM_APP + 3, kRepaired = WM_APP + 4,
               kLeaseRenewed = WM_APP + 5, kPublicIpReady = WM_APP + 6, kConnectionReady = WM_APP + 7,
               kTrayProbeReady = WM_APP + 8, kTaskSettingsReady = WM_APP + 9;
constexpr UINT_PTR kTrafficTimer = 1;
enum Menu : UINT { Check = 1, Restore, Startup, AutoRepair, NetworkSettings, Exit, FlushDns, RenewDhcp, ProxySettings,
                   CopyLocalIp, CopyPublicIp, MeasureTraffic, CheckConnection, CopyDiagnostics,
                   ShowWifi, CheckLatency, CompareDns, EnableRss, MaintainRss, MaintainRsc, AdapterOptions, TcpOptions,
                   BandwidthSettings, BackgroundSettings, StartupSettings, WifiSettings, EthernetSettings, DriverSettings,
                   MaintainOffload, MaintainEcn, VpnGeneral, VpnNord, VpnProton, VpnExpress, VpnMullvad, VpnSurfshark };
enum class TrayProbe { None, Wifi, Latency, Dns, Vpn };

struct State {
    NOTIFYICONDATAW icon{};
    UINT taskbarCreated = 0;
    HANDLE routes = nullptr, interfaces = nullptr;
    HANDLE repairProcess = nullptr, repairWait = nullptr;
    RepairOperation repairOperation = RepairOperation::Manual;
    TcpStatus status;
    RefreshState tcpRefresh, tasksRefresh;
    bool showResult = false, menuOpen = false, tasksReady = false;
    TaskSettingsSnapshot taskSettings;
    bool renewingLease = false;
    bool editorPending = false;
    bool checkedOnce = false;
    bool iconAdded = false, iconV4 = false;
    std::atomic_bool networkQueued{};
    std::atomic<ULONG64> networkGeneration{};
    ULONG64 trafficGeneration = 0;
    TrafficReading trafficStart;
    ULONG64 connectionGeneration = 0;
    ULONG64 pendingConnectionGeneration = 0;
    ConnectionCheck connectionCheck;
    bool hasConnectionCheck = false;
} state;

BackgroundWork background;
CompletionGate delivery;
struct TaskLookup {
    SRWLOCK lock = SRWLOCK_INIT;
    TaskSettingsSnapshot result;
} taskLookup;

struct PublicIpLookup {
    std::atomic_bool pending{};
    SRWLOCK lock = SRWLOCK_INIT;
    bool ready = false;
    DWORD clipboardSequence = 0;
    std::array<wchar_t, INET6_ADDRSTRLEN> address{};
} publicIp;

struct ConnectionLookup {
    std::atomic_bool pending{};
    SRWLOCK lock = SRWLOCK_INIT;
    HWND recipient = nullptr;
    ConnectionCheck result;
} connectionLookup;

struct TrayProbeLookup {
    std::atomic<TrayProbe> pending{TrayProbe::None};
    SRWLOCK lock = SRWLOCK_INIT;
    HWND recipient = nullptr;
    ULONG64 generation = 0;
    WifiDetails wifi;
    LatencyCheck latency;
    std::array<wchar_t, 2048> dns{};
    std::array<wchar_t, 4096> vpn{};
    std::atomic<VpnProvider> provider{VpnProvider::General};
} trayProbe;

bool OperationPending() {
    return state.repairProcess || state.renewingLease;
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

void UpdateTip() {
    if (!state.iconAdded) return;
    const auto tip = state.trafficStart.luid ? L"LinkSteady: measuring adapter traffic..."
        : !state.checkedOnce ? L"LinkSteady: checking TCP auto-tuning..."
        : std::wstring(L"LinkSteady: TCP auto-tuning ") + DescribeTcp(state.status);
    wcsncpy_s(state.icon.szTip, tip.c_str(), _TRUNCATE);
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

void StartTrafficSample(HWND window) {
    if (state.trafficStart.luid) return;
    if (!state.routes || !state.interfaces) {
        Inform(window, L"Windows network change notifications are unavailable.", MB_ICONWARNING, L"Adapter traffic");
        return;
    }
    const auto generation = state.networkGeneration.load();
    auto start = ReadTraffic();
    if (!start.luid || generation != state.networkGeneration.load()) {
        Inform(window, L"Could not identify a stable default-route adapter. Try again.", MB_ICONWARNING, L"Adapter traffic");
        return;
    }
    if (!SetTimer(window, kTrafficTimer, kTrafficSampleMs, nullptr)) {
        Inform(window, L"Could not start the five-second sample.", MB_ICONWARNING, L"Adapter traffic");
        return;
    }
    state.trafficGeneration = generation;
    state.trafficStart = std::move(start);
    UpdateTip();
}

void FinishTrafficSample(HWND window) {
    if (!state.trafficStart.luid) return;
    KillTimer(window, kTrafficTimer);
    auto start = std::exchange(state.trafficStart, {});
    const auto end = ReadTraffic();
    const auto result = state.trafficGeneration == state.networkGeneration.load()
        ? DescribeTraffic(start, end) : std::wstring{};
    UpdateTip();
    if (result.empty())
        Inform(window, L"The network, counters, or timing changed during the sample. Try again.", MB_ICONWARNING, L"Adapter traffic");
    else Inform(window, result.c_str(), MB_ICONINFORMATION, L"Adapter traffic");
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

void CopyLocalAddress(HWND window) {
    const auto address = ReadLocalIp();
    if (address.empty()) {
        Inform(window, L"No usable local IP address was found for the default route.", MB_ICONWARNING);
        return;
    }
    if (CopyClipboardText(window, address.c_str(), 0)) Inform(window, L"Local IP address copied.");
    else Inform(window, L"Could not copy the local IP address. Try again.", MB_ICONWARNING);
}

DWORD WINAPI QueryPublicIp(void*) {
    std::wstring address;
    try { address = ReadPublicIp(); } catch (...) {}
    AcquireSRWLockExclusive(&publicIp.lock);
    wcscpy_s(publicIp.address.data(), publicIp.address.size(), address.c_str());
    publicIp.ready = true;
    if (!delivery.Post(kPublicIpReady)) {
        publicIp.ready = false;
        publicIp.pending.store(false);
    }
    ReleaseSRWLockExclusive(&publicIp.lock);
    return 0;
}

void CopyPublicAddress(HWND window) {
    if (publicIp.pending.load()) return;
    if (MessageBoxW(window,
        L"Look up and copy your public IP address?\n\nLinkSteady will contact api64.ipify.org over HTTPS. "
        L"The service will see the public IP address of this connection.",
        kTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    publicIp.clipboardSequence = GetClipboardSequenceNumber();
    publicIp.pending.store(true);
    if (!background.Submit(QueryPublicIp)) {
        publicIp.pending.store(false);
        Inform(window, L"Could not start the public IP lookup.", MB_ICONWARNING);
    }
}

void ReportPublicAddress(HWND window) {
    AcquireSRWLockExclusive(&publicIp.lock);
    if (!publicIp.ready) {
        ReleaseSRWLockExclusive(&publicIp.lock);
        return;
    }
    auto address = publicIp.address;
    publicIp.ready = false;
    publicIp.address.fill(0);
    publicIp.pending.store(false);
    ReleaseSRWLockExclusive(&publicIp.lock);
    if (!address.front()) {
        Inform(window, L"Could not look up the public IP address from ipify.", MB_ICONWARNING);
        return;
    }
    const auto sequence = publicIp.clipboardSequence;
    if (!sequence || !CopyClipboardText(window, address.data(), sequence))
        Inform(window, L"Could not copy the public IP address. The clipboard may have changed or be busy. Try again.", MB_ICONWARNING);
    else Inform(window, L"Public IP address copied.");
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

void StartConnectionCheck(HWND window) {
    if (connectionLookup.pending.load()) return;
    const auto prompt = std::wstring(L"Check the connection?\n\nLinkSteady will ping the IPv4 gateway if available, "
        L"resolve ") + kConnectionCheckHost +
        L" and send it a direct HTTPS request. Microsoft will see the public IP address of this connection.";
    if (MessageBoxW(window, prompt.c_str(), L"Check Connection",
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES || !IsWindow(window)) return;
    const auto generation = state.networkGeneration.load();
    AcquireSRWLockExclusive(&connectionLookup.lock);
    connectionLookup.recipient = window;
    connectionLookup.pending.store(true);
    ReleaseSRWLockExclusive(&connectionLookup.lock);
    if (!background.Submit(QueryConnection)) {
        connectionLookup.pending.store(false);
        Inform(window, L"Could not start the connection check.", MB_ICONWARNING, L"Check Connection");
        return;
    }
    state.pendingConnectionGeneration = generation;
}

void ReportConnectionCheck(HWND window) {
    AcquireSRWLockExclusive(&connectionLookup.lock);
    state.connectionCheck = connectionLookup.result;
    connectionLookup.pending.store(false);
    ReleaseSRWLockExclusive(&connectionLookup.lock);
    state.hasConnectionCheck = true;
    state.connectionGeneration = state.pendingConnectionGeneration;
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
    std::wstring dns, vpn;
    try {
        if (operation == TrayProbe::Wifi) wifi = ReadWifiDetails();
        if (operation == TrayProbe::Latency) latency = ReadLatency();
        if (operation == TrayProbe::Dns) dns = CompareDnsResponseTimes();
        if (operation == TrayProbe::Vpn) vpn = ReadVpnAdvice(trayProbe.provider.load());
    } catch (...) {}

    AcquireSRWLockExclusive(&trayProbe.lock);
    trayProbe.wifi = wifi;
    trayProbe.latency = latency;
    if (operation == TrayProbe::Dns) {
        const auto report = dns.empty() || dns.size() >= trayProbe.dns.size()
            ? L"LinkSteady could not return the DNS comparison." : dns.c_str();
        wcscpy_s(trayProbe.dns.data(), trayProbe.dns.size(), report);
    }
    if (operation == TrayProbe::Vpn) {
        const auto report = vpn.empty() || vpn.size() >= trayProbe.vpn.size()
            ? L"LinkSteady could not read the VPN connection advice." : vpn.c_str();
        wcscpy_s(trayProbe.vpn.data(), trayProbe.vpn.size(), report);
    }
    if (!trayProbe.recipient || !delivery.Post(kTrayProbeReady))
        trayProbe.pending.store(TrayProbe::None);
    ReleaseSRWLockExclusive(&trayProbe.lock);
    return 0;
}

const wchar_t* TrayProbeTitle(TrayProbe operation) {
    if (operation == TrayProbe::Wifi) return L"Wi-Fi Details";
    if (operation == TrayProbe::Dns) return L"Compare DNS Response Times";
    if (operation == TrayProbe::Vpn) return L"VPN Connection Advice";
    return L"Check Latency";
}

void StartTrayProbe(HWND window, TrayProbe operation) {
    if (trayProbe.pending.load() != TrayProbe::None) return;
    const auto title = TrayProbeTitle(operation);
    if (operation == TrayProbe::Dns || operation == TrayProbe::Latency) {
        const auto prompt = operation == TrayProbe::Dns
            ? std::wstring(L"Compare DNS response times?\n\nLinkSteady will look up www.microsoft.com, "
                L"www.cloudflare.com, and www.iana.org using Windows-configured DNS, Cloudflare (1.1.1.1), and Google (8.8.8.8). "
                L"The resolvers receive the lookups. Cloudflare and Google can see the public IP address of this connection.")
            : L"Check latency?\n\nLinkSteady will send up to five IPv4 echo requests each to "
            L"the current gateway, if available, and Cloudflare (" + std::wstring(kLatencyAddress) +
            L"). The public check follows the path Windows selects for that destination, including a VPN path when selected. "
            L"Cloudflare can see the public IP address of this connection.";
        if (MessageBoxW(window, prompt.c_str(), title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES ||
            !IsWindow(window)) return;
    }
    AcquireSRWLockExclusive(&trayProbe.lock);
    trayProbe.recipient = window;
    trayProbe.generation = state.networkGeneration.load();
    trayProbe.pending.store(operation);
    ReleaseSRWLockExclusive(&trayProbe.lock);
    if (!background.Submit(ReadTrayProbe)) {
        trayProbe.pending.store(TrayProbe::None);
        Inform(window, L"Could not start the request.", MB_ICONWARNING, title);
    }
}

void ReportTrayProbe(HWND window) {
    AcquireSRWLockExclusive(&trayProbe.lock);
    const auto operation = trayProbe.pending.exchange(TrayProbe::None);
    const auto generation = trayProbe.generation;
    const auto wifi = trayProbe.wifi;
    const auto latency = trayProbe.latency;
    const auto dns = trayProbe.dns;
    const auto vpn = trayProbe.vpn;
    const auto provider = trayProbe.provider.load();
    ReleaseSRWLockExclusive(&trayProbe.lock);
    if (operation == TrayProbe::None) return;

    const auto title = TrayProbeTitle(operation);
    if (generation != state.networkGeneration.load()) {
        Inform(window, L"The network changed during the request. Try again.", MB_ICONWARNING, title);
        return;
    }
    auto report = operation == TrayProbe::Wifi ? DescribeWifiDetails(wifi) :
        operation == TrayProbe::Dns ? std::wstring(dns.data()) :
        operation == TrayProbe::Vpn ? std::wstring(vpn.data()) : DescribeLatency(latency);
    if (!state.routes || !state.interfaces)
        report += L"\r\n\r\nWindows network change tracking was unavailable.";
    const auto guide = operation == TrayProbe::Vpn ? VpnProviderGuide(provider) : nullptr;
    if (guide) {
        report += L"\r\n\r\nOpen the provider's official guide in your browser?";
        if (MessageBoxW(window, report.c_str(), title, MB_YESNO | MB_ICONINFORMATION | MB_DEFBUTTON2) == IDYES)
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", guide, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                Inform(window, L"Windows could not open the provider guide.", MB_ICONWARNING, title);
    } else Inform(window, report.c_str(), MB_ICONINFORMATION, title);
}

void CopyConnectionDiagnostics(HWND window) {
    const auto choice = MessageBoxW(window,
        L"Include local IP addresses and the Wi-Fi network name?\n\n"
        L"Yes: Include available network details. A local adapter address may be publicly routable.\n"
        L"No: Copy diagnostics with these fields omitted.",
        L"Copy Diagnostics", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
    if ((choice != IDYES && choice != IDNO) || !IsWindow(window)) return;
    const auto generation = state.networkGeneration.load();
    const auto sequence = GetClipboardSequenceNumber();
    const bool personal = choice == IDYES;
    const auto details = ReadConnectionDetails(personal);
    if (generation != state.networkGeneration.load()) {
        Inform(window, L"The network changed while gathering diagnostics. Try again.",
            MB_ICONWARNING, L"Copy Diagnostics");
        return;
    }
    auto report = std::wstring(kEnrollmentTitle) + L"\r\n" +
        DescribeDiagnostics(details, state.status, LastConnectionAge(generation), state.connectionCheck, personal);
    if (state.hasConnectionCheck && connectionLookup.pending.load())
        report += L"\r\n\r\nConnection Check: In Progress";
    if (sequence && CopyClipboardText(window, report.c_str(), sequence))
        Inform(window, L"Diagnostics copied.", MB_ICONINFORMATION, L"Copy Diagnostics");
    else Inform(window, L"Could not copy diagnostics. The clipboard may have changed or be busy. Try again.",
        MB_ICONWARNING, L"Copy Diagnostics");
}

void CALLBACK RepairComplete(void*, BOOLEAN) {
    delivery.Post(kRepaired);
}

void StartOperation(HWND window, RepairOperation operation);

void RestoreNormal(HWND window) {
    if (!state.status.repairable() || OperationPending()) return;
    const auto choice = MessageBoxW(window,
        L"Restore the Windows Internet TCP profile from Disabled to Normal?\n\n"
        L"Normal lets Windows adjust the TCP receive window as connections need it. "
        L"This does not change DNS, adapters, or other TCP profiles. Administrator approval is required.\n\n"
        L"The previous value is Disabled. See the README for how to restore it.",
        kTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (choice != IDYES) return;

    StartOperation(window, RepairOperation::Manual);
}

void StartOperation(HWND window, RepairOperation operation) {
    if (OperationPending()) return;
    const DWORD error = LaunchRepairOperation(window, operation, state.repairProcess);
    if (error != ERROR_SUCCESS) {
        Inform(window, error == ERROR_CANCELLED ? L"Windows approval was canceled."
            : L"Windows could not start the operation.", MB_ICONWARNING);
        return;
    }
    state.repairOperation = operation;
    if (!RegisterWaitForSingleObject(&state.repairWait, state.repairProcess, RepairComplete, window,
                                     INFINITE, WT_EXECUTEONLYONCE)) {
        CloseHandle(state.repairProcess);
        state.repairProcess = nullptr;
        Inform(window, L"Windows started the operation, but LinkSteady could not track its result. Reopen the menu to check its status.",
               MB_ICONWARNING);
        CheckTcp(window, false);
    }
}

void OpenTuningEditor(HWND window, bool adapterEditor) {
    if (OperationPending()) return;
    GUID adapter{};
    std::wstring alias;
    if (adapterEditor && !ReadTuningAdapter(adapter, alias)) {
        Inform(window, L"A single active physical default-route adapter is required.", MB_ICONWARNING);
        return;
    }
    const auto title = adapterEditor ? L"Adapter Advanced Settings" : L"TCP Options";
    const auto prompt = adapterEditor
        ? std::wstring(L"Open advanced settings for ") + alias + L"?\n\n"
          L"The editor shows driver-supported values and asks before applying one. Changes may need an adapter restart. "
          L"Administrator approval is required."
        : std::wstring(L"Open TCP options for the Windows Internet profile?\n\n"
          L"You can inspect and explicitly enable or disable ECN and scaling heuristics. "
          L"Effects depend on the network. Administrator approval is required.");
    if (MessageBoxW(window, prompt.c_str(), title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    const auto error = adapterEditor ? LaunchAdapterTuning(window, adapter, state.repairProcess)
                                    : LaunchTcpTuning(window, state.repairProcess);
    if (error != ERROR_SUCCESS) {
        Inform(window, error == ERROR_CANCELLED ? L"Windows approval was canceled." : L"Windows could not open the editor.",
               MB_ICONWARNING, title);
        return;
    }
    state.editorPending = true;
    if (!RegisterWaitForSingleObject(&state.repairWait, state.repairProcess, RepairComplete, window,
                                     INFINITE, WT_EXECUTEONLYONCE)) {
        CloseHandle(state.repairProcess);
        state.repairProcess = nullptr;
        state.editorPending = false;
        Inform(window, L"The editor opened, but LinkSteady could not track its window. Finish or close the editor before opening another.",
               MB_ICONWARNING, title);
    }
}

void ToggleAutoRepair(HWND window) {
    if (OperationPending()) return;
    const auto current = ReadAutoRepair();
    if (current != SettingState::On && current != SettingState::Off && current != SettingState::Disabled) return;
    const bool enable = current == SettingState::Off;
    const auto message = enable
        ? L"Enable automatic TCP repair for this PC?\n\nWindows will start checking in about one minute and then every five minutes. "
          L"The scheduled task can restore Disabled to Normal for the Internet TCP profile when Windows policy allows it. "
          L"It keeps running after you exit LinkSteady. Turn it off here before removing the app.\n\n"
          L"Enabling it requires administrator approval."
        : L"Remove \\LinkSteady-AutoRepair from Task Scheduler on this PC?\n\n"
          L"A check already running may finish. Removing the task requires administrator approval.";
    if (MessageBoxW(window, message, kEnrollmentTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
        StartOperation(window, enable ? RepairOperation::Enable : RepairOperation::Disable);
}

struct PassiveChoice {
    PassiveOptimization feature;
    const wchar_t* name;
    const wchar_t* path;
    const wchar_t* explanation;
    RepairOperation enable, disable;
};
constexpr PassiveChoice kPassiveChoices[]{
    {PassiveOptimization::Rss, L"Receive Side Scaling", L"\\LinkSteady-AutoRSS",
     L"RSS shares incoming work across processor cores on compatible adapters. Effects depend on hardware and workload.",
     RepairOperation::EnableAutoRss, RepairOperation::DisableAutoRss},
    {PassiveOptimization::Rsc, L"Receive Segment Coalescing", L"\\LinkSteady-AutoRSC",
     L"RSC groups incoming data to reduce processing work. It can improve large downloads but may increase delay.",
     RepairOperation::EnableAutoRsc, RepairOperation::DisableAutoRsc},
    {PassiveOptimization::TaskOffload, L"Hardware Offload", L"\\LinkSteady-AutoOffload",
     L"Compatible network hardware can handle some processing work. A change may need an adapter or PC restart before taking effect. You choose when to restart. Effects depend on the adapter and VPN driver.",
     RepairOperation::EnableAutoOffload, RepairOperation::DisableAutoOffload},
    {PassiveOptimization::Ecn, L"Congestion Signaling (ECN)", L"\\LinkSteady-AutoECN",
     L"ECN lets compatible equipment signal congestion. Benefits depend on support along the connection, including a VPN path. Settings managed by your organization are skipped.",
     RepairOperation::EnableAutoEcn, RepairOperation::DisableAutoEcn}
};

void TogglePassiveOptimization(HWND window, PassiveOptimization feature) {
    if (OperationPending()) return;
    const PassiveChoice* choice = nullptr;
    for (const auto& candidate : kPassiveChoices) if (candidate.feature == feature) choice = &candidate;
    if (!choice) return;
    const auto observed = ObservePassiveOptimization(feature);
    if (observed.state != SettingState::On && observed.state != SettingState::Off &&
        observed.state != SettingState::Disabled) return;
    const bool enable = observed.state == SettingState::Off;
    std::wstring message;
    if (enable) {
        message = std::wstring(L"Maintain ") + choice->name + L" for this PC?\n\n" + choice->explanation +
            L" Windows checks in about one minute and every 15 minutes, enabling the setting only when it is explicitly disabled. "
            L"The task keeps running after LinkSteady exits. Turn this option off before removing the app. Administrator approval is required.";
    } else {
        message = std::wstring(L"Remove ") + choice->path + L" from Task Scheduler?\n\n"
            L"A check already running may finish. Removing the task stops future maintenance and keeps the current Windows value. "
            L"Administrator approval is required.";
    }
    if (MessageBoxW(window, message.c_str(), kEnrollmentTitle,
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    StartOperation(window, enable ? choice->enable : choice->disable);
}
void ToggleStartup(HWND window) {
    const auto current = ReadStartup();
    if ((current != SettingState::On && current != SettingState::Off) || !SetStartup(current == SettingState::Off))
        Inform(window, L"The Windows startup setting could not be updated.", MB_ICONWARNING);
}

void FlushDnsCache(HWND window) {
    if (OperationPending()) return;
    if (MessageBoxW(window, L"Clear the Windows DNS resolver cache?\n\n"
                            L"Windows will look up names again as needed. This operation requires administrator approval.",
                    kTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
        StartOperation(window, RepairOperation::FlushDns);
}

void EnableReceiveSideScaling(HWND window) {
    if (OperationPending()) return;
    if (MessageBoxW(window, L"Enable Receive Side Scaling?\n\n"
                            L"Windows will enable RSS if it reports the setting is disabled. RSS can distribute "
                            L"receive processing across CPU cores on compatible adapters. Benefits depend on the adapter "
                            L"and workload. This is a system-wide setting and requires administrator approval.",
                    kTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
        StartOperation(window, RepairOperation::EnableRss);
}

struct LeaseRequest {
    HWND window;
    unsigned long long luid;
};

DWORD WINAPI RenewLease(void* context) {
    const auto request = static_cast<LeaseRequest*>(context);
    DhcpRenewalResult result;
    try { result = RenewDhcpLease(request->luid); } catch (...) { result.error = ERROR_GEN_FAILURE; }
    delivery.Post(kLeaseRenewed, result.error, result.requested ? 1 : 0);
    return 0;
}

void RenewLeaseForConfirmedAdapter(HWND window) {
    if (OperationPending()) return;
    const auto target = ReadDhcpTarget();
    if (!target.luid) {
        Inform(window, L"Lease renewal requires one connected physical adapter with an IPv4 default route and an active DHCP lease.",
               MB_ICONWARNING);
        return;
    }
    const auto message = L"Renew the IPv4 DHCP lease for " + target.alias +
        L"?\n\nThe connection may briefly drop.";
    if (MessageBoxW(window, message.c_str(), kTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    auto* request = new (std::nothrow) LeaseRequest{window, target.luid};
    state.renewingLease = request && background.Submit(RenewLease, request, [](void* value) noexcept { delete static_cast<LeaseRequest*>(value); });
    if (!state.renewingLease) {
        delete request;
        Inform(window, L"LinkSteady could not start lease renewal.", MB_ICONWARNING);
    }
}

void ReportLeaseResult(HWND window, bool requested, DWORD code) {
    if (!state.renewingLease) return;
    state.renewingLease = false;
    if (requested && code == NO_ERROR) {
        Inform(window, L"Windows renewed the IPv4 DHCP lease.");
        return;
    }
    if (!requested) {
        Inform(window, L"The adapter changed or its active DHCP lease could not be confirmed. No renewal was requested.",
               MB_ICONWARNING);
        return;
    }
    if (code == ERROR_ACCESS_DENIED || code == ERROR_ELEVATION_REQUIRED) {
        Inform(window, L"Windows denied lease renewal. Exit LinkSteady and reopen it with Run as administrator to retry.",
               MB_ICONWARNING);
        return;
    }
    const auto message = L"Windows could not renew the IPv4 DHCP lease. Error " + std::to_wstring(code) + L".";
    Inform(window, message.c_str(), MB_ICONWARNING);
}

void OpenSettings(HWND window, const wchar_t* uri) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        Inform(window, L"Windows Settings could not be opened.", MB_ICONWARNING);
}

void FinishRepair(HWND window) {
    if (!state.repairProcess || WaitForSingleObject(state.repairProcess, 0) != WAIT_OBJECT_0) return;
    DWORD code = MAXDWORD;
    GetExitCodeProcess(state.repairProcess, &code);
    if (state.repairWait) UnregisterWaitEx(state.repairWait, INVALID_HANDLE_VALUE);
    CloseHandle(state.repairProcess);
    state.repairWait = state.repairProcess = nullptr;
    if (state.editorPending) {
        state.editorPending = false;
        if (code != 0) Inform(window, L"The settings editor reported an error. Its dialog contains the available details.", MB_ICONWARNING);
        CheckTcp(window, false);
        return;
    }
    if (state.repairOperation == RepairOperation::FlushDns) {
        if (code == 0) Inform(window, L"Windows cleared its DNS resolver cache.");
        else {
            const auto message = L"Windows could not clear the DNS cache. ipconfig exit code " + std::to_wstring(code) + L".";
            Inform(window, message.c_str(), MB_ICONWARNING);
        }
        return;
    }
    if (state.repairOperation == RepairOperation::EnableRss) {
        switch (code) {
        case 0: Inform(window, L"Windows enabled and verified Receive Side Scaling."); break;
        case 40: Inform(window, L"Receive Side Scaling is already enabled."); break;
        case 41: Inform(window, L"Windows did not report a supported RSS setting.", MB_ICONWARNING); break;
        default: Inform(window, L"Windows could not enable or verify Receive Side Scaling.", MB_ICONWARNING);
        }
        return;
    }
    const PassiveChoice* passive = nullptr;
    for (const auto& candidate : kPassiveChoices) {
        if (state.repairOperation == candidate.enable || state.repairOperation == candidate.disable) passive = &candidate;
    }
    if (passive) {
        const bool enabling = state.repairOperation == passive->enable;
        const auto report = ObservePassiveOptimization(passive->feature);
        if (VerifiedAutoRepairChange(state.repairOperation, code, report.state)) {
            const auto message = enabling
                ? std::wstring(L"Scheduled ") + passive->name + L" maintenance is enabled. Windows checks in about one minute and every 15 minutes."
                : std::wstring(L"Task Scheduler confirmed that ") + passive->path + L" is gone.";
            Inform(window, message.c_str(), MB_ICONINFORMATION, kEnrollmentTitle);
            return;
        }
        wchar_t details[440]{};
        swprintf_s(details, L"LinkSteady could not verify the maintenance change.\n\nTask: %ls\n"
                            L"Helper exit: %lu\nExact lookup: 0x%08lX\nRoot enumeration: 0x%08lX",
                    passive->path, code, static_cast<unsigned long>(report.exactLookup),
                    static_cast<unsigned long>(report.rootEnumeration));
        Inform(window, details, MB_ICONWARNING, kEnrollmentTitle);
        return;
    }    if (state.repairOperation != RepairOperation::Manual) {
        const auto report = ObserveAutoRepair();
        const auto observed = report.state;
        if (VerifiedAutoRepairChange(state.repairOperation, code, observed)) {
            Inform(window, state.repairOperation == RepairOperation::Enable
                ? L"Automatic TCP repair is enabled for this PC."
                : L"Task Scheduler confirmed that \\LinkSteady-AutoRepair is gone.",
                MB_ICONINFORMATION, kEnrollmentTitle);
            return;
        }
        const wchar_t* reason = L"LinkSteady could not verify the requested change.";
        if (observed == SettingState::Foreign || code == 30)
            reason = L"Task Scheduler reports a name conflict.";
        else if (state.repairOperation == RepairOperation::Disable) {
            if (code == 33) reason = L"Task Scheduler rejected the delete request.";
            else if (observed == SettingState::On) reason = L"The task is still enabled.";
            else if (observed == SettingState::Disabled) reason = L"The task is still registered; it is disabled or its schedule needs attention.";
            else if (code == 34) reason = L"Task Scheduler still reported the task after the delete request.";
        }
        wchar_t details[420]{};
        swprintf_s(details, L"%ls\n\nTask: \\LinkSteady-AutoRepair\nHelper exit: %lu\n"
                            L"Exact lookup: 0x%08lX\nRoot enumeration: 0x%08lX",
                    reason, code, static_cast<unsigned long>(report.exactLookup),
                    static_cast<unsigned long>(report.rootEnumeration));
        Inform(window, details, MB_ICONWARNING, kEnrollmentTitle);
        return;
    }
    state.status = {};
    state.checkedOnce = false;
    state.tcpRefresh.dirty = state.tcpRefresh.pending;
    UpdateTip();
    CheckTcp(window, false);
    switch (code) {
    case 0: Inform(window, L"The Internet TCP profile was restored to Normal and verified."); break;
    case 20: Inform(window, L"The profile changed or is managed by policy. No changes were made.", MB_ICONWARNING); break;
    case 21: Inform(window, L"Windows could not verify the original profile. No changes were made.", MB_ICONWARNING); break;
    default: Inform(window, L"The repair could not be verified. Use Check now to inspect the current setting.", MB_ICONWARNING);
    }
}

void ExitTray(HWND window) {
    const auto message = state.renewingLease
        ? L"LinkSteady is waiting for Windows to renew a lease. Exit and stop waiting for the result?"
        : L"The operation may finish after LinkSteady exits. Exit now?";
    if (OperationPending() &&
        MessageBoxW(window, message, kTitle,
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    DestroyWindow(window);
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

DWORD WINAPI QueryTaskSettings(void*) {
    TaskSettingsSnapshot result;
    try { result = ReadTaskSettingsSnapshot(); } catch (...) {}
    AcquireSRWLockExclusive(&taskLookup.lock);
    taskLookup.result = result;
    delivery.Post(kTaskSettingsReady);
    ReleaseSRWLockExclusive(&taskLookup.lock);
    return 0;
}
void RefreshTaskSettings(HWND window) {
    if (!state.tasksRefresh.Request()) return;
    if (!background.Submit(QueryTaskSettings)) PostMessageW(window, kTaskSettingsReady, 1, 0);
}
void ReceiveTaskSettings(HWND window, bool failed) {
    if (state.tasksRefresh.Complete()) { RefreshTaskSettings(window); return; }
    AcquireSRWLockExclusive(&taskLookup.lock);
    state.taskSettings = failed ? TaskSettingsSnapshot{} : taskLookup.result;
    ReleaseSRWLockExclusive(&taskLookup.lock);
    state.tasksReady = true;
}

void ShowMenu(HWND window, POINT at) {
    if (state.menuOpen) return;
    state.menuOpen = true;
    CheckTcp(window, false);
    RefreshTaskSettings(window);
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
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Check, L"&Check now");
    AppendMenuW(menu, MF_STRING | (connectionLookup.pending.load() ? MF_GRAYED : MF_ENABLED),
        CheckConnection, connectionLookup.pending.load() ? L"Checking Connection..." : L"Check C&onnection...");
    const auto probe = trayProbe.pending.load();
    const auto probeFlags = MF_STRING | (probe == TrayProbe::None ? MF_ENABLED : MF_GRAYED);
    AppendMenuW(menu, probeFlags, ShowWifi, probe == TrayProbe::Wifi ? L"Reading Wi-Fi Details..." : L"&Wi-Fi Details");
    AppendMenuW(menu, probeFlags, CheckLatency, probe == TrayProbe::Latency ? L"Checking Latency..." : L"Check La&tency...");
    AppendMenuW(menu, MF_STRING, CopyDiagnostics, L"Copy &Diagnostics...");
    AppendMenuW(menu, MF_STRING | (state.trafficStart.luid ? MF_GRAYED : MF_ENABLED), MeasureTraffic,
                state.trafficStart.luid ? L"Measuring adapter traffic..." : L"&Measure adapter traffic (5 sec)");
    AppendMenuW(menu, MF_STRING, CopyLocalIp, L"Copy &local IP address");
    AppendMenuW(menu, MF_STRING | (publicIp.pending.load() ? MF_GRAYED : MF_ENABLED),
                CopyPublicIp, L"Copy &public IP address...");
    AppendMenuW(menu, MF_STRING | (state.status.repairable() && !OperationPending() ? MF_ENABLED : MF_GRAYED),
                Restore, L"&Restore TCP auto-tuning to Normal...");
    AppendSetting(menu, Startup, ReadStartup(), L"&Start with Windows");
    if (!state.tasksReady) AppendMenuW(menu, label, 0, L"Checking Scheduled Maintenance...");
    AppendSetting(menu, AutoRepair, state.taskSettings.tasks[0].state, L"&Automatically repair TCP auto-tuning...", OperationPending());
    if (const HMENU repairs = CreatePopupMenu()) {
        const UINT actionFlags = MF_STRING | (OperationPending() ? MF_GRAYED : MF_ENABLED);
        AppendMenuW(repairs, actionFlags, FlushDns, L"&Flush Windows DNS cache...");
        AppendMenuW(repairs, actionFlags, RenewDhcp, L"&Renew IPv4 DHCP lease...");
        AppendMenuW(repairs, MF_STRING, ProxySettings, L"Open Windows &proxy settings");
        if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(repairs), L"Network &repairs")) DestroyMenu(repairs);
    }
    if (const HMENU optimization = CreatePopupMenu()) {
        const UINT editorFlags = MF_STRING | (OperationPending() ? MF_GRAYED : MF_ENABLED);
        AppendMenuW(optimization, editorFlags, AdapterOptions, L"Adapter Advanced Settings...");
        AppendMenuW(optimization, editorFlags, TcpOptions, L"TCP Options (ECN and Heuristics)...");
        AppendSetting(optimization, MaintainRss, state.taskSettings.tasks[1].state,
                      L"Maintain Receive Side &Scaling...", OperationPending());
        AppendSetting(optimization, MaintainRsc, state.taskSettings.tasks[2].state,
                      L"Maintain Receive Segment &Coalescing...", OperationPending());
        AppendSetting(optimization, MaintainOffload, state.taskSettings.tasks[3].state,
                      L"Maintain Hardware &Offload...", OperationPending());
        AppendSetting(optimization, MaintainEcn, state.taskSettings.tasks[4].state,
                      L"Maintain Congestion Signaling (&ECN)...", OperationPending());
        AppendMenuW(optimization, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(optimization, MF_STRING | (OperationPending() ? MF_GRAYED : MF_ENABLED),
                    EnableRss, L"Enable &Receive Side Scaling...");
        AppendMenuW(optimization, probeFlags, CompareDns,
                    probe == TrayProbe::Dns ? L"Comparing DNS Response Times..." : L"Compare &DNS Response Times...");
        if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(optimization), L"Network Optimi&zation"))
            DestroyMenu(optimization);
    }
    if (const HMENU vpn = CreatePopupMenu()) {
        AppendMenuW(vpn, probeFlags, VpnGeneral, L"General VPN Advice");
        AppendMenuW(vpn, probeFlags, VpnNord, L"NordVPN");
        AppendMenuW(vpn, probeFlags, VpnProton, L"Proton VPN");
        AppendMenuW(vpn, probeFlags, VpnExpress, L"ExpressVPN");
        AppendMenuW(vpn, probeFlags, VpnMullvad, L"Mullvad");
        AppendMenuW(vpn, probeFlags, VpnSurfshark, L"Surfshark");
        if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(vpn), L"&VPN Connection Advice")) DestroyMenu(vpn);
    }
    if (const HMENU settings = CreatePopupMenu()) {
        AppendMenuW(settings, MF_STRING, BandwidthSettings, L"Delivery Optimization Bandwidth");
        AppendMenuW(settings, MF_STRING, BackgroundSettings, L"Installed Apps and Background Permissions");
        AppendMenuW(settings, MF_STRING, StartupSettings, L"Startup Apps");
        AppendMenuW(settings, MF_STRING, WifiSettings, L"Wi-Fi, DNS, and Metered Settings");
        AppendMenuW(settings, MF_STRING, EthernetSettings, L"Ethernet, DNS, and Metered Settings");
        AppendMenuW(settings, MF_STRING, DriverSettings, L"Optional Driver Updates");
        if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(settings), L"Windows Bandwidth and Device Settings")) DestroyMenu(settings);
    }
    AppendMenuW(menu, MF_STRING, NetworkSettings, L"Open Windows &network settings");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Exit, L"E&xit LinkSteady");

    SetForegroundWindow(window);
    const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                          at.x, at.y, window, nullptr);
    PostMessageW(window, WM_NULL, 0, 0);
    Shell_NotifyIconW(NIM_SETFOCUS, &state.icon);
    DestroyMenu(menu);
    switch (command) {
    case VpnGeneral: case VpnNord: case VpnProton: case VpnExpress: case VpnMullvad: case VpnSurfshark:
        if (trayProbe.pending.load() == TrayProbe::None) {
            const auto provider = command == VpnNord ? VpnProvider::NordVpn :
                command == VpnProton ? VpnProvider::ProtonVpn : command == VpnExpress ? VpnProvider::ExpressVpn :
                command == VpnMullvad ? VpnProvider::Mullvad : command == VpnSurfshark ? VpnProvider::Surfshark : VpnProvider::General;
            trayProbe.provider.store(provider);
            StartTrayProbe(window, TrayProbe::Vpn);
        }
        break;
    case AdapterOptions: OpenTuningEditor(window, true); break;
    case TcpOptions: OpenTuningEditor(window, false); break;
    case BandwidthSettings: OpenSettings(window, L"ms-settings:delivery-optimization-advanced"); break;
    case BackgroundSettings: OpenSettings(window, L"ms-settings:appsfeatures"); break;
    case StartupSettings: OpenSettings(window, L"ms-settings:startupapps"); break;
    case WifiSettings: OpenSettings(window, L"ms-settings:network-wifi"); break;
    case EthernetSettings: OpenSettings(window, L"ms-settings:network-ethernet"); break;
    case DriverSettings: OpenSettings(window, L"ms-settings:windowsupdate-optionalupdates"); break;
    case Check: CheckTcp(window, true); break;
    case CheckConnection: StartConnectionCheck(window); break;
    case ShowWifi: StartTrayProbe(window, TrayProbe::Wifi); break;
    case CheckLatency: StartTrayProbe(window, TrayProbe::Latency); break;
    case CompareDns: StartTrayProbe(window, TrayProbe::Dns); break;
    case EnableRss: EnableReceiveSideScaling(window); break;
    case MaintainRss: TogglePassiveOptimization(window, PassiveOptimization::Rss); break;
    case MaintainRsc: TogglePassiveOptimization(window, PassiveOptimization::Rsc); break;
    case MaintainOffload: TogglePassiveOptimization(window, PassiveOptimization::TaskOffload); break;
    case MaintainEcn: TogglePassiveOptimization(window, PassiveOptimization::Ecn); break;
    case CopyDiagnostics: CopyConnectionDiagnostics(window); break;
    case MeasureTraffic: StartTrafficSample(window); break;
    case CopyLocalIp: CopyLocalAddress(window); break;
    case CopyPublicIp: CopyPublicAddress(window); break;
    case Restore: RestoreNormal(window); break;
    case Startup: ToggleStartup(window); break;
    case AutoRepair: ToggleAutoRepair(window); break;
    case NetworkSettings: OpenSettings(window, L"ms-settings:network-status"); break;
    case FlushDns: FlushDnsCache(window); break;
    case RenewDhcp: RenewLeaseForConfirmedAdapter(window); break;
    case ProxySettings: OpenSettings(window, L"ms-settings:network-proxy"); break;
    case Exit: ExitTray(window); break;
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
    case kRepaired:
        state.tasksReady = false;
        state.taskSettings = {};
        RefreshTaskSettings(window);
        FinishRepair(window);
        return 0;
    case kTaskSettingsReady: ReceiveTaskSettings(window, wp != 0); return 0;
    case kPublicIpReady: ReportPublicAddress(window); return 0;
    case kConnectionReady: ReportConnectionCheck(window); return 0;
    case kTrayProbeReady: ReportTrayProbe(window); return 0;
    case kLeaseRenewed: ReportLeaseResult(window, lp == 1, static_cast<DWORD>(wp)); return 0;
    case WM_TIMER:
        if (wp == kTrafficTimer) FinishTrafficSample(window);
        return 0;
    case WM_CLOSE:
        ExitTray(window);
        return 0;
    case WM_DESTROY:
        delivery.Close();
        background.Stop();
        AcquireSRWLockExclusive(&connectionLookup.lock);
        connectionLookup.recipient = nullptr;
        ReleaseSRWLockExclusive(&connectionLookup.lock);
        AcquireSRWLockExclusive(&trayProbe.lock);
        trayProbe.recipient = nullptr;
        ReleaseSRWLockExclusive(&trayProbe.lock);
        if (state.trafficStart.luid) KillTimer(window, kTrafficTimer);
        if (state.routes) CancelMibChangeNotify2(state.routes);
        if (state.interfaces) CancelMibChangeNotify2(state.interfaces);
        if (state.repairWait) UnregisterWaitEx(state.repairWait, INVALID_HANDLE_VALUE);
        if (state.repairProcess) CloseHandle(state.repairProcess);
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
    const auto snapshot = ReadTaskSettingsSnapshot();
    const auto task = snapshot.tasks[0];
    const auto autoRss = snapshot.tasks[1];
    const auto autoRsc = snapshot.tasks[2];
    const auto autoOffload = snapshot.tasks[3];
    const auto autoEcn = snapshot.tasks[4];
    const auto startup = ReadStartup();
    const auto dhcp = ReadDhcpTarget();
    char report[1536]{};
    const int length = sprintf_s(report,
        "version=" LINKSTEADY_VERSION "\r\npid=%lu\r\n"
        "task=\\LinkSteady-AutoRepair\r\n"
        "taskState=%s\r\nexactLookup=0x%08lX\r\nrootEnumeration=0x%08lX\r\n"
        "autoRssTask=\\LinkSteady-AutoRSS\r\nautoRssState=%s\r\nautoRssExactLookup=0x%08lX\r\nautoRssRootEnumeration=0x%08lX\r\n"
        "autoRscTask=\\LinkSteady-AutoRSC\r\nautoRscState=%s\r\nautoRscExactLookup=0x%08lX\r\nautoRscRootEnumeration=0x%08lX\r\n"
        "autoOffloadTask=\\LinkSteady-AutoOffload\r\nautoOffloadState=%s\r\nautoOffloadExactLookup=0x%08lX\r\nautoOffloadRootEnumeration=0x%08lX\r\n"
        "autoEcnTask=\\LinkSteady-AutoECN\r\nautoEcnState=%s\r\nautoEcnExactLookup=0x%08lX\r\nautoEcnRootEnumeration=0x%08lX\r\n"
        "startup=%s\r\nlocal=%d policy=%d effective=%d\r\nipv4DhcpRenewal=%s\r\n",
        GetCurrentProcessId(), task.state == SettingState::Off ? "absent" : SettingName(task.state),
        static_cast<unsigned long>(task.exactLookup), static_cast<unsigned long>(task.rootEnumeration),
        SettingName(autoRss.state), static_cast<unsigned long>(autoRss.exactLookup), static_cast<unsigned long>(autoRss.rootEnumeration),
        SettingName(autoRsc.state), static_cast<unsigned long>(autoRsc.exactLookup), static_cast<unsigned long>(autoRsc.rootEnumeration),
        SettingName(autoOffload.state), static_cast<unsigned long>(autoOffload.exactLookup), static_cast<unsigned long>(autoOffload.rootEnumeration),
        SettingName(autoEcn.state), static_cast<unsigned long>(autoEcn.exactLookup), static_cast<unsigned long>(autoEcn.rootEnumeration),
        SettingName(startup), tcp.local, tcp.policy, tcp.effective, dhcp.luid ? "eligible" : "unavailable");
    WriteDiagnostic(report, length);
    return tcp.available() && task.state != SettingState::Unavailable && startup != SettingState::Unavailable ? 0 : 2;
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    if (wcscmp(commandLine, L"--check") == 0) return CheckCommand();
    if (wcscmp(commandLine, L"--status") == 0) return StatusCommand();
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
    RefreshTaskSettings(window);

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
