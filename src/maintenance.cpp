#include "maintenance.h"
#include <shellapi.h>
#include <taskschd.h>
#include <wincrypt.h>
#include <wrl/client.h>
#include <iterator>

namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupName[] = L"LinkSteady";
constexpr wchar_t kTaskName[] = L"LinkSteady-AutoRepair";
constexpr wchar_t kTaskUri[] = L"\\LinkSteady-AutoRepair";
constexpr wchar_t kTaskSource[] = L"LinkSteady";
constexpr wchar_t kTaskDescription[] = L"LinkSteady automatic repair for the Windows Internet TCP profile.";

struct TaskDescriptor {
    const wchar_t* name;
    const wchar_t* uri;
    const wchar_t* description;
    std::wstring arguments;
};

std::wstring StartupCommand() {
    wchar_t executable[260]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    if (!length || length > 258) return {};
    return std::wstring(L"\"") + executable + L"\"";
}

std::wstring SystemDirectory() {
    wchar_t directory[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(directory, static_cast<UINT>(std::size(directory)));
    return length && length < std::size(directory) ? directory : L"";
}

std::wstring SystemPowerShell(const std::wstring& system) {
    return system + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
}

std::wstring Encode(const std::wstring& value) {
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    const auto* bytes = reinterpret_cast<const BYTE*>(value.data());
    const DWORD size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    DWORD chars = 0;
    if (!CryptBinaryToStringW(bytes, size, flags, nullptr, &chars) || !chars) return {};
    std::wstring encoded(chars, L'\0');
    if (!CryptBinaryToStringW(bytes, size, flags, encoded.data(), &chars)) return {};
    encoded.resize(chars);
    return encoded;
}

std::wstring Arguments(const std::wstring& script) {
    const auto encoded = Encode(script);
    if (encoded.empty()) return {};
    return L"-NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand " + encoded;
}

// Keep this v1 payload stable: its normalized bytes identify registered tasks.
// Future payload changes must recognize known earlier actions or require removal with the old app.
constexpr wchar_t kRestoreScript[] = LR"PS(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\CimCmdlets\CimCmdlets.psd1" -ErrorAction Stop
    $filter = "SettingName = 'Internet'"
    $before = @(CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetTCPSetting' -Filter $filter -OperationTimeoutSec 10)
    if ($before.Count -ne 1 -or $before[0].AutoTuningLevelLocal -isnot [byte] -or
        $before[0].AutoTuningLevelGroupPolicy -isnot [byte] -or $before[0].AutoTuningLevelEffective -isnot [byte] -or
        $before[0].AutoTuningLevelLocal -ne 0 -or $before[0].AutoTuningLevelGroupPolicy -ne 254 -or
        $before[0].AutoTuningLevelEffective -ne 0) { exit 20 }
} catch { exit 21 }
try {
    CimCmdlets\Set-CimInstance -InputObject $before[0] -Property @{AutoTuningLevelLocal=[byte]3} -OperationTimeoutSec 10
    $after = @(CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetTCPSetting' -Filter $filter -OperationTimeoutSec 10)
    if ($after.Count -eq 1 -and $after[0].AutoTuningLevelLocal -eq 3 -and
        $after[0].AutoTuningLevelGroupPolicy -eq 254 -and $after[0].AutoTuningLevelEffective -eq 0) { exit 0 }
} catch {}
exit 22
)PS";

constexpr wchar_t kEnableRssScript[] = LR"RSS(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
function Read-RssSettings {
    CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetOffloadGlobalSetting' -OperationTimeoutSec 10
}
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\CimCmdlets\CimCmdlets.psd1" -ErrorAction Stop
    $before = @(Read-RssSettings)
    if ($before.Count -ne 1 -or $before[0].ReceiveSideScaling -isnot [byte]) { exit 41 }
    if ($before[0].ReceiveSideScaling -eq 1) { exit 40 }
    if ($before[0].ReceiveSideScaling -ne 0) { exit 41 }
} catch { exit 41 }
try {
    $null = CimCmdlets\Set-CimInstance -InputObject $before[0] -Property @{ReceiveSideScaling=[byte]1} -OperationTimeoutSec 10
    $after = @(Read-RssSettings)
    if ($after.Count -eq 1 -and $after[0].ReceiveSideScaling -is [byte] -and
        $after[0].ReceiveSideScaling -eq 1) { exit 0 }
} catch {}
exit 42
)RSS";

// The fixed property prefix and normalized payload bytes identify each offload task.
constexpr wchar_t kOffloadScript[] = LR"OFFLOAD(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
function Read-OffloadSettings {
    CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetOffloadGlobalSetting' -OperationTimeoutSec 10
}
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\CimCmdlets\CimCmdlets.psd1" -ErrorAction Stop
    $before = @(Read-OffloadSettings)
    if ($before.Count -ne 1 -or $before[0].$property -isnot [byte] -or
        $before[0].InstanceID -isnot [string] -or [string]::IsNullOrEmpty($before[0].InstanceID)) { exit 21 }
    if ($before[0].$property -eq 1) { exit 20 }
    if ($before[0].$property -ne 0) { exit 21 }
    $current = @(Read-OffloadSettings)
    if ($current.Count -ne 1 -or $current[0].InstanceID -cne $before[0].InstanceID -or
        $current[0].$property -isnot [byte]) { exit 21 }
    if ($current[0].$property -eq 1) { exit 20 }
    if ($current[0].$property -ne 0) { exit 21 }
} catch { exit 21 }
try {
    $change = @{}
    $change[$property] = [byte]1
    $null = CimCmdlets\Set-CimInstance -InputObject $current[0] -Property $change -OperationTimeoutSec 10
    $after = @(Read-OffloadSettings)
    if ($after.Count -eq 1 -and $after[0].InstanceID -ceq $before[0].InstanceID -and
        $after[0].$property -is [byte] -and $after[0].$property -eq 1) { exit 0 }
} catch {}
exit 22
)OFFLOAD";

constexpr wchar_t kEcnScript[] = LR"ECN(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
function Read-InternetSettings {
    CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetTCPSetting' -Filter "SettingName='Internet'" -OperationTimeoutSec 10
}
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\CimCmdlets\CimCmdlets.psd1" -ErrorAction Stop
    $before = @(Read-InternetSettings)
    if ($before.Count -ne 1 -or $before[0].EcnCapability -isnot [byte] -or
        $before[0].EcnCapability -notin @(0,1) -or
        $before[0].AutoTuningLevelGroupPolicy -isnot [byte] -or
        $before[0].AutoTuningLevelEffective -isnot [byte] -or
        $before[0].InstanceID -isnot [string] -or [string]::IsNullOrEmpty($before[0].InstanceID)) { exit 21 }
    if ($before[0].AutoTuningLevelGroupPolicy -ne 254 -or
        $before[0].AutoTuningLevelEffective -ne 0 -or $before[0].EcnCapability -eq 1) { exit 20 }
    $current = @(Read-InternetSettings)
    if ($current.Count -ne 1 -or $current[0].InstanceID -cne $before[0].InstanceID -or
        $current[0].EcnCapability -isnot [byte] -or $current[0].EcnCapability -notin @(0,1) -or
        $current[0].AutoTuningLevelGroupPolicy -isnot [byte] -or
        $current[0].AutoTuningLevelEffective -isnot [byte]) { exit 21 }
    if ($current[0].AutoTuningLevelGroupPolicy -ne 254 -or
        $current[0].AutoTuningLevelEffective -ne 0 -or $current[0].EcnCapability -eq 1) { exit 20 }
} catch { exit 21 }
try {
    $null = CimCmdlets\Set-CimInstance -InputObject $current[0] -Property @{EcnCapability=[byte]1} -OperationTimeoutSec 10
    $after = @(Read-InternetSettings)
    if ($after.Count -eq 1 -and $after[0].InstanceID -ceq $before[0].InstanceID -and
        $after[0].EcnCapability -is [byte] -and $after[0].EcnCapability -eq 1 -and
        $after[0].AutoTuningLevelGroupPolicy -is [byte] -and $after[0].AutoTuningLevelGroupPolicy -eq 254 -and
        $after[0].AutoTuningLevelEffective -is [byte] -and $after[0].AutoTuningLevelEffective -eq 0) { exit 0 }
} catch {}
exit 22
)ECN";

constexpr wchar_t kEnrollmentScript[] = LR"ENROLL(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
function Find-ExactName {
    try { return $folder.GetTask($uri) }
    catch {
        $missing = @(-2147024894, -2147024893) # ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND
        if ($_.Exception.HResult -notin $missing -and
            $_.Exception.InnerException.HResult -notin $missing) { throw }
        return $null
    }
}
function Owns-Task($existing) {
    $d = $existing.Definition
    if ($d.RegistrationInfo.URI -cne $uri -or $d.RegistrationInfo.Source -cne $source -or
        $d.RegistrationInfo.Description -cne $description -or
        $d.Principal.UserId -notin @('S-1-5-18','NT AUTHORITY\SYSTEM','SYSTEM') -or
        $d.Principal.LogonType -ne 5 -or $d.Actions.Count -ne 1) { return $false }
    $action = $d.Actions.Item(1)
    return ($action.Type -eq 0 -and $action.Path -ieq $psPath -and
        $action.Arguments -ceq $repairArguments -and $action.WorkingDirectory -ieq $system)
}
try {
    $system = [Environment]::SystemDirectory
    $psPath = "$system\WindowsPowerShell\v1.0\powershell.exe"
    $service = Microsoft.PowerShell.Utility\New-Object -ComObject 'Schedule.Service'
    $service.Connect()
    $folder = $service.GetFolder('\')
    $existing = Find-ExactName
    if ($null -ne $existing -and !(Owns-Task $existing)) { exit 30 }
    if (!$enable) {
        if ($null -ne $existing) {
            try { $folder.DeleteTask($name, 0) }
            catch { exit 33 }
        }
        if ($null -ne (Find-ExactName)) { exit 34 }
        exit 0
    }
    if ($null -ne $existing) {
        if ($existing.Enabled) { exit 0 }
        exit 32
    }
    $task = $service.NewTask(0)
    $task.RegistrationInfo.URI = $uri
    $task.RegistrationInfo.Source = $source
    $task.RegistrationInfo.Description = $description
    $task.Principal.UserId = 'S-1-5-18'
    $task.Principal.LogonType = 5
    $task.Principal.RunLevel = 1
    $task.Settings.Enabled = $true
    $task.Settings.Hidden = $false
    $task.Settings.AllowDemandStart = $false
    $task.Settings.DisallowStartIfOnBatteries = $false
    $task.Settings.StopIfGoingOnBatteries = $false
    $task.Settings.WakeToRun = $false
    $task.Settings.StartWhenAvailable = $true
    $task.Settings.ExecutionTimeLimit = 'PT30S'
    $task.Settings.MultipleInstances = 2
    $trigger = $task.Triggers.Create(1)
    $trigger.StartBoundary = [DateTime]::UtcNow.AddMinutes(1).ToString("yyyy-MM-dd'T'HH:mm:ss'Z'", [Globalization.CultureInfo]::InvariantCulture)
    $trigger.Repetition.Interval = 'PT5M'
    $action = $task.Actions.Create(0)
    $action.Path = $psPath
    $action.WorkingDirectory = $system
    $action.Arguments = $repairArguments
    $sddl = 'O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FR;;;AU)'
    # TASK_CREATE | TASK_DONT_ADD_PRINCIPAL_ACE, never update an existing task.
    $null = $folder.RegisterTaskDefinition($name, $task, 18, 'S-1-5-18', $null, 5, $sddl)
    $registered = Find-ExactName
    if ($null -ne $registered -and $registered.Enabled -and (Owns-Task $registered)) { exit 0 }
    exit 31
} catch { exit 31 }
)ENROLL";

struct ComApartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
struct Bstr {
    BSTR value = nullptr;
    Bstr() = default;
    explicit Bstr(const wchar_t* input) : value(SysAllocString(input)) {}
    ~Bstr() { SysFreeString(value); }
};

std::wstring RepairArguments() {
    std::wstring stable;
    for (const wchar_t ch : kRestoreScript) {
        if (ch != L'\r' && ch != L'\0') stable.push_back(ch);
    }
    return Arguments(stable);
}

TaskDescriptor TcpTask() {
    return {kTaskName, kTaskUri, kTaskDescription, RepairArguments()};
}

TaskDescriptor OffloadTask(PassiveOptimization optimization) {
    TaskDescriptor task{};
    const wchar_t* prefix = nullptr;
    switch (optimization) {
    case PassiveOptimization::Rss:
        task = {L"LinkSteady-AutoRSS", L"\\LinkSteady-AutoRSS",
            L"LinkSteady automatic maintenance for Windows global Receive Side Scaling.", {}};
        prefix = L"$property='ReceiveSideScaling'\n";
        break;
    case PassiveOptimization::Rsc:
        task = {L"LinkSteady-AutoRSC", L"\\LinkSteady-AutoRSC",
            L"LinkSteady automatic maintenance for Windows global Receive Segment Coalescing.", {}};
        prefix = L"$property='ReceiveSegmentCoalescing'\n";
        break;
    case PassiveOptimization::TaskOffload:
        task = {L"LinkSteady-AutoOffload", L"\\LinkSteady-AutoOffload",
            L"LinkSteady automatic maintenance for Windows global network task offload.", {}};
        prefix = L"$property='TaskOffload'\n";
        break;
    case PassiveOptimization::Ecn:
        task = {L"LinkSteady-AutoECN", L"\\LinkSteady-AutoECN",
            L"LinkSteady automatic maintenance for Windows Internet congestion signaling.", {}};
        break;
    default: return task;
    }
    const auto script = prefix ? std::wstring(prefix) + kOffloadScript : std::wstring(kEcnScript);
    std::wstring stable;
    for (const wchar_t ch : script) {
        if (ch != L'\r' && ch != L'\0') stable.push_back(ch);
    }
    task.arguments = Arguments(stable);
    return task;
}

std::wstring EnrollmentArguments(const TaskDescriptor& task, bool enable, bool offload) {
    if (task.arguments.empty()) return {};
    auto enrollment = std::wstring(kEnrollmentScript);
    if (offload) {
        const auto limit = enrollment.find(L"'PT30S'");
        const auto interval = enrollment.find(L"'PT5M'");
        if (limit == std::wstring::npos || interval == std::wstring::npos) return {};
        enrollment.replace(limit, 7, L"'PT60S'");
        enrollment.replace(interval, 6, L"'PT15M'");
    }
    const auto script = std::wstring(L"$name='") + task.name + L"'\n$uri='" + task.uri +
        L"'\n$source='" + kTaskSource + L"'\n$description='" + task.description +
        L"'\n$enable=" + (enable ? L"$true" : L"$false") +
        L"\n$repairArguments='" + task.arguments + L"'\n" + enrollment;
    return Arguments(script);
}

bool Equal(BSTR value, const wchar_t* expected, bool ignoreCase = false) {
    return value && CompareStringOrdinal(value, static_cast<int>(SysStringLen(value)), expected, -1,
                                         ignoreCase ? TRUE : FALSE) == CSTR_EQUAL;
}

enum class TaskOwnership { Owned, Foreign, Unavailable };

TaskOwnership ReadTaskOwnership(IRegisteredTask* task, const TaskDescriptor& expected) {
    const auto system = SystemDirectory();
    const auto& args = expected.arguments;
    if (system.empty() || args.empty()) return TaskOwnership::Unavailable;
    ComPtr<ITaskDefinition> definition;
    ComPtr<IRegistrationInfo> info;
    Bstr uri, source, description;
    if (FAILED(task->get_Definition(definition.GetAddressOf())) ||
        FAILED(definition->get_RegistrationInfo(info.GetAddressOf())) ||
        FAILED(info->get_URI(&uri.value)) || FAILED(info->get_Source(&source.value)) ||
        FAILED(info->get_Description(&description.value))) return TaskOwnership::Unavailable;
    if (!Equal(uri.value, expected.uri) || !Equal(source.value, kTaskSource) ||
        !Equal(description.value, expected.description)) return TaskOwnership::Foreign;
    ComPtr<IPrincipal> principal;
    Bstr user;
    TASK_LOGON_TYPE logon = TASK_LOGON_NONE;
    if (FAILED(definition->get_Principal(principal.GetAddressOf())) ||
        FAILED(principal->get_UserId(&user.value)) ||
        FAILED(principal->get_LogonType(&logon))) return TaskOwnership::Unavailable;
    if (logon != TASK_LOGON_SERVICE_ACCOUNT ||
        !(Equal(user.value, L"S-1-5-18", true) || Equal(user.value, L"NT AUTHORITY\\SYSTEM", true) ||
          Equal(user.value, L"SYSTEM", true))) return TaskOwnership::Foreign;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> first;
    ComPtr<IExecAction> action;
    LONG count = 0;
    TASK_ACTION_TYPE type{};
    if (FAILED(definition->get_Actions(actions.GetAddressOf())) ||
        FAILED(actions->get_Count(&count))) return TaskOwnership::Unavailable;
    if (count != 1) return TaskOwnership::Foreign;
    if (FAILED(actions->get_Item(1, first.GetAddressOf())) ||
        FAILED(first->get_Type(&type))) return TaskOwnership::Unavailable;
    if (type != TASK_ACTION_EXEC) return TaskOwnership::Foreign;
    Bstr path, workingDirectory, arguments;
    if (FAILED(first.As(&action)) || FAILED(action->get_Path(&path.value)) ||
        FAILED(action->get_WorkingDirectory(&workingDirectory.value)) ||
        FAILED(action->get_Arguments(&arguments.value))) return TaskOwnership::Unavailable;
    return Equal(path.value, SystemPowerShell(system).c_str(), true) &&
        Equal(workingDirectory.value, system.c_str(), true) && Equal(arguments.value, args.c_str())
        ? TaskOwnership::Owned : TaskOwnership::Foreign;
}
}

SettingState ReadStartup() {
    const auto command = StartupCommand();
    if (command.empty()) return SettingState::Unavailable;
    wchar_t actual[261]{};
    DWORD size = sizeof(actual);
    const LSTATUS result = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kStartupName, RRF_RT_REG_SZ | RRF_NOEXPAND,
                                       nullptr, actual, &size);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return SettingState::Off;
    if (result == ERROR_MORE_DATA || result == ERROR_UNSUPPORTED_TYPE) return SettingState::Foreign;
    if (result != ERROR_SUCCESS) return SettingState::Unavailable;
    if (size != (command.size() + 1) * sizeof(wchar_t)) return SettingState::Foreign;
    return CompareStringOrdinal(actual, static_cast<int>(size / sizeof(wchar_t) - 1), command.c_str(),
                                static_cast<int>(command.size()), TRUE) == CSTR_EQUAL
        ? SettingState::On : SettingState::Foreign;
}

bool SetStartup(bool enabled) {
    const auto status = ReadStartup();
    const auto desired = enabled ? SettingState::On : SettingState::Off;
    if (status == desired) return true;
    if (status != (enabled ? SettingState::Off : SettingState::On)) return false;
    const auto command = StartupCommand();
    if (command.empty()) return false;
    const LSTATUS result = enabled
        ? RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kStartupName, REG_SZ, command.c_str(),
                          static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)))
        : RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kStartupName);
    return result == ERROR_SUCCESS && ReadStartup() == desired;
}

namespace {
SettingState ReadScheduleState(IRegisteredTask* task, bool passive) {
    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (FAILED(task->get_Enabled(&enabled))) return SettingState::Unavailable;
    if (enabled == VARIANT_FALSE) return SettingState::Disabled;
    ComPtr<ITaskDefinition> definition;
    ComPtr<ITaskSettings> settings;
    ComPtr<ITriggerCollection> triggers;
    if (FAILED(task->get_Definition(definition.GetAddressOf())) || !definition ||
        FAILED(definition->get_Settings(settings.GetAddressOf())) || !settings ||
        FAILED(definition->get_Triggers(triggers.GetAddressOf())) || !triggers) return SettingState::Unavailable;
    LONG count = 0;
    if (FAILED(triggers->get_Count(&count))) return SettingState::Unavailable;
    if (count != 1) return SettingState::Disabled;
    ComPtr<ITrigger> trigger;
    ComPtr<IRepetitionPattern> repetition;
    TASK_TRIGGER_TYPE2 type{};
    VARIANT_BOOL triggerEnabled = VARIANT_FALSE, settingsEnabled = VARIANT_FALSE;
    VARIANT_BOOL startWhenAvailable = VARIANT_FALSE, disallowBattery = VARIANT_TRUE,
        stopBattery = VARIANT_TRUE, idleOnly = VARIANT_TRUE, networkOnly = VARIANT_TRUE,
        wake = VARIANT_TRUE, demandStart = VARIANT_TRUE, stopAtDurationEnd = VARIANT_TRUE;
    TASK_INSTANCES_POLICY instances = TASK_INSTANCES_PARALLEL;
    Bstr start, end, interval, duration, limit;
    if (FAILED(triggers->get_Item(1, trigger.GetAddressOf())) || !trigger ||
        FAILED(trigger->get_Type(&type)) || FAILED(trigger->get_Enabled(&triggerEnabled)) ||
        FAILED(trigger->get_StartBoundary(&start.value)) || FAILED(trigger->get_EndBoundary(&end.value)) ||
        FAILED(trigger->get_Repetition(repetition.GetAddressOf())) || !repetition ||
        FAILED(repetition->get_Interval(&interval.value)) || FAILED(repetition->get_Duration(&duration.value)) ||
        FAILED(repetition->get_StopAtDurationEnd(&stopAtDurationEnd)) ||
        FAILED(settings->get_Enabled(&settingsEnabled)) || FAILED(settings->get_StartWhenAvailable(&startWhenAvailable)) ||
        FAILED(settings->get_DisallowStartIfOnBatteries(&disallowBattery)) ||
        FAILED(settings->get_StopIfGoingOnBatteries(&stopBattery)) ||
        FAILED(settings->get_RunOnlyIfIdle(&idleOnly)) || FAILED(settings->get_RunOnlyIfNetworkAvailable(&networkOnly)) ||
        FAILED(settings->get_WakeToRun(&wake)) || FAILED(settings->get_AllowDemandStart(&demandStart)) ||
        FAILED(settings->get_ExecutionTimeLimit(&limit.value)) || FAILED(settings->get_MultipleInstances(&instances)))
        return SettingState::Unavailable;
    const TaskScheduleEvidence evidence{
        type == TASK_TRIGGER_TIME, triggerEnabled != VARIANT_FALSE, SysStringLen(start.value) != 0,
        SysStringLen(end.value) == 0, Equal(interval.value, passive ? L"PT15M" : L"PT5M"),
        SysStringLen(duration.value) == 0, settingsEnabled != VARIANT_FALSE, startWhenAvailable != VARIANT_FALSE,
        disallowBattery == VARIANT_FALSE && stopBattery == VARIANT_FALSE, idleOnly == VARIANT_FALSE,
        networkOnly == VARIANT_FALSE, Equal(limit.value, passive ? L"PT60S" : L"PT30S"),
        instances == TASK_INSTANCES_IGNORE_NEW, wake == VARIANT_FALSE, demandStart == VARIANT_FALSE,
        stopAtDurationEnd == VARIANT_FALSE};
    return ExpectedTaskSchedule(evidence) ? SettingState::On : SettingState::Disabled;
}

TaskSettingsSnapshot ObserveTasks(const std::array<TaskDescriptor, 5>& expected) {
    TaskSettingsSnapshot snapshot;
    ComApartment apartment;
    if (FAILED(apartment.result)) return snapshot;
    ComPtr<ITaskService> service;
    const VARIANT empty{};
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(service.GetAddressOf()))) ||
        FAILED(service->Connect(empty, empty, empty, empty))) return snapshot;
    const Bstr root(L"\\");
    ComPtr<ITaskFolder> folder;
    if (!root.value || FAILED(service->GetFolder(root.value, folder.GetAddressOf()))) return snapshot;
    bool needsEnumeration = false;
    for (size_t index = 0; index < expected.size(); ++index) {
        auto& observed = snapshot.tasks[index];
        const Bstr path(expected[index].uri);
        if (!path.value || expected[index].arguments.empty()) continue;
        ComPtr<IRegisteredTask> task;
        observed.exactLookup = folder->GetTask(path.value, task.GetAddressOf());
        if (MissingTask(observed.exactLookup)) { needsEnumeration = true; continue; }
        if (observed.exactLookup != S_OK || !task) continue;
        switch (ReadTaskOwnership(task.Get(), expected[index])) {
        case TaskOwnership::Foreign: observed.state = SettingState::Foreign; continue;
        case TaskOwnership::Unavailable: continue;
        case TaskOwnership::Owned: break;
        }
        observed.state = ReadScheduleState(task.Get(), wcscmp(expected[index].uri, kTaskUri) != 0);
    }
    if (!needsEnumeration) return snapshot;
    // One complete, bounded hidden-root enumeration proves all missing names.
    // Any unreadable entry invalidates every absence claim, even earlier ones.
    ComPtr<IRegisteredTaskCollection> tasks;
    HRESULT enumeration = folder->GetTasks(TASK_ENUM_HIDDEN, tasks.GetAddressOf());
    LONG count = 0;
    std::array<bool, 5> conflicts{};
    if (enumeration == S_OK && tasks) enumeration = tasks->get_Count(&count);
    else if (enumeration == S_OK) enumeration = E_UNEXPECTED;
    if (enumeration == S_OK && (count < 0 || count > 10000)) enumeration = E_BOUNDS;
    for (LONG index = 1; enumeration == S_OK && index <= count; ++index) {
        VARIANT item{};
        item.vt = VT_I4;
        item.lVal = index;
        ComPtr<IRegisteredTask> entry;
        enumeration = tasks->get_Item(item, entry.GetAddressOf());
        if (enumeration != S_OK || !entry) {
            if (enumeration == S_OK) enumeration = E_UNEXPECTED;
            break;
        }
        Bstr path;
        enumeration = entry->get_Path(&path.value);
        if (enumeration != S_OK || !path.value) {
            if (enumeration == S_OK) enumeration = E_UNEXPECTED;
            break;
        }
        for (size_t target = 0; target < expected.size(); ++target)
            if (expected[target].uri && Equal(path.value, expected[target].uri, true)) conflicts[target] = true;
    }
    for (size_t index = 0; index < expected.size(); ++index)
        if (MissingTask(snapshot.tasks[index].exactLookup))
            snapshot.tasks[index] = ConfirmTaskAbsence(snapshot.tasks[index].exactLookup, enumeration, conflicts[index]);
    return snapshot;
}
}

TaskSettingsSnapshot ReadTaskSettingsSnapshot() {
    return ObserveTasks({TcpTask(), OffloadTask(PassiveOptimization::Rss), OffloadTask(PassiveOptimization::Rsc),
        OffloadTask(PassiveOptimization::TaskOffload), OffloadTask(PassiveOptimization::Ecn)});
}
AutoRepairObservation ObserveAutoRepair() { return ObserveTasks({TcpTask()}).tasks[0]; }
AutoRepairObservation ObservePassiveOptimization(PassiveOptimization optimization) {
    const auto expected = OffloadTask(optimization);
    return expected.arguments.empty() ? AutoRepairObservation{} : ObserveTasks({expected}).tasks[0];
}

SettingState ReadAutoRepair() {
    return ObserveAutoRepair().state;
}

DWORD LaunchRepairOperation(HWND window, RepairOperation operation, HANDLE& process) {
    process = nullptr;
    const auto system = SystemDirectory();
    if (system.empty()) return ERROR_PATH_NOT_FOUND;
    std::wstring executable, arguments;
    if (operation == RepairOperation::FlushDns) {
        executable = system + L"\\ipconfig.exe";
        arguments = L"/flushdns";
    } else if (operation == RepairOperation::EnableRss) {
        executable = SystemPowerShell(system);
        arguments = Arguments(kEnableRssScript);
        if (arguments.empty()) return ERROR_INVALID_DATA;
    } else if (operation == RepairOperation::EnableAutoRss || operation == RepairOperation::DisableAutoRss ||
               operation == RepairOperation::EnableAutoRsc || operation == RepairOperation::DisableAutoRsc ||
               operation == RepairOperation::EnableAutoOffload || operation == RepairOperation::DisableAutoOffload ||
               operation == RepairOperation::EnableAutoEcn || operation == RepairOperation::DisableAutoEcn) {
        PassiveOptimization feature;
        bool enable;
        switch (operation) {
        case RepairOperation::EnableAutoRss: feature = PassiveOptimization::Rss; enable = true; break;
        case RepairOperation::DisableAutoRss: feature = PassiveOptimization::Rss; enable = false; break;
        case RepairOperation::EnableAutoRsc: feature = PassiveOptimization::Rsc; enable = true; break;
        case RepairOperation::DisableAutoRsc: feature = PassiveOptimization::Rsc; enable = false; break;
        case RepairOperation::EnableAutoOffload: feature = PassiveOptimization::TaskOffload; enable = true; break;
        case RepairOperation::DisableAutoOffload: feature = PassiveOptimization::TaskOffload; enable = false; break;
        case RepairOperation::EnableAutoEcn: feature = PassiveOptimization::Ecn; enable = true; break;
        case RepairOperation::DisableAutoEcn: feature = PassiveOptimization::Ecn; enable = false; break;
        default: return ERROR_INVALID_PARAMETER;
        }
        const auto task = OffloadTask(feature);
        executable = SystemPowerShell(system);
        arguments = EnrollmentArguments(task, enable, true);
        if (arguments.empty()) return ERROR_INVALID_DATA;
    } else {
        if (operation != RepairOperation::Manual && operation != RepairOperation::Enable &&
            operation != RepairOperation::Disable) return ERROR_INVALID_PARAMETER;
        executable = SystemPowerShell(system);
        arguments = RepairArguments();
        if (arguments.empty()) return ERROR_INVALID_DATA;
        if (operation != RepairOperation::Manual) {
            // Preserve the original fixed TCP enrollment parameters and payload.
            arguments = EnrollmentArguments(TcpTask(), operation == RepairOperation::Enable, false);
            if (arguments.empty()) return ERROR_INVALID_DATA;
        }
    }
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = window;
    launch.lpVerb = L"runas";
    launch.lpFile = executable.c_str();
    launch.lpParameters = arguments.c_str();
    launch.lpDirectory = system.c_str();
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) {
        const DWORD error = GetLastError();
        return error ? error : ERROR_GEN_FAILURE;
    }
    process = launch.hProcess;
    return process ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}
