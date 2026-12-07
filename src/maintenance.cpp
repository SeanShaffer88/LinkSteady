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
constexpr wchar_t kTaskName[] = L"LinkSteady-AutoOptimize";
constexpr wchar_t kTaskUri[] = L"\\LinkSteady-AutoOptimize";
constexpr wchar_t kTaskSource[] = L"LinkSteady";
constexpr wchar_t kTaskDescription[] = L"LinkSteady automatic internet optimization.";

struct TaskDescriptor {
    const wchar_t* name;
    const wchar_t* uri;
    const wchar_t* description;
};

// The scheduled task's only action: this executable with this switch.
constexpr wchar_t kOptimizerSwitch[] = L"--run-optimizer";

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

std::wstring ExecutablePath() {
    wchar_t executable[1024]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    if (!length || length >= std::size(executable)) return {};
    return executable;
}

std::wstring OptimizerStatePath() {
    const auto directory = OptimizerDataDirectory();
    return directory.empty() ? std::wstring{} : directory + L"\\linksteady-state.json";
}

std::wstring EscapeForPowerShell(const std::wstring& value) {
    std::wstring escaped;
    for (const wchar_t ch : value) {
        if (ch == L'\'') escaped += L"''";
        else escaped += ch;
    }
    return escaped;
}

std::wstring StatePathPrefix() {
    const auto path = OptimizerStatePath();
    return path.empty() ? std::wstring{} : std::wstring(L"$statePath='") + EscapeForPowerShell(path) + L"'\n";
}

// The unified optimizer payload. Every write follows the same pattern the
// earlier per-setting payloads used: singleton and type checks first, a fresh
// revalidation read immediately before the write, and a readback after it.
// Settings owned by organization policy are skipped. $statePath is prepended
// by OptimizerArguments and points at the data folder beside the executable.
constexpr char kOptimizeScript[] = R"OPT(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
$script:failed = $false
function Sect([scriptblock]$body) { try { & $body } catch { $script:failed = $true } }
function Read-Tcp { @(CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetTCPSetting' -Filter "SettingName = 'Internet'" -OperationTimeoutSec 10) }
function Read-Offload { @(CimCmdlets\Get-CimInstance -Namespace 'root/StandardCimv2' -ClassName 'MSFT_NetOffloadGlobalSetting' -OperationTimeoutSec 10) }
function Apply-Settings($rows, [scriptblock]$read, [hashtable]$want, [int[]]$domain) {
    if ($rows.Count -ne 1) { return }
    $row = $rows[0]
    if ($row.InstanceID -isnot [string] -or [string]::IsNullOrEmpty($row.InstanceID)) { return }
    $change = @{}
    foreach ($key in $want.Keys) {
        $value = $row.$key
        if ($value -is [byte] -and $value -in $domain -and $value -ne $want[$key]) { $change[$key] = [byte]$want[$key] }
    }
    if ($change.Count -eq 0) { return }
    $now = @(& $read)
    if ($now.Count -ne 1 -or $now[0].InstanceID -cne $row.InstanceID) { throw 'The setting changed.' }
    foreach ($key in $change.Keys) {
        if ($now[0].$key -isnot [byte] -or $now[0].$key -ne $row.$key) { throw 'The setting changed.' }
    }
    $null = CimCmdlets\Set-CimInstance -InputObject $now[0] -Property $change -OperationTimeoutSec 10
    $after = @(& $read)
    if ($after.Count -ne 1 -or $after[0].InstanceID -cne $row.InstanceID) { throw 'Readback failed.' }
    foreach ($key in $change.Keys) {
        if ($after[0].$key -isnot [byte] -or $after[0].$key -ne $want[$key]) { throw 'Readback failed.' }
    }
}
function Active-Adapters {
    $indexes = @(NetTCPIP\Get-NetRoute -AddressFamily IPv4 -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue |
        Select-Object -ExpandProperty InterfaceIndex -Unique)
    @(foreach ($index in $indexes) {
        NetAdapter\Get-NetAdapter -InterfaceIndex $index -ErrorAction SilentlyContinue |
            Where-Object { $_.HardwareInterface -eq $true -and $_.Status -eq 'Up' }
    })
}
function Set-AdapterOff($name, [string[]]$keywords) {
    $props = @(NetAdapter\Get-NetAdapterAdvancedProperty -Name $name -AllProperties -ErrorAction SilentlyContinue |
        Where-Object { $keywords -icontains $_.RegistryKeyword })
    foreach ($prop in $props) {
        $values = @($prop.ValidRegistryValues)
        $labels = @($prop.ValidDisplayValues)
        if ($values.Count -lt 1 -or $values.Count -ne $labels.Count -or $null -eq $values[0]) { continue }
        $target = $null
        for ($i = 0; $i -lt $labels.Count; $i++) {
            if ([string]$labels[$i] -in @('Disabled', 'Disable', 'Off')) { $target = [string]$values[$i]; break }
        }
        if ($null -eq $target) { continue }
        $current = (@($prop.RegistryValue) | ForEach-Object { [string]$_ }) -join ','
        if ($current -ceq $target) { return }
        $fresh = @(NetAdapter\Get-NetAdapterAdvancedProperty -Name $name -AllProperties |
            Where-Object { $_.RegistryKeyword -ceq $prop.RegistryKeyword -and $_.InstanceID -ceq $prop.InstanceID })
        if ($fresh.Count -ne 1) { throw 'The adapter property changed.' }
        $freshValue = (@($fresh[0].RegistryValue) | ForEach-Object { [string]$_ }) -join ','
        if ($freshValue -cne $current) { throw 'The adapter property changed.' }
        NetAdapter\Set-NetAdapterAdvancedProperty -InputObject $fresh[0] -RegistryValue @($target) -NoRestart -Confirm:$false
        $after = @(NetAdapter\Get-NetAdapterAdvancedProperty -Name $name -AllProperties |
            Where-Object { $_.RegistryKeyword -ceq $prop.RegistryKeyword -and $_.InstanceID -ceq $prop.InstanceID })
        if ($after.Count -ne 1) { throw 'Readback failed.' }
        $afterValue = (@($after[0].RegistryValue) | ForEach-Object { [string]$_ }) -join ','
        if ($afterValue -cne $target) { throw 'Readback failed.' }
        return
    }
}
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\CimCmdlets\CimCmdlets.psd1" -ErrorAction Stop
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\NetAdapter\NetAdapter.psd1" -ErrorAction Stop
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\NetTCPIP\NetTCPIP.psd1" -ErrorAction Stop
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\DnsClient\DnsClient.psd1" -ErrorAction Stop
} catch { exit 21 }
Sect {
    $tcp = Read-Tcp
    if ($tcp.Count -eq 1 -and $tcp[0].AutoTuningLevelGroupPolicy -is [byte] -and
        $tcp[0].AutoTuningLevelGroupPolicy -eq 254 -and $tcp[0].AutoTuningLevelEffective -is [byte] -and
        $tcp[0].AutoTuningLevelEffective -eq 0) {
        Apply-Settings $tcp ${function:Read-Tcp} @{AutoTuningLevelLocal = 3; EcnCapability = 1; ScalingHeuristics = 0; Timestamps = 1} @(0, 1, 2, 3, 4)
    }
}
Sect { Apply-Settings (Read-Offload) ${function:Read-Offload} @{ReceiveSideScaling = 1; ReceiveSegmentCoalescing = 1; TaskOffload = 1} @(0, 1) }
Sect {
    $key = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile'
    $want = [ordered]@{NetworkThrottlingIndex = [uint32]::MaxValue; SystemResponsiveness = [uint32]0}
    foreach ($name in $want.Keys) {
        $current = Get-ItemPropertyValue -Path $key -Name $name -ErrorAction SilentlyContinue
        if ($null -eq $current -or [uint32]$current -ne $want[$name]) {
            Set-ItemProperty -Path $key -Name $name -Value ([int]$want[$name]) -Type DWord
        }
        if ([uint32](Get-ItemPropertyValue -Path $key -Name $name) -ne $want[$name]) { throw 'Readback failed.' }
    }
}
Sect {
    foreach ($adapter in Active-Adapters) {
        $path = "HKLM:\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces\{$($adapter.InterfaceGuid)}"
        foreach ($name in @('TcpNoDelay', 'TcpAckFrequency')) {
            $current = Get-ItemPropertyValue -Path $path -Name $name -ErrorAction SilentlyContinue
            if ($current -ne 1) { Set-ItemProperty -Path $path -Name $name -Value 1 -Type DWord }
            if ((Get-ItemPropertyValue -Path $path -Name $name -ErrorAction SilentlyContinue) -ne 1) { throw 'Readback failed.' }
        }
    }
}
Sect {
    foreach ($adapter in Active-Adapters) {
        Set-AdapterOff $adapter.Name @('*EEE', 'EEE', 'EnableEEE', 'EEELinkAdvertisement')
        Set-AdapterOff $adapter.Name @('*GreenEthernet', 'GreenEthernet', 'EnableGreenEthernet')
        Set-AdapterOff $adapter.Name @('*PowerSavingMode', 'PowerSavingMode', '*SelectiveSuspend', 'SelectiveSuspend')
        Set-AdapterOff $adapter.Name @('*InterruptModeration')
    }
}
Sect {
    $state = $null
    if (Test-Path -LiteralPath $statePath) {
        try { $state = Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json } catch { $state = $null }
    }
    $now = [DateTime]::UtcNow
    if ($state -and $state.lastDnsCheckUtc) {
        $last = [DateTime]::MinValue
        if ([DateTime]::TryParse([string]$state.lastDnsCheckUtc, [ref]$last) -and ($now - $last).TotalHours -lt 24) { return }
    }
    $adapters = Active-Adapters
    if ($adapters.Count -ne 1) { return }
    $adapter = $adapters[0]
    $current = @(DnsClient\Get-DnsClientServerAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4 |
        Select-Object -ExpandProperty ServerAddresses)
    if ($current.Count -lt 1) { return }
    function Median-Dns([string]$server) {
        $times = @()
        foreach ($hostName in @('www.microsoft.com', 'www.cloudflare.com', 'www.iana.org')) {
            $watch = [Diagnostics.Stopwatch]::StartNew()
            try {
                $answer = DnsClient\Resolve-DnsName -Name $hostName -Server $server -Type A -DnsOnly -NoHostsFile -QuickTimeout -ErrorAction Stop
                if ($answer) { $times += $watch.Elapsed.TotalMilliseconds }
            } catch {}
            $watch.Stop()
        }
        if ($times.Count -lt 2) { return $null }
        $sorted = @($times | Sort-Object)
        return $sorted[[int](($sorted.Count - 1) / 2)]
    }
    $currentMedian = Median-Dns $current[0]
    $cloud = Median-Dns '1.1.1.1'
    $google = Median-Dns '8.8.8.8'
    $best = $null; $bestTime = $null
    if ($null -ne $cloud -and ($null -eq $bestTime -or $cloud -lt $bestTime)) { $best = '1.1.1.1'; $bestTime = $cloud }
    if ($null -ne $google -and ($null -eq $bestTime -or $google -lt $bestTime)) { $best = '8.8.8.8'; $bestTime = $google }
    if ($null -eq $currentMedian -or $null -eq $best) { return }
    $original = $null; $applied = $null
    if ($state) { $original = $state.originalDns; $applied = $state.appliedDns }
    if ($bestTime -lt $currentMedian * 0.8 -and $current -notcontains $best) {
        if (!$original) { $original = $current }
        DnsClient\Set-DnsClientServerAddress -InterfaceIndex $adapter.ifIndex -ServerAddresses @($best)
        $saved = @(DnsClient\Get-DnsClientServerAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4 |
            Select-Object -ExpandProperty ServerAddresses)
        if ($saved -notcontains $best) { throw 'Readback failed.' }
        $applied = $best
    }
    $record = [ordered]@{
        originalDns = $(if ($original) { @($original) } else { @() })
        appliedDns = $applied
        adapterGuid = [string]$adapter.InterfaceGuid
        lastDnsCheckUtc = $now.ToString('o')
    }
    $folder = Split-Path -Parent $statePath
    if (!(Test-Path -LiteralPath $folder)) { $null = New-Item -ItemType Directory -Path $folder -Force }
    $temp = "$statePath.tmp"
    $record | ConvertTo-Json | Set-Content -LiteralPath $temp -Encoding utf8
    Move-Item -LiteralPath $temp -Destination $statePath -Force
}
if ($script:failed) { exit 22 }
exit 0
)OPT";

// Runs before task removal when the optimizer is paused or removed: puts back
// the DNS servers recorded in the state file, then deletes that file. It never
// exits, so the enrollment script below always runs afterwards.
constexpr wchar_t kRestoreDnsScript[] = LR"RESTORE(
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\NetAdapter\NetAdapter.psd1" -ErrorAction Stop
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\DnsClient\DnsClient.psd1" -ErrorAction Stop
    if (Test-Path -LiteralPath $statePath) {
        $state = Get-Content -LiteralPath $statePath -Raw | ConvertFrom-Json
        if ($state -and $state.appliedDns -and $state.originalDns -and @($state.originalDns).Count -ge 1 -and $state.adapterGuid) {
            $adapters = @(NetAdapter\Get-NetAdapter -ErrorAction SilentlyContinue |
                Where-Object { [string]$_.InterfaceGuid -eq [string]$state.adapterGuid })
            if ($adapters.Count -eq 1) {
                DnsClient\Set-DnsClientServerAddress -InterfaceIndex $adapters[0].ifIndex -ServerAddresses @($state.originalDns)
            }
        }
        Remove-Item -LiteralPath $statePath -Force
    }
} catch {}
)RESTORE";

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
    return ($action.Type -eq 0 -and $action.Path -ieq $exePath -and
        $action.Arguments -ceq $repairArguments -and $action.WorkingDirectory -ieq $exeDir)
}
try {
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
    $task.Settings.ExecutionTimeLimit = 'PT60S'
    $task.Settings.MultipleInstances = 2
    $trigger = $task.Triggers.Create(1)
    $trigger.StartBoundary = [DateTime]::UtcNow.AddMinutes(1).ToString("yyyy-MM-dd'T'HH:mm:ss'Z'", [Globalization.CultureInfo]::InvariantCulture)
    $trigger.Repetition.Interval = 'PT5M'
    $logon = $task.Triggers.Create(9)
    $logon.Enabled = $true
    $action = $task.Actions.Create(0)
    $action.Path = $exePath
    $action.WorkingDirectory = $exeDir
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

std::wstring OptimizerArguments() {
    const auto prefix = StatePathPrefix();
    if (prefix.empty()) return {};
    std::wstring script = prefix;
    for (const char ch : kOptimizeScript) {
        if (ch != '\r' && ch != '\0') script.push_back(static_cast<wchar_t>(ch));
    }
    return Arguments(script);
}

TaskDescriptor OptimizerTask() {
    return {kTaskName, kTaskUri, kTaskDescription};
}

std::wstring ExecutableDirectory() {
    const auto executable = ExecutablePath();
    if (executable.empty()) return {};
    const auto slash = executable.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring{} : executable.substr(0, slash);
}

std::wstring EnrollmentArguments(const TaskDescriptor& task, bool enable) {
    const auto executable = ExecutablePath();
    const auto directory = ExecutableDirectory();
    if (executable.empty() || directory.empty()) return {};
    std::wstring script;
    if (!enable) {
        const auto prefix = StatePathPrefix();
        if (prefix.empty()) return {};
        script = prefix;
        for (const wchar_t ch : kRestoreDnsScript) {
            if (ch != L'\r' && ch != L'\0') script.push_back(ch);
        }
        script += L'\n';
    }
    script += std::wstring(L"$name='") + task.name + L"'\n$uri='" + task.uri +
        L"'\n$source='" + kTaskSource + L"'\n$description='" + task.description +
        L"'\n$exePath='" + EscapeForPowerShell(executable) +
        L"'\n$exeDir='" + EscapeForPowerShell(directory) +
        L"'\n$enable=" + (enable ? L"$true" : L"$false") +
        L"\n$repairArguments='" + kOptimizerSwitch + L"'\n";
    for (const wchar_t ch : kEnrollmentScript) {
        if (ch != L'\r' && ch != L'\0') script.push_back(ch);
    }
    return Arguments(script);
}

bool Equal(BSTR value, const wchar_t* expected, bool ignoreCase = false) {
    return value && CompareStringOrdinal(value, static_cast<int>(SysStringLen(value)), expected, -1,
                                         ignoreCase ? TRUE : FALSE) == CSTR_EQUAL;
}

enum class TaskOwnership { Owned, Foreign, Unavailable };

TaskOwnership ReadTaskOwnership(IRegisteredTask* task, const TaskDescriptor& expected) {
    const auto executable = ExecutablePath();
    const auto directory = ExecutableDirectory();
    if (executable.empty() || directory.empty()) return TaskOwnership::Unavailable;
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
    return Equal(path.value, executable.c_str(), true) &&
        Equal(workingDirectory.value, directory.c_str(), true) && Equal(arguments.value, kOptimizerSwitch)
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

std::wstring OptimizerDataDirectory() {
    const auto executable = ExecutablePath();
    if (executable.empty()) return {};
    const auto slash = executable.find_last_of(L'\\');
    if (slash == std::wstring::npos) return {};
    return executable.substr(0, slash) + L"\\data";
}

bool OptimizerPaused() {
    const auto directory = OptimizerDataDirectory();
    if (directory.empty()) return false;
    const auto marker = directory + L"\\paused";
    const DWORD attributes = GetFileAttributesW(marker.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool SetOptimizerPaused(bool paused) {
    const auto directory = OptimizerDataDirectory();
    if (directory.empty()) return false;
    const auto marker = directory + L"\\paused";
    if (!paused) {
        if (DeleteFileW(marker.c_str())) return true;
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    const HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return OptimizerPaused();
}

bool FirstRunPending() {
    const auto directory = OptimizerDataDirectory();
    if (directory.empty()) return true;
    const auto marker = directory + L"\\welcomed";
    const DWORD attributes = GetFileAttributesW(marker.c_str());
    return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

void MarkFirstRunSeen() {
    const auto directory = OptimizerDataDirectory();
    if (directory.empty()) return;
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return;
    const HANDLE file = CreateFileW((directory + L"\\welcomed").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                    nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
}

bool ConsumeInstallerStartupChoice(bool& enabled) {
    enabled = true;
    const auto directory = OptimizerDataDirectory();
    if (directory.empty()) return false;
    const auto path = directory + L"\\startup-choice";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    char buffer[16]{};
    DWORD read = 0;
    const bool ok = ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr) != FALSE;
    CloseHandle(file);
    DeleteFileW(path.c_str());
    if (!ok || !read) return false;
    const std::string text(buffer, read);
    if (text.rfind("off", 0) == 0) { enabled = false; return true; }
    if (text.rfind("on", 0) == 0) { enabled = true; return true; }
    return false;
}

namespace {
SettingState ReadScheduleState(IRegisteredTask* task) {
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
    if (count != 2) return SettingState::Disabled;
    ComPtr<ITrigger> timeTrigger;
    bool logonFound = false, logonEnabled = false;
    for (LONG index = 1; index <= count; ++index) {
        ComPtr<ITrigger> trigger;
        TASK_TRIGGER_TYPE2 type{};
        VARIANT_BOOL triggerEnabled = VARIANT_FALSE;
        if (FAILED(triggers->get_Item(index, trigger.GetAddressOf())) || !trigger ||
            FAILED(trigger->get_Type(&type)) || FAILED(trigger->get_Enabled(&triggerEnabled)))
            return SettingState::Unavailable;
        if (type == TASK_TRIGGER_LOGON) {
            logonFound = true;
            logonEnabled = triggerEnabled != VARIANT_FALSE;
        } else if (type == TASK_TRIGGER_TIME && !timeTrigger) {
            timeTrigger = trigger;
        } else return SettingState::Disabled;
    }
    if (!timeTrigger || !logonFound) return SettingState::Disabled;
    ComPtr<IRepetitionPattern> repetition;
    VARIANT_BOOL timeEnabled = VARIANT_FALSE, settingsEnabled = VARIANT_FALSE;
    VARIANT_BOOL startWhenAvailable = VARIANT_FALSE, disallowBattery = VARIANT_TRUE,
        stopBattery = VARIANT_TRUE, idleOnly = VARIANT_TRUE, networkOnly = VARIANT_TRUE,
        wake = VARIANT_TRUE, demandStart = VARIANT_TRUE, stopAtDurationEnd = VARIANT_TRUE;
    TASK_INSTANCES_POLICY instances = TASK_INSTANCES_PARALLEL;
    Bstr start, end, interval, duration, limit;
    if (FAILED(timeTrigger->get_Enabled(&timeEnabled)) ||
        FAILED(timeTrigger->get_StartBoundary(&start.value)) || FAILED(timeTrigger->get_EndBoundary(&end.value)) ||
        FAILED(timeTrigger->get_Repetition(repetition.GetAddressOf())) || !repetition ||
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
        true, logonEnabled, timeEnabled != VARIANT_FALSE, SysStringLen(start.value) != 0,
        SysStringLen(end.value) == 0, Equal(interval.value, L"PT5M"),
        SysStringLen(duration.value) == 0, settingsEnabled != VARIANT_FALSE, startWhenAvailable != VARIANT_FALSE,
        disallowBattery == VARIANT_FALSE && stopBattery == VARIANT_FALSE, idleOnly == VARIANT_FALSE,
        networkOnly == VARIANT_FALSE, Equal(limit.value, L"PT60S"),
        instances == TASK_INSTANCES_IGNORE_NEW, wake == VARIANT_FALSE, demandStart == VARIANT_FALSE,
        stopAtDurationEnd == VARIANT_FALSE};
    return ExpectedTaskSchedule(evidence) ? SettingState::On : SettingState::Disabled;
}
}

TaskObservation ObserveOptimizer() {
    const auto expected = OptimizerTask();
    TaskObservation observed;
    if (ExecutablePath().empty()) return observed;
    ComApartment apartment;
    if (FAILED(apartment.result)) return observed;
    ComPtr<ITaskService> service;
    const VARIANT empty{};
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(service.GetAddressOf()))) ||
        FAILED(service->Connect(empty, empty, empty, empty))) return observed;
    const Bstr root(L"\\");
    ComPtr<ITaskFolder> folder;
    if (!root.value || FAILED(service->GetFolder(root.value, folder.GetAddressOf()))) return observed;
    const Bstr path(expected.uri);
    if (!path.value) return observed;
    ComPtr<IRegisteredTask> task;
    observed.exactLookup = folder->GetTask(path.value, task.GetAddressOf());
    if (MissingTask(observed.exactLookup)) {
        // One complete, bounded hidden-root enumeration proves the absence.
        ComPtr<IRegisteredTaskCollection> tasks;
        HRESULT enumeration = folder->GetTasks(TASK_ENUM_HIDDEN, tasks.GetAddressOf());
        LONG count = 0;
        bool conflict = false;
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
            Bstr entryPath;
            enumeration = entry->get_Path(&entryPath.value);
            if (enumeration != S_OK || !entryPath.value) {
                if (enumeration == S_OK) enumeration = E_UNEXPECTED;
                break;
            }
            if (Equal(entryPath.value, expected.uri, true)) conflict = true;
        }
        return ConfirmTaskAbsence(observed.exactLookup, enumeration, conflict);
    }
    if (observed.exactLookup != S_OK || !task) return observed;
    switch (ReadTaskOwnership(task.Get(), expected)) {
    case TaskOwnership::Foreign: observed.state = SettingState::Foreign; return observed;
    case TaskOwnership::Unavailable: return observed;
    case TaskOwnership::Owned: break;
    }
    observed.state = ReadScheduleState(task.Get());
    return observed;
}

bool RunOptimizerTaskNow() {
    const auto expected = OptimizerTask();
    if (ExecutablePath().empty()) return false;
    ComApartment apartment;
    if (FAILED(apartment.result)) return false;
    ComPtr<ITaskService> service;
    const VARIANT empty{};
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(service.GetAddressOf()))) ||
        FAILED(service->Connect(empty, empty, empty, empty))) return false;
    const Bstr root(L"\\");
    ComPtr<ITaskFolder> folder;
    if (!root.value || FAILED(service->GetFolder(root.value, folder.GetAddressOf()))) return false;
    const Bstr path(expected.uri);
    ComPtr<IRegisteredTask> task;
    if (!path.value || FAILED(folder->GetTask(path.value, task.GetAddressOf())) || !task) return false;
    if (ReadTaskOwnership(task.Get(), expected) != TaskOwnership::Owned) return false;
    ComPtr<IRunningTask> running;
    return SUCCEEDED(task->Run(empty, running.GetAddressOf()));
}

DWORD LaunchOptimizerOperation(HWND window, OptimizerOperation operation, HANDLE& process) {
    process = nullptr;
    const auto system = SystemDirectory();
    if (system.empty()) return ERROR_PATH_NOT_FOUND;
    const auto arguments = EnrollmentArguments(OptimizerTask(), operation == OptimizerOperation::Install);
    if (arguments.empty()) return ERROR_INVALID_DATA;
    const auto executable = SystemPowerShell(system);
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

int RunOptimizerPayload() {
    const auto system = SystemDirectory();
    if (system.empty()) return 21;
    const auto arguments = OptimizerArguments();
    if (arguments.empty()) return 21;
    const auto executable = SystemPowerShell(system);
    auto command = std::wstring(L"\"") + executable + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, system.c_str(), &startup, &process)) return 21;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 21;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}
