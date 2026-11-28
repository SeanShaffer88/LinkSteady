#include "tcp_tuning.h"
#include <shellapi.h>
#include <wincrypt.h>
#include <string>
#include <iterator>

namespace {
constexpr wchar_t kEditor[] = LR"TCP(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
try {
    Microsoft.PowerShell.Core\Import-Module -Name "$PSHOME\Modules\CimCmdlets\CimCmdlets.psd1" -ErrorAction Stop
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    function Read-Internet {
        $rows = @(CimCmdlets\Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetTCPSetting -Filter "SettingName='Internet'" -OperationTimeoutSec 10)
        if ($rows.Count -ne 1 -or $rows[0].AutoTuningLevelGroupPolicy -isnot [byte] -or
            $rows[0].AutoTuningLevelEffective -isnot [byte] -or
            $rows[0].AutoTuningLevelGroupPolicy -ne 254 -or $rows[0].AutoTuningLevelEffective -ne 0 -or
            [string]::IsNullOrEmpty($rows[0].InstanceID)) { throw 'The Internet profile is unavailable or managed by policy.' }
        return $rows[0]
    }
    $form = New-Object Windows.Forms.Form
    $form.Text = 'LinkSteady TCP Options'
    $form.ClientSize = New-Object Drawing.Size(620,285)
    $form.StartPosition = 'CenterScreen'
    $form.FormBorderStyle = 'FixedDialog'
    $form.MaximizeBox = $false
    $hint = New-Object Windows.Forms.Label
    $hint.SetBounds(16,14,588,70)
    $hint.Text = "Change one Internet-profile option at a time. ECN needs support along the network path. Scaling heuristics adapt compatibility behavior. Benefits depend on the network. Record the current value before changing it."
    $form.Controls.Add($hint)
    $property = New-Object Windows.Forms.ComboBox
    $property.SetBounds(16,90,280,28)
    $property.DropDownStyle = 'DropDownList'
    $null = $property.Items.Add('Explicit Congestion Notification (ECN)')
    $null = $property.Items.Add('TCP Scaling Heuristics')
    $form.Controls.Add($property)
    $current = New-Object Windows.Forms.Label
    $current.SetBounds(16,132,588,24)
    $form.Controls.Add($current)
    $value = New-Object Windows.Forms.ComboBox
    $value.SetBounds(315,90,180,28)
    $value.DropDownStyle = 'DropDownList'
    $null = $value.Items.Add('Disabled')
    $null = $value.Items.Add('Enabled')
    $form.Controls.Add($value)
    $apply = New-Object Windows.Forms.Button
    $apply.Text = 'Apply Selected Value'
    $apply.SetBounds(260,225,205,32)
    $form.Controls.Add($apply)
    $close = New-Object Windows.Forms.Button
    $close.Text = 'Close'
    $close.SetBounds(480,225,120,32)
    $close.Add_Click({$form.Close()})
    $form.Controls.Add($close)
    $script:snapshot = $null
    $script:key = ''
    $refresh = {
        $apply.Enabled = $false
        $script:snapshot = $null
        try {
            $script:key = @('EcnCapability','ScalingHeuristics')[$property.SelectedIndex]
            $row = Read-Internet
            if ($row.($script:key) -isnot [byte] -or $row.($script:key) -notin @(0,1)) {
                throw 'Windows reported an unsupported value. No edit is available.'
            }
            $script:snapshot = $row
            $value.SelectedIndex = [int]$row.($script:key)
            $current.Text = 'Current Windows value: ' + @('Disabled','Enabled')[[int]$row.($script:key)]
            $apply.Enabled = $true
        } catch { $current.Text = $_.Exception.Message }
    }
    $property.Add_SelectedIndexChanged($refresh)
    $apply.Add_Click({
        try {
            if ($null -eq $script:snapshot -or $value.SelectedIndex -notin @(0,1)) { return }
            $old = [byte]$script:snapshot.($script:key)
            $wanted = [byte]$value.SelectedIndex
            if ($old -eq $wanted) { return }
            $question = 'Change ' + $property.Text + ' from ' + @('Disabled','Enabled')[[int]$old] + ' to ' + $value.Text + '?'
            if ([Windows.Forms.MessageBox]::Show($form,$question,'Confirm TCP Change','YesNo','Question','Button2') -ne 'Yes') { return }
            $row = Read-Internet
            if ($row.InstanceID -cne $script:snapshot.InstanceID -or $row.($script:key) -isnot [byte] -or
                $row.($script:key) -ne $old) { throw 'The setting changed. Select the option again to refresh it.' }
            $change = @{}
            $change[$script:key] = $wanted
            $null = CimCmdlets\Set-CimInstance -InputObject $row -Property $change -OperationTimeoutSec 10
            $after = Read-Internet
            if ($after.InstanceID -cne $row.InstanceID -or $after.($script:key) -isnot [byte] -or
                $after.($script:key) -ne $wanted) { throw 'Windows did not confirm the requested value.' }
            $null = [Windows.Forms.MessageBox]::Show($form,'Windows confirmed the configured value. Use the same option to return to the recorded previous value.','TCP Change','OK','Information')
            & $refresh
        } catch {
            $null = [Windows.Forms.MessageBox]::Show($form,$_.Exception.Message,'TCP Change Could Not Be Verified','OK','Warning')
            & $refresh
        }
    })
    $property.SelectedIndex = 0
    $null = $form.ShowDialog()
    $form.Dispose()
    exit 0
} catch {
    try { $null = [Windows.Forms.MessageBox]::Show($_.Exception.Message,'LinkSteady TCP Options','OK','Error') } catch {}
    exit 1
}
)TCP";
}

DWORD LaunchTcpTuning(HWND window, HANDLE& process) {
    process = nullptr;
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
    DWORD characters = 0;
    const auto bytes = reinterpret_cast<const BYTE*>(kEditor);
    const auto size = static_cast<DWORD>((std::size(kEditor) - 1) * sizeof(wchar_t));
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    if (!CryptBinaryToStringW(bytes, size, flags, nullptr, &characters)) return GetLastError();
    std::wstring encoded(characters, L'\0');
    if (!CryptBinaryToStringW(bytes, size, flags, encoded.data(), &characters)) return GetLastError();
    encoded.resize(characters);
    const std::wstring executable = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    const std::wstring arguments = L"-NoLogo -NoProfile -NonInteractive -STA -WindowStyle Hidden -EncodedCommand " + encoded;
    if (arguments.size() + executable.size() + 4 >= 32767) return ERROR_BUFFER_OVERFLOW;
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = window;
    launch.lpVerb = L"runas";
    launch.lpFile = executable.c_str();
    launch.lpParameters = arguments.c_str();
    launch.lpDirectory = system;
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) { const auto error = GetLastError(); return error ? error : ERROR_GEN_FAILURE; }
    process = launch.hProcess;
    return process ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}
