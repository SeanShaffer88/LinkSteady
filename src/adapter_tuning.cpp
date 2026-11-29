#include "adapter_tuning.h"
#include <shellapi.h>
#include <objbase.h>
#include <wincrypt.h>
#include <iterator>
#include <string>

namespace {
constexpr wchar_t kEditor[] = LR"EDITOR(
$ErrorActionPreference = 'Stop'
$env:PSModulePath = "$PSHOME\Modules"
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[Windows.Forms.Application]::EnableVisualStyles()
function Notice($text, $icon = [Windows.Forms.MessageBoxIcon]::Information) {
    $null = [Windows.Forms.MessageBox]::Show($text, 'LinkSteady Adapter Settings', 'OK', $icon)
}
try {
    Import-Module "$PSHOME\Modules\NetAdapter\NetAdapter.psd1" -ErrorAction Stop
    Import-Module "$PSHOME\Modules\NetTCPIP\NetTCPIP.psd1" -ErrorAction Stop
    function Adapter {
        $all = @(NetAdapter\Get-NetAdapter -IncludeHidden)
        $rows = @($all | Where-Object {
            [guid]$_.InterfaceGuid -eq $adapterId -and $_.HardwareInterface -eq $true -and $_.Status -eq 'Up'
        })
        if ($rows.Count -ne 1) { throw 'The selected physical adapter is unavailable.' }
        foreach ($family in @('IPv4','IPv6')) {
            $prefix = if ($family -eq 'IPv4') { '0.0.0.0/0' } else { '::/0' }
            $routes = @(foreach ($r in @(NetTCPIP\Get-NetRoute -AddressFamily $family |
                Where-Object DestinationPrefix -eq $prefix)) {
                $i = @(NetTCPIP\Get-NetIPInterface -AddressFamily $family -InterfaceIndex $r.InterfaceIndex |
                    Where-Object ConnectionState -eq 'Connected')
                if ($i.Count -eq 1 -and ($all | Where-Object { $_.ifIndex -eq $r.InterfaceIndex -and $_.Status -eq 'Up' })) {
                    [pscustomobject]@{Index=$r.InterfaceIndex; Metric=([long]$r.RouteMetric + $i[0].InterfaceMetric)}
                }
            })
            if (!$routes.Count) { continue }
            $best = $routes | Sort-Object Metric | Select-Object -First 1
            $indexes = @($routes | Where-Object Metric -eq $best.Metric | Select-Object -ExpandProperty Index -Unique)
            if ($indexes.Count -ne 1 -or $indexes[0] -ne $rows[0].ifIndex) { throw 'The default adapter changed or is ambiguous. Reopen the editor.' }
            return $rows[0]
        }
        throw 'An active default route is unavailable.'
    }
    function Properties {
        $a = Adapter
        $rows = @(NetAdapter\Get-NetAdapterAdvancedProperty -Name '*' -AllProperties |
            Where-Object { $_.Name -ceq $a.Name -and $_.InterfaceDescription -ceq $a.InterfaceDescription })
        if ($rows.Count -gt 512) { throw 'Too many driver properties.' }
        return $rows
    }
    $allowed = @('*EEE','EEE','EnableEEE','EEELinkAdvertisement','*InterruptModeration',
        '*ReceiveBuffers','*TransmitBuffers','*SpeedDuplex','RoamAggressiveness',
        'RoamingAggressiveness','RoamingSensitivity','PreferredBand','PreferBand')
    function ValueText($values) { return (@($values) -join ', ') }
    function Supported($p) {
        $choices = @($p.ValidRegistryValues)
        $labels = @($p.ValidDisplayValues)
        if ($choices.Count -gt 0 -and $choices.Count -eq $labels.Count -and
            $choices.Count -le 128 -and $null -ne $choices[0]) { return $true }
        $min = 0L; $max = 0L; $step = 0L
        return ([long]::TryParse([string]$p.NumericParameterMinValue, [ref]$min) -and
            [long]::TryParse([string]$p.NumericParameterMaxValue, [ref]$max) -and
            [long]::TryParse([string]$p.NumericParameterStepValue, [ref]$step) -and
            $min -ge 0 -and $max -ge $min -and $max -le [uint32]::MaxValue -and $step -gt 0)
    }
    $a = Adapter
    $script:props = @(Properties | Where-Object { $allowed -icontains $_.RegistryKeyword -and (Supported $_) })
    if (!$script:props.Count) { Notice 'This driver exposes no supported tuning choices.'; exit 0 }
    $script:original = @{}
    foreach ($p in $script:props) { $script:original[[string]$p.RegistryKeyword] = @($p.RegistryValue | ForEach-Object { [string]$_ }) }
    $form = New-Object Windows.Forms.Form
    $form.Text = 'LinkSteady Adapter Settings'
    $form.ClientSize = New-Object Drawing.Size(680, 424)
    $form.StartPosition = 'CenterScreen'
    $form.FormBorderStyle = 'FixedDialog'; $form.MaximizeBox = $false
    $name = New-Object Windows.Forms.Label
    $name.Location = New-Object Drawing.Point(18, 16); $name.Size = New-Object Drawing.Size(640, 42)
    $name.Text = [string]$a.Name + "`r`n" + [string]$a.InterfaceDescription
    $list = New-Object Windows.Forms.ListBox
    $list.Location = New-Object Drawing.Point(18, 70); $list.Size = New-Object Drawing.Size(285, 268)
)EDITOR" LR"EDITOR(    foreach ($p in $script:props) { $null = $list.Items.Add([string]$p.DisplayName + ' [' + [string]$p.RegistryKeyword + ']') }
    $current = New-Object Windows.Forms.Label
    $current.Location = New-Object Drawing.Point(321, 70); $current.Size = New-Object Drawing.Size(335, 43)
    $choice = New-Object Windows.Forms.ComboBox
    $choice.Location = New-Object Drawing.Point(321, 119); $choice.Size = New-Object Drawing.Size(335, 28)
    $choice.DropDownStyle = 'DropDownList'; $choice.DisplayMember = 'Label'
    $number = New-Object Windows.Forms.TextBox
    $number.Location = $choice.Location; $number.Size = $choice.Size
    $help = New-Object Windows.Forms.Label
    $help.Location = New-Object Drawing.Point(321, 160); $help.Size = New-Object Drawing.Size(335, 165)
    $apply = New-Object Windows.Forms.Button
    $apply.Text = 'Apply'; $apply.Location = New-Object Drawing.Point(321, 348); $apply.Size = New-Object Drawing.Size(100, 30)
    $restore = New-Object Windows.Forms.Button
    $restore.Text = 'Restore Opening Value'; $restore.Location = New-Object Drawing.Point(430, 348); $restore.Size = New-Object Drawing.Size(160, 30)
    $status = New-Object Windows.Forms.Label
    $status.Location = New-Object Drawing.Point(18, 388); $status.Size = New-Object Drawing.Size(640, 28)
    $status.Text = 'Changes may need an adapter restart.'
    $form.Controls.AddRange(@($name,$list,$current,$choice,$number,$help,$apply,$restore,$status))
    function SelectProperty {
        $p = $script:props[$list.SelectedIndex]
        $current.Text = 'Current: ' + [string]$p.DisplayValue + ' [' + (ValueText $p.RegistryValue) + ']'
        $choice.Items.Clear()
        $enum = @($p.ValidRegistryValues)
        $labels = @($p.ValidDisplayValues)
        $isEnum = $enum.Count -gt 0 -and $enum.Count -eq $labels.Count -and $null -ne $enum[0]
        $choice.Visible = $isEnum; $number.Visible = !$isEnum
        if ($isEnum) {
            foreach ($i in 0..($enum.Count - 1)) {
                $null = $choice.Items.Add([pscustomobject]@{Label=[string]$labels[$i];Value=[string]$enum[$i]})
                if ([string]$enum[$i] -ceq (ValueText $p.RegistryValue)) { $choice.SelectedIndex = $i }
            }
        } else { $number.Text = ValueText $p.RegistryValue }
        $text = switch -Wildcard ([string]$p.RegistryKeyword) {
            '*EEE*' { 'Disabling Energy Efficient Ethernet can reduce power-saving transitions but increases power use.'; break }
            '*InterruptModeration*' { 'Disabling interrupt moderation may reduce latency but increases CPU and interrupt load.'; break }
            '*Buffers*' { 'Larger buffers use more memory and can increase queueing latency. Use a value advertised by this driver.'; break }
            '*SpeedDuplex*' { 'Auto Negotiation is the normal choice. A forced speed/duplex must match the switch or router port and can cause loss of connectivity.'; break }
            '*Roam*' { 'Roaming preferences depend on access-point placement. A low value can keep a weak connection for longer.'; break }
            default { 'The preferred Wi-Fi band depends on router support and signal strength. Driver choices apply to this adapter.' }
        }
        if (!$isEnum) { $text += "`r`nAllowed: $($p.NumericParameterMinValue) to $($p.NumericParameterMaxValue), step $($p.NumericParameterStepValue)." }
        $help.Text = $text
    }
    function ChangeValue($restoreOpening) {
        try {
            $p = $script:props[$list.SelectedIndex]
            $key = [string]$p.RegistryKeyword
            $new = if ($restoreOpening) { @($script:original[$key]) }
                elseif ($choice.Visible) {
                    if ($null -eq $choice.SelectedItem) { throw 'Choose an advertised value.' }
                    @([string]$choice.SelectedItem.Value)
                } else { @($number.Text.Trim()) }
            $fresh = @(Properties | Where-Object { $_.RegistryKeyword -ceq $key -and $_.InstanceID -ceq $p.InstanceID })
            if ($fresh.Count -ne 1 -or (ValueText $fresh[0].RegistryValue) -cne (ValueText $p.RegistryValue)) {
                throw 'The property changed. Reopen the editor.'
            }
            $f = $fresh[0]
            if (@($new).Count -ne 1) { throw 'This editor supports single-value properties only.' }
            $enum = @($f.ValidRegistryValues)
            if ($enum.Count -gt 0 -and $null -ne $enum[0]) {
)EDITOR" LR"EDITOR(                if ($enum -cnotcontains $new[0]) { throw 'The driver no longer advertises this value.' }
            } else {
                $n = 0L; $min = 0L; $max = 0L; $step = 0L
                if (![long]::TryParse($new[0],[ref]$n) -or
                    ![long]::TryParse([string]$f.NumericParameterMinValue,[ref]$min) -or
                    ![long]::TryParse([string]$f.NumericParameterMaxValue,[ref]$max) -or
                    ![long]::TryParse([string]$f.NumericParameterStepValue,[ref]$step) -or
                    $step -le 0 -or $n -lt $min -or $n -gt $max -or ($n - $min) % $step -ne 0) {
                    throw 'Enter a value within the driver range and step.'
                }
            }
            if ((ValueText $new) -ceq (ValueText $f.RegistryValue)) { return }
            $question = 'Change ' + [string]$f.DisplayName + ' from ' + (ValueText $f.RegistryValue) + ' to ' + (ValueText $new) + "?`r`n`r`n" + $help.Text + "`r`nAn adapter restart may be needed before it takes effect."
            if ([Windows.Forms.MessageBox]::Show($form,$question,'Confirm Adapter Change','YesNo','Question','Button2') -ne 'Yes') { return }
            $again = @(Properties | Where-Object { $_.RegistryKeyword -ceq $key -and $_.InstanceID -ceq $f.InstanceID })
            if ($again.Count -ne 1 -or (ValueText $again[0].RegistryValue) -cne (ValueText $f.RegistryValue)) { throw 'The property changed. Reopen the editor.' }
            foreach ($field in @('ValidRegistryValues','ValidDisplayValues','NumericParameterMinValue','NumericParameterMaxValue','NumericParameterStepValue')) {
                if ((ValueText $again[0].$field) -cne (ValueText $f.$field)) { throw 'Driver choices changed. Reopen the editor.' }
            }
            if (!(Supported $again[0])) { throw 'Driver values are unavailable.' }
            NetAdapter\Set-NetAdapterAdvancedProperty -InputObject $again[0] -RegistryValue $new -NoRestart -Confirm:$false
            $after = @(Properties | Where-Object { $_.RegistryKeyword -ceq $key -and $_.InstanceID -ceq $f.InstanceID })
            if ($after.Count -ne 1 -or (ValueText $after[0].RegistryValue) -cne (ValueText $new)) {
                throw 'Write unverified. Inspect the property in Windows before retrying.'
            }
            $script:props[$list.SelectedIndex] = $after[0]
            SelectProperty
            Notice 'Windows confirmed the configured value. Restart the adapter when convenient if the driver requires it.'
        } catch { Notice $_.Exception.Message ([Windows.Forms.MessageBoxIcon]::Warning) }
    }
    $list.Add_SelectedIndexChanged({ SelectProperty })
    $apply.Add_Click({ ChangeValue $false })
    $restore.Add_Click({ ChangeValue $true })
    $list.SelectedIndex = 0
    $null = $form.ShowDialog()
    $form.Dispose()
    exit 0
} catch { Notice $_.Exception.Message ([Windows.Forms.MessageBoxIcon]::Warning); exit 1 }
)EDITOR";
}

DWORD LaunchAdapterTuning(HWND window, const GUID& adapter, HANDLE& process) {
    process = nullptr;
    wchar_t id[39]{};
    if (StringFromGUID2(adapter, id, static_cast<int>(std::size(id))) != 39) return ERROR_INVALID_PARAMETER;
    wchar_t system[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(system, static_cast<UINT>(std::size(system)));
    if (!length || length >= std::size(system)) return ERROR_PATH_NOT_FOUND;
    auto script = std::wstring(L"$adapterId=[guid]'") + id + L"'\n";
    for (const auto ch : kEditor) {
        if (ch != L'\r' && ch != L'\0') script.push_back(ch);
    }
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    const auto bytes = static_cast<DWORD>(script.size() * sizeof(wchar_t));
    DWORD count = 0;
    if (!CryptBinaryToStringW(reinterpret_cast<const BYTE*>(script.data()), bytes, flags, nullptr, &count)) return ERROR_INVALID_DATA;
    std::wstring encoded(count, L'\0');
    if (!CryptBinaryToStringW(reinterpret_cast<const BYTE*>(script.data()), bytes, flags, encoded.data(), &count)) return ERROR_INVALID_DATA;
    encoded.resize(count);
    const auto args = L"-NoLogo -NoProfile -NonInteractive -STA -WindowStyle Hidden -EncodedCommand " + encoded;
    if (args.size() >= 32000) return ERROR_BUFFER_OVERFLOW;
    const auto exe = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = window;
    launch.lpVerb = L"runas";
    launch.lpFile = exe.c_str();
    launch.lpParameters = args.c_str();
    launch.lpDirectory = system;
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) {
        const DWORD error = GetLastError();
        return error ? error : ERROR_GEN_FAILURE;
    }
    process = launch.hProcess;
    return process ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}
