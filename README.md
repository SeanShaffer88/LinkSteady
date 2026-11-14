# LinkSteady

Portable Windows x64 tray utility that checks Windows TCP receive auto-tuning and shows local link rates. Run `LinkSteady.exe`, then select its pulse icon in the Windows notification area (or under hidden icons). Select **Check now** for a fresh reading. Select **Exit LinkSteady** to quit. Launch again manually when needed.

- **TCP auto-tuning** is the last completed read of the Windows Internet TCP profile. Opening the menu or changing route/interface state prompts a fresh read. Windows manages the receive window automatically when the setting is **Normal**. This is a throughput-related baseline; the app does not measure internet speed or diagnose every possible bottleneck.
- **IPv4/IPv6 local link** shows the negotiated rates of each family’s lowest metric active default route when it is physical and unambiguous. Actual internet throughput also depends on the ISP, Wi-Fi conditions, VPN, destination, and congestion. Application traffic may use other routes.
- **Restore TCP auto-tuning to Normal** is offered only when the local Internet profile is Disabled and no group policy controls it. Confirm the prompt and Windows UAC to proceed. LinkSteady rechecks the original state immediately before changing it and reports success only after reading back Normal. Other settings and profiles are left alone. If you exit while a repair is pending, Windows may finish the operation independently.

There is no installer, startup entry, telemetry, network probe traffic, or app state file. Status reads run without elevation; the app uses the system Windows PowerShell only for an approved repair. A second launch leaves the current tray instance alone.

To revert a successful repair manually, first ensure the Internet profile is still Normal and has no configured policy. Do not use this command if policy or the setting changed after repair. In **Windows PowerShell as Administrator**:

```powershell
$row = @(Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetTCPSetting -Filter "SettingName='Internet'")
if ($row.Count -eq 1 -and $row[0].AutoTuningLevelLocal -eq 3 -and
    $row[0].AutoTuningLevelGroupPolicy -eq 254 -and $row[0].AutoTuningLevelEffective -eq 0) {
    Set-CimInstance -InputObject $row[0] -Property @{AutoTuningLevelLocal=[byte]0} -ErrorAction Stop
    Get-NetTCPSetting -Setting Internet | Select-Object SettingName,AutoTuningLevelLocal
}
```

Build with x64 MSVC tools, the Windows SDK, and PowerShell 7. No package restore is needed:

```powershell
pwsh -NoProfile -File ./build.ps1
Start-Process ./build/LinkSteady.exe -ArgumentList '--check' -Wait -PassThru -RedirectStandardOutput ./build/status.txt |
    Select-Object ExitCode
Get-Content ./build/status.txt
```

The diagnostic returns 0 if the provider furnished a valid tuple, 2 if unavailable, or 64 for unknown arguments. A typical tuple is `local=3 policy=254 effective=0` (Normal, policy not configured, local value in effect). Diagnostic mode doesn't add a tray icon or write settings. The alpha uses an unsigned executable. The menu window class is `LinkSteady.TrayWindow`; native tray callback is `WM_APP+1`, icon ID 1.

References: [TCP tuning guidance](https://learn.microsoft.com/en-us/windows-server/networking/technologies/network-subsystem/net-sub-performance-tuning-nics), [Windows TCP profile data](https://learn.microsoft.com/en-us/windows/win32/fwp/wmi/nettcpipprov/msft-nettcpsetting), [Windows taskbar integration](https://learn.microsoft.com/en-us/windows/win32/shell/taskbar).
